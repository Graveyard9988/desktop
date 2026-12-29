#include "entiny/deleted/entiny_archive.h"
#include "data/data_user.h"

#include "entiny/deleted/entiny_archive_media.h"
#include "entiny/deleted/entiny_archive_sqlite.h"

#include "base/timer.h"
#include "base/unixtime.h"
#include "base/zlib_help.h"
#include "core/file_utilities.h"
#include "main/main_session.h"
#include "mainwindow.h"
#include "api/api_text_entities.h"
#include "data/data_document.h"
#include "data/data_media_types.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "entiny/vault/entiny_vault.h"
#include "entiny/config/entiny_config.h"
#include "entiny/deleted/entiny_burn.h"
#include "entiny/deleted/entiny_archive_rules.h"
#include "entiny/edits/entiny_local_edit.h"
#include "entiny/edits/entiny_edits.h"
#include "entiny/restrictions/entiny_restrictions.h"
#include "entiny/vault/entiny_vault_file.h"
#include "history/history.h"
#include "history/history_item.h"
#include "mtproto/core_types.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "storage/storage_folder_archive.h"
#include "ui/boxes/confirm_box.h"
#include "ui/layers/generic_box.h"
#include "ui/text/format_values.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "ui/widgets/menu/menu_add_action_callback.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonArray>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtCore/QTemporaryDir>

#include <minizip/unzip.h>

#include <algorithm>
#include <cstring>
#include <optional>
#include <limits>
#include <map>
#include <mutex>
#include <chrono>
#include <set>

#include <range/v3/view/reverse.hpp>
#include <rpl/event_stream.h>

namespace Entiny::Archive {
namespace {

constexpr auto kVersion = quint32(2);
const auto kRecentName = u"deleted_recent"_q;
const auto kRetentionKey = u"archive_retention_days"_q;
rpl::event_stream<> RetentionChanged;
std::mutex ClockMutex;
TimeId ServerSample = 0;
std::chrono::steady_clock::time_point SampleTaken;

TimeId ServerNow() {
	const auto lock = std::lock_guard(ClockMutex);
	const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
		std::chrono::steady_clock::now() - SampleTaken);
	return (ServerSample > 0 && elapsed >= std::chrono::seconds(0)
		&& elapsed < std::chrono::minutes(15))
		? ServerSample + TimeId(elapsed.count())
		: 0;
}
constexpr auto kRecentWriteDelay = 60 * crl::time(1000);
constexpr auto kMaxStored = 2000;
constexpr auto kMaxRecent = 1024;
constexpr auto kRecentAge = 7 * 24 * 60 * 60;
constexpr auto kMaxRecentText = 4096;
constexpr auto kPageSize = 200;
constexpr auto kSearchDelay = crl::time(200);

struct Record {
	MsgId id = 0;
	TimeId date = 0;
	TimeId deleted = 0;
	QString author;
	QString media;
	TextWithEntities text;
	bool copyRestricted = false;
};

class Chat final {
public:
	Chat(not_null<::Main::Session*> session, PeerId peer, bool removed,
		Fn<std::optional<std::vector<Record>>()> read = nullptr);
	static std::optional<std::vector<Record>> Decode(const std::optional<QByteArray> &bytes);

	[[nodiscard]] bool valid() const { return _valid; }

	[[nodiscard]] const std::vector<Record> &records() const;
	void add(Record record);
	void erase(MsgId id);
	void clear();
	void prune(TimeId cutoff);
	void save();
	[[nodiscard]] bool copyRestricted(const Record &record) const;
	[[nodiscard]] bool canCopy(const Record &record) const;
	[[nodiscard]] bool hasMedia(MsgId id) const;
	void saveMedia(not_null<QWidget*> parent, MsgId id) const;

private:
	void forgetMedia(MsgId id);

	const not_null<Main::Session*> _session;
	const PeerId _peer;
	const bool _removed;

	bool _valid = false;
	std::vector<Record> _records;
	::Entiny::Vault::File _file;

};

Chat::Chat(
		not_null<::Main::Session*> session,
		PeerId peer,
		bool removed,
		Fn<std::optional<std::vector<Record>>()> read)
: _session(session)
, _peer(peer)
, _removed(removed)
, _file(
	session,
	((removed ? u"removed_"_q : u"deleted_"_q)
		+ QString::number(quint64(peer.value), 16)),
	[=](QDataStream &stream) {
		stream << kVersion << quint32(_records.size());
		for (const auto &record : _records) {
			stream
				<< qint64(record.id.bare)
				<< qint32(record.date)
				<< qint32(record.deleted)
				<< record.author
				<< record.media;
			::Entiny::Vault::WriteText(stream, record.text);
			stream << record.copyRestricted;
		}
	}) {
	auto parsed = read ? read() : Decode(_file.readChecked());
	_valid = parsed.has_value();
	if (parsed) {
		_records = std::move(*parsed);
	}
}

const std::vector<Record> &Chat::records() const {
	return _records;
}

void Chat::add(Record record) {
	if (!_valid) {
		return;
	}
	std::erase_if(_records, [&](const Record &old) {
		return old.id == record.id;
	});
	if (_records.size() >= kMaxStored) {
		forgetMedia(_records.front().id);
		_records.erase(_records.begin());
	}
	_records.push_back(std::move(record));
	_file.changed();
}

void Chat::erase(MsgId id) {
	if (!_valid) {
		return;
	}
	forgetMedia(id);
	if (std::erase_if(_records, [=](const Record &record) {
		return record.id == id;
	})) {
		_file.changed();
	}
}

void Chat::clear() {
	if (!_valid) {
		return;
	}
	for (const auto &record : _records) {
		forgetMedia(record.id);
	}
	_records.clear();
	_file.changed();
}

void Chat::prune(TimeId cutoff) {
	if (!_valid) {
		return;
	}
	const auto removed = std::erase_if(_records, [&](const Record &record) {
		if (!record.deleted || record.deleted >= cutoff) {
			return false;
		}
		forgetMedia(record.id);
		return true;
	});
	if (!removed) {
		return;
	}
	if (_records.empty()) {
		_file.clear(true);
	} else {
		_file.changed();
		_file.save();
	}
}

void Chat::save() {
	_file.save();
}

bool Chat::copyRestricted(const Record &record) const {
	const auto peer = _session->data().peerLoaded(_peer);
	return record.copyRestricted || !peer || !peer->allowsForwarding();
}

bool Chat::canCopy(const Record &record) const {
	return Restrictions::CopyBypassed() || !copyRestricted(record);
}

bool Chat::hasMedia(MsgId id) const {
	return ArchiveMedia::Has(_session, FullMsgId(_peer, id), _removed);
}

void Chat::saveMedia(not_null<QWidget*> parent, MsgId id) const {
	ArchiveMedia::Save(parent, _session, FullMsgId(_peer, id), _removed);
}

void Chat::forgetMedia(MsgId id) {
	ArchiveMedia::Forget(_session, FullMsgId(_peer, id), _removed);
}

std::optional<std::vector<Record>> Chat::Decode(const std::optional<QByteArray> &bytes) {
	if (!bytes) {
		return std::nullopt;
	} else if (bytes->isEmpty()) {
		return std::vector<Record>();
	}
	auto stream = QDataStream(*bytes);
	stream.setVersion(QDataStream::Qt_5_1);
	auto version = quint32();
	auto count = quint32();
	stream >> version >> count;
	if ((version != 1 && version != kVersion) || count > kMaxStored) {
		return std::nullopt;
	}
	auto records = std::vector<Record>();
	auto ids = std::set<MsgId>();
	for (auto i = quint32(); i != count; ++i) {
		auto id = qint64();
		auto record = Record();
		stream >> id >> record.date >> record.deleted >> record.author >> record.media;
		record.text = Vault::ReadText(stream);
		if (version == kVersion) {
			stream >> record.copyRestricted;
		} else {
			record.copyRestricted = true;
		}
		record.id = id;
		if (stream.status() != QDataStream::Ok || !IsServerMsgId(record.id)
			|| !ids.insert(record.id).second) {
			return std::nullopt;
		}
		records.push_back(std::move(record));
	}
	if (stream.status() != QDataStream::Ok || !stream.atEnd()) {
		return std::nullopt;
	}
	return records;
}

class Store final {
public:
	explicit Store(not_null<::Main::Session*> session, bool removed = false);

