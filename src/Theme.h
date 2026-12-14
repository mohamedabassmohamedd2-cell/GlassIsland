#pragma once
#include <windows.h>
#include <d2d1.h>

// Light / dark appearance (Phase 19). Every glass window draws its content with
// Ink() (white on dark glass, near-black on light glass) and its non-liquid
// fallback card with Card(). The island stays dark in both, like a notch.
namespace Theme {
inline bool g_light = false;
// UI accent (switches, sliders, selection): Windows-blue, or the wallpaper's colour
inline float g_accent[3] = {0.04f, 0.52f, 1.f};
inline D2D1_COLOR_F Accent(float a = 1.f) { return {g_accent[0], g_accent[1], g_accent[2], a}; }

inline D2D1_COLOR_F Ink(float a) { return g_light ? D2D1_COLOR_F{0.07f, 0.07f, 0.09f, a} : D2D1_COLOR_F{1.f, 1.f, 1.f, a}; }
// the opposite of Ink: glyphs drawn on an Ink-coloured fill
inline D2D1_COLOR_F Paper(float a) { return g_light ? D2D1_COLOR_F{1.f, 1.f, 1.f, a} : D2D1_COLOR_F{0.12f, 0.12f, 0.14f, a}; }
// solid card behind content when liquid glass is off
inline D2D1_COLOR_F Card(float a) { return g_light ? D2D1_COLOR_F{0.95f, 0.95f, 0.96f, a} : D2D1_COLOR_F{0.08f, 0.08f, 0.10f, a}; }

// ---- design tokens (v1.0): one rhythm for every surface
inline constexpr float kRadiusPanel = 22.f;   // floating panels (Control / Notification Center, launcher)
inline constexpr float kRadiusCard = 14.f;    // bento cards inside panels
inline constexpr float kRadiusRow = 8.f;      // rows, buttons, menu items
inline constexpr float kSpace[] = {4.f, 8.f, 12.f, 16.f, 20.f};  // spacing steps
// three-tier ink: primary text, secondary text, muted hints
inline constexpr float kInkPrimary = 0.96f, kInkSecondary = 0.64f, kInkMuted = 0.36f;
inline D2D1_COLOR_F InkPrimary(float a = 1.f) { return Ink(kInkPrimary * a); }
inline D2D1_COLOR_F InkSecondary(float a = 1.f) { return Ink(kInkSecondary * a); }
inline D2D1_COLOR_F InkMuted(float a = 1.f) { return Ink(kInkMuted * a); }
// 1 px specular rim on glass: a faint white edge in dark mode, a brighter top light in light mode
inline D2D1_COLOR_F Rim(float a = 1.f) { return g_light ? D2D1_COLOR_F{1.f, 1.f, 1.f, 0.55f * a} : D2D1_COLOR_F{1.f, 1.f, 1.f, 0.11f * a}; }
// light mode's outer hairline that keeps white glass from melting into white windows
// With the opt-in "Sharp" look (g_hairlines) every surface gets this 1 px outline in place of soft
// shadows: white at 14% on dark glass, black at 12% on light glass.
inline bool g_hairlines = false;
// Fluent glass look: edges take the accent colour (Windows' accent border) instead of white/black.
inline bool g_fluent = false;
inline D2D1_COLOR_F Hairline(float a = 1.f) {
    if (g_hairlines && g_fluent) return {g_accent[0], g_accent[1], g_accent[2], 0.55f * a};
    if (g_hairlines) return g_light ? D2D1_COLOR_F{0.f, 0.f, 0.f, 0.12f * a} : D2D1_COLOR_F{1.f, 1.f, 1.f, 0.14f * a};
    return D2D1_COLOR_F{0.f, 0.f, 0.f, (g_light ? 0.09f : 0.f) * a};
}

// ---- corners (v1.0 "architectural"): one setting for every surface. g_corner is the small
// radius in DIP (0 sharp, 2 crisp); big designed radii (panels, cards) get at most twice that,
// capped at 4. -1 keeps the original rounded design.
inline float g_corner = 6.f;
inline bool Sharp() { return g_corner >= 0.f; }
inline float Corner(float designed) {
    if (!Sharp() || designed <= 0.f) return designed;
    const float cap = designed >= 10.f ? g_corner * 2.f : g_corner;  // crisp 2/4, soft 6/12
    return designed < cap ? designed : cap;
}
inline D2D1_ROUNDED_RECT Round(D2D1_ROUNDED_RECT r) {
    r.radiusX = Corner(r.radiusX);
    r.radiusY = Corner(r.radiusY);
    return r;
}
// the notch: obsidian charcoal #08080B, darker than any card
inline D2D1_COLOR_F Obsidian(float a = 1.f) { return {0.031f, 0.031f, 0.043f, a}; }

// Windows' own choice for the shell ("Choose your Windows mode")
inline bool SystemLight() {
    DWORD v = 0, size = sizeof(v);
    return RegGetValueW(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
                        L"SystemUsesLightTheme", RRF_RT_REG_DWORD, nullptr, &v, &size) == ERROR_SUCCESS && v != 0;
}
}  // namespace Theme
