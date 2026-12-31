#include "GlassMenu.h"
#include "TopBar.h"
#include "L10n.h"
#include "Theme.h"
#include "Icons.h"
#include <windowsx.h>
#include <thread>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <wlanapi.h>
#include <algorithm>
#include <cmath>
#include "AppBarAsync.h"
#include "Log.h"
#include "TopEdge.h"
#include <cfloat>
#include "BackgroundTasks.h"

namespace {
TopBar* s_primaryBar = nullptr;  // the bar that shares the top edge with the island
}

namespace {
constexpr wchar_t kBarClass[] = L"GlassIsland.TopBar";
constexpr UINT kMsgAppBar = WM_APP + 31;
constexpr UINT kMsgNet = WM_APP + 32;
constexpr UINT kMsgNetResult = WM_APP + 35;  // wParam net, lParam signal (from the network worker)
constexpr UINT_PTR kTimerClock = 1, kTimerReveal = 2, kTimerActive = 3, kTimerTrayPop = 4;
constexpr float kShadow = 12.f;  // room below the bar for its soft shadow
constexpr float kPadY = 4.f;
constexpr wchar_t kGlyphWifi1 = 0xE872, kGlyphWifi2 = 0xE873, kGlyphWifi3 = 0xE874, kGlyphWifi = 0xE701, kGlyphEthernet = 0xE839, kGlyphMute = 0xE74F, kGlyphVol0 = 0xE992,
                  kGlyphVol1 = 0xE993, kGlyphVol2 = 0xE994, kGlyphVol3 = 0xE995;
const PROPERTYKEY kPkeyFileDesc = {{0x0CEF7D53, 0xFA64, 0x11D1, {0xA2, 0x03, 0x00, 0x00, 0xF8, 0x1F, 0xED, 0xEE}}, 3};
TopBar* g_bar = nullptr;  // for the foreground WinEvent callback

D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light

void CALLBACK OnIpChange(PVOID ctx, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE) {
    PostMessageW(static_cast<HWND>(ctx), kMsgNet, 0, 0);
}

void WINAPI OnWlan(PWLAN_NOTIFICATION_DATA d, PVOID ctx) {
    if (d && (d->NotificationSource == WLAN_NOTIFICATION_SOURCE_MSM || d->NotificationSource == WLAN_NOTIFICATION_SOURCE_ACM))
        PostMessageW(static_cast<HWND>(ctx), kMsgNet, 0, 0);
}

std::wstring AppNameFor(HWND h, DWORD pid) {
    std::wstring name;
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2]{};
        DWORD n = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(p, 0, path, &n)) {
            Microsoft::WRL::ComPtr<IShellItem2> item;
            PWSTR v = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(path, nullptr, IID_PPV_ARGS(&item))) &&
                SUCCEEDED(item->GetString(kPkeyFileDesc, &v)) && v)
                name = v;
            CoTaskMemFree(v);
            if (name.empty()) {
                std::wstring s = path;
                s = s.substr(s.find_last_of(L'\\') + 1);
                name = s.substr(0, s.find_last_of(L'.'));
            }
        }
        CloseHandle(p);
    }
    // Store apps all run inside "Application Frame Host": the window title is the better name.
    if (name.empty() || name == L"Application Frame Host") {
        wchar_t title[128]{};
        GetWindowTextW(h, title, 128);
        name = title;
    }
    return name;
}
}  // namespace

TopBar::~TopBar() {
    if (s_primaryBar == this) {
        s_primaryBar = nullptr;
        TopEdge::g_onNotchMoved = nullptr;
        TopEdge::g_pillMinL = INT_MAX;
        TopEdge::g_bottomPillL = INT_MAX;
    }
    if (m_netNotify) CancelMibChangeNotify2(m_netNotify);
    if (m_wlan) {
        WlanRegisterNotification(m_wlan, WLAN_NOTIFICATION_SOURCE_NONE, TRUE, nullptr, nullptr, nullptr, nullptr);
        WlanCloseHandle(m_wlan, nullptr);
    }
    if (m_fgHook) UnhookWinEvent(m_fgHook);
    if (g_bar == this) g_bar = nullptr;
    if (m_backdrop && m_bdTarget >= 0) m_backdrop->RemoveTarget(m_bdTarget);
    if (m_hwnd) DestroyWindow(m_hwnd);
}

bool TopBar::Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop, TrayHost* tray,
                    HMONITOR monitor) {
    m_settings = settings;
    m_gpu = gpu;
    m_instance = instance;
    m_secondary = monitor != nullptr;
    m_monitor = monitor;
    if (!m_secondary) {  // the island tells this bar when it grows or shrinks
        s_primaryBar = this;
        TopEdge::g_onNotchMoved = [] {
            if (s_primaryBar) s_primaryBar->Kick();
        };
    }
    m_backdrop = backdrop;
    m_tray = tray;
    QueryPerformanceFrequency(&m_freq);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wic));

    WNDCLASSEXW wc{sizeof(wc)};
    wc.style = CS_DBLCLKS;
    wc.lpfnWndProc = &TopBar::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kBarClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
                             kBarClass, L"GlassIsland Bar", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
    if (!m_hwnd) return false;
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    if (!m_renderer.Init(gpu, m_hwnd, 1, 1)) return false;
    m_renderer.SetNonBlocking(true);

    IDWriteFactory* dw = m_renderer.DWrite();
    auto fmt = [dw](const wchar_t* family, float size, DWRITE_FONT_WEIGHT w, ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                        L"en-us", &out)))
            return;
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    fmt(L"Segoe UI Variable Display", 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtApp);
    fmt(L"Segoe UI Variable Text", 13.f, DWRITE_FONT_WEIGHT_NORMAL, m_fmtText);
    fmt(L"Segoe Fluent Icons", 14.f, DWRITE_FONT_WEIGHT_NORMAL, m_fmtIcon);
    if (m_fmtIcon) m_fmtIcon->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    fmt(L"Segoe UI Variable Text", 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtMini);
    fmt(L"Segoe UI Variable Text", 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, m_fmtMiniR);
    if (m_fmtMiniR) m_fmtMiniR->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);

    const float k = 520.f;
    m_hlA.Configure(400.f, 2.f * std::sqrt(400.f), 0.003f);
    m_actA.Configure(400.f, 2.f * std::sqrt(400.f), 0.003f);
    m_hlX.Configure(k, 2.f * std::sqrt(k) * 0.82f, 0.2f);  // the highlight glides, with a hint of overshoot
    m_hlW.Configure(k, 2.f * std::sqrt(k) * 0.82f, 0.2f);
    m_pillL.Configure(260.f, 2.f * std::sqrt(260.f) * 0.8f, 0.2f);  // the pill stretches with a soft overshoot
    m_slide.Configure(300.f, 2.f * std::sqrt(300.f) * 0.86f, 0.002f);  // fullscreen reveal: a quick, soft slide
    m_slide.SetImmediate(1.f);

    if (!m_secondary) g_bar = this;
    if (!m_secondary) m_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &TopBar::OnForeground, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    UpdateApp(GetForegroundWindow());
    UpdateClock();
    // network and Wi-Fi signal change events, so the icon is live instead of minute-polled
    if (!m_secondary) NotifyIpInterfaceChange(AF_UNSPEC, &OnIpChange, m_hwnd, FALSE, &m_netNotify);
    DWORD ver = 0;
    if (!m_secondary && WlanOpenHandle(2, nullptr, &ver, &m_wlan) == ERROR_SUCCESS)
        WlanRegisterNotification(m_wlan, WLAN_NOTIFICATION_SOURCE_MSM | WLAN_NOTIFICATION_SOURCE_ACM, TRUE, &OnWlan, m_hwnd,
                                 nullptr, nullptr);
    else
        m_wlan = nullptr;
    UpdateNetwork();
    m_userShown = true;

    RegisterAppBar(Reserve());  // "hide when maximized": maximized windows get the whole height
    Layout();
    return true;

}

