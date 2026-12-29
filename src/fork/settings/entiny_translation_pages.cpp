#include "entiny/settings/entiny_page_builders.h"

#include "entiny/config/entiny_config.h"
#include "entiny/settings/entiny_chats_settings.h"
#include "entiny/settings/entiny_toggle_row.h"
#include "entiny/translate/entiny_ai_client.h"
#include "entiny/translate/entiny_ai_profiles.h"
#include "entiny/translate/entiny_draft_translation.h"
#include "entiny/translate/entiny_glossary.h"
#include "entiny/translate/entiny_glossary_plugin.h"
#include "entiny/translate/entiny_translate_menu.h"
#include "lang/lang_keys.h"
#include "settings/settings_builder.h"
#include "ui/boxes/confirm_box.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/fields/input_field.h"
#include "window/window_session_controller.h"
#include "styles/style_entiny_settings.h"
#include "styles/style_settings.h"

namespace Settings::EntinyPages {

using Builder::SectionBuilder;

namespace Config = ::Entiny::Config;

namespace {

void RequestExternalHttpConsent(
		not_null<Window::SessionController*> controller,
		Fn<void()> enabled) {
	controller->show(Ui::MakeConfirmBox({
		.text = tr::lng_entiny_external_http_warning(),
		.confirmed = [=](Fn<void()> close) {
			close();
			Config::SetExternalHttpAllowed(true);
			enabled();
		},
		.confirmText = tr::lng_allow_bot(),
	}));
}

} // namespace

void BuildAi(SectionBuilder &builder) {
	const auto controller = builder.controller();
	builder.addSkip();
	builder.addButton({
		.id = u"entiny/ai-provider-profiles"_q,
		.title = tr::lng_entiny_ai_profiles(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] { controller->show(Box(::Entiny::AiProfiles::Show, controller)); },
	});
	AddEntinyToggle(
		builder,
		u"entiny/ai-compose"_q,
		tr::lng_entiny_ai_compose(),
		Config::AiCompose);
	AddEntinyToggle(
		builder,
		u"entiny/free-transcription"_q,
		tr::lng_entiny_free_transcription(),
		Config::FreeTranscription);
	AddEntinyToggle(
		builder,
		u"entiny/ai-summary"_q,
		tr::lng_entiny_ai_summary(),
		Config::AiSummary);
	AddEntinyToggle(
		builder,
		u"entiny/ai-allow-insecure"_q,
		tr::lng_entiny_ai_allow_insecure(),
		Config::AllowInsecureAi);
	builder.addSectionButton({
		.title = tr::lng_entiny_translator(),
		.targetSection = EntinyTranslatorId(),
		.icon = { &st::entinyIconTranslator },
	});
	builder.addSkip();
}

void BuildTranslator(SectionBuilder &builder) {
	const auto controller = builder.controller();
	builder.addSkip();
	AddEntinyToggle(
		builder,
		u"entiny/free-translation"_q,
		tr::lng_entiny_free_translation(),
		Config::FreeChatTranslation);
	AddEntinyToggle(
		builder,
		u"entiny/auto-translate-all"_q,
		tr::lng_entiny_auto_translate_all(),
		Config::AutoTranslateAll);
	AddEntinyToggle(
		builder,
		u"entiny/llm-translate"_q,
		tr::lng_entiny_llm_translate(),
		Config::LlmTranslate);
	builder.addButton({
		.id = u"entiny/external-http-consent"_q,
		.title = tr::lng_entiny_external_http(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				SingleChoiceBox(box, {
					.title = tr::lng_entiny_external_http(),
					.options = {
						tr::lng_entiny_external_http_off(tr::now),
						tr::lng_allow_bot(tr::now),
					},
					.initialSelection = Config::ExternalHttpAllowed() ? 1 : 0,
					.callback = [=](int index) {
						if (index == 0) {
							Config::SetExternalHttpAllowed(false);
							Config::SetTranslationProvider(u"telegram"_q);
						} else if (!Config::ExternalHttpAllowed()) {
							RequestExternalHttpConsent(controller, [] {});
						}
					},
				});
			}));
		},
	});
	builder.addButton({
		.id = u"entiny/translation-provider"_q,
		.title = tr::lng_entiny_translation_provider(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				SingleChoiceBox(box, {
					.title = tr::lng_entiny_translation_provider(),
					.options = {
						tr::lng_entiny_translation_stock(tr::now),
						tr::lng_entiny_translation_google(tr::now),
						tr::lng_entiny_translation_libre(tr::now),
						tr::lng_entiny_translation_cloud(tr::now),
						tr::lng_entiny_translation_mymemory(tr::now),
						tr::lng_entiny_translation_deepl(tr::now),
						tr::lng_entiny_translation_microsoft(tr::now),
					},
					.initialSelection = [&] {
						const auto provider = Config::TranslationProvider();
						return (provider == u"google"_q) ? 1
							: (provider == u"libre"_q) ? 2
							: (provider == u"cloud"_q) ? 3
							: (provider == u"mymemory"_q) ? 4
							: (provider == u"deepl"_q) ? 5
							: (provider == u"microsoft"_q) ? 6
							: 0;
					}(),
					.callback = [=](int index) {
						const auto apply = [=] {
							Config::SetTranslationProvider(
								(index == 1) ? u"google"_q
								: (index == 2) ? u"libre"_q
								: (index == 3) ? u"cloud"_q
								: (index == 4) ? u"mymemory"_q
								: (index == 5) ? u"deepl"_q
								: (index == 6) ? u"microsoft"_q
								: u"telegram"_q);
						};
						if (index == 0) {
							apply();
						} else if (Config::ExternalHttpAllowed()) {
							apply();
						} else {
							RequestExternalHttpConsent(controller, apply);
						}
					},
				});
			}));
		},
	});
	builder.addButton({
		.id = u"entiny/libre-translate"_q,
		.title = tr::lng_entiny_translation_libre(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::lng_entiny_translation_libre());
				const auto url = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					tr::lng_entiny_libre_translate_url(),
					Config::LibreTranslateUrl()));
				const auto key = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					tr::lng_entiny_libre_translate_key(),
					Config::LibreTranslateKey()));
				box->addButton(tr::lng_settings_save(), [=] {
					auto value = url->getLastText().trimmed();
					if (!value.isEmpty() && !value.contains(u"://"_q)) {
						value = u"https://"_q + value;
					}
					if (!value.isEmpty()
						&& !::Entiny::AiClient::EndpointAllowed(value)) {
						url->showError();
						return;
					}
					Config::SetLibreTranslateUrl(value);
					Config::SetLibreTranslateKey(key->getLastText().trimmed());
					box->closeBox();
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}));
		},
	});
	builder.addButton({
		.id = u"entiny/google-cloud-translate"_q,
		.title = tr::lng_entiny_translation_cloud(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::lng_entiny_translation_cloud());
				const auto key = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					tr::lng_entiny_google_cloud_translate_key(),
					Config::GoogleCloudTranslateKey()));
				box->addButton(tr::lng_settings_save(), [=] {
					Config::SetGoogleCloudTranslateKey(key->getLastText().trimmed());
					box->closeBox();
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}));
		},
	});
	builder.addButton({
		.id = u"entiny/deepl-translate"_q,
		.title = tr::lng_entiny_translation_deepl(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::lng_entiny_translation_deepl());
				const auto key = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					tr::lng_entiny_deepl_translate_key(),
					Config::DeepLTranslateKey()));
				box->addButton(tr::lng_settings_save(), [=] {
					Config::SetDeepLTranslateKey(key->getLastText().trimmed());
					box->closeBox();
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}));
		},
	});
	builder.addButton({
		.id = u"entiny/microsoft-translate"_q,
		.title = tr::lng_entiny_translation_microsoft(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::lng_entiny_translation_microsoft());
				const auto key = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					tr::lng_entiny_microsoft_translate_key(),
					Config::MicrosoftTranslateKey()));
				const auto region = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					tr::lng_entiny_microsoft_translate_region(),
					Config::MicrosoftTranslateRegion()));
				box->addButton(tr::lng_settings_save(), [=] {
					Config::SetMicrosoftTranslateKey(key->getLastText().trimmed());
					Config::SetMicrosoftTranslateRegion(region->getLastText());
					box->closeBox();
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}));
		},
	});
	builder.addButton({
		.id = u"entiny/translate-test"_q,
		.title = tr::lng_entiny_translate_test(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] { ::Entiny::TranslateMenu::TestCurrent(controller); },
	});
	AddEntinyToggle(
		builder,
		u"entiny/google-translate-fallback"_q,
		tr::lng_entiny_translate_fallback(),
		Config::GoogleTranslateFallback);
	builder.addButton({
		.id = u"entiny/translate-style"_q,
		.title = tr::lng_entiny_translate_style(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				SingleChoiceBox(box, {
					.title = tr::lng_entiny_translate_style(),
					.options = {
						tr::lng_entiny_archive_default(tr::now),
						tr::lng_entiny_translate_natural(tr::now),
						tr::lng_entiny_translate_literal(tr::now),
						tr::lng_entiny_translate_business(tr::now),
						tr::lng_entiny_translate_casual(tr::now),
						tr::lng_entiny_translate_technical(tr::now),
						tr::lng_entiny_translate_custom(tr::now),
					},
					.initialSelection = Config::TranslationStyle(),
					.callback = [](int index) {
						Config::SetTranslationStyle(index);
					},
				});
			}));
		},
		.shown = Config::LlmTranslate.value(),
	});
	builder.addButton({
		.id = u"entiny/translate-llm-prompt"_q,
		.title = tr::lng_entiny_translate_llm_prompt(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box([=](not_null<Ui::GenericBox*> box) {
				box->setTitle(tr::lng_entiny_translate_llm_prompt());
				const auto field = box->addRow(object_ptr<Ui::InputField>(
					box,
					st::defaultInputField,
					tr::lng_entiny_translate_llm_prompt(),
					Config::TranslationLlmPrompt()));
				box->addButton(tr::lng_settings_save(), [=] {
					Config::SetTranslationLlmPrompt(field->getLastText());
					box->closeBox();
				});
				box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
			}));
		},
		.shown = Config::LlmTranslate.value(),
	});
	AddEntinyToggle(
		builder,
		u"entiny/translate-on-send"_q,
		tr::lng_entiny_translate_on_send(),
		Config::TranslateOnSend);
	AddEntinyToggle(
		builder,
		u"entiny/input-translate"_q,
		tr::lng_entiny_input_translate(),
		Config::InputTranslate);
	const auto outgoingEnabled = [] {
		return rpl::combine(
			Config::TranslateOnSend.value(),
			Config::InputTranslate.value(),
			[](bool send, bool input) { return send || input; });
	};
	builder.addButton({
		.id = u"entiny/outgoing-translation-language"_q,
		.title = tr::lng_entiny_outgoing_translation_language(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			::Entiny::DraftTranslation::ChooseLanguage(controller);
		},
		.shown = outgoingEnabled(),
	});
	AddEntinyToggle(
		builder,
		u"entiny/translate-chat-controls"_q,
		tr::lng_entiny_translate_chat_controls(),
		Config::TranslateChatControls,
		outgoingEnabled());
	builder.addSkip();
	AddEntinyToggle(
		builder,
		u"entiny/translation-glossary"_q,
		tr::lng_entiny_translation_glossary(),
		Config::TranslationGlossary);
	builder.addButton({
		.id = u"entiny/glossary-edit"_q,
		.title = tr::lng_entiny_glossary_edit(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] {
			controller->show(Box(::Entiny::Glossary::Edit, controller));
		},
	});
	builder.addButton({
		.id = u"entiny/glossary-plugin"_q,
		.title = tr::lng_entiny_glossary_plugin(),
		.st = &st::settingsButtonNoIcon,
		.onClick = [=] { ::Entiny::ShowGlossaryPlugin(controller); },
	});
	builder.addSkip();
}

} // namespace Settings::EntinyPages