	[[nodiscard]] Chat &chat(PeerId peer);
	void visit(Fn<void(PeerId, Chat&)> callback, Fn<void()> done);
	void save();

private:
	const not_null<::Main::Session*> _session;
	const bool _removed;
	base::flat_map<PeerId, std::unique_ptr<Chat>> _chats;

};

Store::Store(not_null<::Main::Session*> session, bool removed)
: _session(session)
, _removed(removed) {
}

Chat &Store::chat(PeerId peer) {
	auto i = _chats.find(peer);
	if (i == end(_chats)) {
		i = _chats.emplace(
			peer,
			std::make_unique<Chat>(_session, peer, _removed)).first;
	}
	return *i->second;
}

void Store::visit(Fn<void(PeerId, Chat&)> callback, Fn<void()> done) {
	auto cached = std::vector<PeerId>();
	for (const auto &[peer, chat] : _chats) {
		cached.push_back(peer);
	}
	Vault::WalkPeerFiles(_session, _removed ? u"removed_"_q : u"deleted_"_q, std::move(cached),
		[this, callback = std::move(callback)](PeerId peer, std::optional<QByteArray> bytes) -> Fn<void()> {
			return [this, callback, peer, parsed = Chat::Decode(bytes)]() mutable {
				if (const auto i = _chats.find(peer); i != _chats.end()) {
					callback(peer, *i->second);
				} else if (parsed && !parsed->empty()) {
					auto archived = Chat(_session, peer, _removed, [&] { return std::move(parsed); });
					callback(peer, archived);
				}
			};
		}, std::move(done));
}

void Store::save() {
	for (const auto &[peer, chat] : _chats) {
		chat->save();
	}
}

struct RemovedStore {
	explicit RemovedStore(not_null<Main::Session*> session)
	: records(session, true)
	, index(session, u"removed_chats"_q, [this](QDataStream &stream) {
		stream << kVersion;
		for (const auto &[id, title] : names) {
			stream << SerializePeerId(id) << title;
		}
	}) {
		const auto bytes = index.readChecked();
		if (!bytes || bytes->isEmpty()) {
			indexValid = bytes.has_value();
			return;
		}
		auto stream = QDataStream(*bytes);
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		stream >> version;
		auto loaded = base::flat_map<PeerId, QString>();
		while (version == kVersion && !stream.atEnd()) {
			auto id = quint64();
			auto title = QString();
			stream >> id >> title;
			if (!id || stream.status() != QDataStream::Ok
				|| !loaded.emplace(DeserializePeerId(id), std::move(title)).second) {
				return;
			}
		}
		indexValid = (version == kVersion) && stream.status() == QDataStream::Ok && stream.atEnd();
		if (indexValid) {
			names = std::move(loaded);
		}
	}

	void save() {
		records.save();
		index.save();
	}

	bool indexValid = false;
	base::flat_map<PeerId, QString> names;
	Store records;
	Vault::File index;
};

enum class EntryType {
	Deleted,
	Removed,
	Edit,
};

struct ArchiveEntry {
	EntryType type;
	FullMsgId id;
	QString chat;
	const Record &record;
	bool copyRestricted;
};

void VisitArchive(
		not_null<Main::Session*> session,
		Fn<void(const ArchiveEntry&)> callback,
		Fn<void()> done) {
	const auto name = [=](PeerId id) {
		const auto peer = session->data().peerLoaded(id);
		return peer ? peer->name() : QString::number(quint64(id.value));
	};
	auto &removed = Vault::ForSession<RemovedStore>(session);
	const auto visit = [=, &removed](EntryType type) {
		return [=, &removed](PeerId peer, const Chat &chat) {
			const auto title = removed.names.find(peer);
			const auto label = (type == EntryType::Removed && title != removed.names.end())
				? title->second : name(peer);
			for (const auto &record : chat.records()) {
				callback({ type, FullMsgId(peer, record.id), label, record, chat.copyRestricted(record) });
			}
		};
	};
	const auto visitEdits = [=] {
		Edits::VisitArchive(session, [=](FullMsgId id, const Edits::Version &version) {
			const auto item = session->data().message(id);
			const auto restricted = !item || Restrictions::IsCopyRestricted(item);
			const auto record = Record{
				.id = id.msg,
				.date = version.date,
				.author = item ? item->from()->name() : QString(),
				.text = version.text,
				.copyRestricted = restricted,
			};
			callback({ EntryType::Edit, id, name(id.peer), record, restricted });
		}, done);
	};
	Vault::ForSession<Store>(session).visit(visit(EntryType::Deleted), [=, &removed] {
		removed.records.visit(visit(EntryType::Removed), visitEdits);
	});
}

[[nodiscard]] FullMsgId RecentKey(FullMsgId id) {
	return peerIsChannel(id.peer) ? id : FullMsgId(PeerId(), id.msg);
}

constexpr auto kRecentVersion = quint32(3);

struct RecentEntry {
	FullMsgId id;
	PeerId sender;
	Record record;
};

class Recent final : public base::has_weak_ptr {
public:
	explicit Recent(not_null<Main::Session*> session);

	[[nodiscard]] bool accepts(FullMsgId id, TimeId date) const;
	void remember(RecentEntry entry);
	void forget(FullMsgId id);
	void forgetPeer(PeerId peer);
	[[nodiscard]] std::optional<RecentEntry> take(FullMsgId id);
	[[nodiscard]] std::optional<RecentEntry> peek(FullMsgId id) const;
	void save();

private:
	using Entries = std::map<FullMsgId, RecentEntry>;
	using DateKey = std::pair<TimeId, FullMsgId>;

	void insert(RecentEntry entry);
	void erase(Entries::iterator i, bool invalidate = true);
	void flushAsync();
	[[nodiscard]] static QByteArray Serialize(const Entries &entries);

