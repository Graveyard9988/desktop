#include "entiny/translate/entiny_translate_menu.h"

#include "boxes/translate_box.h"
#include "boxes/translate_box_content.h"
#include "core/application.h"
#include "core/core_settings.h"
#include "core/ui_integration.h"
#include "data/data_msg_id.h"
#include "data/data_peer.h"
#include "data/data_session.h"
#include "entiny/config/entiny_config.h"
#include "entiny/restrictions/entiny_restrictions.h"
#include "entiny/translate/entiny_http_translate.h"
#include "entiny/translate/entiny_llm_translate.h"
#include "history/history.h"
#include "history/history_item.h"
#include "lang/lang_instance.h"
#include "lang/lang_keys.h"
#include "lang/translate_mtproto_provider.h"
#include "lang/translate_provider.h"
#include "lang/translate_url_provider.h"
#include "main/main_session.h"
#include "ui/boxes/single_choice_box.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/popup_menu.h"
#include "window/window_session_controller.h"
#include "styles/style_menu_icons.h"

#include "base/call_delayed.h"

#include <QtCore/QElapsedTimer>

namespace Entiny::TranslateMenu {
namespace {

[[nodiscard]] Fn<bool(const Ui::TranslateProviderRequest&)> Allowed(
		not_null<Main::Session*> session,
		bool restrictCopy) {
	return [=](const Ui::TranslateProviderRequest &request) {
		if (!restrictCopy) {
			return true;
		}
		const auto peer = session->data().peerLoaded(PeerId(request.peerId));
		if (!peer || !peer->allowsForwarding()) {
			return false;
		}
		const auto item = request.msgId
			? session->data().message(peer, MsgId(request.msgId))
			: nullptr;
		return !request.msgId
			|| (item && !Restrictions::IsCopyRestricted(item));
	};
}

[[nodiscard]] QString ProviderTitle(const QString &key) {
	if (key == u"google"_q) {
		return tr::lng_entiny_translation_google(tr::now);
	} else if (key == u"libre"_q) {
		return tr::lng_entiny_translation_libre(tr::now);
	} else if (key == u"cloud"_q) {
		return tr::lng_entiny_translation_cloud(tr::now);
	} else if (key == u"mymemory"_q) {
		return tr::lng_entiny_translation_mymemory(tr::now);
	} else if (key == u"deepl"_q) {
		return tr::lng_entiny_translation_deepl(tr::now);
	} else if (key == u"microsoft"_q) {
		return tr::lng_entiny_translation_microsoft(tr::now);
	}
	return tr::lng_entiny_translation_stock(tr::now);
}

[[nodiscard]] std::vector<QString> ConfiguredKeys() {
	auto result = std::vector<QString>{ u"telegram"_q };
	if (!Config::ExternalHttpAllowed()) {
		return result;
	}
	result.push_back(u"google"_q);
	if (!Config::LibreTranslateUrl().isEmpty()) {
		result.push_back(u"libre"_q);
	}
	if (!Config::GoogleCloudTranslateKey().isEmpty()) {
		result.push_back(u"cloud"_q);
	}
	if (!Config::DeepLTranslateKey().isEmpty()) {
		result.push_back(u"deepl"_q);
	}
	if (!Config::MicrosoftTranslateKey().isEmpty()) {
		result.push_back(u"microsoft"_q);
	}
	result.push_back(u"mymemory"_q);
	return result;
}

} // namespace

std::unique_ptr<Ui::TranslateProvider> CreateNamed(
		not_null<Main::Session*> session,
		const QString &key,
		bool restrictCopy) {
	if (key == u"telegram"_q || key.isEmpty()) {
		return Ui::CreateNonExternalTranslateProvider(session);
	}
	if (!Config::ExternalHttpAllowed()) {
		return Ui::CreateNonExternalTranslateProvider(session);
	}
	const auto allowed = Allowed(session, restrictCopy);
	auto inner = std::unique_ptr<Ui::TranslateProvider>();
	if (key == u"libre"_q) {
		inner = HttpTranslate::CreateLibre(allowed);
	} else if (key == u"cloud"_q) {
		inner = HttpTranslate::CreateCloud(allowed);
	} else if (key == u"mymemory"_q) {
		inner = HttpTranslate::CreateMyMemory(allowed);
	} else if (key == u"deepl"_q) {
		inner = HttpTranslate::CreateDeepL(allowed);
	} else if (key == u"microsoft"_q) {
		inner = HttpTranslate::CreateMicrosoft(allowed);
	} else if (key == u"google"_q) {
		inner = Ui::CreateGoogleTranslateProvider(allowed);
		if (Config::GoogleTranslateFallback.current()) {
			inner = HttpTranslate::WrapGoogleFallback(std::move(inner));
		}
	} else {
		return Ui::CreateTranslateProvider(session);
	}
	return LlmTranslate::Wrap(session, std::move(inner));
}

void ShowWith(
		not_null<Window::SessionController*> controller,
		not_null<PeerData*> peer,
		MsgId msgId,
		TextWithEntities text,
		bool hasCopyRestriction,
		const QString &key) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		struct State {
			explicit State(
				not_null<Main::Session*> session,
				const QString &key,
				bool restricted)
			: provider(CreateNamed(session, key, !restricted)) {
			}

			std::unique_ptr<Ui::TranslateProvider> provider;
			rpl::variable<LanguageId> to;
		};
		const auto restricted = hasCopyRestriction
			|| Restrictions::IsCopyRestricted(
				IsServerMsgId(msgId)
					? peer->owner().message(peer->id, msgId)
					: nullptr)
			|| !Restrictions::AllowsCopy(peer);
		if (restricted) {
			Ui::TranslateBox(
				box,
				peer,
				msgId,
				text,
				hasCopyRestriction,
				true);
			return;
		}
		const auto state = box->lifetime().make_state<State>(
			&controller->session(),
			key,
			restricted);
		state->to = Ui::ChooseTranslateTo(peer->owner().history(peer));
		const auto request = std::make_shared<Ui::TranslateProviderRequest>(
			Ui::PrepareTranslateProviderRequest(
				state->provider.get(),
				peer,
				msgId,
				text));
		Ui::TranslateBoxContent(box, {
			.text = request->text,
			.hasCopyRestriction = hasCopyRestriction,
			.textContext = Core::TextContext({ .session = &peer->session() }),
			.to = state->to.value(),
			.chooseTo = [=] {
				box->uiShow()->showBox(Ui::ChooseTranslateToBox(
					state->to.current(),
					crl::guard(box, [=](LanguageId id) { state->to = id; })));
			},
			.request = [=](
					LanguageId to,
					Fn<void(Ui::TranslateBoxContentResult)> done) {
				state->provider->request(
					*request,
					to,
					[done = std::move(done)](Ui::TranslateProviderResult result) {
						using ProviderError = Ui::TranslateProviderError;
						using UiError = Ui::TranslateBoxContentError;
						done(Ui::TranslateBoxContentResult{
							.text = std::move(result.text),
							.error = (result.error
									== ProviderError::LocalLanguagePackMissing)
								? UiError::LocalLanguagePackMissing
								: (result.error == ProviderError::None)
								? UiError::None
								: UiError::Unknown,
						});
					});
			},
		});
	}));
}

