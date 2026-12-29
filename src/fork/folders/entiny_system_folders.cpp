#include "entiny/folders/entiny_system_folders.h"

#include "data/data_channel.h"
#include "data/data_chat.h"
#include "data/data_changes.h"
#include "data/data_chat_filters.h"
#include "data/data_folder.h"
#include "data/data_peer.h"
#include "data/data_premium_limits.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "dialogs/dialogs_entry.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "dialogs/dialogs_row.h"
#include "entiny/folders/entiny_folder_groups.h"
#include "entiny/folders/entiny_local_folders.h"
#include "entiny/settings/entiny_row_descriptions.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/detailed_settings_button.h"
#include "settings/settings_builder.h"
#include "settings/settings_common.h"
#include "ui/wrap/vertical_layout.h"
#include "styles/style_entiny_settings.h"
#include "styles/style_settings.h"

#include <QtCore/QDataStream>

#include <algorithm>
#include <climits>

namespace Entiny::SystemFolders {
namespace {

constexpr auto kVersion = quint32(1);

struct Entry {
	bool enabled = false;
	int pos = -1;
};

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"system_folders"_q, [this](QDataStream &stream) {
		stream << kVersion << quint32(kTypeCount);
		for (auto i = 0; i != kTypeCount; ++i) {
			stream << qint8(entries[i].enabled ? 1 : 0);
			stream << qint32(entries[i].pos);
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kVersion || count > quint32(kTypeCount)) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto enabled = qint8();
			auto pos = qint32();
			stream >> enabled >> pos;
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			entries[i].enabled = (enabled != 0);
			entries[i].pos = int(pos);
		}
	}

	void save() {
		file.changed();
		file.save();
		updates.fire({});
	}

	Entry entries[kTypeCount];
	Vault::File file;
	rpl::event_stream<> updates;
};

[[nodiscard]] Store *Find(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<Store>(session)
		: Vault::FindForSession<Store>(session);
}

[[nodiscard]] int TypeIndex(Type type) {
	return int(type);
}

[[nodiscard]] FilterId TypeId(Type type) {
	return kIdBase + TypeIndex(type);
}

[[nodiscard]] Type TypeFromId(FilterId id) {
	return Type(id - kIdBase);
}

[[nodiscard]] QString Title(Type type) {
	switch (type) {
	case Type::Administrator:
		return tr::lng_entiny_system_folder_administrator(tr::now);
	case Type::Bots:
		return tr::lng_entiny_system_folder_bots(tr::now);
	case Type::Unread:
		return tr::lng_entiny_system_folder_unread(tr::now);
	case Type::Groups:
		return tr::lng_entiny_system_folder_groups(tr::now);
	case Type::Channels:
		return tr::lng_entiny_system_folder_channels(tr::now);
	}
	return QString();
}

[[nodiscard]] Data::ChatFilter MakeFilter(Type type) {
	using Flag = Data::ChatFilter::Flag;
	const auto all = Flag::Contacts
		| Flag::NonContacts
		| Flag::Groups
		| Flag::Channels
		| Flag::Bots;
	const auto flags = [&]() -> Data::ChatFilter::Flags {
		switch (type) {
		case Type::Administrator: return all;
		case Type::Bots: return Flag::Bots;
		case Type::Unread: return all | Flag::NoRead;
		case Type::Groups: return Flag::Groups;
		case Type::Channels: return Flag::Channels;
		}
		return Flag();
	}();
	return Data::ChatFilter(
		TypeId(type),
		{ { Title(type) }, true },
		QString(),
		std::nullopt,
		flags,
		{},
		{},
		{});
}

void CollectEntries(
		not_null<Dialogs::MainList*> list,
		std::vector<not_null<Dialogs::Entry*>> &entries) {
	for (const auto &row : list->indexed()->all()) {
		entries.push_back(row->entry());
	}
}

void RefreshMembership(not_null<Main::Session*> session) {
	auto &data = session->data();
	auto entries = std::vector<not_null<Dialogs::Entry*>>();
	CollectEntries(data.chatsList(), entries);
	if (const auto folder = data.folderLoaded(Data::Folder::kId)) {
		CollectEntries(folder->chatsList(), entries);
	}
	for (const auto &entry : entries) {
		if (entry->folderKnown()) {
			data.refreshChatListEntry(entry);
		}
	}
}

