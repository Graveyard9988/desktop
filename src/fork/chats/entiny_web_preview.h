#pragma once

#include "base/basic_types.h"

#include <memory>

class HistoryItem;

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class GenericBox;
class PopupMenu;
} // namespace Ui

namespace Entiny::WebPreview {

[[nodiscard]] QString Apply(const QString &url);
[[nodiscard]] QString ApplyText(const QString &text);
void Edit(not_null<Ui::GenericBox*> box);
void Refetch(not_null<HistoryItem*> item);
void AddRefetchAction(
	not_null<Ui::PopupMenu*> menu,
	std::shared_ptr<ChatHelpers::Show> show,
	HistoryItem *item);

} // namespace Entiny::WebPreview
