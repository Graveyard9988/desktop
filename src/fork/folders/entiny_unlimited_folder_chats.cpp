#include "entiny/folders/entiny_unlimited_folder_chats.h"

#include "base/algorithm.h"
#include "data/data_peer_id.h"
#include "data/data_premium_limits.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/folders/entiny_local_folders.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "main/main_session.h"

#include <map>
#include <set>

namespace Entiny::UnlimitedFolderChats {
namespace {

constexpr auto kVersion = quint32(1);
constexpr auto kMaxFilters = quint32(1000);
constexpr auto kMaxChats = quint32(100000);

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"unlimited_folder_chats"_q, [this](QDataStream &stream) {
		stream << kVersion << quint32(extras.size());
		for (const auto &[id, peers] : extras) {
			stream << qint32(id) << quint32(peers.size());
			for (const auto peerId : peers) {
				stream << quint64(SerializePeerId(peerId));
			}
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kVersion || count > kMaxFilters) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto id = qint32();
			auto chatCount = quint32();
			stream >> id >> chatCount;
			if (stream.status() != QDataStream::Ok || chatCount > kMaxChats) {
				break;
			}
			auto peers = std::set<PeerId>();
			for (auto j = quint32(); j != chatCount; ++j) {
				auto serialized = quint64();
				stream >> serialized;
				const auto peerId = DeserializePeerId(serialized);
				if (stream.status() != QDataStream::Ok || !peerId) {
					return;
				}
				peers.insert(peerId);
			}
			if (id > 0 && !peers.empty()) {
				extras.emplace(FilterId(id), std::move(peers));
			}
		}
	}

	void save() {
		file.changed();
		file.save();
	}

	std::map<FilterId, std::set<PeerId>> extras;
	Vault::File file;
};

[[nodiscard]] Store *Get(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<Store>(session)
		: nullptr;
}

[[nodiscard]] int ServerLimit(not_null<Main::Session*> session) {
	return Data::PremiumLimits(session).dialogFiltersChatsCurrent();
}

} // namespace

bool Enabled() {
	return Config::UnlimitedFolderChats.current();
}

int EditorLimit(not_null<Main::Session*> session) {
	return Enabled() ? 100000 : ServerLimit(session);
}

Data::ChatFilter Merge(
		not_null<Main::Session*> session,
		Data::ChatFilter filter) {
	if (!Enabled()
		|| !filter.id()
		|| LocalFolders::IsLocal(filter.id())) {
		return filter;
	}
	const auto store = Get(session);
	if (!store) {
		return filter;
	}
	const auto i = store->extras.find(filter.id());
	if (i == store->extras.end() || i->second.empty()) {
		return filter;
	}
	auto always = base::duplicate(filter.always());
	auto changed = false;
	for (const auto peerId : i->second) {
		const auto history = session->data().history(peerId);
		if (!always.contains(history) && !filter.never().contains(history)) {
			always.insert(history);
			changed = true;
		}
	}
	if (!changed) {
		return filter;
	}
	return Data::ChatFilter(
		filter.id(),
		filter.title(),
		filter.iconEmoji(),
		filter.colorIndex(),
		filter.flags(),
		std::move(always),
		filter.pinned(),
		base::duplicate(filter.never()));
}

Data::ChatFilter Capture(
		not_null<Main::Session*> session,
		Data::ChatFilter filter) {
	if (!filter.id() || LocalFolders::IsLocal(filter.id())) {
		return filter;
	}
	const auto store = Get(session);
	if (!store) {
		return filter;
	}
	if (!Enabled()) {
		if (store->extras.erase(filter.id())) {
			store->save();
		}
		return filter;
	}
	auto extras = std::set<PeerId>();
	const auto limit = ServerLimit(session);
	const auto remaining = std::max(0, limit - int(filter.pinned().size()));
	auto index = 0;
	for (const auto &history : filter.always()) {
		if (ranges::contains(filter.pinned(), history)) {
			continue;
		}
		if (index >= remaining) {
			extras.insert(history->peer->id);
		}
		++index;
	}
	if (extras.empty()) {
		store->extras.erase(filter.id());
	} else {
		store->extras[filter.id()] = std::move(extras);
	}
	store->save();
	return filter;
}

bool OmitsFromServer(
		not_null<Main::Session*> session,
		FilterId id,
		not_null<History*> history) {
	if (!Enabled() || !id) {
		return false;
	}
	const auto store = Get(session);
	if (!store) {
		return false;
	}
	const auto i = store->extras.find(id);
	return (i != store->extras.end())
		&& i->second.contains(history->peer->id);
}

} // namespace Entiny::UnlimitedFolderChats