void TopBar::Kick() {
    if (!m_hwnd || m_animating || !IsWindowVisible(m_hwnd)) return;  // hidden: drawn on show
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

void TopBar::OnBackdropUpdated() { Kick(); }

void TopBar::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void TopBar::ApplySettings(const Settings& settings) {
    const bool restyle = settings.barStyle != m_settings.barStyle || settings.barPosition != m_settings.barPosition ||
                         settings.dockIconSize != m_settings.dockIconSize;
    const bool reserve = settings.barHideMaximized != m_settings.barHideMaximized || restyle;
    m_settings = settings;
    if (reserve && m_hwnd) {  // reserve the strip again, or give it back to maximized windows
        RegisterAppBar(m_userShown && Reserve());
        m_lastWin = {};
        Layout();
    }
    if (restyle && m_hwnd) {  // pill <-> full bar: new hit region and layout
        m_pillTarget = 0.f;
        m_lastRgn = {};
        m_lastWin = {};
        Layout();
    }
    Kick();
}

void TopBar::Show(bool show) {
    if (!m_hwnd) return;
    m_userShown = show;
    RegisterAppBar(show && Reserve());
    if (!show && !m_secondary) TopEdge::PublishBottomPill(INT_MAX);  // the dock may centre again
    if (show) {
        m_pillTarget = 0.f;  // lay out afresh so the dock learns where the pill is
        Layout();
    }
    ApplyVisibility();
}

void TopBar::ApplyVisibility() {
    // Over a maximized window the edge brings it back; over a game or full-screen video nothing does.
    const bool fs = m_maxApp && !m_startOpen;
    if ((!fs || m_fsApp) && m_peek) {
        m_peek = false;
        if (onPeek && Bottom()) onPeek(false);
    }
    if (m_userShown && fs && !m_fsApp) {
        SetTimer(m_hwnd, kTimerReveal, 50, nullptr);  // watch the top edge while a fullscreen app is in front
    } else {
        KillTimer(m_hwnd, kTimerReveal);
        m_edgeTicks = m_awayTicks = 0;
    }
    const bool visible = m_userShown && !m_fsApp && (!fs || m_peek);
    if (m_backdrop && m_bdTarget >= 0) m_backdrop->SetActive(m_bdTarget, visible);
    const bool shown = IsWindowVisible(m_hwnd) != FALSE;
    if (visible) {
        if (!shown) m_slide.SetImmediate(fs ? 0.f : 1.f);  // over a fullscreen app it slides down from above
        m_slide.target = 1.f;
        if (!shown) {
            if (onWake) onWake();
            Tick();
            PlaceSlide();
            SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);  // above the app
            ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
        }
        if (fs) Kick();
    } else if (shown) {
        if (fs && m_slide.value > 0.02f) {  // peek over: slide back up, Tick hides it at the end
            m_slide.target = 0.f;
            Kick();
        } else {
            ShowWindow(m_hwnd, SW_HIDE);
            m_slide.SetImmediate(1.f);
            PlaceSlide();
        }
    }
}

// The window never moves while it slides: moving a window is not synced with the screen's
// refresh and stutters. Render() shifts the drawing instead (SlideOffset), frame-locked.
void TopBar::PlaceSlide() {}

float TopBar::SlideOffset() const {
    const float t = std::clamp(m_slide.value, 0.f, 1.2f);
    return (Bottom() ? 1.f : -1.f) * (1.f - t) * (BarB() + kShadow + 4.f);  // away through its own edge
}

// Over a fullscreen app (video, F11, borderless games) the bar is gone; resting the mouse on
// the very top edge for a moment slides it down, like the Mac's menu bar, and it slides away
// once the mouse leaves it. Never while the app hides the cursor (games, playing video).
void TopBar::PollReveal() {
    POINT pt;
    MONITORINFO mi{sizeof(mi)};
    if (!GetCursorPos(&pt) || !GetMonitorInfoW(m_monitor, &mi)) return;
    CURSORINFO ci{sizeof(ci)};
    const bool cursor = GetCursorInfo(&ci) && (ci.flags & CURSOR_SHOWING);
    const bool onMon = pt.x >= mi.rcMonitor.left && pt.x < mi.rcMonitor.right && pt.y >= mi.rcMonitor.top - 2 &&
                       pt.y < mi.rcMonitor.bottom;
    const float s = m_dpi / 96.f;
    if (!m_peek) {
        const bool atEdge = Bottom() ? pt.y >= mi.rcMonitor.bottom - 2 : pt.y <= mi.rcMonitor.top + 1;
        const bool edge = cursor && onMon && atEdge && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000);
        m_edgeTicks = edge ? m_edgeTicks + 1 : 0;
        if (m_edgeTicks >= 3) {  // ~150 ms on the edge: not just passing by
            m_peek = true;
            m_edgeTicks = m_awayTicks = 0;
            ApplyVisibility();
            if (onPeek && Bottom()) onPeek(true);
        }
        return;
    }
    // stay while the mouse is on the bar, or one of our panels it opened has focus
    DWORD pid = 0;
    if (HWND fg = GetForegroundWindow()) GetWindowThreadProcessId(fg, &pid);
    const LONG reach = static_cast<LONG>(std::lround((Bottom() ? BottomRowDip(m_settings) + 12.f : kHeight + 28.f) * s));
    const bool onBar = onMon && (Bottom() ? pt.y >= mi.rcMonitor.bottom - reach : pt.y <= mi.rcMonitor.top + reach);
    m_awayTicks = (onBar || pid == GetCurrentProcessId()) ? 0 : m_awayTicks + 1;
    if (m_awayTicks >= 8) {  // ~0.4 s away
        m_peek = false;
        m_awayTicks = 0;
        ApplyVisibility();
        if (onPeek && Bottom()) onPeek(false);
    }
}

void TopBar::RegisterAppBar(bool on) {
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = m_hwnd;
    if (on && !m_appBar) {
        abd.uCallbackMessage = kMsgAppBar;
        m_appBar = SHAppBarMessage(ABM_NEW, &abd) != 0;
    } else if (!on && m_appBar) {
        SHAppBarMessage(ABM_REMOVE, &abd);
        m_appBar = false;
        m_reserved = {};
    }
}

void TopBar::Layout() {
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    const float s = m_dpi / 96.f;
    if (!m_secondary) m_monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(m_monitor, &mi)) return;  // monitor gone: the app rebuilds the bars
    const LONG strip = static_cast<LONG>(std::ceil(BarB() * s));
    LONG top = mi.rcMonitor.top;
    if (m_appBar) {  // reserve the strip: maximized windows start below the bar
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = m_hwnd;
        abd.uEdge = ABE_TOP;
        abd.rc = mi.rcMonitor;
        abd.rc.bottom = abd.rc.top + strip;
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.bottom = abd.rc.top + strip;
        if (!EqualRect(&abd.rc, &m_reserved)) {
            AppBarAsync::SetPos(abd);  // Explorer moves maximized windows meanwhile
            m_reserved = abd.rc;
        }
        top = abd.rc.top;
    }
    if (Bottom()) {  // level with the dock: the pill's band (centred kBand below the window top) on the dock's middle
        const float mid = 8.f + (m_settings.dockIconSize + 18.f) / 2.f;
        top = mi.rcMonitor.bottom - static_cast<LONG>(std::lround((mid + (4.f + BarB()) / 2.f) * s));
    }
    const UINT pw = static_cast<UINT>(mi.rcMonitor.right - mi.rcMonitor.left);
    const UINT ph = static_cast<UINT>(std::ceil((BarB() + kShadow) * s));
    m_screenL = mi.rcMonitor.left;
    m_w = pw / s;
    const RECT want{mi.rcMonitor.left, top, mi.rcMonitor.left + static_cast<LONG>(pw), top + static_cast<LONG>(ph)};
    if (EqualRect(&want, &m_lastWin)) return;  // appbar notifications echo between bars: ignore no-ops
    m_lastWin = want;
    m_slideY = top;  // Layout puts it at rest
    SetWindowPos(m_hwnd, HWND_TOPMOST, mi.rcMonitor.left, top, static_cast<int>(pw), static_cast<int>(ph),
                 SWP_NOACTIVATE | (IsWindowVisible(m_hwnd) ? SWP_NOZORDER : 0));  // keep the island above
    m_renderer.Resize(pw, ph);
    RECT wr;
    GetWindowRect(m_hwnd, &wr);
    if (!m_backdrop) {
    } else if (m_bdTarget < 0) {
        m_bdTarget = m_backdrop->AddTarget(wr);
    } else {
        m_backdrop->SetRegion(m_bdTarget, wr);
    }
    const RECT rgn{0, 0, static_cast<LONG>(pw), strip};  // the shadow below is click-through
    if (Pill()) {
        m_lastRgn = {};
        UpdatePillRegion();
    } else if (!EqualRect(&rgn, &m_lastRgn)) {
        m_lastRgn = rgn;
        SetWindowRgn(m_hwnd, CreateRectRgnIndirect(&rgn), FALSE);
    }
    Kick();
}

