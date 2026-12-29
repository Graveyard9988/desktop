#include "entiny/media/entiny_anonymous_file_name.h"

#include "entiny/config/entiny_config.h"

#include <QtCore/QFileInfo>

namespace Entiny::AnonymousFileNames {
namespace {

[[nodiscard]] bool ImageExtension(const QString &ext) {
	return ext == u"jpg"_q
		|| ext == u"jpeg"_q
		|| ext == u"png"_q
		|| ext == u"webp"_q
		|| ext == u"heic"_q
		|| ext == u"heif"_q
		|| ext == u"avif"_q
		|| ext == u"gif"_q
		|| ext == u"bmp"_q
		|| ext == u"tif"_q
		|| ext == u"tiff"_q
		|| ext == u"dng"_q
		|| ext == u"raw"_q
		|| ext == u"arw"_q
		|| ext == u"cr2"_q
		|| ext == u"cr3"_q
		|| ext == u"nef"_q
		|| ext == u"orf"_q
		|| ext == u"rw2"_q;
}

[[nodiscard]] bool VideoExtension(const QString &ext) {
	return ext == u"mp4"_q
		|| ext == u"m4v"_q
		|| ext == u"mov"_q
		|| ext == u"mkv"_q
		|| ext == u"webm"_q
		|| ext == u"avi"_q
		|| ext == u"3gp"_q
		|| ext == u"3g2"_q
		|| ext == u"flv"_q
		|| ext == u"wmv"_q
		|| ext == u"mts"_q
		|| ext == u"m2ts"_q
		|| ext == u"mpeg"_q
		|| ext == u"mpg"_q;
}

} // namespace

std::optional<QString> Resolve(const QString &name, bool forceDocument) {
	if (!Config::AnonymousFileNames.current() || name.isEmpty()) {
		return std::nullopt;
	}
	const auto ext = QFileInfo(name).suffix().toLower();
	if (ext.isEmpty()) {
		return std::nullopt;
	} else if (!forceDocument && (ext == u"gif"_q || ext == u"webp"_q)) {
		return std::nullopt;
	} else if (ImageExtension(ext)) {
		return u"photo."_q + ext;
	} else if (VideoExtension(ext)) {
		return u"video."_q + ext;
	}
	return std::nullopt;
}

} // namespace Entiny::AnonymousFileNames
