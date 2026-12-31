#include "entiny/plugins/entiny_runtime.h"

#include "base/weak_ptr.h"
#include "core/version.h"
#include "data/data_changes.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/plugins/entiny_worker.h"
#include "entiny/vault/entiny_vault.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "scheme.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_widgets.h"

#include <QtCore/QCryptographicHash>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QPointer>
#include <QtCore/QTimer>
#include <rpl/rpl.h>
#include <algorithm>
#include <deque>
#include <map>
#include <memory>
#include <vector>

namespace Entiny::Plugins {
namespace {

using Json = QJsonObject;
using Controller = Window::SessionController;
using WeakWindow = base::weak_ptr<Controller>;
constexpr auto kMaxReply = 131072;
constexpr auto kMaxState = 32768;
constexpr auto kMaxPending = 32;

QString StateKey(const Script &script) {
	return u"plugin_state_"_q + QString::fromLatin1(
		QCryptographicHash::hash(script.bytes, QCryptographicHash::Sha256).toHex());
}

qint64 Marked(PeerId id) {
	if (const auto user = peerToUser(id)) return qint64(user.bare);
	if (const auto chat = peerToChat(id)) return -qint64(chat.bare);
	return -1000000000000LL - qint64(peerToChannel(id).bare);
}

bool CanShare(not_null<HistoryItem*> item) {
	const auto allowed = [](not_null<PeerData*> peer) {
		return !peer->isNotificationsUser() && !peer->isVerifyCodes();
	};
	return item->isRegular() && !item->isScheduled() && !item->isService()
		&& allowed(item->history()->peer) && allowed(item->from());
}

Json Snapshot(not_null<HistoryItem*> item) {
	const auto edited = item->Get<HistoryMessageEdited>();
	return {
		{ u"_"_q, u"message"_q },
		{ u"dialogId"_q, Marked(item->history()->peer->id) },
		{ u"topicId"_q, qint64(item->topicRootId().bare) },
		{ u"senderId"_q, Marked(item->from()->id) },
		{ u"id"_q, qint64(item->id.bare) },
		{ u"out"_q, item->out() },
		{ u"date"_q, qint64(item->date()) },
		{ u"editDate"_q, edited ? qint64(edited->date) : qint64(0) },
		{ u"replyToMessageId"_q, qint64(item->replyToId().bare) },
		{ u"message"_q, item->originalText().text.left(16384) },
	};
}

QString Label(const QJsonValue &value) {
	auto text = value.toString().left(160).simplified();
	for (auto &ch : text) {
		if (ch.category() == QChar::Other_Format || !ch.unicode()) ch = u' ';
	}
	return text;
}

class Plugin final : public QObject {
public:
	Plugin(not_null<Main::Session*> session, const Script &script)
	: id(script.id)
	, key(StateKey(script))
	, _session(session)
	, _allowRead(script.read)
	, _allowCommand(script.command) {
		auto &process = _worker.process;
		_timer.setSingleShot(true);
		connect(&_timer, &QTimer::timeout, this, [=, this] { fail(); });
		connect(&process, &QProcess::readyReadStandardOutput, this, [=, this] {
			consume();
		});
		connect(&process, &QProcess::readyReadStandardError, this, [=, this] {
			if (!_worker.process.readAllStandardError().isEmpty()) fail();
		});
		connect(&process, &QProcess::finished, this, [=, this] { fail(); });
		const auto saved = Vault::ReadChecked(session->local(), key);
		if (!saved || saved->size() > kMaxState || !_worker.start(script.python)) {
			fail();
			return;
		}
		_state = QJsonDocument::fromJson(*saved).object();
		auto slot = 0;
		for (const auto &entry : session->domain().accounts()) {
			if (entry.account.get() == &session->account()) slot = entry.index;
		}
		enqueue({
			{ u"op"_q, u"load"_q },
			{ u"id"_q, id },
			{ u"source"_q, script.source },
			{ u"slot"_q, slot },
			{ u"userId"_q, qint64(session->userId().bare) },
			{ u"appVersion"_q, QString::fromLatin1(AppVersionStr) },
			{ u"layer"_q, int(MTP::details::kCurrentLayer) },
			{ u"language"_q, Lang::GetInstance().id() },
			{ u"header"_q, script.header },
			{ u"preview"_q, script.preview },
			{ u"grants"_q, Json{ { u"read"_q, script.read }, { u"command"_q, script.command } } },
			{ u"state"_q, _state },
		}, [=, this](const Json &) {
			toast(tr::lng_entiny_plugins_started(tr::now));
		});
	}

