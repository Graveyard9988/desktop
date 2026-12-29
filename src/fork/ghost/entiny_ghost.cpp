#include "entiny/ghost/entiny_ghost.h"
#include "data/data_user.h"

#include "base/call_delayed.h"
#include "calls/calls_instance.h"
#include "core/application.h"
#include "data/data_folder.h"
#include "data/data_group_call.h"
#include "data/data_forum.h"
#include "data/data_forum_topic.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_replies_list.h"
#include "data/data_saved_sublist.h"
#include "data/data_session.h"
#include "base/flat_map.h"
#include "data/data_thread.h"
#include "dialogs/dialogs_entry.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "api/api_common.h"
#include "base/unixtime.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_unread_things.h"
#include "main/main_session.h"
#include "lang/lang_keys.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/show.h"
#include "ui/text/text_utilities.h"
#include "ui/toast/toast.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_controller.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QObject>

#include <QtGui/QAction>

#include <rpl/rpl.h>

#include <algorithm>
#include <map>
#include <optional>
#include <utility>

namespace Entiny::Ghost {
namespace {

rpl::event_stream<> GhostOverridesChanged;

enum class Choice : char {
	Default,
	Always,
	Never,
};

const auto kPrefix = u"ghost_overrides_"_q;

struct Overrides {
	explicit Overrides(not_null<Main::Session*>) {
	}

	void preload(not_null<Main::Session*> session) {
		if (loading || loaded) {
			return;
		}
		loading = true;
		auto read = Vault::PrepareReadPrefixed(session->local(), kPrefix);
		crl::async([weak = base::make_weak(session), read = std::move(read)] {
			const auto files = read();
			crl::on_main([weak, files] {
				if (const auto session = weak.get()) {
					auto &store = Vault::ForSession<Overrides>(session);
					for (auto i = files.cbegin(); i != files.cend(); ++i) {
						auto ok = false;
						const auto id = i.key().mid(kPrefix.size()).toULongLong(&ok, 16);
						if (ok
							&& id
							&& (i.value().size() == 2 || i.value().size() == 3)
							&& !store.entries.contains(PeerId(id))) {
							auto bytes = i.value();
							if (bytes.size() == 2) {
								bytes.append(char(Choice::Default));
							}
							store.entries.emplace(PeerId(id), std::move(bytes));
						}
					}
					store.loaded = true;
					store.loading = false;
					GhostOverridesChanged.fire({});
				}
			});
		});
	}

	bool loading = false;
	bool loaded = false;

	void save() {
	}