void ClearFilterList(not_null<Main::Session*> session, FilterId id) {
	auto &data = session->data();
	const auto list = data.chatsFilters().chatsList(id);
	auto entries = std::vector<not_null<Dialogs::Entry*>>();
	CollectEntries(list, entries);
	for (const auto &entry : entries) {
		if (entry->inChatList(id)) {
			entry->removeFromChatList(id, list);
		}
	}
}

[[nodiscard]] bool OnDevice(FilterId id) {
	return IsSystem(id) || LocalFolders::IsLocal(id) || FolderGroups::IsGroup(id);
}

} // namespace

bool IsSystem(FilterId id) {
	return id >= kIdBase && id < (kIdBase + kTypeCount);
}

bool IsAdministrator(FilterId id) {
	return id == TypeId(Type::Administrator);
}

bool Enabled(not_null<Main::Session*> session, Type type) {
	const auto store = Find(session);
	return store && store->entries[TypeIndex(type)].enabled;
}

bool AnyEnabled(not_null<Main::Session*> session) {
	const auto store = Find(session);
	if (!store) {
		return false;
	}
	for (const auto &entry : store->entries) {
		if (entry.enabled) {
			return true;
		}
	}
	return false;
}

void SetEnabled(not_null<Main::Session*> session, Type type, bool enabled) {
	if (!session->entinyReady()) {
		return;
	}
	auto &store = Vault::ForSession<Store>(session);
	auto &entry = store.entries[TypeIndex(type)];
	if (entry.enabled == enabled) {
		return;
	}
	entry.enabled = enabled;
	if (enabled && entry.pos < 0) {
		entry.pos = 1;
	}
	store.save();
	Apply(session);
}

void Disable(not_null<Main::Session*> session, FilterId id) {
	if (!IsSystem(id)) {
		return;
	}
	SetEnabled(session, TypeFromId(id), false);
}

void CaptureOrder(
		not_null<Main::Session*> session,
		const std::vector<FilterId> &order) {
	if (!session->entinyReady()) {
		return;
	}
	auto &store = Vault::ForSession<Store>(session);
	auto changed = false;
	for (auto i = 0; i != int(order.size()); ++i) {
		if (!IsSystem(order[i])) {
			continue;
		}
		auto &entry = store.entries[TypeIndex(TypeFromId(order[i]))];
		if (entry.pos != i) {
			entry.pos = i;
			changed = true;
		}
	}
	if (changed) {
		store.save();
	}
}

void Merge(
		not_null<Main::Session*> session,
		std::vector<Data::ChatFilter> &list) {
	const auto store = Find(session);
	if (!store) {
		return;
	}
	auto pending = std::vector<std::pair<int, Data::ChatFilter>>();
	for (auto i = 0; i != kTypeCount; ++i) {
		if (!store->entries[i].enabled) {
			continue;
		}
		pending.push_back({
			store->entries[i].pos,
			MakeFilter(Type(i)),
		});
	}
	ranges::stable_sort(pending, [](const auto &a, const auto &b) {
		const auto left = (a.first < 0) ? INT_MAX : a.first;
		const auto right = (b.first < 0) ? INT_MAX : b.first;
		return left < right;
	});
	for (auto &item : pending) {
		const auto minIndex = (!list.empty() && !list.front().id()) ? 1 : 0;
		const auto index = (item.first < 0)
			? int(list.size())
			: std::clamp(item.first, minIndex, int(list.size()));
		list.insert(begin(list) + index, std::move(item.second));
	}
}

void Apply(not_null<Main::Session*> session) {
	session->data().chatsFilters().entinyRebuildDisplay();
	for (auto i = 0; i != kTypeCount; ++i) {
		if (!Enabled(session, Type(i))) {
			ClearFilterList(session, TypeId(Type(i)));
		}
	}
	if (AnyEnabled(session)) {
		RefreshMembership(session);
	}
}

void Start(not_null<Main::Session*> session) {
	if (!session->entinyReady()) {
		return;
	}
	(void)Vault::ForSession<Store>(session);
	Apply(session);
	session->changes().peerUpdates(
		Data::PeerUpdate::Flag::Rights
	) | rpl::on_next([=](const Data::PeerUpdate &update) {
		if (!Enabled(session, Type::Administrator)) {
			return;
		}
		if (const auto history = session->data().historyLoaded(update.peer)) {
			session->data().chatsFilters().refreshHistory(history);
		}
	}, session->lifetime());
}

