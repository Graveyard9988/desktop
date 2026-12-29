#pragma once

#include "base/basic_types.h"

class HistoryItem;
struct WebPageData;

namespace Entiny::WebPreviewSpoiler {

[[nodiscard]] bool Covered(
	not_null<HistoryItem*> item,
	not_null<WebPageData*> data);

} // namespace Entiny::WebPreviewSpoiler
