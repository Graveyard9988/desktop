#include "entiny/chats/entiny_mention_name.h"

#include "boxes/abstract_box.h"
#include "chat_helpers/compose/compose_show.h"
#include "data/data_user.h"
#include "lang/lang_keys.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "styles/style_boxes.h"
#include "styles/style_layers.h"

namespace Entiny::Chats {

void AskMentionName(
		std::shared_ptr<ChatHelpers::Show> show,
		not_null<UserData*> user,
		Fn<void(QString)> done) {
	show->showBox(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_entiny_mention_insert_title());
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_entiny_mention_insert_title(),
			user->name()));
		field->selectAll();
		const auto submit = [=] {
			const auto text = field->getLastText().trimmed();
			if (text.isEmpty()) {
				field->showError();
				return;
			}
			box->closeBox();
			done(text);
		};
		box->addButton(tr::lng_box_ok(), submit);
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		field->submits(
		) | rpl::on_next(submit, field->lifetime());
	}));
}

} // namespace Entiny::Chats
