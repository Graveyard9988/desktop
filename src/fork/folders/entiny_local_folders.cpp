#include "entiny/folders/entiny_local_folders.h"

#include "boxes/peer_list_box.h"
#include "boxes/peer_list_controllers.h"
#include "data/data_chat_filters.h"
#include "data/data_folder.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "entiny/config/entiny_config.h"
#include "entiny/settings/entiny_row_descriptions.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDataStream>

#include <algorithm>
#include <climits>

namespace Entiny::LocalFolders {
namespace {

constexpr auto kVersion = quint32(1);
constexpr auto kMaxFolders = quint32(10000);
constexpr auto kMaxChats = quint32(100000);

struct Folder {
	FilterId id = 0;
	QString name;
	int pos = -1;
	std::vector<PeerId> chats;
};

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"local_folders"_q, [this](QDataStream &stream) {
		stream << kVersion << qint32(nextId) << quint32(folders.size());
		for (const auto &folder : folders) {
			stream << qint32(folder.id) << folder.name << qint32(folder.pos);
			stream << quint32(folder.chats.size());
			for (const auto peerId : folder.chats) {
				stream << quint64(SerializePeerId(peerId));
			}
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto storedNext = qint32();
		auto count = quint32();
		stream >> version >> storedNext >> count;
		if (version != kVersion || count > kMaxFolders) {
			return;
		}
		nextId = (storedNext >= kIdBase && storedNext < kIdEnd)
			? FilterId(storedNext)
			: kIdBase;
		for (auto i = quint32(); i != count; ++i) {
			auto id = qint32();
			auto name = QString();
			auto pos = qint32();
			auto chatCount = quint32();
			stream >> id >> name >> pos >> chatCount;
			if (stream.status() != QDataStream::Ok || chatCount > kMaxChats) {
				break;
			}
			auto chats = std::vector<PeerId>();
			for (auto j = quint32(); j != chatCount; ++j) {
				auto serialized = quint64();
				stream >> serialized;
				if (stream.status() != QDataStream::Ok) {
					break;
				}
				const auto peerId = DeserializePeerId(serialized);
				if (peerId && !ranges::contains(chats, peerId)) {
					chats.push_back(peerId);
				}
			}
			name = name.trimmed();
			if (IsLocal(FilterId(id))
				&& !name.isEmpty()
				&& !ranges::contains(folders, FilterId(id), &Folder::id)) {
				folders.push_back({
					FilterId(id),
					name,
					int(pos),
					std::move(chats),
				});
			}
		}
	}

	void save() {
		file.changed();
		file.save();
		updates.fire({});
	}

	FilterId nextId = kIdBase;
	std::vector<Folder> folders;
	Vault::File file;
	rpl::event_stream<> updates;
};

[[nodiscard]] Store *Find(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<Store>(session)
		: Vault::FindForSession<Store>(session);
}

[[nodiscard]] Folder *FindFolder(Store *store, FilterId id) {
	if (!store) {
		return nullptr;
	}
	const auto i = ranges::find(store->folders, id, &Folder::id);
	return (i == end(store->folders)) ? nullptr : &*i;
}

[[nodiscard]] Data::ChatFilter MakeFilter(
		not_null<Main::Session*> session,
		const Folder &folder) {
	auto always = base::flat_set<not_null<History*>>();
	for (const auto peerId : folder.chats) {
		always.emplace(session->data().history(peerId));
	}
	return Data::ChatFilter(
		folder.id,
		{ { folder.name }, true },
		QString(),
		std::nullopt,
		{},
		std::move(always),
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

[[nodiscard]] std::vector<PeerId> UniqueChats(
		const std::vector<PeerId> &chats) {
	auto result = std::vector<PeerId>();
	for (const auto peerId : chats) {
		if (peerId && !ranges::contains(result, peerId)) {
			result.push_back(peerId);
		}
	}
	return result;
}

[[nodiscard]] FilterId AllocateId(Store &store) {
	auto id = store.nextId;
	if (id < kIdBase || id >= kIdEnd) {
		id = kIdBase;
	}
	const auto start = id;
	while (ranges::contains(store.folders, id, &Folder::id)) {
		++id;
		if (id >= kIdEnd) {
			id = kIdBase;
		}
		if (id == start) {
			return 0;
		}
	}
	store.nextId = (id + 1 < kIdEnd) ? (id + 1) : kIdBase;
	return id;
}

class ChooseChatsController final : public ChatsListBoxController {
public:
	ChooseChatsController(
		not_null<Main::Session*> session,
		base::flat_set<PeerId> selected)
	: ChatsListBoxController(session)
	, _session(session)
	, _selected(std::move(selected)) {
	}

	[[nodiscard]] Main::Session &session() const override {
		return *_session;
	}

	void rowClicked(not_null<PeerListRow*> row) override {
		delegate()->peerListSetRowChecked(row, !row->checked());
	}

protected:
	void prepareViewHook() override {
		delegate()->peerListSetTitle(tr::lng_filters_add_chats());
		auto peers = std::vector<not_null<PeerData*>>();
		for (const auto id : _selected) {
			peers.push_back(_session->data().peer(id));
		}
		delegate()->peerListAddSelectedPeers(peers);
	}

	std::unique_ptr<Row> createRow(not_null<History*> history) override {
		return std::make_unique<Row>(history);
	}

private:
	const not_null<Main::Session*> _session;
	base::flat_set<PeerId> _selected;

};

void ShowManageBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	box->setTitle(tr::lng_entiny_local_folders_manage());
	box->addButton(tr::lng_filters_create(), [=] {
		box->closeBox();
		ShowEditor(controller, 0);
	});
	const auto store = Find(session);
	if (!store || store->folders.empty() || !Enabled(session)) {
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_local_folders_info(),
			st::boxLabel));
	} else {
		for (const auto &folder : store->folders) {
			const auto id = folder.id;
			box->addButton(rpl::single(folder.name), [=] {
				box->closeBox();
				ShowEditor(controller, id);
			});
		}
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

} // namespace

void ShowEditor(
		not_null<Window::SessionController*> controller,
		FilterId original) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto session = &controller->session();
		const auto lookup = Lookup(session, original);
		const auto editing = (original && lookup) ? *lookup : Data::ChatFilter();
		box->setTitle(original
			? rpl::single(editing.title().text.text)
			: tr::lng_filters_new());
		const auto name = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_filters_new_name(),
			editing.title().text.text));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_local_folders_info(),
			st::boxDividerLabel));
		const auto selected = box->lifetime().make_state<std::vector<PeerId>>(
			original ? Chats(session, original) : std::vector<PeerId>());
		const auto fill = box->lifetime().make_state<Fn<void()>>();
		const auto wrap = box->addRow(object_ptr<Ui::VerticalLayout>(box));
		*fill = [=] {
			wrap->clear();
			for (const auto peerId : *selected) {
				const auto peer = session->data().peer(peerId);
				wrap->add(object_ptr<Ui::FlatLabel>(
					wrap,
					peer->name(),
					st::boxLabel));
			}
		};
		(*fill)();
		box->addButton(tr::lng_filters_add_chats(), [=] {
			auto preselected = base::flat_set<PeerId>();
			for (const auto peerId : *selected) {
				preselected.emplace(peerId);
			}
			controller->show(Box<PeerListBox>(
				std::make_unique<ChooseChatsController>(session, preselected),
				[=](not_null<PeerListBox*> chatsBox) {
					chatsBox->addButton(tr::lng_settings_save(), [=] {
						auto next = std::vector<PeerId>();
						for (const auto peer : chatsBox->collectSelectedRows()) {
							next.push_back(peer->id);
						}
						*selected = UniqueChats(next);
						(*fill)();
						chatsBox->closeBox();
					});
					chatsBox->addButton(tr::lng_cancel(), [=] {
						chatsBox->closeBox();
					});
				}));
		});
		box->addButton(tr::lng_settings_save(), [=] {
			const auto title = name->getLastText();
			if (!original) {
				const auto id = Create(session, title, *selected);
				if (!id) {
					controller->showToast(
						tr::lng_entiny_local_folders_info(tr::now));
					return;
				}
			} else if (!Rename(session, original, title)
				|| !SetChats(session, original, *selected)) {
				controller->showToast(
					tr::lng_entiny_local_folders_info(tr::now));
				return;
			}
			box->closeBox();
			ShowManage(controller);
		});
		if (original) {
			box->addLeftButton(tr::lng_box_delete(), [=] {
				controller->show(Ui::MakeConfirmBox({
					.text = tr::lng_filters_remove_sure(),
					.confirmed = [=](Fn<void()> &&close) {
						close();
						Delete(session, original);
						box->closeBox();
						ShowManage(controller);
					},
					.confirmText = tr::lng_box_delete(),
				}));
			});
		}
		box->addButton(tr::lng_cancel(), [=] {
			box->closeBox();
			ShowManage(controller);
		});
	}));
}

