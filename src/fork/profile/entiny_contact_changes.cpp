#include "entiny/profile/entiny_contact_changes.h"

#include "base/unixtime.h"
#include "data/data_peer.h"
#include "data/data_user.h"
#include "entiny/config/entiny_config.h"
#include "entiny/vault/entiny_vault_file.h"
#include "lang/lang_keys.h"
#include "styles/style_layers.h"
#include "styles/style_menu_icons.h"
#include "ui/abstract_button.h"
#include "ui/layers/generic_box.h"
#include "ui/painter.h"
#include "ui/widgets/labels.h"
#include "ui/wrap/vertical_layout.h"
#include "window/window_session_controller.h"

#include <QtCore/QBuffer>
#include <QtGui/QImageWriter>

#include <deque>
#include <map>

namespace Entiny::ContactChanges {
namespace {

constexpr auto kSchema1 = quint32(1);
constexpr auto kSchema = quint32(2);
constexpr auto kMaxChanges = 200;
constexpr auto kMaxPhotos = 10;
constexpr auto kPhotoSide = 96;
constexpr auto kPhotoMaxBytes = 1024 * 1024;

struct Change {
	Field field = Field::FirstName;
	TimeId date = 0;
	QString before;
	QString after;
	QByteArray photo;
};

struct Entry {
	Info info;
	std::deque<Change> changes;
};

struct Store {
	explicit Store(not_null<Main::Session*> session)
	: file(session, u"contact_changes"_q, [this](QDataStream &stream) {
		stream << kSchema;
		for (const auto &[id, entry] : entries) {
			const auto &info = entry.info;
			stream << SerializePeerId(id) << info.phoneCountry
				<< qint32(info.registrationDate) << qint32(info.nameChangeDate)
				<< qint32(info.photoChangeDate) << quint32(entry.changes.size());
			for (const auto &change : entry.changes) {
				stream << quint8(change.field) << qint32(change.date)
					<< change.before << change.after << change.photo;
			}
		}
	}) {
		auto stream = QDataStream(file.read());
		stream.setVersion(QDataStream::Qt_5_1);
		auto schema = quint32();
		stream >> schema;
		while ((schema == kSchema || schema == kSchema1) && !stream.atEnd()) {
			auto id = quint64();
			auto entry = Entry();
			auto count = quint32();
			stream >> id >> entry.info.phoneCountry
				>> entry.info.registrationDate >> entry.info.nameChangeDate
				>> entry.info.photoChangeDate >> count;
			if (!id || count > kMaxChanges || stream.status() != QDataStream::Ok) {
				break;
			}
			for (auto i = quint32(); i != count; ++i) {
				auto field = quint8();
				auto change = Change();
				stream >> field >> change.date >> change.before >> change.after;
				if (schema == kSchema) {
					stream >> change.photo;
				}
				if (field <= quint8(Field::Photo)) {
					change.field = Field(field);
					entry.changes.push_back(std::move(change));
				}
			}
			if (stream.status() != QDataStream::Ok) {
				break;
			}
			entries.emplace(DeserializePeerId(id), std::move(entry));
		}
	}

	void save() {
		file.save();
	}

