#pragma once
// Shared layout constants and drawing helpers for the Launcher translation units
// (Launcher.cpp, LauncherState.cpp, LauncherRender.cpp, LauncherViews.cpp).
#include <windows.h>
#include <d2d1_1.h>
#include <cstdint>
#include <cstdio>
#include <string>
#include "Theme.h"

namespace LauncherDetail {
inline constexpr wchar_t kClass[] = L"GlassIsland.Launcher";
inline constexpr UINT kMsgData = WM_APP + 50;
inline constexpr UINT kMsgQuickLook = WM_APP + 51;  // wParam gen, lParam QuickLookContent*
inline constexpr UINT_PTR kTimerCaret = 1, kTimerFiles = 2, kTimerHide = 3;

// Layout, in DIP. The panel sits inside a transparent margin that holds its shadow.
inline constexpr float kW = 720.f, kH = 640.f, kM = 40.f, kR = 28.f;
inline constexpr int kCols = 6, kMaxPins = 18, kMaxRecentShown = 6, kMaxRows = 9;
inline constexpr int kOrbitRows = 6;  // results the Start menu shows at once; the rest scroll
inline constexpr float kCellW = (kW - 48.f) / kCols, kCellH = 88.f;
inline constexpr float kTop = 88.f, kFoot = 64.f, kBottom = kH - kFoot;
inline constexpr float kListTop = 120.f, kRowH = 52.f, kLetterH = 30.f;
inline constexpr D2D1_RECT_F kSearchRc{24.f, 22.f, kW - 24.f, 70.f};

inline constexpr wchar_t kGlyphSearch = 0xE721, kGlyphSettings = 0xE713, kGlyphFolder = 0xE8B7, kGlyphPower = 0xE7E8,
                  kGlyphGlobe = 0xE774, kGlyphCalc = 0xE8EF, kGlyphChevron = 0xE76C, kGlyphBack = 0xE76B;

inline D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light
inline float Cx(const D2D1_RECT_F& r) { return (r.left + r.right) / 2; }
inline float Cy(const D2D1_RECT_F& r) { return (r.top + r.bottom) / 2; }
inline D2D1_RECT_F Offset(D2D1_RECT_F r, float dx, float dy) { return {r.left + dx, r.top + dy, r.right + dx, r.bottom + dy}; }

inline std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}
// Launchpad filter pills. Apps are sorted into a category by words in their name or id.
inline const wchar_t* const kCategories[] = {L"All", L"Pinned", L"Creative & Dev", L"Productivity", L"System"};

inline const wchar_t* const kDefaultPins[] = {
    L"File Explorer", L"Microsoft Edge", L"Settings", L"Microsoft Store", L"Photos",        L"Calculator",
    L"Notepad",       L"Terminal",       L"Snipping Tool", L"Paint",      L"Clock",         L"Calendar",
    L"Outlook",       L"Mail",           L"Media Player", L"Google Chrome", L"Firefox",     L"Visual Studio Code"};

// Settings key for an app's launch history (stable FNV-1a hash of its id).
inline std::wstring FrecencyKey(const std::wstring& id) {
    uint32_t hash = 2166136261u;
    for (wchar_t c : id) {
        hash ^= static_cast<uint16_t>(c);
        hash *= 16777619u;
    }
    wchar_t key[16]{};
    swprintf_s(key, L"App%08X", hash);
    return key;
}

inline std::wstring LastComponent(const std::wstring& folder) {
    const size_t i = folder.find_last_of(L'\\');
    return i == std::wstring::npos ? folder : folder.substr(i + 1);
}
}  // namespace LauncherDetail
