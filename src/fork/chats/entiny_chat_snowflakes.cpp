#include "entiny/chats/entiny_chat_snowflakes.h"

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "entiny/config/entiny_config.h"
#include "ui/effects/snowflakes.h"
#include "ui/rp_widget.h"

#include <QtGui/QPainter>

#include <memory>
#include <rpl/rpl.h>

namespace Entiny::ChatSnowflakes {
namespace {

auto &Overlays() {
	static auto overlays = base::flat_map<
		Ui::RpWidget*,
		std::unique_ptr<Ui::Snowflakes>>();
	return overlays;
}

void Watch(not_null<Ui::RpWidget*> widget) {
	static auto watched = base::flat_set<Ui::RpWidget*>();
	if (!watched.emplace(widget.get()).second) {
		return;
	}
	widget->lifetime().add([=] {
		Overlays().remove(widget.get());
		watched.remove(widget.get());
	});
	rpl::merge(
		Config::ChatSnowflakes.changes(),
		Config::ActionBarSnowflakes.changes()
	) | rpl::on_next([=] {
		widget->update();
	}, widget->lifetime());
}

} // namespace

void Paint(
		not_null<Ui::RpWidget*> widget,
		QPainter &p,
		QRect clip,
		bool enabled) {
	Watch(widget);
	if (!enabled) {
		Overlays().remove(widget.get());
		return;
	}
	auto &overlays = Overlays();
	auto i = overlays.find(widget.get());
	if (i == end(overlays)) {
		auto snow = std::make_unique<Ui::Snowflakes>([=](const QRect &rect) {
			widget->update(rect);
		});
		snow->setBrush(QColor(230, 230, 230));
		i = overlays.emplace(widget.get(), std::move(snow)).first;
	}
	i->second->setPaused(!widget->isVisible());
	p.save();
	p.setClipRect(clip, Qt::IntersectClip);
	i->second->paint(p, widget->visibleRegion().boundingRect());
	p.restore();
}

} // namespace Entiny::ChatSnowflakes
