#pragma once

#include "base/basic_types.h"
#include "ui/text/text_entity.h"
#include "window/window_peer_menu.h"

#include <QtCore/QJsonObject>

class HistoryItem;
class PeerData;

namespace Main {
class Session;
}
namespace Ui {
class PopupMenu;
}

namespace Entiny::Plugins {

struct Script {
	QString id;
	QString version;
	QByteArray bytes;
	QString source;
	QString unsupported;
	QJsonObject header;
	bool python = false;
	bool preview = false;
	bool read = false;
	bool command = false;
};

void Run(not_null<Main::Session*> session, const Script &script);
void Stop(not_null<Main::Session*> session, const Script &script, bool erase);
[[nodiscard]] bool Active(not_null<Main::Session*> session, const Script &script);
void Controls(
	not_null<Window::SessionController*> controller,
	const Script &script);

void AddMessageActions(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	HistoryItem *item);
void AddPeerActions(
	not_null<Window::SessionController*> controller,
	PeerData *peer,
	const Window::PeerMenuCallback &add,
	bool profile);
[[nodiscard]] bool InterceptCommand(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	const TextWithTags &text,
	Fn<void(TextWithTags)> done);

}
