#pragma once

#include "base/flat_map.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonObject>
#include <QtCore/QString>

namespace Entiny::Archive {

[[nodiscard]] bool LooksLikeSqlite(const QString &path);
[[nodiscard]] bool ReadAyuDatabase(
	const QString &path,
	quint64 userId,
	QJsonObject &json,
	base::flat_map<QString, QByteArray> &files,
	const QString &mediaDir = QString());
[[nodiscard]] bool AyuMediaMissing(const QJsonObject &json);

} // namespace Entiny::Archive
