#pragma once

#include "base/basic_types.h"
#include "ui/text/text_entity.h"

class History;
class HistoryItem;

namespace Main {
class Session;
}
namespace Ui {
class GenericBox;
}

class PeerData;
namespace Window {
class SessionController;
}
namespace Ui::Menu {
struct MenuCallback;
}

namespace Entiny::TextCleaner {
void AddRulesAction(
	not_null<Window::SessionController*> controller,
	PeerData *peer,
	const Ui::Menu::MenuCallback &add);
void ShowFromSelected(
	not_null<Window::SessionController*> controller,
	PeerData *peer,
	QString selected);


[[nodiscard]] TextWithEntities Clean(
	const HistoryItem &item,
	TextWithEntities text,
	bool skipZalgo = false);
[[nodiscard]] QString Plain(QString text);
[[nodiscard]] TextWithEntities Filter(TextWithEntities text);
[[nodiscard]] bool Hides(not_null<const HistoryItem*> item);
[[nodiscard]] HistoryItem *ChatListPreview(not_null<History*> history);
void PatternsBox(not_null<Ui::GenericBox*> box, not_null<Main::Session*> session);

}
