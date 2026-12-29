#include "entiny/privacy/entiny_mass_delete.h"

#include "apiwrap.h"
#include "base/algorithm.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "base/timer.h"
#include "base/weak_ptr.h"
#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_message_reaction_id.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "mtproto/mtproto_response.h"
#include "mtproto/sender.h"
#include "settings/settings_builder.h"
#include "storage/storage_user_photos.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/menu/menu_add_action_callback_factory.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_menu_icons.h"

#include <algorithm>
#include <memory>
#include <vector>

namespace Entiny::MassDelete {
namespace {

constexpr auto kPageSize = 100;
constexpr auto kReactionDelay = crl::time(400);
constexpr auto kMaxFloodWait = 300;

enum class JobKind {
	Photos,
	Messages,
	Reactions,
};

struct JobKey {
	uint64 session = 0;
	JobKind kind = JobKind::Photos;
	PeerId peer;

	friend inline constexpr auto operator<=>(
		const JobKey &,
		const JobKey &) = default;
	friend inline bool operator==(
		const JobKey &,
		const JobKey &) = default;
};

[[nodiscard]] int FloodWaitSeconds(const MTP::Error &error) {
	const auto &type = error.type();
	auto digits = QString();
	if (type.startsWith(u"FLOOD_WAIT_"_q)) {
		digits = type.mid(11);
	} else if (type.startsWith(u"FLOOD_PREMIUM_WAIT_"_q)) {
		digits = type.mid(19);
	} else {
		return 0;
	}
	const auto seconds = digits.toInt();
	return std::clamp(seconds > 0 ? seconds : 5, 1, kMaxFloodWait);
}

[[nodiscard]] const QVector<MTPMessage> *MessagesOf(
		const MTPmessages_Messages &result) {
	return result.match(
		[](const MTPDmessages_messagesNotModified &)
			-> const QVector<MTPMessage>* { return nullptr; },
		[](const auto &data) { return &data.vmessages().v; });
}

[[nodiscard]] bool CanWipeMessages(not_null<PeerData*> peer) {
	if (peer->isSelf()) {
		return false;
	}
	if (peer->isUser() || peer->isChat() || peer->isMegagroup()) {
		if (const auto chat = peer->asChat()) {
			return chat->amIn();
		}
		if (const auto channel = peer->asChannel()) {
			return channel->amIn();
		}
		return true;
	}
	if (const auto channel = peer->asBroadcast()) {
		return channel->amIn()
			&& (channel->amCreator()
				|| channel->canPostMessages()
				|| channel->canDeleteMessages());
	}
	return false;
}

[[nodiscard]] bool CanWipeReactions(not_null<PeerData*> peer) {
	if (peer->isSelf()) {
		return false;
	}
	if (const auto channel = peer->asChannel()) {
		return channel->amIn() || peer->isBroadcast();
	}
	if (const auto chat = peer->asChat()) {
		return chat->amIn();
	}
	return peer->isUser();
}

[[nodiscard]] bool OwnRegularMessage(
		not_null<PeerData*> peer,
		const MTPMessage &message) {
	if (message.type() != mtpc_message) {
		return false;
	}
	const auto &data = message.c_message();
	if (!IsServerMsgId(MsgId(data.vid().v))) {
		return false;
	}
	const auto selfId = peer->session().userPeerId();
	const auto from = data.vfrom_id()
		? peerFromMTP(*data.vfrom_id())
		: PeerId();
	if (peer->isBroadcast()) {
		if (!data.is_post()
			|| peerFromMTP(data.vpeer_id()) != peer->id
			|| from != selfId) {
			return false;
		}
		const auto item = peer->owner().message(peer, MsgId(data.vid().v));
		return item && item->canDelete();
	}
	if (data.is_out()) {
		return true;
	}
	return from == selfId;
}

[[nodiscard]] bool PaidReaction(const MTPReaction &reaction) {
	return Data::ReactionFromMTP(reaction).paid();
}

[[nodiscard]] bool HasOwnNonPaid(const MTPMessageReactions &reactions) {
	return reactions.match([&](const MTPDmessageReactions &data) {
		if (data.is_min()) {
			return false;
		}
		for (const auto &count : data.vresults().v) {
			const auto mine = count.match([&](const MTPDreactionCount &row) {
				return row.vchosen_order().has_value()
					&& !PaidReaction(row.vreaction());
			});
			if (mine) {
				return true;
			}
		}
		if (const auto recent = data.vrecent_reactions()) {
			for (const auto &one : recent->v) {
				const auto mine = one.match(
					[&](const MTPDmessagePeerReaction &row) {
						return row.is_my() && !PaidReaction(row.vreaction());
					});
				if (mine) {
					return true;
				}
			}
		}
		return false;
	});
}

[[nodiscard]] bool NeedsFullReactions(const MTPMessageReactions &reactions) {
	return reactions.match([&](const MTPDmessageReactions &data) {
		if (!data.is_min()) {
			return false;
		}
		for (const auto &count : data.vresults().v) {
			const auto paid = count.match([&](const MTPDreactionCount &row) {
				return PaidReaction(row.vreaction());
			});
			if (!paid) {
				return true;
			}
		}
		return false;
	});
}

void CollectReactionUpdates(
		const MTPUpdates &updates,
		PeerId peerId,
		const base::flat_set<int> &pending,
		std::vector<std::pair<PeerId, MsgId>> &found) {
	const auto inspect = [&](const MTPUpdate &update) {
		if (update.type() != mtpc_updateMessageReactions) {
			return;
		}
		const auto &data = update.c_updateMessageReactions();
		if (peerFromMTP(data.vpeer()) != peerId) {
			return;
		}
		const auto id = data.vmsg_id().v;
		if (!pending.contains(id) || !HasOwnNonPaid(data.vreactions())) {
			return;
		}
		found.push_back({ peerId, MsgId(id) });
	};
	updates.match([&](const MTPDupdates &data) {
		for (const auto &update : data.vupdates().v) {
			inspect(update);
		}
	}, [&](const MTPDupdatesCombined &data) {
		for (const auto &update : data.vupdates().v) {
			inspect(update);
		}
	}, [&](const MTPDupdateShort &data) {
		inspect(data.vupdate());
	}, [](const auto &) {
	});
}

class Jobs final {
public:
	[[nodiscard]] static Jobs &Instance() {
		static auto jobs = Jobs();
		return jobs;
	}

