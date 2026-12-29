#pragma once

class PeerData;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
struct BotVerifyDetails;
} // namespace Ui

namespace Entiny::Badges {

void Start(not_null<Main::Session*> session);

[[nodiscard]] Ui::BotVerifyDetails *Details(not_null<const PeerData*> peer);
[[nodiscard]] bool IsLocal(not_null<const PeerData*> peer);
[[nodiscard]] QString Title(not_null<const PeerData*> peer);
[[nodiscard]] QString Description(not_null<const PeerData*> peer);
void Show(not_null<PeerData*> peer);

} // namespace Entiny::Badges