// ---------------------------------------------------------------- content

void TopBar::UpdateClock() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    wchar_t date[64]{}, time[32]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd d MMM", date, 64, nullptr);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, time, 32);
    m_clock = std::wstring(date) + L"   " + time;
    wchar_t shortDate[64]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_SHORTDATE, &st, nullptr, shortDate, 64, nullptr);
    m_clockTime = time;
    m_clockDate = shortDate;
    const UINT ms = (60u - st.wSecond) * 1000u - st.wMilliseconds + 30u;  // just after the next minute
    SetTimer(m_hwnd, kTimerClock, ms, nullptr);
    Kick();
}

void TopBar::UpdateNetwork() {
    // The route and Wi-Fi queries can take tens of ms (WLAN service round trips): run them on a
    // worker with its own WLAN handle and post the result back (kMsgNetResult).
    if (m_netBusy || !m_hwnd) return;
    m_netBusy = true;
    const bool wantSignal = m_wlan != nullptr;
    const bool started = BackgroundTasks::Start(L"network status", [hwnd = m_hwnd, wantSignal] {
        int net = 0;
        DWORD index = 0;
        if (GetBestInterface(0x08080808, &index) == NO_ERROR) {  // route to the internet exists
            MIB_IF_ROW2 row{};
            row.InterfaceIndex = index;
            net = GetIfEntry2(&row) == NO_ERROR && row.Type == IF_TYPE_IEEE80211 ? 1 : 2;
        }
        int signal = 100;
        HANDLE wlan = nullptr;
        DWORD ver = 0;
        if (net == 1 && wantSignal && WlanOpenHandle(2, nullptr, &ver, &wlan) == ERROR_SUCCESS) {
            PWLAN_INTERFACE_INFO_LIST list = nullptr;
            if (WlanEnumInterfaces(wlan, nullptr, &list) == ERROR_SUCCESS) {
                for (DWORD i = 0; i < list->dwNumberOfItems; ++i) {
                    if (list->InterfaceInfo[i].isState != wlan_interface_state_connected) continue;
                    DWORD cb = 0;
                    PWLAN_CONNECTION_ATTRIBUTES attr = nullptr;
                    if (WlanQueryInterface(wlan, &list->InterfaceInfo[i].InterfaceGuid, wlan_intf_opcode_current_connection,
                                           nullptr, &cb, reinterpret_cast<PVOID*>(&attr), nullptr) == ERROR_SUCCESS) {
                        signal = static_cast<int>(attr->wlanAssociationAttributes.wlanSignalQuality);
                        WlanFreeMemory(attr);
                    }
                    break;
                }
                WlanFreeMemory(list);
            }
            WlanCloseHandle(wlan, nullptr);
        }
        BackgroundTasks::Post(hwnd, kMsgNetResult, static_cast<WPARAM>(net), static_cast<LPARAM>(signal));
    });
    if (!started) m_netBusy = false;
}

void TopBar::ApplyNetwork(int net, int signal) {
    m_netBusy = false;
    const int bars = signal >= 75 ? 3 : signal >= 50 ? 2 : signal >= 25 ? 1 : 0;  // redraw on a bar change only
    const int oldBars = m_signal >= 75 ? 3 : m_signal >= 50 ? 2 : m_signal >= 25 ? 1 : 0;
    m_signal = signal;
    if (net != m_net || bars != oldBars) {
        m_net = net;
        Kick();
    }
}

void TopBar::UpdateApp(HWND fg) {
    if (!fg) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(fg, &pid);
    if (pid == GetCurrentProcessId()) return;
    wchar_t cls[64]{};
    GetClassNameW(fg, cls, 64);
    std::wstring name;
    if (!wcscmp(cls, L"Progman") || !wcscmp(cls, L"WorkerW")) {
        name = L"Desktop";
        m_fgWnd = nullptr;
    }
    else if (!wcscmp(cls, L"Shell_TrayWnd") || !wcscmp(cls, L"Shell_SecondaryTrayWnd"))
        return;
    else if (pid == m_appPid && wcscmp(cls, L"ApplicationFrameWindow")) {
        m_fgWnd = GetAncestor(fg, GA_ROOTOWNER);  // same app, maybe another of its windows
        return;
    }
    else
        name = AppNameFor(fg, pid);
    if (name != L"Desktop") m_fgWnd = GetAncestor(fg, GA_ROOTOWNER);
    m_appPid = pid;
    if (name != m_app) {
        m_app = name;
        Kick();
    }
}

void TopBar::SetPrivacy(bool camera, bool mic) {
    if (camera == m_camInUse && mic == m_micInUse) return;
    m_camInUse = camera;
    m_micInUse = mic;
    Kick();
}

void TopBar::SetDesktop(int index, int count, const std::wstring& name) {
    if (index == m_deskIndex && count == m_deskCount && name == m_deskName) return;
    const bool relayout = (count > 1) != (m_deskCount > 1) || name != m_deskName;
    m_deskIndex = index;
    m_deskCount = count;
    m_deskName = name;
    if (relayout) Layout();
    Kick();
}

void TopBar::SetWeather(const std::wstring& icon, const std::wstring& temp) {
    if (icon == m_wxIcon && temp == m_wxTemp) return;
    m_wxIcon = icon;
    m_wxTemp = temp;
    Layout();
    Kick();
}

void TopBar::ShowTrayOverflow(POINT pt, bool right) {
    const int hidden = std::min(m_trayHidden, static_cast<int>(m_icons.size()));
    if (hidden <= 0) return;
    if (Bottom() && !right) {  // a glass grid of the icons above the "^", like Windows' own
        if (!m_trayPopMade) {
            m_trayPopMade = true;
            if (m_trayPop.Create(m_instance, m_gpu, m_settings)) {
                m_trayPop.onIconClick = [this](int i, bool r) {
                    if (i < 0 || i >= static_cast<int>(m_trayPopIcons.size()) || !m_tray) return;
                    POINT at;
                    GetCursorPos(&at);
                    m_tray->Click(m_trayPopIcons[i], r, false, at);
                };
                m_trayPop.onHover = [this](bool in) {
                    if (!in) SetTimer(m_hwnd, kTimerTrayPop, 450, nullptr);
                };
            }
        }
        if (m_trayPop.IsShown()) {
            m_trayPop.Hide();
            return;
        }
        std::vector<std::pair<std::wstring, ComPtr<IWICBitmapSource>>> grid;
        m_trayPopIcons.assign(m_icons.begin(), m_icons.begin() + hidden);
        for (const TrayIcon& t : m_trayPopIcons) {
            auto c = m_iconCache.find({t.hwnd, t.id});
            grid.emplace_back(t.tip, c == m_iconCache.end() ? nullptr : c->second.wic);
        }
        const float s = m_dpi / 96.f;
        RECT wr;
        GetWindowRect(m_hwnd, &wr);
        int ax = pt.x;
        for (const Hit& h : m_hits)
            if (h.part == Part::Tray && h.index == kTrayOverflow)
                ax = wr.left + static_cast<int>(std::lround((h.rc.left + h.rc.right) / 2 * s));
        m_trayPop.ShowIcons(grid, ax, wr.top + static_cast<int>(std::lround(m_bandT * s)) - static_cast<int>(std::lround(4 * s)));
        SetTimer(m_hwnd, kTimerTrayPop, 2500, nullptr);  // never touched: close on its own
        if (onWake) onWake();
        return;
    }
    HMENU m = CreatePopupMenu();
    for (int i = 0; i < hidden; ++i) {
        std::wstring tip = m_icons[i].tip;
        if (const size_t nl = tip.find_first_of(L"\r\n"); nl != std::wstring::npos) tip.resize(nl);
        if (tip.empty()) tip = L"Icon " + std::to_wstring(i + 1);
        AppendMenuW(m, MF_STRING, static_cast<UINT_PTR>(i + 1), tip.c_str());
    }
    SetForegroundWindow(m_hwnd);
    const int cmd = GlassMenu::Track(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_TOPALIGN | TPM_LEFTALIGN, pt.x, pt.y, m_hwnd);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (cmd >= 1 && cmd <= hidden && cmd - 1 < static_cast<int>(m_icons.size()) && m_tray) {
        POINT at;
        GetCursorPos(&at);
        m_tray->Click(m_icons[cmd - 1], right, false, at);
    }
}

