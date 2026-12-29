#pragma once

#include "base/basic_types.h"

class QPainter;
class QRect;

namespace Ui {
class RpWidget;
} // namespace Ui

namespace Entiny::ChatSnowflakes {

void Paint(
	not_null<Ui::RpWidget*> widget,
	QPainter &p,
	QRect clip,
	bool enabled);

}
