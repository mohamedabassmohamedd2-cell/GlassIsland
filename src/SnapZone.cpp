#include "Theme.h"
#include "SnapZone.h"
#include "Log.h"
#include <dwmapi.h>
#include <shellscalingapi.h>
#include <algorithm>
#include <cmath>

using Microsoft::WRL::ComPtr;

namespace {
SnapZone* g_snap = nullptr;
constexpr UINT_PTR kTimerPoll = 1;
constexpr int kTargets = 4;            // 0 left half, 1 maximize, 2 centre, 3 right half
constexpr float kTileW = 76.f, kTileH = 74.f, kGap = 8.f, kPadP = 10.f;
const wchar_t* const kLabels[kTargets] = {L"Left", L"Maximize", L"Centre", L"Right"};

bool Snappable(HWND w) {
    if (!w || !IsWindowVisible(w) || GetAncestor(w, GA_ROOT) != w) return false;
    const LONG_PTR st = GetWindowLongPtrW(w, GWL_STYLE), ex = GetWindowLongPtrW(w, GWL_EXSTYLE);
    if (!(st & WS_CAPTION) || !(st & WS_THICKFRAME) || (ex & WS_EX_TOOLWINDOW)) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(w, &pid);
    return pid != GetCurrentProcessId();
}
}  // namespace

bool SnapZone::Start(HINSTANCE instance) {
    if (m_hook) return true;
    m_instance = instance;
    g_snap = this;
    if (!m_d2d) {
        D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, m_d2d.GetAddressOf());
        DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(m_dw.GetAddressOf()));
    }
    if (!m_hwnd) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = &SnapZone::WndProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = L"GlassIsland.Snap";
        RegisterClassExW(&wc);
        m_hwnd = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TRANSPARENT,
                                 wc.lpszClassName, L"", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
        SetCaptureExcluded(m_excluded);
    }
    m_hook = SetWinEventHook(EVENT_SYSTEM_MOVESIZESTART, EVENT_SYSTEM_MOVESIZEEND, nullptr, &SnapZone::OnEvent, 0, 0,
                             WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    return m_hook != nullptr;
}

void SnapZone::Stop() {
    if (m_hook) UnhookWinEvent(m_hook);
    m_hook = nullptr;
    End();
}

