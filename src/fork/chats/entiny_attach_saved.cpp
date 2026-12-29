#include "entiny/chats/entiny_attach_saved.h"
#include "mainwindow.h"

#include "api/api_common.h"
#include "api/api_sending.h"
#include "apiwrap.h"
#include "base/unique_qptr.h"
#include "data/data_document.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "rpl/rpl.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include <QtGui/QCursor>

namespace Entiny::AttachSaved {
namespace {

constexpr auto kPage = 40;

[[nodiscard]] QString Title(not_null<HistoryItem*> item) {
	if (const auto media = item->media()) {
		if (const auto document = media->document()) {
			const auto name = document->filename();
			return name.isEmpty() ? tr::lng_in_dlg_file(tr::now) : name;
		} else if (media->photo()) {
			return tr::lng_in_dlg_photo(tr::now);
		}
	}
	return item->originalText().text;
}

void Send(not_null<History*> history, not_null<HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return;
	}
	auto message = Api::MessageToSend(Api::SendAction(history));
	if (const auto photo = media->photo()) {
		Api::SendExistingPhoto(
			std::move(message),
			photo,
			std::nullopt,
			item->fullId());
	} else if (const auto document = media->document()) {
		Api::SendExistingDocument(
			std::move(message),
			document,
			std::nullopt,
			item->fullId());
	}
}

void Fill(
		not_null<Ui::GenericBox*> box,
		not_null<History*> history,
		const std::vector<not_null<HistoryItem*>> &items) {
	if (items.empty()) {
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_attach_saved_empty(tr::now),
			st::boxLabel));
		return;
	}
	const auto layout = box->verticalLayout();
	for (const auto &item : items) {
		const auto button = layout->add(
			object_ptr<Ui::SettingsButton>(
				layout,
				rpl::single(Title(item)),
				st::defaultSettingsButton),
			st::boxRowPadding);
		button->setClickedCallback([=] {
			Send(history, item);
			box->closeBox();
		});
	}
}

void Load(
		not_null<Window::SessionController*> controller,
		not_null<History*> history) {
	struct State {
		std::vector<not_null<HistoryItem*>> items;
		int pending = 3;
	};
	const auto state = std::make_shared<State>();
	const auto session = &controller->session();
	const auto finish = [=] {
		if (--state->pending) {
			return;
		}
		ranges::sort(state->items, std::greater<>(), [](not_null<HistoryItem*> item) {
			return item->id;
		});
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			box->setTitle(tr::lng_entiny_attach_saved());
			box->setWidth(st::boxWideWidth);
			Fill(box, history, state->items);
			box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		}));
	};
	const auto request = [=](const MTPMessagesFilter &filter) {
		session->api().request(MTPmessages_Search(
			MTP_flags(0),
			session->user()->input(),
			MTP_string(),
			MTP_inputPeerEmpty(),
			MTP_inputPeerEmpty(),
			MTP_vector<MTPReaction>(),
			MTP_int(0),
			filter,
			MTP_int(0),
			MTP_int(0),
			MTP_int(0),
			MTP_int(0),
			MTP_int(kPage),
			MTP_int(0),
			MTP_int(0),
			MTP_long(0)
		)).done([=](const MTPmessages_Messages &result) {
			session->data().processExistingMessages(nullptr, result);
			result.match([&](const MTPDmessages_messagesNotModified &) {
			}, [&](const auto &data) {
				for (const auto &message : data.vmessages().v) {
					const auto id = IdFromMessage(message);
					if (const auto item = session->data().message(
							session->user(),
							id)) {
						if (const auto media = item->media()
							; media && (media->photo() || media->document())) {
							state->items.push_back(item);
						}
					}
				}
			});
			finish();
		}).fail([=](const MTP::Error &) {
			finish();
		}).send();
	};
	request(MTP_inputMessagesFilterDocument());
	request(MTP_inputMessagesFilterPhotoVideo());
	request(MTP_inputMessagesFilterMusic());
}

}

bool Offer(
		not_null<Window::SessionController*> controller,
		History *history,
		Fn<void()> chooseFiles) {
	if (!Config::AttachSavedMessages.current() || !history) {
		return false;
	}
	const auto parent = controller->widget().get();
	const auto menu = parent->lifetime().make_state<
		base::unique_qptr<Ui::PopupMenu>>();
	*menu = base::make_unique_q<Ui::PopupMenu>(parent);
	(*menu)->addAction(tr::lng_choose_files(tr::now), std::move(chooseFiles));
	(*menu)->addAction(tr::lng_entiny_attach_saved(tr::now), [=] {
		Load(controller, history);
	});
	(*menu)->popup(QCursor::pos());
	return true;
}

}
