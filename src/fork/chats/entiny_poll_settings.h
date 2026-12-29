#pragma once

#include "data/data_poll.h"

namespace Entiny::PollSettings {

[[nodiscard]] PollData::Flags Apply(
	PollData::Flags chosen,
	PollData::Flags disabled);
void Remember(PollData::Flags flags);

} // namespace Entiny::PollSettings