	const Storage::Account &_local;
	Entries _entries;
	std::set<DateKey> _dates;
	base::Timer _timer;
	uint64 _revision = 0;
	bool _dirty = false;
	bool _pending = false;
	bool _valid = false;
	rpl::lifetime _lifetime;
};

Recent::Recent(not_null<Main::Session*> session)
: _local(session->local())
, _timer([this] { flushAsync(); }) {
	const auto bytes = Vault::ReadChecked(_local, kRecentName);
	if (bytes && bytes->isEmpty()) {
		_valid = true;
	} else if (bytes) {
		auto stream = QDataStream(*bytes);
		stream.setVersion(QDataStream::Qt_5_1);
		auto version = quint32();
		auto count = quint32();
		stream >> version >> count;
		if ((version >= 1 && version <= kRecentVersion) && count <= kMaxRecent) {
			auto loaded = std::vector<RecentEntry>();
			auto ids = std::set<FullMsgId>();
			for (auto i = quint32(); i != count; ++i) {
				auto peer = quint64();
				auto message = qint64();
				auto entry = RecentEntry();
				stream >> peer >> message >> entry.record.date
					>> entry.record.author >> entry.record.media >> entry.record.text.text;
				if (version >= kVersion) {
					stream >> entry.record.copyRestricted;
				} else {
					entry.record.copyRestricted = true;
				}
				if (version >= kRecentVersion) {
					auto sender = quint64();
					stream >> sender;
					entry.sender = DeserializePeerId(sender);
				}
				if (stream.status() != QDataStream::Ok || !peer || !IsServerMsgId(MsgId(message))) {
					break;
				}
				entry.id = FullMsgId(DeserializePeerId(peer), MsgId(message));
				entry.record.id = entry.id.msg;
				if (!ids.insert(RecentKey(entry.id)).second) {
					break;
				}
				loaded.push_back(std::move(entry));
			}
			_valid = loaded.size() == count && stream.status() == QDataStream::Ok && stream.atEnd();
			if (_valid) {
				const auto now = ServerNow();
				for (auto &entry : loaded) {
					if (!now || entry.record.date >= now - kRecentAge) {
						insert(std::move(entry));
					}
				}
			}
		}
	}
	Config::KeepDeletedMessages.changes() | rpl::on_next([=] {
		if (!Config::KeepDeletedMessages.current()) {
			_entries.clear();
			_dates.clear();
			_timer.cancel();
			++_revision;
			_dirty = false;
			_pending = false;
			_valid = true;
		}
	}, _lifetime);
}

QByteArray Recent::Serialize(const Entries &entries) {
	auto bytes = QByteArray();
	auto stream = QDataStream(&bytes, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	const auto withSender = std::any_of(entries.begin(), entries.end(), [](const auto &pair) {
		return pair.second.sender != PeerId();
	});
	stream << (withSender ? kRecentVersion : kVersion) << quint32(entries.size());
	for (const auto &[key, entry] : entries) {
		const auto &[id, sender, record] = entry;
		stream
			<< SerializePeerId(id.peer)
			<< qint64(id.msg.bare)
			<< qint32(record.date)
			<< record.author
			<< record.media
			<< record.text.text
			<< record.copyRestricted;
		if (withSender) {
			stream << SerializePeerId(sender);
		}
	}
	return bytes;
}

void Recent::insert(RecentEntry entry) {
	const auto key = RecentKey(entry.id);
	if (const auto i = _entries.find(key); i != _entries.end()) {
		_dates.erase(DateKey(i->second.record.date, key));
	}
	_dates.emplace(entry.record.date, key);
	_entries.insert_or_assign(key, std::move(entry));
}

bool Recent::accepts(FullMsgId id, TimeId date) const {
	const auto key = RecentKey(id);
	return _valid && (_entries.size() < kMaxRecent
		|| _entries.contains(key)
		|| DateKey(date, key) > *_dates.begin());
}

void Recent::remember(RecentEntry entry) {
	if (_entries.size() == kMaxRecent && !_entries.contains(RecentKey(entry.id))) {
		erase(_entries.find(_dates.begin()->second), false);
	}
	insert(std::move(entry));
	_dirty = true;
	if (!_timer.isActive()) {
		_timer.callOnce(kRecentWriteDelay);
	}
}

void Recent::erase(Entries::iterator i, bool invalidate) {
	_dates.erase(DateKey(i->second.record.date, i->first));
	_entries.erase(i);
	if (invalidate) {
		++_revision;
	}
	_dirty = true;
	if (!_timer.isActive()) {
		_timer.callOnce(kRecentWriteDelay);
	}
}

void Recent::forget(FullMsgId id) {
	if (const auto i = _entries.find(RecentKey(id)); i != _entries.end()) {
		erase(i);
	}
}

void Recent::forgetPeer(PeerId peer) {
	for (auto i = _entries.begin(); i != _entries.end();) {
		if (i->second.id.peer == peer) {
			erase(i++);
		} else {
			++i;
		}
	}
	if (_dirty) {
		flushAsync();
	}
}

std::optional<RecentEntry> Recent::take(FullMsgId id) {
	const auto i = _entries.find(RecentKey(id));
	if (i == _entries.end()) {
		return std::nullopt;
	}
	auto result = i->second;
	erase(i);
	return result;
}

std::optional<RecentEntry> Recent::peek(FullMsgId id) const {
	const auto i = _entries.find(RecentKey(id));
	return (i == _entries.end())
		? std::nullopt
		: std::optional<RecentEntry>(i->second);
}

void Recent::flushAsync() {
	if (!_dirty) {
		return;
	}
	_dirty = false;
	_pending = true;
	const auto revision = ++_revision;
	auto prepare = Vault::PrepareWrite(_local, kRecentName);
	crl::async([weak = base::make_weak(this), entries = _entries,
			revision, prepare = std::move(prepare)] {
		auto publish = prepare(Serialize(entries));
		crl::on_main([weak, revision, publish = std::move(publish)] {
			if (const auto strong = weak.get(); strong && strong->_revision == revision) {
				publish();
				strong->_pending = false;
			}
		});
	});
}

void Recent::save() {
	if (_dirty || _pending) {
		Vault::Write(_local, kRecentName, Serialize(_entries));
	}
}

[[nodiscard]] Chat &For(not_null<PeerData*> peer) {
	return ::Entiny::Vault::ForSession<Store>(&peer->session()).chat(
		peer->id);
}

[[nodiscard]] QString Describe(not_null<HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return QString();
	}
	const auto document = media->webpage() ? nullptr : media->document();
	if (document && !document->filename().isEmpty()) {
		return document->filename()
			+ u", "_q
			+ ::Ui::FormatSizeText(document->size);
	} else if (item->originalText().empty()) {
		return media->notificationText().text;
	}
	return media->photo() ? tr::lng_in_dlg_photo(tr::now) : QString();
}

void ArchiveBox(
		not_null<::Ui::GenericBox*> box,
		not_null<::Window::SessionController*> controller,
		not_null<Chat*> chat,
		QString removedTitle,
		Fn<void()> onClear) {
	box->setTitle(removedTitle.isEmpty()
		? tr::lng_entiny_deleted_archive()
		: rpl::single(removedTitle));
	box->setWidth(st::boxWideWidth);
	::Ui::InputField *search = nullptr;
	if (removedTitle.isEmpty()) {
		const auto top = box->setPinnedToTopContent(
			object_ptr<::Ui::VerticalLayout>(box));
		search = top->add(object_ptr<::Ui::InputField>(
			top,
			st::defaultInputField,
			tr::lng_entiny_deleted_search()),
			st::boxRowPadding);
		box->setFocusCallback([field = search] {
			field->setFocusFast();
		});
	} else {
		box->addRow(object_ptr<::Ui::FlatLabel>(
			box,
			tr::lng_entiny_keep_removed_chats_opened(),
			st::boxLabel));
	}
	const auto rows = box->addRow(object_ptr<::Ui::VerticalLayout>(box));
	const auto empty = search
		? box->addRow(object_ptr<::Ui::FlatLabel>(
			box,
			tr::lng_entiny_deleted_search_empty(),
			st::boxLabel))
		: nullptr;
	const auto noRecords = search
		? box->addRow(object_ptr<::Ui::FlatLabel>(
			box, tr::lng_entiny_deleted_archive_empty(), st::boxLabel))
		: nullptr;
	const auto more = box->addRow(object_ptr<::Ui::LinkButton>(
		box,
		tr::lng_stories_show_more(tr::now)));
	struct State {
		int limit = kPageSize;
		QString query;
		base::Timer searchTimer;
		Fn<void()> update;
	};
	const auto state = box->lifetime().make_state<State>();
	state->update = [=] {
		rows->clear();
		const auto &query = state->query;
		auto matches = 0;
		for (const auto &record : chat->records() | ranges::views::reverse) {
			if (!query.isEmpty()
				&& !record.text.text.contains(query, Qt::CaseInsensitive)
				&& !record.author.contains(query, Qt::CaseInsensitive)
				&& !record.media.contains(query, Qt::CaseInsensitive)) {
				continue;
			}
			if (++matches > state->limit) {
				break;
			}
			rows->add(object_ptr<::Ui::FlatLabel>(
				rows,
				(record.author
					+ u", "_q
					+ langDateTime(base::unixtime::parse(record.date))),
				st::defaultSubsectionTitle));
			const auto canCopy = chat->canCopy(record);
			const auto label = [&](TextWithEntities text) {
				const auto shown = rows->add(object_ptr<::Ui::FlatLabel>(
					rows,
					rpl::single(std::move(text)),
					st::boxLabel));
				shown->setBreakEverywhere(true);
				shown->setSelectable(canCopy);
				if (!canCopy) {
					shown->setContextMenuHook([](Ui::FlatLabel::ContextMenuRequest) {});
				}
			};
			if (!record.media.isEmpty()) {
				label({ record.media });
			}
			if (!record.text.empty()) {
				label(record.text);
			}
			if (canCopy && chat->hasMedia(record.id)) {
				const auto save = rows->add(object_ptr<::Ui::LinkButton>(
					rows,
					tr::lng_save_file(tr::now)));
				save->setClickedCallback([=, id = record.id] {
					chat->saveMedia(box, id);
				});
			}
			const auto remove = rows->add(object_ptr<::Ui::LinkButton>(
				rows,
				tr::lng_entiny_archive_delete_entry(tr::now)));
			remove->setClickedCallback([=, id = record.id] {
				crl::on_main(box, [=] {
					chat->erase(id);
					if (chat->records().empty()) {
						box->closeBox();
					} else {
						state->update();
					}
				});
			});
		}
		if (empty) {
			const auto hasRecords = !chat->records().empty();
			empty->setVisible(hasRecords && matches == 0);
			noRecords->setVisible(!hasRecords);
		}
		more->setVisible(matches > state->limit);
	};
	Config::AllowProtectedCopy.changes() | rpl::on_next([=] {
		state->update();
	}, box->lifetime());
	if (search) {
		const auto applySearch = [=] {
			state->searchTimer.cancel();
			const auto query = search->getLastText().trimmed();
			if (state->query != query) {
				state->query = query;
				state->limit = kPageSize;
				state->update();
				if (rows->count()) {
					box->scrollToWidget(rows->widgetAt(0));
				}
			}
		};
		state->searchTimer.setCallback(applySearch);
		search->changes() | rpl::on_next([=] {
			if (search->getLastText().trimmed().isEmpty()) {
				applySearch();
			} else {
				state->searchTimer.callOnce(kSearchDelay);
			}
		}, box->lifetime());
		search->submits() | rpl::on_next(applySearch, box->lifetime());
	}
	more->setClickedCallback([=] {
		state->limit += kPageSize;
		state->update();
	});
	state->update();
	box->addButton(tr::lng_close(), [=] {
		box->closeBox();
	});
	box->addLeftButton(tr::lng_entiny_deleted_clear(), [=] {
		const auto weak = base::make_weak(box.get());
		controller->show(::Ui::MakeConfirmBox({
			.text = tr::lng_entiny_deleted_clear_sure(),
			.confirmed = [=](Fn<void()> close) {
				chat->clear();
				if (onClear) {
					onClear();
				}
				close();
				if (const auto strong = weak.get()) {
					strong->closeBox();
				}
			},
			.confirmText = tr::lng_box_delete(),
		}));
	});
}

} // namespace

