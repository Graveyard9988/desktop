#pragma once

#include "data/data_msg_id.h"

#include <vector>

class HistoryItem;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Entiny::TimedProfileMedia {

[[nodiscard]] bool Enabled(not_null<PeerData*> peer);
void Restore(not_null<PeerData*> peer);
[[nodiscard]] std::vector<FullMsgId> ExtraIds(
	not_null<Main::Session*> session,
	PeerId peerId,
	PeerId migratedId);
[[nodiscard]] bool Matches(
	not_null<const HistoryItem*> item,
	bool photos,
	bool videos);

} // namespace Entiny::TimedProfileMedia
