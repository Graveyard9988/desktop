#pragma once

#include <optional>

#include <QtCore/QString>

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::SearchDeeplink {

struct Action {
	QString display;
	QString url;
};

[[nodiscard]] std::optional<Action> Parse(const QString &query);

void Open(
	Window::SessionController *controller,
	const Action &action);

} // namespace Entiny::SearchDeeplink