static Record FromItem(not_null<HistoryItem*> item) {
	return {
		.id = item->id,
		.date = item->date(),
		.deleted = ServerNow(),
		.author = item->from()->name(),
		.media = Describe(item),
		.text = ::Entiny::LocalEdit::ServerText(item),
		.copyRestricted = Restrictions::IsCopyRestricted(item),
	};
}

void Add(not_null<HistoryItem*> item) {
	auto &chat = For(item->history()->peer);
	if (!chat.valid()) {
		return;
	}
	chat.add(FromItem(item));
	ArchiveMedia::Keep(item);
	Forget(item);
}

int RetentionDays() {
	const auto stored = StoredList(kRetentionKey);
	const auto days = stored.isEmpty() ? 0 : stored.first().toInt();
	return (days == 7 || days == 30 || days == 90) ? days : 0;
}

void SetRetentionDays(int days) {
	StoreList(kRetentionKey, QJsonArray{ days });
	RetentionChanged.fire({});
}

void ObserveServerTime(TimeId now) {
	const auto lock = std::lock_guard(ClockMutex);
	if (now > ServerSample) {
		ServerSample = now;
		SampleTaken = std::chrono::steady_clock::now();
	}
}

void WatchRecent(not_null<Main::Session*> session) {
	ArchiveMedia::WatchLimit(session);
	const auto timer = session->lifetime().make_state<base::Timer>();
	const auto generation = session->lifetime().make_state<uint64>();
	timer->setCallback([=] {
		const auto days = RetentionDays();
		if (!days) {
			return;
		}
		const auto now = ServerNow();
		if (!now) {
			timer->callOnce(30 * crl::time(1000));
			return;
		}
		const auto cutoff = now - days * 24 * 60 * 60;
		const auto token = ++*generation;
		const auto current = [=] { return *generation == token && ServerNow(); };
		const auto prune = [=](PeerId, Chat &chat) {
			if (current()) {
				chat.prune(cutoff);
			}
		};
		const auto finish = [=] {
			if (*generation == token) {
				timer->callOnce(60 * 60 * crl::time(1000));
			}
		};
		Vault::ForSession<Store>(session).visit(prune, [=] {
			if (!current()) {
				finish();
				return;
			}
			Vault::ForSession<RemovedStore>(session).records.visit(prune, [=] {
				if (current()) {
					Edits::PruneArchive(session, cutoff, current, finish);
				} else {
					finish();
				}
			});
		});
	});
	const auto schedule = [=] {
		++*generation;
		timer->cancel();
		if (RetentionDays()) {
			timer->callOnce(1);
		}
	};
	RetentionChanged.events() | rpl::on_next(schedule, session->lifetime());
	schedule();
	Config::KeepDeletedMessages.value() | rpl::on_next([=](bool keep) {
		if (!keep) {
			Vault::Remove(session->local(), kRecentName);
		}
	}, session->lifetime());
}

void ForgetRecent(not_null<PeerData*> peer) {
	if (Config::KeepDeletedMessages.current()) {
		Vault::ForSession<Recent>(&peer->session()).forgetPeer(peer->id);
	}
}

void Remember(not_null<HistoryItem*> item) {
	if (const auto now = ServerNow(); now && item->date() < now - kRecentAge) {
		return;
	}
	const auto id = item->fullId();
	auto &recent = Vault::ForSession<Recent>(&item->history()->session());
	if (!recent.accepts(id, item->date())) {
		return;
	}
	auto record = Record{
		.id = item->id,
		.date = item->date(),
		.author = item->from()->name(),
		.media = Describe(item),
		.text = { ::Entiny::LocalEdit::ServerText(item).text.left(kMaxRecentText) },
		.copyRestricted = Restrictions::IsCopyRestricted(item),
	};
	if (record.text.empty() && record.media.isEmpty()) {
		Forget(item);
		return;
	}
	if (!record.text.text.isEmpty() && record.text.text.at(record.text.text.size() - 1).isHighSurrogate()) {
		record.text.text.chop(1);
	}
	recent.remember({
		.id = id,
		.sender = Config::ArchiveRulesEnabled.current() ? item->from()->id : PeerId(),
		.record = std::move(record),
	});
}

void Forget(not_null<HistoryItem*> item) {
	if (!IsServerMsgId(item->id)) {
		return;
	}
	Vault::ForSession<Recent>(&item->history()->session()).forget(item->fullId());
}

void Recover(not_null<Main::Session*> session, FullMsgId id) {
	if ((!Config::KeepDeletedMessages.current()
			&& !::Entiny::Burn::IsBurned(session, id))
		|| !session->entinyReady()
		|| !IsServerMsgId(id.msg)) {
		return;
	}
	auto &recent = Vault::ForSession<Recent>(session);
	auto entry = recent.peek(id);
	const auto now = ServerNow();
	if (!entry) {
		return;
	} else if (now && entry->record.date < now - kRecentAge) {
		recent.forget(id);
		return;
	} else if (!::Entiny::Burn::IsBurned(session, id)
		&& !ArchiveRules::AllowsDeleted(
			session,
			entry->id.peer,
			entry->sender)) {
		recent.forget(id);
		return;
	}
	auto &chat = Vault::ForSession<Store>(session).chat(entry->id.peer);
	if (!chat.valid()) {
		return;
	}
	recent.forget(id);
	entry->record.deleted = ServerNow();
	chat.add(std::move(entry->record));
}

void CaptureRemovedChat(not_null<PeerData*> peer) {
	if (!Config::KeepRemovedChats.current() || peer->migrateTo()) {
		return;
	}
	const auto history = peer->owner().historyLoaded(peer);
	if (!history || history->blocks.empty()) {
		return;
	}
	auto &store = Vault::ForSession<RemovedStore>(&peer->session());
	auto &chat = store.records.chat(peer->id);
	if (!store.indexValid || !chat.valid()) {
		return;
	}
	auto records = std::vector<Record>();
	auto attachments = std::vector<not_null<HistoryItem*>>();
	for (const auto &block : history->blocks | ranges::views::reverse) {
		for (const auto &view : block->messages | ranges::views::reverse) {
			const auto item = view->data();
			if (item->isRegular() && !item->isService() && !item->isEphemeral()
				&& IsServerMsgId(item->id)) {
				records.push_back(FromItem(item));
				if (attachments.size() < 48 && Config::KeepRemovedChatMedia.current()
					&& item->media()) {
					attachments.push_back(item);
				}
				if (records.size() == kMaxStored) {
					break;
				}
			}
		}
		if (records.size() == kMaxStored) {
			break;
		}
	}
	if (records.empty()) {
		return;
	}
	chat.clear();
	ArchiveMedia::KeepRemoved(&peer->session(), attachments);
	for (auto &record : records | ranges::views::reverse) {
		chat.add(std::move(record));
	}
	store.names[peer->id] = peer->name();
	chat.save();
	store.index.changed();
	store.index.save();
}

void ForgetRemovedChat(not_null<PeerData*> peer) {
	if (!Config::KeepRemovedChats.current()) {
		return;
	}
	auto &store = Vault::ForSession<RemovedStore>(&peer->session());
	if (store.names.remove(peer->id)) {
		auto &chat = store.records.chat(peer->id);
		chat.clear();
		chat.save();
		store.index.changed();
		store.index.save();
	}
}

