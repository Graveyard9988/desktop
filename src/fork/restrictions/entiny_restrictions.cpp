#include "entiny/restrictions/entiny_restrictions.h"

#include "base/base_file_utilities.h"
#include "core/file_utilities.h"
#include "core/file_location.h"
#include "main/main_session.h"
#include "entiny/vault/entiny_vault.h"
#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_media_types.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history_item.h"
#include "history/history.h"
#include "main/main_session.h"
#include "mtproto/core_types.h"
#include "platform/platform_file_utilities.h"
#include "ui/image/image.h"
#include "ui/image/image_location_factory.h"

#include <QtCore/QBuffer>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QDataStream>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QMimeDatabase>
#include <QtCore/QStandardPaths>
#include <QtGui/QImage>

#include <algorithm>
#include <cstring>
#include <limits>
#include <map>
#include <optional>
#include <vector>

namespace Entiny::Restrictions {
namespace {

QString OneTimeKey(const HistoryItem *item) {
	const auto id = item->fullId();
	return u"view_once_download_"_q
		+ QString::number(quint64(id.peer.value), 16)
		+ u'_' + QString::number(id.msg.bare, 16);
}

void RememberOneTimeCopy(const HistoryItem *item, const QString &name, QByteArray contents) {
	const auto info = QFileInfo(name);
	if (contents.isEmpty() || contents.size() > kMaxViewOnceResendBytes
		|| !info.isFile() || info.isSymLink() || info.size() != contents.size()) {
		return;
	}
	const auto session = &item->history()->session();
	auto prepare = Vault::PrepareWrite(session->local(), OneTimeKey(item));
	crl::async([weak = base::make_weak(session), prepare = std::move(prepare),
			name = info.fileName(), size = info.size(), modified = info.lastModified().toMSecsSinceEpoch(),
			contents = std::move(contents)] {
		auto bytes = QByteArray();
		auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
		stream.setVersion(QDataStream::Qt_5_1);
		stream << name << size << modified << QCryptographicHash::hash(contents, QCryptographicHash::Sha256);
		auto publish = prepare(std::move(bytes));
		crl::on_main([weak, publish = std::move(publish)] {
			if (weak.get()) {
				publish();
			}
		});
	});
}

} // namespace

constexpr auto kViewOnceVersion = quint32(1);
constexpr auto kMaxViewOnceKept = quint32(2000);

struct ViewOnceRecord {
	MsgId id = 0;
	TimeId date = 0;
	QByteArray message;
	QByteArray bytes;
};

struct ViewOnceStore {
	explicit ViewOnceStore(not_null<Main::Session*> session)
	: file(session, u"view_once_chat"_q, [this](QDataStream &stream) {
		auto count = quint32();
		for (const auto &[peer, records] : chats) {
			count += quint32(records.size());
		}
		stream << kViewOnceVersion << count;
		for (const auto &[peer, records] : chats) {
			for (const auto &[id, record] : records) {
				stream
					<< quint64(SerializePeerId(peer))
					<< qint64(record.id.bare)
					<< qint32(record.date)
					<< record.message
					<< record.bytes;
			}
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kViewOnceVersion || count > kMaxViewOnceKept * 64) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto peerSerialized = quint64();
			auto id = qint64();
			auto date = qint32();
			auto message = QByteArray();
			auto bytes = QByteArray();
			stream >> peerSerialized >> id >> date >> message >> bytes;
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			const auto peer = DeserializePeerId(peerSerialized);
			if (!peer || !IsServerMsgId(MsgId(id)) || message.isEmpty()) {
				continue;
			}
			chats[peer][MsgId(id)] = ViewOnceRecord{
				.id = MsgId(id),
				.date = TimeId(date),
				.message = std::move(message),
				.bytes = std::move(bytes),
			};
		}
	}

	void save() {
		file.changed();
		file.save();
	}

