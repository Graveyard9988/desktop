#pragma once

class ChannelData;

namespace Main {
class Session;
} // namespace Main

namespace Window {
class SessionController;
} // namespace Window

class QString;

namespace MTP {
class Error;
} // namespace MTP

namespace Entiny::ChannelPreview {

void Start(not_null<Main::Session*> session);
[[nodiscard]] bool Offer(
	not_null<Window::SessionController*> controller,
	const QString &hash,
	bool broadcast,
	bool megagroup,
	bool requestNeeded,
	bool priced);
[[nodiscard]] bool IsPreview(const ChannelData *channel);
void Keep(not_null<ChannelData*> channel);
void LeaveIfPreview(ChannelData *channel);

}
