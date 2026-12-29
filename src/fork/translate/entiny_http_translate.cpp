#include "entiny/translate/entiny_http_translate.h"

#include <algorithm>
#include <optional>

#include "core/application.h"
#include "core/core_settings.h"
#include "entiny/config/entiny_config.h"
#include "entiny/translate/entiny_ai_client.h"
#include "mtproto/mtproto_proxy_data.h"

#include <QtCore/QDateTime>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QRegularExpression>
#include <QtCore/QStringList>
#include <QtCore/QUrl>
#include <QtCore/QUrlQuery>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

namespace Entiny::HttpTranslate {
namespace {

enum class Kind {
	Libre,
	Cloud,
	MyMemory,
	DeepL,
	Microsoft,
};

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

[[nodiscard]] QString LibreBase() {
	auto url = Config::LibreTranslateUrl();
	while (url.endsWith('/')) {
		url.chop(1);
	}
	if (url.endsWith(u"/translate"_q)) {
		url.chop(10);
		while (url.endsWith('/')) {
			url.chop(1);
		}
	}
	return url;
}

[[nodiscard]] QString ParseLibre(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	return document.isObject()
		? document.object().value(u"translatedText"_q).toString()
		: QString();
}

[[nodiscard]] QString ParseMyMemory(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	const auto object = document.object();
	if (object.value(u"responseStatus"_q).toInt() != 200) {
		return {};
	}
	return object.value(u"responseData"_q).toObject()
		.value(u"translatedText"_q).toString();
}

[[nodiscard]] QString DeepLTarget(LanguageId to) {
	const auto name = to.name().toLower().replace(QChar('_'), QChar('-'));
	if (name.startsWith(u"zh"_q)) {
		return (name.contains(u"tw"_q) || name.contains(u"hant"_q))
			? u"ZH-HANT"_q
			: u"ZH-HANS"_q;
	} else if (name.startsWith(u"nb"_q) || name.startsWith(u"no"_q)) {
		return u"NB"_q;
	}
	return to.twoLetterCode().toUpper();
}

[[nodiscard]] QString MicrosoftTarget(LanguageId to) {
	const auto name = to.name().toLower().replace(QChar('_'), QChar('-'));
	if (name.startsWith(u"zh"_q)) {
		return (name.contains(u"tw"_q) || name.contains(u"hant"_q))
			? u"zh-Hant"_q
			: u"zh-Hans"_q;
	} else if (name.startsWith(u"no"_q)) {
		return u"nb"_q;
	}
	return to.twoLetterCode().toLower();
}

[[nodiscard]] QString ParseDeepL(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	const auto translations = document.object()
		.value(u"translations"_q).toArray();
	return translations.isEmpty()
		? QString()
		: translations.at(0).toObject().value(u"text"_q).toString();
}

[[nodiscard]] QString ParseMicrosoft(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isArray() || document.array().isEmpty()) {
		return {};
	}
	const auto translations = document.array().at(0).toObject()
		.value(u"translations"_q).toArray();
	return translations.isEmpty()
		? QString()
		: translations.at(0).toObject().value(u"text"_q).toString();
}

[[nodiscard]] QString ParseCloud(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	const auto translations = document.object()
		.value(u"data"_q).toObject()
		.value(u"translations"_q).toArray();
	return translations.isEmpty()
		? QString()
		: translations.at(0).toObject().value(u"translatedText"_q).toString();
}

class Provider final : public Ui::TranslateProvider {
public:
	Provider(
		Kind kind,
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed)
	: _kind(kind)
	, _allowed(std::move(allowed)) {
		ConfigureProxy(_network);
	}

	[[nodiscard]] bool supportsMessageId() const override {
		return false;
	}

