#include "App.h"
#include "Log.h"
#include "IslandMonitor.h"
#include <algorithm>
#include <cwchar>
#include <dwmapi.h>
#include <shellapi.h>

HWND App::s_fsHost = nullptr;
void CALLBACK App::OnForeground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    // a game takes a moment to switch to its fullscreen size: check now and shortly after
    if (s_fsHost) PostMessageW(s_fsHost, WM_APP_FULLSCREEN, 0, 0);
    if (s_fsHost) PostMessageW(s_fsHost, WM_APP_FOCUSLEFT, 0, 0);
    if (s_fsHost) SetTimer(s_fsHost, kTimerFullscreen, 700, nullptr);
    if (s_fsHost) SetTimer(s_fsHost, kTimerMaximized, 120, nullptr);
}

void CALLBACK App::OnWindowEvent(HWINEVENTHOOK, DWORD, HWND hwnd, LONG obj, LONG child, DWORD, DWORD) {
    // a top-level window was shown, hidden, moved, maximized or restored: re-check shortly
    // (the timer restarts on every event, so a drag costs one check at its end)
    if (obj != OBJID_WINDOW || child != CHILDID_SELF || !hwnd || !s_fsHost) return;
    if (GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    SetTimer(s_fsHost, kTimerMaximized, 120, nullptr);
}

void CALLBACK App::OnMoveEnd(HWINEVENTHOOK, DWORD, HWND hwnd, LONG obj, LONG, DWORD, DWORD) {
    if (obj == OBJID_WINDOW && hwnd && s_fsHost) PostMessageW(s_fsHost, WM_APP_MOVED, reinterpret_cast<WPARAM>(hwnd), 0);
}

// "Hide when maximized" gives up the reserved strip, so a window dropped with its title bar
// under the top bar is nudged down just below it, the way the Mac keeps windows under its menu bar.
void App::KeepBelowBar(HWND hwnd) {
    if (BarAtBottom(m_eff)) return;  // nothing at the top to keep windows clear of
    if (!IsWindow(hwnd) || IsZoomed(hwnd) || IsIconic(hwnd) || GetAncestor(hwnd, GA_ROOT) != hwnd) return;
    if ((GetWindowLongW(hwnd, GWL_STYLE) & WS_CAPTION) != WS_CAPTION) return;
    TopBar* bar = nullptr;
    const HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    if (m_bar.IsCreated() && m_bar.Monitor() == mon) bar = &m_bar;
    for (auto& b : m_extraBars)
        if (b->Monitor() == mon) bar = b.get();
    if (!bar || !IsWindowVisible(bar->Hwnd())) return;  // no bar there, or it is hidden right now
    MONITORINFO mi{sizeof(mi)};
    RECT frame{}, wr{};
    if (!GetMonitorInfoW(mon, &mi) || !GetWindowRect(hwnd, &wr)) return;
    if (FAILED(DwmGetWindowAttribute(hwnd, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) frame = wr;
    if (frame.top <= mi.rcMonitor.top + 1 && frame.bottom >= mi.rcMonitor.bottom - 1) return;  // snapped full height
    const LONG strip = mi.rcMonitor.top + static_cast<LONG>(std::ceil(TopBar::kHeight * GetDpiForWindow(bar->Hwnd()) / 96.f));
    if (frame.top >= strip) return;
    const LONG dy = strip - frame.top;
    SetWindowPos(hwnd, nullptr, wr.left, wr.top + dy, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// Which monitors have a maximized window on them (visible, on this virtual desktop, not ours).
// The top bar hides there and slides down when the mouse touches the top edge.
void App::UpdateMaximized() {
    const bool barWants = m_eff.barHideMaximized && m_eff.replaceTaskbar;
    const bool dockWants = m_eff.dockEnabled && m_eff.dockHide == 3;
    const bool want = barWants || dockWants || m_island.Hwnd() != nullptr;  // the island shrinks over maximized windows too
    if (want && !m_winHook)
        m_winHook = SetWinEventHook(EVENT_OBJECT_SHOW, EVENT_OBJECT_LOCATIONCHANGE, nullptr, &App::OnWindowEvent, 0, 0,
                                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    if (barWants && !m_moveHook)
        m_moveHook = SetWinEventHook(EVENT_SYSTEM_MOVESIZEEND, EVENT_SYSTEM_MOVESIZEEND, nullptr, &App::OnMoveEnd, 0, 0,
                                     WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    else if (!barWants && m_moveHook) {
        UnhookWinEvent(m_moveHook);
        m_moveHook = nullptr;
    }
    else if (!want && m_winHook) {
        UnhookWinEvent(m_winHook);
        m_winHook = nullptr;
    }
    std::vector<HMONITOR> mons;
    if (want) {
        EnumWindows(
            [](HWND w, LPARAM lp) -> BOOL {
                if (!IsWindowVisible(w) || IsIconic(w)) return TRUE;
                if (!IsZoomed(w)) {  // a window snapped to the full height counts too
                    if ((GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) != WS_CAPTION) return TRUE;
                    RECT r{};
                    MONITORINFO mi{sizeof(mi)};
                    // cheap test first: only a window about as tall as its screen is worth asking DWM
                    // (a cross-process call) for its exact frame
                    if (!GetWindowRect(w, &r) || !GetMonitorInfoW(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi) ||
                        (r.bottom - r.top) < (mi.rcMonitor.bottom - mi.rcMonitor.top) - 24)
                        return TRUE;
                    if (FAILED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) return TRUE;
                    if (r.top > mi.rcMonitor.top + 1 || r.bottom < mi.rcMonitor.bottom - 1) return TRUE;
                }
                if (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) return TRUE;
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                if (pid == GetCurrentProcessId()) return TRUE;
                BOOL cloaked = FALSE;  // on another virtual desktop, or a suspended store app
                DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
                if (cloaked) return TRUE;
                reinterpret_cast<std::vector<HMONITOR>*>(lp)->push_back(MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST));
                return TRUE;
            },
            reinterpret_cast<LPARAM>(&mons));
    }
    const auto has = [&](HMONITOR m) { return std::find(mons.begin(), mons.end(), m) != mons.end(); };
    m_bar.SetMaximized(barWants && has(m_bar.Monitor()));
    if (m_dock.IsCreated()) {
        const HMONITOR dm = m_dock.Monitor() ? m_dock.Monitor() : MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
        m_dock.SetFilled(dockWants && has(dm));
    }
    for (auto& b : m_extraBars) b->SetMaximized(barWants && has(b->Monitor()));
    m_maxHere = has(IslandMonitor(m_settings.islandMonitor));
    // The island also gets out of the way of any window reaching under it: a title bar or tabs
    // in the top middle of its screen.
    struct Under {
        RECT zone{};
        bool hit = false;
    } under;
    const HMONITOR home = IslandMonitor(m_settings.islandMonitor);
    MONITORINFO mi{sizeof(mi)};
    if (!m_maxHere && m_island.Hwnd() && GetMonitorInfoW(home, &mi)) {
        const float scale = GetDpiForWindow(m_island.Hwnd()) / 96.f;
        const LONG mid = (mi.rcMonitor.left + mi.rcMonitor.right) / 2, half = static_cast<LONG>(100.f * scale);
        under.zone = {mid - half, mi.rcMonitor.top, mid + half, mi.rcMonitor.top + static_cast<LONG>(34.f * scale)};
        EnumWindows(
            [](HWND w, LPARAM lp) -> BOOL {
                auto* u = reinterpret_cast<Under*>(lp);
                if (!IsWindowVisible(w) || IsIconic(w) || (GetWindowLongW(w, GWL_STYLE) & WS_CAPTION) != WS_CAPTION ||
                    (GetWindowLongW(w, GWL_EXSTYLE) & WS_EX_TOOLWINDOW))
                    return TRUE;
                RECT r{}, both{};
                if (!GetWindowRect(w, &r) || !IntersectRect(&both, &r, &u->zone)) return TRUE;
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                BOOL cloaked = FALSE;
                DwmGetWindowAttribute(w, DWMWA_CLOAKED, &cloaked, sizeof(cloaked));
                if (pid == GetCurrentProcessId() || cloaked) return TRUE;
                // the visible frame: GetWindowRect includes invisible resize borders
                if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r))) &&
                    !IntersectRect(&both, &r, &u->zone))
                    return TRUE;
                u->hit = true;
                return FALSE;
            },
            reinterpret_cast<LPARAM>(&under));
        m_maxHere = under.hit;
    }
    m_island.SetSlim(m_fsHere || m_maxHere);
}

// The monitor a fullscreen app covers (games, video, presentations, F11), or null.
HMONITOR App::FullscreenMonitor() const {
    HWND fg = GetForegroundWindow();
    if (!fg) return nullptr;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return m_fsMon;  // our own menus / panels: keep the current state
    wchar_t cls[64]{};
    GetClassNameW(fg, cls, 64);
    for (const wchar_t* c : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        if (!wcscmp(cls, c)) return nullptr;  // the desktop covers the monitor too
    if (!IsWindowVisible(fg) || IsIconic(fg)) return nullptr;
    // a click-through sheet over the screen (screen-control glow, overlays) is not an app in fullscreen
    if (GetWindowLongW(fg, GWL_EXSTYLE) & WS_EX_TRANSPARENT) return nullptr;
    QUERY_USER_NOTIFICATION_STATE q{};
    const HMONITOR mon = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
    if (SUCCEEDED(SHQueryUserNotificationState(&q)) && (q == QUNS_RUNNING_D3D_FULL_SCREEN || q == QUNS_PRESENTATION_MODE))
        return mon;  // exclusive fullscreen
    RECT r{};
    if (FAILED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &r, sizeof(r)))) GetWindowRect(fg, &r);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(mon, &mi)) return nullptr;
    const RECT& m = mi.rcMonitor;
    if (r.left > m.left || r.top > m.top || r.right < m.right || r.bottom < m.bottom) return nullptr;
    // an ordinary maximized window can cover the monitor when nothing reserves space: not fullscreen
    if (IsZoomed(fg) && (GetWindowLongW(fg, GWL_STYLE) & WS_CAPTION) == WS_CAPTION) return nullptr;
    return mon;
}

