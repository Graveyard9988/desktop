#pragma once

#include "mtproto/sender.h"

class QWidget;

namespace Main {
class Account;
} // namespace Main

namespace Entiny::SessionLogin {

void ShowBotToken(
	not_null<QWidget*> parent,
	not_null<Main::Account*> account,
	Fn<void(const MTPauth_Authorization &)> done,
	Fn<void(QString)> fail,
	Fn<void()> cancelled);
void ShowAuthKey(
	not_null<QWidget*> parent,
	not_null<Main::Account*> account,
	Fn<void()> started,
	Fn<void(const MTPUser &)> user,
	Fn<void(QString)> fail,
	Fn<void()> cancelled);
void ShowTdata(
	not_null<QWidget*> parent,
	not_null<Main::Account*> account,
	Fn<void()> started,
	Fn<void(const MTPUser &)> user,
	Fn<void(QString)> fail,
	Fn<void()> cancelled);

} // namespace Entiny::SessionLogin
