#include "Crash.h"
#include "Shell.h"
#include <dbghelp.h>
#include <shlobj.h>
#include <shellapi.h>
#include <csignal>
#include <cstdlib>
#include <exception>
#include <vector>
#include <algorithm>

namespace {
constexpr wchar_t kKey[] = L"Software\\GlassIsland\\Crash";
constexpr DWORD kRaised = 0xE0474901;  // our own "fatal" code for terminate / abort / purecall
std::wstring g_dir;   // crashes folder
std::wstring g_args;  // arguments to restart with (without --after / --safe-mode / --settings)
bool g_safe = false;
DWORD g_testCrash = 0;
HANDLE g_go = nullptr, g_done = nullptr;
EXCEPTION_POINTERS* g_ep = nullptr;
DWORD g_tid = 0;
bool g_prev = false;
std::wstring g_prevDump;

ULONGLONG NowMs() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return ((static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime) / 10000;
}
ULONGLONG ReadQ(const wchar_t* name) {
    ULONGLONG v = 0;
    DWORD sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_QWORD, nullptr, &v, &sz) != ERROR_SUCCESS) return 0;
    return v;
}
void WriteQ(const wchar_t* name, ULONGLONG v) { RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_QWORD, &v, sizeof(v)); }
std::wstring ReadS(const wchar_t* name) {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD sz = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_SZ, nullptr, buf, &sz) != ERROR_SUCCESS) return {};
    return buf;
}
void WriteS(const wchar_t* name, const std::wstring& v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_SZ, v.c_str(), static_cast<DWORD>((v.size() + 1) * sizeof(wchar_t)));
}

void Launch(const std::wstring& extra) {
    wchar_t exe[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\"" + g_args + extra + L" --after " +
                       std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
}

void PruneDumps() {
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((g_dir + L"\\*.dmp").c_str(), &fd);
    if (f == INVALID_HANDLE_VALUE) return;
    std::vector<std::wstring> names;
    do names.push_back(fd.cFileName);
    while (FindNextFileW(f, &fd));
    FindClose(f);
    std::sort(names.begin(), names.end());  // names carry the date: oldest first
    for (size_t i = 0; i + 5 < names.size(); ++i) DeleteFileW((g_dir + L"\\" + names[i]).c_str());
}

// Runs on its own thread with its own stack: works after a stack overflow too.
DWORD WINAPI Worker(void*) {
    WaitForSingleObject(g_go, INFINITE);
    TaskbarShell::Restore();  // first of all: never leave the user without a taskbar

    std::wstring file;
    if (!g_dir.empty()) {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t name[64];
        swprintf_s(name, L"\\GlassIsland-%04u%02u%02u-%02u%02u%02u.dmp", st.wYear, st.wMonth, st.wDay, st.wHour,
                   st.wMinute, st.wSecond);
        file = g_dir + name;
        HANDLE h = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION mei{g_tid, g_ep, FALSE};
            const auto type = static_cast<MINIDUMP_TYPE>(MiniDumpWithIndirectlyReferencedMemory | MiniDumpWithThreadInfo |
                                                         MiniDumpWithUnloadedModules);
            if (!MiniDumpWriteDump(GetCurrentProcess(), GetCurrentProcessId(), h, type, g_ep ? &mei : nullptr, nullptr,
                                   nullptr))
                file.clear();
            CloseHandle(h);
            if (file.empty()) DeleteFileW((g_dir + name).c_str());
        } else {
            file.clear();
        }
        PruneDumps();
    }

    // Crash-loop guard: a second crash within 15 s restarts in safe mode; at most 3 restarts
    // per 5 minutes; a crash in safe mode doesn't restart at all.
    const ULONGLONG now = NowMs(), last = ReadQ(L"LastCrash");
    ULONGLONG windowStart = ReadQ(L"WindowStart"), restarts = ReadQ(L"Restarts");
    if (now - windowStart > 5 * 60 * 1000) {
        windowStart = now;
        restarts = 0;
    }
    const bool loop = last && now >= last && now - last <= 15000;
    WriteQ(L"LastCrash", now);
    WriteQ(L"Pending", 1);
    WriteS(L"LastDump", file);
    if (!g_safe && restarts < 3) {
        ++restarts;
        Launch(loop ? L" --safe-mode" : L"");
    }
    WriteQ(L"WindowStart", windowStart);
    WriteQ(L"Restarts", restarts);
    SetEvent(g_done);
    return 0;
}

