#include <windows.h>
#include <fcntl.h>
#include <io.h>
#include <quickjs.h>
#include <cstring>
#include <iostream>
#include <string>
#include "adapters.h"

namespace {

int Javascript(JSRuntime *runtime, JSContext *context) {
	_setmode(_fileno(stdin), _O_BINARY);
	_setmode(_fileno(stdout), _O_BINARY);
	const auto dispatch = JS_Eval(context, Inu, std::strlen(Inu),
		"inugram.js", JS_EVAL_TYPE_GLOBAL);
	if (JS_IsException(dispatch)) return 1;
	auto line = std::string();
	while (std::getline(std::cin, line)) {
		if (!line.empty() && line.back() == '\r') line.pop_back();
		auto input = JS_NewStringLen(context, line.data(), line.size());
		const auto promise = JS_Call(context, dispatch, JS_UNDEFINED, 1, &input);
		JS_FreeValue(context, input);
		JSContext *job = nullptr;
		while (JS_ExecutePendingJob(runtime, &job) > 0) {
		}
		if (JS_IsException(promise)
			|| JS_PromiseState(context, promise) != JS_PROMISE_FULFILLED) {
			JS_FreeValue(context, promise);
			JS_FreeValue(context, dispatch);
			return 1;
		}
		const auto reply = JS_PromiseResult(context, promise);
		auto size = size_t();
		const auto bytes = JS_ToCStringLen(context, &size, reply);
		const auto valid = bytes && size <= 131072;
		if (valid) {
			std::cout.write(bytes, size);
			std::cout.put('\n');
			std::cout.flush();
		}
		if (bytes) JS_FreeCString(context, bytes);
		JS_FreeValue(context, reply);
		JS_FreeValue(context, promise);
		if (!valid || !std::cout) break;
	}
	JS_FreeValue(context, dispatch);
	return 0;
}

int Python() {
	const auto dll = LoadLibraryExW(L"python313.dll", nullptr,
		LOAD_LIBRARY_SEARCH_APPLICATION_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32);
	if (!dll) return 1;
	using Main = int (*)(int, char**);
	const auto run = reinterpret_cast<Main>(GetProcAddress(dll, "Py_BytesMain"));
	if (!run) return 1;
	auto code = std::string(Extera);
	char name[] = "entiny_plugin_worker.exe";
	char isolated[] = "-I", noSite[] = "-S", noCache[] = "-B";
	char utf[] = "-Xutf8", command[] = "-c";
	char *args[] = { name, isolated, noSite, noCache, utf, command, code.data(), nullptr };
	return run(7, args);
}

}

extern "C" __declspec(dllexport) int EntinyEngine(bool python) {
	if (python) return Python();
	const auto runtime = JS_NewRuntime();
	if (!runtime) return 1;
	JS_SetMemoryLimit(runtime, 32 * 1024 * 1024);
	JS_SetMaxStackSize(runtime, 1024 * 1024);
	const auto context = JS_NewContext(runtime);
	const auto result = context ? Javascript(runtime, context) : 1;
	if (context) JS_FreeContext(context);
	JS_FreeRuntime(runtime);
	return result;
}
