#include <windows.h>
#include <ole2.h>
#include "App.h"
#include "Installer.h"
#include "Shell.h"
#include "Crash.h"

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    int code = 0;
    if (TaskbarShell::RunWatchdogIfRequested(code)) return code;  // tiny process that restores the taskbar
    if (Installer::HandleCommandLine(code)) return code;  // GlassIsland-Setup.exe / --uninstall
    Crash::Install();          // dumps + taskbar restore + crash-loop safe mode
    Crash::WaitForPrevious();  // restarted after a crash: let the old instance exit first
    const WPARAM openSettings = wcsstr(GetCommandLineW(), L"--settings") ? 1 : 0;

    // Single instance: a second launch just pops the island open in the first one.
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\GlassIsland.SingleInstance");
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (HWND host = FindWindowW(kHostClass, nullptr)) PostMessageW(host, WM_APP_ACTIVATE, openSettings, 0);
        if (mutex) CloseHandle(mutex);
        return 0;
    }

    OleInitialize(nullptr);  // STA + OLE drag & drop (drop shelf)
    int rc = 1;
    {
        App app;
        if (app.Init(instance)) {
            if (openSettings) app.OpenSettings();
            rc = app.Run();
        }
    }
    OleUninitialize();
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return rc;
}
