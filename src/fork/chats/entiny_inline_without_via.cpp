#include "entiny/chats/entiny_inline_without_via.h"

#include "api/api_sending.h"
#include "apiwrap.h"
#include "chat_helpers/compose/compose_show.h"
#include "data/data_chat_participant_status.h"
#include "data/data_document.h"
#include "data/data_location.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "entiny/config/entiny_config.h"
#include "history/history.h"
#include "inline_bots/inline_bot_result.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/text/text_entity.h"
#include "ui/widgets/popup_menu.h"

namespace Entiny::InlineWithoutVia {
namespace {

[[nodiscard]] TextWithTags Caption(const TextWithEntities &text) {
	return {
		text.text,
		TextUtilities::ConvertEntitiesToTextTags(text.entities),
	};
}

} // namespace

bool Enabled() {
	return Config::SendInlineWithoutVia.current();
}

bool CanSend(const InlineBots::Result *result) {
	return result && result->entinyCanSendWithoutVia();
}

bool Restricted(PeerData *peer) {
	return peer
		&& Data::RestrictionError(
			not_null<PeerData*>(peer),
			ChatRestriction::SendInline);
}

bool Confirm(
		std::shared_ptr<ChatHelpers::Show> show,
		not_null<InlineBots::Result*> result,
		bool restricted,
		Fn<void()> send) {
	if (!Enabled() || !CanSend(result) || !show || !show->valid()) {
		return false;
	}
	auto text = restricted
		? tr::lng_entiny_send_without_via_restricted(tr::now)
		: tr::lng_entiny_send_without_via_confirm(tr::now);
	if (result->entinyHasButtons()) {
		text += u"\n\n"_q
			+ tr::lng_entiny_send_without_via_buttons(tr::now);
	}
	show->show(Ui::MakeConfirmBox({
		.text = rpl::single(text),
		.confirmed = [=](Fn<void()> &&close) {
			close();
			send();
		},
		.confirmText = tr::lng_send_button(),
		.title = tr::lng_entiny_send_without_via(),
	}));
	return true;
}

void AddMenuItem(
		not_null<Ui::PopupMenu*> menu,
		std::shared_ptr<ChatHelpers::Show> show,
		InlineBots::Result *result,
		Fn<void(Api::SendOptions)> send) {
	if (!Enabled() || !CanSend(result)) {
		return;
	}
	menu->addAction(tr::lng_entiny_send_without_via(tr::now), [=] {
		Confirm(show, result, false, [=] {
			auto options = Api::SendOptions();
			options.hideViaBot = true;
			send(options);
		});
	});
}

bool Send(
		std::shared_ptr<ChatHelpers::Show> show,
		Api::SendAction action,
		not_null<InlineBots::Result*> result,
		std::optional<MsgId> localId) {
	if (!CanSend(result) || !action.history) {
		return false;
	}
	const auto peer = action.history->peer;
	const auto fail = [&](Data::SendError error) {
		if (show) {
			Data::ShowSendErrorToast(show, peer, error);
		}
		return false;
	};
	auto message = Api::MessageToSend(action);
	auto caption = result->entinyWithoutViaText();
	if (caption.text.isEmpty()
		&& !result->document()
		&& !result->photo()
		&& !result->getLocationPoint()) {
		caption.text = result->getLayoutDescription();
	}
	message.textWithTags = Caption(caption);
	if (const auto document = result->document()) {
		const auto error = Data::RestrictionError(
			peer,
			document->requiredSendRight());
		if (error) {
			return fail(error);
		}
		Api::SendExistingDocument(
			std::move(message),
			document,
			localId);
		return true;
	} else if (const auto photo = result->photo()) {
		const auto error = Data::RestrictionError(
			peer,
			ChatRestriction::SendPhotos);
		if (error) {
			return fail(error);
		}
		Api::SendExistingPhoto(std::move(message), photo, localId);
		return true;
	} else if (const auto point = result->getLocationPoint()) {
		const auto error = Data::RestrictionError(
			peer,
			ChatRestriction::SendOther);
		if (error) {
			return fail(error);
		}
		Api::SendLocation(action, point->lat(), point->lon());
		return true;
	}
	auto firstName = QString();
	auto lastName = QString();
	auto phone = QString();
	if (result->entinyContact(firstName, lastName, phone)) {
		const auto error = Data::RestrictionError(
			peer,
			ChatRestriction::SendOther);
		if (error) {
			return fail(error);
		}
		peer->session().api().shareContact(
			phone,
			firstName,
			lastName,
			action);
		return true;
	} else if (message.textWithTags.text.isEmpty()) {
		return false;
	}
	const auto error = Data::RestrictionError(
		peer,
		ChatRestriction::SendOther);
	if (error) {
		return fail(error);
	}
	peer->session().api().sendMessage(std::move(message), localId);
	return true;
}

} // namespace Entiny::InlineWithoutVia
