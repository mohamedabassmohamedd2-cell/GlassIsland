#pragma once

// "Start with Windows" via HKCU\...\Run (per-user, no admin rights needed), or a logon task named
// GlassIsland when one exists (it starts without Windows' sign-in delay).
namespace Startup {
bool IsEnabled();
bool SetEnabled(bool enabled, const wchar_t* exePath = nullptr);  // default: this exe
}