bool IsLocal(FilterId id) {
	return id >= kIdBase && id < kIdEnd;
}

bool Enabled(not_null<Main::Session*> session) {
	return Config::LocalFolders.current() && Find(session);
}

FilterId NextId(not_null<Main::Session*> session) {
	const auto store = Find(session);
	if (!store) {
		return kIdBase;
	}
	auto id = store->nextId;
	if (id < kIdBase || id >= kIdEnd) {
		id = kIdBase;
	}
	const auto start = id;
	while (ranges::contains(store->folders, id, &Folder::id)) {
		++id;
		if (id >= kIdEnd) {
			id = kIdBase;
		}
		if (id == start) {
			return 0;
		}
	}
	return id;
}

std::optional<Data::ChatFilter> Lookup(
		not_null<Main::Session*> session,
		FilterId id) {
	if (!Enabled(session) || !IsLocal(id)) {
		return std::nullopt;
	}
	if (const auto folder = FindFolder(Find(session), id)) {
		return MakeFilter(session, *folder);
	}
	return std::nullopt;
}

FilterId Create(
		not_null<Main::Session*> session,
		const QString &name,
		const std::vector<PeerId> &chats) {
	if (!session->entinyReady() || !Config::LocalFolders.current()) {
		return 0;
	}
	const auto trimmed = name.trimmed();
	if (trimmed.isEmpty()) {
		return 0;
	}
	auto &store = Vault::ForSession<Store>(session);
	const auto id = AllocateId(store);
	if (!id) {
		return 0;
	}
	store.folders.push_back({
		id,
		trimmed,
		-1,
		UniqueChats(chats),
	});
	store.save();
	Apply(session);
	return id;
}