	[[nodiscard]] bool busy(JobKey key) const {
		return _jobs.contains(key);
	}

	~Jobs();
	void start(JobKey key, std::unique_ptr<class Job> job);
	void finish(JobKey key);
	void stopSession(uint64 session);

private:
	base::flat_map<JobKey, std::unique_ptr<Job>> _jobs;
	base::flat_set<uint64> _watched;
};

class Job {
public:
	Job(
		not_null<Main::Session*> session,
		base::weak_ptr<Window::SessionController> controller,
		JobKey key)
	: session(session)
	, controller(controller)
	, key(key)
	, api(&session->mtp())
	, timer([=] { base::take(resume)(); }) {
	}

	virtual ~Job() {
		timer.cancel();
		if (requestId) {
			api.request(requestId).cancel();
		}
	}

	void later(crl::time delay, Fn<void()> next) {
		resume = std::move(next);
		timer.callOnce(delay);
	}

	void failWait(const MTP::Error &error, Fn<void()> retry, Fn<void()> fail) {
		requestId = 0;
		if (const auto wait = FloodWaitSeconds(error)) {
			later(wait * crl::time(1000), std::move(retry));
			return;
		}
		fail();
	}

	void toast(const QString &text) {
		if (const auto strong = controller.get()) {
			strong->showToast(text);
		}
	}

	not_null<Main::Session*> session;
	base::weak_ptr<Window::SessionController> controller;
	JobKey key;
	MTP::Sender api;
	base::Timer timer;
	mtpRequestId requestId = 0;
	Fn<void()> resume;
	bool failed = false;
};

Jobs::~Jobs() = default;

void Jobs::start(JobKey key, std::unique_ptr<Job> job) {
	if (_watched.emplace(key.session).second) {
		const auto session = job->session;
		session->lifetime().add([=] {
			Instance().stopSession(key.session);
		});
	}
	_jobs.emplace(key, std::move(job));
}

void Jobs::finish(JobKey key) {
	_jobs.erase(key);
}

void Jobs::stopSession(uint64 session) {
	for (auto i = _jobs.begin(); i != _jobs.end();) {
		if (i->first.session == session) {
			i = _jobs.erase(i);
		} else {
			++i;
		}
	}
	_watched.remove(session);
}

class PhotoJob final : public Job {
public:
	using Job::Job;

