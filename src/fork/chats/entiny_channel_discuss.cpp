#include "entiny/chats/entiny_channel_discuss.h"

#include "data/data_channel.h"
#include "data/data_peer.h"
#include "entiny/config/entiny_config.h"
#include "window/window_session_controller.h"

namespace Entiny::Chats {

ChannelData *ChannelBottomDiscussion(const PeerData *peer) {
	if (!Config::ChannelBottomDiscuss.current() || !peer) {
		return nullptr;
	}
	const auto channel = peer->asBroadcast();
	if (!channel || !channel->amIn()) {
		return nullptr;
	}
	return channel->discussionLink();
}

bool OpenChannelBottomDiscussion(
		not_null<Window::SessionController*> controller,
		PeerData *peer) {
	const auto discussion = ChannelBottomDiscussion(peer);
	if (!discussion) {
		return false;
	}
	controller->showPeerHistory(
		discussion,
		Window::SectionShow::Way::Forward);
	return true;
}

bool CanWriteWithoutJoin(const ChannelData *channel) {
	return channel
		&& Config::SendToDiscussWithoutJoin.current()
		&& !channel->amIn()
		&& channel->isMegagroup()
		&& (channel->flags() & ChannelDataFlag::HasLink)
		&& !channel->joinToWrite();
}

} // namespace Entiny::Chats