	Vault::File file;
	std::map<PeerId, std::map<MsgId, ViewOnceRecord>> chats;
};

[[nodiscard]] ViewOnceStore *ViewOnce(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<ViewOnceStore>(session)
		: nullptr;
}

[[nodiscard]] QByteArray SerializeMessage(const MTPMessage &message) {
	auto buffer = mtpBuffer();
	message.write(buffer);
	return QByteArray(
		reinterpret_cast<const char*>(buffer.constData()),
		int(buffer.size() * sizeof(mtpPrime)));
}

[[nodiscard]] std::optional<MTPMessage> DeserializeMessage(
		const QByteArray &bytes) {
	if (bytes.isEmpty() || (bytes.size() % int(sizeof(mtpPrime)))) {
		return std::nullopt;
	}
	auto buffer = mtpBuffer();
	buffer.resize(bytes.size() / int(sizeof(mtpPrime)));
	memcpy(buffer.data(), bytes.constData(), bytes.size());
	const auto from = buffer.constData();
	const auto end = from + buffer.size();
	auto message = MTPMessage();
	auto cursor = from;
	if (!message.read(cursor, end) || cursor != end) {
		return std::nullopt;
	}
	return message;
}

[[nodiscard]] QByteArray LoadedViewOnceBytes(const HistoryItem *item) {
	const auto media = item->media();
	if (!media) {
		return {};
	}
	if (const auto photo = media->photo()) {
		const auto view = photo->activeMediaView();
		if (!view || !view->loaded()) {
			return {};
		}
		auto bytes = view->imageBytes(Data::PhotoSize::Large);
		if (bytes.isEmpty()) {
			const auto image = view->image(Data::PhotoSize::Large);
			auto buffer = QBuffer(&bytes);
			if (!image || !buffer.open(QIODevice::WriteOnly)
				|| !image->original().save(&buffer, "JPG")) {
				return {};
			}
		}
		return (bytes.size() <= kMaxViewOnceResendBytes) ? bytes : QByteArray();
	} else if (const auto document = media->document()) {
		if (document->size > kMaxViewOnceResendBytes) {
			return {};
		}
		if (const auto view = document->activeMediaView()) {
			const auto bytes = view->bytes();
			if (!bytes.isEmpty() && bytes.size() <= kMaxViewOnceResendBytes) {
				return bytes;
			}
		}
		const auto &location = document->location(true);
		if (!location.accessEnable()) {
			return {};
		}
		auto bytes = QByteArray();
		if (location.size <= kMaxViewOnceResendBytes) {
			auto file = QFile(location.name());
			if (file.open(QIODevice::ReadOnly) && file.size() == location.size) {
				bytes = file.read(kMaxViewOnceResendBytes + 1);
				if (bytes.size() != location.size
					|| file.error() != QFileDevice::NoError) {
					bytes.clear();
				}
			}
		}
		location.accessDisable();
		return bytes;
	}
	return {};
}

void AttachViewOnceBytes(not_null<HistoryItem*> item, const QByteArray &bytes) {
	if (bytes.isEmpty()) {
		return;
	}
	const auto media = item->media();
	if (!media) {
		return;
	}
	if (const auto photo = media->photo()) {
		const auto view = photo->activeMediaView();
		if (view && view->loaded()) {
			return;
		}
		const auto image = QImage::fromData(bytes);
		if (image.isNull()) {
			return;
		}
		const auto large = Images::FromImageInMemory(image, "JPG", bytes);
		photo->updateImages({}, large, large, large, {}, {}, 0);
	} else if (const auto document = media->document()) {
		if (const auto view = document->activeMediaView();
			view && !view->bytes().isEmpty()) {
			return;
		}
		document->setDataAndCache(bytes);
	}
}

[[nodiscard]] bool HasViewOnceRecord(not_null<HistoryItem*> item) {
	auto *store = ViewOnce(&item->history()->session());
	if (!store) {
		return false;
	}
	const auto chat = store->chats.find(item->history()->peer->id);
	return chat != store->chats.end() && chat->second.contains(item->id);
}

bool CopyBypassed() {
	return Config::AllowProtectedCopy.current();
}

bool ScreenshotsAllowed() {
	return Config::AllowScreenshots.current();
}

bool AllowsCopy(const PeerData *peer) {
	return CopyBypassed() || peer->allowsForwarding();
}

bool IsCopyRestricted(const HistoryItem *item) {
	return item->forbidsForward() || !item->history()->peer->allowsForwarding();
}

bool ForbidsCopy(const HistoryItem *item) {
	return !CopyBypassed() && IsCopyRestricted(item);
}

bool KeepsViewOnce(const HistoryItem *item) {
	if (!Config::SaveViewOnce.current() || item->out()) {
		return false;
	}
	const auto media = item->media();
	return media && media->ttlSeconds();
}

ViewOnceCopy SavedOneTimeCopy(const HistoryItem *item) {
	const auto bytes = Vault::Read(item->history()->session().local(), OneTimeKey(item));
	auto stream = QDataStream(bytes);
	stream.setVersion(QDataStream::Qt_5_1);
	auto name = QString();
	auto size = qint64();
	auto modified = qint64();
	auto hash = QByteArray();
	stream >> name >> size >> modified >> hash;
	if (stream.status() != QDataStream::Ok || !stream.atEnd() || name.isEmpty()
		|| size <= 0 || size > kMaxViewOnceResendBytes || hash.size() != 32
		|| QFileInfo(name).fileName() != name) {
		return {};
	}
	const auto directory = QStandardPaths::writableLocation(QStandardPaths::DownloadLocation);
	if (directory.isEmpty()) {
		return {};
	}
	const auto info = QFileInfo(QDir(directory).filePath(name));
	return (info.isFile() && !info.isSymLink() && info.size() == size
		&& info.lastModified().toMSecsSinceEpoch() == modified)
		? ViewOnceCopy{ info.absoluteFilePath(), size, modified, std::move(hash) }
		: ViewOnceCopy();
}

void AutoSaveOneTimeCopy(const HistoryItem *item) {
	if (!Config::AutoSaveOneTime.current() || !KeepsViewOnce(item)) {
		return;
	}
	const auto media = item->media();
	if (!media->ttlSecondsSingleView()) {
		return;
	}
	const auto directory = QStandardPaths::writableLocation(
		QStandardPaths::DownloadLocation);
	if (directory.isEmpty() || !QDir().mkpath(directory)) {
		return;
	}
	auto name = QString();
	auto bytes = QByteArray();
	if (const auto photo = media->photo()) {
		const auto view = photo->activeMediaView();
		if (!view || !view->loaded()) {
			return;
		}
		bytes = view->imageBytes(Data::PhotoSize::Large);
		if (bytes.isEmpty()) {
			const auto image = view->image(Data::PhotoSize::Large);
			auto buffer = QBuffer(&bytes);
			if (!image || !buffer.open(QIODevice::WriteOnly)
				|| !image->original().save(&buffer, "JPG")) {
				return;
			}
		}
		name = filedialogDefaultName(u"photo"_q, u".jpg"_q, directory);
	} else if (const auto document = media->document()) {
		const auto filename = base::FileNameFromUserString(document->filename());
		if (filename.isEmpty()) {
			const auto suffix = QMimeDatabase().mimeTypeForName(
				document->mimeString()).preferredSuffix();
			name = filedialogDefaultName(
				u"media"_q,
				suffix.isEmpty() ? QString() : ('.' + suffix),
				directory);
		} else {
			name = filedialogNextFilename(filename, QString(), directory);
		}
		if (const auto view = document->activeMediaView()) {
			bytes = view->bytes();
		}
		if (bytes.isEmpty()) {
			const auto &location = document->location(true);
			if (!location.accessEnable()) {
				return;
			}
			if (location.size <= kMaxViewOnceResendBytes) {
				auto original = QFile(location.name());
				if (original.open(QIODevice::ReadOnly) && original.size() == location.size) {
					bytes = original.read(kMaxViewOnceResendBytes + 1);
					if (bytes.size() != location.size || original.error() != QFileDevice::NoError) {
						bytes.clear();
					}
				}
				original.close();
				location.accessDisable();
			} else {
				const auto copied = QFile::copy(location.name(), name);
				location.accessDisable();
				if (copied) {
					Platform::File::PostprocessDownloaded(name);
				}
				return;
			}
		}
	}
	if (bytes.isEmpty() || name.isEmpty()) {
		return;
	}
	auto file = QFile(name);
	if (!file.open(QIODevice::WriteOnly | QIODevice::NewOnly)) {
		return;
	}
	const auto written = file.write(bytes) == bytes.size() && file.flush();
	file.close();
	if (written) {
		Platform::File::PostprocessDownloaded(name);
		RememberOneTimeCopy(item, name, std::move(bytes));
	} else {
		file.remove();
	}
}

void RememberViewOnce(not_null<HistoryItem*> item, const MTPMessage &message) {
	if (!KeepsViewOnce(item) || !IsServerMsgId(item->id)) {
		return;
	}
	auto *store = ViewOnce(&item->history()->session());
	if (!store) {
		return;
	}
	auto &records = store->chats[item->history()->peer->id];
	if (records.size() >= kMaxViewOnceKept && !records.contains(item->id)) {
		records.erase(records.begin());
	}
	auto &record = records[item->id];
	record.id = item->id;
	record.date = item->date();
	record.message = SerializeMessage(message);
	if (record.bytes.isEmpty()) {
		record.bytes = LoadedViewOnceBytes(item);
	}
	store->save();
}

void RestoreViewOnceItem(not_null<HistoryItem*> item) {
	if (!Config::SaveViewOnce.current() || item->out()) {
		return;
	}
	auto *store = ViewOnce(&item->history()->session());
	if (!store) {
		return;
	}
	const auto chat = store->chats.find(item->history()->peer->id);
	if (chat == store->chats.end()) {
		return;
	}
	const auto i = chat->second.find(item->id);
	if (i == chat->second.end()) {
		return;
	}
	const auto media = item->media();
	if (!media || !media->ttlSeconds()) {
		if (const auto message = DeserializeMessage(i->second.message)) {
			message->match([&](const MTPDmessage &data) {
				if (const auto media = data.vmedia()) {
					item->entinySetMedia(*media);
				}
			}, [](const auto &) {
			});
			item->history()->owner().requestItemViewRefresh(item);
		}
	}
	if (i->second.bytes.isEmpty()) {
		i->second.bytes = LoadedViewOnceBytes(item);
		if (!i->second.bytes.isEmpty()) {
			store->save();
		}
	}
	AttachViewOnceBytes(item, i->second.bytes);
}

void RestoreViewOnce(not_null<History*> history) {
	if (!Config::SaveViewOnce.current()
		|| !history->session().entinyReady()
		|| (history->isEmpty()
			&& (!history->loadedAtTop() || !history->loadedAtBottom()))) {
		return;
	}
	auto *store = ViewOnce(&history->session());
	if (!store) {
		return;
	}
	const auto chat = store->chats.find(history->peer->id);
	if (chat == store->chats.end()) {
		return;
	}
	const auto minDate = (!history->loadedAtTop() && history->minMsgId())
		? [&] {
			if (const auto item = history->owner().message(
					history->peer,
					history->minMsgId())) {
				return item->date();
			}
			return TimeId(0);
		}()
		: TimeId(0);
	const auto maxDate = (!history->loadedAtBottom() && history->maxMsgId())
		? [&] {
			if (const auto item = history->owner().message(
					history->peer,
					history->maxMsgId())) {
				return item->date();
			}
			return std::numeric_limits<TimeId>::max();
		}()
		: std::numeric_limits<TimeId>::max();
	auto pending = std::vector<not_null<HistoryItem*>>();
	for (auto &[id, record] : chat->second) {
		if (record.date < minDate
			|| (!history->loadedAtBottom() && record.date >= maxDate)) {
			continue;
		}
		auto item = history->owner().message(history->peer, id);
		if (!item) {
			const auto message = DeserializeMessage(record.message);
			if (!message) {
				continue;
			}
			item = history->addNewMessage(
				id,
				*message,
				MessageFlags(),
				NewMessageType::Existing);
		}
		if (!item) {
			continue;
		}
		RestoreViewOnceItem(item);
		if (!item->mainView() && item->isHistoryEntry()) {
			pending.push_back(item);
		}
	}
	ranges::sort(pending, ranges::less{}, &HistoryItem::id);
	for (const auto &item : pending) {
		history->entinyInsertKept(item);
	}
}

void KeepDeletedViewOnce(std::vector<not_null<HistoryItem*>> &items) {
	if (!Config::SaveViewOnce.current() || items.empty()) {
		return;
	}
	auto kept = std::vector<not_null<HistoryItem*>>();
	kept.reserve(items.size());
	for (const auto &item : items) {
		if (KeepsViewOnce(item) || HasViewOnceRecord(item)) {
			RestoreViewOnceItem(item);
			kept.push_back(item);
		}
	}
	if (kept.empty()) {
		return;
	}
	items.erase(std::remove_if(items.begin(), items.end(), [&](
			not_null<HistoryItem*> item) {
		return std::find(kept.begin(), kept.end(), item) != kept.end();
	}), items.end());
}

std::optional<MTPMessage> SavedViewOnceMessage(
		not_null<Main::Session*> session,
		PeerId peer,
		MsgId id) {
	if (!Config::SaveViewOnce.current()) {
		return std::nullopt;
	}
	auto *store = ViewOnce(session);
	if (!store) {
		return std::nullopt;
	}
	const auto chat = store->chats.find(peer);
	if (chat == store->chats.end()) {
		return std::nullopt;
	}
	const auto i = chat->second.find(id);
	if (i == chat->second.end()) {
		return std::nullopt;
	}
	return DeserializeMessage(i->second.message);
}

std::vector<MsgId> SavedViewOnceIds(
		not_null<Main::Session*> session,
		PeerId peer) {
	auto result = std::vector<MsgId>();
	if (!Config::SaveViewOnce.current()) {
		return result;
	}
	auto *store = ViewOnce(session);
	if (!store) {
		return result;
	}
	const auto chat = store->chats.find(peer);
	if (chat == store->chats.end()) {
		return result;
	}
	result.reserve(chat->second.size());
	for (const auto &[id, record] : chat->second) {
		result.push_back(id);
	}
	return result;
}

} // namespace Entiny::Restrictions