	base::flat_map<PeerId, QByteArray> entries;
};

[[nodiscard]] QString Key(PeerId peer) {
	return kPrefix + QString::number(quint64(peer.value), 16);
}

[[nodiscard]] QByteArray &Choices(const PeerData *peer) {
	auto &session = peer->session();
	auto &entries = Vault::ForSession<Overrides>(&session).entries;
	const auto i = entries.find(peer->id);
	if (i != entries.end()) {
		return i->second;
	}
	auto bytes = Vault::Read(session.local(), Key(peer->id));
	if (bytes.size() == 2) {
		bytes.append(char(Choice::Default));
	} else if (bytes.size() != 3) {
		bytes = QByteArray(3, char(Choice::Default));
	}
	return entries.emplace(peer->id, std::move(bytes)).first->second;
}

[[nodiscard]] bool ExcludedFromGlobalScope(const PeerData *peer) {
	if (!peer) {
		return false;
	} else if (peer->isUser()) {
		return Config::GhostExcludeUsers.current();
	} else if (peer->isBroadcast()) {
		return Config::GhostExcludeChannels.current();
	}
	return Config::GhostExcludeGroups.current();
}

[[nodiscard]] bool CanOverride(const PeerData *peer) {
	return peer && !peer->isSelf() && !peer->isBroadcast()
		&& Config::GhostChatOverrides.current();
}

[[nodiscard]] bool CanOverrideLive(const PeerData *peer) {
	return peer && !peer->isSelf() && Config::GhostChatOverrides.current();
}

base::flat_map<not_null<PeerData*>, CallId> RejectedLiveJoins;
base::flat_map<const void*, int> LiveStoryDecisions;

constexpr auto kStoryAllowed = 1;
constexpr auto kStoryDenied = 2;
constexpr auto kStoryPending = 3;

void ConfirmLive(
		const std::shared_ptr<Ui::Show> &show,
		const QString &text,
		Fn<void()> confirmed,
		Fn<void()> cancelled) {
	if (!show) {
		if (cancelled) {
			cancelled();
		}
		return;
	}
	auto handled = std::make_shared<bool>(false);
	auto box = Ui::MakeConfirmBox({
		.text = text,
		.confirmed = [=] {
			if (!*handled) {
				*handled = true;
				if (confirmed) {
					confirmed();
				}
			}
		},
		.cancelled = [=] {
			if (!*handled) {
				*handled = true;
				if (cancelled) {
					cancelled();
				}
			}
		},
		.confirmText = tr::lng_entiny_ghost_live_join_anyway(),
		.title = tr::lng_entiny_ghost_live_alert_title(),
	});
	if (const auto strong = show->show(std::move(box))) {
		strong->boxClosing(
		) | rpl::on_next([=] {
			if (!*handled) {
				*handled = true;
				if (cancelled) {
					cancelled();
				}
			}
		}, strong->lifetime());
	} else if (cancelled) {
		cancelled();
	}
}

} // namespace

void ApplySchedule(Api::SendAction &action) {
	const auto peer = action.history->peer;
	if (action.options.scheduled
		|| action.options.scheduleRepeatPeriod
		|| action.options.shortcutId
		|| action.options.price
		|| action.options.starsApproved
		|| action.options.ttlSeconds
		|| action.options.stakeNanoTon
		|| action.options.welcomeTemplate
		|| action.options.suggest
		|| action.replyTo.monoforumPeerId
		|| !Config::GhostScheduleSend.current()
		|| !Config::GhostMode.current()
		|| peer->isSelf()
		|| peer->isBot()
		|| peer->starsPerMessageChecked()
		|| ExcludedFromGlobalScope(peer)) {
		return;
	}
	action.options.scheduled = base::unixtime::now() + 12;
}

bool WouldSchedule(not_null<PeerData*> peer) {
	auto action = Api::SendAction(peer->owner().history(peer));
	ApplySchedule(action);
	return action.options.scheduled != 0;
}

bool HidesLive(const PeerData *peer) {
	if (!peer || peer->isSelf()) {
		return false;
	}
	if (CanOverrideLive(peer)) {
		auto &store = Vault::ForSession<Overrides>(&peer->session());
		store.preload(&peer->session());
		const auto choice = Choice(Choices(peer).at(2));
		if (choice == Choice::Always || choice == Choice::Never) {
			return choice == Choice::Always;
		}
	}
	return Config::GhostMode.current()
		&& Config::GhostLiveAnonymous.current()
		&& !ExcludedFromGlobalScope(peer);
}

PeerData *AnonymousJoinAs(
		not_null<PeerData*> peer,
		const std::vector<not_null<PeerData*>> &list) {
	if (!HidesLive(peer) || list.empty()) {
		return nullptr;
	}
	const not_null<PeerData*> self = peer->session().user();
	const auto selectedId = peer->groupCallDefaultJoinAs();
	const auto loaded = selectedId
		? peer->owner().peerLoaded(selectedId)
		: nullptr;
	if (loaded
		&& loaded != self.get()
		&& ranges::contains(list, not_null{ loaded })) {
		return loaded;
	} else if (peer != self && ranges::contains(list, peer)) {
		return peer;
	}
	for (const auto &candidate : list) {
		if (candidate != self) {
			return candidate;
		}
	}
	return nullptr;
}

bool LiveJoinRejected(not_null<PeerData*> peer) {
	const auto i = RejectedLiveJoins.find(peer);
	if (i == RejectedLiveJoins.end()) {
		return false;
	}
	const auto call = peer->groupCall();
	if (!call || call->id() != i->second) {
		RejectedLiveJoins.erase(i);
		return false;
	}
	return true;
}

void NoteLiveJoinRejected(not_null<PeerData*> peer) {
	if (const auto call = peer->groupCall()) {
		RejectedLiveJoins[peer] = call->id();
	}
}

void RetryLiveJoin(not_null<PeerData*> peer, const QString &hash) {
	const auto weak = base::make_weak(&peer->session());
	const auto peerId = peer->id;
	const auto tryJoin = std::make_shared<Fn<void(int)>>();
	*tryJoin = [=](int attempts) {
		const auto session = weak.get();
		if (!session) {
			return;
		}
		const auto current = session->data().peerLoaded(peerId);
		if (!current || !HidesLive(current) || !LiveJoinRejected(current)) {
			return;
		}
		if (Core::App().calls().currentGroupCall()) {
			if (attempts > 1) {
				base::call_delayed(400, [=] { (*tryJoin)(attempts - 1); });
			}
			return;
		}
		const auto window = Core::App().activeWindow();
		if (!window) {
			return;
		}
		Core::App().calls().startOrJoinGroupCall(
			window->uiShow(),
			current,
			{ .joinHash = hash });
	};
	base::call_delayed(400, [=] { (*tryJoin)(5); });
}

bool HandleGroupCallJoin(
		not_null<PeerData*> peer,
		const std::vector<not_null<PeerData*>> &list,
		const std::shared_ptr<Ui::Show> &show,
		bool rejected,
		Fn<void(not_null<PeerData*> joinAs)> joined,
		Fn<void()> skipped) {
	if (!HidesLive(peer)) {
		return false;
	}
	const not_null<PeerData*> self = peer->session().user();
	if (!rejected) {
		if (const auto anonymous = AnonymousJoinAs(peer, list)) {
			if (show) {
				show->showToast(tr::lng_entiny_ghost_live_joined_as(
					tr::now,
					lt_name,
					anonymous->name()));
			}
			joined(anonymous);
			return true;
		}
	}
	if (const auto call = peer->groupCall(); call && call->listenersHidden()) {
		if (show) {
			show->showToast(tr::lng_entiny_ghost_live_listeners_hidden(tr::now));
		}
		joined(self);
		return true;
	}
	switch (Config::SelectedGhostLiveFallback()) {
	case Config::GhostLiveFallback::Join:
		return false;
	case Config::GhostLiveFallback::Skip:
		if (show) {
			show->showToast(tr::lng_entiny_ghost_live_skipped(tr::now));
		}
		skipped();
		return true;
	case Config::GhostLiveFallback::Ask:
		ConfirmLive(
			show,
			rejected
				? tr::lng_entiny_ghost_live_alert_rejected(tr::now)
				: tr::lng_entiny_ghost_live_alert_chat(tr::now),
			[=] { joined(self); },
			skipped);
		return true;
	}
	return false;
}

LiveStoryJoin CheckLiveStoryJoin(
		const void *owner,
		not_null<PeerData*> peer,
		Fn<void()> retry) {
	if (!owner || !HidesLive(peer)) {
		return LiveStoryJoin::Allow;
	}
	const auto i = LiveStoryDecisions.find(owner);
	if (i != LiveStoryDecisions.end()) {
		if (i->second == kStoryAllowed) {
			return LiveStoryJoin::Allow;
		}
		return (i->second == kStoryDenied)
			? LiveStoryJoin::Deny
			: LiveStoryJoin::Wait;
	}
	switch (Config::SelectedGhostLiveFallback()) {
	case Config::GhostLiveFallback::Join:
		if (const auto widget = static_cast<const QObject*>(owner)) {
			QObject::connect(widget, &QObject::destroyed, [owner] {
				LiveStoryDecisions.remove(owner);
			});
		}
		LiveStoryDecisions[owner] = kStoryAllowed;
		return LiveStoryJoin::Allow;
	case Config::GhostLiveFallback::Skip:
		if (const auto widget = static_cast<const QObject*>(owner)) {
			QObject::connect(widget, &QObject::destroyed, [owner] {
				LiveStoryDecisions.remove(owner);
			});
		}
		LiveStoryDecisions[owner] = kStoryDenied;
		Ui::Toast::Show(tr::lng_entiny_ghost_live_skipped(tr::now));
		return LiveStoryJoin::Deny;
	case Config::GhostLiveFallback::Ask:
		if (const auto widget = static_cast<const QObject*>(owner)) {
			QObject::connect(widget, &QObject::destroyed, [owner] {
				LiveStoryDecisions.remove(owner);
			});
		}
		LiveStoryDecisions[owner] = kStoryPending;
		const auto window = Core::App().activeWindow();
		ConfirmLive(
			window ? window->uiShow() : nullptr,
			tr::lng_entiny_ghost_live_alert_story(tr::now),
			[=] {
				LiveStoryDecisions[owner] = kStoryAllowed;
				if (retry) {
					retry();
				}
			},
			[=] { LiveStoryDecisions[owner] = kStoryDenied; });
		return LiveStoryJoin::Wait;
	}
	return LiveStoryJoin::Allow;
}

bool Hides(Kind kind, const PeerData *peer) {
	if (CanOverride(peer)
		&& (kind == Kind::Reads || kind == Kind::Played || kind == Kind::Typing)) {
		const auto choice = Choice(Choices(peer).at(kind == Kind::Typing ? 1 : 0));
		if (choice == Choice::Always || choice == Choice::Never) {
			return choice == Choice::Always;
		}
	}
	if (!Config::GhostMode.current() || (peer && peer->isSelf())) {
		return false;
	} else if (kind != Kind::SendSound
		&& kind != Kind::Online
		&& ExcludedFromGlobalScope(peer)) {
		return false;
	}
	switch (kind) {
	case Kind::Reads: return Config::GhostHideReads.current();
	case Kind::Played:
		return Config::GhostHidePlayed.current()
			|| Config::GhostHideReads.current();
	case Kind::StoryViews: return Config::GhostHideStoryViews.current();
	case Kind::PostViews: return Config::GhostHidePostViews.current();
	case Kind::Typing: return Config::GhostHideTyping.current();
	case Kind::Online: return Config::GhostHideOnline.current();
	case Kind::SendSound: return Config::GhostSilentSend.current();
	}
	return false;
}

bool MarksReadLocally(const PeerData *peer) {
	return Config::GhostMarkReadLocally.current()
		&& Hides(Kind::Reads, peer);
}

bool SuppressesLocalRead(const PeerData *peer) {
	return Hides(Kind::Reads, peer) && !MarksReadLocally(peer);
}

namespace {

constexpr auto kLocalReadVersion = quint32(1);
constexpr auto kMaxLocalReads = quint32(4000);

struct LocalReadRecord {
	MsgId localMax = 0;
	MsgId serverMax = 0;
	int hidden = 0;
};

struct LocalReads {
	explicit LocalReads(not_null<Main::Session*> session)
	: file(session, u"ghost_local_read"_q, [this](QDataStream &stream) {
		stream << kLocalReadVersion << quint32(entries.size());
		for (const auto &[key, record] : entries) {
			stream
				<< quint64(SerializePeerId(key.first))
				<< qint64(key.second.bare)
				<< qint64(record.localMax.bare)
				<< qint64(record.serverMax.bare)
				<< qint32(record.hidden);
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kLocalReadVersion || count > kMaxLocalReads) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto peerSerialized = quint64();
			auto topic = qint64();
			auto localMax = qint64();
			auto serverMax = qint64();
			auto hidden = qint32();
			stream >> peerSerialized >> topic >> localMax >> serverMax >> hidden;
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			const auto peer = DeserializePeerId(peerSerialized);
			if (!peer
				|| !IsServerMsgId(MsgId(localMax))
				|| serverMax < 0
				|| serverMax > localMax
				|| hidden < 0
				|| hidden > localMax) {
				continue;
			}
			entries.emplace(
				std::make_pair(peer, MsgId(topic)),
				LocalReadRecord{
					.localMax = MsgId(localMax),
					.serverMax = MsgId(serverMax),
					.hidden = hidden,
				});
		}
	}

