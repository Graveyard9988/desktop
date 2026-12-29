#pragma once

class DocumentData;

namespace Entiny::VideoFiles {

[[nodiscard]] bool CanPlay(not_null<const DocumentData*> document);

} // namespace Entiny::VideoFiles
