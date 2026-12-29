#pragma once

#include "base/basic_types.h"

#include <QtCore/QByteArray>
#include <QtCore/QJsonArray>
#include <QtCore/QString>

#include <optional>

namespace Main {
class Session;
} // namespace Main

namespace Entiny::AiClient {

enum class Task : int { Translate = 0, Compose = 1, Transcribe = 2, Summary = 3 };

struct Profile {
	QString name;
	QString endpoint;
	QString model;
	QString key;
};

[[nodiscard]] std::optional<Profile> ProfileFor(
	not_null<Main::Session*> session,
	Task task);
[[nodiscard]] QString CompletionsUrl(const QString &endpoint);
[[nodiscard]] QString TranscriptionsUrl(const QString &endpoint);
[[nodiscard]] bool EndpointAllowed(const QString &url);
void Chat(
	not_null<Main::Session*> session,
	const Profile &profile,
	const QJsonArray &messages,
	double temperature,
	Fn<void(QString text)> done,
	Fn<void(QString error)> fail);
void Transcribe(
	not_null<Main::Session*> session,
	const Profile &profile,
	const QString &filepath,
	const QByteArray &content,
	const QString &filename,
	const QString &mime,
	Fn<void(QString text)> done,
	Fn<void(QString error)> fail);

} // namespace Entiny::AiClient
