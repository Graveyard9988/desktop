#include "entiny/profile/entiny_prefer_media_tab.h"

#include "entiny/config/entiny_config.h"
#include "info/profile/tabs/adapters/info_profile_tab_media.h"
#include "info/profile/tabs/info_profile_tabs_host.h"
#include "storage/storage_shared_media.h"

namespace Entiny::PreferMediaTab {

void Apply(Info::Profile::TabsHost *tabs) {
	if (!tabs || !Config::PreferMediaTab.current()) {
		return;
	}
	tabs->restoreActiveTab(Info::Profile::MediaTabId(
		Storage::SharedMediaType::PhotoVideo));
}

} // namespace Entiny::PreferMediaTab
