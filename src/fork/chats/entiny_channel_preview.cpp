#include "entiny/chats/entiny_channel_preview.h"

#include "api/api_chat_invite.h"
#include "apiwrap.h"
#include "base/call_delayed.h"
#include "base/flat_map.h"
#include "base/flat_set.h"
#include "data/data_channel.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"

namespace Entiny::ChannelPreview {
namespace {

constexpr auto kSchema = quint32(1);
constexpr auto kLeaveDelay = 5 * crl::time(1000);

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"channel_preview"_q, [this](QDataStream &stream) {
		stream << kSchema << quint32(records.size());
		for (const auto &[id, hash] : records) {
			stream << SerializePeerId(id) << hash;
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto schema = quint32();
		auto count = quint32();
		stream >> schema >> count;
		if (schema != kSchema || count > 1024) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto id = quint64();
			auto hash = quint64();
			stream >> id >> hash;
			if (id) {
				records.emplace(DeserializePeerId(id), hash);
			}
		}
	}

	void save() {
		file.changed();
	}

	base::flat_map<PeerId, uint64> records;
	Vault::File file;
};

base::flat_set<QString> Joining;
QString FallbackHash;

[[nodiscard]] Store *Ready(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<Store>(session)
		: nullptr;
}

void Forget(not_null<Main::Session*> session, PeerId id) {
	if (const auto store = Ready(session)) {
		store->records.remove(id);
		store->save();
	}
}

void LeaveRecord(
		not_null<Main::Session*> session,
		PeerId id,
		uint64 hash) {
	session->api().request(MTPchannels_LeaveChannel(
		MTP_inputChannel(
			MTP_long(peerToChannel(id).bare),
			MTP_long(hash))
	)).done([=](const MTPUpdates &result) {
		session->api().applyUpdates(result);
		Forget(session, id);
	}).fail([=](const MTP::Error &error) {
		const auto &type = error.type();
		if (type == u"USER_NOT_PARTICIPANT"_q
			|| type == u"CHANNEL_PRIVATE"_q) {
			Forget(session, id);
		}
	}).send();
}

void LeaveStored(not_null<Main::Session*> session, PeerId id) {
	const auto store = Ready(session);
	if (!store) {
		return;
	}
	const auto i = store->records.find(id);
	if (i == end(store->records)) {
		return;
	}
	LeaveRecord(session, id, i->second);
}

}

void Start(not_null<Main::Session*> session) {
	const auto weak = base::make_weak(session);
	base::call_delayed(kLeaveDelay, [=] {
		const auto strong = weak.get();
		if (!strong || !strong->entinyReady()) {
			return;
		}
		const auto store = Ready(strong);
		if (!store) {
			return;
		}
		const auto records = store->records;
		for (const auto &[id, hash] : records) {
			LeaveRecord(strong, id, hash);
		}
	});
}

bool Offer(
		not_null<Window::SessionController*> controller,
		const QString &hash,
		bool broadcast,
		bool megagroup,
		bool requestNeeded,
		bool priced) {
	if (FallbackHash == hash) {
		FallbackHash = QString();
		return false;
	}
	if (!Config::PreviewPrivateChannels.current()
		|| !broadcast
		|| megagroup
		|| requestNeeded
		|| priced
		|| hash.isEmpty()) {
		return false;
	}
	if (!Joining.emplace(hash).second) {
		return true;
	}
	const auto session = &controller->session();
	const auto weak = base::make_weak(controller);
	session->api().request(MTPmessages_ImportChatInvite(
		MTP_string(hash)
	)).done([=](const MTPmessages_ChatInviteJoinResult &result) {
		Joining.remove(hash);
		const auto window = weak.get();
		Api::ProcessChatInviteJoinResult(
			session,
			window ? window->uiShow() : nullptr,
			result,
			[=](const MTPUpdates &updates) {
				session->api().applyUpdates(updates);
				const auto strong = weak.get();
				const auto handle = [&](const MTPVector<MTPChat> &chats) {
					if (chats.v.isEmpty()) {
						return;
					}
					chats.v[0].match([&](const MTPDchannel &data) {
						const auto peerId = peerFromChannel(data.vid().v);
						const auto access = data.vaccess_hash()
							? uint64(data.vaccess_hash()->v)
							: uint64();
						if (const auto store = Ready(session)) {
							store->records[peerId] = access;
							store->save();
						}
						if (const auto channel = session->data().channelLoaded(
								peerToChannel(peerId))) {
							if (strong) {
								strong->showPeerHistory(
									channel,
									Window::SectionShow::Way::Forward);
							} else {
								LeaveStored(session, peerId);
							}
						} else {
							LeaveStored(session, peerId);
						}
					}, [&](const auto &) {
					});
				};
				updates.match([&](const MTPDupdates &data) {
					handle(data.vchats());
				}, [&](const MTPDupdatesCombined &data) {
					handle(data.vchats());
				}, [](const auto &) {
				});
			},
			weak);
	}).fail([=](const MTP::Error &) {
		Joining.remove(hash);
		if (const auto strong = weak.get()) {
			FallbackHash = hash;
			Api::CheckChatInvite(strong, hash);
		}
	}).send();
	return true;
}

bool IsPreview(const ChannelData *channel) {
	if (!channel || !Config::PreviewPrivateChannels.current()) {
		return false;
	}
	const auto store = Ready(&channel->session());
	return store && store->records.contains(channel->id);
}

void Keep(not_null<ChannelData*> channel) {
	Forget(&channel->session(), channel->id);
}

void LeaveIfPreview(ChannelData *channel) {
	if (!channel) {
		return;
	}
	LeaveStored(&channel->session(), channel->id);
}

}
