#include "entiny/accounts/entiny_session_login.h"

#include "boxes/abstract_box.h"
#include "config.h"
#include "core/file_utilities.h"
#include "core/utils.h"
#include "lang/lang_keys.h"
#include "main/main_account.h"
#include "main/main_domain.h"
#include "mtproto/mtproto_auth_key.h"
#include "mtproto/sender.h"
#include "storage/details/storage_file_utilities.h"
#include "storage/details/storage_settings_scheme.h"
#include "storage/serialize_common.h"
#include "ui/layers/generic_box.h"
#include "ui/widgets/buttons.h"
#include "ui/widgets/fields/input_field.h"
#include "ui/widgets/fields/password_input.h"
#include "ui/widgets/labels.h"
#include "styles/style_layers.h"
#include "styles/style_settings.h"
#include "styles/style_widgets.h"

#include <QtCore/QFileInfo>
#include <QtCore/QRegularExpression>

#include <cstring>

namespace Entiny::SessionLogin {
namespace {

constexpr auto kWideIdsTag = ~uint64(0);
constexpr auto kKeyDataMagic = quint32(0x4B443200);
constexpr auto kKeyDataFormatVersion = quint32(2);
constexpr auto kMaxWrapCount = quint32(2);

struct ImportedAccount {
	int index = 0;
	QByteArray authorization;
};

struct ApiSlot {
	MTP::Instance *instance = nullptr;
	std::unique_ptr<MTP::Sender> sender;
};

[[nodiscard]] MTP::Sender &Api(not_null<Main::Account*> account) {
	auto &slot = *account->lifetime().make_state<ApiSlot>();
	if (slot.instance != &account->mtp()) {
		slot.sender = std::make_unique<MTP::Sender>(&account->mtp());
		slot.instance = &account->mtp();
	}
	return *slot.sender;
}

void WatchCancel(
		not_null<Ui::GenericBox*> box,
		Fn<void()> cancelled,
		const std::shared_ptr<bool> &submitted) {
	box->boxClosing() | rpl::on_next([=] {
		if (!*submitted && cancelled) {
			cancelled();
		}
	}, box->lifetime());
}

[[nodiscard]] QString TdataPath(QString path) {
	while (path.endsWith('/') || path.endsWith('\\')) {
		path.chop(1);
	}
	const auto hasKey = [&](const QString &base) {
		return QFileInfo::exists(base + u"/key_datas"_q)
			|| QFileInfo::exists(base + u"/key_data0"_q)
			|| QFileInfo::exists(base + u"/key_data1"_q);
	};
	if (hasKey(path)) {
		return path + '/';
	}
	const auto nested = path + u"/tdata"_q;
	if (hasKey(nested)) {
		return nested + '/';
	}
	return {};
}

[[nodiscard]] Storage::FileKey DataNameKey(const QString &dataName) {
	const auto utf = dataName.toUtf8();
	Storage::FileKey hash[2] = { 0 };
	hashMd5(utf.constData(), utf.size(), hash);
	return hash[0];
}

[[nodiscard]] QByteArray ParseAuthKey(QString text) {
	text = text.trimmed();
	text.remove(QRegularExpression(u"[\\s:]"_q));
	if (text.size() == MTP::AuthKey::kSize * 2) {
		const auto bytes = QByteArray::fromHex(text.toLatin1());
		return (bytes.size() == MTP::AuthKey::kSize) ? bytes : QByteArray();
	}
	const auto decoded = QByteArray::fromBase64(
		text.toLatin1(),
		QByteArray::Base64Encoding | QByteArray::AbortOnBase64DecodingErrors);
	return (decoded.size() == MTP::AuthKey::kSize) ? decoded : QByteArray();
}

[[nodiscard]] QByteArray SerializeAuthorization(
		quint64 userId,
		qint32 dcId,
		const QByteArray &key) {
	if (key.size() != MTP::AuthKey::kSize || dcId <= 0) {
		return {};
	}
	auto data = MTP::AuthKey::Data();
	memcpy(data.data(), key.constData(), key.size());
	const auto auth = MTP::AuthKey(data);
	auto result = QByteArray();
	QDataStream stream(&result, QIODevice::WriteOnly);
	stream.setVersion(QDataStream::Qt_5_1);
	stream << quint64(kWideIdsTag) << userId << dcId;
	stream << qint32(1) << dcId;
	auth.write(stream);
	stream << qint32(0);
	return result;
}

[[nodiscard]] MTP::AuthKeyPtr UnwrapKey(
		const QByteArray &encrypted,
		const MTP::AuthKeyPtr &wrapKey) {
	if (!wrapKey) {
		return nullptr;
	}
	Storage::details::EncryptedDescriptor data;
	if (!Storage::details::DecryptLocal(data, encrypted, wrapKey)) {
		return nullptr;
	}
	auto key = Serialize::read<MTP::AuthKey::Data>(data.stream);
	if (data.stream.status() != QDataStream::Ok || !data.stream.atEnd()) {
		return nullptr;
	}
	return std::make_shared<MTP::AuthKey>(key);
}

enum class OpenResult {
	Ok,
	NeedPasscode,
	Failed,
};

struct OpenedTdata {
	MTP::AuthKeyPtr localKey;
	std::vector<int> indices;
	QString dataName;
	OpenResult result = OpenResult::Failed;
};

[[nodiscard]] bool ReadKeyFile(
		Storage::details::FileReadDescriptor &file,
		const QString &path,
		const QString &dataName) {
	return Storage::details::ReadFile(file, u"key_"_q + dataName, path);
}

[[nodiscard]] OpenedTdata OpenTdata(
		const QString &path,
		const QByteArray &passcode) {
	auto opened = OpenedTdata();
	Storage::details::FileReadDescriptor file;
	auto dataName = QString(cDataFile());
	if (!ReadKeyFile(file, path, dataName)) {
		dataName = u"data"_q;
		if (dataName == cDataFile() || !ReadKeyFile(file, path, dataName)) {
			return opened;
		}
	}
	opened.dataName = dataName;
	auto openSalt = QByteArray();
	auto openKeyEncrypted = QByteArray();
	auto infoEncrypted = QByteArray();
	file.stream >> openSalt >> openKeyEncrypted >> infoEncrypted;
	if (!Storage::details::CheckStreamStatus(file.stream)
		|| openSalt.size() != LocalEncryptSaltSize) {
		return opened;
	}
	auto legacy = file.stream.atEnd();
	auto committed = quint32();
	auto wraps = std::vector<Storage::details::PasscodeKdf>();
	auto wrapSalts = std::vector<QByteArray>();
	auto wrapKeys = std::vector<QByteArray>();
	auto wrapGenerations = std::vector<quint32>();
	if (!legacy) {
		auto trailer = QByteArray();
		file.stream >> trailer;
		if (!Storage::details::CheckStreamStatus(file.stream)) {
			return opened;
		}
		QBuffer buffer(&trailer);
		if (!buffer.open(QIODevice::ReadOnly)) {
			return opened;
		}
		QDataStream inner(&buffer);
		inner.setVersion(QDataStream::Qt_5_1);
		auto magic = quint32();
		auto formatVersion = quint32();
		auto wrapCount = quint32();
		inner >> magic >> formatVersion >> committed >> wrapCount;
		if (!Storage::details::CheckStreamStatus(inner)
			|| magic != kKeyDataMagic
			|| formatVersion > kKeyDataFormatVersion
			|| wrapCount > kMaxWrapCount) {
			return opened;
		}
		for (auto i = quint32(); i != wrapCount; ++i) {
			auto kdf = Storage::details::PasscodeKdf();
			auto generation = quint32();
			auto salt = QByteArray();
			auto keyEncrypted = QByteArray();
			inner >> kdf.kind
				>> generation
				>> kdf.memory
				>> kdf.time
				>> kdf.parallel
				>> salt
				>> keyEncrypted;
			if (!Storage::details::CheckStreamStatus(inner)
				|| !kdf.valid()
				|| !kdf.costWithinLimits()
				|| salt.size() < Storage::details::kPasscodeSaltMinSize) {
				return opened;
			}
			wraps.push_back(kdf);
			wrapSalts.push_back(salt);
			wrapKeys.push_back(keyEncrypted);
			wrapGenerations.push_back(generation);
		}
	}

	auto wrapKey = MTP::AuthKeyPtr();
	auto localKeyEncrypted = QByteArray();
	if (legacy) {
		wrapKey = passcode.isEmpty()
			? Storage::details::CreateLocalKey(QByteArray(), openSalt)
			: Storage::details::CreateLocalKey(passcode, openSalt);
		localKeyEncrypted = openKeyEncrypted;
	} else if (passcode.isEmpty()) {
		if (openKeyEncrypted.isEmpty()) {
			opened.result = OpenResult::NeedPasscode;
			return opened;
		}
		wrapKey = Storage::details::CreateLocalKey(QByteArray(), openSalt);
		localKeyEncrypted = openKeyEncrypted;
	} else {
		auto found = false;
		for (auto i = 0; i != int(wraps.size()); ++i) {
			if (wrapGenerations[i] != committed) {
				continue;
			}
			wrapKey = Storage::details::CreatePasscodeKey(
				passcode,
				wrapSalts[i],
				wraps[i]);
			localKeyEncrypted = wrapKeys[i];
			found = true;
			break;
		}
		if (!found) {
			return opened;
		}
	}

	opened.localKey = UnwrapKey(localKeyEncrypted, wrapKey);
	if (!opened.localKey) {
		opened.result = passcode.isEmpty()
			? OpenResult::NeedPasscode
			: OpenResult::Failed;
		return opened;
	}

	Storage::details::EncryptedDescriptor info;
	if (!Storage::details::DecryptLocal(info, infoEncrypted, opened.localKey)) {
		opened.result = passcode.isEmpty()
			? OpenResult::NeedPasscode
			: OpenResult::Failed;
		opened.localKey = nullptr;
		return opened;
	}
	auto count = qint32();
	info.stream >> count;
	if (count <= 0 || count > Main::Domain::kEntinyMaxAccounts) {
		return opened;
	}
	for (auto i = 0; i != count; ++i) {
		auto index = qint32();
		info.stream >> index;
		if (index >= 0 && index < Main::Domain::kEntinyMaxAccounts) {
			opened.indices.push_back(index);
		}
	}
	if (opened.indices.empty()) {
		return opened;
	}
	opened.result = OpenResult::Ok;
	return opened;
}

[[nodiscard]] QString AccountDataNameFor(
		const QString &dataName,
		int index) {
	auto result = dataName;
	result.replace('#', QString());
	if (index > 0) {
		result += '#' + QString::number(index + 1);
	}
	return result;
}

[[nodiscard]] QByteArray ReadAuthorization(
		const QString &path,
		const QString &dataName,
		int index,
		const MTP::AuthKeyPtr &localKey) {
	Storage::details::FileReadDescriptor mtp;
	if (!Storage::details::ReadEncryptedFile(
			mtp,
			DataNameKey(AccountDataNameFor(dataName, index)),
			path,
			localKey)) {
		return {};
	}
	auto serialized = QByteArray();
	auto onlyAuthorization = true;
	while (!mtp.stream.atEnd()) {
		auto blockId = quint32();
		mtp.stream >> blockId;
		if (!Storage::details::CheckStreamStatus(mtp.stream)) {
			return {};
		} else if (blockId == Storage::details::dbiMtpAuthorization) {
			mtp.stream >> serialized;
			if (!Storage::details::CheckStreamStatus(mtp.stream)) {
				return {};
			}
		} else {
			onlyAuthorization = false;
			break;
		}
	}
	if (onlyAuthorization) {
		return serialized;
	}
	if (!Storage::details::ReadEncryptedFile(
			mtp,
			DataNameKey(AccountDataNameFor(dataName, index)),
			path,
			localKey)) {
		return {};
	}
	auto context = Storage::details::ReadSettingsContext();
	while (!mtp.stream.atEnd()) {
		auto blockId = quint32();
		mtp.stream >> blockId;
		if (!Storage::details::CheckStreamStatus(mtp.stream)
			|| !Storage::details::ReadSetting(
				blockId,
				mtp.stream,
				mtp.version,
				context)) {
			return {};
		}
	}
	return context.mtpAuthorization;
}

[[nodiscard]] std::vector<ImportedAccount> ReadAccounts(
		const QString &path,
		const QString &dataName,
		const MTP::AuthKeyPtr &localKey,
		const std::vector<int> &indices) {
	auto result = std::vector<ImportedAccount>();
	for (const auto index : indices) {
		auto authorization = ReadAuthorization(
			path,
			dataName,
			index,
			localKey);
		if (!authorization.isEmpty()) {
			result.push_back({ index, std::move(authorization) });
		}
	}
	return result;
}

void FetchSelf(
		not_null<Main::Account*> account,
		Fn<void(const MTPUser &)> user,
		Fn<void(QString)> fail) {
	Api(account).request(MTPusers_GetUsers(
		MTP_vector<MTPInputUser>(1, MTP_inputUserSelf())
	)).done([=](const MTPVector<MTPUser> &result) {
		for (const auto &entry : result.v) {
			auto self = false;
			entry.match([&](const MTPDuser &data) {
				self = data.is_self();
			}, [](const MTPDuserEmpty &) {
			});
			if (self) {
				user(entry);
				return;
			}
		}
		fail(tr::lng_entiny_login_failed(tr::now));
	}).fail([=](const MTP::Error &error) {
		fail(error.type());
	}).handleAllErrors().send();
}

[[nodiscard]] bool ApplyAuthorization(
		not_null<Main::Account*> account,
		const QByteArray &authorization) {
	if (account->sessionExists()
		|| !account->entinyImportAuthorization(authorization)) {
		return false;
	}
	return true;
}

void FinishImported(
		not_null<Main::Account*> account,
		Fn<void()> started,
		Fn<void(const MTPUser &)> user,
		Fn<void(QString)> fail) {
	if (account->sessionExists()) {
		started();
		return;
	}
	FetchSelf(account, std::move(user), std::move(fail));
}

void AskPasscode(
		not_null<QWidget*> parent,
		Fn<void(QByteArray)> done,
		Fn<void()> cancelled) {
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto submitted = std::make_shared<bool>(false);
		WatchCancel(box, cancelled, submitted);
		box->setTitle(tr::lng_entiny_login_tdata_passcode());
		const auto wrap = box->addRow(object_ptr<Ui::RpWidget>(box));
		wrap->resize(wrap->width(), st::defaultInputField.heightMin);
		const auto field = Ui::CreateChild<Ui::PasswordInput>(
			wrap,
			st::defaultInputField,
			tr::lng_entiny_login_tdata_passcode());
		wrap->widthValue() | rpl::on_next([=](int width) {
			field->resize(width, field->height());
			field->moveToLeft(0, 0);
		}, wrap->lifetime());
		box->addButton(tr::lng_box_ok(), [=] {
			*submitted = true;
			const auto passcode = field->getLastText().toUtf8();
			box->closeBox();
			done(passcode);
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		field->setFocus();
	}));
}

void ImportOpened(
		not_null<QWidget*> parent,
		not_null<Main::Account*> account,
		const QString &path,
		OpenedTdata opened,
		Fn<void()> started,
		Fn<void(const MTPUser &)> user,
		Fn<void(QString)> fail,
		Fn<void()> cancelled) {
	const auto accounts = ReadAccounts(
		path,
		opened.dataName,
		opened.localKey,
		opened.indices);
	if (accounts.empty()) {
		fail(tr::lng_entiny_login_tdata_failed(tr::now));
		return;
	}
	const auto apply = [=](const ImportedAccount &chosen) {
		if (!ApplyAuthorization(account, chosen.authorization)) {
			fail(tr::lng_entiny_login_tdata_failed(tr::now));
			return;
		}
		FinishImported(account, started, user, fail);
	};
	if (accounts.size() == 1) {
		apply(accounts.front());
		return;
	}
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto submitted = std::make_shared<bool>(false);
		WatchCancel(box, cancelled, submitted);
		box->setTitle(tr::lng_entiny_login_tdata());
		for (const auto &entry : accounts) {
			const auto chosen = entry;
			const auto button = box->addRow(object_ptr<Ui::LinkButton>(
				box,
				tr::lng_entiny_login_tdata_account(
					tr::now,
					lt_count,
					entry.index + 1,
					lt_index,
					QString::number(entry.index + 1))));
			button->setClickedCallback([=] {
				*submitted = true;
				box->closeBox();
				apply(chosen);
			});
		}
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
	}));
}

