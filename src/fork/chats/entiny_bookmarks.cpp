#include "entiny/chats/entiny_bookmarks.h"

#include "apiwrap.h"
#include "data/data_peer.h"
#include "data/data_media_types.h"
#include "data/data_session.h"
#include "main/main_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/restrictions/entiny_restrictions.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/history_item_helpers.h"
#include "lang/lang_keys.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "ui/widgets/popup_menu.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"

#include "base/flat_set.h"

#include <algorithm>
#include <range/v3/view/reverse.hpp>

namespace Entiny::Bookmarks {
namespace {

constexpr auto kVersion = quint32(3);
constexpr auto kMaxEntries = 1000;
constexpr auto kPageSize = 100;

enum class Kind : quint8 {
	Unknown = 0,
	User = 1,
	Bot = 2,
	Group = 3,
	Channel = 4,
};

struct Entry {
	FullMsgId id;
	QString title;
	QString excerpt;
	bool copyRestricted = false;
	Kind kind = Kind::Unknown;
};

[[nodiscard]] Kind KindOf(not_null<PeerData*> peer) {
	if (peer->isBot()) {
		return Kind::Bot;
	} else if (peer->isBroadcast()) {
		return Kind::Channel;
	} else if (peer->isChat() || peer->isMegagroup()) {
		return Kind::Group;
	} else if (peer->isUser()) {
		return Kind::User;
	}
	return Kind::Unknown;
}

[[nodiscard]] Kind ResolvedKind(
		not_null<Main::Session*> session,
		const Entry &entry) {
	if (entry.kind != Kind::Unknown) {
		return entry.kind;
	} else if (const auto peer = session->data().peerLoaded(entry.id.peer)) {
		return KindOf(peer);
	}
	return Kind::Unknown;
}

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"bookmarks"_q, [this](QDataStream &stream) {
		stream << kVersion << quint32(entries.size());
		for (const auto &[id, title, excerpt, copyRestricted, kind] : entries) {
			stream << SerializePeerId(id.peer) << qint64(id.msg.bare) << title << excerpt << copyRestricted << quint8(kind);
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if ((version < 1 || version > kVersion) || count > kMaxEntries) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto peer = quint64();
			auto message = qint64();
			auto entry = Entry();
			stream >> peer >> message >> entry.title >> entry.excerpt;
			if (version >= 2) {
				stream >> entry.copyRestricted;
			} else {
				entry.excerpt.clear();
			}
			if (version >= 3) {
				auto kind = quint8();
				stream >> kind;
				entry.kind = (kind <= quint8(Kind::Channel))
					? Kind(kind)
					: Kind::Unknown;
			}
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			if (peer && IsServerMsgId(MsgId(message))) {
				entry.id = FullMsgId(DeserializePeerId(peer), MsgId(message));
				entries.push_back(std::move(entry));
			}
		}
		if (version < kVersion) {
			file.changed();
		}
	}

	[[nodiscard]] bool contains(FullMsgId id) const {
		return std::ranges::find(entries, id, &Entry::id) != entries.end();
	}

	void add(not_null<HistoryItem*> item) {
		if (!contains(item->fullId())) {
			if (entries.size() >= kMaxEntries) {
				entries.erase(entries.begin());
			}
			auto excerpt = Restrictions::ForbidsCopy(item)
				? QString()
				: item->originalText().text.simplified().left(80);
			if (!excerpt.isEmpty() && excerpt.at(excerpt.size() - 1).isHighSurrogate()) {
				excerpt.chop(1);
			}
			entries.push_back({
				.id = item->fullId(),
				.title = item->history()->peer->name(),
				.excerpt = std::move(excerpt),
				.copyRestricted = Restrictions::IsCopyRestricted(item),
				.kind = KindOf(item->history()->peer),
			});
			changed();
		}
	}

	void remove(FullMsgId id) {
		if (std::erase_if(entries, [&](const Entry &entry) { return entry.id == id; })) {
			changed();
		}
	}

	void changed() {
		file.changed();
		file.save();
		updates.fire({});
	}

	void save() {
		file.save();
	}

