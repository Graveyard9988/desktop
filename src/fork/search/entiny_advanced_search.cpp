#include "entiny/search/entiny_advanced_search.h"

#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_peer.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "history/history_item.h"
#include "history/history_item_components.h"
#include "main/main_session.h"

#include <QtCore/QDate>
#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>
#include <QtCore/QTimeZone>

namespace Entiny::AdvancedSearch {
namespace {

struct Parsed {
	QStringList include;
	QStringList phrases;
	QStringList exclude;
	QString fromName;
	PeerId fromId;
	QStringList types;
	QStringList extensions;
	int after = 0;
	int before = 0;
	QRegularExpression regex;
	bool regexMode = false;
	bool caseSensitive = false;
	bool regexError = false;
	bool active = false;
};

[[nodiscard]] Qt::CaseSensitivity Sensitivity(bool sensitive) {
	return sensitive ? Qt::CaseSensitive : Qt::CaseInsensitive;
}

[[nodiscard]] int ParseDay(const QString &value) {
	const auto date = QDate::fromString(value, Qt::ISODate);
	if (!date.isValid()) {
		return 0;
	}
	return int(QDateTime(date, QTime(0, 0), QTimeZone::systemTimeZone())
		.toSecsSinceEpoch());
}

[[nodiscard]] QString TypeOf(const QString &value) {
	const auto key = value.toLower();
	if (key == u"photo"_q || key == u"photos"_q
		|| key == u"image"_q || key == u"images"_q) {
		return u"photo"_q;
	} else if (key == u"video"_q || key == u"videos"_q) {
		return u"video"_q;
	} else if (key == u"voice"_q) {
		return u"voice"_q;
	} else if (key == u"round"_q || key == u"videomessage"_q) {
		return u"round"_q;
	} else if (key == u"file"_q || key == u"files"_q
		|| key == u"doc"_q || key == u"document"_q
		|| key == u"documents"_q) {
		return u"file"_q;
	} else if (key == u"gif"_q || key == u"gifs"_q) {
		return u"gif"_q;
	} else if (key == u"music"_q || key == u"audio"_q) {
		return u"music"_q;
	} else if (key == u"poll"_q || key == u"polls"_q) {
		return u"poll"_q;
	} else if (key == u"link"_q || key == u"links"_q
		|| key == u"url"_q || key == u"urls"_q) {
		return u"link"_q;
	} else if (key == u"sticker"_q || key == u"stickers"_q) {
		return u"sticker"_q;
	} else if (key == u"forward"_q || key == u"forwarded"_q
		|| key == u"fwd"_q) {
		return u"forward"_q;
	}
	return {};
}

[[nodiscard]] QStringList Tokenize(const QString &source) {
	auto result = QStringList();
	auto current = QString();
	auto quoted = false;
	for (const auto ch : source) {
		if (ch == QChar('"')) {
			current += ch;
			quoted = !quoted;
		} else if (ch.isSpace() && !quoted) {
			if (!current.isEmpty()) {
				result.push_back(current);
				current = QString();
			}
		} else {
			current += ch;
		}
	}
	if (!current.isEmpty()) {
		result.push_back(current);
	}
	return result;
}

[[nodiscard]] bool LooksAdvanced(const QString &raw) {
	if (raw.contains(QChar('"'))) {
		return true;
	}
	for (auto i = 0; i != raw.size(); ++i) {
		if (raw[i] == QChar('-')
			&& (i == 0 || raw[i - 1].isSpace())
			&& (i + 1 < raw.size())
			&& !raw[i + 1].isSpace()) {
			return true;
		}
	}
	const auto lower = raw.toLower();
	return lower.contains(u"from:"_q)
		|| lower.contains(u"type:"_q)
		|| lower.contains(u"ext:"_q)
		|| lower.contains(u"after:"_q)
		|| lower.contains(u"before:"_q);
}

[[nodiscard]] Parsed ParseRaw(const QString &raw) {
	auto result = Parsed();
	result.regexMode = Config::SearchRegex.current();
	result.caseSensitive = Config::SearchCaseSensitive.current();
	const auto advanced = Config::AdvancedChatSearch.current();
	if (!advanced && !result.regexMode && !result.caseSensitive) {
		return result;
	} else if (!result.regexMode
		&& !result.caseSensitive
		&& (!advanced || !LooksAdvanced(raw))) {
		return result;
	}
	auto regexParts = QStringList();
	for (const auto &token : Tokenize(raw)) {
		const auto colon = token.indexOf(QChar(':'));
		const auto key = (advanced && colon > 0)
			? token.left(colon).toLower()
			: QString();
		auto value = (colon > 0) ? token.mid(colon + 1) : QString();
		if (value.startsWith(QChar('"')) && value.endsWith(QChar('"'))
			&& value.size() >= 2) {
			value = value.mid(1, value.size() - 2);
		}
		auto used = false;
		if (!key.isEmpty() && !value.isEmpty()) {
			if (key == u"from"_q) {
				const auto name = value.startsWith(QChar('@'))
					? value.mid(1)
					: value;
				auto ok = false;
				const auto id = name.toLongLong(&ok);
				if (ok && id > 0) {
					result.fromId = peerFromUser(UserId(id));
					used = true;
				} else if (!name.isEmpty()) {
					result.fromName = name;
					used = true;
				}
			} else if (key == u"type"_q) {
				if (const auto type = TypeOf(value); !type.isEmpty()) {
					result.types.push_back(type);
					used = true;
				}
			} else if (key == u"ext"_q) {
				const auto ext = value.startsWith(QChar('.'))
					? value.mid(1).toLower()
					: value.toLower();
				if (!ext.isEmpty()) {
					result.extensions.push_back(ext);
					used = true;
				}
			} else if (key == u"after"_q) {
				if (const auto day = ParseDay(value)) {
					result.after = day;
					used = true;
				}
			} else if (key == u"before"_q) {
				if (const auto day = ParseDay(value)) {
					result.before = day;
					used = true;
				}
			}
		}
		if (used) {
			continue;
		} else if (result.regexMode) {
			regexParts.push_back(token);
		} else if (advanced
			&& token.size() > 1
			&& token.startsWith(QChar('"'))
			&& token.endsWith(QChar('"'))) {
			result.phrases.push_back(token.mid(1, token.size() - 2));
		} else if (advanced
			&& token.size() > 1
			&& token.startsWith(QChar('-'))) {
			result.exclude.push_back(token.mid(1));
		} else {
			result.include.push_back(token);
		}
	}
	if (result.regexMode) {
		const auto source = regexParts.join(QChar(' ')).trimmed();
		if (!source.isEmpty()) {
			auto options = QRegularExpression::MultilineOption
				| QRegularExpression::UseUnicodePropertiesOption;
			if (!result.caseSensitive) {
				options |= QRegularExpression::CaseInsensitiveOption;
			}
			result.regex = QRegularExpression(source, options);
			result.regexError = !result.regex.isValid();
		}
	}
	result.active = result.regexMode
		|| result.regexError
		|| result.caseSensitive
		|| !result.phrases.isEmpty()
		|| !result.exclude.isEmpty()
		|| !result.extensions.isEmpty()
		|| result.after
		|| result.before
		|| !result.fromName.isEmpty()
		|| bool(result.fromId)
		|| !result.types.isEmpty();
	return result;
}

[[nodiscard]] QString Haystack(not_null<HistoryItem*> item) {
	auto result = item->originalText().text;
	for (const auto &entity : item->originalText().entities) {
		if (entity.type() == EntityType::CustomUrl
			|| entity.type() == EntityType::Url) {
			result += QChar(' ');
			result += entity.data();
		}
	}
	if (const auto media = item->media()) {
		if (const auto document = media->document()) {
			result += QChar(' ');
			result += document->filename();
		}
	}
	return result;
}

[[nodiscard]] bool MatchesType(
		not_null<HistoryItem*> item,
		const QString &type) {
	const auto media = item->media();
	if (type == u"photo"_q) {
		return media && media->photo() && !media->photo()->isNull();
	} else if (type == u"video"_q) {
		const auto document = media ? media->document() : nullptr;
		return document && document->isVideoFile();
	} else if (type == u"voice"_q) {
		const auto document = media ? media->document() : nullptr;
		return document && document->isVoiceMessage();
	} else if (type == u"round"_q) {
		const auto document = media ? media->document() : nullptr;
		return document && document->isVideoMessage();
	} else if (type == u"file"_q) {
		const auto document = media ? media->document() : nullptr;
		return document
			&& !document->isVideoFile()
			&& !document->isVoiceMessage()
			&& !document->isVideoMessage()
			&& !document->isSong()
			&& !document->sticker()
			&& !document->isAnimation();
	} else if (type == u"gif"_q) {
		const auto document = media ? media->document() : nullptr;
		return document && (document->isAnimation() || document->isGifv());
	} else if (type == u"music"_q) {
		const auto document = media ? media->document() : nullptr;
		return document && document->isSong();
	} else if (type == u"poll"_q) {
		return media && media->poll();
	} else if (type == u"link"_q) {
		if (media && media->webpage()) {
			return true;
		}
		for (const auto &entity : item->originalText().entities) {
			if (entity.type() == EntityType::Url
				|| entity.type() == EntityType::CustomUrl) {
				return true;
			}
		}
		return false;
	} else if (type == u"sticker"_q) {
		const auto document = media ? media->document() : nullptr;
		return document && document->sticker();
	} else if (type == u"forward"_q) {
		return item->Has<HistoryMessageForwarded>();
	}
	return true;
}

[[nodiscard]] bool MatchesSender(
		not_null<HistoryItem*> item,
		const Parsed &parsed,
		PeerData *resolved) {
	if (!parsed.fromId && parsed.fromName.isEmpty()) {
		return true;
	}
	const auto from = item->from();
	if (parsed.fromId) {
		return from->id == parsed.fromId;
	} else if (resolved && from == resolved) {
		return true;
	}
	if (parsed.fromName.contains(QChar(' '))) {
		return from->name().compare(
			parsed.fromName,
			Qt::CaseInsensitive) == 0;
	}
	if (const auto user = from->asUser()) {
		if (user->username().compare(
				parsed.fromName,
				Qt::CaseInsensitive) == 0) {
			return true;
		}
		for (const auto &username : user->usernames()) {
			if (username.compare(parsed.fromName, Qt::CaseInsensitive) == 0) {
				return true;
			}
		}
	}
	return from->name().compare(parsed.fromName, Qt::CaseInsensitive) == 0;
}

[[nodiscard]] bool MatchesText(const Parsed &parsed, const QString &haystack) {
	if (parsed.regexError) {
		return false;
	} else if (parsed.regexMode && parsed.regex.isValid()) {
		return parsed.regex.match(haystack).hasMatch();
	}
	const auto sensitive = parsed.caseSensitive;
	for (const auto &word : parsed.include) {
		if (!haystack.contains(word, Sensitivity(sensitive))) {
			return false;
		}
	}
	for (const auto &phrase : parsed.phrases) {
		if (!haystack.contains(phrase, Sensitivity(sensitive))) {
			return false;
		}
	}
	for (const auto &word : parsed.exclude) {
		if (haystack.contains(word, Sensitivity(sensitive))) {
			return false;
		}
	}
	return true;
}

[[nodiscard]] bool Matches(
		not_null<HistoryItem*> item,
		const Parsed &parsed,
		PeerData *resolved) {
	if (parsed.after && item->date() < parsed.after) {
		return false;
	} else if (parsed.before && item->date() >= parsed.before) {
		return false;
	} else if (!MatchesSender(item, parsed, resolved)) {
		return false;
	} else if (!parsed.types.isEmpty()) {
		auto any = false;
		for (const auto &type : parsed.types) {
			if (MatchesType(item, type)) {
				any = true;
				break;
			}
		}
		if (!any) {
			return false;
		}
	}
	if (!parsed.extensions.isEmpty()) {
		const auto media = item->media();
		const auto document = media ? media->document() : nullptr;
		const auto ext = document
			? QFileInfo(document->filename()).suffix().toLower()
			: QString();
		if (!parsed.extensions.contains(ext)) {
			return false;
		}
	}
	return MatchesText(parsed, Haystack(item));
}

} // namespace

Query Parse(not_null<Main::Session*> session, const QString &raw) {
	auto result = Query();
	result.raw = raw;
	const auto parsed = ParseRaw(raw);
	if (!parsed.active) {
		result.serverQuery = raw;
		return result;
	}
	result.active = true;
	result.minDate = parsed.after;
	result.maxDate = parsed.before;
	if (parsed.fromId) {
		result.from = session->data().peerLoaded(parsed.fromId);
	} else if (!parsed.fromName.isEmpty()
		&& !parsed.fromName.contains(QChar(' '))) {
		result.from = session->data().peerByUsername(parsed.fromName);
	}
	if (parsed.regexMode || parsed.regexError || parsed.caseSensitive) {
		result.serverQuery = QString();
	} else {
		result.serverQuery = (parsed.include + parsed.phrases).join(QChar(' '));
	}
	return result;
}

void Filter(
		not_null<Main::Session*> session,
		const Query &query,
		Api::FoundMessages &found) {
	if (!query.active) {
		return;
	}
	const auto parsed = ParseRaw(query.raw);
	auto kept = MessageIdsList();
	kept.reserve(found.messages.size());
	for (const auto &id : found.messages) {
		const auto item = session->data().message(id);
		if (item && Matches(item, parsed, query.from)) {
			kept.push_back(id);
		}
	}
	found.messages = std::move(kept);
}

int MediaFilter(const Query &query) {
	if (!query.active) {
		return 0;
	}
	const auto parsed = ParseRaw(query.raw);
	if (parsed.types.size() != 1) {
		return 0;
	}
	const auto &type = parsed.types.front();
	if (type == u"photo"_q) {
		return 1;
	} else if (type == u"video"_q) {
		return 2;
	} else if (type == u"file"_q) {
		return 3;
	} else if (type == u"link"_q) {
		return 4;
	} else if (type == u"gif"_q) {
		return 5;
	} else if (type == u"voice"_q) {
		return 6;
	} else if (type == u"music"_q) {
		return 7;
	} else if (type == u"round"_q) {
		return 8;
	}
	return 0;
}

} // namespace Entiny::AdvancedSearch
