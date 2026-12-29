#pragma once

#include "data/data_types.h"

class History;
class HistoryItem;

namespace Entiny::SearchOnlyMatches {

void Apply(not_null<History*> history, const MessageIdsList &ids);
void Clear(not_null<History*> history);
[[nodiscard]] bool Hides(not_null<const HistoryItem*> item);

} // namespace Entiny::SearchOnlyMatches