	std::vector<Entry> entries;
	Vault::File file;
	rpl::event_stream<> updates;
};

void Open(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		FullMsgId id) {
	const auto session = &controller->session();
	const auto apply = crl::guard(box, [=] {
		if (!Config::BookmarksEnabled.current()) {
			return;
		} else if (const auto item = session->data().message(id)) {
			box->closeBox();
			controller->showMessage(item, Window::SectionShow::Way::Forward);
		} else {
			controller->showToast(tr::lng_entiny_bookmark_unavailable(tr::now));
		}
	});
	if (session->data().message(id)) {
		apply();
	} else if (const auto peer = session->data().peerLoaded(id.peer)) {
		session->api().requestMessageData(peer, id.msg, apply);
	} else if (!peerIsChannel(id.peer)) {
		session->api().requestMessageData(nullptr, id.msg, apply);
	} else {
		controller->showToast(tr::lng_entiny_bookmark_unavailable(tr::now));
	}
}

} // namespace

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	const auto media = item ? item->media() : nullptr;
	if (!Config::BookmarksEnabled.current() || !item || !IsServerMsgId(item->id)
		|| !item->isRegular() || item->isService() || item->isEphemeral()
		|| item->ttlDestroyAt() || (media && media->ttlSeconds())
		|| IsAnchoredEphemeral(item)) {
		return;
	}
	const auto session = &controller->session();
	const auto id = item->fullId();
	const auto &store = Vault::ForSession<Store>(session);
	menu->addAction((store.contains(id)
		? tr::lng_entiny_bookmark_remove
		: tr::lng_entiny_bookmark_add)(tr::now), [=] {
		if (!Config::BookmarksEnabled.current()) {
			return;
		}
		auto &store = Vault::ForSession<Store>(session);
		if (store.contains(id)) {
			store.remove(id);
		} else if (const auto item = session->data().message(id)) {
			store.add(item);
		}
	}, &st::menuIconFave);
}

void ShowBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	const auto session = &controller->session();
	auto &store = Vault::ForSession<Store>(session);
	box->setTitle(tr::lng_entiny_bookmarks());
	box->setWidth(st::boxWideWidth);
	const auto filters = box->addRow(object_ptr<Ui::VerticalLayout>(box));
	const auto rows = box->addRow(object_ptr<Ui::VerticalLayout>(box));
	const auto more = box->addRow(object_ptr<Ui::LinkButton>(
		box, tr::lng_stories_show_more(tr::now)));
	const auto limit = box->lifetime().make_state<int>(kPageSize);
	const auto filter = box->lifetime().make_state<Kind>(Kind::Unknown);
	const auto update = box->lifetime().make_state<Fn<void()>>();
	*update = [=, &store] {
		filters->clear();
		rows->clear();
		auto kinds = base::flat_set<Kind>();
		for (const auto &entry : store.entries) {
			const auto kind = ResolvedKind(session, entry);
			if (kind != Kind::Unknown) {
				kinds.emplace(kind);
			}
		}
		if (kinds.size() > 1) {
			const auto addFilter = [&](Kind kind, const QString &text) {
				const auto button = filters->add(
					object_ptr<Ui::LinkButton>(filters, text));
				button->setClickedCallback([=] {
					crl::on_main(box, [=] {
						*filter = kind;
						*limit = kPageSize;
						(*update)();
					});
				});
			};
			addFilter(Kind::Unknown, tr::lng_filters_all(tr::now));
			if (kinds.contains(Kind::Channel)) {
				addFilter(Kind::Channel, tr::lng_filters_include_channels(tr::now));
			}
			if (kinds.contains(Kind::Group)) {
				addFilter(Kind::Group, tr::lng_filters_include_groups(tr::now));
			}
			if (kinds.contains(Kind::User)) {
				addFilter(Kind::User, tr::lng_filters_name_people(tr::now));
			}
			if (kinds.contains(Kind::Bot)) {
				addFilter(Kind::Bot, tr::lng_filters_include_bots(tr::now));
			}
		} else {
			*filter = Kind::Unknown;
		}
		auto shown = 0;
		auto matched = 0;
		for (const auto &entry : store.entries | ranges::views::reverse) {
			if (*filter != Kind::Unknown
				&& ResolvedKind(session, entry) != *filter) {
				continue;
			}
			++matched;
			if (shown++ >= *limit) {
				continue;
			}
			const auto id = entry.id;
			const auto open = rows->add(object_ptr<Ui::LinkButton>(rows, entry.title));
			open->setClickedCallback([=] { Open(box, controller, id); });
			const auto peer = session->data().peerLoaded(id.peer);
			if (!entry.excerpt.isEmpty()
				&& (Restrictions::CopyBypassed()
					|| (!entry.copyRestricted && (!peer || Restrictions::AllowsCopy(peer))))) {
				rows->add(object_ptr<Ui::FlatLabel>(rows, entry.excerpt, st::boxLabel));
			}
			const auto remove = rows->add(object_ptr<Ui::LinkButton>(
				rows, tr::lng_entiny_bookmark_remove(tr::now)));
			remove->setClickedCallback([=, &store] {
				crl::on_main(box, [=, &store] { store.remove(id); });
			});
		}
		if (!matched) {
			rows->add(object_ptr<Ui::FlatLabel>(
				rows, tr::lng_entiny_bookmarks_empty(), st::boxLabel));
		}
		more->setVisible(matched > *limit);
	};
	more->setClickedCallback([=] {
		*limit += kPageSize;
		(*update)();
	});
	rpl::merge(
		store.updates.events(),
		Config::AllowProtectedCopy.changes()
	) | rpl::on_next(*update, box->lifetime());
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	(*update)();
}

} // namespace Entiny::Bookmarks
