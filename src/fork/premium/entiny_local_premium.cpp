#include "entiny/premium/entiny_local_premium.h"

#include "base/unixtime.h"
#include "data/data_changes.h"
#include "data/data_document.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "data/data_peer_values.h"
#include "data/data_user.h"
#include "data/stickers/data_custom_emoji.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault.h"
#include "entiny/vault/entiny_vault_file.h"
#include "main/main_session.h"
#include "ui/emoji_config.h"
#include "apiwrap.h"

#include <QtCore/QIODevice>

namespace Entiny::LocalPremium {
namespace {

const auto kFolderTags = u"local_premium_folder_tags"_q;
const auto kEmojiStatus = u"local_premium_emoji_status"_q;
const auto kEmojiLink = u"tg://emoji?id="_q;
const auto kColors = u"local_premium_colors"_q;
constexpr auto kUnsetColor = uint8(0xFF);

struct Colors {
	bool hasName = false;
	bool hasProfile = false;
	uint8 nameIndex = kUnsetColor;
	uint8 profileIndex = kUnsetColor;
	DocumentId nameEmoji = 0;
	DocumentId profileEmoji = 0;
};

Colors LoadColors(not_null<Main::Session*> session) {
	auto result = Colors();
	const auto bytes = Vault::Read(session->local(), kColors);
	if (bytes.isEmpty()) {
		return result;
	}
	auto stream = QDataStream(bytes);
	auto schema = quint32();
	stream >> schema
		>> result.hasName
		>> result.hasProfile
		>> result.nameIndex
		>> result.profileIndex
		>> result.nameEmoji
		>> result.profileEmoji;
	if (schema != 1 || stream.status() != QDataStream::Ok) {
		return {};
	}
	return result;
}

void SaveColors(not_null<Main::Session*> session, const Colors &colors) {
	if (!colors.hasName && !colors.hasProfile) {
		Vault::Remove(session->local(), kColors);
		return;
	}
	auto bytes = QByteArray();
	auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
	stream << quint32(1)
		<< colors.hasName
		<< colors.hasProfile
		<< colors.nameIndex
		<< colors.profileIndex
		<< colors.nameEmoji
		<< colors.profileEmoji;
	Vault::Write(session->local(), kColors, bytes);
}

bool ApplyColors(not_null<PeerData*> peer, bool profile) {
	if (!peer->isSelf() || !Config::LocalPremium.current()) {
		return false;
	}
	const auto colors = LoadColors(&peer->session());
	if (profile) {
		if (!colors.hasProfile) {
			return false;
		}
		if (colors.profileIndex == kUnsetColor) {
			peer->clearColorProfileIndex();
		} else {
			peer->changeColorProfileIndex(colors.profileIndex);
		}
		peer->changeProfileBackgroundEmojiId(colors.profileEmoji);
	} else {
		if (!colors.hasName) {
			return false;
		}
		if (colors.nameIndex == kUnsetColor) {
			peer->clearColorIndex();
		} else {
			peer->changeColorIndex(colors.nameIndex);
		}
		peer->changeBackgroundEmojiId(colors.nameEmoji);
	}
	return true;
}

void NotifyStatus(not_null<Main::Session*> session) {
	session->changes().peerUpdated(
		session->user(),
		Data::PeerUpdate::Flag::EmojiStatus);
}

struct EmojiStatus {
	explicit EmojiStatus(not_null<Main::Session*> session)
	: timer([this, session] {
		if (until > base::unixtime::now()) {
			scheduleExpiry();
		} else {
			NotifyStatus(session);
		}
	}) {
		const auto bytes = Vault::Read(session->local(), kEmojiStatus);
		if (!bytes.isEmpty()) {
			auto stream = QDataStream(bytes);
			quint64 doc = 0;
			qint32 expires = 0;
			stream >> doc >> expires;
			if (stream.status() == QDataStream::Ok) {
				id = doc;
				until = expires;
				scheduleExpiry();
			}
		}
	}

	void save() {
	}

	void scheduleExpiry() {
		const auto left = crl::time(until) - base::unixtime::now();
		if (until && left > 0) {
			timer.callOnce(std::min(left, crl::time(6 * 60 * 60)) * 1000);
		} else {
			timer.cancel();
		}
	}

	std::optional<DocumentId> id;
	TimeId until = 0;
	base::Timer timer;
};

struct FolderTags {
	explicit FolderTags(not_null<Main::Session*> session) {
		const auto bytes = Vault::Read(session->local(), kFolderTags);
		if (bytes == "1" || bytes == "0") {
			enabled = (bytes == "1");
		}
	}

	void save() {
	}