	void load(PhotoId afterId) {
		const auto user = session->user();
		requestId = api.request(MTPphotos_GetUserPhotos(
			user->inputUser(),
			MTP_int(0),
			MTP_long(afterId),
			MTP_int(kPageSize)
		)).done([=](const MTPphotos_Photos &result) {
			requestId = 0;
			auto &owner = session->data();
			auto last = PhotoId();
			auto count = 0;
			result.match([&](const auto &data) {
				owner.processUsers(data.vusers());
				count = int(data.vphotos().v.size());
				for (const auto &single : data.vphotos().v) {
					const auto photo = owner.processPhoto(single);
					if (!photo->isNull()) {
						photos.push_back(photo);
						last = photo->id;
					}
				}
			});
			if (count >= kPageSize && last && last != afterId) {
				load(last);
			} else {
				remove(0);
			}
		}).fail([=](const MTP::Error &error) {
			failWait(error, [=] { load(afterId); }, [=] {
				failed = true;
				finish();
			});
		}).handleAllErrors().send();
	}

	void remove(int offset) {
		if (offset >= int(photos.size())) {
			finish();
			return;
		}
		auto ids = QVector<MTPInputPhoto>();
		const auto end = std::min(offset + kPageSize, int(photos.size()));
		ids.reserve(end - offset);
		for (auto i = offset; i != end; ++i) {
			ids.push_back(photos[i]->mtpInput());
		}
		requestId = api.request(MTPphotos_DeletePhotos(
			MTP_vector<MTPInputPhoto>(ids)
		)).done([=](const MTPVector<MTPlong> &result) {
			requestId = 0;
			const auto user = session->user();
			for (const auto &id : result.v) {
				session->storage().remove(Storage::UserPhotosRemoveOne(
					peerToUser(user->id),
					id.v));
				if (!user->userpicPhotoUnknown() && user->userpicPhotoId() == id.v) {
					user->setPhoto(MTP_userProfilePhotoEmpty());
				}
			}
			deleted += int(result.v.size());
			failed |= (result.v.size() != end - offset);
			remove(end);
		}).fail([=](const MTP::Error &error) {
			failWait(error, [=] { remove(offset); }, [=] {
				failed = true;
				finish();
			});
		}).handleAllErrors().send();
	}

	void finish() {
		const auto user = session->user();
		if (deleted) {
			user->updateFullForced();
		}
		if (failed) {
			toast(tr::lng_entiny_mass_delete_failed(tr::now));
		} else if (photos.empty()) {
			toast(tr::lng_entiny_mass_delete_photos_none(tr::now));
		} else {
			toast(tr::lng_entiny_mass_delete_photos_done(
				tr::now,
				lt_count,
				deleted));
		}
		Jobs::Instance().finish(key);
	}

	std::vector<not_null<PhotoData*>> photos;
	int deleted = 0;
};

class MessageJob final : public Job {
public:
	MessageJob(
		not_null<Main::Session*> session,
		base::weak_ptr<Window::SessionController> controller,
		JobKey key,
		not_null<PeerData*> peer)
	: Job(session, controller, key)
	, peer(peer) {
	}

	void search(MsgId offsetId) {
		using Flag = MTPmessages_Search::Flag;
		const auto from = peer->isUser() ? nullptr : session->user().get();
		requestId = api.request(MTPmessages_Search(
			MTP_flags(from ? Flag::f_from_id : Flag()),
			peer->input(),
			MTP_string(),
			from ? from->input() : MTP_inputPeerEmpty(),
			MTP_inputPeerEmpty(),
			MTPVector<MTPReaction>(),
			MTP_int(0),
			MTP_inputMessagesFilterEmpty(),
			MTP_int(0),
			MTP_int(0),
			MTP_int(offsetId),
			MTP_int(0),
			MTP_int(kPageSize),
			MTP_int(0),
			MTP_int(0),
			MTP_long(0)
		)).done([=](const MTPmessages_Messages &result) {
			requestId = 0;
			peer->owner().processExistingMessages(peer->asChannel(), result);
			const auto messages = MessagesOf(result);
			auto ids = QVector<MTPint>();
			auto minId = MsgId();
			if (messages) {
				for (const auto &message : *messages) {
					const auto id = IdFromMessage(message);
					if (!id || (offsetId && id >= offsetId)) {
						continue;
					}
					if (!minId || id < minId) {
						minId = id;
					}
					if (OwnRegularMessage(peer, message)) {
						ids.push_back(MTP_int(id));
					}
				}
			}
			pending = std::move(ids);
			nextOffset = minId;
			more = messages
				&& (int(messages->size()) >= kPageSize)
				&& minId
				&& minId != offsetId;
			removeBatch();
		}).fail([=](const MTP::Error &error) {
			failWait(error, [=] { search(offsetId); }, [=] {
				failed = true;
				finish();
			});
		}).handleAllErrors().send();
	}

