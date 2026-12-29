#pragma once

#include "api/api_common.h"

class DocumentData;

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Entiny::PacklessSticker {

[[nodiscard]] bool Enabled();
[[nodiscard]] bool SendingWebm();
[[nodiscard]] bool CanSend(not_null<DocumentData*> document);
void AddMenuItem(
	not_null<Ui::PopupMenu*> menu,
	std::shared_ptr<ChatHelpers::Show> show,
	not_null<DocumentData*> document,
	Api::SendOptions options = {});
void Send(
	std::shared_ptr<ChatHelpers::Show> show,
	not_null<DocumentData*> document,
	Api::SendOptions options = {});

} // namespace Entiny::PacklessSticker
