#include "entiny/chats/entiny_poll_settings.h"

#include "entiny/config/entiny_config.h"

#include <QtCore/QJsonArray>

namespace Entiny::PollSettings {
namespace {

using Flag = PollData::Flag;
using Flags = PollData::Flags;

[[nodiscard]] Flags RememberedBits() {
	return Flag::MultiChoice | Flag::OpenAnswers | Flag::ShuffleAnswers;
}

} // namespace

PollData::Flags Apply(PollData::Flags chosen, PollData::Flags disabled) {
	if (!Config::RememberPollSettings.current()
		|| (chosen & Flag::Quiz)
		|| (disabled & Flag::Quiz)) {
		return chosen;
	}
	const auto stored = StoredList(u"poll_last_flags"_q);
	if (stored.isEmpty()) {
		return chosen;
	}
	const auto remembered = Flags::from_raw(
		static_cast<Flags::Type>(stored.at(0).toInt()));
	chosen &= ~RememberedBits();
	chosen |= (remembered & RememberedBits());
	chosen &= ~disabled;
	return chosen;
}

void Remember(PollData::Flags flags) {
	if (!Config::RememberPollSettings.current() || (flags & Flag::Quiz)) {
		return;
	}
	auto stored = QJsonArray();
	stored.append(int(flags.value() & RememberedBits().value()));
	StoreList(u"poll_last_flags"_q, stored);
}

} // namespace Entiny::PollSettings
