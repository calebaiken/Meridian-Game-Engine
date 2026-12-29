// Minimal console entry point. Keep the renderer, JSON parser and runtime
// in one executable. No shell or PATH lookup is involved. Pass the console
// command line verbatim so quoted filenames and UTF-16 survive the hop.
#include <windows.h>

static wchar_t path[32768], args[32768];
static STARTUPINFOW startup;
static PROCESS_INFORMATION process;

static DWORD launch() {
    DWORD n = GetModuleFileNameW(nullptr, path, 32768);
    if (!n || n >= 32768)
        return ERROR_BAD_PATHNAME;
    while (n && path[n - 1] != L'\\' && path[n - 1] != L'/')
        --n;
    constexpr const wchar_t* file = L"Meridian.exe";
    if (!n || n + 13 > 32768)
        return ERROR_BAD_PATHNAME;
    for (unsigned i = 0; i < 13; ++i)
        path[n + i] = file[i];
    auto input = GetCommandLineW();
    constexpr const wchar_t* prefix = L"Meridian.exe --bridge ";
    DWORD p = 0;
    while (prefix[p]) {
        args[p] = prefix[p];
        ++p;
    }
    if (p + lstrlenW(input) >= 32767)
        return ERROR_BAD_LENGTH;
    lstrcpyW(args + p, input);
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessW(path, args, nullptr, nullptr, TRUE, 0, nullptr, nullptr, &startup, &process))
        return GetLastError();
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    DWORD code = ERROR_PROCESS_ABORTED;
    GetExitCodeProcess(process.hProcess, &code);
    CloseHandle(process.hProcess);
    return code;
}
extern "C" void WINAPI startConsole() {
    DWORD code = launch();
    if (!process.hProcess && code) {
        static constexpr char message[] =
            "{\"ok\":false,\"error\":\"Cannot run Meridian.exe beside the console tool\"}\n";
        DWORD wrote = 0;
        WriteFile(GetStdHandle(STD_ERROR_HANDLE), message, sizeof(message) - 1, &wrote, nullptr);
    }
    ExitProcess(code);
}