void TopBar::ShowAppMenu(POINT pt) {
    HWND w = m_fgWnd;
    if (!w || !IsWindow(w)) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    wchar_t path[MAX_PATH * 2]{};
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        DWORD n = ARRAYSIZE(path);
        if (!QueryFullProcessImageNameW(p, 0, path, &n)) path[0] = 0;
        CloseHandle(p);
    }
    enum { kMin = 1, kMax, kCloseWin, kQuit, kLocation, kTaskMgr };
    const bool zoomed = IsZoomed(w) != FALSE;
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, kMin, L"Minimize");
    AppendMenuW(m, MF_STRING, kMax, zoomed ? L"Restore" : L"Maximize");
    AppendMenuW(m, MF_STRING, kCloseWin, L"Close window");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING | (path[0] ? 0 : MF_GRAYED), kLocation, L"Show in File Explorer");
    AppendMenuW(m, MF_STRING, kTaskMgr, L"Task Manager");
    AppendMenuW(m, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(m, MF_STRING, kQuit, (L"Quit " + m_app).c_str());
    SetForegroundWindow(m_hwnd);  // menus need a foreground owner
    const int cmd = GlassMenu::Track(m, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_TOPALIGN | TPM_LEFTALIGN, pt.x, pt.y, m_hwnd);
    PostMessageW(m_hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
    switch (cmd) {
    case kMin:
        PostMessageW(w, WM_SYSCOMMAND, SC_MINIMIZE, 0);
        return;
    case kMax:
        PostMessageW(w, WM_SYSCOMMAND, zoomed ? SC_RESTORE : SC_MAXIMIZE, 0);
        break;
    case kCloseWin:
        PostMessageW(w, WM_SYSCOMMAND, SC_CLOSE, 0);
        return;
    case kQuit: {  // like Cmd+Q: ask every visible top-level window of the app to close
        struct Ctx { DWORD pid; } ctx{pid};
        EnumWindows([](HWND h, LPARAM lp) -> BOOL {
            DWORD p = 0;
            GetWindowThreadProcessId(h, &p);
            if (p == reinterpret_cast<Ctx*>(lp)->pid && IsWindowVisible(h) && !GetWindow(h, GW_OWNER))
                PostMessageW(h, WM_SYSCOMMAND, SC_CLOSE, 0);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&ctx));
        return;
    }
    case kLocation: {
        PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(path);
        if (pidl) {
            SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
            ILFree(pidl);
        }
        return;
    }
    case kTaskMgr:
        ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
        return;
    default:
        break;
    }
    SetForegroundWindow(w);  // dismissed (or maximized): give the app its focus back
}

void CALLBACK TopBar::OnForeground(HWINEVENTHOOK, DWORD, HWND h, LONG, LONG, DWORD, DWORD) {
    if (g_bar) g_bar->UpdateApp(h);
}

void TopBar::SetVolume(float level, bool muted) {
    m_volume = level;
    m_muted = muted;
    Kick();
}

void TopBar::SetBattery(bool present, int percent, bool onAc) {
    m_hasBattery = present;
    m_battery = percent;
    m_onAc = onAc;
    Kick();
}

void TopBar::OnTrayChanged() {
    if (!m_tray || !m_wic) return;
    std::vector<TrayIcon> icons = m_tray->Snapshot();
    std::map<std::pair<HWND, UINT>, IconCache> next;
    for (TrayIcon& t : icons) {
        const auto key = std::make_pair(t.hwnd, t.id);
        IconCache c;
        if (auto it = m_iconCache.find(key); it != m_iconCache.end()) c = it->second;
        if (c.serial != t.serial || !c.wic) {
            ComPtr<IWICBitmap> bmp;
            ComPtr<IWICFormatConverter> conv;
            c.wic.Reset();
            if (SUCCEEDED(m_wic->CreateBitmapFromHICON(t.icon, &bmp)) &&
                SUCCEEDED(m_wic->CreateFormatConverter(&conv)) &&
                SUCCEEDED(conv->Initialize(bmp.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                           0, WICBitmapPaletteTypeCustom)))
                c.wic = conv;
            c.bmp.Reset();
            c.serial = t.serial;
        }
        next[key] = c;
        DestroyIcon(t.icon);  // our copy; the image now lives in c.wic
        t.icon = nullptr;
    }
    m_iconCache.swap(next);
    m_icons = std::move(icons);
    Kick();
}

// ---------------------------------------------------------------- frame

void TopBar::Tick() {
    if (m_trayPop.IsAnimating()) m_trayPop.Tick();
    if (!m_hwnd) {
        m_animating = false;
        return;
    }
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f);
    bool settled = true;
    for (Spring* s : {&m_hlA, &m_actA, &m_hlX, &m_hlW, &m_pillL, &m_slide}) {
        s->Step(dt);
        settled = settled && s->Settled();
    }
    if (settled)
        for (Spring* s : {&m_hlA, &m_actA, &m_hlX, &m_hlW, &m_pillL, &m_slide}) s->Snap();
    if (m_slide.target == 0.f && m_slide.value < 0.02f) {  // slid away: hide, and rest at the normal place
        ShowWindow(m_hwnd, SW_HIDE);
        m_slide.SetImmediate(1.f);
        PlaceSlide();
        m_animating = false;
        return;
    }
    Render();
    UpdatePillRegion();
    PlaceSlide();
    m_animating = !settled || !m_pillL.Settled() || m_renderer.Dropped();
}

