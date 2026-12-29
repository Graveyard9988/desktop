#include "entiny/settings/entiny_page_builders.h"

#include "entiny/config/entiny_config.h"
#include "entiny/fonts/entiny_fonts_settings.h"
#include "entiny/settings/entiny_chats_settings.h"
#include "entiny/settings/entiny_row_descriptions.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "lang/lang_keys.h"
#include "settings/settings_builder.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "window/window_session_controller.h"
#include "styles/style_entiny_settings.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

namespace Settings::EntinyPages {

using Builder::SectionBuilder;

namespace Config = ::Entiny::Config;

namespace {

void DeviceInfoBox(not_null<Ui::GenericBox*> box) {
	box->setTitle(tr::lng_entiny_edit_device_info());
	const auto current = ::Entiny::StoredDeviceInfo();
	const auto add = [&](rpl::producer<QString> label, const QString &value, int max) {
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box, st::defaultInputField, std::move(label), value));
		field->setMaxLength(max);
		return field;
	};
	const auto model = add(tr::lng_entiny_device_info_model(), current.model, 64);
	const auto system = add(tr::lng_entiny_device_info_system(), current.system, 64);
	const auto version = add(tr::lng_entiny_device_info_version(), current.version, 32);
	box->addButton(tr::lng_settings_save(), [=] {
		::Entiny::StoreDeviceInfo({
			.model = model->getLastText().trimmed(),
			.system = system->getLastText().trimmed(),
			.version = version->getLastText().trimmed(),
		});
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
}

} // namespace

void BuildSystemHub(SectionBuilder &builder) {
	builder.addSkip();
	AddEntinySectionRow(builder, {
		.title = tr::lng_entiny_network_notifications(),
		.description = EntinyRowDescription(u"entiny/section-network"_q),
		.icon = &st::entinyIconNetwork,
		.keywords = { u"notifications"_q, u"proxy"_q, u"connection"_q },
	}, EntinyNetworkId());
	AddEntinySectionRow(builder, {
		.title = tr::lng_entiny_proxy_page(),
		.description = EntinyRowDescription(u"entiny/section-proxy"_q),
		.icon = &st::entinyIconProxy,
		.keywords = { u"proxy"_q, u"rotation"_q },
	}, EntinyProxyId());
	AddEntinySectionRow(builder, {
		.title = tr::lng_entiny_app_management(),
		.description = EntinyRowDescription(u"entiny/section-system"_q),
		.icon = &st::entinyIconSystem,
		.keywords = { u"crash"_q, u"report"_q, u"restart"_q },
	}, EntinySystemId());
	builder.addSkip();
}

void BuildNetwork(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle(tr::lng_entiny_notifications_section());
	AddEntinyToggle(
		builder,
		u"entiny/instant-notifications"_q,
		tr::lng_entiny_instant_notifications(),
		Config::InstantNotifications);
	AddEntinyToggle(
		builder,
		u"entiny/strict-downloads"_q,
		tr::lng_entiny_strict_downloads(),
		Config::StrictDownloads);
	builder.addSkip();
}

void BuildProxy(SectionBuilder &builder) {
	builder.addSkip();
	builder.addSubsectionTitle(tr::lng_entiny_proxy_section());
	AddEntinyToggle(
		builder,
		u"entiny/proxy-aggressive-rotation"_q,
		tr::lng_entiny_proxy_aggressive_rotation(),
		Config::ProxyAggressiveRotation);
	AddEntinyToggle(
		builder,
		u"entiny/proxy-connect-choice"_q,
		tr::lng_entiny_proxy_connect_choice(),
		Config::ProxyConnectChoice);
	AddEntinyToggle(
		builder,
		u"entiny/proxy-cleanup"_q,
		tr::lng_entiny_proxy_cleanup(),
		Config::ProxyCleanup);
	AddEntinyToggle(
		builder,
		u"entiny/proxy-list-menu"_q,
		tr::lng_entiny_proxy_list_menu(),
		Config::ProxyListMenu);
	builder.addSkip();
}

void BuildAppearance(SectionBuilder &builder) {
	AddEntinyToggle(
		builder,
		u"entiny/match-composer-text-size"_q,
		tr::lng_entiny_match_composer_text_size(),
		Config::MatchComposerTextSize);
	builder.addSkip();
	builder.addSubsectionTitle(tr::lng_entiny_chat_background());
	AddEntinyToggle(
		builder,
		u"entiny/disable-chat-themes"_q,
		tr::lng_entiny_disable_chat_themes(),
		Config::DisableChatThemes);
	AddEntinyToggle(
		builder,
		u"entiny/chat-snowflakes"_q,
		tr::lng_entiny_chat_snowflakes(),
		Config::ChatSnowflakes);
	AddEntinyToggle(
		builder,
		u"entiny/action-bar-snowflakes"_q,
		tr::lng_entiny_action_bar_snowflakes(),
		Config::ActionBarSnowflakes);
	builder.addSkip();
	::Entiny::Fonts::BuildFontsSettings(builder);
}

void BuildSystem(SectionBuilder &builder) {
	AddEntinyToggle(
		builder,
		u"entiny/menu-clear-cache-enabled"_q,
		tr::lng_entiny_menu_clear_cache_enabled(),
		Config::MenuClearCache);
	const auto window = builder.controller();
	AddEntinyToggle(
		builder,
		u"entiny/device-info-enabled"_q,
		tr::lng_entiny_device_info_enabled(),
		Config::DeviceInfoEnabled);
	builder.addButton({
		.id = u"entiny/edit-device-info"_q,
		.title = tr::lng_entiny_edit_device_info(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] { window->show(Box(DeviceInfoBox)); },
		.shown = Config::DeviceInfoEnabled.value(),
	});
	AddEntinyToggle(
		builder,
		u"entiny/menu-restart-shortcut"_q,
		tr::lng_entiny_menu_restart_shortcut(),
		Config::MenuRestartShortcut);
	builder.addSkip();
	AddEntinyToggle(
		builder,
		u"entiny/crash-report"_q,
		tr::lng_entiny_crash_report(),
		Config::CrashReport);
	AddEntinyToggle(
		builder,
		u"entiny/crash-restart"_q,
		tr::lng_entiny_crash_restart(),
		Config::CrashRestart);
	builder.addSkip();
}

} // namespace Settings::EntinyPages
