#pragma once

class ChannelData;
class PeerData;

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::Chats {

[[nodiscard]] ChannelData *ChannelBottomDiscussion(const PeerData *peer);
[[nodiscard]] bool OpenChannelBottomDiscussion(
	not_null<Window::SessionController*> controller,
	PeerData *peer);
[[nodiscard]] bool CanWriteWithoutJoin(const ChannelData *channel);

} // namespace Entiny::Chats
