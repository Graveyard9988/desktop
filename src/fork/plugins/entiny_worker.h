#pragma once

#include <QtCore/QProcess>
#include <QtCore/QTemporaryDir>
#include <memory>

namespace Entiny::Plugins {

class Worker final {
public:
	~Worker();
	[[nodiscard]] bool start(bool python);
	QProcess process;

private:
	std::unique_ptr<QTemporaryDir> _stage;
	void *_job = nullptr;
};

}