void TopBar::BuildHits(ID2D1DeviceContext*) {
    m_hits.clear();
    IDWriteFactory* dw = m_renderer.DWrite();
    auto measure = [dw](const std::wstring& text, IDWriteTextFormat* f) {
        ComPtr<IDWriteTextLayout> l;
        DWRITE_TEXT_METRICS m{};
        if (f && !text.empty() &&
            SUCCEEDED(dw->CreateTextLayout(text.c_str(), static_cast<UINT32>(text.size()), f, 2000.f, kHeight, &l)))
            l->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    };
    const bool pill = Pill();
    // the notch's live edges in this bar's DIPs, widened by the breathing gap
    const float sc = m_dpi / 96.f;
    const bool shareEdge = !m_secondary && !Bottom() && TopEdge::g_notchR > TopEdge::g_notchL;  // the notch is up top
    const float notchL = shareEdge ? (TopEdge::g_notchL - m_screenL) / sc - TopEdge::kGap : FLT_MAX;
    // corner pill: its left end (launcher button + padding) always comes after the last item, so the
    // items must stop that much further right for the pill's background to clear the notch too
    const float pillTail = pill ? 38.f : 0.f;
    const float notchR = shareEdge ? (TopEdge::g_notchR - m_screenL) / sc + TopEdge::kGap + pillTail : -FLT_MAX;
    const auto clear = [&](float l, float r) { return r <= notchL || l >= notchR; };
    m_bandT = pill ? 4.f : 0.f;  // the strip the content is centred in
    m_bandB = BarB();
    const float t = m_bandT + kPadY * (pill ? 0.5f : 1.f), b = m_bandB - kPadY * (pill ? 0.5f : 1.f);
    if (!pill) {
        m_hits.push_back({Part::Launcher, 0, {8.f, t, 36.f, b}});
        float lx = 38.f;
        if (m_settings.barAppName && !m_app.empty()) {
            // the name ellipsizes before it reaches the notch
            const float w = std::min({measure(m_app, m_fmtApp.Get()), 360.f, notchL - 38.f - 16.f});
            if (w >= 24.f) {
                m_hits.push_back({Part::App, 0, {38.f, t, 38.f + w + 16.f, b}});
                lx += w + 20.f;
            }
        }
        if (m_settings.barDesktops && m_deskCount > 1) {
            const float w = measure(m_deskName, m_fmtText.Get()) + 22.f + m_deskCount * 7.f;
            if (clear(lx, lx + w)) m_hits.push_back({Part::Desktop, 0, {lx, t, lx + w, b}});
        }
    }
    float x = m_w - (pill ? (Bottom() ? 18.f : 16.f) : 8.f);
    float cw = measure(m_clock, m_fmtText.Get()) + 18.f;
    if (Bottom()) {  // two lines, right-aligned: time over date
        m_clockTW = measure(m_clockTime, m_fmtText.Get());
        m_clockDW = measure(m_clockDate, m_fmtText.Get());
        cw = std::max(m_clockTW, m_clockDW) + 18.f;
    }
    m_hits.push_back({Part::Clock, 0, {x - cw, t, x, b}});
    x -= cw + 4.f;
    if (m_hasBattery) {
        const float pw = m_settings.barBatteryPercent ? measure(std::to_wstring(m_battery) + L"%", m_fmtText.Get()) + 4.f : 0.f;
        m_hits.push_back({Part::Battery, 0, {x - 36.f - pw, t, x, b}});
        x -= 38.f + pw;
    }
    m_hits.push_back({Part::Volume, 0, {x - 30.f, t, x, b}});
    x -= 32.f;
    m_hits.push_back({Part::Network, 0, {x - 30.f, t, x, b}});
    x -= 40.f;
    // clock, battery, volume and network never move: the island stops short of them
    if (!m_secondary) TopEdge::g_pillMinL = m_screenL + static_cast<int>((x + 6.f - (pill ? 36.f + 8.f : 0.f)) * sc);
    if (m_settings.weather && !m_wxTemp.empty() && !Bottom()) {  // the bottom pill stays a compact tray
        const float w = measure(m_wxTemp, m_fmtText.Get()) + 34.f;
        if (clear(x - w, x)) {
            m_hits.push_back({Part::Weather, 0, {x - w, t, x, b}});
            x -= w + 6.f;
        }
    }
    if (m_settings.pulseBar && !m_pulse.hCpu.empty() && !Bottom()) {  // Pulse: CPU / GPU / RAM sparklines
        const float w = (m_pulse.hasGpu ? 3 : 2) * 46.f + (m_pulse.hasGpu ? 2 : 1) * 6.f + 12.f;
        if (clear(x - w, x)) {
            m_hits.push_back({Part::Pulse, 0, {x - w, t, x, b}});
            x -= w + 8.f;
        }
    }
    if (m_micInUse || m_camInUse) {  // privacy dots, like the Mac's orange / green indicator
        const float w = (m_micInUse && m_camInUse) ? 30.f : 20.f;
        m_hits.push_back({Part::Privacy, 0, {x - w, t, x, b}});  // privacy dots always stay visible
        x -= w + 6.f;
    }
    {  // tray icons, first one leftmost. Icons the notch would cover move into a "»" overflow list
        const int n = static_cast<int>(m_icons.size());
        const auto fitting = [&](float from) {
            int fit = 0;
            for (float xx = from; fit < n && clear(xx - 28.f, xx); xx -= 30.f) ++fit;
            return fit;
        };
        int fit = Bottom() ? 0 : fitting(x);  // bottom: all of them behind one "^", like Windows
        m_trayHidden = 0;
        if (fit < n && clear(x - 22.f, x)) {
            m_hits.push_back({Part::Tray, kTrayOverflow, {x - 22.f, t, x, b}});
            x -= 24.f;
            fit = Bottom() ? 0 : fitting(x);
            m_trayHidden = n - fit;
        }
        for (int i = n - 1; i >= n - fit; --i) {
            m_hits.push_back({Part::Tray, i, {x - 28.f, t, x, b}});
            x -= 30.f;
        }
    }
    if (pill) {  // the pill starts with the launcher (and the app's name)
        if (m_settings.barAppName && !m_app.empty()) {
            const float w = std::min(measure(m_app, m_fmtApp.Get()), 240.f) + 16.f;
            if (!shareEdge || x - w - 2.f >= notchR) {  // the name gives way to an open notch
                m_hits.push_back({Part::App, 0, {x - w, t, x, b}});
                x -= w + 2.f;
            }
        }
        if (!Bottom()) {  // at the bottom the dock carries the launcher
            m_hits.push_back({Part::Launcher, 0, {x - 28.f, t, x, b}});
            x -= 28.f;
        }
        const float target = std::floor(x - 8.f);
        if (!m_secondary)
            TopEdge::PublishBottomPill(Bottom() ? m_screenL + static_cast<int>(std::floor(target * sc)) : INT_MAX);
        if (target != m_pillTarget) {
            const bool first = m_pillTarget == 0.f;
            m_pillTarget = target;
            m_pillL.target = target;
            if (first) m_pillL.SetImmediate(target);
            else m_animating = true;
            UpdatePillRegion();
        }
    }
}

void TopBar::UpdatePillRegion() {
    if (!m_hwnd || !Pill() || m_pillTarget <= 0.f) return;
    const float s = m_dpi / 96.f;
    // the wider of where the pill is and where it's going, so nothing gets clipped mid-glide
    const float left = std::min(m_pillTarget, m_pillL.value > 0.f ? m_pillL.value : m_pillTarget) - 2.f;
    const RECT rgn{static_cast<LONG>(std::floor(left * s)), static_cast<LONG>(std::floor((m_bandT - 1.f) * s)),
                   static_cast<LONG>(std::ceil((m_w - 4.f) * s)), static_cast<LONG>(std::ceil((m_bandB + 1.f) * s))};
    if (EqualRect(&rgn, &m_lastRgn)) return;
    m_lastRgn = rgn;
    SetWindowRgn(m_hwnd, CreateRectRgnIndirect(&rgn), FALSE);
}

const TopBar::Hit* TopBar::HitAt(float x, float y) const {
    if (y < 0 || y > BarB()) return nullptr;
    for (const Hit& h : m_hits)
        if (x >= h.rc.left && x <= h.rc.right) return &h;
    return nullptr;
}

void TopBar::DrawBattery(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float cx = (rc.left + rc.right) / 2, cy = (m_bandT + m_bandB) / 2;
    Icons::Battery(ctx, m_solid.Get(), cx, cy, m_battery / 100.f, m_onAc, White(a),
                   D2D1::ColorF(m_settings.accent[0], m_settings.accent[1], m_settings.accent[2], a));
}

// Green when calm, amber when busy, red when maxed: the colour itself is the reading.
static D2D1_COLOR_F PulseColor(float v, float a) {
    const D2D1_COLOR_F g{0.2f, 0.84f, 0.35f, a}, y{1.f, 0.72f, 0.1f, a}, r{1.f, 0.27f, 0.23f, a};
    auto mix = [a](const D2D1_COLOR_F& p, const D2D1_COLOR_F& q, float t) {
        t = std::clamp(t, 0.f, 1.f);
        return D2D1_COLOR_F{p.r + (q.r - p.r) * t, p.g + (q.g - p.g) * t, p.b + (q.b - p.b) * t, a};
    };
    return v < 0.5f ? mix(g, y, (v - 0.35f) / 0.15f) : mix(y, r, (v - 0.7f) / 0.2f);
}

