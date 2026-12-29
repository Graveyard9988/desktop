#pragma once

#include "data/data_msg_id.h"

class History;

namespace Entiny::ForwardComment {

[[nodiscard]] bool AfterForward(
	not_null<History*> history,
	MsgId topicRootId,
	PeerId monoforumPeerId,
	const QString &text);

} // namespace Entiny::ForwardComment
