#include "entiny/settings/entiny_chats_settings.h"

#include "entiny/plugins/entiny_plugins.h"
#include "entiny/settings/entiny_hide_clutter.h"
#include "entiny/settings/entiny_page_builders.h"
#include "entiny/settings/entiny_protected_content.h"
#include "entiny/settings/entiny_settings.h"
#include "lang/lang_keys.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_entiny_settings.h"

namespace Settings {
namespace {

using namespace Builder;
using namespace EntinyPages;

template <
	const tr::phrase<> *Title,
	auto Icon,
	void (*Build)(SectionBuilder &),
	Type (*Parent)() = EntinyId>
class Category final : public Section<Category<Title, Icon, Build, Parent>> {
public:
	Category(QWidget *parent, not_null<Window::SessionController*> controller)
	: Section<Category>(parent, controller) {
		const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
		this->build(content, Meta.build);
		Ui::ResizeFitChild(this, content);
	}

	[[nodiscard]] rpl::producer<QString> title() override {
		return (*Title)();
	}

	static const BuildHelper Meta;

};

template <
	const tr::phrase<> *Title,
	auto Icon,
	void (*Build)(SectionBuilder &),
	Type (*Parent)()>
const BuildHelper Category<Title, Icon, Build, Parent>::Meta({
	.id = Category::Id(),
	.parentId = Parent(),
	.title = Title,
	.icon = Icon(),
}, Build);

using InterfaceSettings = Category<
	&tr::lng_entiny_interface,
	[] { return &st::entinyIconAppearance; },
	BuildInterface>;
[[maybe_unused]] const auto &kInterfaceMeta = InterfaceSettings::Meta;

using HomeSettings = Category<
	&tr::lng_entiny_home,
	[] { return &st::entinyIconHome; },
	BuildHome,
	EntinyInterfaceId>;
template const BuildHelper HomeSettings::Meta;

using DialogsSettings = Category<
	&tr::lng_entiny_chats_list,
	[] { return &st::entinyIconDialogs; },
	BuildDialogs,
	EntinyHomeId>;
template const BuildHelper DialogsSettings::Meta;

using ProfileSettings = Category<
	&tr::lng_entiny_profile_accounts,
	[] { return &st::entinyIconProfile; },
	BuildProfile,
	EntinyInterfaceId>;
template const BuildHelper ProfileSettings::Meta;

using MediaSettings = Category<
	&tr::lng_entiny_media_calls,
	[] { return &st::entinyIconMedia; },
	BuildMedia>;
[[maybe_unused]] const auto &kMediaMeta = MediaSettings::Meta;

using PrivacySettings = Category<
	&tr::lng_entiny_privacy,
	[] { return &st::entinyIconPrivacy; },
	BuildPrivacy>;
[[maybe_unused]] const auto &kPrivacyMeta = PrivacySettings::Meta;

using AnonymitySettings = Category<
	&tr::lng_entiny_anonymity,
	[] { return &st::entinyIconPrivacy; },
	BuildAnonymity,
	EntinyPrivacyId>;
template const BuildHelper AnonymitySettings::Meta;

using SystemHubSettings = Category<
	&tr::lng_entiny_system,
	[] { return &st::entinyIconSystem; },
	BuildSystemHub>;
[[maybe_unused]] const auto &kSystemHubMeta = SystemHubSettings::Meta;

using NetworkSettings = Category<
	&tr::lng_entiny_network_notifications,
	[] { return &st::entinyIconNetwork; },
	BuildNetwork,
	EntinySystemHubId>;
template const BuildHelper NetworkSettings::Meta;

using ProxySettings = Category<
	&tr::lng_entiny_proxy_page,
	[] { return &st::entinyIconProxy; },
	BuildProxy,
	EntinySystemHubId>;
template const BuildHelper ProxySettings::Meta;

using AiSettings = Category<
	&tr::lng_entiny_ai_translator,
	[] { return &st::entinyIconAiTranslator; },
	BuildAi>;
template const BuildHelper AiSettings::Meta;

using TranslatorSettings = Category<
	&tr::lng_entiny_translator,
	[] { return &st::entinyIconTranslator; },
	BuildTranslator,
	EntinyAiId>;
template const BuildHelper TranslatorSettings::Meta;

Type TranslatorId() {
	return TranslatorSettings::Id();
}

using AntiDeletionSettings = Category<
	&tr::lng_entiny_anti_deletion,
	[] { return &st::entinyIconAntiDeletion; },
	BuildAntiDeletion,
	EntinyPrivacyId>;
template const BuildHelper AntiDeletionSettings::Meta;

using RegexSettings = Category<
	&tr::lng_entiny_regex_page,
	[] { return &st::entinyIconRegexFilter; },
	BuildRegex,
	EntinyHideClutterId>;
template const BuildHelper RegexSettings::Meta;

using AppearanceSettings = Category<
	&tr::lng_entiny_appearance,
	[] { return &st::entinyIconAppearance; },
	BuildAppearance,
	EntinyInterfaceId>;
template const BuildHelper AppearanceSettings::Meta;

using SystemSettings = Category<
	&tr::lng_entiny_app_management,
	[] { return &st::entinyIconSystem; },
	BuildSystem,
	EntinySystemHubId>;
template const BuildHelper SystemSettings::Meta;

using PluginsSettings = Category<
	&tr::lng_entiny_plugins,
	[] { return &st::entinyIconPlugins; },
	BuildPlugins>;
[[maybe_unused]] const auto &kPluginsMeta = PluginsSettings::Meta;

class ChatsSettings final : public Section<ChatsSettings> {
public:
	ChatsSettings(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = ChatsSettings::Id(),
	.parentId = EntinyId(),
	.title = &tr::lng_entiny_chats,
	.icon = &st::entinyIconChats,
}, [](SectionBuilder &builder) {
	BuildChats(builder);
});

ChatsSettings::ChatsSettings(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> ChatsSettings::title() {
	return tr::lng_entiny_chats();
}

void ChatsSettings::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

} // namespace

Type EntinyChatsId() {
	return ChatsSettings::Id();
}

Type EntinyInterfaceId() {
	return InterfaceSettings::Id();
}

Type EntinyHomeId() {
	return HomeSettings::Id();
}

Type EntinyDialogsId() {
	return DialogsSettings::Id();
}

Type EntinyProfileId() {
	return ProfileSettings::Id();
}

Type EntinyMediaId() {
	return MediaSettings::Id();
}

Type EntinyPrivacyId() {
	return PrivacySettings::Id();
}

Type EntinyAnonymityId() {
	return AnonymitySettings::Id();
}

Type EntinyNetworkId() {
	return NetworkSettings::Id();
}

Type EntinyProxyId() {
	return ProxySettings::Id();
}

Type EntinyTranslatorId() {
	return TranslatorId();
}

Type EntinyAiId() {
	return AiSettings::Id();
}

Type EntinyAntiDeletionId() {
	return AntiDeletionSettings::Id();
}

Type EntinyRegexId() {
	return RegexSettings::Id();
}

Type EntinyAppearanceId() {
	return AppearanceSettings::Id();
}

Type EntinySystemHubId() {
	return SystemHubSettings::Id();
}

Type EntinySystemId() {
	return SystemSettings::Id();
}

Type EntinyPluginsId() {
	return PluginsSettings::Id();
}

} // namespace Settings
