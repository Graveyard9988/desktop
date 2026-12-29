#pragma once

#include "base/object_ptr.h"

#include <memory>

namespace Calls {
class Call;
class GroupCall;
} // namespace Calls

namespace Ui {
class BoxContent;
class Show;
} // namespace Ui

namespace Entiny::CallInsights {

void Show(not_null<Calls::Call*> call, const std::shared_ptr<Ui::Show> &show);
void ShowGroup(
	not_null<Calls::GroupCall*> call,
	Fn<void(object_ptr<Ui::BoxContent>)> showBox);

}