	~Plugin() {
		auto &process = _worker.process;
		process.disconnect();
		if (active && process.state() == QProcess::Running) {
			process.write("{\"op\":\"unload\",\"api\":1,\"seq\":0}\n");
			process.closeWriteChannel();
			if (process.waitForFinished(60)) {
				const auto last = process.readAllStandardOutput().trimmed().split('\n').last();
				const auto reply = QJsonDocument::fromJson(last).object();
				if (reply.value(u"api"_q).toInt() == 1
					&& reply.value(u"seq"_q).toInt(-1) == 0
					&& reply.value(u"state"_q).isObject()) {
					saveState(reply.value(u"state"_q).toObject());
				}
			}
		}
	}

	bool enqueue(Json event, Fn<void(const Json&)> done = nullptr) {
		if (!active || _queue.size() >= kMaxPending) return false;
		event.insert(u"api"_q, 1);
		event.insert(u"seq"_q, ++_seq);
		_queue.push_back({ std::move(event), std::move(done) });
		if (_queue.size() == 1) pump();
		return true;
	}

	void toast(const QString &message) {
		if (_session->windows().empty()) return;
		if (const auto window = _session->tryResolveWindow()) {
			window->showToast(id + u" · "_q + message);
		}
	}

	const QString id;
	const QString key;
	bool active = true;
	bool ready = false;
	bool read = false;
	bool command = false;
	bool settings = false;
	QJsonArray places;

private:
	void pump() {
		const auto bytes = QJsonDocument(_queue.front().event).toJson(QJsonDocument::Compact) + '\n';
		_timer.start(ready ? 750 : 3000);
		if (_worker.process.write(bytes) != bytes.size()) fail();
	}

	void fail() {
		if (!active) return;
		active = false;
		_timer.stop();
		_queue.clear();
		if (_worker.process.state() != QProcess::NotRunning) _worker.process.kill();
		toast(tr::lng_entiny_plugins_failed(tr::now));
	}

	bool saveState(const Json &state) {
		if (state == _state) return true;
		const auto bytes = QJsonDocument(state).toJson(QJsonDocument::Compact);
		if (bytes.size() > kMaxState) return false;
		Vault::Write(_session->local(), key, bytes);
		_state = state;
		return true;
	}

	void consume() {
		if (!active) return;
		_output += _worker.process.readAllStandardOutput();
		if (_output.size() > kMaxReply || _queue.empty()) return fail();
		const auto end = _output.indexOf('\n');
		if (end < 0) return;
		if (end + 1 != _output.size()) return fail();
		const auto result = QJsonDocument::fromJson(_output).object();
		_output.clear();
		if (result.value(u"api"_q).toInt() != 1
			|| result.value(u"seq"_q) != _queue.front().event.value(u"seq"_q)
			|| !result.value(u"state"_q).isObject()) {
			return fail();
		}
		_timer.stop();
		if (!saveState(result.value(u"state"_q).toObject())) return fail();
		ready = true;
		places = result.value(u"places"_q).toArray();
		settings = result.value(u"settings"_q).toBool();
		read = _allowRead && result.value(u"read"_q).toBool();
		command = _allowCommand && result.value(u"command"_q).toBool();
		const auto notice = Label(result.value(u"toast"_q));
		if (!notice.isEmpty()) toast(notice);
		auto done = std::move(_queue.front().done);
		_queue.pop_front();
		if (!_queue.empty()) pump();
		if (done && active) done(result);
	}

	struct Pending {
		Json event;
		Fn<void(const Json&)> done;
	};

