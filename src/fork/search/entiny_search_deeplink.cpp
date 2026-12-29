#include "entiny/search/entiny_search_deeplink.h"

#include "core/click_handler_types.h"
#include "entiny/config/entiny_config.h"
#include "ui/basic_click_handlers.h"
#include "window/window_session_controller.h"

#include <QtCore/QRegularExpression>
#include <QtCore/QVariant>

namespace Entiny::SearchDeeplink {
namespace {

[[nodiscard]] bool LooksLikeLink(const QString &query) {
	static const auto pattern = QRegularExpression(
		uR"(^(tg://\S+|(https?://)?(t\.me|telegram\.me|telegram\.dog)/\S+)$)"_q,
		QRegularExpression::CaseInsensitiveOption);
	return pattern.match(query).hasMatch();
}

[[nodiscard]] std::optional<QString> Username(const QString &query) {
	static const auto pattern = QRegularExpression(
		uR"(^@?([A-Za-z][A-Za-z0-9_]{4,31})$)"_q);
	const auto match = pattern.match(query);
	return match.hasMatch()
		? std::make_optional(match.captured(1))
		: std::nullopt;
}

} // namespace

std::optional<Action> Parse(const QString &query) {
	if (!Config::DeeplinkInSearch.current()) {
		return std::nullopt;
	}
	const auto trimmed = query.trimmed();
	if (trimmed.isEmpty()) {
		return std::nullopt;
	} else if (LooksLikeLink(trimmed)) {
		auto url = trimmed;
		if (!url.startsWith(u"tg://"_q, Qt::CaseInsensitive)
			&& !url.startsWith(u"http://"_q, Qt::CaseInsensitive)
			&& !url.startsWith(u"https://"_q, Qt::CaseInsensitive)) {
			url = u"https://"_q + url;
		}
		return Action{ trimmed, url };
	} else if (const auto name = Username(trimmed)) {
		return Action{
			u"@"_q + *name,
			u"https://t.me/"_q + *name,
		};
	}
	return std::nullopt;
}

void Open(
		Window::SessionController *controller,
		const Action &action) {
	auto context = ClickHandlerContext();
	if (controller) {
		context.sessionWindow = controller;
	}
	UrlClickHandler::Open(
		action.url,
		QVariant::fromValue(context));
}

} // namespace Entiny::SearchDeeplink
