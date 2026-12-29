#pragma once

#include "data/data_types.h"

class History;

namespace Data {
class ChatFilter;
} // namespace Data

namespace Main {
class Session;
} // namespace Main

namespace Settings {
namespace Builder {
class SectionBuilder;
} // namespace Builder
} // namespace Settings

namespace Entiny::SystemFolders {

enum class Type : int {
	Administrator = 0,
	Bots = 1,
	Unread = 2,
	Groups = 3,
	Channels = 4,
};

inline constexpr auto kIdBase = FilterId(200000);
inline constexpr auto kTypeCount = 5;

[[nodiscard]] bool IsSystem(FilterId id);
[[nodiscard]] bool IsAdministrator(FilterId id);
[[nodiscard]] bool Enabled(not_null<Main::Session*> session, Type type);
[[nodiscard]] bool AnyEnabled(not_null<Main::Session*> session);
void SetEnabled(not_null<Main::Session*> session, Type type, bool enabled);
void Disable(not_null<Main::Session*> session, FilterId id);
void CaptureOrder(
	not_null<Main::Session*> session,
	const std::vector<FilterId> &order);
void Merge(
	not_null<Main::Session*> session,
	std::vector<Data::ChatFilter> &list);
void Apply(not_null<Main::Session*> session);
void Start(not_null<Main::Session*> session);
[[nodiscard]] bool ContainsAdministrator(not_null<History*> history);
[[nodiscard]] bool HasCustomTabs(not_null<Main::Session*> session);
void PlaceBeforeLocked(
	not_null<Main::Session*> session,
	std::vector<Data::ChatFilter> &display);
[[nodiscard]] int LockedFrom(
	not_null<Main::Session*> session,
	const std::vector<Data::ChatFilter> &display);
[[nodiscard]] bool CloudLocked(
	not_null<Main::Session*> session,
	const std::vector<Data::ChatFilter> &display,
	int index);
[[nodiscard]] bool SwipeBlocked(
	not_null<Main::Session*> session,
	const std::vector<Data::ChatFilter> &display,
	int index);
void AddSettingsRows(Settings::Builder::SectionBuilder &builder);

} // namespace Entiny::SystemFolders