void SnapZone::SetCaptureExcluded(bool excluded) {
    m_excluded = excluded;
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void CALLBACK SnapZone::OnEvent(HWINEVENTHOOK, DWORD ev, HWND hwnd, LONG obj, LONG, DWORD, DWORD) {
    if (!g_snap || obj != OBJID_WINDOW) return;
    if (ev == EVENT_SYSTEM_MOVESIZESTART) g_snap->Begin(hwnd);
    else if (ev == EVENT_SYSTEM_MOVESIZEEND && hwnd == g_snap->m_dragged) {
        const int target = g_snap->m_shown ? g_snap->m_hover : -1;
        g_snap->End();
        if (target >= 0) g_snap->Apply(target, hwnd);
    }
}

void SnapZone::Begin(HWND w) {
    if (!Snappable(w) || !(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return;  // mouse drags only
    m_dragged = w;
    m_hover = -1;
    SetTimer(m_hwnd, kTimerPoll, 30, nullptr);
}

void SnapZone::End() {
    if (m_hwnd) KillTimer(m_hwnd, kTimerPoll);
    m_dragged = nullptr;
    ShowPanel(false);
}

int SnapZone::TargetAt(POINT pt) const {
    if (!m_shown || !PtInRect(&m_panel, pt)) return -1;
    const float x = (pt.x - m_panel.left) / m_scale - kPadP;
    const int i = static_cast<int>(std::floor(x / (kTileW + kGap)));
    if (i < 0 || i >= kTargets || x - i * (kTileW + kGap) > kTileW) return -1;
    return i;
}

void SnapZone::Poll() {
    if (!m_dragged || !IsWindow(m_dragged)) {
        End();
        return;
    }
    if (!(GetAsyncKeyState(VK_LBUTTON) & 0x8000)) return;  // dropped: the move-end event decides
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy);
    const float s = dx / 96.f;
    const LONG cx = (mi.rcMonitor.left + mi.rcMonitor.right) / 2;
    // the notch zone: top strip around the centre
    const bool inZone = pt.y < mi.rcMonitor.top + static_cast<LONG>(48 * s) && std::abs(pt.x - cx) < static_cast<LONG>(220 * s);
    if (!m_shown && inZone) {
        m_mon = mon;
        m_scale = s;
        const int w = static_cast<int>(std::ceil((2 * kPadP + kTargets * kTileW + (kTargets - 1) * kGap) * s));
        const int h = static_cast<int>(std::ceil((2 * kPadP + kTileH) * s));
        const int top = mi.rcMonitor.top + static_cast<int>(52 * s);  // below the notch and Windows' own snap pill
        m_panel = {cx - w / 2, top, cx - w / 2 + w, top + h};
        m_hover = -1;
        ShowPanel(true);
    }
    if (!m_shown) return;
    RECT keep = m_panel;  // stays while the pointer is in the zone or on the panel
    InflateRect(&keep, static_cast<int>(24 * s), static_cast<int>(24 * s));
    keep.top = mi.rcMonitor.top;
    if (mon != m_mon || !PtInRect(&keep, pt)) {
        ShowPanel(false);
        return;
    }
    const int t = TargetAt(pt);
    if (t != m_hover) {
        m_hover = t;
        Paint();
    }
}

void SnapZone::ShowPanel(bool show) {
    if (show == m_shown || !m_hwnd) return;
    m_shown = show;
    if (show) {
        Paint();
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(m_hwnd, SW_HIDE);
        m_hover = -1;
    }
}

void SnapZone::Paint() {
    const int w = m_panel.right - m_panel.left, h = m_panel.bottom - m_panel.top;
    if (w <= 0 || h <= 0 || !m_d2d) return;
    const float s = m_scale;
    if (!m_fmt || m_fmtScale != s) {
        m_fmt.Reset();
        m_fmtScale = s;
        m_dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_FONT_STYLE_NORMAL,
                               DWRITE_FONT_STRETCH_NORMAL, 11.f * s, L"", &m_fmt);
        if (m_fmt) m_fmt->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    }
    HDC screen = GetDC(nullptr);
    HDC dc = CreateCompatibleDC(screen);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    void* bits = nullptr;
    HBITMAP bmp = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, nullptr, 0);
    HGDIOBJ old = SelectObject(dc, bmp);
    ComPtr<ID2D1DCRenderTarget> rt;
    const auto props = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_DEFAULT,
                                                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (SUCCEEDED(m_d2d->CreateDCRenderTarget(&props, &rt))) {
        RECT rc{0, 0, w, h};
        rt->BindDC(dc, &rc);
        rt->BeginDraw();
        rt->Clear(D2D1::ColorF(0, 0, 0, 0));
        rt->SetTransform(D2D1::Matrix3x2F::Scale(s, s));
        const float W = w / s, H = h / s;
        ComPtr<ID2D1SolidColorBrush> b;
        rt->CreateSolidColorBrush(D2D1::ColorF(0.07f, 0.07f, 0.08f, 0.92f), &b);
        rt->FillRoundedRectangle(Theme::Round({{0.5f, 0.5f, W - 0.5f, H - 0.5f}, 18.f, 18.f}), b.Get());
        b->SetColor(D2D1::ColorF(1, 1, 1, 0.14f));
        rt->DrawRoundedRectangle(Theme::Round({{0.5f, 0.5f, W - 0.5f, H - 0.5f}, 18.f, 18.f}), b.Get(), 1.f);
        for (int i = 0; i < kTargets; ++i) {
            const float x = kPadP + i * (kTileW + kGap), y = kPadP;
            const bool hot = i == m_hover;
            b->SetColor(hot ? D2D1::ColorF(0.04f, 0.52f, 1.f, 0.9f) : D2D1::ColorF(1, 1, 1, 0.08f));
            rt->FillRoundedRectangle(Theme::Round({{x, y, x + kTileW, y + kTileH}, 12.f, 12.f}), b.Get());
            // a little screen with the region the window would take
            const D2D1_RECT_F scr{x + 14.f, y + 10.f, x + kTileW - 14.f, y + 46.f};
            b->SetColor(D2D1::ColorF(1, 1, 1, hot ? 0.9f : 0.55f));
            rt->DrawRoundedRectangle(Theme::Round({scr, 4.f, 4.f}), b.Get(), 1.2f);
            D2D1_RECT_F fill = scr;
            const float sw = scr.right - scr.left, sh = scr.bottom - scr.top;
            if (i == 0) fill.right = scr.left + sw / 2;
            else if (i == 3) fill.left = scr.left + sw / 2;
            else if (i == 2) fill = {scr.left + sw * 0.2f, scr.top + sh * 0.15f, scr.right - sw * 0.2f, scr.bottom - sh * 0.15f};
            fill = {fill.left + 2.5f, fill.top + 2.5f, fill.right - 2.5f, fill.bottom - 2.5f};
            b->SetColor(D2D1::ColorF(1, 1, 1, hot ? 0.95f : 0.4f));
            rt->FillRoundedRectangle(Theme::Round({fill, 2.f, 2.f}), b.Get());
            b->SetColor(D2D1::ColorF(1, 1, 1, hot ? 1.f : 0.75f));
            if (m_fmt)
                rt->DrawText(kLabels[i], static_cast<UINT32>(wcslen(kLabels[i])), m_fmt.Get(), {x, y + 50.f, x + kTileW, y + kTileH},
                             b.Get());
        }
        rt->EndDraw();
    }
    POINT src{0, 0}, dst{m_panel.left, m_panel.top};
    SIZE sz{w, h};
    BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
    UpdateLayeredWindow(m_hwnd, screen, &dst, &sz, dc, &src, 0, &bf, ULW_ALPHA);
    SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    SelectObject(dc, old);
    DeleteObject(bmp);
    DeleteDC(dc);
    ReleaseDC(nullptr, screen);
}

