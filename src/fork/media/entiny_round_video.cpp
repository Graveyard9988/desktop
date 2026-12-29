#include "entiny/media/entiny_round_video.h"

#include "entiny/config/entiny_config.h"
#include "editor/video/video_editor_common.h"

#include <algorithm>

namespace Entiny {
namespace {

[[nodiscard]] QRect CenterSquare(QRect area) {
	if (area.isEmpty()) {
		return {};
	}
	const auto side = std::min(area.width(), area.height()) & ~1;
	if (side < 2) {
		return {};
	}
	return QRect(
		area.x() + (area.width() - side) / 2,
		area.y() + (area.height() - side) / 2,
		side,
		side);
}

[[nodiscard]] QSize ProbeDisplaySize(
		const QString &filepath,
		const Ui::PreparedFileInformation::Video &video) {
	if (!filepath.isEmpty()) {
		const auto info = Media::Encode::ProbeSource(filepath);
		if (!info.display.isEmpty()) {
			return info.display;
		}
	}
	return video.thumbnail.size();
}

} // namespace

int RoundVideoEncodeSide() {
	return Config::RoundVideo512p.current()
		? kRoundVideo512pSide
		: kStockRoundVideoSide;
}

bool ShouldSendGalleryVideoAsRound(
		const Ui::PreparedFile &file,
		bool album,
		bool forceFile) {
	if (!Config::GalleryRoundVideo.current() || album || forceFile) {
		return false;
	}
	if (!file.information || file.type != Ui::PreparedFile::Type::Video) {
		return false;
	}
	const auto video = std::get_if<Ui::PreparedFileInformation::Video>(
		&file.information->media);
	return video
		&& !video->isGifv
		&& !video->isWebmSticker
		&& file.information->filemime != u"video/webm"_q
		&& !video->modifications.gif;
}

std::shared_ptr<Media::Encode::VideoSource> PrepareGalleryRoundSource(
		const QString &filepath,
		const QByteArray &content,
		const Ui::PreparedFileInformation::Video &video) {
	if (filepath.isEmpty() && content.isEmpty()) {
		return nullptr;
	}
	auto source = Editor::ComposeVideoSource(
		filepath,
		video.modifications,
		{},
		false);
	source.bytes = filepath.isEmpty() ? content : QByteArray();
	const auto display = ProbeDisplaySize(filepath, video);
	auto area = source.crop.isValid()
		? source.crop
		: QRect(QPoint(), display);
	if (!display.isEmpty()) {
		area &= QRect(QPoint(), display);
	}
	const auto square = CenterSquare(area);
	if (square.isEmpty()) {
		return nullptr;
	}
	const auto side = RoundVideoEncodeSide();
	source.crop = square;
	source.exactSize = QSize(side, side);
	source.targetShorterSide = 0;
	source.fpsLimit = 30.;
	source.mode = Media::Encode::VideoSource::Mode::Mp4;
	const auto from = std::max(source.from, crl::time(0));
	auto duration = video.duration;
	if (duration <= 0 && !filepath.isEmpty()) {
		duration = Media::Encode::ProbeSource(filepath).duration;
	}
	duration = std::max(duration, crl::time(0));
	const auto till = (source.till > from)
		? ((duration > 0) ? std::min(source.till, duration) : source.till)
		: duration;
	source.from = from;
	source.till = std::min(till, from + kRoundVideoMaxDuration);
	return std::make_shared<Media::Encode::VideoSource>(std::move(source));
}

}