	void request(
			Ui::TranslateProviderRequest request,
			LanguageId to,
			Fn<void(Ui::TranslateProviderResult)> done) override {
		if (request.text.text.isEmpty()
			|| (_allowed && !_allowed(request))
			|| !Config::ExternalHttpAllowed()) {
			done({ .error = Ui::TranslateProviderError::Unknown });
			return;
		}
		const auto toCode = to.twoLetterCode();
		auto networkRequest = QNetworkRequest();
		networkRequest.setHeader(
			QNetworkRequest::ContentTypeHeader,
			u"application/json"_q);
		networkRequest.setRawHeader("Accept", "application/json");
		networkRequest.setTransferTimeout(15'000);
		auto body = QJsonObject();
		auto payload = QByteArray();
		if (_kind == Kind::Libre) {
			const auto url = LibreBase() + u"/translate"_q;
			if (LibreBase().isEmpty()
				|| toCode.isEmpty()
				|| !AiClient::EndpointAllowed(url)) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			networkRequest.setUrl(QUrl(url));
			body.insert(u"q"_q, request.text.text);
			body.insert(u"source"_q, u"auto"_q);
			body.insert(u"target"_q, toCode);
			body.insert(u"format"_q, u"text"_q);
			const auto key = Config::LibreTranslateKey();
			if (!key.isEmpty()) {
				body.insert(u"api_key"_q, key);
			}
		} else if (_kind == Kind::Cloud) {
			const auto key = Config::GoogleCloudTranslateKey();
			if (key.isEmpty() || toCode.isEmpty()) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			networkRequest.setUrl(QUrl(
				u"https://translation.googleapis.com/language/translate/v2"_q));
			networkRequest.setRawHeader("X-Goog-Api-Key", key.toUtf8());
			body.insert(u"q"_q, request.text.text);
			body.insert(u"target"_q, toCode);
			body.insert(u"format"_q, u"text"_q);
		} else if (_kind == Kind::DeepL) {
			const auto key = Config::DeepLTranslateKey();
			if (key.isEmpty() || toCode.isEmpty()) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			networkRequest.setUrl(QUrl(key.endsWith(u":fx"_q)
				? u"https://api-free.deepl.com/v2/translate"_q
				: u"https://api.deepl.com/v2/translate"_q));
			networkRequest.setRawHeader(
				"Authorization",
				("DeepL-Auth-Key " + key).toUtf8());
			auto texts = QJsonArray();
			texts.push_back(request.text.text);
			body.insert(u"text"_q, texts);
			body.insert(u"target_lang"_q, DeepLTarget(to));
		} else if (_kind == Kind::Microsoft) {
			const auto key = Config::MicrosoftTranslateKey();
			if (key.isEmpty() || toCode.isEmpty()) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			networkRequest.setUrl(QUrl(
				u"https://api.cognitive.microsofttranslator.com/translate?api-version=3.0&to="_q
				+ MicrosoftTarget(to)));
			networkRequest.setRawHeader(
				"Ocp-Apim-Subscription-Key",
				key.toUtf8());
			const auto region = Config::MicrosoftTranslateRegion();
			if (!region.isEmpty()) {
				networkRequest.setRawHeader(
					"Ocp-Apim-Subscription-Region",
					region.toUtf8());
			}
			auto item = QJsonObject();
			item.insert(u"Text"_q, request.text.text);
			auto items = QJsonArray();
			items.push_back(item);
			payload = QJsonDocument(items).toJson(QJsonDocument::Compact);
		} else {
			if (toCode.isEmpty()) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			networkRequest.setUrl(QUrl(
				u"https://api.mymemory.translated.net/get?q="_q
				+ QString::fromUtf8(QUrl::toPercentEncoding(request.text.text))
				+ u"&langpair=autodetect%7C"_q
				+ QString::fromUtf8(QUrl::toPercentEncoding(toCode))));
		}
		if (payload.isEmpty() && _kind != Kind::MyMemory) {
			payload = QJsonDocument(body).toJson(QJsonDocument::Compact);
		}
		const auto reply = (_kind == Kind::MyMemory)
			? _network.get(networkRequest)
			: _network.post(networkRequest, payload);
		QObject::connect(reply, &QNetworkReply::finished, &_network, [=] {
			const auto payload = reply->readAll();
			const auto status = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute).toInt();
			const auto failed = (reply->error() != QNetworkReply::NoError)
				|| (status < 200)
				|| (status >= 300);
			reply->deleteLater();
			if (failed) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			const auto text = (_kind == Kind::Libre)
				? ParseLibre(payload)
				: (_kind == Kind::Cloud)
				? ParseCloud(payload)
				: (_kind == Kind::DeepL)
				? ParseDeepL(payload)
				: (_kind == Kind::Microsoft)
				? ParseMicrosoft(payload)
				: ParseMyMemory(payload);
			if (text.isEmpty()) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			done({ .text = TextWithEntities{ text } });
		});
	}

private:
	const Kind _kind;
	const Fn<bool(const Ui::TranslateProviderRequest&)> _allowed;
	QNetworkAccessManager _network;

};

[[nodiscard]] QString BingTarget(LanguageId to) {
	const auto name = to.name().toLower().replace(QChar('_'), QChar('-'));
	if (name.startsWith(u"zh"_q)) {
		return (name.contains(u"tw"_q) || name.contains(u"hant"_q))
			? u"zh-Hant"_q
			: u"zh-Hans"_q;
	} else if (name.startsWith(u"no"_q)) {
		return u"nb"_q;
	}
	return to.twoLetterCode().toLower();
}

[[nodiscard]] QString ParseBing(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isArray() || document.array().isEmpty()) {
		return {};
	}
	const auto translations = document.array().at(0).toObject()
		.value(u"translations"_q).toArray();
	return translations.isEmpty()
		? QString()
		: translations.at(0).toObject().value(u"text"_q).toString();
}

