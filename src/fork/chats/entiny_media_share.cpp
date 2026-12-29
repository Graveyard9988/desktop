#include "entiny/chats/entiny_media_share.h"

#include "data/data_document.h"
#include "data/data_document_media.h"
#include "data/data_file_origin.h"
#include "data/data_media_types.h"
#include "data/data_photo.h"
#include "data/data_photo_media.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/restrictions/entiny_restrictions.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "rpl/rpl.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QMimeData>
#include <QtCore/QStandardPaths>
#include <QtCore/QUrl>
#include <QtGui/QClipboard>
#include <QtGui/QGuiApplication>

#include <memory>

namespace Entiny::MediaShare {
namespace {

[[nodiscard]] QString ShareDir() {
	const auto dir = QStandardPaths::writableLocation(
		QStandardPaths::TempLocation)
		+ u"/entiny-share"_q;
	QDir().mkpath(dir);
	return dir;
}

void CopyFile(const QString &path) {
	if (path.isEmpty() || !QFile::exists(path)) {
		return;
	}
	auto mime = std::make_unique<QMimeData>();
	mime->setUrls({ QUrl::fromLocalFile(path) });
	QGuiApplication::clipboard()->setMimeData(mime.release());
}

[[nodiscard]] bool CanShare(HistoryItem *item) {
	if (!item || !item->media()) {
		return false;
	}
	const auto media = item->media();
	if (media->webpage()
		|| (media->ttlSeconds() && !Restrictions::KeepsViewOnce(item))
		|| Restrictions::ForbidsCopy(item)
		|| item->isSponsored()) {
		return false;
	}
	if (const auto document = media->document()) {
		return !document->sticker() && !document->forbidsFileSave();
	}
	return media->photo() != nullptr;
}

void Toast(
		base::weak_ptr<Window::SessionController> controller,
		const QString &text) {
	if (const auto strong = controller.get()) {
		strong->showToast(text);
	}
}

void FinishCopy(
		base::weak_ptr<Window::SessionController> controller,
		const QString &path) {
	if (path.isEmpty() || !QFile::exists(path)) {
		Toast(controller, tr::lng_entiny_media_share_failed(tr::now));
		return;
	}
	CopyFile(path);
	Toast(controller, tr::lng_entiny_media_share_copied(tr::now));
}

[[nodiscard]] bool CopyDocumentIfReady(
		base::weak_ptr<Window::SessionController> controller,
		not_null<DocumentData*> document,
		const QString &savePath) {
	const auto path = document->filepath(true);
	if (!path.isEmpty() && QFile::exists(path)) {
		FinishCopy(controller, path);
		return true;
	} else if (QFile::exists(savePath)) {
		FinishCopy(controller, savePath);
		return true;
	}
	return false;
}

[[nodiscard]] std::shared_ptr<rpl::lifetime> WaitDocument(
		not_null<Window::SessionController*> controller,
		not_null<DocumentData*> document,
		const QString &savePath) {
	const auto weak = base::make_weak(controller);
	const auto watch = std::make_shared<rpl::lifetime>();
	controller->session().lifetime().add([watch] { watch->destroy(); });
	const auto id = document->id;
	controller->session().data().documentLoadProgress(
	) | rpl::filter([=](not_null<DocumentData*> current) {
		return current->id == id;
	}) | rpl::on_next([=](not_null<DocumentData*> current) {
		if (current->loading()) {
			return;
		} else if (CopyDocumentIfReady(weak, current, savePath)) {
			watch->destroy();
			return;
		}
		Toast(weak, tr::lng_entiny_media_share_failed(tr::now));
		watch->destroy();
	}, *watch);
	return watch;
}

[[nodiscard]] bool CopyPhotoIfReady(
		base::weak_ptr<Window::SessionController> controller,
		const std::shared_ptr<Data::PhotoMedia> &view,
		const QString &path) {
	if (!view || !view->loaded()) {
		return false;
	} else if (view->saveToFile(path)) {
		FinishCopy(controller, path);
		return true;
	}
	Toast(controller, tr::lng_entiny_media_share_failed(tr::now));
	return true;
}

[[nodiscard]] std::shared_ptr<rpl::lifetime> WaitPhoto(
		not_null<Window::SessionController*> controller,
		not_null<PhotoData*> photo,
		std::shared_ptr<Data::PhotoMedia> view,
		const QString &path) {
	const auto weak = base::make_weak(controller);
	const auto watch = std::make_shared<rpl::lifetime>();
	controller->session().lifetime().add([watch] { watch->destroy(); });
	const auto id = photo->id;
	controller->session().data().photoLoadProgress(
	) | rpl::filter([=](not_null<PhotoData*> current) {
		return current->id == id;
	}) | rpl::on_next([=](not_null<PhotoData*> current) {
		if (CopyPhotoIfReady(weak, view, path)) {
			watch->destroy();
			return;
		} else if (!current->loading(Data::PhotoSize::Large)) {
			Toast(weak, tr::lng_entiny_media_share_failed(tr::now));
			watch->destroy();
		}
	}, *watch);
	return watch;
}

void ShareItem(
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item) {
	const auto media = item->media();
	if (!media) {
		return;
	}
	if (const auto document = media->document()) {
		const auto path = document->filepath(true);
		if (!path.isEmpty()) {
			FinishCopy(base::make_weak(controller), path);
			return;
		}
		const auto name = DocumentFileNameForSave(
			document,
			true,
			QString(),
			QDir(ShareDir()),
			item->date());
		if (name.isEmpty()) {
			controller->showToast(tr::lng_entiny_media_share_failed(tr::now));
			return;
		}
		const auto watch = WaitDocument(controller, document, name);
		document->save(item->fullId(), name);
		if (CopyDocumentIfReady(base::make_weak(controller), document, name)) {
			watch->destroy();
			return;
		} else if (!document->loading()) {
			watch->destroy();
			controller->showToast(tr::lng_entiny_media_share_failed(tr::now));
			return;
		}
		controller->showToast(tr::lng_entiny_media_share_saving(tr::now));
		return;
	}
	if (const auto photo = media->photo()) {
		const auto view = photo->createMediaView();
		const auto path = ShareDir()
			+ u"/photo_"_q
			+ QString::number(photo->id)
			+ u".jpg"_q;
		if (view && view->loaded() && view->saveToFile(path)) {
			FinishCopy(base::make_weak(controller), path);
			return;
		}
		const auto watch = WaitPhoto(controller, photo, view, path);
		photo->load(Data::PhotoSize::Large, item->fullId());
		if (CopyPhotoIfReady(base::make_weak(controller), view, path)) {
			watch->destroy();
			return;
		} else if (!photo->loading(Data::PhotoSize::Large)) {
			watch->destroy();
			controller->showToast(tr::lng_entiny_media_share_failed(tr::now));
			return;
		}
		controller->showToast(tr::lng_entiny_media_share_saving(tr::now));
	}
}

} // namespace

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		HistoryItem *item) {
	if (!Config::MediaShare.current() || !CanShare(item)) {
		return;
	}
	const auto id = item->fullId();
	menu->addAction(tr::lng_entiny_media_share(tr::now), [=] {
		if (const auto current = controller->session().data().message(id)) {
			ShareItem(controller, current);
		}
	}, &st::menuIconShare);
}

} // namespace Entiny::MediaShare
