#pragma once

#include "base/basic_types.h"

class History;

namespace Entiny::LocalArticleDrafts {

void Sync(
	not_null<History*> history,
	MsgId topicRootId,
	PeerId monoforumPeerId);
void Clear(
	not_null<History*> history,
	MsgId topicRootId,
	PeerId monoforumPeerId);
void RestoreHistory(not_null<History*> history);
[[nodiscard]] bool KeepLocal(
	not_null<History*> history,
	MsgId topicRootId,
	PeerId monoforumPeerId,
	TimeId date);

} // namespace Entiny::LocalArticleDrafts
