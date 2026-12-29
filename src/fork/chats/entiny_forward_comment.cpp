#include "entiny/chats/entiny_forward_comment.h"

#include "entiny/config/entiny_config.h"
#include "history/history.h"

namespace Entiny::ForwardComment {

bool AfterForward(
		not_null<History*> history,
		MsgId topicRootId,
		PeerId monoforumPeerId,
		const QString &text) {
	if (!Config::ForwardCommentAfter.current()
		|| text.trimmed().isEmpty()) {
		return false;
	}
	return !history->resolveForwardDraft(
		topicRootId,
		monoforumPeerId).items.empty();
}

} // namespace Entiny::ForwardComment
