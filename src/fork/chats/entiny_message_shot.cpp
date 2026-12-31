#include "entiny/chats/entiny_message_shot.h"

#include "base/call_delayed.h"
#include "base/flat_set.h"
#include "core/file_utilities.h"
#include "data/data_groups.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/restrictions/entiny_restrictions.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/chat/chat_style.h"
#include "ui/chat/chat_theme.h"
#include "ui/effects/path_shift_gradient.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/rp_widget.h"
#include "ui/style/style_core_scale.h"
#include "ui/widgets/popup_menu.h"
#include "window/section_widget.h"
#include "window/themes/window_theme.h"
#include "window/window_session_controller.h"
#include "styles/style_chat.h"
#include "styles/style_menu_icons.h"

#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <algorithm>
#include <cmath>

namespace Entiny::MessageShot {
namespace {

constexpr auto kMaxMessages = 50;
constexpr auto kMaxPixels = 16'000'000;
constexpr auto kPadding = 8;

class ShotDelegate final : public HistoryView::SimpleElementDelegate {
public:
	ShotDelegate(
		not_null<Window::SessionController*> controller,
		Fn<void()> update)
	: SimpleElementDelegate(controller, std::move(update)) {
	}

	HistoryView::Context elementContext() override {
		return HistoryView::Context::History;
	}

	HistoryView::ElementChatMode elementChatMode() override {
		return _wide
			? HistoryView::ElementChatMode::Wide
			: HistoryView::ElementChatMode::Default;
	}

	void setWide(bool wide) {
		_wide = wide;
	}

private:
	bool _wide = false;

};

class ShotPreview final : public Ui::RpWidget {
public:
	ShotPreview(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		std::vector<not_null<HistoryItem*>> items)
	: RpWidget(box)
	, _box(box)
	, _session(&controller->session())
	, _theme(Window::Theme::DefaultChatThemeOn(lifetime()))
	, _style(std::make_unique<Ui::ChatStyle>(
		_session->colorIndicesValue()))
	, _delegate(std::make_unique<ShotDelegate>(
		controller,
		[=] { update(); }))
	, _items(std::move(items)) {
		_style->apply(_theme.get());
		if (!_items.empty()) {
			_delegate->setWide(_items.front()->history()->peer->isBroadcast());
		}
		createViews();

		_session->data().viewRepaintRequest(
		) | rpl::on_next([=](Data::RequestViewRepaint data) {
			if (_viewSet.contains(data.view)) {
				update();
			}
		}, lifetime());
		_session->data().peerDecorationsUpdated(
		) | rpl::on_next([=] {
			update();
		}, lifetime());
		_session->data().viewResizeRequest(
		) | rpl::on_next([=](not_null<HistoryView::Element*> view) {
			if (_viewSet.contains(view) && width() > 0) {
				relayout(width());
				update();
			}
		}, lifetime());
		_session->data().itemRemoved(
		) | rpl::on_next([=](not_null<const HistoryItem*> item) {
			removeItem(item);
		}, lifetime());
	}

	[[nodiscard]] QImage render() const {
		const auto width = this->width();
		const auto height = this->height();
		if (width <= 0 || height <= 0 || _items.empty()
			|| ranges::any_of(_items, &Restrictions::ForbidsCopy)) {
			return {};
		}
		const auto ratio = style::DevicePixelRatio();
		const auto pixels = int64(width) * height * ratio * ratio;
		const auto scale = (pixels > kMaxPixels)
			? std::sqrt(double(kMaxPixels) / double(pixels))
			: 1.;
		const auto dpr = ratio * scale;
		auto image = QImage(
			QSize(
				std::max(1, int(std::lround(width * dpr))),
				std::max(1, int(std::lround(height * dpr)))),
			QImage::Format_ARGB32_Premultiplied);
		image.setDevicePixelRatio(dpr);
		image.fill(Qt::transparent);
		auto p = QPainter(&image);
		paintShot(p, QRect(0, 0, width, height));
		return image;
	}

	int resizeGetHeight(int newWidth) override {
		relayout(newWidth);
		return height();
	}

protected:
	void paintEvent(QPaintEvent *e) override {
		auto p = QPainter(this);
		paintShot(p, e->rect());
	}

private:
	void createViews() {
		_views.clear();
		_viewSet.clear();
		_views.reserve(_items.size());
		for (const auto &item : _items) {
			auto view = item->createView(_delegate.get());
			view->skipInactiveTextAppearing();
			_viewSet.emplace(view.get());
			_views.push_back(std::move(view));
		}
		for (const auto &view : _views) {
			view->initDimensions();
		}
		auto previous = (HistoryView::Element*)nullptr;
		for (const auto &view : _views) {
			if (view->isHidden()) {
				continue;
			}
			if (previous) {
				const auto attach = view->computeIsAttachToPrevious(previous);
				view->setAttachToPrevious(attach, previous);
				previous->setAttachToNext(attach, view.get());
			} else {
				view->setAttachToPrevious(false);
			}
			previous = view.get();
		}
		if (previous) {
			previous->setAttachToNext(false);
		}
	}

