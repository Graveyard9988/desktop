#pragma once

#include <optional>

#include <QtCore/QString>

namespace Entiny::AnonymousFileNames {

[[nodiscard]] std::optional<QString> Resolve(
	const QString &name,
	bool forceDocument);

} // namespace Entiny::AnonymousFileNames
