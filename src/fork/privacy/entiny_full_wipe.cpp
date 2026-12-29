#include "entiny/privacy/entiny_full_wipe.h"

#include "core/application.h"
#include "lang/lang_keys.h"
#include "settings.h"
#include "ui/boxes/confirm_box.h"
#include "window/window_session_controller.h"

#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QFileInfo>

namespace Entiny::FullWipe {
namespace {

[[nodiscard]] QString Root() {
	return cWorkingDir() + u"tdata/"_q;
}

[[nodiscard]] QString Marker() {
	return Root() + u"entiny_full_wipe"_q;
}

[[nodiscard]] bool KeepName(const QString &name) {
	return name.startsWith(u"key_"_q)
		|| name.startsWith(u"wallet_keyring_"_q)
		|| name == u"entiny_settings.json"_q
		|| name == u"settings"_q
		|| name == u"settings0"_q
		|| name == u"settings1"_q
		|| name == u"settingss"_q
		|| name == u"experimental_options.json"_q
		|| name == u"shortcuts-default.json"_q
		|| name == u"shortcuts-custom.json"_q
		|| name == u"entiny_full_wipe"_q;
}

void RemovePath(const QString &path) {
	const auto info = QFileInfo(path);
	if (info.isSymLink() || info.isFile()) {
		QFile::remove(path);
		return;
	}
	if (!info.isDir()) {
		return;
	}
	QDir dir(path);
	const auto entries = dir.entryInfoList(
		QDir::Dirs | QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
	for (const auto &entry : entries) {
		RemovePath(entry.absoluteFilePath());
	}
	dir.rmdir(path);
}

}

void RunIfRequested() {
	const auto marker = Marker();
	if (!QFile::exists(marker)) {
		return;
	}
	QFile::remove(marker);
	QDir dir(Root());
	const auto entries = dir.entryInfoList(
		QDir::Dirs | QDir::Files | QDir::Hidden | QDir::NoDotAndDotDot);
	for (const auto &entry : entries) {
		if (!KeepName(entry.fileName())) {
			RemovePath(entry.absoluteFilePath());
		}
	}
}

void Confirm(not_null<Window::SessionController*> controller) {
	controller->show(Ui::MakeConfirmBox({
		.text = tr::lng_entiny_full_wipe_confirm(),
		.confirmed = [=] {
			QDir().mkpath(Root());
			QFile file(Marker());
			if (file.open(QIODevice::WriteOnly)) {
				file.close();
				Core::Restart();
			}
		},
		.confirmText = tr::lng_entiny_full_wipe_action(),
		.title = tr::lng_entiny_full_wipe(),
	}));
}

}
