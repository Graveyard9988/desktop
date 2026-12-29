#pragma once

#include "base/basic_types.h"

namespace Main {
class Session;
} // namespace Main

namespace HistoryView {
class Element;
} // namespace HistoryView

namespace Entiny::WidePosts {

[[nodiscard]] int MessageMaxWidth(
	not_null<const HistoryView::Element*> view,
	int stockMax);

void Start(not_null<Main::Session*> session);

} // namespace Entiny::WidePosts