LONG WINAPI Filter(EXCEPTION_POINTERS* ep) {
    static volatile LONG once = 0;
    if (InterlockedExchange(&once, 1)) {  // another thread crashed meanwhile: the first one reports
        Sleep(20000);
        TerminateProcess(GetCurrentProcess(), 1);
    }
    g_ep = ep;
    g_tid = GetCurrentThreadId();
    if (g_go) {
        SetEvent(g_go);
        WaitForSingleObject(g_done, 15000);
    } else {
        TaskbarShell::Restore();
    }
    TerminateProcess(GetCurrentProcess(), ep && ep->ExceptionRecord ? ep->ExceptionRecord->ExceptionCode : 1);
    return EXCEPTION_EXECUTE_HANDLER;
}

[[noreturn]] void RaiseFatal() {
    RaiseException(kRaised, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    TerminateProcess(GetCurrentProcess(), kRaised);
    for (;;) {}
}
}  // namespace

void Crash::Install() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv && i < argc; ++i) {
        if (!_wcsicmp(argv[i], L"--safe-mode")) {
            g_safe = true;
        } else if (!_wcsicmp(argv[i], L"--after") && i + 1 < argc) {
            ++i;
        } else if (!_wcsicmp(argv[i], L"--settings")) {
        } else {
            if (!_wcsicmp(argv[i], L"--test-crash") && i + 1 < argc) g_testCrash = wcstoul(argv[i + 1], nullptr, 10);
            g_args += L" \"" + std::wstring(argv[i]) + L"\"";
        }
    }
    LocalFree(argv);

    PWSTR appData = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) {
        g_dir = std::wstring(appData) + L"\\GlassIsland";
        CreateDirectoryW(g_dir.c_str(), nullptr);
        g_dir += L"\\crashes";
        CreateDirectoryW(g_dir.c_str(), nullptr);
        CoTaskMemFree(appData);
    }
    LoadLibraryW(L"dbghelp.dll");  // loaded now: loading a DLL inside a crash can deadlock

    if (ReadQ(L"Pending")) {  // the previous run crashed
        g_prev = true;
        g_prevDump = ReadS(L"LastDump");
        WriteQ(L"Pending", 0);
    }

    g_go = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (HANDLE t = CreateThread(nullptr, 64 * 1024, &Worker, nullptr, 0, nullptr)) CloseHandle(t);

    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    SetUnhandledExceptionFilter(&Filter);
    std::set_terminate([] { RaiseFatal(); });
    _set_purecall_handler([] { RaiseFatal(); });
    _set_invalid_parameter_handler([](const wchar_t*, const wchar_t*, const wchar_t*, unsigned, uintptr_t) { RaiseFatal(); });
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
    signal(SIGABRT, [](int) { RaiseFatal(); });

    // Diagnostics: --test-crash <seconds> crashes on purpose (ignored in safe mode).
    if (g_testCrash && !g_safe)
        if (HANDLE t = CreateThread(nullptr, 0, [](void*) -> DWORD {
                Sleep(g_testCrash * 1000);
                *static_cast<volatile int*>(nullptr) = 0;
                return 0;
            }, nullptr, 0, nullptr))
            CloseHandle(t);
}

void Crash::WaitForPrevious() {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    DWORD pid = 0;
    for (int i = 1; argv && i + 1 < argc; ++i)
        if (!_wcsicmp(argv[i], L"--after")) pid = wcstoul(argv[i + 1], nullptr, 10);
    LocalFree(argv);
    if (!pid) return;
    if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        WaitForSingleObject(p, 20000);
        CloseHandle(p);
    }
}

bool Crash::SafeMode() { return g_safe; }

bool Crash::PreviousCrash(std::wstring& dump) {
    dump = g_prevDump;
    return g_prev;
}

void Crash::Restart(const wchar_t* extra) {
    WriteQ(L"LastCrash", 0);
    WriteQ(L"Restarts", 0);
    Launch(extra ? extra : L"");
}

void Crash::RestartNormally() {
    WriteQ(L"LastCrash", 0);  // a deliberate restart doesn't count towards the loop
    WriteQ(L"Restarts", 0);
    Launch(L"");
}