void ImportTdataPath(
		not_null<QWidget*> parent,
		not_null<Main::Account*> account,
		const QString &rawPath,
		const QByteArray &passcode,
		Fn<void()> started,
		Fn<void(const MTPUser &)> user,
		Fn<void(QString)> fail,
		Fn<void()> cancelled) {
	const auto path = TdataPath(rawPath);
	if (path.isEmpty()) {
		fail(tr::lng_entiny_login_tdata_failed(tr::now));
		return;
	}
	auto opened = OpenTdata(path, passcode);
	if (opened.result == OpenResult::NeedPasscode) {
		AskPasscode(parent, [=](QByteArray next) {
			ImportTdataPath(
				parent,
				account,
				rawPath,
				next,
				started,
				user,
				fail,
				cancelled);
		}, cancelled);
		return;
	} else if (opened.result != OpenResult::Ok) {
		fail(tr::lng_entiny_login_tdata_failed(tr::now));
		return;
	}
	ImportOpened(
		parent,
		account,
		path,
		std::move(opened),
		std::move(started),
		std::move(user),
		std::move(fail),
		std::move(cancelled));
}

} // namespace

void ShowBotToken(
		not_null<QWidget*> parent,
		not_null<Main::Account*> account,
		Fn<void(const MTPauth_Authorization &)> done,
		Fn<void(QString)> fail,
		Fn<void()> cancelled) {
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto submitted = std::make_shared<bool>(false);
		WatchCancel(box, cancelled, submitted);
		box->setTitle(tr::lng_entiny_login_bot_token());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_login_bot_token_about(),
			st::boxLabel));
		const auto field = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_entiny_login_bot_token_hint()));
		box->addButton(tr::lng_box_ok(), [=] {
			const auto token = field->getLastText().trimmed();
			if (token.isEmpty() || !token.contains(':')) {
				field->showError();
				return;
			}
			*submitted = true;
			box->closeBox();
			Api(account).request(MTPauth_ImportBotAuthorization(
				MTP_int(0),
				MTP_int(ApiId),
				MTP_string(ApiHash),
				MTP_string(token)
			)).done([=](const MTPauth_Authorization &result) {
				done(result);
			}).fail([=](const MTP::Error &error) {
				fail(error.type());
			}).handleAllErrors().send();
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		field->setFocus();
	}));
}

