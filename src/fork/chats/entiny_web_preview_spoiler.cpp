#include "entiny/chats/entiny_web_preview_spoiler.h"

#include "data/data_web_page.h"
#include "entiny/config/entiny_config.h"
#include "entiny/spoilers/entiny_spoilers.h"
#include "history/history_item.h"
#include "ui/text/text_entity.h"

#include <vector>

namespace Entiny::WebPreviewSpoiler {
namespace {

[[nodiscard]] QString NormalizeUrl(const QString &url) {
	auto result = url.trimmed().toLower();
	if (result.startsWith(u"https://"_q)) {
		result = result.mid(8);
	} else if (result.startsWith(u"http://"_q)) {
		result = result.mid(7);
	}
	if (result.startsWith(u"www."_q)) {
		result = result.mid(4);
	}
	while (result.endsWith(u'/')) {
		result.chop(1);
	}
	return result;
}

[[nodiscard]] QString EntityUrl(
		const EntityInText &entity,
		const QString &text) {
	if (entity.type() == EntityType::CustomUrl) {
		return entity.data();
	} else if (entity.type() != EntityType::Url
		|| !entity.validForText(int(text.size()))) {
		return {};
	}
	return text.mid(entity.offset(), entity.length());
}

[[nodiscard]] bool CoveredBySpoiler(
		const EntityInText &entity,
		const std::vector<EntityInText> &spoilers) {
	const auto end = entity.offset() + entity.length();
	for (const auto &spoiler : spoilers) {
		if (entity.offset() >= spoiler.offset()
			&& end <= spoiler.offset() + spoiler.length()) {
			return true;
		}
	}
	return false;
}

} // namespace

bool Covered(not_null<HistoryItem*> item, not_null<WebPageData*> data) {
	if (!Config::WebPreviewSpoiler.current()
		|| Spoilers::RevealsText(item)) {
		return false;
	}
	const auto &original = item->originalText();
	auto spoilers = std::vector<EntityInText>();
	for (const auto &entity : original.entities) {
		if (entity.type() == EntityType::Spoiler) {
			spoilers.push_back(entity);
		}
	}
	if (spoilers.empty()) {
		return false;
	}
	const auto target = NormalizeUrl(data->url);
	const auto displayTarget = NormalizeUrl(data->displayUrl);
	auto matchedTarget = false;
	auto anyUrl = false;
	auto allCovered = true;
	for (const auto &entity : original.entities) {
		const auto url = EntityUrl(entity, original.text);
		if (url.isEmpty()) {
			continue;
		}
		anyUrl = true;
		const auto covered = CoveredBySpoiler(entity, spoilers);
		const auto normalized = NormalizeUrl(url);
		if (!normalized.isEmpty()
			&& (normalized == target || normalized == displayTarget)) {
			matchedTarget = true;
			if (covered) {
				return true;
			}
		}
		if (!covered) {
			allCovered = false;
		}
	}
	return !matchedTarget && anyUrl && allCovered;
}

} // namespace Entiny::WebPreviewSpoiler
