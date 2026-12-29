#include "entiny/media/entiny_video_files.h"

#include "data/data_document.h"
#include "entiny/config/entiny_config.h"

#include <QtCore/QFileInfo>

namespace Entiny::VideoFiles {
namespace {

[[nodiscard]] bool KnownExtension(const QString &name) {
	const auto ext = QFileInfo(name).suffix().toLower();
	return (ext == u"mp4"_q)
		|| (ext == u"m4v"_q)
		|| (ext == u"mov"_q)
		|| (ext == u"mkv"_q)
		|| (ext == u"webm"_q)
		|| (ext == u"3gp"_q);
}

} // namespace

bool CanPlay(not_null<const DocumentData*> document) {
	if (!Config::PlayVideoFiles.current()) {
		return false;
	} else if (document->isVideoFile()
		|| document->isVideoMessage()
		|| document->isAnimation()
		|| document->isGifv()
		|| document->sticker()) {
		return false;
	}
	return document->mimeString().startsWith(u"video/"_q)
		&& KnownExtension(document->filename());
}

} // namespace Entiny::VideoFiles