class BingProvider final : public Ui::TranslateProvider {
public:
	explicit BingProvider(
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed)
	: _allowed(std::move(allowed)) {
		ConfigureProxy(_network);
	}

	[[nodiscard]] bool supportsMessageId() const override {
		return false;
	}

	void request(
			Ui::TranslateProviderRequest request,
			LanguageId to,
			Fn<void(Ui::TranslateProviderResult)> done) override {
		if (request.text.text.isEmpty()
			|| (_allowed && !_allowed(request))
			|| !Config::ExternalHttpAllowed()) {
			done({ .error = Ui::TranslateProviderError::Unknown });
			return;
		}
		EnsureConfig([=](bool ok) {
			if (!ok) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			TranslateAll(request.text.text, to, std::move(done));
		});
	}

private:
	struct ConfigData {
		QString ig;
		QString iid;
		QString key;
		QString token;
		qint64 ts = 0;
		qint64 expiry = 3'600'000;
	};

	static constexpr auto kUserAgent =
		"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 "
		"(KHTML, like Gecko) Chrome/122.0.0.0 Safari/537.36 Edg/122.0.0.0";

	void EnsureConfig(Fn<void(bool)> done) {
		const auto now = QDateTime::currentMSecsSinceEpoch();
		if (_config && (now - _config->ts < _config->expiry)) {
			done(true);
			return;
		}
		auto request = QNetworkRequest(QUrl(u"https://www.bing.com/translator"_q));
		request.setRawHeader("User-Agent", kUserAgent);
		request.setTransferTimeout(15'000);
		const auto reply = _network.get(request);
		QObject::connect(reply, &QNetworkReply::finished, &_network, [=] {
			const auto html = QString::fromUtf8(reply->readAll());
			const auto failed = (reply->error() != QNetworkReply::NoError);
			reply->deleteLater();
			if (failed) {
				done(false);
				return;
			}
			const auto ig = QRegularExpression(u"IG:\"([^\"]*)\""_q).match(html);
			const auto iid = QRegularExpression(u"data-iid=\"([^\"]*)\""_q)
				.match(html);
			const auto params = QRegularExpression(
				u"params_AbusePreventionHelper = \\[([^\\]]+)\\]"_q).match(html);
			if (!ig.hasMatch() || !iid.hasMatch() || !params.hasMatch()) {
				done(false);
				return;
			}
			auto parts = params.captured(1).split(',');
			if (parts.size() < 3) {
				done(false);
				return;
			}
			for (auto &part : parts) {
				part = part.trimmed();
				if (part.startsWith('"') && part.endsWith('"') && part.size() >= 2) {
					part = part.mid(1, part.size() - 2);
				}
			}
			_config = ConfigData{
				.ig = ig.captured(1),
				.iid = iid.captured(1),
				.key = parts[0],
				.token = parts[1],
				.ts = QDateTime::currentMSecsSinceEpoch(),
				.expiry = parts[2].toLongLong()
					? parts[2].toLongLong()
					: 3'600'000,
			};
			done(true);
		});
	}

	static constexpr auto kMaxChunk = 2500;

	[[nodiscard]] static QStringList Split(const QString &text) {
		auto result = QStringList();
		auto start = 0;
		while (start < text.size()) {
			auto end = std::min(start + kMaxChunk, int(text.size()));
			if (end < text.size()) {
				const auto slice = text.mid(start, end - start);
				const auto line = slice.lastIndexOf('\n');
				const auto space = slice.lastIndexOf(' ');
				if (line >= kMaxChunk / 2) {
					end = start + line + 1;
				} else if (space > 0) {
					end = start + space + 1;
				}
			}
			result.push_back(text.mid(start, end - start));
			start = end;
		}
		return result;
	}

	void TranslateAll(
			QString text,
			LanguageId to,
			Fn<void(Ui::TranslateProviderResult)> done) {
		const auto parts = Split(text);
		if (parts.size() == 1) {
			Translate(parts.front(), to, 0, std::move(done));
			return;
		}
		TranslateParts(
			parts,
			0,
			QString(),
			to,
			std::move(done));
	}

	void TranslateParts(
			QStringList parts,
			int index,
			QString collected,
			LanguageId to,
			Fn<void(Ui::TranslateProviderResult)> done) {
		if (index >= parts.size()) {
			done({ .text = TextWithEntities{ collected } });
			return;
		}
		const auto chunk = parts[index];
		if (chunk.trimmed().isEmpty()) {
			TranslateParts(
				std::move(parts),
				index + 1,
				collected + chunk,
				to,
				std::move(done));
			return;
		}
		Translate(chunk, to, 0, [=](Ui::TranslateProviderResult result) {
			if (!result.text || result.text->text.trimmed().isEmpty()) {
				done({ .error = Ui::TranslateProviderError::Unknown });
				return;
			}
			TranslateParts(
				parts,
				index + 1,
				collected + result.text->text,
				to,
				done);
		});
	}

	void Translate(
			QString text,
			LanguageId to,
			int attempt,
			Fn<void(Ui::TranslateProviderResult)> done) {
		if (!_config) {
			done({ .error = Ui::TranslateProviderError::Unknown });
			return;
		}
		auto query = QUrlQuery();
		query.addQueryItem(u"fromLang"_q, u"auto-detect"_q);
		query.addQueryItem(u"to"_q, BingTarget(to));
		query.addQueryItem(u"text"_q, text);
		query.addQueryItem(u"token"_q, _config->token);
		query.addQueryItem(u"key"_q, _config->key);
		query.addQueryItem(
			u"tryFetchingGenderDebiasedTranslations"_q,
			u"true"_q);
		auto request = QNetworkRequest(QUrl(
			u"https://www.bing.com/ttranslatev3?isVertical=1&IG="_q
			+ QString::fromUtf8(QUrl::toPercentEncoding(_config->ig))
			+ u"&IID="_q
			+ QString::fromUtf8(QUrl::toPercentEncoding(_config->iid))
			+ u".1&ref=TThis&edgepdftranslator=1"_q));
		request.setHeader(
			QNetworkRequest::ContentTypeHeader,
			u"application/x-www-form-urlencoded"_q);
		request.setRawHeader("User-Agent", kUserAgent);
		request.setRawHeader("Referer", "https://www.bing.com/translator");
		request.setTransferTimeout(15'000);
		const auto reply = _network.post(
			request,
			query.toString(QUrl::FullyEncoded).toUtf8());
		QObject::connect(reply, &QNetworkReply::finished, &_network, [=] {
			const auto payload = reply->readAll();
			const auto status = reply->attribute(
				QNetworkRequest::HttpStatusCodeAttribute).toInt();
			const auto failed = (reply->error() != QNetworkReply::NoError)
				|| (status == 429);
			reply->deleteLater();
			const auto parsed = ParseBing(payload);
			if (!failed && !parsed.isEmpty()) {
				done({ .text = TextWithEntities{ parsed } });
				return;
			}
			if (!failed && attempt < 1) {
				_config.reset();
				EnsureConfig([=](bool ok) {
					if (!ok) {
						done({ .error = Ui::TranslateProviderError::Unknown });
						return;
					}
					Translate(text, to, attempt + 1, done);
				});
				return;
			}
			done({ .error = Ui::TranslateProviderError::Unknown });
		});
	}

	const Fn<bool(const Ui::TranslateProviderRequest&)> _allowed;
	QNetworkAccessManager _network;
	std::optional<ConfigData> _config;

};

} // namespace

std::unique_ptr<Ui::TranslateProvider> CreateLibre(
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed) {
	return std::make_unique<Provider>(Kind::Libre, std::move(allowed));
}

std::unique_ptr<Ui::TranslateProvider> CreateCloud(
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed) {
	return std::make_unique<Provider>(Kind::Cloud, std::move(allowed));
}

std::unique_ptr<Ui::TranslateProvider> CreateMyMemory(
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed) {
	return std::make_unique<Provider>(Kind::MyMemory, std::move(allowed));
}

std::unique_ptr<Ui::TranslateProvider> CreateDeepL(
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed) {
	return std::make_unique<Provider>(Kind::DeepL, std::move(allowed));
}

std::unique_ptr<Ui::TranslateProvider> CreateMicrosoft(
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed) {
	return std::make_unique<Provider>(Kind::Microsoft, std::move(allowed));
}

std::unique_ptr<Ui::TranslateProvider> CreateBing(
		Fn<bool(const Ui::TranslateProviderRequest&)> allowed) {
	return std::make_unique<BingProvider>(std::move(allowed));
}

std::unique_ptr<Ui::TranslateProvider> WrapGoogleFallback(
		std::unique_ptr<Ui::TranslateProvider> inner) {
	class Fallback final : public Ui::TranslateProvider {
	public:
		explicit Fallback(std::unique_ptr<Ui::TranslateProvider> inner)
		: _inner(std::move(inner))
		, _bing(CreateBing(nullptr))
		, _memory(CreateMyMemory(nullptr)) {
		}

		[[nodiscard]] bool supportsMessageId() const override {
			return _inner->supportsMessageId();
		}

		void request(
				Ui::TranslateProviderRequest request,
				LanguageId to,
				Fn<void(Ui::TranslateProviderResult)> done) override {
			auto copy = request;
			auto again = request;
			_inner->request(std::move(request), to, [=](
					Ui::TranslateProviderResult result) {
				if (result.text && !result.text->text.trimmed().isEmpty()) {
					done(std::move(result));
					return;
				}
				_bing->request(std::move(copy), to, [=](
						Ui::TranslateProviderResult next) {
					if (next.text && !next.text->text.trimmed().isEmpty()) {
						done(std::move(next));
						return;
					}
					_memory->request(std::move(again), to, std::move(done));
				});
			});
		}

	private:
		const std::unique_ptr<Ui::TranslateProvider> _inner;
		const std::unique_ptr<Ui::TranslateProvider> _bing;
		const std::unique_ptr<Ui::TranslateProvider> _memory;

	};
	return std::make_unique<Fallback>(std::move(inner));
}

} // namespace Entiny::HttpTranslate
