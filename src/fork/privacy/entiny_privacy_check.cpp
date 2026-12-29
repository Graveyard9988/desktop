#include "entiny/privacy/entiny_privacy_check.h"

#include "api/api_authorizations.h"
#include "api/api_cloud_password.h"
#include "api/api_user_privacy.h"
#include "apiwrap.h"
#include "boxes/abstract_box.h"
#include "core/core_cloud_password.h"
#include "lang/lang_keys.h"
#include "main/main_session.h"
#include "settings/cloud_password/settings_cloud_password_start.h"
#include "settings/sections/settings_active_sessions.h"
#include "settings/sections/settings_privacy_security.h"
#include "settings/sections/settings_websites.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/labels.h"
#include "window/window_session_controller.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"

#include <algorithm>

namespace Entiny::PrivacyCheck {
namespace {

using Key = Api::UserPrivacy::Key;
using Option = Api::UserPrivacy::Option;

[[nodiscard]] QString OptionText(Option option) {
	switch (option) {
	case Option::Everyone: return tr::lng_edit_privacy_everyone(tr::now);
	case Option::Contacts: return tr::lng_edit_privacy_contacts(tr::now);
	case Option::CloseFriends: return tr::lng_edit_privacy_close_friends(tr::now);
	case Option::Nobody: return tr::lng_edit_privacy_nobody(tr::now);
	}
	return tr::lng_entiny_privacy_check_unknown(tr::now);
}

[[nodiscard]] rpl::producer<QString> WithValue(
		rpl::producer<QString> title,
		rpl::producer<QString> value) {
	return rpl::combine(
		std::move(title),
		std::move(value),
		[](const QString &left, const QString &right) {
			return left + u"  ·  "_q + right;
		});
}

void AddPrivacyRow(
		not_null<Ui::GenericBox*> box,
		not_null<Window::SessionController*> controller,
		rpl::producer<QString> title,
		Key key) {
	auto &privacy = controller->session().api().userPrivacy();
	privacy.reload(key);
	const auto button = box->addRow(object_ptr<Ui::SettingsButton>(
		box,
		WithValue(
			std::move(title),
			rpl::single(tr::lng_entiny_privacy_check_unknown(tr::now))
				| rpl::then(privacy.value(key) | rpl::map(
					[](const Api::UserPrivacy::Rule &rule) {
						return OptionText(rule.option);
					}))),
		st::settingsButtonNoIcon));
	button->setClickedCallback([=] {
		controller->showSettings(Settings::PrivacySecurityId());
	});
}

} // namespace

void Show(not_null<Window::SessionController*> controller) {
	controller->show(Box([=](not_null<Ui::GenericBox*> box) {
		box->setTitle(tr::lng_entiny_privacy_check());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_privacy_check_about(),
			st::boxLabel));
		AddPrivacyRow(
			box,
			controller,
			tr::lng_settings_phone_number_privacy(),
			Key::PhoneNumber);
		AddPrivacyRow(
			box,
			controller,
			tr::lng_edit_privacy_phone_number_find(),
			Key::AddedByPhone);
		AddPrivacyRow(
			box,
			controller,
			tr::lng_settings_profile_photo_privacy(),
			Key::ProfilePhoto);
		AddPrivacyRow(
			box,
			controller,
			tr::lng_settings_forwards_privacy(),
			Key::Forwards);
		AddPrivacyRow(
			box,
			controller,
			tr::lng_settings_calls(),
			Key::Calls);
		AddPrivacyRow(
			box,
			controller,
			tr::lng_settings_calls_peer_to_peer_title(),
			Key::CallsPeer2Peer);

		auto &session = controller->session();
		session.api().cloudPassword().reload();
		const auto password = box->addRow(object_ptr<Ui::SettingsButton>(
			box,
			WithValue(
				tr::lng_settings_cloud_password_start_title(),
				rpl::single(tr::lng_entiny_privacy_check_unknown(tr::now))
					| rpl::then(session.api().cloudPassword().state(
					) | rpl::map([](const Core::CloudPasswordState &state) {
						return state.hasPassword
							? tr::lng_settings_cloud_password_on(tr::now)
							: tr::lng_settings_cloud_password_off(tr::now);
					}))),
			st::settingsButtonNoIcon));
		password->setClickedCallback([=] {
			controller->showSettings(Settings::CloudPasswordStartId());
		});

		session.api().authorizations().reload();
		const auto sessions = box->addRow(object_ptr<Ui::SettingsButton>(
			box,
			WithValue(
				tr::lng_settings_sessions_title(),
				rpl::single(tr::lng_entiny_privacy_check_unknown(tr::now))
					| rpl::then(session.api().authorizations().totalValue(
					) | rpl::map([](int total) {
						const auto others = std::max(total - 1, 0);
						return !others
							? tr::lng_entiny_privacy_check_only_this(tr::now)
							: tr::lng_entiny_privacy_check_other_sessions(
								tr::now,
								lt_count,
								others);
					}))),
			st::settingsButtonNoIcon));
		sessions->setClickedCallback([=] {
			controller->showSettings(Settings::SessionsId());
		});

		const auto websites = box->addRow(object_ptr<Ui::SettingsButton>(
			box,
			tr::lng_settings_connected_title(),
			st::settingsButtonNoIcon));
		websites->setClickedCallback([=] {
			controller->showSettings(Settings::WebsitesId());
		});

		box->addButton(tr::lng_close(), [=] { box->closeBox(); });
	}));
}

} // namespace Entiny::PrivacyCheck
