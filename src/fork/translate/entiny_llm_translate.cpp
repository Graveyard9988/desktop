#include "entiny/translate/entiny_llm_translate.h"

#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/restrictions/entiny_restrictions.h"
#include "entiny/translate/entiny_ai_client.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "translate_provider.h"
#include "window/window_session_controller.h"

#include "base/weak_ptr.h"

#include <QtCore/QJsonArray>
#include <QtCore/QJsonObject>
#include <QtCore/QLocale>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>

#include <algorithm>
#include <optional>
#include <vector>

namespace Entiny::LlmTranslate {
namespace {

constexpr auto kContextLimit = 8;
constexpr auto kTemperature = 0.3;
constexpr auto kMaxProtected = 64;
const auto kOpen = u"<inue"_q;
const auto kClose = u"</inue"_q;
const auto kVault = u"<inux"_q;
const auto kSystemPrompt = u"You are a translation engine. Translate the user's text into the requested language.\n"
	"\n"
	"Rules:\n"
	"1. Output ONLY the translation. No explanations, no notes, no quotes.\n"
	"2. Preserve markup tags such as <inue0>, <inue1> and their closing tags exactly as they appear.\n"
	"3. Tags like <inux0> stand for a url, @mention or hashtag. Reproduce them exactly, never translate or reword them, and keep each one exactly once.\n"
	"4. Preserve markdown formatting (bold, italic, strikethrough, inline code, code blocks, headings, lists, links) exactly as in the source.\n"
	"5. Preserve line breaks and code blocks."_q;

struct Marked {
	QString text;
	EntitiesInText kept;
	QStringList vault;
};

[[nodiscard]] QJsonObject Message(const QString &role, const QString &content) {
	return {
		{ u"role"_q, role },
		{ u"content"_q, content },
	};
}

[[nodiscard]] QString LanguageName(LanguageId id) {
	const auto locale = id.locale();
	if (locale.language() == QLocale::English
		&& (locale.country() == QLocale::UnitedStates
			|| locale.country() == QLocale::AnyCountry)) {
		return u"English"_q;
	}
	const auto name = locale.nativeLanguageName();
	return name.isEmpty()
		? id.twoLetterCode()
		: (name.left(1).toUpper() + name.mid(1));
}

[[nodiscard]] bool Allowed(
		not_null<Main::Session*> session,
		const Ui::TranslateProviderRequest &request) {
	const auto peer = session->data().peerLoaded(PeerId(request.peerId));
	if (!peer || !peer->allowsForwarding()) {
		return false;
	}
	if (!request.msgId) {
		return true;
	}
	const auto item = session->data().message(peer, MsgId(request.msgId));
	return item && !Restrictions::IsCopyRestricted(item);
}

void CollectPrevious(
		not_null<HistoryItem*> item,
		QStringList &result) {
	const auto push = [&](not_null<HistoryItem*> previous) {
		if (result.size() >= kContextLimit
			|| previous->isService()
			|| !previous->isRegular()) {
			return;
		}
		const auto text = previous->originalText().text.trimmed();
		if (!text.isEmpty()) {
			result.push_back(text);
		}
	};
	if (const auto view = item->mainView()) {
		for (auto previous = view->previousInBlocks()
			; previous && result.size() < kContextLimit
			; previous = previous->previousInBlocks()) {
			push(previous->data());
		}
	} else {
		const auto history = item->history();
		auto found = false;
		for (auto block = int(history->blocks.size()); block > 0;) {
			--block;
			const auto &messages = history->blocks[block]->messages;
			for (auto index = int(messages.size()); index > 0;) {
				--index;
				const auto previous = messages[index]->data();
				if (!found) {
					found = (previous.get() == item.get());
					continue;
				}
				push(previous);
				if (result.size() >= kContextLimit) {
					break;
				}
			}
		}
	}
	std::reverse(result.begin(), result.end());
}

[[nodiscard]] QStringList ConversationContext(
		not_null<Main::Session*> session,
		const Ui::TranslateProviderRequest &request) {
	if (!request.msgId) {
		return {};
	}
	const auto item = session->data().message(
		PeerId(request.peerId),
		MsgId(request.msgId));
	if (!item) {
		return {};
	}
	auto result = QStringList();
	CollectPrevious(not_null<HistoryItem*>(item), result);
	return result;
}

[[nodiscard]] Marked MarkEntities(const TextWithEntities &text) {
	auto result = Marked{ .text = text.text };
	if (text.text.isEmpty() || text.entities.isEmpty()) {
		return result;
	}
	auto sorted = text.entities;
	std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) {
		return (a.offset() != b.offset())
			? (a.offset() < b.offset())
			: (a.length() > b.length());
	});
	auto kept = EntitiesInText();
	auto ends = std::vector<int>();
	for (const auto &entity : sorted) {
		if (!entity.validForText(int(text.text.size()))) {
			continue;
		}
		while (!ends.empty() && ends.back() <= entity.offset()) {
			ends.pop_back();
		}
		const auto end = entity.offset() + entity.length();
		if (!ends.empty() && end > ends.back()) {
			continue;
		}
		kept.push_back(entity);
		ends.push_back(end);
	}
	if (kept.isEmpty()) {
		return result;
	}
	struct Event {
		int at = 0;
		int close = 0;
		int index = 0;
	};
	auto events = std::vector<Event>();
	events.reserve(kept.size() * 2);
	for (auto i = 0; i != kept.size(); ++i) {
		events.push_back({ kept[i].offset(), 0, i });
		events.push_back({ kept[i].offset() + kept[i].length(), 1, i });
	}
	std::sort(events.begin(), events.end(), [](const Event &a, const Event &b) {
		if (a.at != b.at) {
			return a.at < b.at;
		} else if (a.close != b.close) {
			return a.close > b.close;
		}
		return a.close ? (a.index > b.index) : (a.index < b.index);
	});
	auto marked = QString();
	marked.reserve(text.text.size() + events.size() * 12);
	auto pos = 0;
	for (const auto &event : events) {
		const auto at = std::clamp(event.at, pos, int(text.text.size()));
		marked += QStringView(text.text).mid(pos, at - pos);
		pos = at;
		marked += (event.close ? kClose : kOpen)
			+ QString::number(event.index)
			+ QChar('>');
	}
	marked += QStringView(text.text).mid(pos);
	result.text = std::move(marked);
	result.kept = std::move(kept);
	return result;
}