bool Save(
		not_null<Main::Session*> session,
		const Data::ChatFilter &filter) {
	if (!session->entinyReady()
		|| !Config::LocalFolders.current()
		|| !IsLocal(filter.id())) {
		return false;
	}
	const auto trimmed = filter.title().text.text.trimmed();
	if (trimmed.isEmpty()) {
		return false;
	}
	auto chats = std::vector<PeerId>();
	for (const auto history : filter.always()) {
		chats.push_back(history->peer->id);
	}
	for (const auto history : filter.pinned()) {
		chats.push_back(history->peer->id);
	}
	auto &store = Vault::ForSession<Store>(session);
	if (const auto folder = FindFolder(&store, filter.id())) {
		folder->name = trimmed;
		folder->chats = UniqueChats(chats);
	} else {
		store.folders.push_back({
			filter.id(),
			trimmed,
			-1,
			UniqueChats(chats),
		});
		if (store.nextId <= filter.id() && (filter.id() + 1) < kIdEnd) {
			store.nextId = filter.id() + 1;
		}
	}
	store.save();
	Apply(session);
	return true;
}

bool Rename(
		not_null<Main::Session*> session,
		FilterId id,
		const QString &name) {
	if (!session->entinyReady() || !Config::LocalFolders.current()) {
		return false;
	}
	const auto trimmed = name.trimmed();
	if (trimmed.isEmpty() || !IsLocal(id)) {
		return false;
	}
	auto &store = Vault::ForSession<Store>(session);
	const auto folder = FindFolder(&store, id);
	if (!folder) {
		return false;
	}
	if (folder->name == trimmed) {
		return true;
	}
	folder->name = trimmed;
	store.save();
	Apply(session);
	return true;
}

void Delete(not_null<Main::Session*> session, FilterId id) {
	if (!session->entinyReady() || !IsLocal(id)) {
		return;
	}
	auto &store = Vault::ForSession<Store>(session);
	const auto i = ranges::find(store.folders, id, &Folder::id);
	if (i == end(store.folders)) {
		return;
	}
	store.folders.erase(i);
	store.save();
	ClearFilterList(session, id);
	Apply(session);
}

std::vector<PeerId> Chats(
		not_null<Main::Session*> session,
		FilterId id) {
	if (!Enabled(session)) {
		return {};
	}
	const auto folder = FindFolder(Find(session), id);
	return folder ? folder->chats : std::vector<PeerId>();
}