	void save() {
		file.changed();
		file.save();
	}

	Vault::File file;
	std::map<std::pair<PeerId, MsgId>, LocalReadRecord> entries;
};

[[nodiscard]] LocalReads *LocalReadStore(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<LocalReads>(session)
		: nullptr;
}

[[nodiscard]] int LocalUnread(
		const LocalReadRecord &record,
		MsgId topMessage,
		MsgId readMax,
		int unread,
		bool channel) {
	if (topMessage && topMessage <= record.localMax) {
		return 0;
	}
	auto count = (readMax == record.serverMax)
		? (unread - record.hidden)
		: unread;
	if (channel && topMessage) {
		count = std::min(count, int(topMessage.bare - record.localMax.bare));
	}
	return std::max(count, 0);
}

void StoreLocalRead(
		not_null<Main::Session*> session,
		PeerId peer,
		MsgId topicId,
		MsgId maxId,
		MsgId topMessage,
		MsgId serverReadMax,
		int unreadBefore,
		std::optional<int> stillUnread) {
	if (!IsServerMsgId(maxId)) {
		return;
	}
	auto *store = LocalReadStore(session);
	if (!store) {
		return;
	}
	const auto key = std::make_pair(peer, topicId);
	const auto i = store->entries.find(key);
	const auto prev = (i != store->entries.end() && serverReadMax <= i->second.localMax)
		? std::optional<LocalReadRecord>(i->second)
		: std::nullopt;
	if (prev && maxId <= prev->localMax) {
		return;
	}
	if (store->entries.size() >= kMaxLocalReads && i == store->entries.end()) {
		return;
	}
	const auto floor = prev ? prev->localMax : serverReadMax;
	const auto cleared = (!stillUnread || (topMessage && maxId >= topMessage))
		? unreadBefore
		: std::min(unreadBefore, std::max(unreadBefore - *stillUnread, 0));
	const auto hidden = (prev ? prev->hidden : 0)
		+ std::clamp(cleared, 0, std::max(int(maxId.bare - floor.bare), 0));
	store->entries[key] = LocalReadRecord{
		.localMax = maxId,
		.serverMax = (prev && prev->serverMax) ? prev->serverMax : serverReadMax,
		.hidden = hidden,
	};
	store->save();
}

void ClearLocalRead(
		not_null<Main::Session*> session,
		PeerId peer,
		MsgId topicId,
		MsgId maxId) {
	auto *store = LocalReadStore(session);
	if (!store) {
		return;
	}
	const auto i = store->entries.find(std::make_pair(peer, topicId));
	if (i == store->entries.end() || maxId < i->second.localMax) {
		return;
	}
	store->entries.erase(i);
	store->save();
}

void CapMentions(not_null<Data::Thread*> thread, int unread) {
	const auto mentions = thread->unreadMentions().count(0);
	if (mentions > unread) {
		thread->unreadMentions().setCount(unread);
	}
}

} // namespace

void RememberHistoryRead(
		not_null<History*> history,
		MsgId tillId,
		int unreadBefore,
		std::optional<int> stillUnread) {
	if (!MarksReadLocally(history->peer)
		|| history->peer->isSelf()
		|| history->isForum()) {
		return;
	}
	const auto last = history->lastServerMessage();
	const auto top = last
		? last->id
		: (history->maxMsgId() ? history->maxMsgId() : tillId);
	StoreLocalRead(
		&history->session(),
		history->peer->id,
		MsgId(),
		tillId,
		top,
		history->inboxReadTillId(),
		unreadBefore,
		stillUnread);
}

void PreserveHistoryRead(not_null<History*> history) {
	if (!MarksReadLocally(history->peer)
		|| history->isForum()
		|| !history->folderKnown()
		|| !history->unreadCountKnown()) {
		return;
	}
	auto *store = LocalReadStore(&history->session());
	if (!store) {
		return;
	}
	const auto i = store->entries.find(std::make_pair(history->peer->id, MsgId()));
	if (i == store->entries.end()) {
		return;
	}
	const auto record = i->second;
	if (history->inboxReadTillId() >= record.localMax) {
		ClearLocalRead(&history->session(), history->peer->id, MsgId(), history->inboxReadTillId());
		return;
	}
	const auto last = history->lastServerMessage();
	const auto top = last ? last->id : history->maxMsgId();
	const auto unread = LocalUnread(
		record,
		top,
		history->inboxReadTillId(),
		history->unreadCount(),
		history->peer->isChannel());
	history->setInboxReadTill(record.localMax);
	history->setUnreadCount(unread);
	if (!unread && (!top || top <= record.localMax)) {
		history->setUnreadMark(false);
	}
	CapMentions(history, unread);
	history->updateChatListEntry();
}

void RememberTopicRead(
		not_null<Data::ForumTopic*> topic,
		MsgId tillId,
		MsgId serverMax,
		int unreadBefore,
		std::optional<int> stillUnread) {
	if (!MarksReadLocally(topic->peer())
		|| topic->peer()->isMonoforum()) {
		return;
	}
	const auto last = topic->lastServerMessage();
	const auto top = last ? last->id : topic->lastKnownServerMessageId();
	StoreLocalRead(
		&topic->session(),
		topic->peer()->id,
		topic->rootId(),
		tillId,
		top ? top : tillId,
		serverMax,
		unreadBefore,
		stillUnread);
}

void PreserveTopicRead(not_null<Data::ForumTopic*> topic) {
	const auto replies = topic->replies();
	if (!replies
		|| !MarksReadLocally(topic->peer())
		|| topic->peer()->isMonoforum()
		|| !replies->unreadCountKnown()) {
		return;
	}
	auto *store = LocalReadStore(&topic->session());
	if (!store) {
		return;
	}
	const auto i = store->entries.find(
		std::make_pair(topic->peer()->id, topic->rootId()));
	if (i == store->entries.end()) {
		return;
	}
	const auto record = i->second;
	if (replies->inboxReadTillId() >= record.localMax) {
		ClearLocalRead(
			&topic->session(),
			topic->peer()->id,
			topic->rootId(),
			replies->inboxReadTillId());
		return;
	}
	const auto last = topic->lastServerMessage();
	const auto top = last ? last->id : topic->lastKnownServerMessageId();
	const auto unread = LocalUnread(
		record,
		top,
		replies->inboxReadTillId(),
		replies->unreadCountCurrent(),
		true);
	replies->setInboxReadTill(record.localMax, unread);
	CapMentions(topic, unread);
	topic->updateChatListEntry();
}

void ReapplyLocalReads(not_null<Main::Session*> session) {
	auto *store = LocalReadStore(session);
	if (!store) {
		return;
	}
	for (const auto &[key, record] : store->entries) {
		const auto history = session->data().historyLoaded(key.first);
		if (!history) {
			continue;
		} else if (!key.second) {
			PreserveHistoryRead(history);
		} else if (const auto forum = history->peer->forum()) {
			if (const auto topic = forum->topicFor(key.second)) {
				PreserveTopicRead(topic);
			}
		}
	}
}

bool HidesContentsRead(const HistoryItem *item) {
	// entiny: opening one-time media is still reported, as on Android
	const auto media = item->media();
	return (!media || !media->ttlSeconds())
		&& Hides(Kind::Played, item->history()->peer);
}

rpl::producer<> OnlineChanges() {
	return rpl::merge(
		Config::GhostMode.changes(),
		Config::GhostHideOnline.changes());
}

rpl::producer<> TypingChanges() {
	return rpl::merge(
		Config::GhostMode.changes(),
		Config::GhostHideTyping.changes(),
		Config::GhostChatOverrides.changes(),
		Config::GhostExcludeUsers.changes(),
		Config::GhostExcludeGroups.changes(),
		Config::GhostExcludeChannels.changes(),
		GhostOverridesChanged.events());
}

bool ShowsIndicator(const PeerData *peer) {
	if (!Config::GhostChatIndicators.current() || !peer || peer->isSelf()) {
		return false;
	}
	auto reads = Choice::Default;
	auto typing = Choice::Default;
	auto live = Choice::Default;
	if (CanOverride(peer) || CanOverrideLive(peer)) {
		auto &store = Vault::ForSession<Overrides>(&peer->session());
		store.preload(&peer->session());
		if (const auto i = store.entries.find(peer->id); i != store.entries.end()) {
			reads = Choice(i->second.at(0));
			typing = Choice(i->second.at(1));
			live = Choice(i->second.at(2));
		} else if (!store.loaded) {
			return false;
		}
	}
	const auto global = Config::GhostMode.current() && !ExcludedFromGlobalScope(peer);
	return (reads == Choice::Always)
		|| (typing == Choice::Always)
		|| (live == Choice::Always)
		|| (global && ((reads == Choice::Default
			&& (Config::GhostHideReads.current() || Config::GhostHidePlayed.current()))
			|| (typing == Choice::Default && Config::GhostHideTyping.current())
			|| (live == Choice::Default
				&& Config::GhostLiveAnonymous.current()
				&& !peer->isUser())
			|| (peer->isUser() && Config::GhostHideStoryViews.current())
			|| (peer->isBroadcast() && Config::GhostHidePostViews.current())));
}

rpl::producer<> IndicatorChanges() {
	return rpl::merge(
		TypingChanges(),
		Config::GhostChatIndicators.changes(),
		Config::HideGhostHeaderIndicator.changes(),
		Config::GhostHideReads.changes(),
		Config::GhostHidePlayed.changes(),
		Config::GhostHideStoryViews.changes(),
		Config::GhostHidePostViews.changes(),
		Config::GhostHideOnline.changes(),
		Config::GhostSilentSend.changes());
}

void AddOverridesAction(
		PeerData *peer,
		const Ui::Menu::MenuCallback &addAction) {
	if (!CanOverride(peer) && !CanOverrideLive(peer)) {
		return;
	}
	const auto fill = [=](not_null<Ui::PopupMenu*> menu, int index) {
		const auto selected = Choice(Choices(peer).at(index));
		const auto add = [=](Choice choice, tr::phrase<> title) {
			const auto action = menu->addAction(title(tr::now), [=] {
				auto &bytes = Choices(peer);
				bytes[index] = char(choice);
				GhostOverridesChanged.fire({});
				const auto &local = peer->session().local();
				const auto key = Key(peer->id);
				if (bytes.at(0) == 0 && bytes.at(1) == 0 && bytes.at(2) == 0) {
					Vault::Remove(local, key);
				} else {
					Vault::Write(local, key, bytes);
				}
			});
			action->setCheckable(true);
			action->setChecked(selected == choice);
		};
		add(Choice::Default, tr::lng_entiny_ghost_override_default);
		add(Choice::Always, tr::lng_entiny_ghost_override_always);
		add(Choice::Never, tr::lng_entiny_ghost_override_never);
	};
	addAction({
		.text = tr::lng_entiny_ghost_chat_overrides(tr::now),
		.handler = nullptr,
		.icon = &st::menuIconLock,
		.fillSubmenu = [=](not_null<Ui::PopupMenu*> child) {
			const auto add = Ui::Menu::CreateAddActionCallback(child);
			if (CanOverride(peer)) {
				add({
					.text = tr::lng_entiny_ghost_override_reads(tr::now),
					.handler = nullptr,
					.icon = nullptr,
					.fillSubmenu = [=](not_null<Ui::PopupMenu*> menu) { fill(menu, 0); },
				});
				add({
					.text = tr::lng_entiny_ghost_override_typing(tr::now),
					.handler = nullptr,
					.icon = nullptr,
					.fillSubmenu = [=](not_null<Ui::PopupMenu*> menu) { fill(menu, 1); },
				});
			}
			if (CanOverrideLive(peer) && !peer->isUser()) {
				add({
					.text = tr::lng_entiny_ghost_override_live(tr::now),
					.handler = nullptr,
					.icon = nullptr,
					.fillSubmenu = [=](not_null<Ui::PopupMenu*> menu) { fill(menu, 2); },
				});
			}
		},
	});
}

bool HideSeenMentions(const Data::Thread *thread) {
	if (!thread
		|| !Config::GhostHideSeenMentions.current()
		|| !Hides(Kind::Reads, thread->peer())) {
		return false;
	}
	if (const auto history = thread->asHistory()) {
		return history->unreadCountKnown() && history->unreadCount() <= 0;
	} else if (const auto topic = thread->asTopic()) {
		const auto replies = topic->replies();
		return replies
			&& replies->unreadCountKnown()
			&& replies->displayedUnreadCount() <= 0;
	} else if (const auto sublist = thread->asSublist()) {
		return sublist->unreadCountKnown()
			&& sublist->unreadCountCurrent() <= 0;
	}
	return false;
}

rpl::producer<> SeenMentionsChanges() {
	return rpl::merge(
		Config::GhostHideSeenMentions.changes(),
		Config::GhostMode.changes(),
		Config::GhostHideReads.changes(),
		Config::GhostChatOverrides.changes(),
		Config::GhostExcludeUsers.changes(),
		Config::GhostExcludeGroups.changes(),
		Config::GhostExcludeChannels.changes(),
		GhostOverridesChanged.events());
}

void WatchSeenMentions(not_null<Main::Session*> session) {
	ReapplyLocalReads(session);
	Config::GhostMarkReadLocally.changes(
	) | rpl::on_next([=] {
		ReapplyLocalReads(session);
	}, session->lifetime());
	SeenMentionsChanges(
	) | rpl::on_next([=] {
		const auto refreshList = [&](Data::Folder *folder) {
			for (const auto &row : session->data().chatsList(folder)->indexed()->all()) {
				row->entry()->updateChatListEntry();
				if (const auto history = row->history()) {
					if (const auto forum = history->peer->forum()) {
						forum->enumerateTopics([&](not_null<Data::ForumTopic*> topic) {
							topic->updateChatListEntry();
						});
					}
				}
			}
		};
		refreshList(nullptr);
		if (const auto folder = session->data().folderLoaded(Data::Folder::kId)) {
			refreshList(folder);
		}
	}, session->lifetime());
}

} // namespace Entiny::Ghost
