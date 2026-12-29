#pragma once

#include "base/basic_types.h"

class UserData;

namespace ChatHelpers {
class Show;
} // namespace ChatHelpers

namespace Entiny::Chats {

void AskMentionName(
	std::shared_ptr<ChatHelpers::Show> show,
	not_null<UserData*> user,
	Fn<void(QString)> done);

} // namespace Entiny::Chats
