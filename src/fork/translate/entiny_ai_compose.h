#pragma once

#include "ui/text/text_entity.h"

#include <memory>

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class Show;
} // namespace Ui

namespace Entiny::AiCompose {

[[nodiscard]] bool Intercept(
	not_null<Main::Session*> session,
	std::shared_ptr<Ui::Show> show,
	const TextWithEntities &text,
	Fn<void(QString)> apply);

} // namespace Entiny::AiCompose
