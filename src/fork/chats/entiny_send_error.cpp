#include "entiny/chats/entiny_send_error.h"

#include "base/flat_map.h"
#include "base/flat_set.h"
#include "core/application.h"
#include "entiny/config/entiny_config.h"
#include "lang/lang_keys.h"
#include "window/window_controller.h"
#include "window/window_session_controller.h"

namespace Entiny::SendError {
namespace {

constexpr auto kBulletinInterval = 5 * 60 * crl::time(1000);

base::flat_set<mtpRequestId> Watched;
base::flat_map<mtpRequestId, int> Counts;
crl::time LastShown = 0;

} // namespace

void Watch(mtpRequestId requestId) {
	if (requestId) {
		Watched.emplace(requestId);
	}
}

void Note(const MTP::Error &error, mtpRequestId requestId) {
	if (!Config::SendServerError.current()
		|| error.code() < 500
		|| !requestId
		|| !Watched.contains(requestId)) {
		return;
	}
	const auto count = ++Counts[requestId];
	if (count < 2) {
		return;
	}
	const auto now = crl::now();
	if (LastShown && (now - LastShown < kBulletinInterval)) {
		return;
	}
	const auto window = Core::App().activeWindow();
	const auto controller = window ? window->sessionController() : nullptr;
	if (!controller) {
		return;
	}
	LastShown = now;
	controller->showToast(
		tr::lng_entiny_send_server_error(tr::now)
		+ '\n'
		+ QString::number(error.code())
		+ ' '
		+ error.type());
}

} // namespace Entiny::SendError
