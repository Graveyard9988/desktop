#pragma once

#include "base/basic_types.h"

class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Api {
class Transcribes;
} // namespace Api

namespace Entiny::AiTranscribe {

[[nodiscard]] bool CanUse(not_null<Main::Session*> session);
[[nodiscard]] bool Toggle(
	Api::Transcribes &transcribes,
	not_null<HistoryItem*> item);

} // namespace Entiny::AiTranscribe
