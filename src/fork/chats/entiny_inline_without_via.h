#pragma once

#include "api/api_common.h"

#include <optional>

class PeerData;

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace InlineBots {
class Result;
} // namespace InlineBots

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Entiny::InlineWithoutVia {

[[nodiscard]] bool Enabled();
[[nodiscard]] bool CanSend(const InlineBots::Result *result);
[[nodiscard]] bool Restricted(PeerData *peer);
[[nodiscard]] bool Confirm(
	std::shared_ptr<ChatHelpers::Show> show,
	not_null<InlineBots::Result*> result,
	bool restricted,
	Fn<void()> send);
void AddMenuItem(
	not_null<Ui::PopupMenu*> menu,
	std::shared_ptr<ChatHelpers::Show> show,
	InlineBots::Result *result,
	Fn<void(Api::SendOptions)> send);
[[nodiscard]] bool Send(
	std::shared_ptr<ChatHelpers::Show> show,
	Api::SendAction action,
	not_null<InlineBots::Result*> result,
	std::optional<MsgId> localId = std::nullopt);

} // namespace Entiny::InlineWithoutVia
