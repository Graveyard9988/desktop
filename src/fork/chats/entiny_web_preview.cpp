#include "entiny/chats/entiny_web_preview.h"

#include "apiwrap.h"
#include "chat_helpers/compose/compose_show.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "data/data_web_page.h"
#include "entiny/config/entiny_config.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>

namespace Entiny::WebPreview {
namespace {

constexpr auto kKey = "web_preview_replacements";

struct Replacement {
	QString pattern;
	QString replacement;
};

[[nodiscard]] std::vector<Replacement> Defaults() {
	return {
		{ uR"((?:x|twitter)\.com/(.*))"_q, u"fixupx.com/$1"_q },
		{ uR"((?:www)?\.instagram\.com/(.*))"_q, u"kkclip.com/$1"_q },
		{ uR"((vm|vt|www)\.tiktok\.com/(.*))"_q, u"$1.kktiktok.com/$2"_q },
		{ uR"((?:www\.)?reddit\.com/(.*))"_q, u"vxreddit.com/$1"_q },
		{ uR"(bsky\.app/(.*))"_q, u"fxbsky.app/$1"_q },
		{ uR"(www\.pixiv\.net/(.*))"_q, u"www.phixiv.net/$1"_q },
		{ uR"((?:www\.|m\.|mbasic\.)?facebook\.com/(.*))"_q, u"facebed.com/$1"_q },
	};
}

[[nodiscard]] QString Serialize(const std::vector<Replacement> &list) {
	auto lines = QStringList();
	for (const auto &entry : list) {
		lines.push_back(entry.pattern + u" => "_q + entry.replacement);
	}
	return lines.join(u'\n');
}

[[nodiscard]] std::vector<Replacement> Parse(const QString &text) {
	auto result = std::vector<Replacement>();
	for (const auto &line : text.split(u'\n')) {
		const auto trimmed = line.trimmed();
		if (trimmed.isEmpty()) {
			continue;
		}
		const auto split = trimmed.indexOf(u" => "_q);
		if (split <= 0) {
			continue;
		}
		result.push_back({
			trimmed.left(split),
			trimmed.mid(split + 4),
		});
	}
	return result;
}

[[nodiscard]] std::vector<Replacement> Load() {
	const auto stored = Entiny::StoredList(QString::fromLatin1(kKey));
	if (stored.isEmpty()) {
		return Defaults();
	}
	auto result = std::vector<Replacement>();
	for (const auto &value : stored) {
		const auto object = value.toObject();
		const auto pattern = object.value(u"p"_q).toString();
		const auto replacement = object.value(u"r"_q).toString();
		if (!pattern.isEmpty()) {
			result.push_back({ pattern, replacement });
		}
	}
	return result.empty() ? Defaults() : result;
}

void Save(const std::vector<Replacement> &list) {
	auto array = QJsonArray();
	for (const auto &entry : list) {
		array.push_back(QJsonObject{
			{ u"p"_q, entry.pattern },
			{ u"r"_q, entry.replacement },
		});
	}
	Entiny::StoreList(QString::fromLatin1(kKey), array);
}

} // namespace

QString Apply(const QString &url) {
	if (!Config::WebPreviewReplacements.current() || url.isEmpty()) {
		return url;
	}
	for (const auto &entry : Load()) {
		auto expression = QRegularExpression(
			u"(?<=https?://|\\s|^)"_q + entry.pattern);
		if (!expression.isValid()) {
			continue;
		}
		if (expression.match(url).hasMatch()) {
			auto replacement = entry.replacement;
			replacement.replace(u'$', u'\\');
			auto result = url;
			result.replace(expression, replacement);
			return result;
		}
	}
	return url;
}

QString ApplyText(const QString &text) {
	if (!Config::WebPreviewReplacements.current()
		|| !Config::WebPreviewReplaceOnPaste.current()
		|| text.isEmpty()) {
		return text;
	}
	static const auto urls = QRegularExpression(
		uR"((https?://[^\s]+))"_q);
	auto result = text;
	auto offset = 0;
	auto matches = urls.globalMatch(text);
	while (matches.hasNext()) {
		const auto match = matches.next();
		const auto original = match.captured(1);
		const auto replaced = Apply(original);
		if (replaced != original) {
			result.replace(match.capturedStart(1) + offset, original.size(), replaced);
			offset += replaced.size() - original.size();
		}
	}
	return result;
}

void Edit(not_null<Ui::GenericBox*> box) {
	box->setTitle(tr::lng_entiny_web_preview_replacements());
	box->setWidth(st::boxWideWidth);
	box->addRow(object_ptr<Ui::FlatLabel>(
		box,
		tr::lng_entiny_web_preview_replacements_info(),
		st::boxLabel));
	const auto input = box->addRow(object_ptr<Ui::InputField>(
		box,
		st::defaultInputField,
		Ui::InputField::Mode::MultiLine,
		tr::lng_entiny_web_preview_replacements_hint(),
		Serialize(Load())));
	box->addButton(tr::lng_settings_save(), [=] {
		Save(Parse(input->getLastText()));
		box->closeBox();
	});
	box->addLeftButton(tr::lng_entiny_web_preview_replacements_reset(), [=] {
		Entiny::StoreList(QString::fromLatin1(kKey), QJsonArray());
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

void Refetch(not_null<HistoryItem*> item) {
	const auto media = item->media();
	const auto page = media ? media->webpage() : nullptr;
	if (!page || page->url.isEmpty()) {
		return;
	}
	const auto session = &item->history()->session();
	const auto id = item->fullId();
	const auto url = Apply(page->url);
	session->api().request(MTPmessages_GetWebPage(
		MTP_string(url),
		MTP_int(0)
	)).done([=](const MTPmessages_WebPage &result) {
		const auto &data = result.data();
		session->data().processUsers(data.vusers());
		session->data().processChats(data.vchats());
		session->data().processWebpage(data.vwebpage());
		if (const auto item = session->data().message(id)) {
			session->data().requestItemViewRefresh(item);
			session->data().requestItemResize(item);
		}
	}).send();
}

void AddRefetchAction(
		not_null<Ui::PopupMenu*> menu,
		std::shared_ptr<ChatHelpers::Show> show,
		HistoryItem *item) {
	if (!item || !item->media() || !item->media()->webpage()) {
		return;
	}
	const auto id = item->fullId();
	menu->addAction(tr::lng_entiny_refetch_web_preview(tr::now), [=] {
		if (show && show->valid()) {
			if (const auto item = show->session().data().message(id)) {
				Refetch(item);
			}
		}
	}, &st::menuIconRestore);
}

} // namespace Entiny::WebPreview