	const not_null<Main::Session*> _session;
	const bool _allowRead;
	const bool _allowCommand;
	Worker _worker;
	QTimer _timer;
	QByteArray _output;
	Json _state;
	int _seq = 0;
	std::deque<Pending> _queue;
};

struct Store {
	explicit Store(not_null<Main::Session*> session) {
		Config::DesktopPlugins.changes() | rpl::on_next([=, this] {
			plugins.clear();
		}, lifetime);
		session->data().newItemAdded() | rpl::on_next([=, this](not_null<HistoryItem*> item) {
			if (plugins.empty() || !CanShare(item) || item->originalText().text.isEmpty()) {
				return;
			}
			for (const auto &[id, plugin] : plugins) {
				if (plugin->active && plugin->read) {
					plugin->enqueue({ { u"op"_q, u"message"_q }, { u"message"_q, Snapshot(item) } });
				}
			}
		}, lifetime);
		session->changes().messageUpdates(
			Data::MessageUpdate::Flag::Edited
		) | rpl::on_next([=, this](const Data::MessageUpdate &update) {
			const auto item = update.item;
			if (plugins.empty() || !CanShare(item) || item->originalText().text.isEmpty()) {
				return;
			}
			for (const auto &[id, plugin] : plugins) {
				if (plugin->active && plugin->read) {
					plugin->enqueue({ { u"op"_q, u"edit"_q }, { u"message"_q, Snapshot(item) } });
				}
			}
		}, lifetime);
	}

	void save() {
		plugins.clear();
	}

	std::map<QString, std::unique_ptr<Plugin>> plugins;
	std::weak_ptr<void> running;
	rpl::lifetime lifetime;
};

Store *Lookup(not_null<Main::Session*> session) {
	return Config::DesktopPlugins.current() ? Vault::FindForSession<Store>(session) : nullptr;
}

Plugin *Find(not_null<Main::Session*> session, const Script &script) {
	const auto store = Lookup(session);
	if (!store) return nullptr;
	const auto i = store->plugins.find(script.id);
	return (i != store->plugins.end() && i->second->active
		&& i->second->key == StateKey(script)) ? i->second.get() : nullptr;
}

void Choose(
		WeakWindow window,
		const QString &title,
		const std::vector<QString> &options,
		Fn<void(int)> callback) {
	if (!window) return;
	if (options.empty()) {
		window->showToast(tr::lng_entiny_plugins_empty(tr::now));
		return;
	}
	window->show(Box([=](not_null<Ui::GenericBox*> box) {
		SingleChoiceBox(box, {
			.title = rpl::single(title),
			.options = options,
			.initialSelection = -1,
			.callback = callback,
		});
	}));
}

void Menu(WeakWindow window, QPointer<Plugin> plugin, Json event) {
	if (!window || !plugin) return;
	event.insert(u"op"_q, u"menu"_q);
	plugin->enqueue(event, [=](const Json &reply) {
		if (!window || !plugin) return;
		auto labels = std::vector<QString>();
		auto keys = std::vector<QString>();
		for (const auto &item : reply.value(u"items"_q).toArray()) {
			const auto row = item.toObject();
			const auto label = Label(row.value(u"text"_q));
			if (label.isEmpty()) continue;
			labels.push_back(label);
			keys.push_back(row.value(u"key"_q).toString());
			if (labels.size() == 8) break;
		}
		Choose(window, plugin->id, labels, [=](int index) {
			if (!plugin || !window) return;
			auto click = event;
			click.insert(u"op"_q, u"click"_q);
			click.insert(u"key"_q, keys[index]);
			plugin->enqueue(click);
		});
	});
}

void SettingsPage(WeakWindow window, QPointer<Plugin> plugin) {
	if (!window || !plugin || !plugin->settings) return;
	plugin->enqueue({ { u"op"_q, u"settings"_q } }, [=](const Json &reply) {
		if (!window || !plugin) return;
		const auto rows = reply.value(u"items"_q).toArray();
		auto options = std::vector<QString>();
		for (const auto &item : rows) {
			const auto row = item.toObject();
			const auto kind = row.value(u"kind"_q).toString();
			const auto value = row.value(u"value"_q);
			auto label = Label(row.value(u"text"_q));
			if (kind == u"label"_q) {
				SettingsPage(window, plugin);
			} else if (kind == u"check"_q) {
				label = (value.toBool() ? u"[+] "_q : u"[–] "_q) + label;
			} else if (kind == u"select"_q) {
				label += u" · "_q + Label(row.value(u"items"_q).toArray().at(value.toInt()));
			} else if (value.isString()) {
				label += u" · "_q + Label(value);
			}
			options.push_back(label);
			if (options.size() == 40) break;
		}
		Choose(window, plugin->id, options, [=](int index) {
			if (!window || !plugin) return;
			const auto row = rows.at(index).toObject();
			const auto kind = row.value(u"kind"_q).toString();
			const auto title = Label(row.value(u"text"_q));
			const auto change = [=](QJsonValue value) {
				if (!window || !plugin) return;
				plugin->enqueue({
					{ u"op"_q, u"change"_q },
					{ u"revision"_q, reply.value(u"revision"_q) },
					{ u"index"_q, index },
					{ u"value"_q, value },
				}, [=](const Json &) { SettingsPage(window, plugin); });
			};
			if (kind == u"label"_q) {
				SettingsPage(window, plugin);
			} else if (kind == u"check"_q) {
				change(!row.value(u"value"_q).toBool());
			} else if (kind == u"button"_q) {
				change(QJsonValue());
			} else if (kind == u"select"_q) {
				auto choices = std::vector<QString>();
				for (const auto &entry : row.value(u"items"_q).toArray()) {
					choices.push_back(Label(entry));
					if (choices.size() == 100) break;
				}
				Choose(window, title, choices, [=](int value) { change(value); });
			} else if (kind == u"input"_q) {
				window->show(Box([=](not_null<Ui::GenericBox*> box) {
					box->setTitle(rpl::single(title));
					const auto input = box->addRow(object_ptr<Ui::InputField>(
						box, st::defaultInputField, Ui::InputField::Mode::SingleLine,
						rpl::single(title), row.value(u"value"_q).toString()));
					input->setMaxLength(1024);
					box->addButton(tr::lng_settings_save(), [=] {
						change(input->getLastText());
						box->closeBox();
					});
					box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
				}));
			}
		});
	});
}

struct Command : std::enable_shared_from_this<Command> {
	std::vector<QPointer<Plugin>> plugins;
	size_t index = 0;
	Json event;
	TextWithTags original;
	Fn<void(TextWithTags)> done;

