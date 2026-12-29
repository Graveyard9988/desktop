#pragma once

#include "base/basic_types.h"
#include "data/data_msg_id.h"

#include <vector>

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::MessageShot {

void AddAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	const std::vector<FullMsgId> &ids);

} // namespace Entiny::MessageShot