	void removeBatch() {
		if (pending.isEmpty()) {
			if (more) {
				search(nextOffset);
			} else {
				finish();
			}
			return;
		}
		const auto batch = pending.mid(0, kPageSize);
		pending = pending.mid(batch.size());
		const auto done = [=](const MTPmessages_AffectedMessages &result) {
			requestId = 0;
			session->api().applyAffectedMessages(peer, result);
			session->data().processMessagesDeleted(peer->id, batch);
			session->data().sendHistoryChangeNotifications();
			deleted += batch.size();
			removeBatch();
		};
		const auto fail = [=](const MTP::Error &error) {
			pending = batch + pending;
			failWait(error, [=] { removeBatch(); }, [=] {
				failed = true;
				finish();
			});
		};
		if (const auto channel = peer->asChannel()) {
			requestId = api.request(MTPchannels_DeleteMessages(
				channel->inputChannel(),
				MTP_vector<MTPint>(batch)
			)).done(done).fail(fail).handleAllErrors().send();
		} else {
			using Flag = MTPmessages_DeleteMessages::Flag;
			requestId = api.request(MTPmessages_DeleteMessages(
				MTP_flags(Flag::f_revoke),
				MTP_vector<MTPint>(batch)
			)).done(done).fail(fail).handleAllErrors().send();
		}
	}

	void finish() {
		if (deleted > 0) {
			toast(tr::lng_entiny_mass_delete_messages_done(
				tr::now,
				lt_count,
				deleted));
		} else if (failed) {
			toast(tr::lng_entiny_mass_delete_failed(tr::now));
		} else {
			toast(tr::lng_entiny_mass_delete_messages_none(tr::now));
		}
		Jobs::Instance().finish(key);
	}

	not_null<PeerData*> peer;
	QVector<MTPint> pending;
	MsgId nextOffset;
	bool more = false;
	int deleted = 0;
};

class ReactionJob final : public Job {
public:
	ReactionJob(
		not_null<Main::Session*> session,
		base::weak_ptr<Window::SessionController> controller,
		JobKey key,
		not_null<PeerData*> peer)
	: Job(session, controller, key) {
		targets.push_back(peer);
		if (const auto channel = peer->asBroadcast()) {
			if (const auto linked = channel->discussionLink()) {
				targets.push_back(linked);
			}
		}
	}

	void scan(MsgId offsetId) {
		if (target >= int(targets.size())) {
			remove(0);
			return;
		}
		const auto peer = targets[target];
		requestId = api.request(MTPmessages_GetHistory(
			peer->input(),
			MTP_int(offsetId),
			MTP_int(0),
			MTP_int(0),
			MTP_int(kPageSize),
			MTP_int(0),
			MTP_int(0),
			MTP_long(0)
		)).done([=](const MTPmessages_Messages &result) {
			requestId = 0;
			const auto messages = MessagesOf(result);
			auto pending = QVector<MTPint>();
			auto pendingSet = base::flat_set<int>();
			auto minId = MsgId();
			if (messages) {
				for (const auto &message : *messages) {
					const auto id = IdFromMessage(message);
					if (!IsServerMsgId(id) || (offsetId && id >= offsetId)) {
						continue;
					}
					if (!minId || id < minId) {
						minId = id;
					}
					if (message.type() != mtpc_message) {
						continue;
					}
					const auto reactions = message.c_message().vreactions();
					if (!reactions) {
						continue;
					}
					if (HasOwnNonPaid(*reactions)) {
						found.push_back({ peer->id, id });
					} else if (NeedsFullReactions(*reactions)) {
						pending.push_back(MTP_int(id));
						pendingSet.emplace(id.bare);
					}
				}
			}
			const auto more = messages
				&& (int(messages->size()) >= kPageSize)
				&& minId
				&& minId != offsetId;
			const auto next = more ? minId : MsgId();
			if (pending.isEmpty()) {
				continueScan(next);
			} else {
				loadReactions(peer, pending, pendingSet, next);
			}
		}).fail([=](const MTP::Error &error) {
			failWait(error, [=] { scan(offsetId); }, [=] {
				failed = true;
				nextTarget();
			});
		}).handleAllErrors().send();
	}

