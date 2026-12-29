#pragma once

#include "base/basic_types.h"
#include "ui/image/image_location.h"
#include "ui/userpic_view.h"
#include "window/window_peer_menu.h"

#include <QtGui/QImage>

#include <optional>
#include <rpl/producer.h>

class PeerData;
class QPainter;
struct PaintUserpicContext;

namespace Entiny::LocalNames {

[[nodiscard]] const QString *Name(const PeerData &peer);
[[nodiscard]] const QString *ShortName(const PeerData &peer);
[[nodiscard]] const QString *About(const PeerData &peer);
[[nodiscard]] const QString *Username(const PeerData &peer);
[[nodiscard]] QString Badge(const PeerData &peer);
[[nodiscard]] const QImage *Photo(const PeerData &peer);
[[nodiscard]] std::optional<InMemoryKey> PhotoKey(const PeerData &peer);
[[nodiscard]] bool PaintUserpic(
	const PeerData &peer,
	QPainter &p,
	Ui::PeerUserpicView &view,
	PaintUserpicContext context);
[[nodiscard]] QImage MakeUserpic(
	not_null<PeerData*> peer,
	int size,
	std::optional<int> radius);
void AddAction(
	not_null<Window::SessionController*> controller,
	PeerData *peer,
	const Window::PeerMenuCallback &add);
void AddSettingsRows(
	not_null<Window::SessionController*> controller,
	Fn<void(
		const QString &id,
		rpl::producer<QString> title,
		Fn<void()> click)> add);

}