bool SetChats(
		not_null<Main::Session*> session,
		FilterId id,
		const std::vector<PeerId> &chats) {
	if (!session->entinyReady() || !Config::LocalFolders.current()) {
		return false;
	}
	if (!IsLocal(id)) {
		return false;
	}
	auto &store = Vault::ForSession<Store>(session);
	const auto folder = FindFolder(&store, id);
	if (!folder) {
		return false;
	}
	auto next = UniqueChats(chats);
	if (folder->chats == next) {
		return true;
	}
	folder->chats = std::move(next);
	store.save();
	Apply(session);
	return true;
}

bool AddChat(
		not_null<Main::Session*> session,
		FilterId id,
		PeerId peerId) {
	if (!peerId) {
		return false;
	}
	auto chats = Chats(session, id);
	if (ranges::contains(chats, peerId)) {
		return true;
	}
	chats.push_back(peerId);
	return SetChats(session, id, chats);
}

bool RemoveChat(
		not_null<Main::Session*> session,
		FilterId id,
		PeerId peerId) {
	auto chats = Chats(session, id);
	const auto i = ranges::find(chats, peerId);
	if (i == end(chats)) {
		return false;
	}
	chats.erase(i);
	return SetChats(session, id, chats);
}

bool Contains(
		not_null<Main::Session*> session,
		not_null<History*> history,
		FilterId id) {
	if (!Enabled(session) || !IsLocal(id)) {
		return false;
	}
	const auto folder = FindFolder(Find(session), id);
	return folder && ranges::contains(folder->chats, history->peer->id);
}

void CaptureOrder(
		not_null<Main::Session*> session,
		const std::vector<FilterId> &order) {
	if (!session->entinyReady() || !Config::LocalFolders.current()) {
		return;
	}
	auto &store = Vault::ForSession<Store>(session);
	auto changed = false;
	for (auto i = 0; i != int(order.size()); ++i) {
		if (!IsLocal(order[i])) {
			continue;
		}
		const auto folder = FindFolder(&store, order[i]);
		if (folder && folder->pos != i) {
			folder->pos = i;
			changed = true;
		}
	}
	if (changed) {
		store.save();
	}
}

std::vector<FilterId> StripOrder(const std::vector<FilterId> &order) {
	auto result = std::vector<FilterId>();
	result.reserve(order.size());
	for (const auto id : order) {
		if (!IsLocal(id)) {
			result.push_back(id);
		}
	}
	return result;
}

void Merge(
		not_null<Main::Session*> session,
		std::vector<Data::ChatFilter> &list) {
	if (!Enabled(session)) {
		return;
	}
	auto pending = std::vector<std::pair<int, Data::ChatFilter>>();
	for (const auto &folder : Find(session)->folders) {
		pending.push_back({ folder.pos, MakeFilter(session, folder) });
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
	const auto store = Find(session);
	session->data().chatsFilters().entinyRebuildDisplay();
	if (!store) {
		return;
	}
	if (!Config::LocalFolders.current()) {
		for (const auto &folder : store->folders) {
			ClearFilterList(session, folder.id);
		}
		return;
	}
	RefreshMembership(session);
}

void Start(not_null<Main::Session*> session) {
	if (!session->entinyReady()) {
		return;
	}
	(void)Vault::ForSession<Store>(session);
	Apply(session);
	Config::LocalFolders.changes() | rpl::on_next([=] {
		Apply(session);
	}, session->lifetime());
	session->data().chatsFilters().changed() | rpl::on_next([=] {
		if (Enabled(session)) {
			RefreshMembership(session);
		}
	}, session->lifetime());
}

void ShowManage(not_null<Window::SessionController*> controller) {
	controller->show(Box(ShowManageBox, controller));
}

void AddSettingsRows(Settings::Builder::SectionBuilder &builder) {
	Settings::AddEntinyToggle(
		builder,
		u"entiny/local-folders"_q,
		tr::lng_entiny_local_folders(),
		Config::LocalFolders);
	const auto controller = builder.controller();
	if (!controller) {
		return;
	}
	Settings::AddEntinyNavRow(builder, {
		.id = u"entiny/local-folders-manage"_q,
		.title = tr::lng_entiny_local_folders_manage(),
		.description = Settings::EntinyRowDescription(
			u"entiny/local-folders-manage"_q),
		.shown = Config::LocalFolders.value(),
	}, [=] {
		ShowManage(controller);
	});
}

} // namespace Entiny::LocalFolders
