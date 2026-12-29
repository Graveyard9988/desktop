#include "entiny/folders/entiny_folder_groups.h"

#include "data/data_chat_filters.h"
#include "data/data_folder.h"
#include "data/data_session.h"
#include "dialogs/dialogs_indexed_list.h"
#include "dialogs/dialogs_main_list.h"
#include "entiny/config/entiny_config.h"
#include "entiny/folders/entiny_local_folders.h"
#include "entiny/folders/entiny_system_folders.h"
#include "entiny/settings/entiny_row_descriptions.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/settings_builder.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/vertical_list.h"
#include "ui/widgets/checkbox.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDataStream>

#include <algorithm>

namespace Entiny::FolderGroups {
namespace {

constexpr auto kVersion = quint32(1);
constexpr auto kFirstId = FilterId(-2);

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"folder_groups"_q, [this](QDataStream &stream) {
		stream << kVersion << qint32(nextId) << quint32(groups.size());
		for (const auto &group : groups) {
			stream << qint32(group.id) << group.name;
			stream << quint32(group.children.size());
			for (const auto child : group.children) {
				stream << qint32(child);
			}
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto storedNext = qint32();
		auto count = quint32();
		stream >> version >> storedNext >> count;
		if (version != kVersion) {
			return;
		}
		nextId = (storedNext <= kFirstId) ? FilterId(storedNext) : kFirstId;
		for (auto i = quint32(); i != count; ++i) {
			auto id = qint32();
			auto name = QString();
			auto childCount = quint32();
			stream >> id >> name >> childCount;
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			auto children = std::vector<FilterId>();
			for (auto j = quint32(); j != childCount; ++j) {
				auto child = qint32();
				stream >> child;
				if (stream.status() != QDataStream::Ok) {
					break;
				}
				if (child > 0) {
					children.push_back(FilterId(child));
				}
			}
			name = name.trimmed();
			if (id <= kFirstId && !name.isEmpty() && children.size() >= 2) {
				groups.push_back({ FilterId(id), name, std::move(children) });
			}
		}
	}

	void save() {
		file.changed();
		file.save();
		updates.fire({});
	}

	FilterId nextId = kFirstId;
	std::vector<Group> groups;
	Vault::File file;
	rpl::event_stream<> updates;
};

[[nodiscard]] Store *Find(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<Store>(session)
		: Vault::FindForSession<Store>(session);
}

[[nodiscard]] const Data::ChatFilter *FindFilter(
		const std::vector<Data::ChatFilter> &list,
		FilterId id) {
	const auto i = ranges::find(list, id, &Data::ChatFilter::id);
	return (i == end(list)) ? nullptr : &*i;
}

[[nodiscard]] Data::ChatFilter MakeFilter(const Group &group) {
	return Data::ChatFilter(
		group.id,
		{ { group.name }, true },
		QString(),
		std::nullopt,
		{},
		{},
		{},
		{});
}

void ShowManageBox(not_null<Ui::GenericBox*> box, not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	box->setTitle(tr::lng_entiny_folder_groups_manage());
	box->addButton(tr::lng_entiny_folder_group_create(), [=] {
		if (Available(session, 0).size() < 2) {
			controller->showToast(tr::lng_entiny_folder_group_need_folders(tr::now));
			return;
		}
		box->closeBox();
		ShowEditor(controller, 0);
	});
	const auto groups = Read(session);
	if (groups.empty()) {
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_folder_groups_info(),
			st::boxLabel));
	}
	for (const auto &group : groups) {
		const auto id = group.id;
		box->addButton(rpl::single(group.name), [=] {
			box->closeBox();
			ShowEditor(controller, id);
		});
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

} // namespace

void ShowEditor(
		not_null<Window::SessionController*> controller,
		FilterId original) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto session = &controller->session();
		const auto groups = Read(session);
		const auto current = ranges::find(groups, original, &Group::id);
		const auto editing = (original && current != end(groups))
			? *current
			: Group();
		box->setTitle(original
			? rpl::single(editing.name)
			: tr::lng_entiny_folder_group_create());
		const auto name = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_filters_new_name(),
			editing.name));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_folder_group_choose(),
			st::boxDividerLabel));
		const auto available = Available(session, original);
		const auto selected = box->lifetime().make_state<base::flat_set<FilterId>>();
		for (const auto child : editing.children) {
			selected->emplace(child);
		}
		const auto &filters = session->data().chatsFilters().membershipList();
		for (const auto id : available) {
			const auto filter = FindFilter(filters, id);
			const auto title = filter
				? filter->title().text.text
				: QString::number(id);
			const auto checkbox = box->addRow(object_ptr<Ui::Checkbox>(
				box,
				title,
				selected->contains(id)));
			checkbox->checkedChanges() | rpl::on_next([=](bool checked) {
				if (checked) {
					selected->emplace(id);
				} else {
					selected->remove(id);
				}
			}, checkbox->lifetime());
		}
		box->addButton(tr::lng_settings_save(), [=] {
			auto children = std::vector<FilterId>();
			for (const auto id : available) {
				if (selected->contains(id)) {
					children.push_back(id);
				}
			}
			if (!Save(session, original, name->getLastText(), children)) {
				controller->showToast(tr::lng_entiny_folder_group_changed(tr::now));
				return;
			}
			box->closeBox();
			ShowManage(controller);
		});
		if (original) {
			box->addLeftButton(tr::lng_entiny_folder_group_delete(), [=] {
				controller->show(Ui::MakeConfirmBox({
					.text = tr::lng_entiny_folder_group_delete_info(),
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

bool IsGroup(FilterId id) {
	return id <= kFirstId;
}

bool Enabled(not_null<Main::Session*> session) {
	return Config::FolderGroups.current() && Find(session);
}

std::vector<Group> Read(not_null<Main::Session*> session) {
	const auto store = Find(session);
	return (store && Config::FolderGroups.current())
		? store->groups
		: std::vector<Group>();
}

FilterId GroupFor(not_null<Main::Session*> session, FilterId id) {
	if (!Enabled(session) || !id) {
		return 0;
	}
	for (const auto &group : Find(session)->groups) {
		if (ranges::contains(group.children, id)
			&& FindFilter(session->data().chatsFilters().displayList(), group.id)) {
			return group.id;
		}
	}
	return 0;
}

FilterId TabId(not_null<Main::Session*> session, FilterId id) {
	if (IsGroup(id)) {
		return id;
	}
	const auto group = GroupFor(session, id);
	return group ? group : id;
}

std::vector<FilterId> Children(
		not_null<Main::Session*> session,
		FilterId groupId) {
	if (!Enabled(session)) {
		return {};
	}
	for (const auto &group : Find(session)->groups) {
		if (group.id == groupId) {
			const auto &list = session->data().chatsFilters().membershipList();
			auto result = std::vector<FilterId>();
			for (const auto child : group.children) {
				if (FindFilter(list, child)) {
					result.push_back(child);
				}
			}
			return result;
		}
	}
	return {};
}

bool Contains(
		not_null<Main::Session*> session,
		not_null<History*> history,
		FilterId groupId,
		bool ignoreFakeUnread) {
	const auto &list = session->data().chatsFilters().membershipList();
	for (const auto child : Children(session, groupId)) {
		if (const auto filter = FindFilter(list, child)) {
			if (filter->contains(history, ignoreFakeUnread)) {
				return true;
			}
		}
	}
	return false;
}

std::vector<FilterId> Available(
		not_null<Main::Session*> session,
		FilterId editing) {
	auto taken = base::flat_set<FilterId>();
	if (const auto store = Find(session)) {
		for (const auto &group : store->groups) {
			if (group.id == editing) {
				continue;
			}
			for (const auto child : group.children) {
				taken.emplace(child);
			}
		}
	}
	auto result = std::vector<FilterId>();
	const auto &list = session->data().chatsFilters().membershipList();
	for (auto i = 0; i != int(list.size()); ++i) {
		const auto id = list[i].id();
		if (!id || taken.contains(id)) {
			continue;
		}
		if (SystemFolders::CloudLocked(session, list, i)
			&& !SystemFolders::IsSystem(id)) {
			continue;
		}
		result.push_back(id);
	}
	return result;
}

bool Save(
		not_null<Main::Session*> session,
		FilterId original,
		const QString &name,
		const std::vector<FilterId> &children) {
	if (!session->entinyReady() || !Config::FolderGroups.current()) {
		return false;
	}
	const auto trimmed = name.trimmed();
	if (trimmed.isEmpty()) {
		return false;
	}
	auto ids = std::vector<FilterId>();
	for (const auto id : children) {
		if (!ranges::contains(ids, id)) {
			ids.push_back(id);
		}
	}
	const auto available = Available(session, original);
	if (ids.size() < 2) {
		return false;
	}
	for (const auto id : ids) {
		if (!ranges::contains(available, id)) {
			return false;
		}
	}
	auto &store = Vault::ForSession<Store>(session);
	if (!original) {
		auto id = store.nextId;
		while (ranges::contains(store.groups, id, &Group::id)) {
			--id;
		}
		store.groups.push_back({ id, trimmed, std::move(ids) });
		store.nextId = id - 1;
	} else {
		const auto i = ranges::find(store.groups, original, &Group::id);
		if (i == end(store.groups)) {
			return false;
		}
		*i = { original, trimmed, std::move(ids) };
	}
	store.save();
	Apply(session);
	return true;
}

void Delete(not_null<Main::Session*> session, FilterId id) {
	if (!session->entinyReady()) {
		return;
	}
	auto &store = Vault::ForSession<Store>(session);
	const auto i = ranges::find(store.groups, id, &Group::id);
	if (i == end(store.groups)) {
		return;
	}
	store.groups.erase(i);
	store.save();
	Apply(session);
}

void Prune(not_null<Main::Session*> session) {
	const auto store = Find(session);
	if (!store
		|| store->groups.empty()
		|| !session->data().chatsFilters().loaded()) {
		return;
	}
	const auto &list = session->data().chatsFilters().membershipList();
	auto live = base::flat_set<FilterId>();
	for (const auto &filter : list) {
		if (filter.id()) {
			live.emplace(filter.id());
		}
	}
	auto updated = std::vector<Group>();
	for (auto group : store->groups) {
		group.children.erase(
			std::remove_if(begin(group.children), end(group.children), [&](FilterId id) {
				return !live.contains(id)
					&& !SystemFolders::IsSystem(id)
					&& !(LocalFolders::IsLocal(id) && !LocalFolders::Enabled(session));
			}),
			end(group.children));
		if (group.children.size() >= 2) {
			updated.push_back(std::move(group));
		}
	}
	if (updated.size() != store->groups.size()
		|| !ranges::equal(updated, store->groups, [](const Group &a, const Group &b) {
			return a.id == b.id && a.children == b.children;
		})) {
		store->groups = std::move(updated);
		store->save();
	}
}

void Collapse(
		not_null<Main::Session*> session,
		std::vector<Data::ChatFilter> &list) {
	if (!Enabled(session)) {
		return;
	}
	auto byChild = base::flat_map<FilterId, Group>();
	for (const auto &group : Find(session)->groups) {
		auto present = 0;
		for (const auto child : group.children) {
			if (FindFilter(list, child)) {
				++present;
			}
		}
		if (present < 2) {
			continue;
		}
		for (const auto child : group.children) {
			byChild.emplace(child, group);
		}
	}
	if (byChild.empty()) {
		return;
	}
	auto next = std::vector<Data::ChatFilter>();
	auto added = base::flat_set<FilterId>();
	next.reserve(list.size());
	for (auto &filter : list) {
		const auto i = byChild.find(filter.id());
		if (i == end(byChild)) {
			next.push_back(std::move(filter));
			continue;
		}
		if (added.emplace(i->second.id).second) {
			next.push_back(MakeFilter(i->second));
		}
	}
	list = std::move(next);
}

std::vector<FilterId> ExpandOrder(
		not_null<Main::Session*> session,
		const std::vector<FilterId> &order) {
	if (!Enabled(session)) {
		return order;
	}
	auto result = std::vector<FilterId>();
	result.reserve(order.size());
	for (const auto id : order) {
		if (!IsGroup(id)) {
			result.push_back(id);
			continue;
		}
		for (const auto child : Children(session, id)) {
			result.push_back(child);
		}
	}
	return result;
}

void RefreshMembership(not_null<Main::Session*> session) {
	auto &data = session->data();
	auto entries = std::vector<not_null<Dialogs::Entry*>>();
	const auto collect = [&](not_null<Dialogs::MainList*> list) {
		for (const auto &row : list->indexed()->all()) {
			entries.push_back(row->entry());
		}
	};
	collect(data.chatsList());
	if (const auto folder = data.folderLoaded(Data::Folder::kId)) {
		collect(folder->chatsList());
	}
	for (const auto &entry : entries) {
		if (entry->folderKnown()) {
			data.refreshChatListEntry(entry);
		}
	}
}

void Apply(not_null<Main::Session*> session) {
	session->data().chatsFilters().entinyRebuildDisplay();
	if (Enabled(session)) {
		RefreshMembership(session);
	}
}

void Start(not_null<Main::Session*> session) {
	if (!session->entinyReady()) {
		return;
	}
	(void)Vault::ForSession<Store>(session);
	Apply(session);
	Config::FolderGroups.changes() | rpl::on_next([=] {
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
		u"entiny/folder-groups"_q,
		tr::lng_entiny_folder_groups(),
		Config::FolderGroups);
	const auto controller = builder.controller();
	if (!controller) {
		return;
	}
	Settings::AddEntinyNavRow(builder, {
		.id = u"entiny/folder-groups-manage"_q,
		.title = tr::lng_entiny_folder_groups_manage(),
		.description = Settings::EntinyRowDescription(
			u"entiny/folder-groups-manage"_q),
		.shown = Config::FolderGroups.value(),
	}, [=] {
		ShowManage(controller);
	});
}

} // namespace Entiny::FolderGroups
