#pragma once

#include "base/basic_types.h"
#include "ui/text/text_entity.h"

#include <memory>

class HistoryItem;
class PeerData;
struct LanguageId;
struct MsgId;

namespace Main {
class Session;
} // namespace Main

namespace Ui {
class PopupMenu;
class TranslateProvider;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::TranslateMenu {

void TestCurrent(not_null<Window::SessionController*> controller);

void AddAction(
	not_null<Ui::PopupMenu*> menu,
	not_null<Window::SessionController*> controller,
	not_null<HistoryItem*> item,
	TextWithEntities text,
	bool hasCopyRestriction,
	bool protectedSource);

[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateNamed(
	not_null<Main::Session*> session,
	const QString &key,
	bool restrictCopy);

void ShowWith(
	not_null<Window::SessionController*> controller,
	not_null<PeerData*> peer,
	MsgId msgId,
	TextWithEntities text,
	bool hasCopyRestriction,
	const QString &key);

} // namespace Entiny::TranslateMenu