void AddAction(
		not_null<Ui::PopupMenu*> menu,
		not_null<Window::SessionController*> controller,
		not_null<HistoryItem*> item,
		TextWithEntities text,
		bool hasCopyRestriction,
		bool protectedSource) {
	if (protectedSource
		|| text.text.isEmpty()
		|| Ui::SkipTranslate(&item->history()->session(), text)
		|| ConfiguredKeys().size() < 2) {
		return;
	}
	const auto peer = item->history()->peer;
	const auto msgId = item->fullId().msg;
	menu->addAction(tr::lng_entiny_translate_another(tr::now), [=] {
		controller->show(Box([=](not_null<Ui::GenericBox*> box) {
			auto options = std::vector<QString>();
			auto keys = ConfiguredKeys();
			for (const auto &key : keys) {
				options.push_back(ProviderTitle(key));
			}
			const auto current = Config::TranslationProvider();
			auto initial = 0;
			for (auto i = 0; i != int(keys.size()); ++i) {
				if (keys[i] == current) {
					initial = i;
				}
			}
			::SingleChoiceBox(box, {
				.title = tr::lng_entiny_translate_another(),
				.options = options,
				.initialSelection = initial,
				.callback = [=](int index) {
					if (index < 0 || index >= int(keys.size())) {
						return;
					}
					ShowWith(
						controller,
						peer,
						msgId,
						text,
						hasCopyRestriction,
						keys[index]);
				},
			});
		}));
	}, &st::menuIconTranslate);
}

void TestCurrent(not_null<Window::SessionController*> controller) {
	const auto to = Core::App().settings().translateTo();
	const auto target = to.known()
		? to
		: LanguageId::FromName(Lang::GetInstance().id());
	const auto sample = target.twoLetterCode().startsWith(u"en"_q)
		? TextWithEntities{ u"Bonjour tout le monde"_q }
		: TextWithEntities{ u"Hello, world!"_q };
	const auto key = LlmTranslate::Active(&controller->session())
		? u"llm"_q
		: Config::TranslationProvider();
	auto provider = (key == u"llm"_q)
		? Ui::CreateTranslateProvider(&controller->session())
		: CreateNamed(&controller->session(), key, false);
	const auto elapsed = std::make_shared<QElapsedTimer>();
	elapsed->start();
	const auto held = std::make_shared<std::unique_ptr<Ui::TranslateProvider>>(
		std::move(provider));
	(*held)->request(
		{ .text = sample },
		target,
		crl::guard(controller, [=](Ui::TranslateProviderResult result) {
			const auto ms = elapsed->elapsed();
			if (!result.text || result.text->text.trimmed().isEmpty()) {
				controller->showToast(tr::lng_entiny_translate_test_failed(tr::now));
				return;
			}
			controller->showToast(
				result.text->text
				+ u" · "_q
				+ QString::number(ms)
				+ u" ms"_q);
		}));
}

} // namespace Entiny::TranslateMenu
