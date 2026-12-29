#include "entiny/profile/entiny_linked_channel.h"

#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_histories.h"
#include "data/data_session.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_item_preview.h"
#include "info/profile/info_profile_icon.h"
#include "info/profile/info_profile_text.h"
#include "info/profile/info_profile_values.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/text/text_utilities.h"
#include "ui/text/text_variant.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/slide_wrap.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_boxes.h"
#include "styles/style_info.h"
#include "styles/style_info_profile_actions.h"

#include <rpl/rpl.h>

namespace Entiny::Profile {

::Ui::VerticalBlocks::Part MakeLinkedChannel(
		not_null<::Ui::VerticalLayout*> parent,
		not_null<::Window::SessionController*> window,
		not_null<ChannelData*> group) {
	auto wrap = object_ptr<::Ui::SlideWrap<::Ui::VerticalLayout>>(
		parent,
		object_ptr<::Ui::VerticalLayout>(parent));
	const auto raw = wrap.data();

	auto channel = group->session().changes().peerFlagsValue(
		group,
		::Data::PeerUpdate::Flag::DiscussionLink
	) | rpl::map([=]() -> ChannelData* {
		const auto linked = group->discussionLink();
		return (linked && (linked->isPublic() || linked->amIn()))
			? linked
			: nullptr;
	}) | rpl::start_spawning(raw->lifetime());

	auto text = rpl::duplicate(
		channel
	) | rpl::map([](ChannelData *channel) {
		return channel
			? ::Info::Profile::NameValue(channel)
			: rpl::single(QString());
	}) | rpl::flatten_latest() | rpl::map([](const QString &name) {
		return name.isEmpty() ? TextWithEntities() : tr::link(name);
	});
	auto line = ::Info::Profile::CreateTextWithLabel(
		raw,
		tr::lng_manage_linked_channel(tr::marked),
		std::move(text),
		st::infoLabel,
		st::infoLabeled,
		st::infoProfilePersonalChannelPadding);
	line.text->setClickHandlerFilter([=](
			const ClickHandlerPtr &,
			Qt::MouseButton) {
		if (const auto linked = group->discussionLink()) {
			window->showPeerHistory(
				linked,
				::Window::SectionShow::Way::Forward);
		}
		return false;
	});
	raw->entity()->add(std::move(line.wrap));

	struct LastPost {
		MsgId id;
		rpl::variable<TextWithEntities> text;
		rpl::variable<bool> shown = false;
		rpl::lifetime lifetime;
	};
	const auto last = raw->lifetime().make_state<LastPost>();
	auto post = ::Info::Profile::CreateTextWithLabel(
		raw,
		tr::lng_entiny_linked_channel_post(tr::marked),
		last->text.value(),
		st::infoLabel,
		st::infoLabeled,
		st::infoProfilePersonalChannelPadding);
	post.wrap->toggleOn(last->shown.value());
	post.text->setClickHandlerFilter([=](
			const ClickHandlerPtr &,
			Qt::MouseButton) {
		if (const auto linked = group->discussionLink()) {
			if (last->id) {
				window->showPeerHistory(
					linked,
					::Window::SectionShow::Way::Forward,
					last->id);
				return false;
			}
			window->showPeerHistory(
				linked,
				::Window::SectionShow::Way::Forward);
		}
		return false;
	});
	raw->entity()->add(std::move(post.wrap));

	const auto applyLast = [=](ChannelData *linked) {
		if (!linked) {
			last->id = MsgId();
			last->text = TextWithEntities();
			last->shown = false;
			return;
		}
		const auto history = linked->owner().history(linked);
		const auto fill = [=] {
			if (const auto item = history->lastMessage()) {
				last->id = item->id;
				auto preview = item->toPreview({
					.hideSender = true,
					.generateImages = false,
				});
				last->text = preview.text.text.isEmpty()
					? item->notificationText()
					: std::move(preview.text);
				last->shown = true;
			} else {
				last->id = MsgId();
				last->text = TextWithEntities();
				last->shown = false;
			}
		};
		if (history->lastMessageKnown()) {
			fill();
		}
		history->owner().histories().requestDialogEntry(
			history,
			crl::guard(raw, fill));
	};
	rpl::duplicate(
		channel
	) | rpl::on_next(applyLast, last->lifetime);

	object_ptr<::Info::Profile::FloatingIcon>(
		raw,
		st::infoIconMediaChannel,
		st::infoPersonalChannelIconPosition);

	raw->toggleOn(std::move(
		channel
	) | rpl::map([](ChannelData *channel) {
		return (channel != nullptr);
	}));
	raw->finishAnimating();

	return { .widget = std::move(wrap), .shown = raw->toggledValue() };
}

} // namespace Entiny::Profile