	std::map<PeerId, Entry> entries;
	Vault::File file;
};

const Entry *Find(const PeerData &peer) {
	if (!Config::SaveUserInfo.current() || !peer.isUser()) {
		return nullptr;
	}
	const auto &entries = Vault::ForSession<Store>(&peer.session()).entries;
	const auto i = entries.find(peer.id);
	return (i != end(entries)) ? &i->second : nullptr;
}

QString Format(const Change &change) {
	const auto label = [&] {
		switch (change.field) {
		case Field::FirstName:
			return tr::lng_entiny_contact_first(tr::now);
		case Field::LastName:
			return tr::lng_entiny_contact_last(tr::now);
		case Field::Username:
			return tr::lng_entiny_contact_username(tr::now);
		case Field::Bio:
			return tr::lng_entiny_contact_bio(tr::now);
		case Field::Photo:
			return QString();
		}
		return QString();
	}();
	const auto text = (change.field == Field::Photo)
		? tr::lng_entiny_contact_photo(tr::now)
		: tr::lng_entiny_contact_change_line(
			tr::now,
			lt_field, label,
			lt_old, change.before,
			lt_new, change.after);
	return langDateTime(base::unixtime::parse(change.date)) + u'\n' + text;
}

void TrimPhotos(std::deque<Change> &changes) {
	auto kept = 0;
	for (auto i = changes.rbegin(); i != changes.rend(); ++i) {
		if (i->photo.isEmpty()) {
			continue;
		}
		if (++kept > kMaxPhotos) {
			i->photo.clear();
		}
	}
}

void PhotoBox(not_null<Ui::GenericBox*> box, QImage image) {
	box->setTitle(tr::lng_entiny_contact_photo());
	const auto side = std::min({ 512, image.width(), image.height() });
	const auto preview = image.scaled(
		side,
		side,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	const auto widget = box->addRow(object_ptr<Ui::RpWidget>(box));
	widget->resize(preview.size());
	widget->paintRequest(
	) | rpl::on_next([=] {
		auto p = QPainter(widget);
		p.drawImage(QRect(QPoint(), preview.size()), preview);
	}, widget->lifetime());
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

void ChangesBox(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer) {
	box->setTitle(tr::lng_entiny_contact_changes());
	box->setWidth(st::boxWideWidth);
	const auto entry = Find(*peer);
	if (!entry || entry->changes.empty()) {
		const auto label = box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_contact_changes_empty(tr::now),
			st::boxLabel));
		label->setBreakEverywhere(true);
		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
		return;
	}
	const auto layout = box->verticalLayout();
	for (auto i = entry->changes.rbegin(); i != entry->changes.rend(); ++i) {
		const auto label = layout->add(
			object_ptr<Ui::FlatLabel>(layout, Format(*i), st::boxLabel),
			st::boxRowPadding);
		label->setBreakEverywhere(true);
		label->setSelectable(true);
		if (!Config::SaveContactPhotos.current() || i->photo.isEmpty()) {
			continue;
		}
		const auto image = QImage::fromData(i->photo, "JPEG");
		if (image.isNull()) {
			continue;
		}
		const auto thumb = image.scaled(
			kPhotoSide,
			kPhotoSide,
			Qt::KeepAspectRatio,
			Qt::SmoothTransformation);
		const auto button = layout->add(
			object_ptr<Ui::AbstractButton>(layout),
			st::boxRowPadding);
		button->resize(thumb.size());
		button->paintRequest(
		) | rpl::on_next([=] {
			auto p = QPainter(button);
			p.drawImage(QRect(QPoint(), thumb.size()), thumb);
		}, button->lifetime());
		button->setClickedCallback([=] {
			controller->show(Box(PhotoBox, image));
		});
	}
	box->addButton(tr::lng_close(), [=] { box->closeBox(); });
}

}

QByteArray CapturePhoto(not_null<UserData*> user) {
	if (!Config::SaveUserInfo.current()
		|| !Config::SaveContactPhotos.current()
		|| !user->isContact()
		|| user->isSelf()
		|| user->isBot()
		|| !user->hasUserpic()) {
		return {};
	}
	auto view = user->createUserpicView();
	const auto image = user->userpicCloudImage(view);
	if (!image || image->isNull()) {
		user->loadUserpic();
		return {};
	}
	const auto scaled = image->scaled(
		kPhotoSide,
		kPhotoSide,
		Qt::KeepAspectRatio,
		Qt::SmoothTransformation);
	auto bytes = QByteArray();
	auto buffer = QBuffer(&bytes);
	auto writer = QImageWriter(&buffer, "JPEG");
	writer.setQuality(82);
	if (!writer.write(scaled) || bytes.size() > kPhotoMaxBytes) {
		return {};
	}
	return bytes;
}

void Record(
		not_null<UserData*> user,
		Field field,
		const QString &before,
		const QString &after,
		QByteArray photo) {
	if (!Config::SaveUserInfo.current() || !user->isLoaded()
		|| user->isSelf() || before == after) {
		return;
	}
	auto &store = Vault::ForSession<Store>(&user->session());
	auto &changes = store.entries[user->id].changes;
	if (int(changes.size()) == kMaxChanges) {
		changes.pop_front();
	}
	changes.push_back({
		.field = field,
		.date = base::unixtime::now(),
		.before = before,
		.after = after,
		.photo = (field == Field::Photo) ? std::move(photo) : QByteArray(),
	});
	TrimPhotos(changes);
	store.file.changed();
}

void RememberInfo(not_null<PeerData*> peer, Info incoming) {
	if (!Config::SaveUserInfo.current() || !peer->isUser() || incoming == Info()) {
		return;
	}
	auto &store = Vault::ForSession<Store>(&peer->session());
	auto &info = store.entries[peer->id].info;
	if (incoming.phoneCountry.isEmpty()) {
		incoming.phoneCountry = info.phoneCountry;
	}
	if (!incoming.registrationDate) {
		incoming.registrationDate = info.registrationDate;
	}
	if (!incoming.nameChangeDate) {
		incoming.nameChangeDate = info.nameChangeDate;
	}
	if (!incoming.photoChangeDate) {
		incoming.photoChangeDate = info.photoChangeDate;
	}
	if (info != incoming) {
		info = std::move(incoming);
		store.file.changed();
	}
}

Info SavedInfo(const PeerData &peer) {
	const auto entry = Find(peer);
	return entry ? entry->info : Info();
}

void AddAction(
		not_null<Window::SessionController*> controller,
		PeerData *peer,
		const Window::PeerMenuCallback &add) {
	if (!Config::SaveUserInfo.current() || !peer || !peer->isUser() || peer->isSelf()) {
		return;
	}
	add(tr::lng_entiny_contact_changes(tr::now), [=] {
		controller->show(Box(ChangesBox, controller, peer));
	}, &st::menuIconInfo);
}

}