void RemovedChatsBox(
		not_null<::Ui::GenericBox*> box,
		not_null<::Window::SessionController*> controller) {
	box->setTitle(tr::lng_entiny_keep_removed_chats());
	box->setWidth(st::boxWideWidth);
	auto &store = Vault::ForSession<RemovedStore>(&controller->session());
	for (const auto &[id, title] : store.names) {
		const auto chat = &store.records.chat(id);
		if (chat->records().empty()) {
			continue;
		}
		const auto name = title.isEmpty() ? QString::number(id.value) : title;
		const auto row = box->addRow(object_ptr<::Ui::LinkButton>(box, name));
		row->setClickedCallback([=, &store] {
			controller->show(Box(
				ArchiveBox,
				controller,
				chat,
				name,
				Fn<void()>([=, &store] {
					store.names.remove(id);
					store.index.changed();
				})));
		});
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void ExportJson(not_null<Window::SessionController*> controller) {
	const auto weak = base::make_weak(controller);
	FileDialog::GetWritePath(
		controller->widget().get(),
		tr::lng_entiny_archive_export_json(tr::now),
		u"JSON (*.json)"_q,
		u"entinygram-archive.json"_q,
		[weak](QString &&path) {
			const auto controller = weak.get();
			if (!controller || path.isEmpty()) {
				return;
			}
			struct Row {
				EntryType type;
				FullMsgId id;
				QString chat;
				Record record;
				bool restricted;
			};
			const auto rows = std::make_shared<std::vector<Row>>();
			VisitArchive(&controller->session(), [rows](const ArchiveEntry &entry) {
				rows->push_back({ entry.type, entry.id, entry.chat, entry.record, entry.copyRestricted });
			}, [weak, path = std::move(path), rows] {
				if (!weak.get()) {
					return;
				}
				const auto bypass = Restrictions::CopyBypassed();
				crl::async([weak, path, rows, bypass] {
					auto file = QSaveFile(path);
					const auto write = [&](const QByteArray &bytes) {
						return file.write(bytes) == bytes.size();
					};
					auto saved = file.open(QIODevice::WriteOnly)
						&& write("{\"version\":1,\"entries\":[");
					auto first = true;
					for (const auto &entry : *rows) {
						if (!saved) {
							break;
						}
						if (entry.restricted && !bypass) {
							continue;
						}
						const auto &record = entry.record;
						auto entities = QJsonArray();
						for (const auto &entity : record.text.entities) {
							entities.push_back(QJsonObject{
								{ u"type"_q, int(entity.type()) },
								{ u"offset"_q, entity.offset() },
								{ u"length"_q, entity.length() },
								{ u"data"_q, entity.data() },
							});
						}
						const auto json = QJsonObject{
							{ u"kind"_q, (entry.type == EntryType::Edit) ? u"edit"_q
								: (entry.type == EntryType::Removed) ? u"removed_chat"_q : u"deleted"_q },
							{ u"chat"_q, entry.chat },
							{ u"peer_id"_q, QString::number(quint64(entry.id.peer.value)) },
							{ u"message_id"_q, QString::number(entry.id.msg.bare) },
							{ u"date"_q, record.date },
							{ u"archived_at"_q, record.deleted },
							{ u"author"_q, record.author },
							{ u"media"_q, record.media },
							{ u"text"_q, record.text.text },
							{ u"entities"_q, std::move(entities) },
						};
						saved = (first || write(",")) && write(QJsonDocument(json).toJson(QJsonDocument::Compact));
						first = false;
					}
					saved = saved && write("]}") && file.commit();
					crl::on_main([weak, saved] {
						if (const auto controller = weak.get()) {
							controller->showToast(saved
								? tr::lng_entiny_archive_export_done(tr::now)
								: tr::lng_entiny_archive_export_failed(tr::now));
						}
					});
				});
			});
		});
}

namespace {

struct ExportRow {
	EntryType type = EntryType::Deleted;
	FullMsgId id;
	QString chat;
	Record record;
	bool restricted = false;
	QString file;
	QString mediaName;
	QByteArray media;
};

[[nodiscard]] QJsonObject ExportObject(const ExportRow &entry) {
	auto entities = QJsonArray();
	for (const auto &entity : entry.record.text.entities) {
		entities.push_back(QJsonObject{
			{ u"type"_q, int(entity.type()) },
			{ u"offset"_q, entity.offset() },
			{ u"length"_q, entity.length() },
			{ u"data"_q, entity.data() },
		});
	}
	auto json = QJsonObject{
		{ u"kind"_q, (entry.type == EntryType::Edit) ? u"edit"_q
			: (entry.type == EntryType::Removed) ? u"removed_chat"_q : u"deleted"_q },
		{ u"chat"_q, entry.chat },
		{ u"peer_id"_q, QString::number(quint64(entry.id.peer.value)) },
		{ u"message_id"_q, QString::number(entry.id.msg.bare) },
		{ u"date"_q, entry.record.date },
		{ u"archived_at"_q, entry.record.deleted },
		{ u"author"_q, entry.record.author },
		{ u"media"_q, entry.record.media },
		{ u"text"_q, entry.record.text.text },
		{ u"entities"_q, std::move(entities) },
		{ u"copy_restricted"_q, entry.restricted },
	};
	if (!entry.file.isEmpty()) {
		json.insert(u"file"_q, entry.file);
		json.insert(u"media_name"_q, entry.mediaName);
	}
	return json;
}

[[nodiscard]] QByteArray ExportBytes(const std::vector<ExportRow> &rows, bool bypass) {
	auto entries = QJsonArray();
	for (const auto &entry : rows) {
		if (entry.restricted && !bypass) {
			continue;
		}
		entries.push_back(ExportObject(entry));
	}
	return QJsonDocument(QJsonObject{
		{ u"version"_q, 1 },
		{ u"entries"_q, std::move(entries) },
	}).toJson(QJsonDocument::Compact);
}

[[nodiscard]] bool WriteFile(const QString &path, const QByteArray &bytes) {
	auto file = QSaveFile(path);
	return file.open(QIODevice::WriteOnly)
		&& file.write(bytes) == bytes.size()
		&& file.commit();
}

[[nodiscard]] bool CopyFile(const QString &from, const QString &to) {
	auto input = QFile(from);
	auto output = QSaveFile(to);
	if (!input.open(QIODevice::ReadOnly) || !output.open(QIODevice::WriteOnly)) {
		return false;
	}
	while (!input.atEnd()) {
		const auto bytes = input.read(256 * 1024);
		if (bytes.isEmpty() || output.write(bytes) != bytes.size()) {
			return false;
		}
	}
	return output.commit();
}

[[nodiscard]] std::optional<base::flat_map<QString, QByteArray>> ReadZip(
		const QString &path) {
	const auto native = QFile::encodeName(QDir::toNativeSeparators(path));
	const auto zip = unzOpen64(native.constData());
	if (!zip) {
		return std::nullopt;
	}
	const auto close = gsl::finally([&] { unzClose(zip); });
	auto result = base::flat_map<QString, QByteArray>();
	if (unzGoToFirstFile(zip) != UNZ_OK) {
		return std::nullopt;
	}
	constexpr auto kMaxFiles = 20000;
	constexpr auto kMaxFile = 512 * 1024 * 1024;
	do {
		auto info = unz_file_info64();
		char name[512] = { 0 };
		if (unzGetCurrentFileInfo64(
				zip,
				&info,
				name,
				sizeof(name) - 1,
				nullptr,
				0,
				nullptr,
				0) != UNZ_OK) {
			return std::nullopt;
		}
		const auto entry = QString::fromUtf8(name);
		if (!entry.endsWith('/')
			&& !entry.contains(u".."_q)
			&& info.uncompressed_size <= kMaxFile
			&& result.size() < kMaxFiles) {
			if (unzOpenCurrentFile(zip) != UNZ_OK) {
				return std::nullopt;
			}
			auto bytes = QByteArray(int(info.uncompressed_size), Qt::Uninitialized);
			auto offset = 0;
			while (offset < bytes.size()) {
				const auto read = unzReadCurrentFile(
					zip,
					bytes.data() + offset,
					unsigned(bytes.size() - offset));
				if (read <= 0) {
					unzCloseCurrentFile(zip);
					return std::nullopt;
				}
				offset += read;
			}
			if (unzCloseCurrentFile(zip) != UNZ_OK) {
				return std::nullopt;
			}
			result.emplace(entry, std::move(bytes));
		}
		const auto next = unzGoToNextFile(zip);
		if (next == UNZ_END_OF_LIST_OF_FILE) {
			break;
		} else if (next != UNZ_OK) {
			return std::nullopt;
		}
	} while (true);
	return result;
}

[[nodiscard]] TextWithEntities ReadEntities(const QJsonObject &json) {
	auto text = TextWithEntities{ json.value(u"text"_q).toString() };
	for (const auto &value : json.value(u"entities"_q).toArray()) {
		const auto entity = value.toObject();
		const auto type = entity.value(u"type"_q).toInt();
		const auto offset = entity.value(u"offset"_q).toInt();
		const auto length = entity.value(u"length"_q).toInt();
		if (type <= 0
			|| offset < 0
			|| length <= 0
			|| offset + length > text.text.size()) {
			continue;
		}
		text.entities.push_back({
			EntityType(type),
			offset,
			length,
			entity.value(u"data"_q).toString(),
		});
	}
	return text;
}

[[nodiscard]] quint64 JsonId(const QJsonValue &value) {
	return value.isString()
		? value.toString().toULongLong()
		: quint64(value.toDouble());
}

[[nodiscard]] qint64 JsonSigned(const QJsonValue &value) {
	return value.isString()
		? value.toString().toLongLong()
		: qint64(value.toDouble());
}

[[nodiscard]] bool EncryptedDialog(qint64 dialogId) {
	return ((dialogId & 0x4000000000000000LL) != 0)
		&& ((dialogId & 0x8000000000000000LL) == 0);
}

[[nodiscard]] bool FolderDialog(qint64 dialogId) {
	return ((dialogId & 0x2000000000000000LL) != 0)
		&& ((dialogId & 0x8000000000000000LL) == 0);
}

[[nodiscard]] std::optional<mtpBuffer> TlBuffer(const QByteArray &bytes) {
	if (bytes.isEmpty() || (bytes.size() % sizeof(mtpPrime))) {
		return std::nullopt;
	}
	auto buffer = mtpBuffer();
	buffer.resize(int(bytes.size() / sizeof(mtpPrime)));
	memcpy(buffer.data(), bytes.constData(), bytes.size());
	return buffer;
}

[[nodiscard]] QByteArray TlBytes(const QJsonValue &value) {
	return QByteArray::fromBase64(value.toString().toLatin1());
}

[[nodiscard]] std::optional<MTPMessage> ReadMessage(const QByteArray &bytes) {
	const auto buffer = TlBuffer(bytes);
	if (!buffer) {
		return std::nullopt;
	}
	const mtpPrime *from = buffer->constData();
	const auto end = from + buffer->size();
	auto message = MTPMessage();
	if (!message.read(from, end) || from != end) {
		return std::nullopt;
	}
	return message;
}

[[nodiscard]] TextWithEntities EntitiesFromVector(
		not_null<Main::Session*> session,
		const QString &text,
		const QVector<MTPMessageEntity> &entities) {
	return {
		text,
		Api::EntitiesFromMTP(session, entities),
	};
}

[[nodiscard]] TextWithEntities ReadTextWithEntitiesBlob(
		not_null<Main::Session*> session,
		const QByteArray &bytes,
		const QString &fallback) {
	const auto buffer = TlBuffer(bytes);
	if (!buffer) {
		return { fallback };
	}
	const mtpPrime *from = buffer->constData();
	const auto end = from + buffer->size();
	auto parsed = MTPTextWithEntities();
	if (!parsed.read(from, end) || from != end) {
		return { fallback };
	}
	const auto &data = parsed.c_textWithEntities();
	const auto text = qs(data.vtext());
	return EntitiesFromVector(
		session,
		text.isEmpty() ? fallback : text,
		data.ventities().v);
}

[[nodiscard]] TextWithEntities ReadAyuEntities(
		not_null<Main::Session*> session,
		const QByteArray &bytes,
		const QString &text) {
	const auto buffer = TlBuffer(bytes);
	if (!buffer) {
		return { text };
	}
	const mtpPrime *from = buffer->constData();
	const auto end = from + buffer->size();
	auto entities = QVector<MTPMessageEntity>();
	while (from != end) {
		auto entity = MTPMessageEntity();
		if (!entity.read(from, end)) {
			return { text };
		}
		entities.push_back(entity);
	}
	return EntitiesFromVector(session, text, entities);
}

[[nodiscard]] PeerId MapAndroidDialog(
		not_null<Main::Session*> session,
		qint64 dialogId,
		MsgId messageId = MsgId()) {
	if (!dialogId || EncryptedDialog(dialogId) || FolderDialog(dialogId)) {
		return {};
	} else if (dialogId > 0) {
		return peerFromUser(UserId(BareId(dialogId)));
	}
	const auto bare = BareId(-dialogId);
	const auto channel = peerFromChannel(ChannelId(bare));
	const auto chat = peerFromChat(ChatId(bare));
	if (session->data().peerLoaded(channel)
		|| session->data().channelLoaded(ChannelId(bare))
		|| session->data().historyLoaded(channel)) {
		return channel;
	} else if (session->data().peerLoaded(chat)
		|| session->data().chatLoaded(ChatId(bare))
		|| session->data().historyLoaded(chat)) {
		return chat;
	} else if (messageId && session->data().message(channel, messageId)) {
		return channel;
	} else if (messageId && session->data().message(chat, messageId)) {
		return chat;
	}
	return channel;
}

[[nodiscard]] QString AuthorName(
		not_null<Main::Session*> session,
		qint64 fromId) {
	if (fromId > 0) {
		if (const auto user = session->data().userLoaded(UserId(BareId(fromId)))) {
			return user->name();
		}
		return {};
	} else if (fromId < 0) {
		const auto peer = MapAndroidDialog(session, fromId);
		if (const auto loaded = peer ? session->data().peerLoaded(peer) : nullptr) {
			return loaded->name();
		}
	}
	return {};
}

[[nodiscard]] QJsonArray EntitiesJson(const TextWithEntities &text) {
	auto entities = QJsonArray();
	for (const auto &entity : text.entities) {
		entities.push_back(QJsonObject{
			{ u"type"_q, int(entity.type()) },
			{ u"offset"_q, entity.offset() },
			{ u"length"_q, entity.length() },
			{ u"data"_q, entity.data() },
		});
	}
	return entities;
}

[[nodiscard]] std::optional<QJsonObject> ConvertAndroidRow(
		not_null<Main::Session*> session,
		const QJsonObject &json,
		bool edit) {
	auto dialogId = JsonSigned(json.value(u"dialog_id"_q));
	auto msg = int(JsonSigned(json.value(u"msg_id"_q)));
	auto fromId = JsonSigned(json.value(u"from_id"_q));
	auto date = TimeId(json.value(u"date"_q).toInt());
	auto text = TextWithEntities{ json.value(u"text"_q).toString() };
	auto peer = PeerId();
	if (json.contains(u"message"_q)) {
		if (const auto parsed = ReadMessage(TlBytes(json.value(u"message"_q)))) {
			parsed->match([&](const MTPDmessage &data) {
				peer = peerFromMTP(data.vpeer_id());
				if (const auto from = data.vfrom_id()) {
					fromId = peerIsUser(peerFromMTP(*from))
						? qint64(peerToUser(peerFromMTP(*from)).bare)
						: -qint64(peerFromMTP(*from).value & PeerId::kChatTypeMask);
				}
				if (!date) {
					date = data.vdate().v;
				}
				if (text.text.isEmpty()) {
					text.text = qs(data.vmessage());
				}
				if (const auto entities = data.ventities()) {
					text = EntitiesFromVector(session, text.text, entities->v);
				}
			}, [](const auto &) {
			});
		}
	}
	if (!peer) {
		peer = MapAndroidDialog(session, dialogId, MsgId(msg));
	}
	if (!peer || !IsServerMsgId(MsgId(msg))) {
		return std::nullopt;
	}
	if (json.contains(u"entities"_q) && text.entities.isEmpty()) {
		text = ReadTextWithEntitiesBlob(
			session,
			TlBytes(json.value(u"entities"_q)),
			text.text);
	} else if (json.contains(u"ayu_entities"_q) && text.entities.isEmpty()) {
		text = ReadAyuEntities(
			session,
			TlBytes(json.value(u"ayu_entities"_q)),
			text.text);
	}
	const auto file = json.value(u"file"_q).toString();
	if (text.text.isEmpty() && file.isEmpty() && !edit) {
		return std::nullopt;
	}
	const auto loaded = session->data().peerLoaded(peer);
	return QJsonObject{
		{ u"kind"_q, edit ? u"edit"_q : u"deleted"_q },
		{ u"chat"_q, loaded ? loaded->name() : QString() },
		{ u"peer_id"_q, QString::number(SerializePeerId(peer)) },
		{ u"message_id"_q, QString::number(msg) },
		{ u"date"_q, date },
		{ u"archived_at"_q, date },
		{ u"author"_q, AuthorName(session, fromId) },
		{ u"media"_q, json.value(u"media_name"_q).toString() },
		{ u"text"_q, text.text },
		{ u"entities"_q, EntitiesJson(text) },
		{ u"file"_q, file },
		{ u"media_name"_q, json.value(u"media_name"_q).toString() },
	};
}

[[nodiscard]] QJsonArray ConvertAndroidRows(
		not_null<Main::Session*> session,
		const QJsonObject &object) {
	auto entries = QJsonArray();
	for (const auto &value : object.value(u"deleted"_q).toArray()) {
		if (const auto row = ConvertAndroidRow(session, value.toObject(), false)) {
			entries.push_back(*row);
		}
	}
	for (const auto &value : object.value(u"edits"_q).toArray()) {
		if (const auto row = ConvertAndroidRow(session, value.toObject(), true)) {
			entries.push_back(*row);
		}
	}
	return entries;
}

void CollectExportRows(
		not_null<Main::Session*> session,
		bool media,
		Fn<void(std::vector<ExportRow>)> done) {
	const auto rows = std::make_shared<std::vector<ExportRow>>();
	VisitArchive(session, [rows](const ArchiveEntry &entry) {
		rows->push_back({
			entry.type,
			entry.id,
			entry.chat,
			entry.record,
			entry.copyRestricted,
		});
	}, [=] {
		if (media) {
			for (auto &row : *rows) {
				if (row.type == EntryType::Edit) {
					continue;
				}
				const auto removed = (row.type == EntryType::Removed);
				row.media = ArchiveMedia::Bytes(session, row.id, removed);
				if (!row.media.isEmpty()) {
					row.mediaName = ArchiveMedia::Name(session, row.id, removed);
					row.file = u"files/"_q
						+ QString::number(SerializePeerId(row.id.peer), 16)
						+ u'_'
						+ QString::number(row.id.msg.bare, 16)
						+ (removed ? u"_r"_q : u"_d"_q);
				}
			}
		}
		done(std::move(*rows));
	});
}

bool ImportRows(
		not_null<Main::Session*> session,
		const QJsonArray &entries,
		const base::flat_map<QString, QByteArray> &files) {
	auto edits = base::flat_map<FullMsgId, std::vector<Edits::Version>>();
	auto imported = 0;
	for (const auto &value : entries) {
		const auto json = value.toObject();
		const auto peer = DeserializePeerId(JsonId(json.value(u"peer_id"_q)));
		const auto msg = MsgId(qint64(JsonId(json.value(u"message_id"_q))));
		if (!peer || !IsServerMsgId(msg)) {
			continue;
		}
		const auto id = FullMsgId(peer, msg);
		const auto kind = json.value(u"kind"_q).toString();
		const auto text = ReadEntities(json);
		if (kind == u"edit"_q) {
			edits[id].push_back({
				.date = TimeId(json.value(u"date"_q).toInt()),
				.text = text,
			});
			++imported;
			continue;
		}
		auto record = Record{
			.id = msg,
			.date = TimeId(json.value(u"date"_q).toInt()),
			.deleted = TimeId(json.value(u"archived_at"_q).toInt()),
			.author = json.value(u"author"_q).toString(),
			.media = json.value(u"media"_q).toString(),
			.text = text,
			.copyRestricted = json.value(u"copy_restricted"_q).toBool(),
		};
		if (!record.deleted) {
			record.deleted = ServerNow();
		}
		const auto removed = (kind == u"removed_chat"_q);
		auto &chat = removed
			? Vault::ForSession<RemovedStore>(session).records.chat(peer)
			: Vault::ForSession<Store>(session).chat(peer);
		if (!chat.valid()) {
			continue;
		}
		chat.add(std::move(record));
		if (removed) {
			auto &store = Vault::ForSession<RemovedStore>(session);
			const auto title = json.value(u"chat"_q).toString();
			if (!title.isEmpty()) {
				store.names[peer] = title;
				store.index.changed();
			}
		}
		const auto file = json.value(u"file"_q).toString();
		if (!file.isEmpty()) {
			const auto i = files.find(file);
			if (i != end(files)) {
				ArchiveMedia::Restore(
					session,
					id,
					removed,
					json.value(u"media_name"_q).toString(),
					i->second);
			}
		}
		++imported;
	}
	for (auto &[id, versions] : edits) {
		std::sort(versions.begin(), versions.end(), [](const auto &a, const auto &b) {
			return a.date < b.date;
		});
		Edits::Restore(session, id, std::move(versions));
	}
	Vault::ForSession<Store>(session).save();
	Vault::ForSession<RemovedStore>(session).save();
	return imported > 0;
}

bool ImportBytes(
		not_null<Main::Session*> session,
		const QByteArray &json,
		const base::flat_map<QString, QByteArray> &files) {
	const auto document = QJsonDocument::fromJson(json);
	if (!document.isObject()) {
		return false;
	}
	const auto object = document.object();
	if (object.contains(u"user_id"_q)
		&& JsonId(object.value(u"user_id"_q)) != quint64(session->userId().bare)) {
		return false;
	}
	auto entries = object.value(u"entries"_q).toArray();
	if (entries.isEmpty()
		&& (object.contains(u"deleted"_q) || object.contains(u"edits"_q))) {
		entries = ConvertAndroidRows(session, object);
	}
	if (entries.isEmpty()) {
		return false;
	}
	return ImportRows(session, entries, files);
}

} // namespace

void ExportZip(not_null<Window::SessionController*> controller) {
	const auto weak = base::make_weak(controller);
	FileDialog::GetWritePath(
		controller->widget().get(),
		tr::lng_entiny_archive_export_zip(tr::now),
		u"ZIP (*.zip)"_q,
		u"entinygram-archive.zip"_q,
		[weak](QString &&path) {
			const auto controller = weak.get();
			if (!controller || path.isEmpty()) {
				return;
			}
			CollectExportRows(
				&controller->session(),
				true,
				[weak, path = std::move(path)](std::vector<ExportRow> rows) {
					if (!weak.get()) {
						return;
					}
					const auto bypass = Restrictions::CopyBypassed();
					crl::async([weak, path, rows = std::move(rows), bypass]() mutable {
						auto temp = QTemporaryDir();
						auto saved = temp.isValid();
						Storage::ArchiveEntries entries;
						if (saved) {
							const auto index = temp.filePath(u"archive.json"_q);
							saved = WriteFile(index, ExportBytes(rows, bypass));
							if (saved) {
								const auto info = QFileInfo(index);
								entries.list.push_back({
									.absolute = index,
									.name = u"archive.json"_q,
									.modified = info.lastModified(),
									.size = info.size(),
								});
								entries.total += info.size();
							}
							for (const auto &row : rows) {
								if (!saved || row.file.isEmpty() || (row.restricted && !bypass)) {
									continue;
								}
								const auto absolute = temp.filePath(row.file);
								QDir().mkpath(QFileInfo(absolute).absolutePath());
								saved = WriteFile(absolute, row.media);
								if (!saved) {
									break;
								}
								const auto info = QFileInfo(absolute);
								entries.list.push_back({
									.absolute = absolute,
									.name = row.file,
									.modified = info.lastModified(),
									.size = info.size(),
								});
								entries.total += info.size();
							}
						}
						if (saved) {
							const auto archive = Storage::WriteArchive(
								std::move(entries),
								std::numeric_limits<int64>::max(),
								[](float64) { return true; });
							saved = (archive.status == Storage::ArchiveWriteResult::Status::Done)
								&& CopyFile(archive.path, path);
							if (!archive.path.isEmpty()) {
								QFile::remove(archive.path);
							}
						}
						crl::on_main([weak, saved] {
							if (const auto controller = weak.get()) {
								controller->showToast(saved
									? tr::lng_entiny_archive_export_done(tr::now)
									: tr::lng_entiny_archive_export_failed(tr::now));
							}
						});
					});
				});
		});
}

void ImportArchive(not_null<Window::SessionController*> controller) {
	const auto weak = base::make_weak(controller);
	FileDialog::GetOpenPath(
		controller->widget().get(),
		tr::lng_entiny_archive_import(tr::now),
		u"Archive (*.json *.zip *.db *.sqlite)"_q,
		[weak](FileDialog::OpenResult &&result) {
			const auto controller = weak.get();
			if (!controller || result.paths.isEmpty()) {
				return;
			}
			const auto path = result.paths.front();
			const auto userId = quint64(controller->session().userId().bare);
			crl::async([weak, path, userId] {
				auto json = QByteArray();
				auto files = base::flat_map<QString, QByteArray>();
				auto parsed = false;
				auto sqlite = false;
					#ifdef Q_OS_WIN
				if (LooksLikeSqlite(path)) {
					auto object = QJsonObject();
					parsed = ReadAyuDatabase(path, userId, object, files);
					sqlite = parsed;
					if (parsed) {
						json = QJsonDocument(object).toJson(QJsonDocument::Compact);
					}
				} else
					#endif // Q_OS_WIN
					if (path.endsWith(u".zip"_q, Qt::CaseInsensitive)) {
					if (const auto zip = ReadZip(path)) {
						files = *zip;
						const auto i = files.find(u"archive.json"_q);
						if (i != end(files)) {
							json = i->second;
							parsed = true;
						}
					}
				} else {
					auto file = QFile(path);
					parsed = file.open(QIODevice::ReadOnly);
					if (parsed) {
						json = file.readAll();
					}
				}
				crl::on_main([
					weak,
					path,
					userId,
					json = std::move(json),
					files = std::move(files),
					parsed,
					sqlite
				]() mutable {
					const auto controller = weak.get();
					if (!controller) {
						return;
					}
					const auto finish = [weak](
							QByteArray json,
							base::flat_map<QString, QByteArray> files,
							bool parsed) {
						const auto controller = weak.get();
						if (!controller) {
							return;
						}
						const auto imported = parsed
							&& ImportBytes(&controller->session(), json, files);
						controller->showToast(imported
							? tr::lng_entiny_archive_import_done(tr::now)
							: tr::lng_entiny_archive_import_failed(tr::now));
					};
					#ifdef Q_OS_WIN
					if (sqlite && parsed) {
						const auto object = QJsonDocument::fromJson(json).object();
						if (AyuMediaMissing(object)) {
							FileDialog::GetFolder(
								controller->widget().get(),
								tr::lng_entiny_archive_ayu_media(tr::now),
								QFileInfo(path).absolutePath(),
								[=](QString &&dir) {
									crl::async([
										weak,
										path,
										userId,
										dir = std::move(dir),
										finish
									]() mutable {
										auto object = QJsonObject();
										auto files = base::flat_map<QString, QByteArray>();
										const auto parsed = ReadAyuDatabase(
											path,
											userId,
											object,
											files,
											dir);
										const auto json = parsed
											? QJsonDocument(object).toJson(
												QJsonDocument::Compact)
											: QByteArray();
										crl::on_main([
											finish = std::move(finish),
											json,
											files = std::move(files),
											parsed
										]() mutable {
											finish(
												std::move(json),
												std::move(files),
												parsed);
										});
									});
								},
								[=] {
									finish(
										std::move(json),
										std::move(files),
										parsed);
								});
							return;
						}
					}
					#endif // Q_OS_WIN
					finish(std::move(json), std::move(files), parsed);
				});
			});
		});
}

void GlobalSearchBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller) {
	static constexpr auto kSearchPage = 40;
	box->setTitle(tr::lng_entiny_archive_global_search());
	box->setWidth(st::boxWideWidth);
	const auto top = box->setPinnedToTopContent(object_ptr<Ui::VerticalLayout>(box));
	const auto search = top->add(object_ptr<Ui::InputField>(
		top, st::defaultInputField, tr::lng_entiny_deleted_search()), st::boxRowPadding);
	box->setFocusCallback([=] { search->setFocusFast(); });
	const auto rows = box->addRow(object_ptr<Ui::VerticalLayout>(box));
	const auto empty = box->addRow(object_ptr<Ui::FlatLabel>(
		box, tr::lng_entiny_deleted_search_empty(), st::boxLabel));
	empty->hide();
	const auto more = box->addRow(object_ptr<Ui::LinkButton>(box, tr::lng_stories_show_more(tr::now)));
	more->hide();
	struct SearchResult {
		EntryType type;
		QString chat;
		QString author;
		QString media;
		QString text;
		TimeId date = 0;
		TimeId order = 0;
		bool restricted = false;
	};
	struct State {
		std::shared_ptr<std::vector<SearchResult>> snapshot;
		std::vector<size_t> matches;
		std::vector<std::pair<Ui::FlatLabel*, bool>> labels;
		size_t shown = 0;
		uint64 query = 0;
	};
	const auto state = box->lifetime().make_state<State>();
	const auto weak = base::make_weak(box.get());
	const auto copy = [](Ui::FlatLabel *label, bool restricted) {
		const auto allowed = Restrictions::CopyBypassed() || !restricted;
		label->setSelectable(allowed);
		label->setContextMenuHook(allowed
			? Fn<void(Ui::FlatLabel::ContextMenuRequest)>()
			: Fn<void(Ui::FlatLabel::ContextMenuRequest)>([](auto) {}));
	};
	const auto append = [=] {
		const auto end = std::min(state->shown + kSearchPage, state->matches.size());
		while (state->shown < end) {
			const auto &entry = (*state->snapshot)[state->matches[state->shown++]];
			const auto kind = entry.type == EntryType::Edit
				? tr::lng_entiny_edit_history(tr::now)
				: entry.type == EntryType::Removed
				? tr::lng_entiny_keep_removed_chats(tr::now)
				: tr::lng_entiny_deleted_archive(tr::now);
			rows->add(object_ptr<Ui::FlatLabel>(rows, entry.chat + u" · "_q + kind
				+ u" · "_q + langDateTime(base::unixtime::parse(entry.date)), st::defaultSubsectionTitle));
			const auto text = (entry.author.isEmpty() ? QString() : entry.author + u"\n"_q)
				+ (entry.media.isEmpty() ? QString() : entry.media + u"\n"_q) + entry.text;
			if (!text.isEmpty()) {
				const auto label = rows->add(object_ptr<Ui::FlatLabel>(rows, text, st::boxLabel));
				label->setBreakEverywhere(true);
				copy(label, entry.restricted);
				state->labels.emplace_back(label, entry.restricted);
			}
		}
		empty->setVisible(state->matches.empty());
		more->setVisible(state->shown < state->matches.size());
	};
	const auto filter = [=] {
		if (!state->snapshot) {
			return;
		}
		const auto token = ++state->query;
		const auto query = search->getLastText().trimmed();
		more->hide();
		crl::async([=, snapshot = state->snapshot] {
			auto matches = std::vector<size_t>();
			for (auto i = size_t(); i != snapshot->size(); ++i) {
				const auto &entry = (*snapshot)[i];
				if (entry.chat.contains(query, Qt::CaseInsensitive)
					|| entry.author.contains(query, Qt::CaseInsensitive)
					|| entry.media.contains(query, Qt::CaseInsensitive)
					|| entry.text.contains(query, Qt::CaseInsensitive)) {
					matches.push_back(i);
				}
			}
			crl::on_main([=, matches = std::move(matches)]() mutable {
				if (!weak.get() || state->query != token) {
					return;
				}
				state->labels.clear();
				rows->clear();
				state->shown = 0;
				state->matches = std::move(matches);
				append();
			});
		});
	};
	const auto snapshot = std::make_shared<std::vector<SearchResult>>();
	VisitArchive(&controller->session(), [weak, snapshot](const ArchiveEntry &entry) {
		if (weak.get()) {
			const auto &record = entry.record;
			snapshot->push_back({ entry.type, entry.chat, record.author, record.media,
				record.text.text, record.date, record.deleted ? record.deleted : record.date,
				entry.copyRestricted });
		}
	}, [=] {
		if (!weak.get()) {
			return;
		}
		crl::async([=] {
			std::ranges::stable_sort(*snapshot, std::greater<>(), &SearchResult::order);
			crl::on_main([=] {
				if (weak.get()) {
					state->snapshot = snapshot;
					filter();
				}
			});
		});
	});
	const auto timer = box->lifetime().make_state<base::Timer>();
	timer->setCallback(filter);
	search->changes() | rpl::on_next([=] {
		timer->callOnce(kSearchDelay);
	}, box->lifetime());
	more->setClickedCallback(append);
	Config::AllowProtectedCopy.changes() | rpl::on_next([=] {
		for (const auto &[label, restricted] : state->labels) {
			copy(label, restricted);
		}
	}, box->lifetime());
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void AddAction(
		not_null<::Window::SessionController*> controller,
		PeerData *peer,
		const ::Ui::Menu::MenuCallback &addAction) {
	if (!Config::KeepDeletedMessages.current()
		|| !peer) {
		return;
	}
	addAction(tr::lng_entiny_deleted_archive(tr::now), [=] {
		controller->show(Box(ArchiveBox, controller, &For(peer), QString(), nullptr));
	}, &st::menuIconDelete);
}

} // namespace Entiny::Archive
