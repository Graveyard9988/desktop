#include "entiny/translate/entiny_ai_summary.h"

#include "api/api_transcribes.h"
#include "apiwrap.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/translate/entiny_ai_client.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "window/window_session_controller.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>

namespace Entiny::AiSummary {
namespace {

constexpr auto kTemperature = 0.2;
const auto kPrompt = u"Summarize the following Telegram channel post clearly and concisely. Preserve important names, dates, numbers and links. Use plain text without markdown. Return only the summary."_q;

[[nodiscard]] QString Clean(QString text) {
	text = text.trimmed();
	text.replace(QRegularExpression(uR"(\*\*|__|`)"_q), QString());
	text.replace(QRegularExpression(uR"((?m)^#{1,6}\s*)"_q), QString());
	text.replace(QRegularExpression(uR"((?m)^\s*[-*]\s+)"_q), u"• "_q);
	return text.trimmed();
}

} // namespace

bool CanUse(not_null<Main::Session*> session) {
	if (!Config::AiSummary.current() || !Config::ExternalHttpAllowed()) {
		return false;
	}
	const auto profile = AiClient::ProfileFor(session, AiClient::Task::Summary);
	return profile
		&& AiClient::EndpointAllowed(AiClient::CompletionsUrl(profile->endpoint));
}

bool CanShow(not_null<const HistoryItem*> item) {
	if (!CanUse(&item->history()->session())
		|| item->out()
		|| item->isService()
		|| !item->isRegular()) {
		return false;
	}
	return item->originalText().text.trimmed().size() > 100;
}

bool Toggle(
		Api::Transcribes &transcribes,
		not_null<HistoryItem*> item) {
	const auto session = transcribes._session;
	if (!CanShow(item)) {
		return false;
	}
	const auto id = item->fullId();
	auto i = transcribes._summaries.find(id);
	if (i != transcribes._summaries.end() && !i->second.loading) {
		auto &entry = i->second;
		if (!entry.result.empty()) {
			entry.shown = !entry.shown;
			session->data().requestItemResize(item);
			if (entry.shown) {
				session->data().requestItemShowHighlight(item);
			}
			return true;
		}
	} else if (i != transcribes._summaries.end() && i->second.loading) {
		return true;
	}
	const auto profile = AiClient::ProfileFor(session, AiClient::Task::Summary);
	if (!profile) {
		return false;
	}
	const auto text = item->originalText().text.trimmed();
	auto &entry = transcribes._summaries[id];
	entry.shown = true;
	entry.loading = true;
	entry.premiumRequired = false;
	entry.result = TextWithEntities();
	item->setHasSummaryEntry();
	session->data().requestItemResize(item);
	const auto messages = QJsonArray{
		QJsonObject{
			{ u"role"_q, u"system"_q },
			{ u"content"_q, kPrompt },
		},
		QJsonObject{
			{ u"role"_q, u"user"_q },
			{ u"content"_q, text },
		},
	};
	AiClient::Chat(
		session,
		*profile,
		messages,
		kTemperature,
		[=](QString result) {
			auto &entry = session->api().transcribes()._summaries[id];
			entry.loading = false;
			entry.result = TextWithEntities(Clean(std::move(result)));
			entry.shown = !entry.result.empty();
			if (const auto item = session->data().message(id)) {
				session->data().requestItemTextRefresh(item);
				if (entry.shown) {
					session->data().requestItemShowHighlight(item);
				}
			}
		},
		[=](QString) {
			auto &entry = session->api().transcribes()._summaries[id];
			entry.loading = false;
			entry.shown = false;
			if (const auto item = session->data().message(id)) {
				session->data().requestItemTextRefresh(item);
			}
			if (const auto window = session->tryResolveWindow()) {
				window->showToast(tr::lng_entiny_ai_summary_failed(tr::now));
			}
		});
	return true;
}

} // namespace Entiny::AiSummary
