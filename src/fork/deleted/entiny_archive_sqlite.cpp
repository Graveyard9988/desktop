#include "entiny/deleted/entiny_archive_sqlite.h"

#include <QtCore/QByteArray>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QStringList>

#include <gsl/gsl>
#include <sqlite3.h>

namespace Entiny::Archive {
namespace {

constexpr auto kMaxFile = 512 * 1024 * 1024;

[[nodiscard]] int Column(sqlite3_stmt *stmt, const char *name) {
	const auto count = sqlite3_column_count(stmt);
	for (auto i = 0; i != count; ++i) {
		if (!qstrcmp(sqlite3_column_name(stmt, i), name)) {
			return i;
		}
	}
	return -1;
}

[[nodiscard]] qint64 Int64(sqlite3_stmt *stmt, const char *name) {
	const auto i = Column(stmt, name);
	return (i < 0) ? 0 : sqlite3_column_int64(stmt, i);
}

[[nodiscard]] QString Text(sqlite3_stmt *stmt, const char *name) {
	const auto i = Column(stmt, name);
	if (i < 0) {
		return {};
	}
	const auto text = sqlite3_column_text(stmt, i);
	return text ? QString::fromUtf8(reinterpret_cast<const char*>(text)) : QString();
}

[[nodiscard]] QByteArray Blob(sqlite3_stmt *stmt, const char *name) {
	const auto i = Column(stmt, name);
	if (i < 0) {
		return {};
	}
	const auto bytes = sqlite3_column_blob(stmt, i);
	const auto size = sqlite3_column_bytes(stmt, i);
	return (bytes && size > 0)
		? QByteArray(static_cast<const char*>(bytes), size)
		: QByteArray();
}

[[nodiscard]] bool HasTable(sqlite3 *db, const char *name) {
	sqlite3_stmt *stmt = nullptr;
	if (sqlite3_prepare_v2(
			db,
			"SELECT 1 FROM sqlite_master WHERE type = 'table' AND name = ?",
			-1,
			&stmt,
			nullptr) != SQLITE_OK) {
		return false;
	}
	sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC);
	const auto found = (sqlite3_step(stmt) == SQLITE_ROW);
	sqlite3_finalize(stmt);
	return found;
}

[[nodiscard]] QByteArray ReadMedia(
		const QString &dbPath,
		const QString &mediaPath,
		const QString &mediaDir) {
	if (mediaPath.isEmpty()) {
		return {};
	}
	auto candidates = QStringList{ mediaPath };
	const auto dir = QFileInfo(dbPath).absolutePath();
	candidates.push_back(dir + '/' + mediaPath);
	candidates.push_back(dir + '/' + QFileInfo(mediaPath).fileName());
	if (!mediaDir.isEmpty()) {
		candidates.push_back(mediaDir + '/' + mediaPath);
		candidates.push_back(mediaDir + '/' + QFileInfo(mediaPath).fileName());
	}
	for (const auto &candidate : candidates) {
		auto file = QFile(candidate);
		if (!file.exists()
			|| file.size() <= 0
			|| file.size() > kMaxFile
			|| !file.open(QIODevice::ReadOnly)) {
			continue;
		}
		const auto bytes = file.readAll();
		if (bytes.size() == file.size()) {
			return bytes;
		}
	}
	return {};
}

[[nodiscard]] bool ReadTable(
		sqlite3 *db,
		const QString &dbPath,
		const char *table,
		bool edit,
		quint64 userId,
		QJsonArray &rows,
		base::flat_map<QString, QByteArray> &files,
		int &foreign,
		const QString &mediaDir) {
	const auto sql = QByteArray("SELECT * FROM ") + table;
	sqlite3_stmt *stmt = nullptr;
	if (sqlite3_prepare_v2(db, sql.constData(), -1, &stmt, nullptr) != SQLITE_OK) {
		return false;
	}
	while (sqlite3_step(stmt) == SQLITE_ROW) {
		const auto owner = quint64(Int64(stmt, "userId"));
		if (owner && owner != userId) {
			++foreign;
			continue;
		}
		const auto editDate = int(Int64(stmt, "editDate"));
		const auto date = (edit && editDate > 0) ? editDate : int(Int64(stmt, "date"));
		auto row = QJsonObject{
			{ u"dialog_id"_q, QString::number(Int64(stmt, "dialogId")) },
			{ u"msg_id"_q, int(Int64(stmt, "messageId")) },
			{ u"from_id"_q, QString::number(Int64(stmt, "fromId")) },
			{ u"date"_q, date },
			{ u"text"_q, Text(stmt, "text") },
		};
		const auto entities = Blob(stmt, "textEntities");
		if (!entities.isEmpty()) {
			row.insert(
				u"ayu_entities"_q,
				QString::fromLatin1(entities.toBase64()));
		}
		const auto mediaPath = Text(stmt, "mediaPath");
		if (!mediaPath.isEmpty()) {
			row.insert(u"media_path"_q, mediaPath);
			row.insert(u"media_name"_q, QFileInfo(mediaPath).fileName());
		}
		const auto media = ReadMedia(dbPath, mediaPath, mediaDir);
		if (!media.isEmpty()) {
			const auto key = u"files/"_q + QString::number(files.size());
			files.emplace(key, media);
			row.insert(u"file"_q, key);
		}
		rows.push_back(row);
	}
	sqlite3_finalize(stmt);
	return true;
}

} // namespace

