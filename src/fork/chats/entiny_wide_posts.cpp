#include "entiny/chats/entiny_wide_posts.h"

#include "base/flat_set.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "dialogs/dialogs_key.h"
#include "entiny/config/entiny_config.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"

#include <rpl/rpl.h>

#include <algorithm>

namespace Entiny::WidePosts {
namespace {

constexpr auto kWideMax = 0x3FFFFFF;

base::flat_set<not_null<Main::Session*>> Watched;

void RefreshVisible(not_null<Main::Session*> session) {
	for (const auto &window : session->windows()) {
		const auto history = window->activeChatCurrent().history();
		if (!history || !history->peer->isBroadcast()) {
			continue;
		}
		for (const auto &block : history->blocks) {
			for (const auto &view : block->messages) {
				session->data().requestItemResize(view->data());
			}
		}
	}
}

} // namespace

int MessageMaxWidth(
		not_null<const HistoryView::Element*> view,
		int stockMax) {
	Start(&view->history()->peer->session());
	if (!Config::WideChannelMedia.current()) {
		return stockMax;
	}
	const auto item = view->data();
	if (item->isService() || item->isFakeAboutView()) {
		return stockMax;
	}
	if (!item->history()->peer->isBroadcast()) {
		return stockMax;
	}
	return std::max(stockMax, kWideMax);
}

void Start(not_null<Main::Session*> session) {
	if (!Watched.emplace(session).second) {
		return;
	}
	session->lifetime().add([=] {
		Watched.remove(session);
	});
	Config::WideChannelMedia.changes() | rpl::on_next([=] {
		RefreshVisible(session);
	}, session->lifetime());
}

} // namespace Entiny::WidePosts
