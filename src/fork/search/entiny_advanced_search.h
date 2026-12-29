#pragma once

#include "api/api_messages_search.h"
#include "base/basic_types.h"

class HistoryItem;
class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Entiny::AdvancedSearch {

struct Query {
	QString raw;
	QString serverQuery;
	PeerData *from = nullptr;
	int minDate = 0;
	int maxDate = 0;
	bool active = false;
};

[[nodiscard]] Query Parse(
	not_null<Main::Session*> session,
	const QString &raw);

void Filter(
	not_null<Main::Session*> session,
	const Query &query,
	Api::FoundMessages &found);

[[nodiscard]] int MediaFilter(const Query &query);

} // namespace Entiny::AdvancedSearch
