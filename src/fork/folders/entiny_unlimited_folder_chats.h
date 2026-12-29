#pragma once

#include "base/basic_types.h"
#include "data/data_chat_filters.h"

namespace Main {
class Session;
} // namespace Main

class History;

namespace Entiny::UnlimitedFolderChats {

[[nodiscard]] bool Enabled();
[[nodiscard]] int EditorLimit(not_null<Main::Session*> session);
[[nodiscard]] Data::ChatFilter Merge(
	not_null<Main::Session*> session,
	Data::ChatFilter filter);
[[nodiscard]] Data::ChatFilter Capture(
	not_null<Main::Session*> session,
	Data::ChatFilter filter);
[[nodiscard]] bool OmitsFromServer(
	not_null<Main::Session*> session,
	FilterId id,
	not_null<History*> history);

} // namespace Entiny::UnlimitedFolderChats
