#include "entiny/deleted/entiny_burn.h"

#include "base/unixtime.h"
#include "data/data_groups.h"
#include "data/data_histories.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_types.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/boxes/confirm_box.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include <set>

namespace Entiny::Burn {
namespace {

constexpr auto kVersion = quint32(1);
constexpr auto kMaxIds = quint32(2000);

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"burned_messages"_q, [this](QDataStream &stream) {
		stream << kVersion << quint32(ids.size());
		for (const auto &id : ids) {
			stream
				<< quint64(SerializePeerId(id.peer))
				<< qint64(id.msg.bare);
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kVersion || count > kMaxIds) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto peerSerialized = quint64();
			auto message = qint64();
			stream >> peerSerialized >> message;
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			const auto peer = DeserializePeerId(peerSerialized);
			if (peer && IsServerMsgId(MsgId(message))) {
				ids.emplace(peer, MsgId(message));
			}
		}
	}

	void save() {
		file.changed();
		file.save();
	}

	Vault::File file;
	std::set<FullMsgId> ids;
};

[[nodiscard]] Store *Find(not_null<Main::Session*> session) {
	if (!session->entinyReady()) {
		return nullptr;
	}
	return &Vault::ForSession<Store>(session);
}

[[nodiscard]] bool CanBurn(not_null<HistoryItem*> item) {
	const auto peer = item->history()->peer;
	if (!Config::BurnMessage.current()
		|| !item->out()
		|| !item->isRegular()
		|| item->isService()
		|| item->isScheduled()
		|| item->isEphemeral()
		|| item->entinyDeleted
		|| !IsServerMsgId(item->id)
		|| peer->isSelf()
		|| item->history()->owner().groups().find(item)
		|| !item->canDelete()) {
		return false;
	}
	return peer->isChannel()
		|| item->canDeleteForEveryone(base::unixtime::now());
}

void Run(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	if (!CanBurn(item)) {
		return;
	}
	Mark(item);
	controller->session().data().histories().deleteMessages(
		MessageIdsList{ item->fullId() },
		true);
	controller->showToast(tr::lng_entiny_burn_done(tr::now));
}

} // namespace

bool IsBurned(not_null<HistoryItem*> item) {
	return IsBurned(&item->history()->session(), item->fullId());
}

bool IsBurned(not_null<Main::Session*> session, FullMsgId id) {
	const auto store = Find(session);
	if (!store || !IsServerMsgId(id.msg)) {
		return false;
	} else if (id.peer) {
		return store->ids.contains(id);
	}
	for (const auto &burned : store->ids) {
		if (burned.msg == id.msg) {
			return true;
		}
	}
	return false;
}

bool HasPeer(not_null<History*> history) {
	const auto store = Find(&history->session());
	if (!store) {
		return false;
	}
	for (const auto &id : store->ids) {
		if (id.peer == history->peer->id) {
			return true;
		}
	}
	return false;
}

bool HasAny(not_null<Main::Session*> session) {
	const auto store = Find(session);
	return store && !store->ids.empty();
}

bool KeepsLocally(not_null<HistoryItem*> item) {
	return !item->entinyDeleted && IsBurned(item);
}

void Mark(not_null<HistoryItem*> item) {
	const auto store = Find(&item->history()->session());
	if (!store) {
		return;
	}
	if (store->ids.size() >= kMaxIds && !store->ids.contains(item->fullId())) {
		store->ids.erase(store->ids.begin());
	}
	store->ids.insert(item->fullId());
	store->save();
}

void Forget(not_null<HistoryItem*> item) {
	const auto store = Find(&item->history()->session());
	if (!store || !store->ids.erase(item->fullId())) {
		return;
	}
	store->save();
}

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	if (!item
		|| (&item->history()->session() != &controller->session())
		|| !CanBurn(item)) {
		return;
	}
	const auto itemId = item->fullId();
	menu->addAction(tr::lng_entiny_burn_message(tr::now), [=] {
		const auto item = controller->session().data().message(itemId);
		if (!item || !CanBurn(item)) {
			return;
		}
		controller->show(Ui::MakeConfirmBox({
			.text = tr::lng_entiny_burn_confirm(),
			.confirmed = [=](Fn<void()> &&close) {
				close();
				if (const auto item = controller->session().data().message(itemId)) {
					Run(controller, item);
				}
			},
			.confirmText = tr::lng_entiny_burn_do(),
			.title = tr::lng_entiny_burn_message(),
		}));
	}, &st::menuIconDelete);
}

} // namespace Entiny::Burn
