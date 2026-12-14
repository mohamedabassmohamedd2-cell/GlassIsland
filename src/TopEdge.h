#pragma once
#include <climits>

// Shared top-edge layout (v1.0 Phase 3). The island (notch) and the primary top bar
// both live on the top edge of the primary monitor. Each publishes its live, animated
// edges here in screen pixels so the other can make room:
//  - the island never grows into the corner pill (it clamps its width), and
//  - the full-width bar drops low-priority items (app name, tray icons, graphs) that
//    would slide under the notch, bringing them back as it shrinks.
// Everything runs on the UI thread, so plain globals are enough.
namespace TopEdge {
inline constexpr float kGap = 16.f;       // DIP kept free between notch and bar items
inline constexpr float kPanelGap = 8.f;   // DIP between the lowest top element and a drop-down panel

inline int g_notchL = 0, g_notchR = 0, g_notchB = 0;  // island's live shape (0 width = none)
inline int g_pillMinL = INT_MAX;  // left edge of the bar's fixed status items (clock, battery, sound, network); INT_MAX = no bar
inline int g_bottomPillL = INT_MAX;  // screen px: left edge of the status pill when it sits at the bottom; the dock keeps clear
inline void (*g_onNotchMoved)() = nullptr;
inline void (*g_onBottomPillMoved)() = nullptr;  // the dock lays itself out again

inline void PublishBottomPill(int l) {
    if (l == g_bottomPillL) return;
    g_bottomPillL = l;
    if (g_onBottomPillMoved) g_onBottomPillMoved();
}  // the primary bar re-lays itself out

inline void PublishNotch(int l, int r, int b) {
    if (l == g_notchL && r == g_notchR && b == g_notchB) return;
    g_notchL = l;
    g_notchR = r;
    g_notchB = b;
    if (g_onNotchMoved) g_onNotchMoved();
}
}  // namespace TopEdge
