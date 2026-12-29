#include "entiny/search/entiny_search_only_matches.h"
#include "history/view/history_view_element.h"

#include "base/flat_set.h"
#include "data/data_groups.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "history/history.h"
#include "history/history_item.h"

namespace Entiny::SearchOnlyMatches {
namespace {

History *_history = nullptr;
base::flat_set<FullMsgId> _ids;

void RefreshOne(not_null<History*> history) {
	for (const auto &block : history->blocks) {
		for (const auto &view : block->messages) {
			history->owner().requestItemViewRefresh(view->data());
		}
	}
	history->owner().sendHistoryChangeNotifications();
}

void Refresh(not_null<History*> history) {
	RefreshOne(history);
	if (const auto from = history->migrateFrom()) {
		RefreshOne(from);
	}
}

[[nodiscard]] bool SameChat(
		not_null<History*> a,
		not_null<History*> b) {
	return (a == b)
		|| (a->migrateFrom() == b)
		|| (b->migrateFrom() == a);
}

} // namespace

void Apply(not_null<History*> history, const MessageIdsList &ids) {
	_history = history;
	_ids.clear();
	for (const auto &id : ids) {
		_ids.emplace(id);
	}
	Refresh(history);
}

void Clear(not_null<History*> history) {
	if (!_history || !SameChat(history, _history)) {
		return;
	}
	const auto current = not_null<History*>{ _history };
	_history = nullptr;
	_ids.clear();
	Refresh(current);
}

bool Hides(not_null<const HistoryItem*> item) {
	if (!Config::SearchOnlyMatches.current()
		|| !_history
		|| !SameChat(item->history(), _history)) {
		return false;
	} else if (_ids.contains(item->fullId())) {
		return false;
	}
	if (const auto group = item->history()->owner().groups().find(item)) {
		for (const auto &entry : group->items) {
			if (_ids.contains(entry->fullId())) {
				return false;
			}
		}
	}
	return true;
}

} // namespace Entiny::SearchOnlyMatches
