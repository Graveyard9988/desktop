#pragma once

#include "base/basic_types.h"
#include "ui/text/text_entity.h"

#include <vector>

class HistoryItem;

namespace Main {
class Session;
} // namespace Main

namespace Settings {
namespace Builder {
class SectionBuilder;
} // namespace Builder
} // namespace Settings

namespace Ui {
class PopupMenu;
} // namespace Ui

namespace Window {
class SessionController;
} // namespace Window

namespace Entiny::CurrencyLens {

void Start(not_null<Main::Session*> session);

[[nodiscard]] bool Enabled();

[[nodiscard]] TextWithEntities Apply(
	not_null<HistoryItem*> item,
	TextWithEntities text);

[[nodiscard]] bool HasPrices(not_null<HistoryItem*> item);

void ConvertClicked(
	not_null<::Window::SessionController*> controller,
	not_null<HistoryItem*> item,
	const QString &original);

void ShowPrices(
	not_null<::Window::SessionController*> controller,
	not_null<HistoryItem*> item);

void AddAction(
	not_null<::Ui::PopupMenu*> menu,
	not_null<::Window::SessionController*> controller,
	HistoryItem *item);

void AddSettingsRows(Settings::Builder::SectionBuilder &builder);

[[nodiscard]] std::vector<QString> TargetChoices();

} // namespace Entiny::CurrencyLens
