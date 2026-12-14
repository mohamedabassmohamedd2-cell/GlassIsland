#pragma once
#include <windows.h>

// Replace mode: hides Windows' own taskbar(s) while GlassIsland's bar + dock take over,
// and guarantees it comes back:
//  - on clean exit / when switched off (Restore),
//  - if GlassIsland crashes (unhandled-exception filter + a tiny watchdog process),
//  - on the next start if both were killed (a flag in HKCU says "taskbar is hidden").
// Explorer keeps running (desktop, File Explorer); nothing is injected into it.
namespace TaskbarShell {
bool Hide(HWND notify);       // notify gets kMsgTaskbarShown if Explorer re-shows its taskbar
void Restore();               // idempotent; safe from any thread and from a crash handler
bool IsHidden();
void Reassert();              // hide again (e.g. after an Explorer restart)
void RecoverFromPreviousRun();  // call at startup: undo a hide left behind by a crash/kill
void StartWatchdog();         // spawns "GlassIsland.exe --watchdog <pid>"
bool RunWatchdogIfRequested(int& exitCode);  // in wWinMain, before the single-instance check
HWND ExplorerTray();          // Explorer's real Shell_TrayWnd (not our tray host)

constexpr UINT kMsgTaskbarShown = WM_APP + 40;
}
