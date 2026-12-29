#pragma once

#include "base/basic_types.h"

class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Api {
class Transcribes;
} // namespace Api

namespace Entiny::AiSummary {

[[nodiscard]] bool CanUse(not_null<Main::Session*> session);
[[nodiscard]] bool CanShow(not_null<const HistoryItem*> item);
[[nodiscard]] bool Toggle(
	Api::Transcribes &transcribes,
	not_null<HistoryItem*> item);

} // namespace Entiny::AiSummary
