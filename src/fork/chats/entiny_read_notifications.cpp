#include "entiny/chats/entiny_read_notifications.h"

#include "core/application.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "data/notify/data_notify_settings.h"
#include "dialogs/dialogs_key.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "ui/widgets/menu/menu_item_base.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include <QtGui/QAction>

#include <set>

namespace Entiny::ReadNotifications {
namespace {

constexpr auto kVersion = quint32(1);
constexpr auto kMaxPicked = quint32(2000);

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"read_notification_chats"_q, [this](QDataStream &stream) {
		stream << kVersion << quint32(peers.size());
		for (const auto peer : peers) {
			stream << quint64(SerializePeerId(peer));
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kVersion || count > kMaxPicked) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto serialized = quint64();
			stream >> serialized;
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			if (const auto peer = DeserializePeerId(serialized)) {
				peers.insert(peer);
			}
		}
	}

	void save() {
		file.changed();
		file.save();
	}

	Vault::File file;
	std::set<PeerId> peers;
};

[[nodiscard]] bool AllowsChat(PeerData *peer) {
	if (!peer || peer->isSelf() || peer->isBroadcast()) {
		return false;
	} else if (const auto user = peer->asUser()) {
		return !user->isBot() && !user->isInaccessible();
	}
	return peer->isChat() || peer->isMegagroup();
}

[[nodiscard]] bool SilentEnabled(not_null<PeerData*> peer) {
	return peer->isUser()
		? Config::ReadNotifications.current()
		: Config::GroupReadNotifications.current();
}

[[nodiscard]] bool Picked(not_null<PeerData*> peer) {
	if (!peer->session().entinyReady()) {
		return false;
	}
	return Vault::ForSession<Store>(&peer->session()).peers.contains(peer->id);
}

[[nodiscard]] bool Viewing(not_null<History*> history) {
	for (const auto &window : history->session().windows()) {
		if (window->activeChatCurrent().history() == history) {
			return true;
		}
	}
	return false;
}

void Alert(not_null<History*> history, bool named) {
	const auto peer = history->peer;
	const auto locked = Core::App().passcodeLocked();
	const auto text = (!locked && named && peer->isUser())
		? tr::lng_entiny_read_receipt_alert(tr::now, lt_user, peer->name())
		: tr::lng_entiny_message_was_read(tr::now);
	if (const auto window = history->session().tryResolveWindow(peer)) {
		window->showToast(text);
	}
}

} // namespace

void OnRead(not_null<History*> history, MsgId until) {
	const auto peer = history->peer;
	const auto from = history->outboxReadTillId();
	if (!IsServerMsgId(until)
		|| until <= from
		|| !AllowsChat(peer)
		|| history->owner().notifySettings().isMuted(peer)
		|| Viewing(history)) {
		return;
	}
	const auto silent = SilentEnabled(peer)
		&& (!Config::ReadNotificationsPicked.current() || Picked(peer));
	const auto inApp = Config::NotifyOnRead.current() && peer->isUser();
	if (!silent && !inApp) {
		return;
	}
	Alert(history, inApp || peer->isUser());
}

void AddAction(PeerData *peer, const Ui::Menu::MenuCallback &addAction) {
	if (!Config::ReadNotificationsPicked.current()
		|| !AllowsChat(peer)
		|| !SilentEnabled(peer)) {
		return;
	}
	const auto action = addAction({
		.text = tr::lng_entiny_notify_on_read(tr::now),
		.handler = [=] {
			if (!peer->session().entinyReady()) {
				return;
			}
			auto &store = Vault::ForSession<Store>(&peer->session());
			if (!store.peers.erase(peer->id)) {
				store.peers.insert(peer->id);
			}
			store.save();
		},
		.icon = &st::menuIconNotifications,
	});
	if (action) {
		action->setCheckable(true);
		action->setChecked(Picked(peer));
	}
}

} // namespace Entiny::ReadNotifications
