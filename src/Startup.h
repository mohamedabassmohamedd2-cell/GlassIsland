#pragma once

// "Start with Windows" via HKCU\...\Run (per-user, no admin rights needed).
namespace Startup {
bool IsEnabled();
bool SetEnabled(bool enabled, const wchar_t* exePath = nullptr);  // default: this exe
}
