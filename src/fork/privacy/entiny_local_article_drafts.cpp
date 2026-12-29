#include "entiny/privacy/entiny_local_article_drafts.h"

#include "base/unixtime.h"
#include "data/data_document.h"
#include "data/data_drafts.h"
#include "data/data_peer_id.h"
#include "data/data_photo.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "iv/iv_rich_message_serializer.h"
#include "iv/iv_rich_page.h"
#include "main/main_session.h"
#include "mtproto/core_types.h"

#include <cstring>
#include <map>
#include <optional>

namespace Entiny::LocalArticleDrafts {
namespace {

constexpr auto kVersion = quint32(1);
constexpr auto kMaxDrafts = quint32(10000);

struct Key {
	PeerId peerId;
	MsgId topicRootId;
	PeerId monoforumPeerId;

	friend inline constexpr auto operator<=>(const Key &, const Key &) = default;
};

struct Entry {
	TimeId date = 0;
	QByteArray bytes;
};

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"local_article_drafts"_q, [this](QDataStream &stream) {
		stream << kVersion << quint32(entries.size());
		for (const auto &[key, entry] : entries) {
			stream << quint64(SerializePeerId(key.peerId))
				<< qint64(key.topicRootId.bare)
				<< quint64(SerializePeerId(key.monoforumPeerId))
				<< qint32(entry.date)
				<< entry.bytes;
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if (version != kVersion || count > kMaxDrafts) {
			return;
		}
		for (auto i = quint32(); i != count; ++i) {
			auto peerSerialized = quint64();
			auto topic = qint64();
			auto monoforumSerialized = quint64();
			auto date = qint32();
			auto bytes = QByteArray();
			stream >> peerSerialized >> topic >> monoforumSerialized >> date >> bytes;
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			const auto peerId = DeserializePeerId(peerSerialized);
			if (!peerId || bytes.isEmpty()) {
				continue;
			}
			entries.emplace(
				Key{
					peerId,
					MsgId(topic),
					DeserializePeerId(monoforumSerialized),
				},
				Entry{ TimeId(date), bytes });
		}
	}

	void save() {
		file.changed();
		file.save();
	}

	std::map<Key, Entry> entries;
	Vault::File file;
};

[[nodiscard]] Store *Find(not_null<Main::Session*> session) {
	return session->entinyReady()
		? &Vault::ForSession<Store>(session)
		: Vault::FindForSession<Store>(session);
}

[[nodiscard]] Key MakeKey(
		not_null<History*> history,
		MsgId topicRootId,
		PeerId monoforumPeerId) {
	return {
		history->peer->id,
		topicRootId,
		monoforumPeerId,
	};
}

[[nodiscard]] QByteArray SerializeInput(const MTPInputRichMessage &value) {
	auto buffer = mtpBuffer();
	value.write(buffer);
	return QByteArray(
		reinterpret_cast<const char*>(buffer.constData()),
		int(buffer.size() * sizeof(mtpPrime)));
}

[[nodiscard]] std::optional<MTPInputRichMessage> DeserializeInput(
		const QByteArray &bytes) {
	if (bytes.isEmpty() || (bytes.size() % int(sizeof(mtpPrime)))) {
		return std::nullopt;
	}
	auto buffer = mtpBuffer();
	buffer.resize(bytes.size() / int(sizeof(mtpPrime)));
	memcpy(buffer.data(), bytes.constData(), bytes.size());
	const auto from = buffer.constData();
	const auto end = from + buffer.size();
	auto input = MTPInputRichMessage();
	auto cursor = from;
	if (!input.read(cursor, end) || cursor != end) {
		return std::nullopt;
	}
	return input;
}

void RememberInputMedia(
		not_null<Main::Session*> session,
		const MTPDinputRichMessage &data,
		QVector<MTPPhoto> &photos,
		QVector<MTPDocument> &documents) {
	if (const auto list = data.vphotos()) {
		for (const auto &photo : list->v) {
			photo.match([&](const MTPDinputPhoto &fields) {
				const auto parsed = session->data().photo(fields.vid().v);
				if (!parsed->date()) {
					parsed->setRemoteLocation(
						0,
						fields.vaccess_hash().v,
						fields.vfile_reference().v);
				}
				photos.push_back(MTP_photoEmpty(fields.vid()));
			}, [](const auto &) {
			});
		}
	}
	if (const auto list = data.vdocuments()) {
		for (const auto &document : list->v) {
			document.match([&](const MTPDinputDocument &fields) {
				const auto parsed = session->data().document(fields.vid().v);
				if (parsed->isNull()) {
					parsed->setRemoteLocation(
						0,
						fields.vaccess_hash().v,
						fields.vfile_reference().v);
				}
				documents.push_back(MTP_documentEmpty(fields.vid()));
			}, [](const auto &) {
			});
		}
	}
}

[[nodiscard]] std::shared_ptr<const Iv::RichPage> ParseStored(
		not_null<Main::Session*> session,
		const QByteArray &bytes) {
	const auto input = DeserializeInput(bytes);
	if (!input) {
		return nullptr;
	}
	return input->match([&](const MTPDinputRichMessage &data)
	-> std::shared_ptr<const Iv::RichPage> {
		auto photos = QVector<MTPPhoto>();
		auto documents = QVector<MTPDocument>();
		RememberInputMedia(session, data, photos, documents);
		auto flags = MTPDrichMessage::Flags();
		if (data.is_rtl()) {
			flags |= MTPDrichMessage::Flag::f_rtl;
		}
		return Iv::ParseRichPage(
			session,
			MTP_richMessage(
				MTP_flags(flags),
				data.vblocks(),
				MTP_vector<MTPPhoto>(std::move(photos)),
				MTP_vector<MTPDocument>(std::move(documents))));
	}, [](const auto &) {
		return std::shared_ptr<const Iv::RichPage>();
	});
}

void ApplyEntry(
		not_null<History*> history,
		MsgId topicRootId,
		PeerId monoforumPeerId,
		const Entry &entry) {
	const auto session = &history->peer->session();
	const auto page = ParseStored(session, entry.bytes);
	if (!page) {
		return;
	}
	const auto existing = history->cloudDraft(topicRootId, monoforumPeerId);
	if (existing
		&& existing->hasRichMessage()
		&& existing->date >= entry.date) {
		return;
	}
	auto draft = std::make_unique<Data::Draft>(
		TextWithTags(),
		FullReplyTo{
			.topicRootId = topicRootId,
			.monoforumPeerId = monoforumPeerId,
		},
		SuggestOptions(),
		MessageCursor(),
		Data::WebPageDraft());
	draft->date = entry.date ? entry.date : base::unixtime::now();
	draft->richMessage = page;
	draft->richMessageSummary = Iv::FlattenRichPageSummary(page);
	history->setCloudDraft(std::move(draft));
	history->applyCloudDraft(topicRootId, monoforumPeerId);
}

} // namespace

void Sync(
		not_null<History*> history,
		MsgId topicRootId,
		PeerId monoforumPeerId) {
	if (!Config::NoCloudDrafts.current()) {
		return;
	}
	const auto session = &history->peer->session();
	if (!session->entinyReady()) {
		return;
	}
	const auto draft = history->cloudDraft(topicRootId, monoforumPeerId);
	if (!draft || !draft->hasRichMessage()) {
		Clear(history, topicRootId, monoforumPeerId);
		return;
	}
	const auto serialized = Iv::SerializeInputRichMessage(
		session,
		*draft->richMessage,
		Iv::SerializeInputRichMessageMode::Draft);
	if (serialized.status != Iv::SerializeInputRichMessageStatus::Success
		|| !serialized.value) {
		return;
	}
	auto &store = Vault::ForSession<Store>(session);
	store.entries[MakeKey(history, topicRootId, monoforumPeerId)] = {
		draft->date ? draft->date : base::unixtime::now(),
		SerializeInput(*serialized.value),
	};
	store.save();
}

void Clear(
		not_null<History*> history,
		MsgId topicRootId,
		PeerId monoforumPeerId) {
	const auto session = &history->peer->session();
	if (!session->entinyReady()) {
		return;
	}
	const auto store = Find(session);
	if (!store) {
		return;
	}
	if (store->entries.erase(MakeKey(history, topicRootId, monoforumPeerId))) {
		store->save();
	}
}

void RestoreHistory(not_null<History*> history) {
	if (!Config::NoCloudDrafts.current()) {
		return;
	}
	const auto session = &history->peer->session();
	if (!session->entinyReady()) {
		return;
	}
	const auto store = Find(session);
	if (!store) {
		return;
	}
	for (const auto &[key, entry] : store->entries) {
		if (key.peerId == history->peer->id) {
			ApplyEntry(
				history,
				key.topicRootId,
				key.monoforumPeerId,
				entry);
		}
	}
}

bool KeepLocal(
		not_null<History*> history,
		MsgId topicRootId,
		PeerId monoforumPeerId,
		TimeId date) {
	if (!Config::NoCloudDrafts.current()) {
		return false;
	}
	const auto session = &history->peer->session();
	if (!session->entinyReady()) {
		return false;
	}
	const auto store = Find(session);
	if (!store) {
		return false;
	}
	const auto i = store->entries.find(
		MakeKey(history, topicRootId, monoforumPeerId));
	if (i == end(store->entries) || i->second.date < date) {
		return false;
	}
	ApplyEntry(history, topicRootId, monoforumPeerId, i->second);
	return true;
}

} // namespace Entiny::LocalArticleDrafts
