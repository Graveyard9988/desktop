#include "entiny/search/entiny_open_by_id.h"

#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "main/main_session.h"

#include <QtCore/QRegularExpression>

namespace Entiny::OpenById {
namespace {

constexpr auto kBotApiChannelShift = BareId(1000000000000ULL);

} // namespace

std::vector<not_null<PeerData*>> Find(
		not_null<::Main::Session*> session,
		const QString &query) {
	auto result = std::vector<not_null<PeerData*>>();
	if (!::Entiny::Config::OpenById.current()) {
		return result;
	}
	const auto trimmed = query.trimmed();
	const auto negative = trimmed.startsWith('-');
	auto ok = false;
	const auto value = BareId(trimmed.mid(negative ? 1 : 0).toULongLong(&ok));
	if (!ok || !value || value > PeerId::kChatTypeMask) {
		return result;
	}
	const auto add = [&](PeerId id) {
		if (const auto peer = session->data().peerLoaded(id)) {
			result.push_back(peer);
		}
	};
	if (!negative) {
		if (const auto user = Resolve(session, UserId(value))) {
			result.push_back(user);
		}
		add(peerFromChannel(ChannelId(value)));
		add(peerFromChat(ChatId(value)));
	} else if (value > kBotApiChannelShift) {
		add(peerFromChannel(ChannelId(value - kBotApiChannelShift)));
	} else {
		add(peerFromChat(ChatId(value)));
	}
	return result;
}

UserData *FromMessageNumber(
		not_null<Main::Session*> session,
		const QString &text) {
	if (!Config::OpenById.current()) {
		return nullptr;
	}
	static const auto pattern = QRegularExpression(
		uR"(^(?:id[:= ]?|tg://user\?id=)?([0-9]{5,15})$)"_q,
		QRegularExpression::CaseInsensitiveOption);
	const auto match = pattern.match(text.trimmed());
	const auto value = match.capturedView(1).toULongLong();
	return (value >= 1000 && value <= 999999999999ULL)
		? Resolve(session, UserId(value))
		: nullptr;
}

UserData *Resolve(
		not_null<Main::Session*> session,
		UserId id) {
	if (const auto loaded = session->data().userLoaded(id)) {
		return loaded;
	} else if (!Config::OpenById.current()) {
		return nullptr;
	}
	const auto bare = id.bare;
	if (bare < 1000 || bare > 999999999999ULL) {
		return nullptr;
	}
	const auto name = u"ID: %1"_q.arg(bare);
	return session->data().processUser(MTP_user(
		MTP_flags(
			MTPDuser::Flag::f_first_name
			| MTPDuser::Flag::f_status),
		MTP_long(bare),
		MTPlong(),
		MTP_string(name),
		MTPstring(),
		MTPstring(),
		MTPstring(),
		MTP_userProfilePhotoEmpty(),
		MTP_userStatusEmpty(),
		MTPint(),
		MTPVector<MTPRestrictionReason>(),
		MTPstring(),
		MTPstring(),
		MTPEmojiStatus(),
		MTPVector<MTPUsername>(),
		MTPRecentStory(),
		MTPPeerColor(),
		MTPPeerColor(),
		MTPint(),
		MTPlong(),
		MTPlong(),
		MTPlong()));
}

} // namespace Entiny::OpenById
