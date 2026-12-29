#pragma once

#include "base/basic_types.h"

class History;
class PeerData;
struct MsgId;

namespace Ui::Menu {
struct MenuCallback;
} // namespace Ui::Menu

namespace Entiny::ReadNotifications {

void OnRead(not_null<History*> history, MsgId until);
void AddAction(PeerData *peer, const Ui::Menu::MenuCallback &addAction);

} // namespace Entiny::ReadNotifications
