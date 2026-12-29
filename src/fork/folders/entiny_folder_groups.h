#pragma once

#include "data/data_types.h"

class History;

namespace Data {
class ChatFilter;
} // namespace Data

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

namespace Settings {
namespace Builder {
class SectionBuilder;
} // namespace Builder
} // namespace Settings

namespace Entiny::FolderGroups {

struct Group {
	FilterId id = 0;
	QString name;
	std::vector<FilterId> children;
};

[[nodiscard]] bool IsGroup(FilterId id);
[[nodiscard]] bool Enabled(not_null<Main::Session*> session);
[[nodiscard]] std::vector<Group> Read(not_null<Main::Session*> session);
[[nodiscard]] FilterId GroupFor(
	not_null<Main::Session*> session,
	FilterId id);
[[nodiscard]] FilterId TabId(
	not_null<Main::Session*> session,
	FilterId id);
[[nodiscard]] std::vector<FilterId> Children(
	not_null<Main::Session*> session,
	FilterId groupId);
[[nodiscard]] bool Contains(
	not_null<Main::Session*> session,
	not_null<History*> history,
	FilterId groupId,
	bool ignoreFakeUnread = false);
[[nodiscard]] std::vector<FilterId> Available(
	not_null<Main::Session*> session,
	FilterId editing);
[[nodiscard]] bool Save(
	not_null<Main::Session*> session,
	FilterId original,
	const QString &name,
	const std::vector<FilterId> &children);
void Delete(not_null<Main::Session*> session, FilterId id);
void Prune(not_null<Main::Session*> session);
void Collapse(
	not_null<Main::Session*> session,
	std::vector<Data::ChatFilter> &list);
[[nodiscard]] std::vector<FilterId> ExpandOrder(
	not_null<Main::Session*> session,
	const std::vector<FilterId> &order);
void Apply(not_null<Main::Session*> session);
void Start(not_null<Main::Session*> session);
void ShowManage(not_null<Window::SessionController*> controller);
void ShowEditor(
	not_null<Window::SessionController*> controller,
	FilterId original);
void AddSettingsRows(Settings::Builder::SectionBuilder &builder);

} // namespace Entiny::FolderGroups