	bool valid() const {
		return Config::DesktopPlugins.current()
			&& std::all_of(plugins.begin(), plugins.end(), [](const auto &plugin) {
				return plugin && plugin->active;
			});
	}

	void next(const QString &text) {
		if (!valid()) return;
		if (text.trimmed().isEmpty() || text.size() > 16384 || text.contains(u'\0')) return;
		if (index == plugins.size()) {
			done((text == original.text) ? original : TextWithTags{ text });
			return;
		}
		const auto plugin = plugins[index++];
		event.insert(u"text"_q, text);
		const auto self = shared_from_this();
		if (!plugin->enqueue(event, [=](const Json &reply) {
			if (reply.value(u"drop"_q).toBool()) {
				if (self->valid()) self->done({});
			} else {
				self->next(reply.value(u"text"_q).toString());
			}
		})) {
			plugin->toast(tr::lng_entiny_plugins_busy(tr::now));
		}
	}
};

}

void Run(not_null<Main::Session*> session, const Script &script) {
	if (!Config::DesktopPlugins.current() || !script.unsupported.isEmpty()
		|| !session->entinyReady() || Active(session, script)) {
		return;
	}
	auto &store = Vault::ForSession<Store>(session);
	store.plugins[script.id] = std::make_unique<Plugin>(session, script);
}

void Stop(not_null<Main::Session*> session, const Script &script, bool erase) {
	if (const auto store = Lookup(session)) store->plugins.erase(script.id);
	if (erase) Vault::Remove(session->local(), StateKey(script));
}

bool Active(not_null<Main::Session*> session, const Script &script) {
	return Find(session, script) != nullptr;
}

void Controls(not_null<Controller*> controller, const Script &script) {
	const auto window = WeakWindow(controller);
	const auto plugin = QPointer<Plugin>(Find(&controller->session(), script));
	if (!plugin) return;
	const auto settings = plugin->settings;
	const auto global = plugin->places.contains(u"global"_q);
	auto options = std::vector<QString>();
	if (settings) options.push_back(tr::lng_entiny_plugins_settings(tr::now));
	if (global) options.push_back(tr::lng_entiny_plugins_actions(tr::now));
	Choose(window, plugin->id, options, [=](int index) {
		if (!index && settings) SettingsPage(window, plugin);
		else Menu(window, plugin, { { u"place"_q, u"global"_q } });
	});
}

void AddMessageActions(
		not_null<Ui::PopupMenu*> menu,
		not_null<Controller*> controller,
		HistoryItem *item) {
	const auto store = Lookup(&controller->session());
	if (!store || !item || !CanShare(item)
		|| &item->history()->session() != &controller->session()) return;
	for (const auto &[id, entry] : store->plugins) {
		if (!entry->active || !entry->places.contains(u"message"_q)) continue;
		const auto plugin = QPointer<Plugin>(entry.get());
		const auto window = WeakWindow(controller);
		const auto fullId = item->fullId();
		menu->addAction(tr::lng_entiny_plugins(tr::now) + u" · "_q + id, [=] {
			if (!window || !plugin) return;
			const auto current = window->session().data().message(fullId);
			if (current && CanShare(current)) {
				Menu(window, plugin, {
					{ u"place"_q, u"message"_q },
					{ u"dialogId"_q, Marked(current->history()->peer->id) },
					{ u"topicId"_q, qint64(current->topicRootId().bare) },
					{ u"message"_q, Snapshot(current) },
				});
			}
		});
	}
}

void AddPeerActions(
		not_null<Controller*> controller,
		PeerData *peer,
		const Window::PeerMenuCallback &add,
		bool profile) {
	const auto store = Lookup(&controller->session());
	if (!store || !peer || &peer->session() != &controller->session()) return;
	const auto place = profile ? u"profile"_q : u"chat"_q;
	for (const auto &[id, entry] : store->plugins) {
		if (!entry->active || !entry->places.contains(place)) continue;
		const auto plugin = QPointer<Plugin>(entry.get());
		const auto window = WeakWindow(controller);
		const auto dialogId = Marked(peer->id);
		add(tr::lng_entiny_plugins(tr::now) + u" · "_q + id, [=] {
			Menu(window, plugin, { { u"place"_q, place }, { u"dialogId"_q, dialogId } });
		}, nullptr);
	}
}

bool InterceptCommand(
		not_null<Controller*> controller,
		not_null<PeerData*> peer,
		const TextWithTags &text,
		Fn<void(TextWithTags)> done) {
	const auto store = Lookup(&controller->session());
	if (!store || &peer->session() != &controller->session()
		|| text.text.isEmpty() || !u"./!"_q.contains(text.text.front())) {
		return false;
	}
	auto request = std::make_shared<Command>();
	for (const auto &[id, plugin] : store->plugins) {
		if (plugin->active && !plugin->ready) {
			controller->showToast(tr::lng_entiny_plugins_busy(tr::now));
			return true;
		}
		if (plugin->active && plugin->command) request->plugins.emplace_back(plugin.get());
	}
	if (request->plugins.empty()) return false;
	if (!store->running.expired()) {
		controller->showToast(tr::lng_entiny_plugins_busy(tr::now));
		return true;
	}
	store->running = request;
	request->original = text;
	request->done = std::move(done);
	request->event = {
		{ u"op"_q, u"command"_q },
		{ u"dialogId"_q, Marked(peer->id) },
		{ u"peerType"_q, peer->isUser() ? u"user"_q : peer->isBroadcast() ? u"broadcast"_q : u"group"_q },
	};
	request->next(text.text);
	return true;
}

}
