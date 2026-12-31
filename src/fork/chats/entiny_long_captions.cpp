#include "entiny/chats/entiny_long_captions.h"

#include "api/api_common.h"
#include "apiwrap.h"
#include "data/data_chat_participant_status.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_premium_limits.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/ghost/entiny_ghost.h"
#include "history/history.h"
#include "history/history_item.h"
#include "main/main_session.h"
#include "ui/text/text_entity.h"

#include <rpl/rpl.h>

#include <map>

namespace Entiny::LongCaptions {
namespace {

struct Part {
	TextWithEntities text;
};

struct Plan {
	std::vector<Part> replies;
	std::optional<bool> silent;
};

[[nodiscard]] bool Atomic(EntityType type) {
	switch (type) {
	case EntityType::Bold:
	case EntityType::Semibold:
	case EntityType::Italic:
	case EntityType::Underline:
	case EntityType::StrikeOut:
	case EntityType::Spoiler:
	case EntityType::Code:
	case EntityType::Pre:
	case EntityType::Blockquote:
	case EntityType::CustomUrl:
	case EntityType::Subscript:
	case EntityType::Superscript:
		return false;
	default:
		return true;
	}
}

[[nodiscard]] bool Allowed(
		not_null<History*> history,
		const Api::SendOptions &options) {
	if (!Config::SmartLongCaptions.current()
		|| options.scheduled
		|| options.ttlSeconds
		|| options.price
		|| history->peer->starsPerMessageChecked() > 0
		|| !Data::CanSendTexts(history->peer)
		|| Ghost::WouldSchedule(history->peer)) {
		return false;
	}
	return true;
}

[[nodiscard]] bool Safe(const QString &text, int at) {
	if (at <= 0 || at >= text.size()) {
		return true;
	}
	if (text.at(at).isLowSurrogate() || text.at(at - 1).isHighSurrogate()) {
		return false;
	}
	const auto next = (text.at(at).isHighSurrogate()
			&& at + 1 < text.size()
			&& text.at(at + 1).isLowSurrogate())
		? QChar::surrogateToUcs4(text.at(at), text.at(at + 1))
		: char32_t(text.at(at).unicode());
	const auto previous = text.at(at - 1).unicode();
	return (next != 0x200D)
		&& (previous != 0x200D)
		&& (next != 0xFE0F)
		&& (next < 0x1F3FB || next > 0x1F3FF);
}

[[nodiscard]] std::vector<int> Ends(
		const QString &text,
		int captionLimit,
		int messageLimit,
		const EntitiesInText &entities) {
	auto result = std::vector<int>();
	auto start = 0;
	while (start < text.size()) {
		const auto limit = result.empty() ? captionLimit : messageLimit;
		if (text.size() - start <= limit) {
			result.push_back(text.size());
			break;
		}
		auto hard = start + limit;
		if (hard < text.size() && text.at(hard).isLowSurrogate()) {
			--hard;
		}
		auto end = hard;
		while (end > start && !Safe(text, end)) {
			--end;
		}
		if (end == start) {
			end = hard;
		}
		for (const auto &entity : entities) {
			const auto from = entity.offset();
			const auto till = entity.offset() + entity.length();
			if (Atomic(entity.type())
				&& start < from
				&& from < end
				&& end < till
				&& Safe(text, from)) {
				end = from;
			}
		}
		auto word = -1;
		for (auto i = end; i > start + (end - start) / 2; --i) {
			if (!text.at(i - 1).isSpace() || !Safe(text, i)) {
				continue;
			}
			auto inside = false;
			for (const auto &entity : entities) {
				if (Atomic(entity.type())
					&& entity.offset() < i
					&& i < entity.offset() + entity.length()) {
					inside = true;
					break;
				}
			}
			if (inside) {
				continue;
			}
			if (text.at(i - 1) == QChar('\n')) {
				word = i;
				break;
			} else if (word < 0) {
				word = i;
			}
		}
		if (word > start) {
			end = word;
		}
		result.push_back(end);
		start = end;
	}
	return result;
}

[[nodiscard]] TextWithEntities Slice(
		const TextWithEntities &source,
		int start,
		int end) {
	auto result = TextWithEntities{ source.text.mid(start, end - start) };
	for (const auto &entity : source.entities) {
		const auto left = std::max(start, entity.offset());
		const auto right = std::min(end, entity.offset() + entity.length());
		if (left >= right) {
			continue;
		} else if (Atomic(entity.type())
			&& (right - left) != entity.length()) {
			continue;
		}
		result.entities.push_back(EntityInText(
			entity.type(),
			left - start,
			right - left,
			entity.data()));
	}
	return result;
}

[[nodiscard]] auto &Pending() {
	static auto result = std::map<Main::Session*, std::map<FullMsgId, Plan>>();
	return result;
}

}

int EditorLimit(
		not_null<Main::Session*> session,
		PeerData *peer,
		bool restricted,
		int stock) {
	if (restricted
		|| !Config::SmartLongCaptions.current()
		|| (peer && !Data::CanSendTexts(peer))
		|| (peer && peer->starsPerMessageChecked() > 0)
		|| (peer && Ghost::WouldSchedule(peer))) {
		return stock;
	}
	return std::max(stock, kMax);
}

int ValidateLimit(
		not_null<Main::Session*> session,
		PeerData *peer,
		bool restricted,
		int stock) {
	return EditorLimit(session, peer, restricted, stock);
}

void Split(
		not_null<History*> history,
		const Api::SendAction &action,
		FullMsgId localId,
		TextWithEntities &caption) {
	const auto stock = Data::PremiumLimits(
		&history->session()).captionLengthCurrent();
	if (caption.text.size() <= stock || !Allowed(history, action.options)) {
		return;
	} else if (caption.text.size() > kMax) {
		return;
	}
	const auto messageLimit = Data::PremiumLimits(
		&history->session()).messageLengthCurrent();
	const auto ends = Ends(
		caption.text,
		stock,
		messageLimit,
		caption.entities);
	if (ends.size() < 2) {
		return;
	}
	auto plan = Plan();
	plan.silent = action.options.silent;
	auto start = ends.front();
	for (auto i = 1; i != int(ends.size()); ++i) {
		auto part = Slice(caption, start, ends[i]);
		if (!part.text.trimmed().isEmpty()) {
			plan.replies.push_back({ std::move(part) });
		}
		start = ends[i];
	}
	caption = Slice(caption, 0, ends.front());
	if (!plan.replies.empty()) {
		const auto session = &history->session();
		const auto [i, added] = Pending().try_emplace(session);
		if (added) {
			session->lifetime().add([=] { Pending().erase(session); });
			session->data().itemRemoved(
			) | rpl::on_next([=](not_null<const HistoryItem*> item) {
				if (const auto j = Pending().find(session); j != Pending().end()) {
					j->second.erase(item->fullId());
				}
			}, session->lifetime());
		}
		i->second[localId] = std::move(plan);
	}
}

void Delivered(FullMsgId localId, not_null<HistoryItem*> item) {
	if (!IsServerMsgId(item->id)) {
		return;
	}
	const auto queue = Pending().find(&item->history()->session());
	if (queue == Pending().end()) {
		return;
	}
	auto &pending = queue->second;
	const auto i = pending.find(localId);
	if (i == pending.end()) {
		return;
	}
	auto plan = std::move(i->second);
	pending.erase(i);
	if (!Allowed(item->history(), {})) {
		return;
	}
	const auto history = item->history();
	for (const auto &part : plan.replies) {
		auto message = Api::MessageToSend(Api::SendAction(history));
		message.action.replyTo.messageId = item->fullId();
		message.action.replyTo.topicRootId = item->topicRootId();
		message.action.options.silent = plan.silent;
		message.action.clearDraft = false;
		message.textWithTags = {
			part.text.text,
			TextUtilities::ConvertEntitiesToTextTags(part.text.entities),
		};
		history->session().api().sendMessage(std::move(message));
	}
}

}
