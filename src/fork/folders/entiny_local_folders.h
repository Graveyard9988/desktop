#pragma once

#include "data/data_peer_id.h"
#include "data/data_types.h"

#include <optional>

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

namespace Entiny::LocalFolders {

inline constexpr auto kIdBase = FilterId(100000);
inline constexpr auto kIdEnd = FilterId(200000);

[[nodiscard]] bool IsLocal(FilterId id);
[[nodiscard]] bool Enabled(not_null<Main::Session*> session);
[[nodiscard]] FilterId NextId(not_null<Main::Session*> session);
[[nodiscard]] std::optional<Data::ChatFilter> Lookup(
	not_null<Main::Session*> session,
	FilterId id);
[[nodiscard]] FilterId Create(
	not_null<Main::Session*> session,
	const QString &name,
	const std::vector<PeerId> &chats = {});
[[nodiscard]] bool Save(
	not_null<Main::Session*> session,
	const Data::ChatFilter &filter);
[[nodiscard]] bool Rename(
	not_null<Main::Session*> session,
	FilterId id,
	const QString &name);
void Delete(not_null<Main::Session*> session, FilterId id);
[[nodiscard]] std::vector<PeerId> Chats(
	not_null<Main::Session*> session,
	FilterId id);
[[nodiscard]] bool SetChats(
	not_null<Main::Session*> session,
	FilterId id,
	const std::vector<PeerId> &chats);
[[nodiscard]] bool AddChat(
	not_null<Main::Session*> session,
	FilterId id,
	PeerId peerId);
[[nodiscard]] bool RemoveChat(
	not_null<Main::Session*> session,
	FilterId id,
	PeerId peerId);
[[nodiscard]] bool Contains(
	not_null<Main::Session*> session,
	not_null<History*> history,
	FilterId id);
void CaptureOrder(
	not_null<Main::Session*> session,
	const std::vector<FilterId> &order);
[[nodiscard]] std::vector<FilterId> StripOrder(
	const std::vector<FilterId> &order);
void Merge(
	not_null<Main::Session*> session,
	std::vector<Data::ChatFilter> &list);
void Apply(not_null<Main::Session*> session);
void Start(not_null<Main::Session*> session);
void ShowManage(not_null<Window::SessionController*> controller);
void ShowEditor(
	not_null<Window::SessionController*> controller,
	FilterId original);
void AddSettingsRows(Settings::Builder::SectionBuilder &builder);

} // namespace Entiny::LocalFolders