bool ContainsAdministrator(not_null<History*> history) {
	const auto peer = history->peer;
	if (const auto chat = peer->asChat()) {
		return chat->amCreator() || chat->hasAdminRights();
	} else if (const auto channel = peer->asChannel()) {
		return !channel->isCommunity()
			&& (channel->amCreator() || channel->hasAdminRights());
	}
	return false;
}

bool HasCustomTabs(not_null<Main::Session*> session) {
	return AnyEnabled(session)
		|| LocalFolders::Enabled(session)
		|| FolderGroups::Enabled(session);
}

void PlaceBeforeLocked(
		not_null<Main::Session*> session,
		std::vector<Data::ChatFilter> &display) {
	if (!HasCustomTabs(session)) {
		return;
	}
	if (const auto first = LockedFrom(session, display)) {
		std::stable_partition(begin(display) + first, end(display), [](const auto &filter) {
			return OnDevice(filter.id());
		});
	}
}

int LockedFrom(
		not_null<Main::Session*> session,
		const std::vector<Data::ChatFilter> &display) {
	const auto &cloud = session->data().chatsFilters().list();
	const auto limit = Data::PremiumLimits(session).dialogFiltersCurrent() + 1;
	if (limit >= int(cloud.size())) {
		return 0;
	}
	for (auto i = 0; i != int(display.size()); ++i) {
		const auto id = display[i].id();
		if (!OnDevice(id)
			&& ranges::contains(begin(cloud) + limit, end(cloud), id, &Data::ChatFilter::id)) {
			return i;
		}
	}
	return 0;
}

bool CloudLocked(
		not_null<Main::Session*> session,
		const std::vector<Data::ChatFilter> &display,
		int index) {
	if (index < 0 || index >= int(display.size())) {
		return false;
	} else if (OnDevice(display[index].id())) {
		return false;
	}
	const auto lockedFrom = LockedFrom(session, display);
	return lockedFrom && (index >= lockedFrom);
}

bool SwipeBlocked(
		not_null<Main::Session*> session,
		const std::vector<Data::ChatFilter> &display,
		int index) {
	return index < 0
		|| index >= int(display.size())
		|| CloudLocked(session, display, index);
}

void AddSettingsRows(Settings::Builder::SectionBuilder &builder) {
	const auto session = builder.session();
	const auto add = [&](
			const QString &id,
			rpl::producer<QString> title,
			Type type) {
		const auto current = [=] { return Enabled(session, type); };
		auto toggled = rpl::producer<bool>(rpl::single(current()));
		if (const auto store = Find(session)) {
			toggled = rpl::single(
				rpl::empty
			) | rpl::then(
				store->updates.events()
			) | rpl::map(current);
		}
		auto description = Settings::EntinyRowDescription(id);
		if (!description) {
			description = rpl::single(QString());
		}
		builder.addControl({
			.factory = [=, toggled = std::move(toggled)](
					not_null<Ui::VerticalLayout*> container) mutable {
				auto button = object_ptr<DetailedSettingsButton>(
					container,
					rpl::duplicate(title),
					rpl::duplicate(description),
					Settings::IconDescriptor{},
					std::move(toggled),
					st::entinyDetailedRow);
				button->toggledChanges(
				) | rpl::filter([=](bool enabled) {
					return enabled != current();
				}) | rpl::on_next([=](bool enabled) {
					SetEnabled(session, type, enabled);
				}, button->lifetime());
				return button;
			},
			.id = id,
			.title = std::move(title),
		});
	};
	add(
		u"entiny/system-folder-administrator"_q,
		tr::lng_entiny_system_folder_administrator(),
		Type::Administrator);
	add(
		u"entiny/system-folder-bots"_q,
		tr::lng_entiny_system_folder_bots(),
		Type::Bots);
	add(
		u"entiny/system-folder-unread"_q,
		tr::lng_entiny_system_folder_unread(),
		Type::Unread);
	add(
		u"entiny/system-folder-groups"_q,
		tr::lng_entiny_system_folder_groups(),
		Type::Groups);
	add(
		u"entiny/system-folder-channels"_q,
		tr::lng_entiny_system_folder_channels(),
		Type::Channels);
}

} // namespace Entiny::SystemFolders
