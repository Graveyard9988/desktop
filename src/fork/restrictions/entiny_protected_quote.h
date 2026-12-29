#pragma once

#include "base/basic_types.h"
#include "data/data_types.h"

class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace HistoryView {
struct SelectedQuote;
} // namespace HistoryView

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::ProtectedQuote {

[[nodiscard]] bool CanSelectForward(
	not_null<Window::SessionController*> controller,
	const HistoryItem *item);
[[nodiscard]] bool NeedsCopyForward(
	not_null<Main::Session*> session,
	const MessageIdsList &ids);
bool ForwardSelected(
	not_null<Window::SessionController*> controller,
	MessageIdsList ids,
	Fn<void()> done = nullptr);
void AddForwardAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	HistoryItem *item);
void AddAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	HistoryItem *item,
	const HistoryView::SelectedQuote &quote);

} // namespace Entiny::ProtectedQuote
