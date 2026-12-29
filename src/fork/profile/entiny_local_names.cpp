#include "entiny/profile/entiny_local_names.h"

#include "base/weak_ptr.h"
#include "core/application.h"
#include "core/file_utilities.h"
#include "data/data_changes.h"
#include "data/data_channel.h"
#include "data/data_peer.h"
#include "data/data_peer_id.h"
#include "data/data_session.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "storage/storage_account.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "styles/style_widgets.h"
#include "ui/image/image_prepare.h"
#include "ui/layers/generic_box.h"
#include "ui/emoji_config.h"
#include "ui/style/style_core_scale.h"
#include "ui/userpic_view.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "window/window_session_controller.h"

#include <QtCore/QDateTime>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>
#include <QtCore/QJsonDocument>
#include <QtCore/QIODevice>
#include <QtCore/QJsonObject>
#include <QtCore/QSaveFile>
#include <QtGui/QGuiApplication>
#include <QtGui/QClipboard>
#include <QtGui/QPainter>

#include <algorithm>
#include <map>
#include <memory>
#include <optional>
#include <utility>

namespace Entiny::LocalNames {
namespace {

struct Entry {
	QString first;
	QString last;
	QString full;
	QString about;
	QString badge;
	QString username;
	QString photo;
	std::shared_ptr<QImage> image;
	quint64 photoVersion = 0;
	bool hasName = false;
	bool hasAbout = false;
};

constexpr auto kSchema = quint32(4);
constexpr auto kPhotoMax = 640;
constexpr auto kPhotoKeyMark = uint64(0x10CA1F070ULL);

[[nodiscard]] bool Stored(const Entry &value) {
	return value.hasName
		|| value.hasAbout
		|| !value.badge.isEmpty()
		|| !value.username.isEmpty()
		|| !value.photo.isEmpty();
}

[[nodiscard]] QString AvatarDir(not_null<Main::Session*> session) {
	return session->local().basePath() + u"entiny/local_avatars/"_q;
}

[[nodiscard]] QString AvatarPath(
		not_null<Main::Session*> session,
		const QString &name) {
	if (name.isEmpty() || QFileInfo(name).fileName() != name) {
		return QString();
	}
	return AvatarDir(session) + name;
}

void DropFile(not_null<Main::Session*> session, const QString &name) {
	const auto path = AvatarPath(session, name);
	if (!path.isEmpty()) {
		QFile::remove(path);
	}
}

[[nodiscard]] QImage Square(QImage image) {
	const auto side = std::min(image.width(), image.height());
	if (side <= 0) {
		return {};
	}
	image = image.copy(
		(image.width() - side) / 2,
		(image.height() - side) / 2,
		side,
		side);
	if (side > kPhotoMax) {
		image = image.scaled(
			kPhotoMax,
			kPhotoMax,
			Qt::IgnoreAspectRatio,
			Qt::SmoothTransformation);
	}
	return image;
}

struct Store final {
	explicit Store(not_null<Main::Session*> session)
	: session(session)
	, file(session, u"local_names"_q, [this](QDataStream &stream) {
		stream << kSchema;
		for (const auto &[id, value] : entries) {
			if (Stored(value)) {
				stream << SerializePeerId(id)
					<< value.hasName << value.hasAbout
					<< value.first << value.last << value.about << value.badge
					<< value.photo << value.username;
			}
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto schema = quint32();
		stream >> schema;
		if (schema == 1 || schema == 2 || schema == 3 || schema == kSchema) {
			while (!stream.atEnd()) {
				auto id = quint64();
				auto value = Entry();
				stream >> id >> value.hasName >> value.hasAbout
					>> value.first >> value.last >> value.about;
				if (schema >= 2) {
					stream >> value.badge;
				}
				if (schema >= 3) {
					stream >> value.photo;
				}
				if (schema >= kSchema) {
					stream >> value.username;
				}
				if (!id || stream.status() != QDataStream::Ok) {
					break;
				}
				value.full = langFullName(value.first, value.last);
				value.photoVersion = value.photo.isEmpty() ? 0 : 1;
				entries.emplace(DeserializePeerId(id), std::move(value));
			}
		}
		Config::LocalNames.changes() | rpl::on_next([this, session] {
			for (const auto &[id, value] : entries) {
				if (Stored(value)) {
					if (const auto peer = session->data().peerLoaded(id)) {
						peer->entinyRefreshLocalName();
						session->changes().peerUpdated(
							peer,
							Data::PeerUpdate::Flag::Photo
								| Data::PeerUpdate::Flag::Username);
					}
				}
			}
		}, lifetime);
	}

	void save() {
		file.save();
	}

	not_null<Main::Session*> session;
	std::map<PeerId, Entry> entries;
	Vault::File file;
	rpl::lifetime lifetime;
};

Entry *FindMutable(const PeerData &peer) {
	if (!Config::LocalNames.current() || !peer.session().entinyReady()) {
		return nullptr;
	}
	auto &entries = Vault::ForSession<Store>(&peer.session()).entries;
	const auto i = entries.find(peer.id);
	return (i != end(entries)) ? &i->second : nullptr;
}

const Entry *Find(const PeerData &peer) {
	return FindMutable(peer);
}

void Refresh(not_null<PeerData*> peer) {
	peer->entinyRefreshLocalName();
	peer->session().changes().peerUpdated(
		peer,
		Data::PeerUpdate::Flag::Photo | Data::PeerUpdate::Flag::Username);
}

void Apply(not_null<PeerData*> peer, Entry entry) {
	auto &store = Vault::ForSession<Store>(&peer->session());
	const auto i = store.entries.find(peer->id);
	const auto oldPhoto = (i != end(store.entries)) ? i->second.photo : QString();
	if (!oldPhoto.isEmpty() && oldPhoto != entry.photo) {
		DropFile(store.session, oldPhoto);
	}
	if (!Stored(entry)) {
		if (i != end(store.entries)) {
			store.entries.erase(i);
		}
	} else {
		if (!entry.photo.isEmpty() && entry.photoVersion == 0) {
			entry.photoVersion = 1;
		}
		store.entries[peer->id] = std::move(entry);
	}
	store.file.changed();
	Refresh(peer);
}

const std::shared_ptr<QImage> &EnsureImage(Entry &entry, not_null<Main::Session*> session) {
	if (entry.photo.isEmpty()) {
		entry.image.reset();
		return entry.image;
	}
	if (entry.image && !entry.image->isNull()) {
		return entry.image;
	}
	const auto path = AvatarPath(session, entry.photo);
	auto loaded = path.isEmpty()
		? QImage()
		: Images::Read({ .path = path }).image;
	entry.image = loaded.isNull()
		? nullptr
		: std::make_shared<QImage>(std::move(loaded));
	return entry.image;
}

bool SetPhoto(not_null<PeerData*> peer, Images::ReadArgs &&args) {
	args.forceOpaque = true;
	auto image = Square(Images::Read(std::move(args)).image);
	if (image.isNull()) {
		return false;
	}
	auto &store = Vault::ForSession<Store>(&peer->session());
	if (!QDir().mkpath(AvatarDir(store.session))) {
		return false;
	}
	const auto name = QString::number(peer->id.value)
		+ u'_'
		+ QString::number(QDateTime::currentMSecsSinceEpoch())
		+ u".jpg"_q;
	const auto path = AvatarPath(store.session, name);
	if (path.isEmpty() || !image.save(path, "JPEG", 87)) {
		return false;
	}
	auto entry = Entry();
	if (const auto previous = FindMutable(*peer)) {
		entry = *previous;
	}
	entry.photo = name;
	entry.image = std::make_shared<QImage>(std::move(image));
	++entry.photoVersion;
	Apply(peer, std::move(entry));
	return true;
}

void ClearPhoto(not_null<PeerData*> peer) {
	const auto previous = FindMutable(*peer);
	if (!previous || previous->photo.isEmpty()) {
		return;
	}
	auto entry = *previous;
	entry.photo = QString();
	entry.image.reset();
	entry.photoVersion = 0;
	Apply(peer, std::move(entry));
}

void Editor(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer);

void Reopen(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	controller->show(Box(Editor, controller, peer));
}

void Editor(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	box->setTitle(tr::lng_entiny_local_name());
	box->setWidth(st::boxWideWidth);
	const auto user = peer->asUser();
	const auto previous = Find(*peer);
	const auto add = [&](rpl::producer<QString> label, const QString &value,
			Ui::InputField::Mode mode) {
		return box->addRow(object_ptr<Ui::InputField>(
			box, st::defaultInputField, mode, std::move(label), value));
	};
	using Mode = Ui::InputField::Mode;
	const auto firstOriginal = user ? user->firstName : peer->name();
	const auto lastOriginal = user ? user->lastName : QString();
	const auto currentFirst = (previous && previous->hasName)
		? previous->first : firstOriginal;
	const auto currentLast = (previous && previous->hasName)
		? previous->last : lastOriginal;
	const auto currentAbout = peer->about();
	const auto first = add(
		user ? tr::lng_entiny_local_name_first() : tr::lng_entiny_local_name_title(),
		currentFirst,
		Mode::SingleLine);
	const auto last = user
		? add(tr::lng_entiny_local_name_last(), currentLast, Mode::SingleLine)
		: nullptr;
	const auto about = add(
		tr::lng_entiny_local_name_about(), currentAbout, Mode::MultiLine);
	const auto badge = add(
		tr::lng_entiny_local_badge(),
		previous ? previous->badge : QString(),
		Mode::SingleLine);
	badge->setMaxLength(32);
	const auto cloudUsername = user
		? user->username()
		: (peer->asChannel() ? peer->asChannel()->username() : QString());
	const auto username = add(
		tr::lng_entiny_local_name_username(),
		(previous && !previous->username.isEmpty())
			? previous->username
			: cloudUsername,
		Mode::SingleLine);
	const auto hadBadge = previous && !previous->badge.isEmpty();
	const auto hasName = previous && previous->hasName;
	const auto hasAbout = previous && previous->hasAbout;
	const auto hadPhoto = previous && !previous->photo.isEmpty();
	const auto hadUsername = previous && !previous->username.isEmpty();
	const auto keptPhoto = previous ? previous->photo : QString();
	const auto keptVersion = previous ? previous->photoVersion : quint64();
	const auto keptImage = previous ? previous->image : nullptr;

	const auto collect = [=] {
		auto result = Entry();
		result.first = first->getLastText().trimmed();
		result.last = last ? last->getLastText().trimmed() : QString();
		result.full = langFullName(result.first, result.last);
		result.about = about->getLastText().trimmed();
		result.badge = badge->getLastText().trimmed();
		result.username = username->getLastText().trimmed();
		if (result.username.startsWith(QChar('@'))) {
			result.username = result.username.mid(1);
		}
		if (!result.username.compare(cloudUsername, Qt::CaseInsensitive)) {
			result.username = QString();
		}
		result.photo = keptPhoto;
		result.photoVersion = keptVersion;
		result.image = keptImage;
		if (!result.badge.isEmpty()) {
			auto length = 0;
			if (!Ui::Emoji::Find(QStringView(result.badge), &length)
				|| length != result.badge.size()) {
				badge->showError();
				return std::optional<Entry>();
			}
		}
		result.hasName = !result.full.isEmpty()
			&& (hasName || result.first != firstOriginal.trimmed()
				|| result.last != lastOriginal.trimmed());
		result.hasAbout = hasAbout || result.about != currentAbout.trimmed();
		return std::optional<Entry>(std::move(result));
	};

	const auto photo = box->addRow(object_ptr<Ui::LinkButton>(
		box,
		tr::lng_entiny_local_name_photo(tr::now)));
	photo->setClickedCallback([=] {
		if (!Config::LocalNames.current()) {
			return;
		}
		auto result = collect();
		if (!result) {
			return;
		}
		Apply(peer, std::move(*result));
		box->closeBox();
		const auto weak = base::make_weak(controller);
		const auto id = peer->id;
		FileDialog::GetOpenPath(
			Core::App().getFileDialogParent(),
			tr::lng_choose_image(tr::now),
			FileDialog::ImagesFilter(),
			[=](FileDialog::OpenResult &&picked) {
				const auto live = weak.get();
				if (!live) {
					return;
				}
				const auto current = live->session().data().peerLoaded(id);
				if (!current) {
					return;
				}
				if (!picked.paths.isEmpty()) {
					SetPhoto(current, { .path = picked.paths.front() });
				} else if (!picked.remoteContent.isEmpty()) {
					SetPhoto(current, { .content = picked.remoteContent });
				}
				Reopen(live, current);
			});
	});
	if (hadPhoto) {
		const auto remove = box->addRow(object_ptr<Ui::LinkButton>(
			box,
			tr::lng_entiny_local_name_photo_remove(tr::now)));
		remove->setClickedCallback([=] {
			auto result = collect();
			if (!result) {
				return;
			}
			Apply(peer, std::move(*result));
			ClearPhoto(peer);
			box->closeBox();
			Reopen(controller, peer);
		});
	}

	box->addButton(tr::lng_settings_save(), [=] {
		if (!Config::LocalNames.current()) {
			box->closeBox();
			return;
		}
		auto result = collect();
		if (!result) {
			return;
		}
		Apply(peer, std::move(*result));
		controller->showToast(tr::lng_entiny_local_name_saved(tr::now));
		box->closeBox();
	});
	box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	if (hasName || hasAbout || hadBadge || hadPhoto || hadUsername) {
		box->addLeftButton(tr::lng_entiny_order_reset(), [=] {
			Apply(peer, {});
			controller->showToast(tr::lng_entiny_local_name_removed(tr::now));
			box->closeBox();
		});
	}
}

}

QString Badge(const PeerData &peer) {
	const auto entry = Find(peer);
	return entry ? entry->badge : QString();
}

const QString *Name(const PeerData &peer) {
	const auto entry = Find(peer);
	return (entry && entry->hasName) ? &entry->full : nullptr;
}

const QString *ShortName(const PeerData &peer) {
	const auto entry = Find(peer);
	return (entry && entry->hasName)
		? (entry->first.isEmpty() ? &entry->last : &entry->first)
		: nullptr;
}

const QString *About(const PeerData &peer) {
	const auto entry = Find(peer);
	return (entry && entry->hasAbout) ? &entry->about : nullptr;
}

const QString *Username(const PeerData &peer) {
	const auto entry = Find(peer);
	return (entry && !entry->username.isEmpty()) ? &entry->username : nullptr;
}

const QImage *Photo(const PeerData &peer) {
	auto entry = FindMutable(peer);
	if (!entry || entry->photo.isEmpty()) {
		return nullptr;
	}
	const auto &image = EnsureImage(*entry, &peer.session());
	return (image && !image->isNull()) ? image.get() : nullptr;
}

std::optional<InMemoryKey> PhotoKey(const PeerData &peer) {
	const auto image = Photo(peer);
	if (!image) {
		return std::nullopt;
	}
	const auto entry = Find(peer);
	return InMemoryKey(
		kPhotoKeyMark ^ peer.id.value,
		entry ? entry->photoVersion : 0);
}

bool PaintUserpic(
		const PeerData &peer,
		QPainter &p,
		Ui::PeerUserpicView &view,
		PaintUserpicContext context) {
	const auto photo = Photo(peer);
	if (!photo) {
		return false;
	}
	auto entry = FindMutable(peer);
	if (!entry) {
		return false;
	}
	const auto &image = EnsureImage(*entry, &peer.session());
	if (!image || image->isNull()) {
		return false;
	}
	if (view.cloud != image) {
		view.cloud = image;
		view.cached = QImage();
	}
	const auto size = context.size;
	const auto ratio = style::DevicePixelRatio();
	if (context.shape == Ui::PeerUserpicShape::Auto) {
		context.shape = peer.userpicShape();
	}
	Ui::ValidateUserpicCache(
		view,
		image.get(),
		nullptr,
		size * ratio,
		context.shape);
	p.drawImage(QRect(context.position, QSize(size, size)), view.cached);
	return true;
}

QImage MakeUserpic(
		not_null<PeerData*> peer,
		int size,
		std::optional<int> radius) {
	const auto photo = Photo(*peer);
	if (!photo) {
		return {};
	}
	auto image = photo->scaled(
		{ size, size },
		Qt::IgnoreAspectRatio,
		Qt::SmoothTransformation);
	const auto round = [&](int value) {
		return Images::Round(
			std::move(image),
			Images::CornersMask(value / style::DevicePixelRatio()));
	};
	if (radius == 0) {
		return image;
	} else if (radius) {
		return round(*radius);
	} else if (peer->isForum()) {
		return round(size * Ui::ForumUserpicRadiusMultiplier());
	}
	return Images::Circle(std::move(image));
}

void AddAction(
		not_null<Window::SessionController*> controller,
		PeerData *peer,
		const Window::PeerMenuCallback &add) {
	if (!Config::LocalNames.current()
		|| !peer
		|| !peer->isLoaded()
		|| peer->isSelf()
		|| peer->isRepliesChat()
		|| peer->isVerifyCodes()
		|| peer->migrateTo()
		|| peer->monoforumBroadcast()) {
		return;
	}
	add(tr::lng_entiny_local_name(tr::now), [=] {
		controller->show(Box(Editor, controller, peer));
	}, &st::menuIconEdit);
}

[[nodiscard]] PeerId ImportPeerId(
		not_null<Main::Session*> session,
		const QString &key) {
	auto ok = false;
	const auto value = key.toLongLong(&ok);
	if (!ok || !value) {
		return PeerId();
	}
	if (value > 0 && value <= qint64(PeerId::kChatTypeMask)) {
		return peerFromUser(UserId(BareId(value)));
	} else if (value < 0) {
		constexpr auto kChannelShift = qint64(1000000000000LL);
		if (value == -kChannelShift
			|| value < -kChannelShift - qint64(PeerId::kChatTypeMask)) {
			return PeerId();
		}
		if (value <= -kChannelShift) {
			return peerFromChannel(ChannelId(BareId(-value - kChannelShift)));
		}
		if (session->data().channelLoaded(ChannelId(BareId(-value)))
			&& !session->data().chatLoaded(ChatId(BareId(-value)))) {
			return peerFromChannel(ChannelId(BareId(-value)));
		}
		return peerFromChat(ChatId(BareId(-value)));
	}
	const auto id = DeserializePeerId(quint64(value));
	return (peerToUser(id) || peerToChat(id) || peerToChannel(id))
		? id
		: PeerId();
}

QString ExportJson(not_null<Main::Session*> session) {
	if (!session->entinyReady()) {
		return {};
	}
	auto root = QJsonObject();
	const auto &entries = Vault::ForSession<Store>(session).entries;
	for (const auto &[id, value] : entries) {
		if (!Stored(value)) {
			continue;
		}
		auto node = QJsonObject();
		if (value.hasName) {
			if (!value.first.isEmpty()) {
				node.insert(u"first_name"_q, value.first);
			}
			if (!value.last.isEmpty()) {
				node.insert(u"last_name"_q, value.last);
			}
			if (!value.full.isEmpty() && value.last.isEmpty()) {
				node.insert(u"title"_q, value.full);
			}
		}
		if (!value.username.isEmpty()) {
			node.insert(u"username"_q, value.username);
		}
		if (value.hasAbout) {
			node.insert(u"about"_q, value.about);
		}
		if (!value.badge.isEmpty()) {
			node.insert(u"badge"_q, value.badge);
		}
		if (node.isEmpty()) {
			continue;
		}
		root.insert(QString::number(SerializePeerId(id)), node);
	}
	return QString::fromUtf8(QJsonDocument(QJsonObject{
		{ u"local_names"_q, root },
	}).toJson(QJsonDocument::Compact));
}

int ImportJson(not_null<Main::Session*> session, const QString &text) {
	if (!Config::LocalNames.current() || !session->entinyReady()) {
		return 0;
	}
	const auto document = QJsonDocument::fromJson(text.toUtf8());
	const auto root = document.object().value(u"local_names"_q).toObject();
	if (root.isEmpty()) {
		return 0;
	}
	auto &store = Vault::ForSession<Store>(session);
	auto imported = 0;
	for (auto i = root.begin(); i != root.end(); ++i) {
		const auto id = ImportPeerId(session, i.key());
		const auto node = i.value().toObject();
		if (!id || node.isEmpty()) {
			continue;
		}
		auto entry = Entry();
		if (const auto existing = store.entries.find(id);
			existing != end(store.entries)) {
			entry = existing->second;
		}
		const auto first = node.value(u"first_name"_q).toString().trimmed();
		const auto last = node.value(u"last_name"_q).toString().trimmed();
		const auto title = node.value(u"title"_q).toString().trimmed();
		if (!first.isEmpty() || !last.isEmpty() || !title.isEmpty()) {
			entry.first = first.isEmpty() ? title : first;
			entry.last = last;
			entry.full = langFullName(entry.first, entry.last);
			entry.hasName = !entry.full.isEmpty();
		}
		if (node.contains(u"about"_q)) {
			entry.about = node.value(u"about"_q).toString().trimmed();
			entry.hasAbout = true;
		}
		entry.username = node.value(u"username"_q).toString().trimmed();
		if (entry.username.startsWith(QChar('@'))) {
			entry.username = entry.username.mid(1);
		}
		entry.badge = node.value(u"badge"_q).toString().trimmed();
		if (!Stored(entry)) {
			continue;
		}
		store.entries[id] = std::move(entry);
		if (const auto peer = session->data().peerLoaded(id)) {
			Refresh(peer);
		}
		++imported;
	}
	if (imported) {
		store.file.changed();
	}
	return imported;
}

void AddSettingsRows(
		not_null<Window::SessionController*> controller,
		Fn<void(
			const QString &id,
			rpl::producer<QString> title,
			Fn<void()> click)> add) {
	add(
		u"entiny/local-names-export"_q,
		tr::lng_entiny_local_names_export(),
		[=] {
			FileDialog::GetWritePath(
				Core::App().getFileDialogParent(),
				tr::lng_entiny_local_names_export(tr::now),
				u"JSON (*.json);;"_q + FileDialog::AllFilesFilter(),
				u"local_names.json"_q,
				crl::guard(controller, [=](QString &&path) {
					if (path.isEmpty()) {
						return;
					}
					const auto data = ExportJson(&controller->session()).toUtf8();
					auto file = QSaveFile(path);
					if (!data.isEmpty()
						&& file.open(QIODevice::WriteOnly)
						&& file.write(data) == data.size()) {
						file.commit();
					}
				}));
		});
	add(
		u"entiny/local-names-import"_q,
		tr::lng_entiny_local_names_import(),
		[=] {
			const auto clipboard = QGuiApplication::clipboard()->text();
			const auto fromClipboard = ImportJson(
				&controller->session(),
				clipboard);
			if (fromClipboard) {
				controller->showToast(tr::lng_entiny_local_names_imported(
					tr::now,
					lt_count,
					fromClipboard));
				return;
			}
			FileDialog::GetOpenPath(
				Core::App().getFileDialogParent(),
				tr::lng_entiny_local_names_import(tr::now),
				u"JSON (*.json);;"_q + FileDialog::AllFilesFilter(),
				crl::guard(controller, [=](FileDialog::OpenResult &&picked) {
					auto text = QString();
					if (!picked.paths.isEmpty()) {
						auto file = QFile(picked.paths.front());
						if (file.open(QIODevice::ReadOnly)) {
							text = QString::fromUtf8(file.readAll());
						}
					} else if (!picked.remoteContent.isEmpty()) {
						text = QString::fromUtf8(picked.remoteContent);
					}
					const auto imported = ImportJson(
						&controller->session(),
						text);
					controller->showToast(imported
						? tr::lng_entiny_local_names_imported(
							tr::now,
							lt_count,
							imported)
						: tr::lng_entiny_local_names_import_failed(tr::now));
				}));
		});
}

}
