#pragma once

#include <functional>

class History;

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::AttachSaved {

[[nodiscard]] bool Offer(
	not_null<Window::SessionController*> controller,
	History *history,
	Fn<void()> chooseFiles);

}