void TopBar::SetPulse(const Pulse& p) {
    const bool layout = p.hasGpu != m_pulse.hasGpu || p.hCpu.empty() != m_pulse.hCpu.empty();
    m_pulse = p;
    (void)layout;  // hits are rebuilt every frame
    Kick();
}

void TopBar::DrawPulse(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc) {
    ComPtr<ID2D1Factory> factory;
    ctx->GetFactory(&factory);
    struct M { const wchar_t* label; float v; const std::vector<float>* h; };
    const M ms[3] = {{L"CPU", m_pulse.cpu, &m_pulse.hCpu}, {L"GPU", m_pulse.gpu, &m_pulse.hGpu}, {L"RAM", m_pulse.ram, &m_pulse.hRam}};
    float x = rc.left + 6.f;
    for (int i = 0; i < 3; ++i) {
        if (i == 1 && !m_pulse.hasGpu) continue;
        const M& m = ms[i];
        const D2D1_RECT_F cell{x, rc.top + 1.f, x + 46.f, rc.bottom - 1.f};
        x += 52.f;
        m_solid->SetColor(White(0.55f));
        L10n::DrawText(ctx, m.label, 3, m_fmtMini.Get(), {cell.left, cell.top, cell.right, cell.top + 12.f}, m_solid.Get());
        wchar_t pct[8];
        swprintf_s(pct, L"%d%%", static_cast<int>(std::lround(m.v * 100.f)));
        m_solid->SetColor(White(0.95f));
        L10n::DrawText(ctx, pct, static_cast<UINT32>(wcslen(pct)), m_fmtMiniR.Get(), {cell.left, cell.top, cell.right, cell.top + 12.f},
                      m_solid.Get());
        // sparkline: last 24 samples, area + line, coloured by the current value
        const std::vector<float>& h = *m.h;
        const int n = std::min<int>(24, static_cast<int>(h.size()));
        if (n < 2) continue;
        const float gx0 = cell.left, gx1 = cell.right, gy0 = cell.top + 13.f, gy1 = cell.bottom - 1.f;
        ComPtr<ID2D1PathGeometry> area, line;
        factory->CreatePathGeometry(&area);
        factory->CreatePathGeometry(&line);
        ComPtr<ID2D1GeometrySink> sa, sl;
        area->Open(&sa);
        line->Open(&sl);
        auto pt = [&](int j) {
            const float v = std::clamp(h[h.size() - n + j], 0.f, 1.f);
            return D2D1::Point2F(gx0 + (gx1 - gx0) * j / (n - 1), gy1 - (gy1 - gy0) * std::max(v, 0.04f));
        };
        sa->BeginFigure({gx0, gy1}, D2D1_FIGURE_BEGIN_FILLED);
        sl->BeginFigure(pt(0), D2D1_FIGURE_BEGIN_HOLLOW);
        for (int j = 0; j < n; ++j) {
            sa->AddLine(pt(j));
            if (j) sl->AddLine(pt(j));
        }
        sa->AddLine({gx1, gy1});
        sa->EndFigure(D2D1_FIGURE_END_CLOSED);
        sl->EndFigure(D2D1_FIGURE_END_OPEN);
        sa->Close();
        sl->Close();
        m_solid->SetColor(White(0.07f));
        ctx->FillRoundedRectangle(Theme::Round({{gx0, gy0 - 1.f, gx1, gy1 + 1.f}, 2.f, 2.f}), m_solid.Get());
        m_solid->SetColor(PulseColor(m.v, 0.35f));
        ctx->FillGeometry(area.Get(), m_solid.Get());
        m_solid->SetColor(PulseColor(m.v, 1.f));
        ctx->DrawGeometry(line.Get(), m_solid.Get(), 1.1f);
    }
}