void ProtectSpan(
		QString &text,
		QStringList &vault,
		int start,
		int length) {
	if (vault.size() >= kMaxProtected || length <= 0) {
		return;
	}
	vault.push_back(text.mid(start, length));
	text.replace(
		start,
		length,
		kVault + QString::number(vault.size() - 1) + QChar('>'));
}

void ProtectTokens(Marked &marked) {
	static const auto patterns = {
		QRegularExpression(uR"(\b(?:https?|tg|ton)://[^\s<]+)"_q),
		QRegularExpression(uR"(\bwww\.[^\s<]+)"_q),
		QRegularExpression(uR"(\b(?:t|telegram)\.me/[^\s<]+)"_q),
		QRegularExpression(uR"(\b[\w.+-]+@[\w-]+\.[\w.-]*\w)"_q),
		QRegularExpression(uR"((?<![\w@/])@[A-Za-z]\w{2,})"_q),
		QRegularExpression(uR"((?<![\w#])#\w+)"_q),
	};
	for (const auto &pattern : patterns) {
		if (!pattern.isValid()) {
			continue;
		}
		auto offset = 0;
		while (marked.vault.size() < kMaxProtected) {
			const auto match = pattern.match(marked.text, offset);
			if (!match.hasMatch()) {
				break;
			}
			const auto start = int(match.capturedStart());
			const auto length = int(match.capturedLength());
			ProtectSpan(marked.text, marked.vault, start, length);
			offset = start + int(kVault.size()) + QString::number(marked.vault.size() - 1).size() + 1;
		}
	}
}