void SnapZone::Apply(int target, HWND w) {
    if (!Snappable(w)) return;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(m_mon ? m_mon : MonitorFromWindow(w, MONITOR_DEFAULTTONEAREST), &mi);
    if (target == 1) {
        ShowWindow(w, SW_MAXIMIZE);
        return;
    }
    if (IsZoomed(w)) ShowWindow(w, SW_RESTORE);
    const RECT wa = mi.rcWork;
    const int W = wa.right - wa.left, H = wa.bottom - wa.top;
    RECT r = wa;
    if (target == 0) r.right = wa.left + W / 2;
    else if (target == 3) r.left = wa.left + W / 2;
    else r = {wa.left + W / 5, wa.top + H / 8, wa.right - W / 5, wa.bottom - H / 8};
    // the visible frame should land on r: add the invisible resize borders back
    RECT outer{}, frame{};
    GetWindowRect(w, &outer);
    if (SUCCEEDED(DwmGetWindowAttribute(w, DWMWA_EXTENDED_FRAME_BOUNDS, &frame, sizeof(frame)))) {
        r.left -= frame.left - outer.left;
        r.top -= frame.top - outer.top;
        r.right += outer.right - frame.right;
        r.bottom += outer.bottom - frame.bottom;
    }
    SetWindowPos(w, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
    Log(L"Snap: %s", kLabels[target]);
}

LRESULT CALLBACK SnapZone::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_TIMER && wp == kTimerPoll && g_snap) {
        g_snap->Poll();
        return 0;
    }
    if (msg == WM_MOUSEACTIVATE) return MA_NOACTIVATE;
    return DefWindowProcW(h, msg, wp, lp);
}
