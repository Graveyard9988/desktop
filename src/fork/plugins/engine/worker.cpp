#include <windows.h>
#include <cwchar>

extern "C" __declspec(dllimport) int EntinyEngine(bool python);

int wmain(int argc, wchar_t **argv) {
	DWORD sandbox = 0, size = 0;
	if (argc != 2 || !GetTokenInformation(GetCurrentProcessToken(),
			TokenIsAppContainer, &sandbox, sizeof(sandbox), &size) || !sandbox) {
		return 1;
	}
	if (!SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_APPLICATION_DIR
			| LOAD_LIBRARY_SEARCH_SYSTEM32)) {
		return 1;
	}
	const auto python = (std::wcscmp(argv[1], L"python") == 0);
	if (!python && std::wcscmp(argv[1], L"js") != 0) return 1;
	return EntinyEngine(python);
}