[[nodiscard]] bool RestoreVault(QString &text, const QStringList &vault) {
	static const auto token = QRegularExpression(uR"(<inux(\d+)>)"_q);
	if (vault.isEmpty()) {
		return !token.match(text).hasMatch();
	}
	auto used = std::vector<bool>(vault.size(), false);
	auto offset = 0;
	while (true) {
		const auto match = token.match(text, offset);
		if (!match.hasMatch()) {
			break;
		}
		const auto index = match.captured(1).toInt();
		if (index < 0 || index >= vault.size() || used[index]) {
			return false;
		}
		used[index] = true;
		const auto start = int(match.capturedStart());
		const auto length = int(match.capturedLength());
		text.replace(start, length, vault[index]);
		offset = start + vault[index].size();
	}
	return std::ranges::all_of(used, [](bool value) { return value; });
}

[[nodiscard]] std::optional<TextWithEntities> Unmark(
		const QString &marked,
		const EntitiesInText &kept) {
	if (kept.isEmpty()) {
		return TextWithEntities{ marked };
	}
	if (!marked.contains(kOpen)) {
		return std::nullopt;
	}
	auto text = QString();
	auto entities = EntitiesInText();
	auto stack = std::vector<int>();
	auto starts = std::vector<int>();
	auto i = 0;
	const auto n = int(marked.size());
	while (i < n) {
		const auto openAt = marked.indexOf(kOpen, i);
		const auto closeAt = marked.indexOf(kClose, i);
		if (openAt < 0 && closeAt < 0) {
			text += QStringView(marked).mid(i);
			break;
		}
		const auto isClose = (closeAt >= 0) && (openAt < 0 || closeAt < openAt);
		const auto next = isClose ? closeAt : openAt;
		text += QStringView(marked).mid(i, next - i);
		auto j = next + (isClose ? kClose.size() : kOpen.size());
		if (j >= n || !marked[j].isDigit()) {
			return std::nullopt;
		}
		const auto idxStart = j;
		while (j < n && marked[j].isDigit()) {
			++j;
		}
		if (j >= n || marked[j] != QChar('>')) {
			return std::nullopt;
		}
		const auto idx = marked.mid(idxStart, j - idxStart).toInt();
		if (idx < 0 || idx >= kept.size()) {
			return std::nullopt;
		}
		if (!isClose) {
			stack.push_back(idx);
			starts.push_back(int(text.size()));
			i = j + 1;
			continue;
		}
		auto match = -1;
		for (auto k = int(stack.size()); k > 0;) {
			--k;
			if (stack[k] == idx) {
				match = k;
				break;
			}
		}
		if (match < 0) {
			return std::nullopt;
		}
		const auto start = starts[match];
		starts.erase(starts.begin() + match);
		stack.erase(stack.begin() + match);
		const auto length = int(text.size()) - start;
		if (length > 0) {
			const auto &original = kept[idx];
			entities.push_back(EntityInText(
				original.type(),
				start,
				length,
				original.data()));
		}
		i = j + 1;
	}
	if (!stack.empty()) {
		return std::nullopt;
	}
	std::sort(entities.begin(), entities.end(), [](const auto &a, const auto &b) {
		return (a.offset() != b.offset())
			? (a.offset() < b.offset())
			: (a.length() > b.length());
	});
	return TextWithEntities{ std::move(text), std::move(entities) };
}

void ShowFailed(not_null<Main::Session*> session) {
	if (const auto window = session->tryResolveWindow()) {
		window->showToast(tr::lng_entiny_llm_translate_failed(tr::now));
	}
}

