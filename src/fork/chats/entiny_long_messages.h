#pragma once

#include "data/data_msg_id.h"

namespace HistoryView {
class Element;
} // namespace HistoryView

namespace Main {
class Session;
} // namespace Main

namespace Entiny::LongMessages {

void Apply(not_null<HistoryView::Element*> view, int width);
void Start(not_null<Main::Session*> session);
void Expand(FullMsgId id, not_null<Main::Session*> session);

} // namespace Entiny::LongMessages
