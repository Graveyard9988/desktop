#include "entiny/chats/entiny_long_messages.h"

#include "base/flat_set.h"
#include "data/data_session.h"
#include "dialogs/dialogs_key.h"
#include "entiny/chats/entiny_message_text_style.h"
#include "entiny/config/entiny_config.h"
#include "history/history.h"
#include "history/history_item.h"
#include "history/view/history_view_element.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "ui/item_text_options.h"
#include "ui/text/text.h"
#include "window/window_session_controller.h"

#include <rpl/rpl.h>

namespace Entiny::LongMessages {
namespace {

constexpr auto kVisibleLines = 8;
constexpr auto kMinHiddenLines = 4;
const auto kShowMore = u"internal:entiny_show_more"_q;

base::flat_set<FullMsgId> Expanded;
base::flat_set<not_null<Main::Session*>> Watched;

[[nodiscard]] TextWithEntities Clipped(
		const TextWithEntities &text,
		int end) {
	auto result = text;
	result.text = text.text.left(end);
	auto entities = EntitiesInText();
	for (const auto &entity : text.entities) {
		if (entity.offset() >= end) {
			continue;
		}
		auto copy = entity;
		copy.updateTextEnd(end);
		if (copy.length() > 0) {
			entities.push_back(copy);
		}
	}
	result.entities = std::move(entities);
	return result;
}

[[nodiscard]] TextWithEntities FullText(not_null<HistoryView::Element*> view) {
	const auto item = view->textItem();
	return item
		? item->translatedTextWithLocalEntities()
		: TextWithEntities();
}

[[nodiscard]] int LineCount(
		const TextWithEntities &text,
		not_null<HistoryItem*> item,
		int width) {
	auto layout = Ui::Text::String();
	layout.setMarkedText(
		Chats::MessageTextStyle(),
		text,
		Ui::ItemTextOptions(item));
	return int(layout.countLinesGeometry(width).size());
}

[[nodiscard]] int FitEnd(
		const TextWithEntities &text,
		not_null<HistoryItem*> item,
		int width,
		int lines) {
	auto low = 0;
	auto high = int(text.text.size());
	while (low < high) {
		const auto mid = (low + high + 1) / 2;
		if (LineCount(Clipped(text, mid), item, width) <= lines) {
			low = mid;
		} else {
			high = mid - 1;
		}
	}
	while (low > 0 && text.text[low - 1].isSpace()) {
		--low;
	}
	return low;
}

void Refresh(not_null<Main::Session*> session) {
	for (const auto &window : session->windows()) {
		const auto history = window->activeChatCurrent().history();
		if (!history) {
			continue;
		}
		for (const auto &block : history->blocks) {
			for (const auto &message : block->messages) {
				session->data().requestItemResize(message->data());
			}
		}
	}
}

} // namespace

void Expand(FullMsgId id, not_null<Main::Session*> session) {
	Expanded.emplace(id);
	if (const auto item = session->data().message(id)) {
		session->data().requestItemResize(item);
	}
}

void Apply(not_null<HistoryView::Element*> view, int width) {
	const auto item = view->data();
	if (item->isService() || view->richpage() || width <= 0) {
		return;
	}
	using Flag = HistoryView::Element::Flag;
	const auto collapsed = (view->_flags & Flag::EntinyCollapsed);
	const auto full = FullText(view);
	if (full.text.isEmpty()) {
		return;
	}
	const auto enabled = Config::CollapseLongMessages.current()
		&& !Expanded.contains(item->fullId())
		&& !item->isSending();
	if (!enabled) {
		if (collapsed) {
			view->setTextWithLinks(full);
		}
		return;
	}
	if (collapsed) {
		view->setTextWithLinks(full);
	}
	const auto lines = LineCount(full, item, width);
	if (lines < kVisibleLines + kMinHiddenLines) {
		return;
	}
	const auto end = FitEnd(full, item, width, kVisibleLines);
	if (end <= 0 || end >= full.text.size()) {
		return;
	}
	auto shortened = Clipped(full, end);
	shortened.text = shortened.text.trimmed() + u"… "_q;
	const auto label = tr::lng_entiny_show_more(tr::now);
	shortened.entities.push_back({
		EntityType::CustomUrl,
		int(shortened.text.size()),
		int(label.size()),
		kShowMore,
	});
	shortened.text += label;
	view->setTextWithLinks(shortened);
	view->_flags |= Flag::EntinyCollapsed;
}

void Start(not_null<Main::Session*> session) {
	if (!Watched.emplace(session).second) {
		return;
	}
	session->lifetime().add([=] {
		Watched.remove(session);
	});
	const auto refresh = [=] {
		Refresh(session);
	};
	Config::CollapseLongMessages.changes() | rpl::on_next(refresh, session->lifetime());
	Config::HideBubbleTails.changes() | rpl::on_next(refresh, session->lifetime());
}

} // namespace Entiny::LongMessages