	void loadReactions(
			not_null<PeerData*> peer,
			QVector<MTPint> ids,
			base::flat_set<int> pending,
			MsgId next) {
		requestId = api.request(MTPmessages_GetMessagesReactions(
			peer->input(),
			MTP_vector<MTPint>(ids)
		)).done([=](const MTPUpdates &result) {
			requestId = 0;
			session->api().applyUpdates(result);
			CollectReactionUpdates(result, peer->id, pending, found);
			continueScan(next);
		}).fail([=](const MTP::Error &error) {
			failWait(error, [=] {
				loadReactions(peer, ids, pending, next);
			}, [=] {
				failed = true;
				continueScan(next);
			});
		}).handleAllErrors().send();
	}

	void continueScan(MsgId next) {
		if (next) {
			scan(next);
		} else {
			nextTarget();
		}
	}

	void nextTarget() {
		++target;
		scan(MsgId());
	}

	void remove(int index) {
		if (index >= int(found.size())) {
			finish();
			return;
		}
		const auto [peerId, msgId] = found[index];
		const auto peer = session->data().peer(peerId);
		requestId = api.request(MTPmessages_SendReaction(
			MTP_flags(0),
			peer->input(),
			MTP_int(msgId),
			MTP_vector<MTPReaction>()
		)).done([=](const MTPUpdates &result) {
			requestId = 0;
			session->api().applyUpdates(result);
			++removed;
			later(kReactionDelay, [=] { remove(index + 1); });
		}).fail([=](const MTP::Error &error) {
			failWait(error, [=] { remove(index); }, [=] {
				failed = true;
				later(kReactionDelay, [=] { remove(index + 1); });
			});
		}).handleAllErrors().send();
	}

	void finish() {
		if (removed > 0) {
			toast(tr::lng_entiny_mass_delete_reactions_done(
				tr::now,
				lt_count,
				removed));
		} else if (failed) {
			toast(tr::lng_entiny_mass_delete_failed(tr::now));
		} else {
			toast(tr::lng_entiny_mass_delete_reactions_none(tr::now));
		}
		Jobs::Instance().finish(key);
	}

