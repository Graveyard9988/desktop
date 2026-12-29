#pragma once

#include "base/basic_types.h"

#include <QtCore/QString>

#include <optional>

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class GenericBox;
}

namespace Window {
class SessionController;
}

namespace Entiny::AiProfiles {

struct Profile {
	QString name;
	QString endpoint;
	QString model;
	QString key;
};

[[nodiscard]] std::optional<Profile> ForTask(
	not_null<::Main::Session*> session,
	int task);

void Show(
	not_null<Ui::GenericBox*> box,
	not_null<Window::SessionController*> controller);

} // namespace Entiny::AiProfiles
