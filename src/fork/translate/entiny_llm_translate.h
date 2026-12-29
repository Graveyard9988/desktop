#pragma once

#include "base/basic_types.h"

#include <memory>

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class TranslateProvider;
} // namespace Ui

namespace Entiny::LlmTranslate {

[[nodiscard]] bool Active(not_null<Main::Session*> session);
[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> Wrap(
	not_null<Main::Session*> session,
	std::unique_ptr<Ui::TranslateProvider> inner);

} // namespace Entiny::LlmTranslate
