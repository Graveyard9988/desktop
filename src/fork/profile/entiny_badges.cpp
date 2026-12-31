#include "entiny/profile/entiny_badges.h"

#include "core/application.h"
#include "core/core_settings.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "main/main_session.h"
#include "mtproto/mtproto_proxy_data.h"
#include "ui/layers/generic_box.h"
#include "ui/toast/toast.h"
#include "ui/unread_badge.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"

#include <QtCore/QDateTime>
#include <QtCore/QFile>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QSaveFile>
#include <QtCore/QUrl>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <rpl/rpl.h>

#include <algorithm>
#include <map>
#include <optional>
#include <vector>

namespace Entiny::Badges {
namespace {

constexpr auto kEndpoint = "https://entiny-api.pages.dev/api/entinygram/badges";

enum class HolderKind : uchar {
	Any,
	User,
	Chat,
};

struct HolderKey {
	BareId id = 0;
	HolderKind kind = HolderKind::Any;

	friend inline bool operator<(HolderKey a, HolderKey b) {
		return (a.id != b.id) ? (a.id < b.id) : (a.kind < b.kind);
	}
	friend inline bool operator==(HolderKey a, HolderKey b) {
		return (a.id == b.id) && (a.kind == b.kind);
	}
};

struct Badge {
	QString slug;
	QMap<QString, QString> titles;
	QMap<QString, QString> descriptions;
	DocumentId emojiId = 0;
};

struct Ticket {
	int number = 0;
	qint64 since = 0;
};

struct Registry {
	std::map<HolderKey, Badge> holders;
	std::map<HolderKey, Ticket> tickets;
	std::vector<BareId> known;
	std::map<HolderKey, std::unique_ptr<Ui::BotVerifyDetails>> details;
	QString etag;
	QByteArray body;
	bool loaded = false;
	bool fetching = false;
	std::unique_ptr<QNetworkAccessManager> network;
};

[[nodiscard]] Registry &Get() {
	static auto result = Registry();
	return result;
}

[[nodiscard]] QString CachePath() {
	return cWorkingDir() + u"tdata/entiny_badges.json"_q;
}

[[nodiscard]] BareId Bare(PeerId id) {
	return id.value & PeerId::kChatTypeMask;
}

[[nodiscard]] QString Pick(const QMap<QString, QString> &strings) {
	const auto lang = Lang::GetInstance().id();
	const auto base = Lang::GetInstance().baseId();
	if (const auto i = strings.find(lang); i != strings.end() && !i->isEmpty()) {
		return *i;
	}
	if (const auto i = strings.find(base); i != strings.end() && !i->isEmpty()) {
		return *i;
	}
	if (const auto i = strings.find(u"en"_q); i != strings.end() && !i->isEmpty()) {
		return *i;
	}
	for (const auto &value : strings) {
		if (!value.isEmpty()) {
			return value;
		}
	}
	return QString();
}

[[nodiscard]] QMap<QString, QString> LocaleStrings(const QJsonObject &object) {
	auto result = QMap<QString, QString>();
	for (const auto &key : object.keys()) {
		const auto value = object.value(key).toString();
		if (!value.isEmpty()) {
			result.insert(key, value);
		}
	}
	return result;
}

[[nodiscard]] DocumentId ParseEmojiId(const QJsonValue &value) {
	if (value.isString()) {
		return DocumentId(value.toString().toULongLong());
	}
	return DocumentId(value.toInteger());
}

[[nodiscard]] BareId HolderId(const QJsonValue &value) {
	const auto raw = value.isString()
		? value.toString().toLongLong()
		: value.toInteger();
	const auto id = (raw < 0) ? BareId(0) - BareId(raw) : BareId(raw);
	constexpr auto kChannelPrefix = BareId(1'000'000'000'000);
	const auto bare = (id > kChannelPrefix) ? (id - kChannelPrefix) : id;
	return (bare <= PeerId::kChatTypeMask) ? bare : 0;
}

[[nodiscard]] HolderKind ParseKind(const QJsonValue &value) {
	const auto kind = value.toString();
	if (kind == u"user"_q) {
		return HolderKind::User;
	}
	if (kind == u"chat"_q || kind == u"channel"_q || kind == u"group"_q) {
		return HolderKind::Chat;
	}
	return HolderKind::Any;
}

template <typename Map>
[[nodiscard]] auto Lookup(const Map &map, not_null<const PeerData*> peer) {
	const auto id = Bare(peer->id);
	const auto kind = peer->isUser() ? HolderKind::User : HolderKind::Chat;
	if (const auto i = map.find(HolderKey{ id, kind }); i != map.end()) {
		return i;
	}
	return map.find(HolderKey{ id, HolderKind::Any });
}

[[nodiscard]] bool Parse(
		const QByteArray &body,
		std::map<HolderKey, Badge> &holders,
		std::map<HolderKey, Ticket> &tickets) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return false;
	}
	const auto root = document.object();
	if (!root.value(u"badges"_q).isArray() || !root.value(u"holders"_q).isArray()) {
		return false;
	}
	const auto badgesJson = root.value(u"badges"_q).toArray();
	auto bySlug = std::map<QString, Badge>();
	for (const auto &entry : badgesJson) {
		const auto object = entry.toObject();
		const auto slug = object.value(u"slug"_q).toString();
		if (slug.isEmpty()) {
			continue;
		}
		bySlug[slug] = Badge{
			.slug = slug,
			.titles = LocaleStrings(object.value(u"title"_q).toObject()),
			.descriptions = LocaleStrings(object.value(u"description"_q).toObject()),
			.emojiId = ParseEmojiId(object.value(u"emojiId"_q)),
		};
	}
	const auto holdersJson = root.value(u"holders"_q).toArray();
	auto parsed = std::map<HolderKey, Badge>();
	auto numbered = std::map<HolderKey, Ticket>();
	for (const auto &entry : holdersJson) {
		const auto object = entry.toObject();
		const auto id = HolderId(object.value(u"id"_q));
		const auto i = bySlug.find(object.value(u"badge"_q).toString());
		if (!id || i == bySlug.end()) {
			continue;
		}
		const auto key = HolderKey{ id, ParseKind(object.value(u"kind"_q)) };
		parsed[key] = i->second;
		const auto number = object.value(u"number"_q).toInt();
		if (number > 0) {
			numbered[key] = Ticket{
				.number = number,
				.since = object.value(u"since"_q).toInteger(),
			};
		}
	}
	if (!holdersJson.isEmpty() && parsed.empty()) {
		return false;
	}
	holders = std::move(parsed);
	tickets = std::move(numbered);
	return true;
}