void ShowAuthKey(
		not_null<QWidget*> parent,
		not_null<Main::Account*> account,
		Fn<void()> started,
		Fn<void(const MTPUser &)> user,
		Fn<void(QString)> fail,
		Fn<void()> cancelled) {
	Ui::show(Box([=](not_null<Ui::GenericBox*> box) {
		const auto submitted = std::make_shared<bool>(false);
		WatchCancel(box, cancelled, submitted);
		box->setTitle(tr::lng_entiny_login_auth_key());
		box->addRow(object_ptr<Ui::FlatLabel>(
			box,
			tr::lng_entiny_login_auth_key_about(),
			st::boxLabel));
		const auto key = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_entiny_login_auth_key_hint()));
		const auto dc = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_entiny_login_auth_key_dc(),
			u"2"_q));
		const auto userId = box->addRow(object_ptr<Ui::InputField>(
			box,
			st::defaultInputField,
			tr::lng_entiny_login_auth_key_user()));
		box->addButton(tr::lng_box_ok(), [=] {
			const auto bytes = ParseAuthKey(key->getLastText());
			const auto dcId = dc->getLastText().trimmed().toInt();
			const auto id = userId->getLastText().trimmed().toULongLong();
			if (bytes.isEmpty() || dcId <= 0) {
				key->showError();
				return;
			}
			const auto serialized = SerializeAuthorization(id, dcId, bytes);
			*submitted = true;
			box->closeBox();
			if (!ApplyAuthorization(account, serialized)) {
				fail(tr::lng_entiny_login_failed(tr::now));
				return;
			}
			FinishImported(account, started, user, fail);
		});
		box->addButton(tr::lng_cancel(), [=] { box->closeBox(); });
		key->setFocus();
	}));
}

void ShowTdata(
		not_null<QWidget*> parent,
		not_null<Main::Account*> account,
		Fn<void()> started,
		Fn<void(const MTPUser &)> user,
		Fn<void(QString)> fail,
		Fn<void()> cancelled) {
	FileDialog::GetFolder(
		parent.get(),
		tr::lng_entiny_login_tdata(tr::now),
		QString(),
		[=](QString &&path) {
			ImportTdataPath(
				parent,
				account,
				path,
				QByteArray(),
				started,
				user,
				fail,
				cancelled);
		},
		cancelled);
}

} // namespace Entiny::SessionLogin
