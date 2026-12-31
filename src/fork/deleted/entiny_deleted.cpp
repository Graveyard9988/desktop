#include "entiny/deleted/entiny_archive.h"
#include "entiny/deleted/entiny_deleted.h"

#include "api/api_text_entities.h"
#include "core/application.h"
#include "data/data_groups.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_msg_id.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "entiny/config/entiny_config.h"
#include "entiny/deleted/entiny_burn.h"
#include "entiny/deleted/entiny_archive_rules.h"
#include "entiny/edits/entiny_local_edit.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_helpers.h"
#include "main/main_session.h"
#include "ui/text/custom_emoji_helper.h"
#include "window/notifications_manager.h"
#include "styles/style_basic.h"
#include "styles/style_chat.h"
#include "styles/style_menu_icons.h"

#include <range/v3/algorithm/any_of.hpp>
#include <rpl/event_stream.h>
#include <rpl/filter.h>
#include <rpl/map.h>

#include <algorithm>
#include <limits>
#include <map>

namespace Entiny::Deleted {
namespace {

struct KeptEvent {
	Main::Session *session = nullptr;
	FullMsgId id;
};

[[nodiscard]] rpl::event_stream<KeptEvent> &KeptStream() {
	static auto result = rpl::event_stream<KeptEvent>();
	return result;
}

constexpr auto kChatVersion = quint32(1);
constexpr auto kMaxKept = quint32(2000);

struct KeptRecord {
	MsgId id = 0;
	TimeId date = 0;
	PeerId from = 0;
	bool out = false;
	QString media;
	TextWithEntities text;
};

struct ChatStore {
	explicit ChatStore(not_null<Main::Session*> session)
	: file(session, u"deleted_chat"_q, [this](QDataStream &stream) {
		auto count = quint32();
		for (const auto &[peer, records] : chats) {
			count += quint32(records.size());
		}
		stream << kChatVersion << count;
		for (const auto &[peer, records] : chats) {
			for (const auto &[id, record] : records) {
				stream
					<< quint64(SerializePeerId(peer))
					<< qint64(record.id.bare)
					<< qint32(record.date)
					<< quint64(SerializePeerId(record.from))
					<< record.out
					<< record.media;
				Vault::WriteText(stream, record.text);
			}
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kChatVersion || count > kMaxKept * 256) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto peerSerialized = quint64();
			auto id = qint64();
			auto date = qint32();
			auto fromSerialized = quint64();
			auto out = false;
			auto media = QString();
			stream >> peerSerialized >> id >> date >> fromSerialized >> out >> media;
			auto text = Vault::ReadText(stream);
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			const auto peer = DeserializePeerId(peerSerialized);
			if (!peer || !IsServerMsgId(MsgId(id))) {
				continue;
			}
			chats[peer][MsgId(id)] = KeptRecord{
				.id = MsgId(id),
				.date = TimeId(date),
				.from = DeserializePeerId(fromSerialized),
				.out = out,
				.media = media,
				.text = std::move(text),
			};
		}
	}

	void save() {
		file.changed();
		file.save();
	}

