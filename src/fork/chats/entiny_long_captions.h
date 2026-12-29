#pragma once

#include "data/data_msg_id.h"
#include "ui/text/text_entity.h"

class History;
class HistoryItem;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Api {
struct SendAction;
} // namespace Api

namespace Entiny::LongCaptions {

inline constexpr auto kMax = 65536;

[[nodiscard]] int EditorLimit(
	not_null<Main::Session*> session,
	PeerData *peer,
	bool restricted,
	int stock);
[[nodiscard]] int ValidateLimit(
	not_null<Main::Session*> session,
	PeerData *peer,
	bool restricted,
	int stock);
void Split(
	not_null<History*> history,
	const Api::SendAction &action,
	FullMsgId localId,
	TextWithEntities &caption);
void Delivered(FullMsgId localId, not_null<HistoryItem*> item);

}
