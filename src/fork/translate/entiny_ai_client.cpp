#include "entiny/translate/entiny_ai_client.h"

#include "core/application.h"
#include "core/core_settings.h"
#include "entiny/config/entiny_config.h"
#include "entiny/translate/entiny_ai_profiles.h"
#include "main/main_session.h"
#include "mtproto/mtproto_proxy_data.h"

#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QIODevice>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QJsonValue>
#include <QtCore/QUrl>
#include <QtCore/QVariant>
#include <QtNetwork/QHttpMultiPart>
#include <QtNetwork/QNetworkAccessManager>
#include <QtNetwork/QNetworkProxy>
#include <QtNetwork/QNetworkReply>
#include <QtNetwork/QNetworkRequest>

#include <crl/crl_on_main.h>

#include <cmath>
#include <memory>

namespace Entiny::AiClient {
namespace {

constexpr auto kChatTimeout = 60'000;
constexpr auto kTranscribeTimeout = 120'000;

[[nodiscard]] QNetworkAccessManager &Network() {
	static auto network = std::unique_ptr<QNetworkAccessManager>();
	if (!network) {
		network = std::make_unique<QNetworkAccessManager>();
		network->setRedirectPolicy(QNetworkRequest::ManualRedirectPolicy);
	}
	return *network;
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

void StripSuffix(QString &url, const QString &suffix) {
	if (url.endsWith(suffix)) {
		url.chop(suffix.size());
		while (url.endsWith(u'/')) {
			url.chop(1);
		}
	}
}

[[nodiscard]] QString NormalizeBase(QString raw) {
	auto url = raw.trimmed();
	while (url.endsWith(u'/')) {
		url.chop(1);
	}
	StripSuffix(url, u"/chat/completions"_q);
	StripSuffix(url, u"/models"_q);
	StripSuffix(url, u"/audio/transcriptions"_q);
	if (url.isEmpty()) {
		return {};
	}
	if (!url.contains(u"://"_q)) {
		url = u"https://"_q + url;
	}
	const auto parsed = QUrl(url);
	const auto path = parsed.path();
	if (path.isEmpty() || path == u"/"_q) {
		url += u"/v1"_q; // entiny: a bare host is never the API root on OpenAI-compatible routers
	}
	return url;
}

[[nodiscard]] bool GroqBase(const QString &normalized) {
	const auto url = QUrl(normalized);
	if (url.host().compare(u"api.groq.com"_q, Qt::CaseInsensitive) != 0) {
		return false;
	}
	auto path = url.path();
	while (path.endsWith(u'/')) {
		path.chop(1);
	}
	return path.isEmpty()
		|| path == u"/v1"_q
		|| path == u"/openai"_q
		|| path == u"/openai/v1"_q;
}

[[nodiscard]] QString HostOf(const QString &url) {
	return QUrl(url).host().toLower();
}

[[nodiscard]] QString ChatModel(const Profile &profile, const QString &url) {
	const auto model = profile.model.trimmed();
	if (!model.isEmpty()) {
		return model;
	}
	const auto host = HostOf(url);
	if (host == u"generativelanguage.googleapis.com"_q) {
		return u"gemini-4-hydrogen"_q;
	} else if (host == u"openrouter.ai"_q) {
		return u"openai/gpt-6-luna"_q;
	} else if (host == u"api.groq.com"_q) {
		return u"openai/gpt-oss-20b"_q;
	} else if (host == u"api.openai.com"_q) {
		return u"gpt-6-luna"_q;
	}
	return u"gpt-4o-mini"_q;
}

[[nodiscard]] bool GeminiHost(const QString &url) {
	return HostOf(url.contains(u"://"_q) ? url : (u"https://"_q + url))
		== u"generativelanguage.googleapis.com"_q;
}

[[nodiscard]] QString VoiceModel(const Profile &profile, const QString &url) {
	auto model = profile.model.trimmed();
	if (model.startsWith(u"models/"_q)) {
		model = model.mid(7);
	}
	if (!model.isEmpty()) {
		return model;
	}
	if (GeminiHost(url) || GeminiHost(profile.endpoint)) {
		return u"gemini-3.8-flash"_q;
	}
	return (HostOf(url) == u"api.groq.com"_q)
		? u"whisper-large-v3"_q
		: u"whisper-1"_q;
}

[[nodiscard]] QString GeminiTranscriptText(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	const auto candidates = document.object().value(u"candidates"_q).toArray();
	if (candidates.isEmpty()) {
		return {};
	}
	const auto candidate = candidates.at(0).toObject();
	const auto reason = candidate.value(u"finishReason"_q).toString(u"STOP"_q);
	if (!reason.isEmpty() && reason != u"STOP"_q) {
		return {};
	}
	const auto parts = candidate.value(u"content"_q).toObject().value(u"parts"_q).toArray();
	auto result = QString();
	for (auto i = 0; i != parts.size(); ++i) {
		const auto part = parts.at(i).toObject();
		if (!part.value(u"thought"_q).toBool()) {
			result += part.value(u"text"_q).toString();
		}
	}
	return result.trimmed();
}

[[nodiscard]] QString ContentText(const QJsonValue &value) {
	if (value.isString()) {
		return value.toString().trimmed();
	} else if (!value.isArray()) {
		return {};
	}
	auto result = QString();
	const auto parts = value.toArray();
	for (auto i = 0; i != parts.size(); ++i) {
		const auto part = parts.at(i);
		if (!part.isObject()) {
			continue;
		}
		const auto object = part.toObject();
		const auto type = object.value(u"type"_q).toString(u"text"_q);
		if (type == u"text"_q || type == u"output_text"_q) {
			result += object.value(u"text"_q).toString();
		}
	}
	return result.trimmed();
}

[[nodiscard]] QString JsonError(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	const auto error = document.object().value(u"error"_q);
	if (error.isObject()) {
		return error.toObject().value(u"message"_q).toString().trimmed();
	}
	return error.toString().trimmed();
}

[[nodiscard]] QString ChatText(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	const auto choices = document.object().value(u"choices"_q).toArray();
	if (choices.isEmpty()) {
		return {};
	}
	const auto message = choices.at(0).toObject().value(u"message"_q).toObject();
	return ContentText(message.value(u"content"_q));
}

[[nodiscard]] QString TranscriptText(const QByteArray &body) {
	const auto document = QJsonDocument::fromJson(body);
	if (!document.isObject()) {
		return {};
	}
	return document.object().value(u"text"_q).toString().trimmed();
}

void DeliverFail(
		not_null<Main::Session*> session,
		Fn<void(QString error)> fail,
		QString error) {
	crl::on_main(session, [fail = std::move(fail), error = std::move(error)] {
		fail(std::move(error));
	});
}

[[nodiscard]] bool RequestAllowed(const QString &url) {
	return Config::ExternalHttpAllowed() && EndpointAllowed(url);
}

void ApplyAuth(QNetworkRequest &request, const QString &key) {
	request.setRawHeader("Accept", "application/json");
	if (!key.isEmpty()) {
		request.setRawHeader("Authorization", "Bearer " + key.toUtf8());
	}
}

void FinishReply(
		not_null<Main::Session*> session,
		QNetworkReply *reply,
		Fn<QString(const QByteArray &)> parse,
		Fn<void(QString text)> done,
		Fn<void(QString error)> fail) {
	const auto body = reply->readAll();
	const auto status = reply->attribute(
		QNetworkRequest::HttpStatusCodeAttribute).toInt();
	const auto networkError = reply->error();
	const auto networkText = reply->errorString();
	reply->deleteLater();
	crl::on_main(session, [=] {
		if (networkError != QNetworkReply::NoError
			|| status < 200
			|| status >= 300) {
			const auto parsed = JsonError(body);
			fail(parsed.isEmpty()
				? (status
					? (u"HTTP "_q + QString::number(status))
					: networkText)
				: parsed);
			return;
		}
		const auto text = parse(body);
		if (text.isEmpty()) {
			const auto parsed = JsonError(body);
			fail(parsed.isEmpty() ? u"Empty AI response"_q : parsed);
			return;
		}
		done(text);
	});
}

[[nodiscard]] QString SafeFilename(QString name) {
	name.replace(u'"', u'_');
	name.replace(u'\\', u'_');
	name.replace(u'/', u'_');
	return name.trimmed().isEmpty() ? u"audio"_q : name.trimmed();
}

} // namespace

std::optional<Profile> ProfileFor(
		not_null<Main::Session*> session,
		Task task) {
	if (!session->entinyReady()) {
		return std::nullopt;
	}
	const auto found = AiProfiles::ForTask(session, int(task));
	if (!found) {
		return std::nullopt;
	}
	return Profile{
		.name = found->name,
		.endpoint = found->endpoint,
		.model = found->model,
		.key = found->key,
	};
}

QString CompletionsUrl(const QString &endpoint) {
	const auto base = NormalizeBase(endpoint);
	if (base.isEmpty()) {
		return {};
	} else if (GroqBase(base)) {
		return u"https://api.groq.com/openai/v1/chat/completions"_q;
	}
	return base + u"/chat/completions"_q;
}

QString TranscriptionsUrl(const QString &endpoint) {
	const auto base = NormalizeBase(endpoint);
	if (base.isEmpty()) {
		return {};
	} else if (GroqBase(base)) {
		return u"https://api.groq.com/openai/v1/audio/transcriptions"_q; // entiny: Groq keeps transcriptions under /openai/v1, not /v1.
	}
	return base + u"/audio/transcriptions"_q;
}

bool EndpointAllowed(const QString &url) {
	const auto parsed = QUrl(url, QUrl::StrictMode);
	if (!parsed.isValid()
		|| parsed.host().isEmpty()
		|| !parsed.userInfo().isEmpty()) {
		return false;
	}
	const auto scheme = parsed.scheme().toLower();
	if (scheme == u"https"_q) {
		return true;
	} else if (scheme != u"http"_q) {
		return false;
	}
	if (Config::AllowInsecureAi.current()) {
		return true;
	}
	const auto host = parsed.host().toLower();
	return host == u"localhost"_q
		|| host == u"127.0.0.1"_q
		|| host == u"::1"_q
		|| host == u"[::1]"_q;
}

void Chat(
		not_null<Main::Session*> session,
		const Profile &profile,
		const QJsonArray &messages,
		double temperature,
		Fn<void(QString text)> done,
		Fn<void(QString error)> fail) {
	const auto url = CompletionsUrl(profile.endpoint);
	if (!RequestAllowed(url)) {
		DeliverFail(session, std::move(fail), u"AI endpoint is not allowed"_q);
		return;
	}
	auto body = QJsonObject{
		{ u"model"_q, ChatModel(profile, url) },
		{ u"messages"_q, messages },
	};
	if (std::isfinite(temperature)) {
		body.insert(u"temperature"_q, temperature);
	}
	auto &network = Network();
	ConfigureProxy(network);
	auto request = QNetworkRequest(QUrl(url));
	request.setHeader(
		QNetworkRequest::ContentTypeHeader,
		QVariant(u"application/json"_q));
	request.setTransferTimeout(kChatTimeout);
	ApplyAuth(request, profile.key);
	const auto reply = network.post(
		request,
		QJsonDocument(body).toJson(QJsonDocument::Compact));
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		FinishReply(session, reply, ChatText, done, fail);
	});
}

