#include "entiny/settings/entiny_ghost_mode.h"

#include "entiny/config/entiny_config.h"
#include "entiny/settings/entiny_chats_settings.h"
#include "entiny/settings/entiny_row_descriptions.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "lang/lang_keys.h"
#include "settings/settings_builder.h"
#include "settings/settings_common_session.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_entiny_settings.h"
#include "styles/style_settings.h"

#include <rpl/rpl.h>

namespace Settings {
namespace {

using namespace Builder;

void BuildGhost(SectionBuilder &builder) {
	namespace Config = ::Entiny::Config;

	builder.addSkip();
	AddEntinyExpandable(builder, {
		.id = u"entiny/ghost-mode"_q,
		.title = tr::lng_entiny_ghost(),
		.description = EntinyRowDescription(u"entiny/ghost-mode"_q),
		.keywords = { u"read"_q, u"typing"_q, u"online"_q, u"stories"_q, u"mentions"_q },
	}, Config::GhostMode, {
		{ u"entiny/ghost-reads"_q, tr::lng_entiny_ghost_reads(), &Config::GhostHideReads },
		{ u"entiny/ghost-played"_q, tr::lng_entiny_ghost_played(), &Config::GhostHidePlayed },
		{ u"entiny/ghost-story-views"_q, tr::lng_entiny_ghost_story_views(), &Config::GhostHideStoryViews },
		{ u"entiny/ghost-post-views"_q, tr::lng_entiny_ghost_post_views(), &Config::GhostHidePostViews },
		{ u"entiny/ghost-typing"_q, tr::lng_entiny_ghost_typing(), &Config::GhostHideTyping },
		{ u"entiny/ghost-online"_q, tr::lng_entiny_ghost_online(), &Config::GhostHideOnline },
		{ u"entiny/ghost-hide-seen-mentions"_q, tr::lng_entiny_ghost_hide_seen_mentions(), &Config::GhostHideSeenMentions },
	});
	builder.addSkip();
	AddEntinyToggle(
		builder,
		u"entiny/ghost-silent"_q,
		tr::lng_entiny_ghost_silent(),
		::Entiny::Config::GhostSilentSend,
		::Entiny::Config::GhostMode.value());
	AddEntinyToggle(
		builder,
		u"entiny/ghost-schedule-send"_q,
		tr::lng_entiny_ghost_schedule_send(),
		::Entiny::Config::GhostScheduleSend,
		::Entiny::Config::GhostMode.value());
	AddEntinyToggle(
		builder,
		u"entiny/ghost-live-anonymous"_q,
		tr::lng_entiny_ghost_live_anonymous(),
		::Entiny::Config::GhostLiveAnonymous,
		::Entiny::Config::GhostMode.value());
	{
		const auto controller = builder.controller();
		builder.addButton({
			.id = u"entiny/ghost-live-fallback"_q,
			.title = tr::lng_entiny_ghost_live_fallback(),
			.st = &st::settingsButtonNoIcon,
			.shown = rpl::combine(
				Config::GhostMode.value(),
				Config::GhostLiveAnonymous.value(),
				rpl::mappers::_1 && rpl::mappers::_2),
			.onClick = [=] {
				controller->show(Box([](not_null<Ui::GenericBox*> box) {
					using Mode = Config::GhostLiveFallback;
					const auto selected = Config::SelectedGhostLiveFallback();
					const auto modes = std::vector<Mode>{
						Mode::Ask,
						Mode::Join,
						Mode::Skip,
					};
					const auto labels = std::vector<QString>{
						tr::lng_entiny_ghost_live_fallback_ask(tr::now),
						tr::lng_entiny_ghost_live_fallback_join(tr::now),
						tr::lng_entiny_ghost_live_fallback_skip(tr::now),
					};
					SingleChoiceBox(box, {
						.title = tr::lng_entiny_ghost_live_fallback(),
						.options = labels,
						.initialSelection = int(selected),
						.callback = [modes](int index) {
							if (index >= 0 && index < int(modes.size())) {
								Config::SetGhostLiveFallback(modes[index]);
							}
						},
					});
				}));
			},
		});
	}
	AddEntinyToggle(
		builder,
		u"entiny/ghost-story-alert"_q,
		tr::lng_entiny_story_alert(),
		::Entiny::Config::GhostStoryAlert);
	AddEntinyToggle(
		builder,
		u"entiny/ghost-read-on-send"_q,
		tr::lng_entiny_ghost_read_on_send(),
		::Entiny::Config::GhostReadOnSend,
		::Entiny::Config::GhostMode.value());
	AddEntinyToggle(
		builder,
		u"entiny/ghost-mark-read-locally"_q,
		tr::lng_entiny_ghost_mark_read_locally(),
		::Entiny::Config::GhostMarkReadLocally,
		::Entiny::Config::GhostMode.value());
	AddEntinyToggle(
		builder,
		u"entiny/ghost-chat-overrides"_q,
		tr::lng_entiny_ghost_chat_overrides(),
		Config::GhostChatOverrides);
	AddEntinyToggle(
		builder,
		u"entiny/ghost-menu"_q,
		tr::lng_entiny_ghost_menu(),
		::Entiny::Config::GhostMenuSwitch);
	builder.addSkip();
	builder.addDividerText(tr::lng_entiny_ghost_limits());
	builder.addSkip();
	builder.addDivider();
	builder.addSkip();
	builder.addSubsectionTitle(tr::lng_entiny_ghost_scope());
	AddEntinyToggle(
		builder,
		u"entiny/ghost-scope-users"_q,
		tr::lng_entiny_ghost_scope_users(),
		Config::GhostExcludeUsers,
		Config::GhostMode.value(),
		true);
	AddEntinyToggle(
		builder,
		u"entiny/ghost-scope-groups"_q,
		tr::lng_entiny_ghost_scope_groups(),
		Config::GhostExcludeGroups,
		Config::GhostMode.value(),
		true);
	AddEntinyToggle(
		builder,
		u"entiny/ghost-scope-channels"_q,
		tr::lng_entiny_ghost_scope_channels(),
		Config::GhostExcludeChannels,
		Config::GhostMode.value(),
		true);
	builder.addSkip();
}

class GhostMode final : public Section<GhostMode> {
public:
	GhostMode(
		QWidget *parent,
		not_null<Window::SessionController*> controller);

	[[nodiscard]] rpl::producer<QString> title() override;

private:
	void setupContent();

};

const auto kMeta = BuildHelper({
	.id = GhostMode::Id(),
	.parentId = EntinyPrivacyId(),
	.title = &tr::lng_entiny_ghost,
	.icon = &st::entinyIconGhost,
}, [](SectionBuilder &builder) {
	BuildGhost(builder);
});

GhostMode::GhostMode(
	QWidget *parent,
	not_null<Window::SessionController*> controller)
: Section(parent, controller) {
	setupContent();
}

rpl::producer<QString> GhostMode::title() {
	return tr::lng_entiny_ghost();
}

void GhostMode::setupContent() {
	const auto content = Ui::CreateChild<Ui::VerticalLayout>(this);
	build(content, kMeta.build);
	Ui::ResizeFitChild(this, content);
}

} // namespace

Type EntinyGhostModeId() {
	return GhostMode::Id();
}

} // namespace Settings