void RebuildDetails() {
	auto &registry = Get();
	registry.details.clear();
	for (const auto &[key, badge] : registry.holders) {
		if (!badge.emojiId) {
			continue;
		}
		auto details = std::make_unique<Ui::BotVerifyDetails>();
		details->iconId = badge.emojiId;
		const auto title = Pick(badge.titles);
		const auto description = Pick(badge.descriptions);
		details->description = TextWithEntities{
			description.isEmpty() ? title : description,
		};
		registry.details.emplace(key, std::move(details));
	}
}

void RefreshPeers() {
	for (const auto &entry : Core::App().domain().accounts()) {
		const auto session = entry.account->maybeSession();
		if (!session) {
			continue;
		}
		auto touch = [&](PeerId peerId) {
			if (const auto peer = session->data().peerLoaded(peerId)) {
				// entiny: dialogs and top bar repaint badges on EmojiStatus, not VerifyInfo
				session->changes().peerUpdated(
					peer,
					Data::PeerUpdate::Flag::VerifyInfo
						| Data::PeerUpdate::Flag::EmojiStatus);
			}
		};
		for (const auto id : Get().known) {
			touch(peerFromUser(UserId(id)));
			touch(peerFromChat(ChatId(id)));
			touch(peerFromChannel(ChannelId(id)));
		}
	}
}

