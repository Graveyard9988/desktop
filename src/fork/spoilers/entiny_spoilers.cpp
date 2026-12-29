#include "entiny/spoilers/entiny_spoilers.h"

#include "data/data_media_types.h"
#include "entiny/chats/entiny_local_hide.h"
#include "entiny/config/entiny_config.h"
#include "history/history_item.h"

namespace Entiny::Spoilers {

bool RevealsText(const HistoryItem *item) {
	return Config::ShowSpoilers.current()
		&& (!item || !LocalHide::ShouldSpoiler(item));
}

bool RevealsMedia(not_null<HistoryItem*> item) {
	if (!Config::ShowSpoilers.current() || item->isMediaSensitive()) {
		return false;
	}
	const auto media = item->media();
	return !media || (!media->ttlSeconds() && !media->invoice());
}

} // namespace Entiny::Spoilers
