#include "entiny/translate/entiny_ai_transcribe.h"
#include "data/data_file_origin.h"

#include "api/api_transcribes.h"
#include "base/flat_map.h"
#include "core/application.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/translate/entiny_ai_client.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "storage/file_download.h"
#include "ui/layers/show.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

#include <QtCore/QFile>
#include <QtCore/QUrl>

namespace Entiny::AiTranscribe {
namespace {

struct Job {
	std::shared_ptr<Data::DocumentMedia> media;
	rpl::lifetime lifetime;
};

base::flat_map<FullMsgId, Job> Jobs;

void Fail(
		Api::Transcribes &transcribes,
		not_null<HistoryItem*> item) {
	const auto id = item->fullId();
	Jobs.remove(id);
	auto &entry = transcribes.entinyEntry(id);
	entry.requestId = 0;
	entry.pending = false;
	entry.failed = true;
	entry.shown = true;
	if (const auto media = item->media()) {
		if (const auto document = media->document()) {
			if (document->isVideoMessage()) {
				entry.roundview = true;
				item->history()->session().data().requestItemViewRefresh(item);
			}
		}
	}
	item->history()->session().data().requestItemResize(item);
	if (const auto window = Core::App().activeWindow()) {
		if (const auto controller = window->sessionController()) {
			controller->showToast(tr::lng_entiny_ai_transcribe_failed(tr::now));
		}
	}
}

void Finish(
		Api::Transcribes &transcribes,
		not_null<HistoryItem*> item,
		QString text) {
	const auto id = item->fullId();
	Jobs.remove(id);
	auto &entry = transcribes.entinyEntry(id);
	entry.requestId = 0;
	entry.pending = false;
	entry.failed = false;
	entry.shown = true;
	entry.result = std::move(text);
	if (const auto media = item->media()) {
		if (const auto document = media->document()) {
			if (document->isVideoMessage()) {
				entry.roundview = true;
				item->history()->session().data().requestItemViewRefresh(item);
			}
		}
	}
	item->history()->session().data().requestItemResize(item);
}

void StartUpload(
		not_null<Api::Transcribes*> transcribes,
		not_null<HistoryItem*> item,
		not_null<DocumentData*> document,
		std::shared_ptr<Data::DocumentMedia> media) {
	const auto session = &item->history()->session();
	const auto profile = AiClient::ProfileFor(session, AiClient::Task::Transcribe);
	if (!profile) {
		Fail(*transcribes, item);
		return;
	}
	auto filepath = document->filepath(true);
	auto content = media ? media->bytes() : QByteArray();
	if (content.isEmpty() && !filepath.isEmpty()) {
		auto file = QFile(filepath);
		if (file.open(QIODevice::ReadOnly)) {
			content = file.readAll();
		}
	}
	if (filepath.isEmpty() && content.isEmpty()) {
		Fail(*transcribes, item);
		return;
	}
	const auto round = document->isVideoMessage();
	auto filename = document->filename();
	if (filename.isEmpty()) {
		filename = round ? u"video.mp4"_q : u"voice.ogg"_q;
	}
	auto mime = document->mimeString();
	if (mime.isEmpty()) {
		mime = round ? u"video/mp4"_q : u"audio/ogg"_q;
	}
	const auto id = item->fullId();
	const auto weak = base::make_weak(session);
	AiClient::Transcribe(
		session,
		*profile,
		filepath,
		content,
		filename,
		mime,
		[=](QString text) {
			if (!weak) {
				return;
			}
			const auto current = session->data().message(id);
			if (!current) {
				Jobs.remove(id);
				return;
			}
			text = text.trimmed();
			if (text.isEmpty()) {
				Fail(*transcribes, current);
				return;
			}
			Finish(*transcribes, current, std::move(text));
		},
		[=](QString) {
			if (!weak) {
				return;
			}
			if (const auto current = session->data().message(id)) {
				Fail(*transcribes, current);
			} else {
				Jobs.remove(id);
			}
		});
}

void EnsureLoaded(
		not_null<Api::Transcribes*> transcribes,
		not_null<HistoryItem*> item,
		not_null<DocumentData*> document) {
	const auto id = item->fullId();
	auto media = document->createMediaView();
	Jobs[id].media = media;
	if (media->loaded() || !document->filepath(true).isEmpty()) {
		StartUpload(transcribes, item, document, std::move(media));
		return;
	}
	const auto session = &item->history()->session();
	session->data().documentLoadProgress(
	) | rpl::on_next([=](not_null<DocumentData*> loaded) {
		if (loaded != document) {
			return;
		}
		const auto current = session->data().message(id);
		if (!current) {
			Jobs.remove(id);
			return;
		}
		const auto view = Jobs[id].media;
		if (view && (view->loaded() || !document->filepath(true).isEmpty())) {
			Jobs[id].lifetime.destroy();
			StartUpload(transcribes, current, document, view);
		} else if (document->status == FileDownloadFailed
			|| document->cancelled()) {
			Fail(*transcribes, current);
		}
	}, Jobs[id].lifetime);

	auto dest = QString();
	if (!document->saveToCache()) {
		if (document->size >= Storage::kMaxFileInMemory
			|| !document->isVoiceMessage()) {
			dest = DocumentFileNameForSave(document);
			if (dest.isEmpty()) {
				Fail(*transcribes, item);
				return;
			}
		}
	}
	document->save(item->fullId(), dest, LoadFromCloudOrLocal, false);
	if (media->loaded() || !document->filepath(true).isEmpty()) {
		Jobs[id].lifetime.destroy();
		StartUpload(transcribes, item, document, std::move(media));
	}
}

} // namespace

bool CanUse(not_null<Main::Session*> session) {
	if (!Config::FreeTranscription.current()
		|| !Config::ExternalHttpAllowed()) {
		return false;
	}
	const auto profile = AiClient::ProfileFor(
		session,
		AiClient::Task::Transcribe);
	if (!profile) {
		return false;
	}
	const auto url = QUrl(profile->endpoint.contains(u"://"_q)
		? profile->endpoint
		: (u"https://"_q + profile->endpoint));
	if (url.host().compare(
			u"generativelanguage.googleapis.com"_q,
			Qt::CaseInsensitive) == 0) {
		return AiClient::EndpointAllowed(
			u"https://generativelanguage.googleapis.com/v1beta/models/gemini:generateContent"_q);
	}
	return AiClient::EndpointAllowed(
		AiClient::TranscriptionsUrl(profile->endpoint));
}

bool Toggle(
		Api::Transcribes &transcribes,
		not_null<HistoryItem*> item) {
	const auto session = transcribes._session;
	if (!CanUse(session)
		|| !item->isHistoryEntry()
		|| item->isLocal()) {
		return false;
	}
	const auto media = item->media();
	const auto document = media ? media->document() : nullptr;
	if (!document
		|| (!document->isVoiceMessage() && !document->isVideoMessage())) {
		return false;
	}
	const auto id = item->fullId();
	auto i = transcribes._map.find(id);
	if (i == transcribes._map.end()) {
		auto &entry = transcribes._map.emplace(id).first->second;
		entry.shown = true;
		entry.pending = true;
		entry.failed = false;
		if (document->isVideoMessage()) {
			entry.roundview = true;
			session->data().requestItemViewRefresh(item);
		}
		session->data().requestItemResize(item);
		EnsureLoaded(&transcribes, item, document);
	} else if (!i->second.pending && !i->second.requestId) {
		i->second.shown = !i->second.shown;
		if (i->second.roundview) {
			session->data().requestItemViewRefresh(item);
		}
		session->data().requestItemResize(item);
	}
	return true;
}

} // namespace Entiny::AiTranscribe
