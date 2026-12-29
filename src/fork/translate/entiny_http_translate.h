#pragma once

#include "lang/translate_provider.h"

#include <memory>

namespace Entiny::HttpTranslate {

[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateLibre(
	Fn<bool(const Ui::TranslateProviderRequest&)> allowed);
[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateCloud(
	Fn<bool(const Ui::TranslateProviderRequest&)> allowed);
[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateMyMemory(
	Fn<bool(const Ui::TranslateProviderRequest&)> allowed);
[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateDeepL(
	Fn<bool(const Ui::TranslateProviderRequest&)> allowed);
[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateMicrosoft(
	Fn<bool(const Ui::TranslateProviderRequest&)> allowed);
[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> CreateBing(
	Fn<bool(const Ui::TranslateProviderRequest&)> allowed);
[[nodiscard]] std::unique_ptr<Ui::TranslateProvider> WrapGoogleFallback(
	std::unique_ptr<Ui::TranslateProvider> inner);

} // namespace Entiny::HttpTranslate
