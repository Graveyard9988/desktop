#pragma once

#include "mtproto/mtproto_response.h"

namespace Entiny::SendError {

void Watch(mtpRequestId requestId);

void Note(const MTP::Error &error, mtpRequestId requestId);

} // namespace Entiny::SendError