void Transcribe(
		not_null<Main::Session*> session,
		const Profile &profile,
		const QString &filepath,
		const QByteArray &content,
		const QString &filename,
		const QString &mime,
		Fn<void(QString text)> done,
		Fn<void(QString error)> fail) {
	const auto gemini = GeminiHost(profile.endpoint);
	const auto url = gemini
		? (u"https://generativelanguage.googleapis.com/v1beta/models/"_q
			+ VoiceModel(profile, profile.endpoint)
			+ u":generateContent"_q)
		: TranscriptionsUrl(profile.endpoint);
	if (!RequestAllowed(url)) {
		DeliverFail(session, std::move(fail), u"AI endpoint is not allowed"_q);
		return;
	}
	auto bytes = content;
	if (bytes.isEmpty()) {
		if (filepath.isEmpty()) {
			DeliverFail(session, std::move(fail), u"Missing audio"_q);
			return;
		}
		auto file = QFile(filepath);
		if (!file.open(QIODevice::ReadOnly)) {
			DeliverFail(session, std::move(fail), file.errorString());
			return;
		}
		bytes = file.readAll();
	}
	if (bytes.isEmpty()) {
		DeliverFail(session, std::move(fail), u"Missing audio"_q);
		return;
	}
	if (gemini) {
		constexpr auto kMaxInlineAudio = 14 * 1024 * 1024;
		if (bytes.size() > kMaxInlineAudio) {
			DeliverFail(session, std::move(fail), u"Audio is too large for Gemini"_q);
			return;
		}
		const auto type = mime.trimmed().isEmpty()
			? u"application/octet-stream"_q
			: mime.trimmed();
		const auto model = VoiceModel(profile, profile.endpoint);
		auto generation = QJsonObject();
		if (model == u"gemini-3.8-flash"_q) {
			generation.insert(
				u"thinkingConfig"_q,
				QJsonObject{ { u"thinkingLevel"_q, u"LOW"_q } });
		} else {
			generation.insert(u"temperature"_q, 0);
		}
		const auto body = QJsonObject{
			{ u"contents"_q, QJsonArray{
				QJsonObject{
					{ u"parts"_q, QJsonArray{
						QJsonObject{
							{ u"text"_q, u"Transcribe the audio verbatim in its original language. Output ONLY the transcription text without speaker labels, introductions, or commentary."_q },
						},
						QJsonObject{
							{ u"inlineData"_q, QJsonObject{
								{ u"mimeType"_q, type },
								{ u"data"_q, QString::fromLatin1(bytes.toBase64()) },
							} },
						},
					} },
				},
			} },
			{ u"generationConfig"_q, generation },
		};
		auto &network = Network();
		ConfigureProxy(network);
		auto request = QNetworkRequest(QUrl(url));
		request.setHeader(
			QNetworkRequest::ContentTypeHeader,
			QVariant(u"application/json"_q));
		request.setTransferTimeout(kTranscribeTimeout);
		request.setRawHeader("Accept", "application/json");
		if (!profile.key.isEmpty()) {
			request.setRawHeader("x-goog-api-key", profile.key.toUtf8());
		}
		const auto reply = network.post(
			request,
			QJsonDocument(body).toJson(QJsonDocument::Compact));
		QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
			FinishReply(session, reply, GeminiTranscriptText, done, fail);
		});
		return;
	}
	const auto name = SafeFilename(filename.isEmpty()
		? QFileInfo(filepath).fileName()
		: filename);
	const auto type = mime.trimmed().isEmpty()
		? u"application/octet-stream"_q
		: mime.trimmed();
	auto multipart = new QHttpMultiPart(QHttpMultiPart::FormDataType);
	auto modelPart = QHttpPart();
	modelPart.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		QVariant(u"form-data; name=\"model\""_q));
	modelPart.setBody(VoiceModel(profile, url).toUtf8());
	multipart->append(modelPart);
	auto filePart = QHttpPart();
	filePart.setHeader(
		QNetworkRequest::ContentTypeHeader,
		QVariant(type));
	filePart.setHeader(
		QNetworkRequest::ContentDispositionHeader,
		QVariant(u"form-data; name=\"file\"; filename=\"%1\""_q.arg(name)));
	filePart.setBody(bytes);
	multipart->append(filePart);
	auto &network = Network();
	ConfigureProxy(network);
	auto request = QNetworkRequest(QUrl(url));
	request.setTransferTimeout(kTranscribeTimeout);
	ApplyAuth(request, profile.key);
	const auto reply = network.post(request, multipart);
	multipart->setParent(reply);
	QObject::connect(reply, &QNetworkReply::finished, reply, [=] {
		FinishReply(session, reply, TranscriptText, done, fail);
	});
}

} // namespace Entiny::AiClient
