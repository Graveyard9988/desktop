#pragma once

#include "base/basic_types.h"
#include "window/window_peer_menu.h"

class History;
class PeerData;
class UserData;

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Settings::Builder {
class SectionBuilder;
} // namespace Settings::Builder

namespace Entiny::MassDelete {

void ShowDeletePhotos(
	not_null<Window::SessionController*> controller,
	not_null<UserData*> user);

void AddProfileActions(
	not_null<Window::SessionController*> controller,
	PeerData *peer,
	const Window::PeerMenuCallback &add);

void AddChatActions(
	not_null<Window::SessionController*> controller,
	PeerData *peer,
	const Window::PeerMenuCallback &add);

void AddChatActions(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	History *history);

void AddChatActions(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	PeerData *peer);

void AddSettingsRows(Settings::Builder::SectionBuilder &builder);

} // namespace Entiny::MassDelete