void Publish(
		std::map<HolderKey, Badge> holders,
		std::map<HolderKey, Ticket> tickets,
		QByteArray body,
		QString etag) {
	auto &registry = Get();
	for (const auto &[key, badge] : registry.holders) {
		if (std::find(registry.known.begin(), registry.known.end(), key.id)
			== registry.known.end()) {
			registry.known.push_back(key.id);
		}
	}
	registry.holders = std::move(holders);
	registry.tickets = std::move(tickets);
	for (const auto &[key, badge] : registry.holders) {
		if (std::find(registry.known.begin(), registry.known.end(), key.id)
			== registry.known.end()) {
			registry.known.push_back(key.id);
		}
	}
	registry.body = std::move(body);
	registry.etag = std::move(etag);
	RebuildDetails();
	RefreshPeers();
}

void SaveCache() {
	const auto &registry = Get();
	auto file = QSaveFile(CachePath());
	if (!file.open(QIODevice::WriteOnly)) {
		return;
	}
	const auto object = QJsonObject{
		{ u"etag"_q, registry.etag },
		{ u"body"_q, QString::fromUtf8(registry.body) },
	};
	file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
	file.commit();
}

void LoadCache() {
	auto file = QFile(CachePath());
	if (!file.open(QIODevice::ReadOnly)) {
		return;
	}
	const auto document = QJsonDocument::fromJson(file.readAll());
	if (!document.isObject()) {
		return;
	}
	const auto object = document.object();
	const auto body = object.value(u"body"_q).toString().toUtf8();
	auto holders = std::map<HolderKey, Badge>();
	auto tickets = std::map<HolderKey, Ticket>();
	if (!Parse(body, holders, tickets)) {
		return;
	}
	auto &registry = Get();
	registry.holders = std::move(holders);
	registry.tickets = std::move(tickets);
	registry.known.clear();
	for (const auto &[key, badge] : registry.holders) {
		if (std::find(registry.known.begin(), registry.known.end(), key.id)
			== registry.known.end()) {
			registry.known.push_back(key.id);
		}
	}
	registry.body = body;
	registry.etag = object.value(u"etag"_q).toString();
	RebuildDetails();
}

void ConfigureProxy(QNetworkAccessManager &network) {
	const auto &proxy = Core::App().settings().proxy();
	if (!proxy.isEnabled()) {
		network.setProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
		return;
	}
	const auto selected = proxy.selected();
	if (selected.type == MTP::ProxyData::Type::Socks5
		|| selected.type == MTP::ProxyData::Type::Http) {
		network.setProxy(MTP::ToNetworkProxy(MTP::ToDirectIpProxy(selected)));
		return;
	}
	network.setProxy(QNetworkProxy(QNetworkProxy::DefaultProxy));
}

void Fetch() {
	auto &registry = Get();
	if (registry.fetching || !Config::DeveloperBadges.current()) {
		return;
	}
	if (!registry.network) {
		registry.network = std::make_unique<QNetworkAccessManager>();
	}
	ConfigureProxy(*registry.network);
	auto request = QNetworkRequest(QUrl(QString::fromUtf8(kEndpoint)));
	request.setRawHeader("Accept", "application/json");
	request.setTransferTimeout(10'000);
	if (!registry.etag.isEmpty()) {
		request.setRawHeader("If-None-Match", registry.etag.toUtf8());
	}
	registry.fetching = true;
	const auto reply = registry.network->get(request);
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		crl::on_main(reply, [=] {
			auto &registry = Get();
			registry.fetching = false;
			const auto guard = gsl::finally([=] { reply->deleteLater(); });
			if (reply->error() != QNetworkReply::NoError) {
				return;
			}
			const auto status = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute).toInt();
			if (status == 304 || status != 200) {
				return;
			}
			const auto body = reply->readAll();
			auto holders = std::map<HolderKey, Badge>();
			auto tickets = std::map<HolderKey, Ticket>();
			if (!Parse(body, holders, tickets)) {
				return;
			}
			const auto etag = QString::fromUtf8(reply->rawHeader("ETag"));
			Publish(std::move(holders), std::move(tickets), body, etag);
			SaveCache();
		});
	});
}

