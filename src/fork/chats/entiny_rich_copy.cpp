#include "entiny/chats/entiny_rich_copy.h"

#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "history/history.h"
#include "history/history_item.h"
#include "iv/editor/iv_editor_session.h"
#include "iv/iv_rich_message_serializer.h"
#include "iv/iv_rich_page.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/text/text_entity.h"
#include "window/window_session_controller.h"

#include <crl/crl_on_main.h>

namespace Entiny::RichCopy {
namespace {

[[nodiscard]] bool HasRich(const HistoryItemsList &items) {
	for (const auto &item : items) {
		if (item->richPage()) {
			return true;
		}
	}
	return false;
}

[[nodiscard]] TextWithTags Tags(const TextWithEntities &text) {
	return { text.text, TextUtilities::ConvertEntitiesToTextTags(text.entities) };
}

[[nodiscard]] FullMsgId SendPlain(
		not_null<Main::Session*> session,
		const TextWithEntities &text,
		Api::SendAction action) {
	const auto localId = session->data().nextLocalMessageId();
	const auto peerId = action.history->peer->id;
	auto message = Api::MessageToSend(std::move(action));
	message.textWithTags = Tags(text);
	session->api().sendMessage(std::move(message), localId);
	return FullMsgId(peerId, localId);
}

[[nodiscard]] FullMsgId SendText(
		not_null<Main::Session*> session,
		not_null<HistoryItem*> item,
		Api::SendAction action) {
	const auto page = item->richPage();
	if (!page) {
		return {};
	}
	return SendPlain(session, Iv::FlattenRichPageToSimpleText(*page), std::move(action));
}

[[nodiscard]] FullMsgId SendRich(
		not_null<Main::Session*> session,
		not_null<HistoryItem*> item,
		Api::SendAction action) {
	const auto page = item->fullRichPage()
		? item->fullRichPage()
		: item->richPage();
	if (!page) {
		return {};
	}
	const auto serialized = Iv::SerializeInputRichMessage(
		session,
		*page,
		Iv::SerializeInputRichMessageMode::FinalSubmit);
	if (serialized.status != Iv::SerializeInputRichMessageStatus::Success
		|| !serialized.value) {
		return SendText(session, item, std::move(action));
	}
	return session->api().sendRichMessage(
		page,
		Iv::FlattenRichPageSummary(page),
		*serialized.value,
		std::move(action));
}

[[nodiscard]] FullMsgId SendMedia(
		not_null<HistoryItem*> item,
		Api::SendAction action,
		bool hideCaption) {
	const auto media = item->media();
	if (!media || !action.history) {
		return {};
	}
	const auto session = &action.history->session();
	const auto localId = session->data().nextLocalMessageId();
	const auto peerId = action.history->peer->id;
	auto message = Api::MessageToSend(std::move(action));
	if (!hideCaption) {
		message.textWithTags = Tags(item->originalText());
	}
	if (const auto document = media->document(); document && !media->webpage()) {
		Api::SendExistingDocument(
			std::move(message),
			document,
			localId,
			item->fullId());
		return FullMsgId(peerId, localId);
	} else if (const auto photo = media->photo()) {
		Api::SendExistingPhoto(
			std::move(message),
			photo,
			localId,
			item->fullId());
		return FullMsgId(peerId, localId);
	}
	return {};
}

[[nodiscard]] bool HasSendableMedia(not_null<HistoryItem*> item) {
	const auto media = item->media();
	return media
		&& ((media->document() && !media->webpage()) || media->photo());
}

[[nodiscard]] MessageIdsList SendAll(
		not_null<Main::Session*> session,
		const HistoryItemsList &items,
		const Api::SendAction &action,
		Data::ForwardOptions options,
		bool asText) {
	const auto hideCaption = (options == Data::ForwardOptions::NoNamesAndCaptions);
	auto ids = MessageIdsList();
	for (const auto &item : items) {
		auto copy = action;
		copy.history = action.history;
		auto id = FullMsgId();
		if (hideCaption && HasSendableMedia(item)) {
			id = SendMedia(item, std::move(copy), true);
		} else if (item->richPage()) {
			if (asText || !Iv::Editor::CanAuthorRichMessages(session)) {
				id = SendText(session, item, std::move(copy));
			} else {
				id = SendRich(session, item, std::move(copy));
			}
		} else if (HasSendableMedia(item)) {
			id = SendMedia(item, std::move(copy), hideCaption);
		} else {
			id = SendPlain(session, item->originalText(), std::move(copy));
		}
		if (id) {
			ids.push_back(id);
		}
	}
	return ids;
}

void NotifySent(
		Fn<void(const MessageIdsList &)> sentCallback,
		MessageIdsList ids) {
	if (!sentCallback) {
		return;
	}
	crl::on_main([sentCallback = std::move(sentCallback), ids = std::move(ids)] {
		sentCallback(ids);
	});
}

}

bool Forward(
		not_null<ApiWrap*> api,
		Data::ResolvedForwardDraft &&draft,
		Api::SendAction action,
		FnMut<void()> &&successCallback,
		Fn<void(const MessageIdsList &)> sentCallback,
		MessageIdsList *copied) {
	if (!Config::RichPostForwardCopy.current()
		|| draft.options == Data::ForwardOptions::PreserveInfo
		|| action.options.scheduled
		|| !HasRich(draft.items)
		|| !action.history) {
		return false;
	}
	const auto session = &api->session();
	const auto items = draft.items;
	const auto options = draft.options;
	const auto callback = std::make_shared<FnMut<void()>>(std::move(successCallback));
	const auto finish = [callback] {
		if (auto success = std::move(*callback)) {
			success();
		}
	};
	const auto send = [=](bool asText, bool keepIds) {
		const auto ids = SendAll(session, items, action, options, asText);
		if (keepIds && copied) {
			*copied = ids;
		}
		NotifySent(sentCallback, ids);
		finish();
	};
	const auto edit = [=] {
		const auto window = session->tryResolveWindow();
		const auto item = items.front();
		const auto page = item->fullRichPage()
			? item->fullRichPage()
			: item->richPage();
		if (!window || !page || !action.history) {
			send(!Iv::Editor::CanAuthorRichMessages(session), false);
			return;
		}
		auto compose = Iv::Editor::ComposeBoxOptions();
		compose.scope = Iv::Editor::ComposeBoxOptions::Scope::Detached;
		compose.initialPage = page;
		Iv::Editor::ShowComposeBox(
			window,
			action.history->peer,
			action,
			{},
			{},
			nullptr,
			std::move(compose));
		finish();
	};
	if (!sentCallback) {
		if (const auto window = session->tryResolveWindow();
			window
			&& items.size() == 1
			&& items.front()->richPage()
			&& Iv::Editor::CanAuthorRichMessages(session)) {
			window->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::lng_entiny_rich_forward_edit());
				box->addButton(tr::lng_entiny_rich_forward_send(), [=] {
					box->closeBox();
					send(false, false);
				});
				box->addButton(tr::lng_entiny_rich_forward_edit(), [=] {
					box->closeBox();
					edit();
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}));
			return true;
		}
	}
	if (!Iv::Editor::CanAuthorRichMessages(session)) {
		if (const auto window = session->tryResolveWindow()) {
			window->show(Ui::MakeConfirmBox({
				.text = tr::lng_entiny_rich_forward_text(),
				.confirmed = [=] { send(true, false); },
				.cancelled = [=](Fn<void()> close) {
					NotifySent(sentCallback, {});
					close();
				},
			}));
			return true;
		}
		send(true, true);
		return true;
	}
	send(false, true);
	return true;
}

}
