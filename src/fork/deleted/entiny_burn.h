#pragma once

#include "base/basic_types.h"
#include "data/data_msg_id.h"

class History;
class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::Burn {

[[nodiscard]] bool IsBurned(not_null<HistoryItem*> item);
[[nodiscard]] bool IsBurned(
	not_null<Main::Session*> session,
	FullMsgId id);
[[nodiscard]] bool HasPeer(not_null<History*> history);
[[nodiscard]] bool HasAny(not_null<Main::Session*> session);
[[nodiscard]] bool KeepsLocally(not_null<HistoryItem*> item);

void Mark(not_null<HistoryItem*> item);
void Forget(not_null<HistoryItem*> item);

void AddAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	HistoryItem *item);

} // namespace Entiny::Burn
