#pragma once

#include "data/data_msg_id.h"

#include <rpl/producer.h>

#include <memory>
#include <optional>
#include <vector>

class History;
class HistoryItem;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Data {
class ForumTopic;
class RepliesList;
class Thread;
} // namespace Data

namespace Api {
struct SendAction;
} // namespace Api

namespace Ui {
class Show;
} // namespace Ui

namespace Ui::Menu {
struct MenuCallback;
} // namespace Ui::Menu

namespace Entiny::Ghost {

enum class Kind {
	Reads,
	Played,
	StoryViews,
	PostViews,
	Typing,
	Online,
	SendSound,
};

[[nodiscard]] bool Hides(Kind kind, const PeerData *peer = nullptr);
[[nodiscard]] bool MarksReadLocally(const PeerData *peer);
void RememberHistoryRead(
	not_null<History*> history,
	MsgId tillId,
	int unreadBefore,
	std::optional<int> stillUnread);
void PreserveHistoryRead(not_null<History*> history);
void RememberTopicRead(
	not_null<Data::ForumTopic*> topic,
	MsgId tillId,
	MsgId serverMax,
	int unreadBefore,
	std::optional<int> stillUnread);
void PreserveTopicRead(not_null<Data::ForumTopic*> topic);
[[nodiscard]] bool SuppressesLocalRead(const PeerData *peer);
void ApplySchedule(Api::SendAction &action);
[[nodiscard]] bool WouldSchedule(not_null<PeerData*> peer);
[[nodiscard]] bool HidesLive(const PeerData *peer);
[[nodiscard]] PeerData *AnonymousJoinAs(
	not_null<PeerData*> peer,
	const std::vector<not_null<PeerData*>> &list);
[[nodiscard]] bool LiveJoinRejected(not_null<PeerData*> peer);
[[nodiscard]] bool HandleGroupCallJoin(
	not_null<PeerData*> peer,
	const std::vector<not_null<PeerData*>> &list,
	const std::shared_ptr<Ui::Show> &show,
	bool rejected,
	Fn<void(not_null<PeerData*> joinAs)> joined,
	Fn<void()> skipped);
void NoteLiveJoinRejected(not_null<PeerData*> peer);
void RetryLiveJoin(not_null<PeerData*> peer, const QString &hash);
enum class LiveStoryJoin {
	Allow,
	Wait,
	Deny,
};
[[nodiscard]] LiveStoryJoin CheckLiveStoryJoin(
	const void *owner,
	not_null<PeerData*> peer,
	Fn<void()> retry);
[[nodiscard]] bool HidesContentsRead(const HistoryItem *item);
[[nodiscard]] rpl::producer<> OnlineChanges();
[[nodiscard]] rpl::producer<> TypingChanges();
[[nodiscard]] bool ShowsIndicator(const PeerData *peer);
[[nodiscard]] rpl::producer<> IndicatorChanges();
void AddOverridesAction(PeerData *peer, const Ui::Menu::MenuCallback &addAction);
[[nodiscard]] bool HideSeenMentions(const Data::Thread *thread);
[[nodiscard]] rpl::producer<> SeenMentionsChanges();
void WatchSeenMentions(not_null<Main::Session*> session);

} // namespace Entiny::Ghost