	std::vector<not_null<PeerData*>> targets;
	std::vector<std::pair<PeerId, MsgId>> found;
	int target = 0;
	int removed = 0;
};

void Confirm(
		not_null<Window::SessionController*> controller,
		rpl::producer<QString> title,
		rpl::producer<QString> text,
		Fn<void()> confirmed) {
	controller->show(Ui::MakeConfirmBox({
		.text = std::move(text),
		.confirmed = [=](Fn<void()> close) {
			confirmed();
			close();
		},
		.confirmText = tr::lng_box_delete(),
		.confirmStyle = &st::attentionBoxButton,
		.title = std::move(title),
	}));
}

[[nodiscard]] JobKey MakeKey(
		not_null<Main::Session*> session,
		JobKind kind,
		PeerId peer) {
	return { session->uniqueId(), kind, peer };
}

void StartPhotos(not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	const auto key = MakeKey(session, JobKind::Photos, session->userPeerId());
	if (Jobs::Instance().busy(key)) {
		controller->showToast(tr::lng_entiny_mass_delete_busy(tr::now));
		return;
	}
	controller->showToast(tr::lng_entiny_mass_delete_photos_started(tr::now));
	auto job = std::make_unique<PhotoJob>(
		session,
		base::make_weak(controller),
		key);
	const auto raw = job.get();
	Jobs::Instance().start(key, std::move(job));
	raw->load(PhotoId());
}

void StartMessages(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto session = &controller->session();
	const auto key = MakeKey(session, JobKind::Messages, peer->id);
	if (Jobs::Instance().busy(key)) {
		controller->showToast(tr::lng_entiny_mass_delete_busy(tr::now));
		return;
	}
	controller->showToast(tr::lng_entiny_mass_delete_messages_started(tr::now));
	auto job = std::make_unique<MessageJob>(
		session,
		base::make_weak(controller),
		key,
		peer);
	const auto raw = job.get();
	Jobs::Instance().start(key, std::move(job));
	raw->search(MsgId());
}

void StartReactions(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	const auto session = &controller->session();
	const auto key = MakeKey(session, JobKind::Reactions, peer->id);
	if (Jobs::Instance().busy(key)) {
		controller->showToast(tr::lng_entiny_mass_delete_busy(tr::now));
		return;
	}
	controller->showToast(tr::lng_entiny_mass_delete_reactions_started(tr::now));
	auto job = std::make_unique<ReactionJob>(
		session,
		base::make_weak(controller),
		key,
		peer);
	const auto raw = job.get();
	Jobs::Instance().start(key, std::move(job));
	raw->scan(MsgId());
}

} // namespace

void ShowDeletePhotos(
		not_null<Window::SessionController*> controller,
		not_null<UserData*> user) {
	if (!Config::MassDelete.current() || !user->isSelf()) {
		return;
	}
	Confirm(
		controller,
		tr::lng_entiny_mass_delete_photos(),
		tr::lng_entiny_mass_delete_photos_confirm(),
		[=] { StartPhotos(controller); });
}

void AddProfileActions(
		not_null<Window::SessionController*> controller,
		PeerData *peer,
		const Window::PeerMenuCallback &add) {
	if (!Config::MassDelete.current() || !peer || !peer->isSelf()) {
		return;
	}
	const auto user = peer->asUser();
	if (!user) {
		return;
	}
	add(
		tr::lng_entiny_mass_delete_photos(tr::now),
		[=] { ShowDeletePhotos(controller, user); },
		&st::menuIconDeleteAttention);
}

void AddChatActions(
		not_null<Window::SessionController*> controller,
		PeerData *peer,
		const Window::PeerMenuCallback &add) {
	if (!Config::MassDelete.current()
		|| !peer
		|| (&peer->session() != &controller->session())) {
		return;
	}
	if (CanWipeMessages(peer)) {
		const auto broadcast = peer->isBroadcast();
		add(
			tr::lng_entiny_mass_delete_messages(tr::now),
			[=] {
				Confirm(
					controller,
					tr::lng_entiny_mass_delete_messages_title(),
					broadcast
						? tr::lng_entiny_mass_delete_channel_confirm()
						: tr::lng_entiny_mass_delete_messages_confirm(),
					[=] { StartMessages(controller, peer); });
			},
			&st::menuIconDeleteAttention);
	}
	if (CanWipeReactions(peer)) {
		add(
			tr::lng_entiny_mass_delete_reactions(tr::now),
			[=] {
				Confirm(
					controller,
					tr::lng_entiny_mass_delete_reactions_title(),
					tr::lng_entiny_mass_delete_reactions_confirm(),
					[=] { StartReactions(controller, peer); });
			},
			&st::menuIconDeleteAttention);
	}
}

void AddChatActions(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		PeerData *peer) {
	AddChatActions(
		controller,
		peer,
		Ui::Menu::CreateAddActionCallback(menu));
}

void AddChatActions(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		History *history) {
	AddChatActions(menu, controller, history ? history->peer.get() : nullptr);
}

void AddSettingsRows(Settings::Builder::SectionBuilder &builder) {
	Settings::AddEntinyToggle(
		builder,
		u"entiny/mass-delete"_q,
		tr::lng_entiny_mass_delete(),
		Config::MassDelete);
	const auto controller = builder.controller();
	if (!controller) {
		return;
	}
	Settings::AddEntinyNavRow(builder, {
		.id = u"entiny/mass-delete-photos"_q,
		.title = tr::lng_entiny_mass_delete_photos(),
		.shown = Config::MassDelete.value(),
	}, [=] {
		ShowDeletePhotos(controller, controller->session().user());
	});
}

} // namespace Entiny::MassDelete