	void relayout(int width) {
		auto height = kPadding;
		for (const auto &view : _views) {
			height += view->isHidden() ? 0 : view->resizeGetHeight(width);
		}
		height += kPadding;
		resize(width, std::max(height, kPadding * 2));
	}

	void paintShot(QPainter &p, QRect clip) const {
		Window::SectionWidget::PaintBackground(
			p,
			_theme.get(),
			size(),
			clip,
			true);
		_delegate->elementPathShiftGradient()->startFrame(
			0,
			width(),
			std::min(st::msgMaxWidth / 2, width() / 2));
		auto context = _theme->preparePaintContext(
			_style.get(),
			rect(),
			rect(),
			clip,
			true);
		context.skipSelectionCheck = true;
		auto y = kPadding;
		for (const auto &view : _views) {
			if (view->isHidden()) {
				continue;
			}
			context.outbg = view->hasOutLayout();
			p.save();
			p.translate(0, y);
			view->draw(p, context.translated(0, -y));
			p.restore();
			y += view->height();
		}
	}

	void removeItem(not_null<const HistoryItem*> item) {
		const auto i = std::find_if(
			_items.begin(),
			_items.end(),
			[&](not_null<HistoryItem*> current) {
				return current.get() == item.get();
			});
		if (i == _items.end()) {
			return;
		}
		_items.erase(i);
		createViews();
		if (width() > 0) {
			relayout(width());
		}
		update();
		if (_items.empty()) {
			_box->closeBox();
		}
	}

	const not_null<Ui::GenericBox*> _box;
	const not_null<Main::Session*> _session;
	const std::unique_ptr<Ui::ChatTheme> _theme;
	const std::unique_ptr<Ui::ChatStyle> _style;
	const std::unique_ptr<ShotDelegate> _delegate;
	std::vector<not_null<HistoryItem*>> _items;
	std::vector<std::unique_ptr<HistoryView::Element>> _views;
	base::flat_set<not_null<const HistoryView::Element*>> _viewSet;

};

[[nodiscard]] std::vector<not_null<HistoryItem*>> Collect(
		not_null<Main::Session*> session,
		const std::vector<FullMsgId> &ids) {
	auto seen = base::flat_set<FullMsgId>();
	auto result = std::vector<not_null<HistoryItem*>>();
	const auto add = [&](HistoryItem *item) {
		if (!item
			|| !item->isRegular()
			|| item->isService()
			|| (&item->history()->session() != session)) {
			return;
		}
		if (seen.emplace(item->fullId()).second) {
			result.push_back(item);
		}
	};
	for (const auto &id : ids) {
		const auto item = session->data().message(id);
		if (!item) {
			continue;
		}
		if (const auto group = session->data().groups().find(item)) {
			for (const auto &part : group->items) {
				add(part);
			}
		} else {
			add(item);
		}
	}
	std::sort(result.begin(), result.end(), [](
			not_null<HistoryItem*> a,
			not_null<HistoryItem*> b) {
		return (a->date() != b->date())
			? (a->date() < b->date())
			: (a->id < b->id);
	});
	return result;
}

void Show(
		not_null<Window::SessionController*> controller,
		std::vector<not_null<HistoryItem*>> items) {
	if (items.empty() || int(items.size()) > kMaxMessages
		|| ranges::any_of(items, &Restrictions::ForbidsCopy)) {
		return;
	}
	const auto width = st::msgMaxWidth
		+ st::msgMargin.left()
		+ st::msgMargin.right();
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_entiny_message_shot());
		box->setWidth(width);
		box->setNoContentMargin(true);
		const auto preview = box->addRow(
			object_ptr<ShotPreview>(box, controller, items),
			style::margins(),
			style::al_top);
		const auto take = [=] {
			return preview->render();
		};
		box->addButton(tr::lng_mediaview_copy(), [=] {
			const auto image = take();
			if (image.isNull()) {
				return;
			}
			QGuiApplication::clipboard()->setImage(image);
			box->closeBox();
		});
		box->addButton(tr::lng_context_save_image(), [=] {
			const auto image = take();
			if (image.isNull()) {
				return;
			}
			FileDialog::GetWritePath(
				box.get(),
				tr::lng_context_save_image(tr::now),
				u"PNG Image (*.png);;"_q + FileDialog::AllFilesFilter(),
				filedialogDefaultName(u"message"_q, u".png"_q),
				crl::guard(box, [=](QString &&path) {
					if (!path.isEmpty()) {
						image.save(path, "PNG");
					}
					box->closeBox();
				}));
		});
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

} // namespace

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		const std::vector<FullMsgId> &ids) {
	if (!Config::MessageShot.current()
		|| ids.empty()
		|| int(ids.size()) > kMaxMessages) {
		return;
	}
	menu->addAction(tr::lng_entiny_message_shot(tr::now), [=] {
		Show(controller, Collect(&controller->session(), ids));
	}, &st::menuIconPhoto);
}

} // namespace Entiny::MessageShot