bool LooksLikeSqlite(const QString &path) {
	auto file = QFile(path);
	if (!file.open(QIODevice::ReadOnly)) {
		return false;
	}
	return file.read(16).startsWith("SQLite format 3");
}

bool ReadAyuDatabase(
		const QString &path,
		quint64 userId,
		QJsonObject &json,
		base::flat_map<QString, QByteArray> &files,
		const QString &mediaDir) {
	sqlite3 *db = nullptr;
	const auto utf = path.toUtf8();
	if (sqlite3_open_v2(
			utf.constData(),
			&db,
			SQLITE_OPEN_READONLY,
			nullptr) != SQLITE_OK) {
		if (db) {
			sqlite3_close(db);
		}
		return false;
	}
	const auto close = gsl::finally([&] { sqlite3_close(db); });
	const auto deleted = HasTable(db, "DeletedMessage");
	const auto edits = HasTable(db, "EditedMessage");
	if (!deleted && !edits) {
		return false;
	}
	auto deletedRows = QJsonArray();
	auto editRows = QJsonArray();
	auto foreign = 0;
	if (deleted && !ReadTable(
			db,
			path,
			"DeletedMessage",
			false,
			userId,
			deletedRows,
			files,
			foreign,
			mediaDir)) {
		return false;
	}
	if (edits && !ReadTable(
			db,
			path,
			"EditedMessage",
			true,
			userId,
			editRows,
			files,
			foreign,
			mediaDir)) {
		return false;
	}
	if (deletedRows.isEmpty() && editRows.isEmpty() && foreign > 0) {
		return false;
	}
	json = QJsonObject{
		{ u"user_id"_q, QString::number(userId) },
		{ u"deleted"_q, deletedRows },
		{ u"edits"_q, editRows },
	};
	return true;
}

bool AyuMediaMissing(const QJsonObject &json) {
	const auto missing = [](const QJsonArray &rows) {
		for (const auto &value : rows) {
			const auto row = value.toObject();
			if (!row.value(u"media_path"_q).toString().isEmpty()
				&& row.value(u"file"_q).toString().isEmpty()) {
				return true;
			}
		}
		return false;
	};
	return missing(json.value(u"deleted"_q).toArray())
		|| missing(json.value(u"edits"_q).toArray());
}

} // namespace Entiny::Archive
