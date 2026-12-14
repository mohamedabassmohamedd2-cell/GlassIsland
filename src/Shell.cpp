#include "Shell.h"
#include "AppBarAsync.h"
#include <thread>
#include <shellapi.h>
#include <atomic>
#include <string>
#include "Log.h"
#include "BackgroundTasks.h"

namespace {
constexpr wchar_t kKey[] = L"Software\\GlassIsland\\Shell";
std::atomic<bool> g_hidden{false};
std::atomic<uint64_t> g_gen{0};
HWINEVENTHOOK g_hook = nullptr;
HWND g_notify = nullptr;

DWORD ReadDword(const wchar_t* name, DWORD def) {
    DWORD v = def, sz = sizeof(v);
    if (RegGetValueW(HKEY_CURRENT_USER, kKey, name, RRF_RT_REG_DWORD, nullptr, &v, &sz) != ERROR_SUCCESS) return def;
    return v;
}
void WriteDword(const wchar_t* name, DWORD v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, kKey, name, REG_DWORD, &v, sizeof(v));
}

bool IsOurs(HWND h) {
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    return pid == GetCurrentProcessId();
}

template <typename F> void ForEachTaskbar(F&& f) {
    for (const wchar_t* cls : {L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        for (HWND h = FindWindowExW(nullptr, nullptr, cls, nullptr); h; h = FindWindowExW(nullptr, h, cls, nullptr))
            if (!IsOurs(h)) f(h);
}

void SetAutoHide(HWND tray, bool on) {
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = tray;
    abd.lParam = on ? ABS_AUTOHIDE : 0;
    SHAppBarMessage(ABM_SETSTATE, &abd);
}

// Explorer sometimes re-shows its taskbar (auto-hide reveal, Explorer restart): hide it again.
void CALLBACK OnShow(HWINEVENTHOOK, DWORD, HWND h, LONG obj, LONG, DWORD, DWORD) {
    if (obj != OBJID_WINDOW || !g_hidden || !h) return;
    wchar_t cls[32]{};
    GetClassNameW(h, cls, 32);
    if ((!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd")) && !IsOurs(h)) {
        ShowWindow(h, SW_HIDE);
        if (g_notify) PostMessageW(g_notify, TaskbarShell::kMsgTaskbarShown, 0, 0);
    }
}

}  // namespace

HWND TaskbarShell::ExplorerTray() {
    for (HWND h = FindWindowExW(nullptr, nullptr, L"Shell_TrayWnd", nullptr); h;
         h = FindWindowExW(nullptr, h, L"Shell_TrayWnd", nullptr))
        if (!IsOurs(h)) return h;
    return nullptr;
}

bool TaskbarShell::IsHidden() { return g_hidden; }

bool TaskbarShell::Hide(HWND notify) {
    HWND tray = ExplorerTray();
    if (!tray) return false;
    g_notify = notify;
    if (!ReadDword(L"Hidden", 0)) {  // remember the user's own auto-hide choice once
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = tray;
        WriteDword(L"PrevState", static_cast<DWORD>(SHAppBarMessage(ABM_GETSTATE, &abd)));
    }
    WriteDword(L"Hidden", 1);
    g_hidden = true;
    const uint64_t gen = ++g_gen;
    ForEachTaskbar([](HWND h) { ShowWindow(h, SW_HIDE); });
    // Gives its strip back to maximized windows. Queued behind our bars' ABM_SETPOS: while
    // Explorer works on that (~2 s) a direct call here would freeze the UI thread.
    AppBarAsync::Post([tray, gen] {
        if (g_hidden && g_gen.load() == gen) SetAutoHide(tray, true);
    });
    if (!g_hook) {
        DWORD pid = 0;
        GetWindowThreadProcessId(tray, &pid);
        g_hook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_SHOW, nullptr, &OnShow, pid, 0,
                                 WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    }
    // a crash restores the taskbar: Crash::Install's filter calls Restore() first
    return true;
}

void TaskbarShell::Reassert() {
    if (!g_hidden) return;
    if (g_hook) {  // Explorer restarted: its new taskbar lives in a new process
        UnhookWinEvent(g_hook);
        g_hook = nullptr;
    }
    g_hidden = false;
    Hide(g_notify);
}

void TaskbarShell::Restore() {
    if (g_hook) {
        UnhookWinEvent(g_hook);
        g_hook = nullptr;
    }
    const uint64_t gen = ++g_gen;
    const bool wasHidden = g_hidden.exchange(false) || ReadDword(L"Hidden", 0);
    if (!wasHidden) return;
    const bool wantAutoHide = (ReadDword(L"PrevState", 0) & ABS_AUTOHIDE) != 0;
    if (HWND tray = ExplorerTray()) {
        SetAutoHide(tray, wantAutoHide);
        // Also serialize behind any in-flight AppBarAsync::Post from Hide() so a late Hide() call can never win.
        AppBarAsync::Post([tray, wantAutoHide, gen] {
            if (!g_hidden && g_gen.load() == gen) SetAutoHide(tray, wantAutoHide);
        });
    }
    ForEachTaskbar([](HWND h) { ShowWindow(h, SW_SHOWNOACTIVATE); });
    WriteDword(L"Hidden", 0);
}

void TaskbarShell::RecoverFromPreviousRun() {
    if (ReadDword(L"Hidden", 0)) {
        Log(L"Restoring the Windows taskbar left hidden by a previous run");
        Restore();
    }
}

void TaskbarShell::StartWatchdog() {
    // CreateProcess can take a second while antivirus looks at the exe: never on the UI thread.
    BackgroundTasks::Start(L"watchdog launch", [] {
    wchar_t exe[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, exe, ARRAYSIZE(exe));
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --watchdog " + std::to_wstring(GetCurrentProcessId());
    STARTUPINFOW si{sizeof(si)};
    PROCESS_INFORMATION pi{};
    if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | IDLE_PRIORITY_CLASS, nullptr,
                       nullptr, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    });
}

bool TaskbarShell::RunWatchdogIfRequested(int& exitCode) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    DWORD pid = 0;
    for (int i = 1; argv && i + 1 < argc; ++i)
        if (!_wcsicmp(argv[i], L"--watchdog")) pid = wcstoul(argv[i + 1], nullptr, 10);
    LocalFree(argv);
    if (!pid) return false;

    SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));  // it just waits
    // Sleep (no CPU) until GlassIsland exits; if it left the taskbar hidden, bring it back.
    if (HANDLE p = OpenProcess(SYNCHRONIZE, FALSE, pid)) {
        WaitForSingleObject(p, INFINITE);
        CloseHandle(p);
    }
    if (ReadDword(L"Hidden", 0)) {
        Restore();
        // Tray icons were registered with GlassIsland's tray host: ask apps to re-add them to Explorer.
        SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    }
    exitCode = 0;
    return true;
}
