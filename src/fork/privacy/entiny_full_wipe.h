#pragma once

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::FullWipe {

void RunIfRequested();
void Confirm(not_null<Window::SessionController*> controller);

}