	Vault::File file;
	std::map<PeerId, std::map<MsgId, KeptRecord>> chats;
};

void SaveKept(not_null<HistoryItem*> item) {
	if (!item->history()->session().entinyReady()) {
		return;
	}
	auto &store = Vault::ForSession<ChatStore>(&item->history()->session());
	auto &records = store.chats[item->history()->peer->id];
	if (records.size() >= kMaxKept && !records.contains(item->id)) {
		records.erase(records.begin());
	}
	auto text = ::Entiny::LocalEdit::ServerText(item);
	auto media = QString();
	if (const auto data = item->media()) {
		if (const auto document = data->document()) {
			media = document->filename();
		}
	}
	if (text.text.isEmpty() && !media.isEmpty()) {
		text = { media };
	}
	records[item->id] = KeptRecord{
		.id = item->id,
		.date = item->date(),
		.from = item->from()->id,
		.out = item->out(),
		.media = media,
		.text = std::move(text),
	};
	store.save();
}

void ForgetKept(not_null<HistoryItem*> item) {
	if (!item->history()->session().entinyReady()) {
		return;
	}
	auto &store = Vault::ForSession<ChatStore>(&item->history()->session());
	const auto i = store.chats.find(item->history()->peer->id);
	if (i == store.chats.end() || !i->second.erase(item->id)) {
		return;
	}
	if (i->second.empty()) {
		store.chats.erase(i);
	}
	store.save();
}

[[nodiscard]] MTPMessage KeptMessage(
		not_null<History*> history,
		const KeptRecord &record) {
	auto flags = MTPDmessage::Flag::f_from_id | MTPDmessage::Flag::f_media;
	if (record.out) {
		flags |= MTPDmessage::Flag::f_out;
	}
	if (!record.text.entities.isEmpty()) {
		flags |= MTPDmessage::Flag::f_entities;
	}
	const auto from = record.from ? record.from : history->peer->id;
	return MTP_message(
		MTP_flags(flags),
		MTP_int(record.id),
		peerToMTP(from),
		MTPint(),
		MTPstring(),
		peerToMTP(history->peer->id),
		MTPPeer(),
		MTPMessageFwdHeader(),
		MTPlong(),
		MTPlong(),
		MTPPeer(),
		MTPMessageReplyHeader(),
		MTP_int(record.date),
		MTP_string(record.text.text),
		MTPVector<MTPTranscriptionTimestamp>(),
		MTP_messageMediaEmpty(),
		MTPReplyMarkup(),
		Api::EntitiesToMTP(
			&history->session(),
			record.text.entities,
			Api::ConvertOption::SkipLocal),
		MTPint(),
		MTPint(),
		MTPMessageReplies(),
		MTPint(),
		MTPstring(),
		MTPlong(),
		MTPMessageReactions(),
		MTPVector<MTPRestrictionReason>(),
		MTPint(),
		MTPint(),
		MTPlong(),
		MTPFactCheck(),
		MTPint(),
		MTPlong(),
		MTPSuggestedPost(),
		MTPint(),
		MTPstring(),
		MTPRichMessage());
}

[[nodiscard]] bool CanKeepStructure(not_null<HistoryItem*> item) {
	const auto media = item->media();
	return item->isRegular()
		&& IsServerMsgId(item->id)
		&& !item->isService()
		&& !item->isEphemeral()
		&& !item->ttlDestroyAt()
		&& !(media && media->ttlSeconds())
		&& !item->isEditingMedia()
		&& !IsAnchoredEphemeral(item);
}

[[nodiscard]] bool CanKeep(not_null<HistoryItem*> item) {
	return CanKeepStructure(item) && ArchiveRules::Allows(item, false);
}

[[nodiscard]] bool CanKeepBurned(not_null<HistoryItem*> item) {
	return ::Entiny::Burn::IsBurned(item) && CanKeepStructure(item);
}

void Mark(not_null<HistoryItem*> item) {
	SaveKept(item);
	::Entiny::Archive::Add(item);
	const auto history = item->history();
	const auto countedUnread = (!item->out() || item->isPost())
		&& item->unread(history)
		&& (history->unreadCount() > 0);
	if (item->isPinned()) {
		item->setIsPinned(false);
	}
	item->removeFromSharedMediaIndex();
	item->entinyDeleted = true;
	if (item->hasUnreadReaction()) {
		item->markReactionsRead();
	}
	if (item->isUnreadMention()) {
		item->markMediaAndMentionRead();
	}
	if (item->hasUnreadPollVote()) {
		item->markPollVotesRead();
	}
	if (history->lastKeyboardId == item->id) {
		history->clearLastKeyboard();
	}
	if (const auto thread = item->maybeNotificationThread()) {
		thread->removeNotification(item);
	}
	Core::App().notifications().clearFromItem(item);
	if (countedUnread) {
		history->setUnreadCount(history->unreadCount() - 1);
	}
}

void Refresh(
		not_null<Main::Session*> session,
		const std::vector<FullMsgId> &ids) {
	auto &owner = session->data();
	for (const auto &id : ids) {
		if (const auto item = owner.message(id)) {
			if (const auto group = owner.groups().find(item)) {
				const auto leader = group->items.front();
				if (leader.get() != item) {
					owner.requestItemViewRefresh(leader);
				}
			}
			owner.requestItemViewRefresh(item);
		}
		KeptStream().fire({ session.get(), id });
	}
	owner.sendHistoryChangeNotifications();
}

} // namespace

void Keep(std::vector<not_null<HistoryItem*>> &items) {
	const auto enabled = Config::KeepDeletedMessages.current();
	auto destroy = std::vector<not_null<HistoryItem*>>();
	auto kept = std::vector<FullMsgId>();
	auto session = (Main::Session*)nullptr;
	destroy.reserve(items.size());
	for (const auto &item : items) {
		if (item->entinyDeleted) {
			continue;
		} else if (CanKeepBurned(item) || (enabled && CanKeep(item))) {
			if (!CanKeepBurned(item)
				&& Config::SkipDeletedBots.current()
				&& item->from()->isBot()) {
				::Entiny::Archive::Add(item);
				destroy.push_back(item);
				continue;
			}
			Mark(item);
			session = &item->history()->session();
			kept.push_back(item->fullId());
		} else {
			if (enabled) {
				::Entiny::Archive::Forget(item);
			}
			destroy.push_back(item);
		}
	}
	items = std::move(destroy);
	if (session) {
		crl::on_main(session, [=] {
			Refresh(session, kept);
		});
	}
}

void Remember(not_null<HistoryItem*> item) {
	const auto burned = ::Entiny::Burn::IsBurned(item);
	if ((!Config::KeepDeletedMessages.current() && !burned)
		|| !item->history()->session().entinyReady()) {
		return;
	}
	if (!item->entinyDeleted && (CanKeep(item) || CanKeepBurned(item))) {
		::Entiny::Archive::Remember(item);
	} else {
		::Entiny::Archive::Forget(item);
	}
}

void Restore(not_null<History*> history) {
	const auto keepDeleted = Config::KeepDeletedMessages.current();
	if ((!keepDeleted && !::Entiny::Burn::HasPeer(history))
		|| !history->session().entinyReady()
		|| (history->isEmpty()
			&& (!history->loadedAtTop() || !history->loadedAtBottom()))) {
		return;
	}
	auto &store = Vault::ForSession<ChatStore>(&history->session());
	const auto i = store.chats.find(history->peer->id);
	if (i == store.chats.end()) {
		return;
	}
	const auto minDate = (!history->loadedAtTop() && history->minMsgId())
		? [&] {
			if (const auto item = history->owner().message(
					history->peer,
					history->minMsgId())) {
				return item->date();
			}
			return TimeId(0);
		}()
		: TimeId(0);
	const auto maxDate = (!history->loadedAtBottom() && history->maxMsgId())
		? [&] {
			if (const auto item = history->owner().message(
					history->peer,
					history->maxMsgId())) {
				return item->date();
			}
			return std::numeric_limits<TimeId>::max();
		}()
		: std::numeric_limits<TimeId>::max();
	auto pending = std::vector<not_null<HistoryItem*>>();
	for (const auto &[id, record] : i->second) {
		if (record.date < minDate
			|| (!history->loadedAtBottom() && record.date >= maxDate)) {
			continue;
		} else if (!keepDeleted
			&& !::Entiny::Burn::IsBurned(
				&history->session(),
				FullMsgId(history->peer->id, id))) {
			continue;
		}
		auto item = history->owner().message(history->peer, id);
		if (!item) {
			item = history->addNewMessage(
				id,
				KeptMessage(history, record),
				MessageFlags(),
				NewMessageType::Existing);
		}
		if (!item || item->mainView() || !item->isHistoryEntry()) {
			continue;
		}
		item->entinyDeleted = true;
		pending.push_back(item);
	}
	ranges::sort(pending, ranges::less{}, &HistoryItem::id);
	for (const auto &item : pending) {
		history->entinyInsertKept(item);
	}
}

void ArchiveBeforeLocalDelete(not_null<HistoryItem*> item) {
	if (item->entinyDeleted) {
		ForgetKept(item);
		::Entiny::Burn::Forget(item);
		return;
	} else if (Config::KeepDeletedMessages.current()
		&& CanKeep(item)) {
		::Entiny::Archive::Add(item);
	}
}

bool ShowsMark(not_null<const HistoryItem*> item) {
	if (item->entinyDeleted) {
		return true;
	}
	const auto group = item->history()->owner().groups().find(item);
	return group && ranges::any_of(group->items, [](
			not_null<HistoryItem*> part) {
		return part->entinyDeleted;
	});
}

bool IsReplyDisabled(const HistoryItem *item) {
	return item
		&& item->entinyDeleted
		&& Config::KeepDeletedMessages.current()
		&& Config::DisableDeletedReplies.current();
}

bool IsReplyDisabled(
		not_null<Main::Session*> session,
		const FullReplyTo &replyTo,
		PeerId targetPeerId) {
	if (!replyTo.messageId
		|| !Config::KeepDeletedMessages.current()
		|| !Config::DisableDeletedReplies.current()) {
		return false;
	}
	if (replyTo.topicRootId
		&& (!targetPeerId || replyTo.messageId.peer == targetPeerId)
		&& replyTo.messageId.msg == replyTo.topicRootId) {
		return false;
	}
	const auto item = session->data().message(replyTo.messageId);
	return item && item->entinyDeleted;
}

void StripDisabledReply(
		not_null<History*> history,
		FullReplyTo &replyTo) {
	const auto session = &history->session();
	if (!IsReplyDisabled(session, replyTo, history->peer->id)) {
		return;
	}
	replyTo = {
		.messageId = (replyTo.topicRootId
			? FullMsgId(history->peer->id, replyTo.topicRootId)
			: FullMsgId()),
		.topicRootId = replyTo.topicRootId,
		.monoforumPeerId = replyTo.monoforumPeerId,
	};
}

rpl::producer<FullMsgId> KeptMessageIds(not_null<Main::Session*> session) {
	const auto raw = session.get();
	return KeptStream().events(
	) | rpl::filter([raw](const KeptEvent &event) {
		return event.session == raw;
	}) | rpl::map([](const KeptEvent &event) {
		return event.id;
	});
}

TextWithEntities TimeMark(::Ui::Text::CustomEmojiHelper &helper) {
	const auto ratio = style::DevicePixelRatio();
	const auto side = st::msgDateFont->height;
	auto image = st::menuIconDelete.instance(QColor(255, 255, 255)).scaled(
		side * ratio,
		side * ratio,
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation);
	image.setDevicePixelRatio(ratio);
	return helper.image({
		.image = std::move(image),
		.margin = QMargins(0, (st::emojiSize - side) / 2, 0, 0),
		.textColor = true,
	});
}

} // namespace Entiny::Deleted
