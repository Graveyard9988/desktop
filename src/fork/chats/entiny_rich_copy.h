#pragma once

#include "data/data_types.h"

class ApiWrap;

namespace Api {
struct SendAction;
} // namespace Api

namespace Entiny::RichCopy {

[[nodiscard]] bool Forward(
	not_null<ApiWrap*> api,
	Data::ResolvedForwardDraft &&draft,
	Api::SendAction action,
	FnMut<void()> &&successCallback,
	Fn<void(const MessageIdsList &)> sentCallback,
	MessageIdsList *copied = nullptr);

}
