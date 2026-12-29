#include "entiny/stickers/entiny_packless_sticker.h"

#include "api/api_sending.h"
#include "api/api_toggling_media.h"
#include "apiwrap.h"
#include "chat_helpers/compose/compose_show.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/stickers/data_stickers.h"
#include "dialogs/dialogs_key.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"

#include <atomic>
#include <map>

namespace Entiny::PacklessSticker {
namespace {

std::atomic<int> WebmSends = 0;

constexpr auto kSchema = quint32(1);

struct Store final {
	explicit Store(not_null<Main::Session*> session)
	: session(session)
	, file(session, u"packless_stickers"_q, [this](QDataStream &stream) {
		stream << kSchema;
		for (const auto &[original, sent] : ids) {
			stream << quint64(original) << quint64(sent);
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto schema = quint32();
		stream >> schema;
		if (schema == kSchema) {
			while (!stream.atEnd()) {
				auto original = quint64();
				auto sent = quint64();
				stream >> original >> sent;
				if (!original || !sent || stream.status() != QDataStream::Ok) {
					break;
				}
				ids.emplace(original, sent);
			}
		}
		session->data().itemIdChanged(
		) | rpl::on_next([=](const Data::Session::IdChange &change) {
			Remember(change);
		}, lifetime);
	}

	void save() {
		file.save();
	}

	void Remember(const Data::Session::IdChange &change) {
		if (!pendingOriginal) {
			return;
		}
		const auto item = session->data().message(change.newId);
		if (!item || item->history()->peer->id != pendingPeer) {
			return;
		}
		const auto media = item->media();
		const auto document = media ? media->document() : nullptr;
		if (!document || !document->sticker() || document->sticker()->set) {
			return;
		}
		ids[pendingOriginal] = document->id;
		pendingOriginal = 0;
		pendingPeer = PeerId();
		file.changed();
		Api::ToggleRecentSticker(
			document,
			document->stickerSetOrigin(),
			false);
	}

	not_null<Main::Session*> session;
	std::map<DocumentId, DocumentId> ids;
	DocumentId pendingOriginal = 0;
	PeerId pendingPeer = PeerId();
	Vault::File file;
	rpl::lifetime lifetime;
};

[[nodiscard]] Store *GetStore(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<Store>(session)
		: nullptr;
}

[[nodiscard]] QByteArray Bytes(not_null<DocumentData*> document) {
	if (const auto media = document->activeMediaView()) {
		if (const auto bytes = media->bytes(); !bytes.isEmpty()) {
			return bytes;
		}
	}
	const auto media = document->createMediaView();
	return media ? media->bytes() : QByteArray();
}

void SendBytes(
		std::shared_ptr<ChatHelpers::Show> show,
		not_null<History*> history,
		not_null<DocumentData*> document,
		Api::SendOptions options,
		QByteArray bytes) {
	if (bytes.isEmpty()) {
		show->showToast(tr::lng_entiny_send_without_pack_failed(tr::now));
		return;
	}
	if (const auto store = GetStore(&history->peer->session())) {
		store->pendingOriginal = document->id;
		store->pendingPeer = history->peer->id;
	}
	auto action = Api::SendAction(history, options);
	const auto webm = document->sticker() && document->sticker()->isWebm();
	if (webm) {
		++WebmSends;
	}
	history->peer->session().api().sendFile(
		bytes,
		SendMediaType::File,
		action);
	if (webm) {
		--WebmSends;
	}
}

} // namespace


bool Enabled() {
	return Config::SendStickerWithoutPack.current();
}

bool SendingWebm() {
	return WebmSends.load() > 0;
}

bool CanSend(not_null<DocumentData*> document) {
	const auto sticker = document->sticker();
	return Enabled()
		&& sticker
		&& sticker->set
		&& (sticker->setType == Data::StickersType::Stickers);
}

void AddMenuItem(
		not_null<Ui::PopupMenu*> menu,
		std::shared_ptr<ChatHelpers::Show> show,
		not_null<DocumentData*> document,
		Api::SendOptions options) {
	if (!CanSend(document)) {
		return;
	}
	menu->addAction(tr::lng_entiny_send_without_pack(tr::now), [=] {
		Send(show, document, options);
	});
}

void Send(
		std::shared_ptr<ChatHelpers::Show> show,
		not_null<DocumentData*> document,
		Api::SendOptions options) {
	if (!CanSend(document) || !show || !show->valid()) {
		return;
	}
	const auto window = show->resolveWindow();
	const auto history = window
		? window->activeChatCurrent().history()
		: nullptr;
	if (!history) {
		show->showToast(tr::lng_inline_switch_cant(tr::now));
		return;
	}
	if (const auto store = GetStore(&history->peer->session())) {
		const auto i = store->ids.find(document->id);
		if (i != end(store->ids)) {
			const auto sent = history->owner().document(i->second);
			if (sent->hasRemoteLocation()
				&& sent->sticker()
				&& !sent->sticker()->set) {
				auto message = Api::MessageToSend(
					Api::SendAction(history, options));
				Api::SendExistingDocument(
					std::move(message),
					sent,
					std::nullopt,
					sent->stickerOrGifOrigin());
				return;
			}
		}
	}
	if (const auto bytes = Bytes(document); !bytes.isEmpty()) {
		SendBytes(show, history, document, options, bytes);
		return;
	}
	const auto media = document->createMediaView();
	media->automaticLoad(document->stickerSetOrigin(), nullptr);
	document->session().downloaderTaskFinished(
	) | rpl::filter([=] {
		return media->loaded();
	}) | rpl::take(1) | rpl::on_next([=] {
		SendBytes(
			show,
			history,
			document,
			options,
			media->bytes());
	}, document->session().lifetime());
}

} // namespace Entiny::PacklessSticker
