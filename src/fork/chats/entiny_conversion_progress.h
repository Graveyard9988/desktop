#pragma once

#include "base/algorithm.h"
#include "data/data_document.h"
#include "data/data_photo.h"
#include "entiny/chats/entiny_media_status.h"
#include "entiny/config/entiny_config.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "ui/cached_round_corners.h"
#include "ui/chat/chat_style.h"
#include "ui/painter.h"
#include "styles/style_chat.h"
#include "styles/style_chat_style.h"

#include <algorithm>
#include <type_traits>

namespace Entiny::Chats {

template <typename Payload>
[[nodiscard]] const Data::UploadState *MediaConversionUpload(
		HistoryView::Context context,
		not_null<const HistoryItem*> item,
		not_null<Payload*> data) {
	if (!Config::ConversionProgress.current()) {
		return nullptr;
	}
	const auto media = MediaForStatus(context, item);
	if (!media
		|| !item->out()
		|| (!item->isSending() && !item->isEditingMedia())) {
		return nullptr;
	}
	if constexpr (std::is_same_v<Payload, PhotoData>) {
		if (media->photo() != data.get() || data->extendedMediaPreview()) {
			return nullptr;
		}
	} else {
		static_assert(std::is_same_v<Payload, DocumentData>);
		if (media->document() != data.get() || data->storyMedia()) {
			return nullptr;
		}
	}
	const auto upload = data->uploadingData.get();
	if (!upload || !upload->preparing || upload->waitingForAlbum) {
		return nullptr;
	}
	return upload;
}

template <typename Payload>
[[nodiscard]] bool MediaConversionPreparing(
		HistoryView::Context context,
		not_null<const HistoryItem*> item,
		not_null<Payload*> data) {
	return MediaConversionUpload(context, item, data) != nullptr;
}

template <typename Payload>
[[nodiscard]] float64 MediaConversionRadialProgress(
		HistoryView::Context context,
		not_null<const HistoryItem*> item,
		not_null<Payload*> data) {
	const auto upload = MediaConversionUpload(context, item, data);
	return upload ? std::clamp(upload->prepareProgress, 0., 1.) : -1.;
}

template <typename Payload>
[[nodiscard]] QString MediaConversionProgressText(
		HistoryView::Context context,
		not_null<const HistoryItem*> item,
		not_null<Payload*> data) {
	const auto upload = MediaConversionUpload(context, item, data);
	if (!upload) {
		return {};
	}
	const auto percent = std::clamp(
		int(base::SafeRound(upload->prepareProgress * 100.)),
		0,
		99);
	return tr::lng_entiny_conversion_progress_value(
		tr::now,
		lt_percent,
		QString::number(percent));
}

template <typename Payload>
void PaintMediaConversionProgress(
		QPainter &p,
		const Ui::ChatPaintContext &paint,
		HistoryView::Context context,
		not_null<const HistoryItem*> item,
		not_null<Payload*> data,
		const QRect &tile,
		const QRect &control) {
	if (paint.skipDrawingParts != Ui::ChatPaintContext::SkipDrawingParts::None) {
		return;
	}
	const auto text = MediaConversionProgressText(context, item, data);
	if (text.isEmpty()) {
		return;
	}
	const auto &font = st::msgDateFont;
	const auto padding = st::msgDateImgPadding;
	const auto gap = st::msgDateImgDelta;
	const auto h = font->height + 2 * padding.y();
	const auto available = tile.adjusted(gap, gap, -gap, -h - gap);
	const auto w = font->width(text) + 2 * padding.x();
	const auto rect = QRect(
		control.x() + (control.width() - w) / 2,
		control.bottom() + 1 + gap,
		w,
		h);
	if (!available.isValid() || !available.contains(rect)) {
		return;
	}
	const auto image = paint.imageStyle();
	p.save();
	p.setClipRect(rect, Qt::IntersectClip);
	Ui::FillRoundRect(p, rect, image->msgDateImgBg, image->msgDateImgBgCorners);
	p.setFont(font);
	p.setPen(paint.st->msgDateImgFg());
	p.drawText(rect, Qt::AlignCenter, text);
	p.restore();
}

} // namespace Entiny::Chats
