#include "entiny/restrictions/entiny_protected_quote.h"
#include "data/data_file_origin.h"

#include "api/api_common.h"
#include "api/api_media.h"
#include "apiwrap.h"
#include "core/file_location.h"
#include "data/data_changes.h"
#include "data/data_chat_participant_status.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_drafts.h"
#include "data/data_groups.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "data/data_thread.h"
#include "data/data_types.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "base/flat_set.h"
#include "base/weak_ptr.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "storage/localimageloader.h"
#include "ui/chat/attach/attach_prepare.h"
#include "ui/image/image.h"
#include "ui/text/text_entity.h"
#include "ui/toast/toast.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_peer_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include <rpl/rpl.h>

#include <QtCore/QBuffer>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

#include <memory>
#include <optional>

namespace Entiny::ProtectedQuote {
namespace {

[[nodiscard]] TextWithEntities SourceText(
		not_null<HistoryItem*> item,
		const HistoryView::SelectedQuote &quote) {
	if (!quote.highlight.quote.empty()) {
		return quote.highlight.quote;
	} else if (!item->originalText().empty()) {
		return item->originalText();
	}
	if (const auto group = item->history()->owner().groups().find(item)) {
		for (const auto &entry : group->items) {
			if (!entry->originalText().empty()) {
				return entry->originalText();
			}
		}
	}
	return TextWithEntities();
}

[[nodiscard]] TextWithTags BuildQuote(
		const QString &title,
		const TextWithEntities &body) {
	auto text = title;
	text.append(QChar('\n')).append(body.text);
	const auto shift = int(text.size() - body.text.size());
	auto entities = EntitiesInText();
	entities.push_back(
		EntityInText(EntityType::Blockquote, 0, int(text.size())));
	entities.push_back(
		EntityInText(EntityType::Bold, 0, int(title.size())));
	for (const auto &entity : body.entities) {
		const auto type = entity.type();
		if (type != EntityType::Blockquote && type != EntityType::Pre) {
			auto shifted = entity;
			shifted.shiftRight(shift);
			entities.push_back(shifted);
		}
	}
	auto result = TextWithTags();
	result.text = text.append(QChar('\n'));
	result.tags = TextUtilities::ConvertEntitiesToTextTags(entities);
	return result;
}

bool PutIntoDraft(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		TextWithTags text) {
	const auto history = thread->owningHistory();
	const auto topicRootId = thread->topicRootId();
	const auto monoforumPeerId = thread->monoforumPeerId();
	const auto draft = history->localDraft(topicRootId, monoforumPeerId);
	if (!Data::CanSendTexts(thread)
		|| (draft && draft->hasRichMessage())) {
		controller->showToast(tr::lng_share_cant(tr::now));
		return false;
	}
	auto reply = FullReplyTo();
	auto suggest = SuggestOptions();
	auto webpage = Data::WebPageDraft();
	if (draft) {
		const auto shift = int(text.text.size());
		text.text += draft->textWithTags.text;
		for (auto tag : draft->textWithTags.tags) {
			tag.offset += shift;
			text.tags.push_back(tag);
		}
		reply = draft->reply;
		suggest = draft->suggest;
		webpage = draft->webpage;
	}
	reply.topicRootId = topicRootId;
	reply.monoforumPeerId = monoforumPeerId;
	const auto end = int(text.text.size());
	history->setLocalDraft(std::make_unique<Data::Draft>(
		text,
		reply,
		suggest,
		MessageCursor(end, end, Ui::kQFixedMax),
		webpage));
	history->clearLocalEditDraft(topicRootId, monoforumPeerId);
	history->session().changes().entryUpdated(
		thread,
		Data::EntryUpdate::Flag::LocalDraftSet);
	controller->showThread(thread);
	return true;
}

[[nodiscard]] bool ProtectedSource(
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	return item
		&& item->isRegular()
		&& !item->isService()
		&& !item->isEphemeral()
		&& !item->isSponsored()
		&& !item->richPage()
		&& (&item->history()->session() == &controller->session())
		&& (item->forbidsForward()
			|| !item->history()->peer->allowsForwarding());
}

[[nodiscard]] Data::Media *SendableMedia(HistoryItem *item) {
	if (!item) {
		return nullptr;
	}
	const auto media = item->media();
	if (!media
		|| media->webpage()
		|| media->ttlSecondsSingleView()
		|| (media->invoice() && Data::HasUnpaidMedia(*media->invoice()))) {
		return nullptr;
	}
	return (media->photo() || media->document()) ? media : nullptr;
}

[[nodiscard]] HistoryItemsList SourceItems(not_null<HistoryItem*> item) {
	if (const auto group = item->history()->owner().groups().find(item)) {
		return group->items;
	}
	return { item };
}

[[nodiscard]] bool HasForwardableContent(not_null<HistoryItem*> item) {
	auto hasText = false;
	auto hasMedia = false;
	for (const auto &entry : SourceItems(item)) {
		if (SendableMedia(entry)) {
			hasMedia = true;
		}
		auto body = entry->originalText();
		TextUtilities::Trim(body);
		if (!body.empty()) {
			hasText = true;
		}
	}
	return hasMedia || hasText;
}

[[nodiscard]] bool CanResend(
		not_null<Data::Thread*> thread,
		ChatRestriction permission) {
	const auto peer = thread->peer();
	const auto user = peer->asUser();
	return Data::CanSend(thread, permission)
		&& !peer->slowmodeSecondsLeft()
		&& !peer->starsPerMessageChecked()
		&& (!user || !user->hasStarsPerMessage() || user->messageMoneyRestrictionsKnown());
}

[[nodiscard]] Api::SendAction ResendAction(not_null<Data::Thread*> thread) {
	auto action = Api::SendAction(thread);
	action.replyTo.monoforumPeerId = thread->monoforumPeerId();
	action.clearDraft = false;
	return action;
}

[[nodiscard]] int64 MaxForwardBytes(not_null<Main::Session*> session) {
	return session->premium() ? kFileSizePremiumLimit : kFileSizeLimit;
}

struct ForwardPart {
	FullMsgId id;
	TextWithTags caption;
	QString displayName;
	QByteArray bytes;
	QImage picture;
	Core::FileLocation location;
	VoiceWaveform waveform;
	crl::time duration = 0;
	ChatRestriction rights = ChatRestriction::SendOther;
	Ui::PreparedFile::Type fileType = Ui::PreparedFile::Type::File;
	SendMediaType sendType = SendMediaType::File;
	bool spoiler = false;
	bool photo = false;
	bool voice = false;
	bool round = false;
	bool video = false;
};

[[nodiscard]] std::optional<ForwardPart> PreparePart(
		not_null<HistoryItem*> item,
		int64 maxBytes) {
	const auto media = SendableMedia(item);
	if (!media) {
		return std::nullopt;
	}
	auto part = ForwardPart();
	part.id = item->fullId();
	part.caption = {
		item->originalText().text,
		TextUtilities::ConvertEntitiesToTextTags(item->originalText().entities),
	};
	part.spoiler = media->hasSpoiler();
	if (const auto photo = media->photo()) {
		part.photo = true;
		part.fileType = Ui::PreparedFile::Type::Photo;
		part.sendType = SendMediaType::Photo;
		part.rights = ChatRestriction::SendPhotos;
		const auto view = photo->createMediaView();
		if (view && view->loaded()) {
			part.bytes = view->imageBytes(Data::PhotoSize::Large);
			const auto image = part.bytes.isEmpty()
				? view->image(Data::PhotoSize::Large)
				: nullptr;
			part.picture = image ? image->original() : QImage();
		} else {
			photo->load(Data::PhotoSize::Large, item->fullId());
		}
		return part;
	}
	const auto document = media->document();
	if (!document || document->size > maxBytes) {
		return std::nullopt;
	}
	part.displayName = document->filename();
	part.rights = document->requiredSendRight();
	part.voice = document->isVoiceMessage();
	part.round = document->isVideoMessage();
	part.video = document->isVideoFile();
	part.duration = document->duration();
	part.waveform = (part.voice && document->voice())
		? document->voice()->waveform
		: VoiceWaveform();
	part.fileType = document->isVideoFile()
		? Ui::PreparedFile::Type::Video
		: document->isSong()
		? Ui::PreparedFile::Type::Music
		: Ui::PreparedFile::Type::File;
	part.sendType = SendMediaType::File;
	if (const auto view = document->createMediaView()) {
		if (const auto bytes = view->bytes(); !bytes.isEmpty()) {
			part.bytes = bytes;
			return part;
		}
		if (!part.voice && !part.round) {
			view->automaticLoad(item->fullId(), item);
		}
	}
	const auto &location = document->location(true);
	if (!location.isEmpty() && !location.inMediaCache()) {
		part.location = location;
	} else if (part.voice || part.round) {
		if (const auto view = document->createMediaView()) {
			view->automaticLoad(item->fullId(), item);
		}
	}
	return part;
}

[[nodiscard]] QByteArray ReadPart(ForwardPart source, int64 maxBytes) {
	if (!source.bytes.isEmpty()) {
		return (source.bytes.size() <= maxBytes)
			? std::move(source.bytes)
			: QByteArray();
	}
	if (!source.picture.isNull()) {
		auto bytes = QByteArray();
		auto buffer = QBuffer(&bytes);
		return (buffer.open(QIODevice::WriteOnly) && source.picture.save(&buffer, "JPG"))
			? bytes
			: QByteArray();
	}
	if (source.location.check() && source.location.accessEnable()) {
		const auto &path = source.location.name();
		auto file = QFile(path);
		auto bytes = QByteArray();
		if (!QFileInfo(path).isSymLink() && file.open(QIODevice::ReadOnly)
			&& file.size() == source.location.size && file.size() <= maxBytes) {
			bytes = file.read(maxBytes + 1);
			if (bytes.size() != source.location.size || file.error() != QFileDevice::NoError
				|| QFileInfo(path).isSymLink() || !source.location.check()) {
				bytes.clear();
			}
		}
		file.close();
		source.location.accessDisable();
		return bytes;
	}
	return {};
}

[[nodiscard]] Ui::PreparedFile MakePreparedFile(ForwardPart part) {
	auto file = Ui::PreparedFile(QString());
	file.content = std::move(part.bytes);
	file.size = file.content.size();
	file.caption = std::move(part.caption);
	file.displayName = part.displayName;
	file.type = part.fileType;
	file.spoiler = part.spoiler;
	return file;
}

[[nodiscard]] bool AlbumGroupable(const std::vector<ForwardPart> &parts) {
	if (parts.size() < 2 || int(parts.size()) > Ui::MaxAlbumItems()) {
		return false;
	}
	auto photoVideo = true;
	auto files = true;
	auto music = true;
	for (const auto &part : parts) {
		if (part.voice || part.round) {
			return false;
		}
		photoVideo = photoVideo && (part.photo || part.video);
		files = files && !part.photo && !part.video && !part.voice && !part.round;
		music = music && (part.fileType == Ui::PreparedFile::Type::Music);
	}
	return photoVideo || files || music;
}

void SendPrepared(
		not_null<Main::Session*> session,
		not_null<Data::Thread*> thread,
		std::vector<ForwardPart> parts) {
	auto &api = session->api();
	const auto action = ResendAction(thread);
	if (AlbumGroupable(parts)) {
		auto list = Ui::PreparedList();
		auto photoVideo = true;
		for (auto &part : parts) {
			photoVideo = photoVideo && (part.photo || part.video);
			list.files.push_back(MakePreparedFile(std::move(part)));
		}
		api.sendFiles(
			std::move(list),
			photoVideo ? SendMediaType::Photo : SendMediaType::File,
			std::make_shared<SendingAlbum>(),
			action);
		return;
	}
	for (auto &part : parts) {
		if (part.voice || part.round) {
			api.sendVoiceMessage(
				part.bytes,
				part.waveform,
				part.duration,
				part.round,
				{},
				{},
				action);
			if (!part.caption.text.isEmpty()) {
				auto message = Api::MessageToSend(action);
				message.textWithTags = part.caption;
				message.webPage.removed = true;
				api.sendMessage(std::move(message));
			}
			continue;
		}
		auto list = Ui::PreparedList();
		const auto type = part.sendType;
		list.files.push_back(MakePreparedFile(std::move(part)));
		api.sendFiles(std::move(list), type, nullptr, action);
	}
}

[[nodiscard]] bool PartLocallyReady(const ForwardPart &part) {
	return !part.bytes.isEmpty()
		|| !part.picture.isNull()
		|| !part.location.isEmpty();
}

[[nodiscard]] bool PartFailed(not_null<HistoryItem*> item) {
	const auto media = SendableMedia(item);
	if (!media) {
		return false;
	}
	if (const auto photo = media->photo()) {
		return photo->failed(Data::PhotoSize::Large);
	}
	if (const auto document = media->document()) {
		return document->status == FileDownloadFailed
			|| document->cancelled();
	}
	return false;
}

void StartPartLoad(
		not_null<HistoryItem*> item,
		std::vector<std::shared_ptr<Data::PhotoMedia>> &photos,
		std::vector<std::shared_ptr<Data::DocumentMedia>> &documents) {
	const auto media = SendableMedia(item);
	if (!media) {
		return;
	}
	if (const auto photo = media->photo()) {
		auto view = photo->createMediaView();
		photo->load(Data::PhotoSize::Large, item->fullId());
		photos.push_back(std::move(view));
		return;
	}
	if (const auto document = media->document()) {
		auto view = document->createMediaView();
		if (view) {
			view->automaticLoad(item->fullId(), item);
			documents.push_back(std::move(view));
		}
	}
}

void FinishForwardedMedia(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		FullMsgId source,
		int64 maxBytes,
		std::vector<ForwardPart> prepared,
		Fn<void(bool)> done = nullptr) {
	crl::async([
			weak = base::make_weak(controller),
			target = base::make_weak(thread),
			source,
			maxBytes,
			parts = std::move(prepared),
			done = std::move(done)]() mutable {
		auto ready = std::vector<ForwardPart>();
		ready.reserve(parts.size());
		for (auto &part : parts) {
			part.bytes = ReadPart(part, maxBytes);
			part.picture = QImage();
			if (part.bytes.isEmpty()) {
				ready.clear();
				break;
			}
			ready.push_back(std::move(part));
		}
		crl::on_main([
				weak,
				target,
				source,
				ready = std::move(ready),
				done = std::move(done)]() mutable {
			const auto finish = [&](bool ok) {
				if (done) {
					done(ok);
				}
			};
			const auto strong = weak.get();
			const auto thread = target.get();
			if (!strong || !thread || !Config::AllowProtectedForward.current()
				|| strong->showFrozenError()) {
				finish(false);
				return;
			}
			if (ready.empty()
				|| !strong->session().data().message(source)) {
				strong->showToast(tr::lng_share_cant(tr::now));
				finish(false);
				return;
			}
			for (const auto &part : ready) {
				if (!strong->session().data().message(part.id)
					|| !CanResend(thread, part.rights)
					|| (!part.caption.text.isEmpty()
						&& !Data::CanSendTexts(thread))) {
					strong->showToast(tr::lng_share_cant(tr::now));
					finish(false);
					return;
				}
			}
			SendPrepared(&strong->session(), thread, std::move(ready));
			finish(true);
		});
	});
}

bool SendForwardedMedia(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		FullMsgId source,
		Fn<void(bool)> done = nullptr) {
	const auto fail = [&] {
		if (done) {
			done(false);
		}
		return false;
	};
	if (controller->showFrozenError()) {
		return fail();
	}
	const auto item = controller->session().data().message(source);
	if (!item) {
		controller->showToast(tr::lng_share_cant(tr::now));
		return fail();
	}
	const auto maxBytes = MaxForwardBytes(&controller->session());
	auto prepared = std::vector<ForwardPart>();
	auto needsText = false;
	auto waiting = false;
	for (const auto &entry : SourceItems(item)) {
		if (const auto part = PreparePart(entry, maxBytes)) {
			if (!CanResend(thread, part->rights)
				|| (!part->caption.text.isEmpty() && !Data::CanSendTexts(thread))) {
				controller->showToast(tr::lng_share_cant(tr::now));
				return fail();
			}
			needsText = needsText || !part->caption.text.isEmpty();
			if (!PartLocallyReady(*part)) {
				if (PartFailed(entry)) {
					controller->showToast(tr::lng_share_cant(tr::now));
					return fail();
				}
				waiting = true;
			}
			prepared.push_back(*part);
			continue;
		}
		auto body = entry->originalText();
		TextUtilities::Trim(body);
		if (!body.empty() && !SendableMedia(entry)) {
			needsText = true;
		} else if (SendableMedia(entry) || !body.empty()) {
			controller->showToast(tr::lng_share_cant(tr::now));
			return fail();
		}
	}
	if (prepared.empty()
		|| (needsText && (!Data::CanSendTexts(thread)
			|| thread->peer()->starsPerMessageChecked()
			|| thread->peer()->slowmodeSecondsLeft()))) {
		controller->showToast(tr::lng_share_cant(tr::now));
		return fail();
	}
	if (!waiting) {
		FinishForwardedMedia(
			controller,
			thread,
			source,
			maxBytes,
			std::move(prepared),
			std::move(done));
		return true;
	}
	struct Wait {
		rpl::lifetime lifetime;
		std::vector<std::shared_ptr<Data::PhotoMedia>> photos;
		std::vector<std::shared_ptr<Data::DocumentMedia>> documents;
	};
	const auto wait = std::make_shared<Wait>();
	controller->lifetime().add([weak = std::weak_ptr<Wait>(wait)] {
		if (const auto pending = weak.lock()) {
			pending->lifetime.destroy();
		}
	});
	for (const auto &entry : SourceItems(item)) {
		StartPartLoad(entry, wait->photos, wait->documents);
	}
	const auto weak = base::make_weak(controller);
	const auto target = base::make_weak(thread);
	const auto check = [=, done = std::move(done)] {
		const auto finish = [&](bool ok) {
			if (done) {
				done(ok);
			}
		};
		const auto strong = weak.get();
		const auto thread = target.get();
		if (!strong || !thread || !Config::AllowProtectedForward.current()
			|| strong->showFrozenError()) {
			wait->lifetime.destroy();
			finish(false);
			return;
		}
		const auto item = strong->session().data().message(source);
		if (!item) {
			wait->lifetime.destroy();
			strong->showToast(tr::lng_share_cant(tr::now));
			finish(false);
			return;
		}
		auto next = std::vector<ForwardPart>();
		for (const auto &entry : SourceItems(item)) {
			if (const auto part = PreparePart(entry, maxBytes)) {
				if (!PartLocallyReady(*part)) {
					const auto media = SendableMedia(entry);
					const auto loading = media && (media->photo()
						? media->photo()->loading(Data::PhotoSize::Large)
						: media->document() && media->document()->loading());
					if (!loading || PartFailed(entry)) {
						wait->lifetime.destroy();
						strong->showToast(tr::lng_share_cant(tr::now));
						finish(false);
					}
					return;
				}
				next.push_back(*part);
			}
		}
		if (next.empty()) {
			wait->lifetime.destroy();
			strong->showToast(tr::lng_share_cant(tr::now));
			finish(false);
			return;
		}
		wait->lifetime.destroy();
		FinishForwardedMedia(
			strong,
			thread,
			source,
			maxBytes,
			std::move(next),
			done);
	};
	auto &owner = controller->session().data();
	owner.photoLoadProgress(
	) | rpl::on_next([=](not_null<PhotoData*>) {
		check();
	}, wait->lifetime);
	owner.documentLoadProgress(
	) | rpl::on_next([=](not_null<DocumentData*>) {
		check();
	}, wait->lifetime);
	check();
	return true;
}

bool SendForwardedText(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		TextWithTags text) {
	if (!Data::CanSendTexts(thread)
		|| thread->peer()->starsPerMessageChecked()
		|| thread->peer()->slowmodeSecondsLeft()) {
		controller->showToast(tr::lng_share_cant(tr::now));
		return false;
	}
	auto action = Api::SendAction(thread);
	action.clearDraft = false;
	auto message = Api::MessageToSend(action);
	message.textWithTags = std::move(text);
	message.webPage.removed = true;
	thread->session().api().sendMessage(std::move(message));
	return true;
}

[[nodiscard]] HistoryItem *Leader(
		not_null<Main::Session*> session,
		FullMsgId id) {
	const auto item = session->data().message(id);
	if (!item) {
		return nullptr;
	} else if (const auto group = item->history()->owner().groups().find(item)) {
		return group->items.front();
	}
	return item;
}

[[nodiscard]] MessageIdsList UniqueLeaders(
		not_null<Main::Session*> session,
		const MessageIdsList &ids) {
	auto result = MessageIdsList();
	auto seen = base::flat_set<FullMsgId>();
	for (const auto &id : ids) {
		const auto item = Leader(session, id);
		if (item && seen.emplace(item->fullId()).second) {
			result.push_back(item->fullId());
		}
	}
	return result;
}

[[nodiscard]] bool CopyableItem(
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	return ProtectedSource(controller, item) && HasForwardableContent(item);
}

[[nodiscard]] bool TextOnly(not_null<HistoryItem*> item) {
	for (const auto &entry : SourceItems(item)) {
		if (SendableMedia(entry)) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] TextWithTags ItemText(not_null<HistoryItem*> item) {
	auto body = item->originalText();
	TextUtilities::Trim(body);
	if (body.empty()) {
		for (const auto &entry : SourceItems(item)) {
			body = entry->originalText();
			TextUtilities::Trim(body);
			if (!body.empty()) {
				break;
			}
		}
	}
	return {
		body.text,
		TextUtilities::ConvertEntitiesToTextTags(body.entities),
	};
}

bool CopySource(
		not_null<Window::SessionController*> controller,
		not_null<Data::Thread*> thread,
		FullMsgId source,
		Fn<void(bool)> done) {
	const auto item = controller->session().data().message(source);
	if (!item || !HasForwardableContent(item)) {
		controller->showToast(tr::lng_share_cant(tr::now));
		if (done) {
			done(false);
		}
		return false;
	} else if (TextOnly(item)) {
		const auto text = ItemText(item);
		if (text.text.isEmpty()) {
			controller->showToast(tr::lng_share_cant(tr::now));
			if (done) {
				done(false);
			}
			return false;
		}
		const auto ok = SendForwardedText(controller, thread, text);
		if (done) {
			done(ok);
		}
		return ok;
	}
	return SendForwardedMedia(controller, thread, source, std::move(done));
}

void CopyNext(
		not_null<Window::SessionController*> controller,
		base::weak_ptr<Data::Thread> thread,
		std::shared_ptr<MessageIdsList> sources,
		int index,
		Fn<void()> done) {
	if (index >= int(sources->size())) {
		if (done) {
			done();
		}
		return;
	}
	const auto target = thread.get();
	if (!target) {
		return;
	}
	CopySource(
		controller,
		target,
		(*sources)[index],
		[=](bool ok) {
			if (ok) {
				CopyNext(controller, thread, sources, index + 1, done);
			}
		});
}

} // namespace

bool CanSelectForward(
		not_null<Window::SessionController*> controller,
		const HistoryItem *item) {
	auto *mutableItem = const_cast<HistoryItem*>(item);
	return mutableItem
		&& (mutableItem->allowsForward()
			|| (Config::AllowProtectedForward.current()
				&& CopyableItem(controller, mutableItem)));
}

bool NeedsCopyForward(
		not_null<Main::Session*> session,
		const MessageIdsList &ids) {
	if (!Config::AllowProtectedForward.current() || ids.empty()) {
		return false;
	}
	auto needed = false;
	for (const auto &id : ids) {
		const auto item = session->data().message(id);
		if (!item) {
			return false;
		} else if (!item->allowsForward()) {
			needed = true;
		}
	}
	return needed;
}

bool ForwardSelected(
		not_null<Window::SessionController*> controller,
		MessageIdsList ids,
		Fn<void()> done) {
	if (!NeedsCopyForward(&controller->session(), ids)
		|| controller->showFrozenError()) {
		return false;
	}
	auto sources = UniqueLeaders(&controller->session(), ids);
	if (sources.empty()) {
		return false;
	}
	for (const auto &id : sources) {
		const auto item = controller->session().data().message(id);
		if (!item
			|| (!item->allowsForward()
				&& !CopyableItem(controller, item))) {
			return false;
		}
	}
	const auto shared = std::make_shared<MessageIdsList>(std::move(sources));
	Window::ShowChooseRecipientBox(controller, [=](
			not_null<Data::Thread*> thread) {
		if (!Config::AllowProtectedForward.current()) {
			return false;
		}
		CopyNext(
			controller,
			base::make_weak(thread),
			shared,
			0,
			done);
		return true;
	}, tr::lng_context_forward_msg());
	return true;
}

void AddForwardAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	if (!Config::AllowProtectedForward.current()
		|| !ProtectedSource(controller, item)
		|| !HasForwardableContent(item)) {
		return;
	}
	const auto source = item->fullId();
	auto textOnly = true;
	for (const auto &entry : SourceItems(item)) {
		if (SendableMedia(entry)) {
			textOnly = false;
			break;
		}
	}
	auto text = TextWithTags();
	if (textOnly) {
		auto body = item->originalText();
		TextUtilities::Trim(body);
		if (body.empty()) {
			if (const auto group = item->history()->owner().groups().find(item)) {
				for (const auto &entry : group->items) {
					body = entry->originalText();
					TextUtilities::Trim(body);
					if (!body.empty()) {
						break;
					}
				}
			}
		}
		if (body.empty()) {
			return;
		}
		text = {
			body.text,
			TextUtilities::ConvertEntitiesToTextTags(body.entities),
		};
	}
	menu->addAction(tr::lng_context_forward_msg(tr::now), [=] {
		if (controller->showFrozenError()) {
			return;
		}
		Window::ShowChooseRecipientBox(controller, [=](
				not_null<Data::Thread*> thread) {
			if (!Config::AllowProtectedForward.current()
				|| !controller->session().data().message(source)) {
				return false;
			}
			if (textOnly) {
				return SendForwardedText(controller, thread, text);
			}
			return SendForwardedMedia(controller, thread, source);
		}, tr::lng_context_forward_msg());
	}, &st::menuIconForward);
}

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item,
		const HistoryView::SelectedQuote &quote) {
	const auto source = quote.item ? quote.item : item;
	if (!Config::QuoteProtected.current()
		|| !source
		|| !source->isRegular()
		|| source->isService()
		|| (&source->history()->session() != &controller->session())
		|| (!source->forbidsForward()
			&& source->history()->peer->allowsForwarding())) {
		return;
	}
	auto body = SourceText(source, quote);
	TextUtilities::Trim(body);
	if (body.empty()) {
		return;
	}
	const auto text = BuildQuote(source->history()->peer->name(), body);
	menu->addAction(tr::lng_entiny_quote_to_chat(tr::now), [=] {
		Window::ShowChooseRecipientBox(
			controller,
			[=](not_null<Data::Thread*> thread) {
				return PutIntoDraft(controller, thread, text);
			},
			tr::lng_entiny_quote_to_chat());
	}, &st::menuIconReply);
}

} // namespace Entiny::ProtectedQuote
