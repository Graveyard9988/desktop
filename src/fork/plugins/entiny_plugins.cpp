#include "entiny/plugins/entiny_plugins.h"
#include "entiny/plugins/entiny_runtime.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "entiny/config/entiny_config.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "entiny/vault/entiny_vault.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "storage/details/storage_file_utilities.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QMap>
#include <QtCore/QRegularExpression>
#include <optional>
#include <vector>

namespace Settings::EntinyPages {
namespace {

constexpr auto kMaxBytes = 65536;
constexpr auto kMaxPackages = 8;
const auto kRegistry = u"desktop_plugins_v1"_q;

struct Owner {
	base::weak_ptr<Window::SessionController> controller;
	base::weak_ptr<Main::Session> session;

	[[nodiscard]] Window::SessionController *get() const {
		const auto strong = controller.get();
		return (strong && session && &strong->session() == session.get()
			&& ::Entiny::Config::DesktopPlugins.current()) ? strong : nullptr;
	}
};

using Package = ::Entiny::Plugins::Script;

struct Registry {
	QByteArray original;
	QMap<QString, Package> packages;
};

bool ValidEnvelope(const QByteArray &bytes) {
	if (bytes.isEmpty() || bytes.size() > kMaxBytes
		|| !bytes.isValidUtf8() || bytes.startsWith("\xEF\xBB\xBF")) {
		return false;
	}
	auto quoted = false;
	for (auto i = 0; i < bytes.size(); ++i) {
		const auto ch = bytes[i];
		if (ch == '"') {
			quoted = !quoted;
		} else if (quoted) {
			if (uchar(ch) < 0x20 || (ch == '\\' && (++i == bytes.size()
					|| !QByteArrayLiteral("\"\\/bfnrtu").contains(bytes[i])))) {
				return false;
			}
		} else if (!QByteArrayLiteral("[], \r\n\t").contains(ch)) {
			return false;
		}
	}
	return !quoted;
}

std::optional<Package> ParseEnvelope(const QByteArray &bytes) {
	if (!ValidEnvelope(bytes)) {
		return std::nullopt;
	}
	const auto fields = QJsonDocument::fromJson(bytes).array();
	if (fields.size() != 7
		|| fields[0].toString() != u"entinygram.desktop.script.v1"_q
		|| fields[1].toString() != u"windows-x64"_q
		|| fields[5].toString() != u"text.preview"_q) {
		return std::nullopt;
	}
	static const auto idPattern = QRegularExpression(
		u"\\A[a-z][a-z0-9]*(?:[.-][a-z0-9]+)*\\z"_q);
	static const auto versionPattern = QRegularExpression(
		u"\\A(?:0|[1-9][0-9]{0,5})(?:\\.(?:0|[1-9][0-9]{0,5})){2}\\z"_q);
	const auto id = fields[3].toString();
	const auto version = fields[4].toString();
	const auto source = fields[6].toString();
	if (id.size() > 80 || !idPattern.match(id).hasMatch()
		|| version.size() > 20 || !versionPattern.match(version).hasMatch()
		|| source.isEmpty() || !source.isValidUtf16() || source.contains(u'\0')) {
		return std::nullopt;
	}
	const auto python = (fields[2].toString() == u"exteragram-python311"_q);
	if (!python && fields[2].toString() != u"inugram-quickjs"_q) return std::nullopt;
	return Package{
		.id = id,
		.version = version,
		.bytes = bytes,
		.source = source,
		.unsupported = python ? fields[2].toString() : QString(),
		.python = python,
		.preview = true,
	};
}

void CheckCompatibility(Package &package) {
	const auto &source = package.source;
	const auto unsupported = [&](const QString &pattern) {
		const auto match = QRegularExpression(pattern).match(source);
		if (match.hasMatch()) {
			package.unsupported = match.captured().simplified().left(100);
			return true;
		}
		return false;
	};
	if (package.python) {
		if (unsupported(uR"rx((?m)^\s*(?:from|import)\s+(?!(?:base_plugin|android_utils|client_utils|ui\.(?:settings|bulletin)|json|re|math|typing|datetime|collections|functools|string|itertools|enum|dataclasses|__future__)\b)[\w.]+)rx"_q)
			|| unsupported(uR"rx(\b(?:hook_utils|java|jclass|jarray|jproxy|XposedHook|MethodHook|MethodReplacement|BaseHook|hook_method|hook_all_methods|find_class|invoke_method|add_file_hook|add_intent_hook|send_message|send_request|pre_request_hook|post_request_hook|on_updates_hook|get_messages_controller|get_last_fragment|SimpleSettingFactory|Custom|Slider)\b)rx"_q)
			|| unsupported(uR"rx(__requirements__\s*=\s*(?:\[\s*['"]|['"][^'"]))rx"_q)
			|| unsupported(uR"rx(\badd_hook\s*\(\s*['"](?!(?:TL_)?update(?:New|Edit)(?:Channel)?Message['"])[^'"]+)rx"_q)) {
			return;
		}
		if (unsupported(uR"rx(\b(?:__import__|exec|eval|open|(?<!\.)compile|copy_to_clipboard|get_context|get_activity|create_sub_fragment|show_with_button|show_undo|show_two_line|show_simple|run_on_queue)\s*\()rx"_q)
			|| unsupported(uR"rx(\b(?:condition|create_sub_fragment)\s*=\s*[^ \t\r\n])rx"_q)
			|| unsupported(uR"rx(__permissions__\s*=\s*\[[^\]]{0,1000}['"](?:intents|native|network|files|messages\.send)['"])rx"_q)
			|| unsupported(uR"rx((?m)^\s*from\s+(?:android_utils\s+import\s+(?!(?:log|run_on_ui_thread)\b)|client_utils\s+import\s+(?!(?:get_selected_account|get_hook_account)\b))[\w*]+)rx"_q)) {
			return;
		}
		package.read = source.contains(u"add_hook"_q);
		package.command = source.contains(u"add_on_send_message_hook"_q);
	} else {
		if (unsupported(uR"rx(\binu\s*\.\s*(?:jvm|xposed|unsafe|android|fs|http|registerTextEntity|registerTranslationProvider|filterMessages|interceptUpdate|interceptRpc|onUpdate|onMessageDeleted|onAccountsChanged|onAppVisibilityChange|routines|clipboard|canvas)\b)rx"_q)
			|| unsupported(uR"rx(\b(?:ui\s*\.\s*(?:dialog|prompt|slider|chooser|openPage|currentScreen|pill|showPill)|invokeRpc|sendMessage|getMessages|setInterval|setTimeout|fetch|XMLHttpRequest|WebSocket|require|import)\s*\()rx"_q)) {
			return;
		}
		if (unsupported(uR"rx(\binu\s*\.\s*(?!(?:ui|icons|info|Message|PluginError|RpcError|toSimpleDialogId|toMarkedDialogId|account|accounts|withCurrentAccount|onUnload|registerSettings|registerGlobalAction|registerChatAction|registerProfileAction|registerMessageAction|onNewMessage|onMessageEdited|interceptSendMessage)\b)\w+)rx"_q)
			|| unsupported(uR"rx(\binu\s*\.\s*ui\s*\.\s*(?!(?:toast|bulletin|header|separator|check|select|input|button|settingsPage)\b)\w+)rx"_q)
			|| unsupported(uR"rx((?m)^\s*(?:import|export)\s+)rx"_q)
			|| unsupported(uR"rx(\b(?:account|inu\.account\([^)]*\))\s*\.\s*(?!(?:id|userId|isCurrent|previewMessage)\b)\w+)rx"_q)) {
			return;
		}
		if (!package.read && unsupported(uR"rx(\b(?:onNewMessage|onMessageEdited)\s*\()rx"_q)) return;
		if (!package.command && unsupported(uR"rx(\binterceptSendMessage\s*\()rx"_q)) return;
	}
}

std::optional<Package> Parse(const QByteArray &bytes) {
	if (bytes.isEmpty() || bytes.size() > kMaxBytes
		|| !bytes.isValidUtf8() || bytes.contains('\0') || bytes.startsWith("\xEF\xBB\xBF")) {
		return std::nullopt;
	}
	auto package = Package();
	if (bytes.trimmed().startsWith('[')) {
		const auto preview = ParseEnvelope(bytes);
		if (!preview) return std::nullopt;
		package = *preview;
	} else {
		package.source = QString::fromUtf8(bytes);
		package.bytes = bytes;
		const auto &source = package.source;
		if (source.contains(u"==InuPlugin=="_q)) {
			const auto start = source.indexOf(u"==InuPlugin=="_q);
			const auto end = source.indexOf(u"==/InuPlugin=="_q, start);
			if (end < 0 || end > 16384) return std::nullopt;
			const auto header = source.mid(start, end - start);
			static const auto directive = QRegularExpression(
				uR"rx((?m)^[ \t]*//[ \t]*@([\w-]+)[ \t]+([^\r\n]+))rx"_q);
			auto matches = directive.globalMatch(header);
			auto name = QString();
			while (matches.hasNext()) {
				const auto match = matches.next();
				const auto key = match.captured(1).toLower();
				const auto value = match.captured(2).trimmed();
				auto list = package.header.value(key).toArray();
				if (list.size() < 16) {
					list.append(value.left(200));
					package.header.insert(key, list);
				}
				if (key == u"name"_q) name = value;
				if (key == u"id"_q) package.id = value;
				if (key == u"version"_q) package.version = value;
				if (key == u"plugin-api"_q && value != u"1"_q) {
					package.unsupported = u"@plugin-api "_q + value.left(20);
				}
				if (key != u"grant"_q) continue;
				for (const auto &part : value.split(u',')) {
					const auto grant = part.simplified();
					if (grant == u"onUpdate(new_message)"_q
						|| grant == u"onUpdate(edit_message)"_q
						|| grant == u"onUpdate"_q) {
						package.read = true;
					} else if (grant == u"interceptSendMessage"_q) {
						package.command = true;
					} else if (grant != u"none"_q && !grant.isEmpty()) {
						package.unsupported = u"@grant "_q + grant.left(80);
					}
				}
			}
			if (name.isEmpty()) return std::nullopt;
			if (package.id.isEmpty()) {
				package.id = u"inu."_q + QString::fromLatin1(
					QCryptographicHash::hash(name.toUtf8(), QCryptographicHash::Sha256).toHex().left(16));
			}
		} else {
			package.python = true;
			static const auto meta = QRegularExpression(
				uR"rx((?m)^__(id|name|version)__[ \t]*(?::[ \t]*str[ \t]*)?=[ \t]*(['"])([^\r\n'"]+)\2)rx"_q);
			auto matches = meta.globalMatch(source);
			auto named = false;
			while (matches.hasNext()) {
				const auto match = matches.next();
				const auto key = match.captured(1);
				if (key == u"id"_q) package.id = match.captured(3);
				if (key == u"version"_q) package.version = match.captured(3);
				if (key == u"name"_q) named = true;
			}
			if (!named || !QRegularExpression(uR"(\A[A-Za-z][A-Za-z0-9_-]{1,31}\z)"_q)
					.match(package.id).hasMatch()) {
				return std::nullopt;
			}
		}
		if (!QRegularExpression(uR"(\A[A-Za-z0-9_.-]{1,100}\z)"_q).match(package.id).hasMatch()
			|| !QRegularExpression(uR"(\A[A-Za-z0-9_.+ -]{0,40}\z)"_q).match(package.version).hasMatch()) {
			return std::nullopt;
		}
	}
	CheckCompatibility(package);
	return package;
}

QByteArray ReadPackage(const FileDialog::OpenResult &result) {
	if (result.paths.size() != 1 || !result.remoteContent.isEmpty()) {
		return {};
	}
	const auto path = QDir::fromNativeSeparators(result.paths.front());
	if (path.mid(1, 2) != u":/"_q || path.indexOf(u':', 2) >= 0
		|| !QRegularExpression(uR"((?i)\.(?:json|inu\.js|plugin|py)\z)"_q).match(path).hasMatch()) {
		return {};
	}
	const auto info = QFileInfo(path);
	auto file = QFile(path);
	if (!info.isFile() || info.isSymLink() || info.size() > kMaxBytes
		|| !file.open(QIODevice::ReadOnly | QIODevice::Unbuffered)
		|| file.isSequential()) {
		return {};
	}
	const auto bytes = file.read(kMaxBytes + 1);
	return (file.error() == QFile::NoError && file.atEnd()
		&& bytes.size() == file.size()) ? bytes : QByteArray();
}

std::optional<Registry> Load(not_null<Main::Session*> session) {
	const auto bytes = ::Entiny::Vault::ReadChecked(session->local(), kRegistry);
	if (!bytes) {
		return std::nullopt;
	}
	auto result = Registry{ *bytes, {} };
	if (bytes->isEmpty()) {
		return result;
	}
	const auto entries = QJsonDocument::fromJson(*bytes).array();
	if (entries.isEmpty() || entries.size() > kMaxPackages) {
		return std::nullopt;
	}
	for (const auto &entry : entries) {
		const auto row = entry.toArray();
		if (row.size() != 2 || !row[0].isBool() || !row[1].isString()) {
			return std::nullopt;
		}
		auto package = Parse(row[1].toString().toUtf8());
		if (!package || result.packages.contains(package->id)) {
			return std::nullopt;
		}
		result.packages.insert(package->id, *package);
	}
	return result;
}

bool Save(not_null<Main::Session*> session, const Registry &registry) {
	using namespace ::Entiny::Vault;
	const auto &local = session->local();
	if (registry.packages.size() > kMaxPackages
		|| ReadChecked(local, kRegistry) != registry.original) {
		return false;
	}
	auto rows = QJsonArray();
	for (const auto &package : registry.packages) {
		rows.append(QJsonArray{ false, QString::fromUtf8(package.bytes) });
	}
	auto bytes = QByteArray();
	if (rows.isEmpty()) {
		Remove(local, kRegistry);
	} else {
		bytes = QJsonDocument(rows).toJson(QJsonDocument::Compact);
		Write(local, kRegistry, bytes);
		::Storage::details::Sync();
	}
	return ReadChecked(local, kRegistry) == bytes;
}

struct ScanResult {
	QString text;
	bool high = false;
};

ScanResult Scan(const QString &source) {
	auto result = ScanResult();
	const auto check = [&](const QString &pattern, const QString &label, bool high) {
		if (QRegularExpression(pattern).match(source).hasMatch()) {
			result.high |= high;
			result.text += u"\n"_q + (high
				? tr::lng_entiny_plugins_high(tr::now)
				: tr::lng_entiny_plugins_medium(tr::now)) + u" — "_q + label;
		}
	};
	check(uR"re(\b(?:eval|Function|import|require)\s*\(|\bconstructor\s*\()re"_q,
		tr::lng_entiny_plugins_code(tr::now), true);
	check(uR"re(\b(?:child_process|spawn|spawnSync|execSync|execFile|Deno\.Command|WScript\.Shell|ShellExecuteW?|CreateProcessW?)\b)re"_q,
		tr::lng_entiny_plugins_process(tr::now), true);
	check(uR"re((?i)\b(?:http|ws)://|(?:https|wss)://(?:[^\s/'"<>@]+@|discord(?:app)?\.com/api/webhooks|api\.telegram\.org/bot|webhook\.site/))re"_q,
		tr::lng_entiny_plugins_url(tr::now), true);
	check(uR"re((?:\\(?:x[0-9a-fA-F]{2}|u[0-9a-fA-F]{4})){8,})re"_q,
		tr::lng_entiny_plugins_hidden(tr::now), true);
	check(uR"re(\b(?:fetch|XMLHttpRequest|WebSocket|sendBeacon|axios|undici)\b|['"](?:node:)?(?:https?|net|tls|dgram|dns)['"])re"_q,
		tr::lng_entiny_plugins_network(tr::now), false);
	check(uR"re(['"](?:node:)?fs(?:/promises)?['"]|\b(?:fs|Deno|Bun)\s*\.\s*(?:promises|file|write|read|open|remove|unlink|mkdir)\w*)re"_q,
		tr::lng_entiny_plugins_files(tr::now), false);
	check(uR"re([A-Za-z0-9+/_-]{4096,})re"_q,
		tr::lng_entiny_plugins_blob(tr::now), false);
	result.text = u"\n\n"_q + tr::lng_entiny_plugins_scan(tr::now) + (result.text.isEmpty()
		? u"\n"_q + tr::lng_entiny_plugins_none(tr::now)
		: result.text);
	return result;
}

void ShowList(not_null<Window::SessionController*> controller);

void Review(
		not_null<Ui::GenericBox*> box,
		const Owner &owner,
		const Registry &registry,
		const Package &package,
		bool importing) {
	namespace Engine = ::Entiny::Plugins;
	box->setTitle(tr::lng_entiny_plugins_list());
	box->setWidth(st::boxWideWidth);
	const auto scan = Scan(package.source);
	const auto active = !importing && owner.session && Engine::Active(owner.session.get(), package);
	auto info = package.id + u"  "_q + package.version + u"\n"_q
		+ (package.python ? u"exteraGram · Python"_q : u"inuGram · JavaScript"_q)
		+ u"\n\n"_q + tr::lng_entiny_plugins_about(tr::now);
	if (package.read) info += u"\n"_q + tr::lng_entiny_plugins_read(tr::now);
	if (package.command) info += u"\n"_q + tr::lng_entiny_plugins_command(tr::now);
#ifndef ENTINY_PLUGIN_BUNDLE
	const auto problem = tr::lng_entiny_plugins_unavailable(tr::now);
#else
	const auto problem = package.unsupported;
#endif
	if (!problem.isEmpty()) {
		info += u"\n\n"_q + tr::lng_entiny_plugins_unsupported(tr::now) + u" "_q + problem;
	}
	const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
		box, info + scan.text, st::boxLabel));
	label->setBreakEverywhere(true);
	const auto consent = (importing && scan.high) ? box->addRow(object_ptr<Ui::Checkbox>(
		box, tr::lng_entiny_plugins_consent(tr::now), false)) : nullptr;
	const auto selected = (importing || !problem.isEmpty()) ? nullptr : box->addRow(
		object_ptr<Ui::Checkbox>(box, tr::lng_entiny_plugins_enabled(tr::now), active));
	const auto remove = importing ? nullptr : box->addRow(
		object_ptr<Ui::Checkbox>(box, tr::lng_box_remove()));
	box->addButton(tr::lng_settings_save(), [=] {
		const auto strong = owner.get();
		if (!strong || !box->isBoxShown()) return;
		if (consent && !consent->checked()) {
			strong->showToast(tr::lng_entiny_plugins_required(tr::now));
			return;
		}
		const auto session = &strong->session();
		const auto removing = remove && remove->checked();
		if (importing || removing) {
			auto next = registry;
			if (removing) next.packages.remove(package.id);
			else next.packages.insert(package.id, package);
			if (!Save(session, next)) {
				strong->showToast(tr::lng_entiny_plugins_error(tr::now));
				return;
			}
			const auto i = registry.packages.constFind(package.id);
			if (i != registry.packages.cend()) {
				Engine::Stop(session, *i, removing || i->bytes != package.bytes);
			}
		} else if (selected && selected->checked() != active) {
			if (::Entiny::Vault::ReadChecked(session->local(), kRegistry) != registry.original) {
				strong->showToast(tr::lng_entiny_plugins_error(tr::now));
				return;
			}
			if (selected->checked()) Engine::Run(session, package);
			else Engine::Stop(session, package, false);
		}
		const auto guard = owner;
		box->closeBox();
		if (const auto live = guard.get()) ShowList(live);
	});
	if (active) {
		box->addButton(tr::lng_entiny_plugins_controls(), [=] {
			if (const auto strong = owner.get()) Engine::Controls(strong, package);
		});
	}
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void ShowList(not_null<Window::SessionController*> controller) {
	const auto owner = Owner{ controller, &controller->session() };
	if (!owner.get()) {
		return;
	}
	const auto registry = Load(&controller->session());
	if (!registry) {
		controller->showToast(tr::lng_entiny_plugins_error(tr::now));
		return;
	}
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto current = owner.get();
		if (!current) return;
		auto options = std::vector<QString>{ tr::lng_entiny_plugins_add(tr::now) };
		for (const auto &package : registry->packages) {
			const auto active = ::Entiny::Plugins::Active(&current->session(), package);
			options.push_back((active ? u"[+] "_q : QString())
				+ package.id + u"  "_q + package.version);
		}
		SingleChoiceBox(box, {
			.title = tr::lng_entiny_plugins_list(),
			.options = options,
			.initialSelection = -1,
			.callback = [=](int index) {
				const auto strong = owner.get();
				if (!strong) {
					return;
				}
				if (index > 0) {
					const auto package = registry->packages.values().at(index - 1);
					strong->show(Box(Review, owner, *registry, package, false));
					return;
				}
				FileDialog::GetOpenPath(
					Core::App().getFileDialogParent(),
					tr::lng_entiny_plugins_add(tr::now),
					u"inuGram, exteraGram, JSON (*.inu.js *.plugin *.py *.json)"_q,
					[=](FileDialog::OpenResult &&result) {
						const auto live = owner.get();
						if (!live) {
							return;
						}
						const auto package = Parse(ReadPackage(result));
						if (!package || (registry->packages.size() >= kMaxPackages
							&& !registry->packages.contains(package->id))) {
							live->showToast(tr::lng_entiny_plugins_error(tr::now));
							return;
						}
						live->show(Box(Review, owner, *registry, *package, true));
					});
			},
		});
	}));
}

}

void BuildPlugins(Builder::SectionBuilder &builder) {
	const auto controller = builder.controller();
	auto &toggle = ::Entiny::Config::DesktopPlugins;
	AddEntinyToggle(builder, u"entiny/plugins"_q, tr::lng_entiny_plugins(), toggle);
	builder.addButton({
		.id = u"entiny/plugins-list"_q,
		.title = tr::lng_entiny_plugins_list(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] { ShowList(controller); },
		.shown = toggle.value(),
	});
}

}
