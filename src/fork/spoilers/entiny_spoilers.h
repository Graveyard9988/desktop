#pragma once

#include "base/basic_types.h"

class HistoryItem;

namespace Entiny::Spoilers {

[[nodiscard]] bool RevealsText(const HistoryItem *item = nullptr);
[[nodiscard]] bool RevealsMedia(not_null<HistoryItem*> item);

} // namespace Entiny::Spoilers