	std::optional<bool> enabled;
};

}

EmojiStatusId EffectiveEmojiStatus(
		not_null<Main::Session*> session,
		EmojiStatusId cloud) {
	if (!Config::LocalPremium.current()) {
		return cloud;
	}
	const auto &status = Vault::ForSession<EmojiStatus>(session);
	if (!status.id) {
		return cloud;
	}
	const auto expired = status.until && status.until <= base::unixtime::now();
	return { .documentId = expired ? DocumentId() : *status.id };
}

void SetEmojiStatus(
		not_null<Main::Session*> session,
		DocumentId id,
		TimeId until) {
	auto &status = Vault::ForSession<EmojiStatus>(session);
	status.id = id;
	status.until = id ? until : 0;
	status.scheduleExpiry();
	auto bytes = QByteArray();
	auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
	stream << quint64(id) << qint32(status.until);
	Vault::Write(session->local(), kEmojiStatus, bytes);
	NotifyStatus(session);
}

bool CanUseFolderTags(not_null<Main::Session*> session) {
	return session->premium() || Config::LocalPremium.current();
}

rpl::producer<bool> CanUseFolderTagsValue(not_null<Main::Session*> session) {
	return rpl::combine(
		Data::AmPremiumValue(session),
		Config::LocalPremium.value(),
		[](bool premium, bool local) { return premium || local; });
}

bool FolderTagsEnabled(not_null<Main::Session*> session, bool cloud) {
	return Config::LocalPremium.current()
		? Vault::ForSession<FolderTags>(session).enabled.value_or(cloud)
		: cloud;
}

bool CanSendLocalEmoji(not_null<PeerData*> peer) {
	return Config::LocalCustomEmoji.current()
		&& (Config::LocalPremium.current() || !peer->session().premium())
		&& !peer->isSelf();
}

void EncodeLocalEmoji(
		not_null<PeerData*> peer,
		MTPVector<MTPMessageEntity> &entities) {
	if (!CanSendLocalEmoji(peer)) {
		return;
	}
	for (auto &entity : entities.v) {
		const auto link = entity.match([&](const MTPDmessageEntityCustomEmoji &data) {
			const auto id = DocumentId(data.vdocument_id().v);
			const auto document = peer->owner().document(id);
			if ((document->sticker() && !document->isPremiumEmoji())
				|| Data::AllowEmojiWithoutPremium(peer, document)) {
				return std::optional<MTPMessageEntity>();
			}
			return std::make_optional<MTPMessageEntity>(MTP_messageEntityTextUrl(
				data.voffset(),
				data.vlength(),
				MTP_string(kEmojiLink + QString::number(qint64(id)))));
		}, [](const auto &) {
			return std::optional<MTPMessageEntity>();
		});
		if (link) {
			entity = *link;
		}
	}
}

TextWithEntities DecodeLocalEmoji(TextWithEntities text) {
	for (auto &entity : text.entities) {
		if (entity.type() != EntityType::CustomUrl
			|| !entity.data().startsWith(kEmojiLink)
			|| entity.offset() < 0
			|| entity.length() <= 0
			|| entity.length() > text.text.size() - entity.offset()) {
			continue;
		}
		auto ok = false;
		const auto id = QStringView(entity.data())
			.sliced(kEmojiLink.size()).toLongLong(&ok);
		auto length = 0;
		const auto emoji = QStringView(text.text).mid(
			entity.offset(),
			entity.length());
		if (ok && id && Ui::Emoji::Find(emoji, &length)
			&& length == entity.length()) {
			entity = EntityInText(
				EntityType::CustomEmoji,
				entity.offset(),
				length,
				Data::SerializeCustomEmojiId(DocumentId(id)));
		}
	}
	return text;
}

void SetFolderTags(
		not_null<Main::Session*> session,
		std::optional<bool> value) {
	auto &state = Vault::ForSession<FolderTags>(session);
	if (state.enabled == value) {
		return;
	}
	state.enabled = value;
	if (value) {
		Vault::Write(session->local(), kFolderTags, *value ? "1" : "0");
	} else {
		Vault::Remove(session->local(), kFolderTags);
	}
}

bool AllowsLocalColors(not_null<Main::Session*> session) {
	return Config::LocalPremium.current() && !session->premium();
}

bool KeepLocalColors(not_null<PeerData*> peer, bool profile) {
	return ApplyColors(peer, profile);
}

bool StoreLocalColors(
		not_null<PeerData*> peer,
		uint8 colorIndex,
		DocumentId backgroundEmojiId,
		bool profile) {
	if (!peer->isSelf() || !AllowsLocalColors(&peer->session())) {
		return false;
	}
	auto colors = LoadColors(&peer->session());
	if (profile) {
		colors.hasProfile = true;
		colors.profileIndex = colorIndex;
		colors.profileEmoji = backgroundEmojiId;
	} else {
		colors.hasName = true;
		colors.nameIndex = colorIndex;
		colors.nameEmoji = backgroundEmojiId;
	}
	SaveColors(&peer->session(), colors);
	ApplyColors(peer, profile);
	peer->session().changes().peerUpdated(
		peer,
		profile
			? Data::PeerUpdate::Flag::ColorProfile
			: Data::PeerUpdate::Flag::Color);
	return true;
}

void Start(not_null<Main::Session*> session) {
	const auto apply = [=] {
		if (const auto user = session->user()) {
			ApplyColors(user, false);
			ApplyColors(user, true);
			session->changes().peerUpdated(
				user,
				Data::PeerUpdate::Flag::Color
					| Data::PeerUpdate::Flag::ColorProfile);
		}
	};
	apply();
	Config::LocalPremium.changes() | rpl::on_next([=] {
		if (Config::LocalPremium.current()) {
			apply();
		} else if (const auto user = session->user()) {
			session->api().requestFullPeer(user);
		}
	}, session->lifetime());
}

}