class Provider final
	: public Ui::TranslateProvider
	, public base::has_weak_ptr {
public:
	Provider(
		not_null<Main::Session*> session,
		std::unique_ptr<Ui::TranslateProvider> inner)
	: _session(session)
	, _inner(std::move(inner)) {
	}

	[[nodiscard]] bool supportsMessageId() const override {
		return _inner->supportsMessageId();
	}

	void request(
			Ui::TranslateProviderRequest request,
			LanguageId to,
			Fn<void(Ui::TranslateProviderResult)> done) override {
		if (!Active(_session) || !Allowed(_session, request)) {
			_inner->request(std::move(request), to, std::move(done));
			return;
		}
		if (request.text.text.isEmpty() && request.msgId) {
			if (const auto item = _session->data().message(
					PeerId(request.peerId),
					MsgId(request.msgId))) {
				request.text = item->originalText();
			}
		}
		if (request.text.text.trimmed().isEmpty()) {
			_inner->request(std::move(request), to, std::move(done));
			return;
		}
		const auto profile = AiClient::ProfileFor(
			_session,
			AiClient::Task::Translate);
		if (!profile
			|| !AiClient::EndpointAllowed(
				AiClient::CompletionsUrl(profile->endpoint))) {
			_inner->request(std::move(request), to, std::move(done));
			return;
		}
		auto marked = MarkEntities(request.text);
		ProtectTokens(marked);
		auto system = kSystemPrompt;
		const auto style = Config::TranslationStyle();
		const auto prompt = Config::TranslationLlmPrompt();
		if (style == 0) {
			if (!prompt.isEmpty()) {
				system = prompt;
			}
		} else if (style == 1) {
			system += u"\nUse natural, idiomatic language."_q;
		} else if (style == 2) {
			system += u"\nTranslate literally, preserving the original sentence structure."_q;
		} else if (style == 3) {
			system += u"\nUse formal business language."_q;
		} else if (style == 4) {
			system += u"\nUse conversational language and preserve slang."_q;
		} else if (style == 5) {
			system += u"\nUse technical terminology and leave code intact."_q;
		} else if (style == 6) {
			system += u"\n"_q + prompt;
		}
		auto messages = QJsonArray();
		messages.push_back(Message(u"system"_q, system));
		const auto context = ConversationContext(_session, request);
		if (!context.isEmpty()) {
			auto lines = QStringList();
			lines.reserve(context.size());
			for (const auto &line : context) {
				lines.push_back(u"- "_q + line);
			}
			messages.push_back(Message(
				u"user"_q,
				u"Earlier messages in this conversation, for context only. "
				"Do not translate, quote or mention them:\n"_q
					+ lines.join(QChar('\n'))));
			messages.push_back(Message(
				u"assistant"_q,
				u"Understood. I will output only the translation of the next message."_q));
		}
		messages.push_back(Message(
			u"user"_q,
			u"Translate to "_q + LanguageName(to) + u":\n"_q + marked.text));
		const Fn<void()> failAndFallback = crl::guard(this, [=]() mutable {
			_inner->request(
				std::move(request),
				to,
				crl::guard(this, [=](Ui::TranslateProviderResult result) {
					if (!result.text || result.text->text.trimmed().isEmpty()) {
						ShowFailed(_session);
					}
					done(std::move(result));
				}));
		});
		AiClient::Chat(
			_session,
			*profile,
			messages,
			kTemperature,
			crl::guard(this, [=](QString translated) mutable {
				translated = translated.trimmed();
				if (translated.isEmpty()
					|| !RestoreVault(translated, marked.vault)) {
					failAndFallback();
					return;
				}
				auto restored = Unmark(translated, marked.kept);
				if (!restored) {
					failAndFallback();
					return;
				}
				done({ .text = std::move(restored) });
			}),
			crl::guard(this, [=](QString) {
				failAndFallback();
			}));
	}

	void requestBatch(
			std::vector<Ui::TranslateProviderRequest> requests,
			const LanguageId &to,
			Fn<void(int, Ui::TranslateProviderResult)> doneOne,
			Fn<void()> doneAll) override {
		if (!Active(_session)) {
			_inner->requestBatch(
				std::move(requests),
				to,
				std::move(doneOne),
				std::move(doneAll));
			return;
		}
		Ui::TranslateProvider::requestBatch(
			std::move(requests),
			to,
			std::move(doneOne),
			std::move(doneAll));
	}

private:
	const not_null<Main::Session*> _session;
	const std::unique_ptr<Ui::TranslateProvider> _inner;

};

} // namespace

bool Active(not_null<Main::Session*> session) {
	if (!Config::LlmTranslate.current() || !Config::ExternalHttpAllowed()) {
		return false;
	}
	const auto profile = AiClient::ProfileFor(
		session,
		AiClient::Task::Translate);
	return profile
		&& AiClient::EndpointAllowed(
			AiClient::CompletionsUrl(profile->endpoint));
}

std::unique_ptr<Ui::TranslateProvider> Wrap(
		not_null<Main::Session*> session,
		std::unique_ptr<Ui::TranslateProvider> inner) {
	return std::make_unique<Provider>(session, std::move(inner));
}

} // namespace Entiny::LlmTranslate
