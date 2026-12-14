#pragma once
#include <windows.h>
#include <string>

// Crash safety (v1.0, Phase 2).
//  - Any unhandled crash (access violation, stack overflow, std::terminate, pure call, abort,
//    bad CRT parameter) brings Windows' taskbar back first, then writes a minidump to
//    %APPDATA%\GlassIsland\crashes (newest 5 kept) from a helper thread, so even a stack
//    overflow gets a dump.
//  - GlassIsland then restarts itself. A second crash within 15 s restarts it with
//    --safe-mode (no taskbar replacement, no low-level hooks, no glass shaders). At most 3
//    restarts per 5 minutes, never from safe mode: it can't loop.
namespace Crash {
void Install();          // first thing in wWinMain (after the watchdog check)
void WaitForPrevious();  // --after <pid>: let the crashed instance exit before the single-instance check
bool SafeMode();         // started with --safe-mode
// Set once at startup if the previous run crashed: its dump file (empty if none).
bool PreviousCrash(std::wstring& dump);
void RestartNormally();  // leave safe mode: start a normal instance once this one has exited
void Restart(const wchar_t* extraArgs);  // deliberate restart (language change), e.g. L" --settings"
}
