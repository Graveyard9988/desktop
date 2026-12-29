#include "entiny/plugins/entiny_worker.h"

#include "base/basic_types.h"
#include <QtCore/QCoreApplication>
#include <QtCore/QCryptographicHash>
#include <QtCore/QDir>
#include <QtCore/QFile>
#include <QtCore/QUuid>
#include <utility>

#ifdef ENTINY_PLUGIN_BUNDLE
#include <windows.h>
#include <aclapi.h>
#include <userenv.h>
#endif

namespace Entiny::Plugins {
#ifdef ENTINY_PLUGIN_BUNDLE
namespace {

bool Stage(const QTemporaryDir &dir, PSID sid) {
	auto rule = EXPLICIT_ACCESSW{};
	rule.grfAccessPermissions = FILE_GENERIC_READ | FILE_GENERIC_EXECUTE;
	rule.grfAccessMode = GRANT_ACCESS;
	rule.grfInheritance = SUB_CONTAINERS_AND_OBJECTS_INHERIT;
	BuildTrusteeWithSidW(&rule.Trustee, sid);
	auto path = QDir::toNativeSeparators(dir.path()).toStdWString();
	PSECURITY_DESCRIPTOR descriptor = nullptr;
	PACL acl = nullptr, updated = nullptr;
	if (GetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT,
			DACL_SECURITY_INFORMATION, nullptr, nullptr, &acl, nullptr,
			&descriptor) != ERROR_SUCCESS) {
		return false;
	}
	const auto granted = (SetEntriesInAclW(1, &rule, acl, &updated) == ERROR_SUCCESS)
		&& (SetNamedSecurityInfoW(path.data(), SE_FILE_OBJECT,
			DACL_SECURITY_INFORMATION, nullptr, nullptr, updated, nullptr) == ERROR_SUCCESS);
	LocalFree(descriptor);
	if (updated) LocalFree(updated);
	if (!granted) return false;
	const auto source = QCoreApplication::applicationDirPath() + u"/plugin-engine/"_q;
	const std::pair<QString, QByteArray> files[] = {
#include "entiny_bundle.h"
	};
	for (const auto &[name, hash] : files) {
		auto input = QFile(source + name);
		if (!input.open(QIODevice::ReadOnly) || input.size() > 16 * 1024 * 1024) {
			return false;
		}
		const auto bytes = input.read(16 * 1024 * 1024 + 1);
		auto output = QFile(dir.filePath(name));
		if (QCryptographicHash::hash(bytes, QCryptographicHash::Sha256).toHex() != hash
			|| !output.open(QIODevice::WriteOnly | QIODevice::NewOnly)
			|| output.write(bytes) != bytes.size() || !output.flush()) {
			return false;
		}
	}
	return true;
}

}
#endif

Worker::~Worker() {
	process.disconnect();
#ifdef ENTINY_PLUGIN_BUNDLE
	if (_job) CloseHandle(_job);
#endif
	if (process.state() != QProcess::NotRunning) {
		process.kill();
		process.waitForFinished(200);
	}
}

bool Worker::start(bool python) {
#ifdef ENTINY_PLUGIN_BUNDLE
	auto capabilities = SECURITY_CAPABILITIES{};
	const auto name = (u"entinyGram.Plugin."_q
		+ QUuid::createUuid().toString(QUuid::Id128)).toStdWString();
	if (FAILED(DeriveAppContainerSidFromAppContainerName(
			name.c_str(), &capabilities.AppContainerSid))) {
		return false;
	}
	const auto sid = gsl::finally([&] { FreeSid(capabilities.AppContainerSid); });
	_stage = std::make_unique<QTemporaryDir>();
	if (!_stage->isValid() || !Stage(*_stage, capabilities.AppContainerSid)) {
		return false;
	}
	_job = CreateJobObjectW(nullptr, nullptr);
	auto limits = JOBOBJECT_EXTENDED_LIMIT_INFORMATION{};
	limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_ACTIVE_PROCESS
		| JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_PROCESS_MEMORY;
	limits.BasicLimitInformation.ActiveProcessLimit = 1;
	limits.ProcessMemoryLimit = 128 * 1024 * 1024;
	if (!_job || !SetInformationJobObject(_job, JobObjectExtendedLimitInformation,
			&limits, sizeof(limits))) {
		return false;
	}
	auto startup = STARTUPINFOEXW{};
	auto size = SIZE_T();
	InitializeProcThreadAttributeList(nullptr, 3, 0, &size);
	if (!size) return false;
	auto buffer = std::make_unique<unsigned char[]>(size);
	const auto attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(buffer.get());
	if (!InitializeProcThreadAttributeList(attributes, 3, 0, &size)) return false;
	const auto release = gsl::finally([&] { DeleteProcThreadAttributeList(attributes); });
	startup.lpAttributeList = attributes;
	if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_SECURITY_CAPABILITIES,
			&capabilities, sizeof(capabilities), nullptr, nullptr)
		|| !UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_JOB_LIST,
			&_job, sizeof(_job), nullptr, nullptr)) {
		return false;
	}
	HANDLE handles[3] = {};
	process.setCreateProcessArgumentsModifier([&](QProcess::CreateProcessArguments *args) {
		startup.StartupInfo = *args->startupInfo;
		startup.StartupInfo.cb = sizeof(startup);
		handles[0] = startup.StartupInfo.hStdInput;
		handles[1] = startup.StartupInfo.hStdOutput;
		handles[2] = startup.StartupInfo.hStdError;
		if (!UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
				handles, sizeof(handles), nullptr, nullptr)) {
			args->applicationName = L"";
			return;
		}
		args->startupInfo = &startup.StartupInfo;
		args->flags |= EXTENDED_STARTUPINFO_PRESENT | CREATE_NO_WINDOW;
	});
	auto env = QProcessEnvironment();
	env.insert(u"PATH"_q, QDir::toNativeSeparators(_stage->path()));
	process.setProcessEnvironment(env);
	process.setWorkingDirectory(_stage->path());
	process.start(_stage->filePath(u"entiny_plugin_worker.exe"_q),
		QStringList{ python ? u"python"_q : u"js"_q });
	process.setCreateProcessArgumentsModifier({});
	return process.state() == QProcess::Running;
#else
	return false;
#endif
}

}