void App::CheckFullscreen(bool force) {
    const HMONITOR mon = (m_settings.fsHide || m_settings.fsOverlay) ? FullscreenMonitor() : nullptr;
    if (mon) SetTimer(m_host, kTimerFullscreen, 1500, nullptr);  // notice when it leaves fullscreen
    else KillTimer(m_host, kTimerFullscreen);
    if (mon == m_fsMon && !force) return;
    const bool changed = mon != m_fsMon;
    m_fsMon = mon;
    const HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    const bool hide = mon && m_settings.fsHide;
    const bool here = hide && mon == primary;
    if (changed)  // settings changes re-apply this too: only log real changes
        Log(L"Fullscreen %s", mon ? (mon == primary ? L"on (primary)" : L"on (other monitor)") : L"off");
    if (here) {
        m_launcher.Close();
        m_cc.Close();
        m_nc.Close();
        m_pulse.Close();
    }
    // Fullscreen games and video: the floating island steps aside; the notch stays as a thin sliver.
    // (Over maximized windows the floating pill shrinks to a quarter instead, see UpdateMaximized.)
    const bool notch = m_eff.islandStyle == 0;
    m_fsHere = hide && mon == IslandMonitor(m_settings.islandMonitor);  // the island's own display
    m_island.SetHidden(m_fsHere && !notch);
    m_island.SetSlim(m_fsHere || m_maxHere);
    m_bar.SetFullscreen(here);
    m_dock.SetFullscreen(hide && m_dock.Monitor() == mon);
    for (auto& b : m_extraBars) b->SetFullscreen(hide && b->Monitor() == mon);
    m_backdrop.SetSuspended(here);  // no desktop capture while a game runs
    UpdateOverlay();
}

void App::UpdateOverlay() {
    const bool want = m_fsMon && m_settings.fsOverlay;
    if (want && !m_overlayCreated) {
        m_overlayCreated = true;
        if (!m_overlay.Create(m_instance, &m_gpu)) Log(L"Game overlay unavailable");
        m_overlay.SetCaptureExcluded(CaptureHidden());
    }
    if (want) m_overlay.Show(m_fsMon);
    else m_overlay.Hide();
    UpdateMonitor();
}


