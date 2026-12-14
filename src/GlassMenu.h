#pragma once
#include <windows.h>
#include <functional>
#include "Gpu.h"
#include "Settings.h"

// Drop-in, liquid-glass replacement for TrackPopupMenuEx(..., TPM_RETURNCMD, ...).
// Callers keep building an ordinary HMENU (strings, separators, MF_CHECKED,
// MF_GRAYED, "Label\tShortcut"); GlassMenu reads it and shows an animated glass
// card instead of the grey Win32 menu. Arrow keys / Enter / Esc work; clicking
// elsewhere dismisses it. Falls back to the native menu if anything is missing
// (no GPU yet, or a menu with submenus).
namespace GlassMenu {
void Init(HINSTANCE instance, Gpu* gpu, const Settings* settings);
UINT Track(HMENU menu, UINT flags, int x, int y, HWND owner);
bool IsOpen();
// keeps the app's other windows animating while a menu runs its modal loop
void SetBackground(std::function<bool()> busy, std::function<void()> tick);
}  // namespace GlassMenu
