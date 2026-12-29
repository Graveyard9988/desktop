#include "entiny/profile/entiny_timed_profile_media.h"

#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "entiny/restrictions/entiny_restrictions.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_helpers.h"
#include "main/main_session.h"

namespace Entiny::TimedProfileMedia {

bool Enabled(not_null<PeerData*> peer) {
	return Config::SaveViewOnce.current()
		&& Config::TimedProfileMedia.current()
		&& peer->isUser()
		&& !peer->isSelf();
}

void Restore(not_null<PeerData*> peer) {
	if (!Enabled(peer) || !peer->session().entinyReady()) {
		return;
	}
	const auto history = peer->owner().history(peer);
	for (const auto id : Restrictions::SavedViewOnceIds(
			&peer->session(),
			peer->id)) {
		auto item = history->owner().message(peer, id);
		if (!item) {
			const auto message = Restrictions::SavedViewOnceMessage(
				&peer->session(),
				peer->id,
				id);
			if (!message) {
				continue;
			}
			item = history->addNewMessage(
				id,
				*message,
				MessageFlags(),
				NewMessageType::Existing);
		}
		if (item) {
			Restrictions::RestoreViewOnceItem(item);
		}
	}
}

std::vector<FullMsgId> ExtraIds(
		not_null<Main::Session*> session,
		PeerId peerId,
		PeerId migratedId) {
	auto result = std::vector<FullMsgId>();
	const auto add = [&](PeerId id) {
		if (!id) {
			return;
		}
		const auto peer = session->data().peerLoaded(id);
		if (!peer || !Enabled(peer)) {
			return;
		}
		Restore(peer);
		for (const auto msgId : Restrictions::SavedViewOnceIds(session, id)) {
			const auto item = session->data().message(id, msgId);
			if (item && Matches(item, true, true)) {
				result.push_back(item->fullId());
			}
		}
	};
	add(peerId);
	add(migratedId);
	return result;
}

bool Matches(
		not_null<const HistoryItem*> item,
		bool photos,
		bool videos) {
	const auto media = item->media();
	if (!media) {
		return false;
	}
	if (media->photo()) {
		return photos;
	}
	const auto document = media->document();
	return videos
		&& document
		&& (document->isVideoFile() || document->isGifv());
}

} // namespace Entiny::TimedProfileMedia
