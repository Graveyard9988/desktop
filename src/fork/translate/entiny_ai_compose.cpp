#include "entiny/translate/entiny_ai_compose.h"

#include "base/flat_map.h"
#include "entiny/config/entiny_config.h"
#include "entiny/translate/entiny_ai_client.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/layers/show.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>

namespace Entiny::AiCompose {
namespace {

constexpr auto kTemperature = 1.0;
const auto kRewritePrompt = u"Rewrite the following text, preserving meaning and tone. Return only the rewritten text."_q;

base::flat_map<Main::Session*, bool> Pending;

} // namespace

bool Intercept(
		not_null<Main::Session*> session,
		std::shared_ptr<Ui::Show> show,
		const TextWithEntities &text,
		Fn<void(QString)> apply) {
	if (!Config::AiCompose.current()
		|| !Config::ExternalHttpAllowed()
		|| text.text.trimmed().isEmpty()) {
		return false;
	}
	const auto profile = AiClient::ProfileFor(session, AiClient::Task::Compose);
	if (!profile
		|| !AiClient::EndpointAllowed(
			AiClient::CompletionsUrl(profile->endpoint))) {
		return false;
	}
	if (Pending[session.get()]) {
		return true;
	}
	Pending[session.get()] = true;
	const auto messages = QJsonArray{
		QJsonObject{
			{ u"role"_q, u"system"_q },
			{ u"content"_q, kRewritePrompt },
		},
		QJsonObject{
			{ u"role"_q, u"user"_q },
			{ u"content"_q, text.text },
		},
	};
	const auto weak = base::make_weak(session.get());
	const auto fail = [=](QString) {
		if (weak) {
			Pending[session.get()] = false;
		}
		if (show) {
			show->showToast(tr::lng_entiny_ai_compose_failed(tr::now));
		}
	};
	AiClient::Chat(
		session,
		*profile,
		messages,
		kTemperature,
		[=](QString result) {
			if (!weak) {
				return;
			}
			Pending[session.get()] = false;
			result = result.trimmed();
			if (result.isEmpty()) {
				fail(QString());
				return;
			}
			apply(std::move(result));
		},
		fail);
	return true;
}

} // namespace Entiny::AiCompose