void Ensure() {
	auto &registry = Get();
	if (registry.loaded) {
		return;
	}
	registry.loaded = true;
	LoadCache();
}

[[nodiscard]] const Badge *Find(not_null<const PeerData*> peer) {
	if (!Config::DeveloperBadges.current()) {
		return nullptr;
	}
	Ensure();
	const auto &holders = Get().holders;
	const auto i = Lookup(holders, peer);
	return (i == holders.end()) ? nullptr : &i->second;
}

[[nodiscard]] bool HasStock(not_null<const PeerData*> peer) {
	if (const auto user = peer->asUser()) {
		return user->botVerifyDetails() != nullptr;
	} else if (const auto channel = peer->asChannel()) {
		return channel->botVerifyDetails() != nullptr;
	}
	return false;
}

} // namespace

void Start(not_null<Main::Session*> session) {
	Ensure();
	RefreshPeers();
	if (Config::DeveloperBadges.current()) {
		Fetch();
	}
	Config::DeveloperBadges.changes() | rpl::on_next([] {
		if (Config::DeveloperBadges.current()) {
			Fetch();
		}
		RefreshPeers();
	}, session->lifetime());
}

Ui::BotVerifyDetails *Details(not_null<const PeerData*> peer) {
	if (!Find(peer) || HasStock(peer)) {
		return nullptr;
	}
	const auto &details = Get().details;
	const auto i = Lookup(details, peer);
	return (i == details.end()) ? nullptr : i->second.get();
}

bool IsLocal(not_null<const PeerData*> peer) {
	return Details(peer) != nullptr;
}

QString Title(not_null<const PeerData*> peer) {
	const auto badge = Find(peer);
	return badge ? Pick(badge->titles) : QString();
}

QString Description(not_null<const PeerData*> peer) {
	const auto badge = Find(peer);
	return badge ? Pick(badge->descriptions) : QString();
}

void Show(not_null<PeerData*> peer) {
	Ensure();
	auto title = Title(peer);
	auto description = Description(peer);
	if (title.isEmpty()) {
		title = tr::lng_entiny_developer_badge(tr::now);
	}
	if (description.isEmpty()) {
		description = tr::lng_entiny_developer_badge_info(tr::now);
	}
	const auto window = peer->session().tryResolveWindow(peer);
	if (!window) {
		Ui::Toast::Show({
			.title = title,
			.text = { description },
		});
		return;
	}
	const auto i = Lookup(Get().tickets, peer);
	const auto ticket = (i == Get().tickets.end())
		? std::optional<Ticket>()
		: i->second;
	window->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(rpl::single(title));
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			peer->name(),
			st::boxLabel));
		if (!description.isEmpty() && description != title) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				description,
				st::boxLabel));
		}
		if (ticket) {
			box->addRow(object_ptr<Ui::FlatLabel>(
				box,
				tr::lng_entiny_supporter_number(tr::now)
					+ u" № "_q
					+ QString::number(ticket->number).rightJustified(4, u'0'),
				st::boxLabel));
			if (ticket->since > 0) {
				const auto date = QLocale().toString(
					QDateTime::fromSecsSinceEpoch(ticket->since).date(),
					u"MMMM yyyy"_q);
				box->addRow(object_ptr<Ui::FlatLabel>(
					box,
					tr::lng_entiny_supporter_since(tr::now) + u" "_q + date,
					st::boxLabel));
			}
		}
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_supporter_card_note(tr::now),
			st::boxLabel));
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

} // namespace Entiny::Badges