void TopBar::Render() {
    const float s = m_dpi / 96.f;
    const bool shaderGlass = m_renderer.HasGlass();
    if (shaderGlass) {
        ID3D11ShaderResourceView* srv = m_settings.liquid && m_backdrop ? m_backdrop->Srv(m_bdTarget) : nullptr;
        GlassParams gp{};
        gp.cx = m_w / 2 * s;
        gp.cy = BarB() / 2 * s;
        const float slideY = SlideOffset() * s;  // fullscreen reveal: the glass slides with the content
        gp.hw = (m_w / 2 + 40.f) * s;  // runs off both screen edges: no side rims
        gp.hh = BarB() / 2 * s;
        gp.radius = 0.f;
        if (Pill() && m_pillTarget > 0.f) {  // corner pill: a rounded glass capsule
            const float L = m_pillL.value, R = m_w - (Bottom() ? 8.f : 6.f), T = 4.f, B = BarB();
            gp.cx = (L + R) / 2 * s;
            gp.cy = (T + B) / 2 * s;
            gp.hw = (R - L) / 2 * s;
            gp.hh = (B - T) / 2 * s;
            gp.radius = PillR(B - T) * s;
        }
        gp.scale = s;
        gp.refraction = m_settings.refraction * 0.6f;
        gp.blurLod = 2.6f * m_settings.frost * std::sqrt(s);
        gp.darkness = m_settings.darkness * 0.75f;
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = m_settings.glassOpacity;
        gp.maxLod = m_backdrop ? m_backdrop->MaxLod(m_bdTarget) : 0.f;
        gp.canvasW = std::round(m_w * s);
        gp.canvasH = std::ceil((BarB() + kShadow) * s);
        gp.cy += slideY;
        m_renderer.DrawGlass(gp, srv);
    }
    ID2D1DeviceContext* ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass);
    if (!ctx) return;
    if (m_resGen != m_renderer.Generation()) {
        m_resGen = m_renderer.Generation();
        ctx->CreateSolidColorBrush(White(1.f), &m_solid);
        const D2D1_GRADIENT_STOP gloss[] = {{0.f, White(0.08f)}, {1.f, White(0.f)}};
        ComPtr<ID2D1GradientStopCollection> c;
        ctx->CreateGradientStopCollection(gloss, 2, &c);
        ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, 0}, {0, BarB()}), c.Get(), &m_gloss);
        for (auto& [k, v] : m_iconCache) v.bmp.Reset();
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        return;
    }
    BuildHits(ctx);
    ctx->SetTransform(D2D1::Matrix3x2F::Translation(0.f, SlideOffset()));
    if (Pill() && m_pillTarget > 0.f) {
        const float L = m_pillL.value, R = m_w - (Bottom() ? 8.f : 6.f), T = 4.f, B = BarB(), r = PillR(B - T);
        const D2D1_ROUNDED_RECT pill{{L, T, R, B}, r, r};
        if (!shaderGlass) {
            m_solid->SetColor(Theme::Card(m_settings.glassOpacity));
            ctx->FillRoundedRectangle(Theme::Round(pill), m_solid.Get());
        }
        ctx->FillRoundedRectangle(Theme::Round(pill), m_gloss.Get());
        m_solid->SetColor(Theme::g_hairlines ? Theme::Hairline() : White(0.16f));  // rim light (or the Sharp hairline)
        ctx->DrawRoundedRectangle(Theme::Round({{L + 0.5f, T + 0.5f, R - 0.5f, B - 0.5f}, r - 0.5f, r - 0.5f}), m_solid.Get(), 1.f);
        ctx->PushAxisAlignedClip({L, T, R, B}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);  // items slide in under the edge
    } else {
        if (!shaderGlass) {
            m_solid->SetColor(Theme::Card(m_settings.glassOpacity));
            ctx->FillRectangle({0, 0, m_w, kHeight}, m_solid.Get());
        }
        ctx->FillRectangle({0, 0, m_w, kHeight}, m_gloss.Get());
        m_solid->SetColor(Theme::g_hairlines ? Theme::Hairline() : White(0.10f));
        ctx->FillRectangle({0, kHeight - 1.f, m_w, kHeight}, m_solid.Get());  // hairline
    }

    {
        // In the corner pill the highlight is a compact rounded tile, like the dock's: at most
        // 32 high and a little narrower than the target, so it never stands up as a tall oval.
        const float inset = Pill() ? std::max(2.f, (m_bandB - m_bandT - 32.f) / 2) : 0.f;
        const float ht = Pill() ? m_bandT + inset : kPadY, hb = Pill() ? m_bandB - inset : kHeight - kPadY;
        const float hr = Pill() ? 10.f : 8.f;
        const float trim = Pill() ? 3.f : 0.f;  // taken off each side
        if (m_actA.value > 0.01f) {  // the open panel's icon: a brighter pill with a fine rim
            for (const Hit& h : m_hits)
                if (h.part == m_actPart && (m_actPart != Part::Tray || h.index == m_actIndex)) {
                    const float a = std::min(m_actA.value, 1.f);
                    const D2D1_ROUNDED_RECT rr{{h.rc.left + trim, ht, h.rc.right - trim, hb}, hr, hr};
                    m_solid->SetColor(White(0.24f * a));
                    ctx->FillRoundedRectangle(Theme::Round(rr), m_solid.Get());
                    m_solid->SetColor(White(0.22f * a));
                    ctx->DrawRoundedRectangle(Theme::Round(rr), m_solid.Get(), 0.8f);
                    break;
                }
        }
        if (m_hlA.value > 0.01f) {  // gliding hover pill
            const float w = std::max(m_hlW.value - 2 * trim, 4.f);
            m_solid->SetColor(White(0.20f * std::min(m_hlA.value, 1.f)));
            ctx->FillRoundedRectangle(Theme::Round({{m_hlX.value - w / 2, ht, m_hlX.value + w / 2, hb}, hr, hr}), m_solid.Get());
        }
    }

    for (const Hit& h : m_hits) {
        const D2D1_RECT_F& rc = h.rc;
        const float cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
        switch (h.part) {
        case Part::Launcher: {  // 2x2 tiles
            m_solid->SetColor(White(0.92f));
            for (int i = 0; i < 2; ++i)
                for (int j = 0; j < 2; ++j) {
                    const float x = cx - 6.f + i * 7.f, y = cy - 6.f + j * 7.f;
                    ctx->FillRoundedRectangle(Theme::Round({{x, y, x + 5.f, y + 5.f}, 1.5f, 1.5f}), m_solid.Get());
                }
            break;
        }
        case Part::App:
            m_solid->SetColor(White(0.96f));
            L10n::DrawText(ctx, m_app.c_str(), static_cast<UINT32>(m_app.size()), m_fmtApp.Get(),
                          {rc.left + 8.f, m_bandT, rc.right, m_bandB}, m_solid.Get());
            break;
        case Part::Clock:
            m_solid->SetColor(White(0.96f));
            if (Bottom()) {
                const float mid = (m_bandT + m_bandB) / 2.f;
                L10n::DrawText(ctx, m_clockTime.c_str(), static_cast<UINT32>(m_clockTime.size()), m_fmtText.Get(),
                               {rc.right - 9.f - m_clockTW, mid - 19.f, rc.right, mid + 1.f}, m_solid.Get());
                m_solid->SetColor(White(0.72f));
                L10n::DrawText(ctx, m_clockDate.c_str(), static_cast<UINT32>(m_clockDate.size()), m_fmtText.Get(),
                               {rc.right - 9.f - m_clockDW, mid - 1.f, rc.right, mid + 19.f}, m_solid.Get());
                break;
            }
            L10n::DrawText(ctx, m_clock.c_str(), static_cast<UINT32>(m_clock.size()), m_fmtText.Get(),
                          {rc.left + 9.f, m_bandT, rc.right, m_bandB}, m_solid.Get());
            break;
        case Part::Battery:
            if (m_settings.barBatteryPercent) {
                const std::wstring pct = std::to_wstring(m_battery) + L"%";
                m_solid->SetColor(White(0.92f));
                L10n::DrawText(ctx, pct.c_str(), static_cast<UINT32>(pct.size()), m_fmtText.Get(), {rc.left + 6.f, m_bandT, rc.right, m_bandB},
                              m_solid.Get());
                DrawBattery(ctx, {rc.right - 36.f, rc.top, rc.right, rc.bottom}, 1.f);
            } else {
                DrawBattery(ctx, rc, 1.f);
            }
            break;
        case Part::Pulse:
            DrawPulse(ctx, rc);
            break;
        case Part::Desktop: {
            float dx = rc.left + 9.f;
            const float cy0 = (rc.top + rc.bottom) / 2;
            for (int i = 0; i < m_deskCount; ++i, dx += 7.f) {  // one dot per desktop, the current one bright
                m_solid->SetColor(White(i == m_deskIndex ? 0.95f : 0.35f));
                ctx->FillEllipse({{dx, cy0}, 2.5f, 2.5f}, m_solid.Get());
            }
            m_solid->SetColor(White(0.92f));
            L10n::DrawText(ctx, m_deskName.c_str(), static_cast<UINT32>(m_deskName.size()), m_fmtText.Get(),
                          {dx + 4.f, m_bandT, rc.right, m_bandB}, m_solid.Get());
            break;
        }
        case Part::Weather: {
            m_solid->SetColor(White(0.95f));
            L10n::DrawText(ctx, m_wxIcon.c_str(), static_cast<UINT32>(m_wxIcon.size()), m_fmtText.Get(),
                          {rc.left + 6.f, m_bandT, rc.left + 30.f, m_bandB}, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
            L10n::DrawText(ctx, m_wxTemp.c_str(), static_cast<UINT32>(m_wxTemp.size()), m_fmtText.Get(),
                          {rc.left + 28.f, m_bandT, rc.right, m_bandB}, m_solid.Get());
            break;
        }
        case Part::Privacy: {
            float px = rc.right - 10.f;
            const float cy0 = (rc.top + rc.bottom) / 2;
            if (m_camInUse) {
                m_solid->SetColor(D2D1::ColorF(0.2f, 0.84f, 0.35f, 1.f));
                ctx->FillEllipse({{px, cy0}, 4.f, 4.f}, m_solid.Get());
                px -= 11.f;
            }
            if (m_micInUse) {
                m_solid->SetColor(D2D1::ColorF(1.f, 0.62f, 0.04f, 1.f));
                ctx->FillEllipse({{px, cy0}, 4.f, 4.f}, m_solid.Get());
            }
            break;
        }
        case Part::Volume:  // vector icons (Phase 20): crisp at any scaling, levels at a glance
            Icons::Speaker(ctx, m_solid.Get(), cx, (m_bandT + m_bandB) / 2, m_volume, m_muted, White(0.92f));
            break;
        case Part::Network: {
            const float ny = (m_bandT + m_bandB) / 2;
            if (m_net == 2)
                Icons::Ethernet(ctx, m_solid.Get(), cx, ny, White(0.92f));
            else
                Icons::Wifi(ctx, m_solid.Get(), cx, ny, m_net == 1 ? std::max(m_signal, 1) / 100.f : 0.f,
                            White(m_net == 0 ? 0.6f : 0.92f));
            break;
        }
        case Part::Tray: {
            if (h.index == kTrayOverflow && Bottom()) {  // "^": the hidden icons, like Windows' tray
                m_solid->SetColor(White(0.85f));
                ctx->DrawLine({cx - 5.f, cy + 2.5f}, {cx, cy - 2.5f}, m_solid.Get(), 1.5f);
                ctx->DrawLine({cx, cy - 2.5f}, {cx + 5.f, cy + 2.5f}, m_solid.Get(), 1.5f);
                break;
            }
            if (h.index == kTrayOverflow) {  // "»": the icons the notch covers
                m_solid->SetColor(White(0.8f));
                L10n::DrawText(ctx, L"\u00BB", 1, m_fmtText.Get(), {rc.left + 6.f, m_bandT, rc.right, m_bandB}, m_solid.Get());
                break;
            }
            if (h.index < 0 || h.index >= static_cast<int>(m_icons.size())) break;
            const TrayIcon& t = m_icons[h.index];
            auto it = m_iconCache.find({t.hwnd, t.id});
            if (it == m_iconCache.end() || !it->second.wic) break;
            IconCache& c = it->second;
            if (!c.bmp) ctx->CreateBitmapFromWicBitmap(c.wic.Get(), nullptr, &c.bmp);
            if (c.bmp)
                L10n::DrawBitmap(ctx, c.bmp.Get(), {cx - 8.f, cy - 8.f, cx + 8.f, cy + 8.f}, 1.f,
                                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            break;
        }
        default:
            break;
        }
    }
    if (Pill() && m_pillTarget > 0.f) ctx->PopAxisAlignedClip();
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
}

// ---------------------------------------------------------------- input

LRESULT CALLBACK TopBar::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<TopBar*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<TopBar*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TopBar::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    const float s = m_dpi / 96.f;
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const Hit* h = HitAt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
        const Part part = h ? h->part : Part::None;
        const int index = h ? h->index : -1;
        if (part != m_hoverPart || index != m_hoverIndex) {
            m_hoverPart = part;
            m_hoverIndex = index;
            if (h) {
                const float x = (h->rc.left + h->rc.right) / 2, w = h->rc.right - h->rc.left;
                if (m_hlA.value < 0.05f) {
                    m_hlX.SetImmediate(x);
                    m_hlW.SetImmediate(w);
                }
                m_hlX.target = x;
                m_hlW.target = w;
                m_hlA.target = 1.f;
            } else {
                m_hlA.target = 0.f;
            }
            Kick();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        m_hoverPart = Part::None;
        m_hoverIndex = -1;
        m_hlA.target = 0.f;
        Kick();
        return 0;
    case WM_LBUTTONUP:
    case WM_LBUTTONDBLCLK:
    case WM_RBUTTONUP: {
        const Hit* h = HitAt(GET_X_LPARAM(lp) / s, GET_Y_LPARAM(lp) / s);
        POINT pt;
        GetCursorPos(&pt);
        const bool right = msg == WM_RBUTTONUP, dbl = msg == WM_LBUTTONDBLCLK;
        if (h && h->part == Part::Tray && h->index == kTrayOverflow && !dbl) {
            ShowTrayOverflow(pt, right);
            return 0;
        }
        if (h && h->part == Part::Tray && h->index >= 0 && h->index < static_cast<int>(m_icons.size())) {
            if (!dbl) SetActive(Part::Tray, h->index);  // Wi-Fi, Bluetooth... flyouts: lit while they show
            if (m_tray) m_tray->Click(m_icons[h->index], right, dbl, pt);
            return 0;
        }
        if (right || !h) {
            if (right && onContextMenu) onContextMenu(pt);
            return 0;
        }
        if (dbl) return 0;
        m_hlW.velocity -= 120.f;  // a little press pulse
        Kick();
        if (h->part != Part::Privacy && h->part != Part::Desktop) SetActive(h->part, h->index);
        switch (h->part) {
        case Part::Launcher:
            if (onLauncher) onLauncher();
            break;
        case Part::Network:
            if (onWifi) onWifi();
            else if (onControlCenter) onControlCenter();
            break;
        case Part::Volume:
        case Part::Battery:
            if (onControlCenter) onControlCenter();
            break;
        case Part::Clock:
            if (onNotifications) onNotifications();
            break;
        case Part::Weather:
            if (onWeather) onWeather();
            break;
        case Part::Desktop:
            if (onTaskView) onTaskView();
            break;
        case Part::Pulse:
            if (onPulse) {
                POINT at{static_cast<LONG>(std::lround((h->rc.left + h->rc.right) / 2 * s)),
                         static_cast<LONG>(std::lround(kHeight * s))};
                ClientToScreen(m_hwnd, &at);
                onPulse(at);
            }
            break;
        case Part::App: {
            POINT at{static_cast<LONG>(std::lround(h->rc.left * s)), 0};
            ClientToScreen(m_hwnd, &at);
            at.y += static_cast<LONG>(std::lround(kHeight * s));
            ShowAppMenu(at);
            break;
        }
        case Part::Privacy:
            ShellExecuteW(nullptr, L"open", m_camInUse && !m_micInUse ? L"ms-settings:privacy-webcam" : L"ms-settings:privacy-microphone",
                          nullptr, nullptr, SW_SHOWNORMAL);
            break;
        default:
            break;
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {  // scroll over the volume icon: 2% per notch
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(m_hwnd, &pt);
        const Hit* h = HitAt(pt.x / s, pt.y / s);
        if (h && h->part == Part::Volume && onScrollVolume)
            onScrollVolume(GET_WHEEL_DELTA_WPARAM(wp) / static_cast<float>(WHEEL_DELTA) * 0.02f);
        if (h && h->part == Part::Desktop && onSwitchDesktop) onSwitchDesktop(GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1);
        return 0;
    }
    case WM_MOUSEHWHEEL: {  // sideways scroll / two-finger swipe anywhere on the bar: next / previous desktop
        if (!m_settings.barDesktops || m_deskCount < 2 || !onSwitchDesktop) return 0;
        m_hwheel += GET_WHEEL_DELTA_WPARAM(wp);
        if (std::abs(m_hwheel) >= WHEEL_DELTA * 2) {
            onSwitchDesktop(m_hwheel > 0 ? 1 : -1);
            m_hwheel = 0;
        }
        return 0;
    }
    case kMsgNet:
        UpdateNetwork();
        return 0;
    case kMsgNetResult:
        ApplyNetwork(static_cast<int>(wp), static_cast<int>(lp));
        return 0;
    case WM_TIMER:
        if (wp == kTimerTrayPop) {
            KillTimer(m_hwnd, kTimerTrayPop);
            if (m_trayPop.IsShown() && !m_trayPop.IsHovered()) m_trayPop.Hide();
            if (onWake) onWake();
            return 0;
        }
        if (wp == kTimerClock) {
            UpdateClock();
            UpdateNetwork();
        } else if (wp == kTimerReveal) {
            PollReveal();
        } else if (wp == kTimerActive) {
            PollActive();
        }
        return 0;
    case kMsgAppBar:
        if (wp == ABN_FULLSCREENAPP) {
            // Only a hint: Explorer also reports the bare desktop as "full screen", which left
            // the pill hidden there. The app's own detection decides (SetFullscreen).
            if (onFullscreenHint) onFullscreenHint();
        } else if (wp == ABN_POSCHANGED) {
            Layout();
        }
        return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        m_lastWin = {};
        Layout();
        if (onDisplayChange) onDisplayChange();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        Kick();
        return 0;
    case WM_DESTROY:
        RegisterAppBar(false);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

// ------------------------------------------------------------ open-panel highlight (21.1)

void TopBar::SetActive(Part part, int index) {
    m_actPart = part;
    m_actIndex = index;
    m_actFg = GetForegroundWindow();
    m_actPopup = nullptr;
    m_actSince = GetTickCount();
    m_actA.target = 1.f;
    SetTimer(m_hwnd, kTimerActive, 120, nullptr);
    Kick();
}

// Our own panels report through panelOpen. A tray icon's flyout (Wi-Fi, Bluetooth, an app's
// menu) belongs to another process: it is lit while the window that came to the front after
// the click is still in front.
void TopBar::PollActive() {
    bool open = false;
    const DWORD age = GetTickCount() - m_actSince;
    if (m_actPart == Part::Tray) {
        const HWND fg = GetForegroundWindow();
        if (!m_actPopup && fg != m_actFg && fg != m_hwnd) m_actPopup = fg;  // the flyout appeared
        open = m_actPopup ? fg == m_actPopup : age < 1500;  // nothing came up: a plain toggle
    } else {
        open = age < 400 || (panelOpen && panelOpen());  // give the panel a moment to appear
    }
    if (!open) {
        KillTimer(m_hwnd, kTimerActive);
        m_actA.target = 0.f;
        Kick();
    }
}
