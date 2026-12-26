#pragma once

#include <QtCore/QFile>
#include <QtGui/QFontDatabase>
#include <QtGui/QRawFont>

namespace Entiny::Fonts {

inline QString LinuxStartupFamily(QString (*fontPath)(const QString &)) {
	const auto load = [&](const QString &weight) {
		const auto resource = QStringLiteral(":/entiny/fonts/OverusedGrotesk-")
			+ weight + QStringLiteral(".ttf");
		QFile source(resource);
		if (!source.open(QIODevice::ReadOnly) || source.size() <= 0) {
			return -1;
		}
		const auto bytes = source.readAll();
		if (bytes.size() != source.size()) {
			return -1;
		}
		for (auto attempt = 0; attempt != 2; ++attempt) {
			const auto path = fontPath(resource);
			if (path.isEmpty()) {
				continue;
			}
			QFile file(path);
			if (file.open(QIODevice::ReadOnly)
				&& file.size() == bytes.size()
				&& file.readAll() == bytes) {
				const auto id = QFontDatabase::addApplicationFont(path);
				if (id >= 0) {
					return id;
				}
			}
		}
		return -1;
	};

	auto ids = QList<int>();
	auto family = QString();
	for (const auto weight : { "Regular", "Medium", "SemiBold", "Bold" }) {
		const auto id = load(QString::fromLatin1(weight));
		if (id < 0) {
			continue;
		}
		const auto names = QFontDatabase::applicationFontFamilies(id);
		if (names.isEmpty() || (!family.isEmpty() && !names.contains(family))) {
			QFontDatabase::removeApplicationFont(id);
			continue;
		}
		ids.push_back(id);
		if (family.isEmpty()) {
			family = names.front();
		}
	}
	if (ids.size() == 4) {
		return family;
	}

	const auto installed = QFontDatabase::families();
	for (const auto &candidate : {
			QStringLiteral("Noto Sans"),
			QStringLiteral("DejaVu Sans"),
			QFontDatabase::systemFont(QFontDatabase::GeneralFont).family() }) {
		if (!installed.contains(candidate)) {
			continue;
		}
		const auto raw = QRawFont::fromFont(QFont(candidate));
		if (!raw.isValid() || raw.familyName() == family
			|| !raw.supportsCharacter(QChar(u'A'))) {
			continue;
		}
		for (const auto id : ids) {
			QFontDatabase::removeApplicationFont(id);
		}
		return candidate;
	}
	return family;
}

} // namespace Entiny::Fonts
