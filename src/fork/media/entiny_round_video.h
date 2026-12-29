#pragma once

#include "media/media_video_encode.h"
#include "ui/chat/attach/attach_prepare.h"

#include "base/basic_types.h"

#include <memory>

namespace Entiny {

inline constexpr auto kStockRoundVideoSide = 400;
inline constexpr auto kRoundVideo512pSide = 512;
inline constexpr auto kRoundVideoMaxDuration = crl::time(60 * 1000);

[[nodiscard]] int RoundVideoEncodeSide();

[[nodiscard]] bool ShouldSendGalleryVideoAsRound(
	const Ui::PreparedFile &file,
	bool album,
	bool forceFile);

[[nodiscard]] std::shared_ptr<Media::Encode::VideoSource> PrepareGalleryRoundSource(
	const QString &filepath,
	const QByteArray &content,
	const Ui::PreparedFileInformation::Video &video);

}
