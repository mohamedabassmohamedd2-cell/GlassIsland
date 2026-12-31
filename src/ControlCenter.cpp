#include "FrameClock.h"
#include "ControlCenter.h"
#include <shellscalingapi.h>
#include "L10n.h"
#include "Theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include "Log.h"

namespace {
constexpr wchar_t kClass[] = L"GlassIsland.ControlCenter";
constexpr UINT kMsgSys = WM_APP + 60, kMsgQuick = WM_APP + 61;
constexpr UINT_PTR kTimerShot = 1, kTimerConnecting = 2, kTimerCast = 3, kTimerProject = 4, kTimerMixer = 5, kTimerScan = 6;
constexpr UINT_PTR kTimerHide = 7;

constexpr float kW = 340.f, kM = 36.f, kR = 26.f, kPad = 12.f, kGap = 10.f;
constexpr float kColW = (kW - 2 * kPad - kGap) / 2;
constexpr float kRadioGap = 14.f;  // between the Wi-Fi and Bluetooth cards
constexpr float kModR = 18.f;

constexpr wchar_t kGWifi = 0xE701, kGBt = 0xE702, kGHotspot = 0xE88A, kGPlane = 0xE709, kGMoon = 0xE708,
                  kGCamera = 0xE722, kGSun = 0xE706, kGMute = 0xE74F, kGVol1 = 0xE993, kGVol2 = 0xE994, kGVol3 = 0xE995,
                  kGChevron = 0xE76C, kGPrev = 0xE892, kGPlay = 0xE768, kGPause = 0xE769, kGNext = 0xE893,
                  kGMusic = 0xE8D6, kGGear = 0xE713, kGBack = 0xE72B, kGSpeaker = 0xE7F5, kGCheck = 0xE73E,
                  kGBattery = 0xE83F, kGCharging = 0xE83E, kGWifi1 = 0xE872, kGWifi2 = 0xE873, kGWifi3 = 0xE874,
                  kGLock = 0xE72E, kGHeadphones = 0xE7F6, kGLocation = 0xE81D, kGLeaf = 0xE8BE, kGSliders = 0xE9E9,
                  kGBolt = 0xE945, kGMic = 0xE720, kGMicOff = 0xF781, kGCast = 0xEC15, kGProject = 0xEBC6;

#define kBlue Theme::Accent()  // follows the wallpaper accent
D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light
D2D1_COLOR_F WithAlpha(D2D1_COLOR_F c, float a) { return {c.r, c.g, c.b, c.a * a}; }
float Cx(const D2D1_RECT_F& r) { return (r.left + r.right) / 2; }
float Cy(const D2D1_RECT_F& r) { return (r.top + r.bottom) / 2; }
float Lerp(float a, float b, float t) { return a + (b - a) * t; }
D2D1_RECT_F LerpRc(const D2D1_RECT_F& a, const D2D1_RECT_F& b, float t) {
    return {Lerp(a.left, b.left, t), Lerp(a.top, b.top, t), Lerp(a.right, b.right, t), Lerp(a.bottom, b.bottom, t)};
}
bool Empty(const D2D1_RECT_F& r) { return r.right <= r.left || r.bottom <= r.top; }

void Run(const wchar_t* target) { ShellExecuteW(nullptr, L"open", target, nullptr, nullptr, SW_SHOWNORMAL); }

void WinChord(WORD key) {  // Win+key for Windows' own flyouts (our Win hook ignores injected keys)
    INPUT in[4]{};
    const WORD keys[4] = {VK_LWIN, key, key, VK_LWIN};
    for (int i = 0; i < 4; ++i) {
        in[i].type = INPUT_KEYBOARD;
        in[i].ki.wVk = keys[i];
        if (i >= 2) in[i].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    SendInput(4, in, sizeof(INPUT));
}

const wchar_t* PowerName(int m) { return m == 0 ? L"Efficiency" : m == 2 ? L"Performance" : m == 1 ? L"Balanced" : L"Power mode"; }
}  // namespace

ControlCenter::~ControlCenter() {
    m_sys.Stop();
    if (m_hwnd) DestroyWindow(m_hwnd);
}

bool ControlCenter::Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop) {
    m_settings = settings;
    m_backdrop = backdrop;
    QueryPerformanceFrequency(&m_freq);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wic));

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &ControlCenter::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass, L"GlassIsland Control Center",
                             WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
    if (!m_hwnd) return false;
    if (!m_renderer.Init(gpu, m_hwnd, 1, 1)) return false;
    m_renderer.SetNonBlocking(true);

    IDWriteFactory* dw = m_renderer.DWrite();
    auto fmt = [dw](const wchar_t* family, float size, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align,
                    ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                        L"en-us", &out)))
            return;
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetTextAlignment(align);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> sign;
        dw->CreateEllipsisTrimmingSign(out.Get(), &sign);
        out->SetTrimming(&t, sign.Get());
    };
    const auto L = DWRITE_TEXT_ALIGNMENT_LEADING, C = DWRITE_TEXT_ALIGNMENT_CENTER, R = DWRITE_TEXT_ALIGNMENT_TRAILING;
    fmt(L"Segoe UI Variable Display", 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, m_fmtTitle);
    fmt(L"Segoe UI Variable Text", 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, m_fmtText);
    fmt(L"Segoe UI Variable Text", 11.f, DWRITE_FONT_WEIGHT_NORMAL, L, m_fmtSub);
    fmt(L"Segoe UI Variable Text", 10.5f, DWRITE_FONT_WEIGHT_NORMAL, C, m_fmtTile);
    fmt(L"Segoe UI Variable Text", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, R, m_fmtSmall);
    fmt(L"Segoe Fluent Icons", 15.f, DWRITE_FONT_WEIGHT_NORMAL, C, m_fmtGlyph);
    fmt(L"Segoe Fluent Icons", 20.f, DWRITE_FONT_WEIGHT_NORMAL, C, m_fmtGlyphBig);

    auto crit = [](Spring& sp, float k, float ratio, float eps) { sp.Configure(k, 2.f * std::sqrt(k) * ratio, eps); };
    crit(m_open, 484.f, 0.86f, 0.002f);
    crit(m_expand, 420.f, 0.86f, 0.002f);
    crit(m_volFill, 900.f, 1.f, 0.001f);
    crit(m_brightFill, 900.f, 1.f, 0.001f);
    crit(m_press, 1400.f, 0.38f, 0.003f);  // "haptic": squash on press, a lively rebound past full size
    crit(m_hvA, 500.f, 1.f, 0.003f);
    for (Spring* sp : {&m_hvL, &m_hvT, &m_hvR, &m_hvB}) crit(*sp, 600.f, 0.85f, 0.1f);
    m_dark = SysControls::DarkMode();
    Layout();
    return true;
}

void ControlCenter::ApplySettings(const Settings& settings) {
    m_settings = settings;
    Kick();
}

void ControlCenter::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void ControlCenter::OnBackdropUpdated() {
    if (IsShown()) Kick();
}

void ControlCenter::Kick() {
    if (!m_hwnd || m_animating || !IsWindowVisible(m_hwnd)) return;
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

void ControlCenter::LayoutModules() {
    float y = kPad;
    m_rcConn = {kPad, y, kW - kPad, y + 56.f};  // Wi-Fi and Bluetooth: two separate cards
    y += 56.f + kGap;
    // as on a phone: a block of switches on the left, two tall sliders on the right
    const float th = 66.f, column = 62.f, tilesRight = kW - kPad - 2.f * column - 2.f * 8.f;
    const float tw = (tilesRight - kPad - 8.f) / 2.f;
    D2D1_RECT_F* grid[6] = {&m_rcHot, &m_rcPlane, &m_rcDark, &m_rcFocus, &m_rcNight, &m_rcMic};
    for (int i = 0; i < 6; ++i) {
        const float x = kPad + (i % 2) * (tw + 8.f), ty = y + (i / 2) * (th + 8.f);
        *grid[i] = {x, ty, x + tw, ty + th};
    }
    const float tall = 3.f * th + 2.f * 8.f;
    if (m_haveBright) {
        m_rcDisplay = {tilesRight + 8.f, y, tilesRight + 8.f + column, y + tall};
        m_rcSound = {kW - kPad - column, y, kW - kPad, y + tall};
    } else {
        m_rcDisplay = {};
        m_rcSound = {tilesRight + 8.f, y, kW - kPad, y + tall};
    }
    y += tall + 8.f;
    const float three = (kW - 2.f * kPad - 2.f * 8.f) / 3.f;
    D2D1_RECT_F* row[3] = {&m_rcPower, &m_rcCast, &m_rcProject};
    for (int i = 0; i < 3; ++i) *row[i] = {kPad + i * (three + 8.f), y, kPad + i * (three + 8.f) + three, y + 62.f};
    y += 62.f + kGap;
    m_rcMedia = {kPad, y, kW - kPad, y + 64.f};
    y += 64.f + 6.f;
    m_rcFoot = {kPad, y, kW - kPad, y + 34.f};
    m_rcShot = {m_rcFoot.right - 142.f, m_rcFoot.top, m_rcFoot.right - 108.f, m_rcFoot.bottom};  // a footer button now
    m_h = y + 34.f + 8.f;
    m_maxH = std::max(m_maxH, m_h);
}

HMONITOR ControlCenter::PanelMonitor() const {
    MONITORINFO probe{sizeof(probe)};
    if (m_mon && GetMonitorInfoW(m_mon, &probe)) return m_mon;  // still attached
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

void ControlCenter::Layout() {
    LayoutModules();
    const HMONITOR mon = PanelMonitor();
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = GetDpiForWindow(m_hwnd);
    m_dpi = static_cast<float>(dx);
    const float s = m_dpi / 96.f;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    // Open below the top bar even when it reserves no strip ("hide when maximized"), so the
    // icon that opened the panel, and its "open" highlight, stay in view (Mac menu-bar style).
    if (m_settings.replaceTaskbar)
        mi.rcWork.top = std::max(mi.rcWork.top, mi.rcMonitor.top + static_cast<LONG>(std::ceil(32.f * s)));
    const int w = static_cast<int>(std::ceil((kW + 2 * kM) * s)), h = static_cast<int>(std::ceil((m_maxH + 2 * kM) * s));
    const int x = mi.rcWork.right - w + static_cast<int>(std::lround((kM - 8.f) * s));  // panel 8 DIP from the edge
    // Windows' own taskbar along the bottom (no top bar): open above it, like Windows' quick settings.
    // Asked from the shell, not the work area: an auto-hiding taskbar reserves no space.
    m_bottom = false;
    LONG above = mi.rcWork.bottom;
    if (!m_settings.replaceTaskbar) {
        APPBARDATA abd{sizeof(abd)};
        RECT overlap{};
        if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd) && abd.uEdge == ABE_BOTTOM &&
            IntersectRect(&overlap, &abd.rc, &mi.rcMonitor)) {
            m_bottom = true;
            above = std::min(mi.rcWork.bottom, abd.rc.top);
        }
    } else if (BarAtBottom(m_settings)) {  // GlassIsland's own split taskbar: rise above the dock row
        m_bottom = true;
        above = std::min(mi.rcWork.bottom, mi.rcMonitor.bottom - static_cast<LONG>(std::lround(BottomRowDip(m_settings) * s)));
    }
    const int y = m_bottom ? above - h + static_cast<int>(std::lround((kM - 8.f) * s))
                           : mi.rcWork.top + static_cast<int>(std::lround((8.f - kM) * s));
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    m_renderer.Resize(static_cast<UINT>(w), static_cast<UINT>(h));
    RECT wr;
    GetWindowRect(m_hwnd, &wr);
    if (m_bdTarget < 0) {
        m_bdTarget = m_backdrop->AddTarget(wr);
        m_backdrop->SetActive(m_bdTarget, IsWindowVisible(m_hwnd) != FALSE);
    } else {
        m_backdrop->SetRegion(m_bdTarget, wr);
    }
}

void ControlCenter::ForceForeground() {
    HWND fg = GetForegroundWindow();
    const DWORD me = GetCurrentThreadId(), other = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const bool attached = other && other != me && AttachThreadInput(me, other, TRUE);
    SetForegroundWindow(m_hwnd);
    BringWindowToTop(m_hwnd);
    SetFocus(m_hwnd);
    if (attached) AttachThreadInput(me, other, FALSE);
}

void ControlCenter::Toggle() {
    if (IsOpen()) Close();
    else if (GetTickCount64() - m_closedAt > 350) Open();  // that click already closed it (focus left)
}

void ControlCenter::ToggleWifi() {
    if (IsOpen()) return Close();
    if (GetTickCount64() - m_closedAt <= 350) return;  // the same click closed it
    Open();
    if (m_sys.Wifi() == SysControls::kOn) Expand(true, Page::Wifi);
}

void ControlCenter::Warm() {
    if (!m_hwnd || IsWindowVisible(m_hwnd)) return;
    m_dark = SysControls::DarkMode();
    m_sys.Start(m_hwnd, kMsgSys);  // radios answer in the background now, not on the first open
    m_sys.RefreshStatus();
    PullQuick();
    m_open.SetImmediate(0.f);
    m_expand.SetImmediate(0.f);
    Layout();
    Render();
}

void ControlCenter::PullQuick() {
    m_outputs = SysControls::Outputs(m_defaultOutput);
    m_power = SysControls::PowerMode();
    m_night = SysControls::NightLight();
    m_mic = SysControls::MicMuted();
}

void ControlCenter::Open() {
    if (!m_hwnd) return;
    m_sys.Start(m_hwnd, kMsgSys);  // first open: radios come up in the background
    m_sys.RefreshStatus();          // hotspot, airplane mode, current network
    // start the Wi-Fi scan now, not when the Wi-Fi page opens: Windows takes 2-4 s to find
    // networks, so the list is usually complete by the time the arrow is clicked
    if (m_sys.Wifi() == SysControls::kOn) StartWifiScan();
    m_dark = SysControls::DarkMode();
    m_focus = focusState ? focusState() : false;
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    if (wasShown || m_outputs.empty()) PullQuick();
    else PostMessageW(m_hwnd, kMsgQuick, 0, 0);  // audio devices, mic, power: read after the first frame is up
    if (!wasShown) {
        POINT cur;
        m_mon = GetCursorPos(&cur) ? MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY) : nullptr;
        m_open.SetImmediate(0.f);
        m_expand.SetImmediate(0.f);
        m_volFill.SetImmediate(m_muted ? 0.f : m_volume);
        m_brightFill.SetImmediate(m_bright / 100.f);
        Layout();
        m_backdrop->SetActive(m_bdTarget, true);
        if (onWake) onWake();
    }
    // drawn once fully open, then the compositor runs the entrance
    KillTimer(m_hwnd, kTimerHide);
    m_closingOut = false;
    const bool rising = m_open.target != 1.f;
    m_open.SetImmediate(1.f);
    ShowWindow(m_hwnd, SW_SHOW);
    ForceForeground();
    if (rising) {
        Tick();
        m_renderer.Animate(true, 0.f, (m_bottom ? 14.f : -14.f) * m_dpi / 96.f, 0.38f / std::max(0.25f, m_settings.animationSpeed), 0.82f,
                           (kM + kW - 30.f) * m_dpi / 96.f, (m_bottom ? PanelTop() + m_h : PanelTop()) * m_dpi / 96.f);
    }
    Kick();
}

void ControlCenter::Close() {
    if (!m_hwnd || m_open.target == 0.f) return;
    m_open.SetImmediate(0.f);
    if (IsWindowVisible(m_hwnd)) {
        m_closingOut = true;
        const float seconds = 0.12f / std::max(0.25f, m_settings.animationSpeed);
        m_renderer.Animate(false, 0.f, (m_bottom ? 14.f : -14.f) * m_dpi / 96.f, seconds, 0.92f, (kM + kW - 30.f) * m_dpi / 96.f,
                           (m_bottom ? PanelTop() + m_h : PanelTop()) * m_dpi / 96.f);
        SetTimer(m_hwnd, kTimerHide, static_cast<UINT>(seconds * 1000.f) + 10, nullptr);
    }
    m_closedAt = GetTickCount64();
    UpdateHover(nullptr);
    if (m_drag != Part::None) ReleaseCapture();
    m_drag = Part::None;
    KillTimer(m_hwnd, kTimerMixer);
    Kick();
}

// ---------------------------------------------------------------- state in

void ControlCenter::SetVolume(float level, bool muted) {
    m_volume = level;
    m_muted = muted;
    if (m_drag != Part::Volume) m_volFill.target = muted ? 0.f : level;  // never fight the finger
    Kick();
}

void ControlCenter::SetBrightness(bool available, int percent) {
    const bool relayout = available != m_haveBright;
    m_haveBright = available;
    if (m_drag != Part::Bright) {
        m_bright = percent;
        m_brightFill.target = percent / 100.f;
    }
    if (relayout && !IsShown()) LayoutModules();
    Kick();
}

void ControlCenter::SetBattery(bool present, int percent, bool onAc) {
    m_hasBattery = present;
    m_battery = percent;
    m_onAc = onAc;
    Kick();
}

void ControlCenter::SetMedia(const MediaInfo& info) {
    if (info.thumbId != m_artId) {
        m_artId = info.thumbId;
        m_artWic.Reset();
        m_art.Reset();
        if (info.thumb && !info.thumb->empty()) DecodeArt(*info.thumb);
    }
    m_media = info;
    Kick();
}

void ControlCenter::DecodeArt(const std::vector<uint8_t>& bytes) {
    if (!m_wic) return;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapClipper> clipper;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> conv;
    UINT w = 0, h = 0;
    if (FAILED(m_wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
        FAILED(m_wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h)
        return;
    const UINT side = std::min(w, h), out = std::min(side, 128u);
    const WICRect crop{static_cast<INT>((w - side) / 2), static_cast<INT>((h - side) / 2), static_cast<INT>(side),
                       static_cast<INT>(side)};
    ComPtr<IWICBitmap> bmp;
    if (SUCCEEDED(m_wic->CreateBitmapClipper(&clipper)) && SUCCEEDED(clipper->Initialize(frame.Get(), &crop)) &&
        SUCCEEDED(m_wic->CreateBitmapScaler(&scaler)) &&
        SUCCEEDED(scaler->Initialize(clipper.Get(), out, out, WICBitmapInterpolationModeHighQualityCubic)) &&
        SUCCEEDED(m_wic->CreateFormatConverter(&conv)) &&
        SUCCEEDED(conv->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeMedianCut)) &&
        SUCCEEDED(m_wic->CreateBitmapFromSource(conv.Get(), WICBitmapCacheOnLoad, &bmp)))
        m_artWic = bmp;
}

// ---------------------------------------------------------------- actions

void ControlCenter::SetSlider(Part part, float x, float y) {
    if (part == Part::AppVol) {
        if (m_dragApp < 0 || m_dragApp >= static_cast<int>(m_apps.size())) return;
        const float v = std::clamp((x - m_dragRect.left) / std::max(1.f, m_dragRect.right - m_dragRect.left), 0.f, 1.f);
        AudioMixer::SetVolume(m_apps[m_dragApp], v);
        Kick();
        return;
    }
    const D2D1_RECT_F& m = part == Part::Volume ? m_rcSound : m_rcDisplay;
    const float v = std::clamp((m.bottom - y) / std::max(1.f, m.bottom - m.top), 0.f, 1.f);
    if (part == Part::Volume) {
        m_volFill.target = v;
        if (onVolume) onVolume(v);
    } else {
        m_brightFill.target = v;
        m_bright = static_cast<int>(std::lround(v * 100.f));
        m_sys.SetBrightness(m_bright);
    }
    Kick();
}

void ControlCenter::Expand(bool open, Page page) {
    m_expand.target = open ? 1.f : 0.f;
    if (!open) KillTimer(m_hwnd, kTimerMixer);
    UpdateHover(nullptr);  // the controls under the pointer change with the page
    if (open) {
        m_page = page;
        if (page == Page::Sound) {
            m_outputs = SysControls::Outputs(m_defaultOutput);
            m_apps = m_mixer.List();
            m_mixerTicks = 0;
            SetTimer(m_hwnd, kTimerMixer, 50, nullptr);  // live peak meters while the page is open
        }
        if (page == Page::Wifi && GetTickCount64() >= m_scanUntil) StartWifiScan();
        if (page == Page::Bluetooth) m_sys.RefreshBluetooth();
    }
    Kick();
}

void ControlCenter::StartWifiScan() {
    m_sys.ScanWifi();
    m_scanUntil = GetTickCount64() + 3500;
    SetTimer(m_hwnd, kTimerScan, 3600, nullptr);  // the "Searching…" row goes away
}

void ControlCenter::PullSys() {
    m_nets = m_sys.WifiNetworks();
    m_ssid = m_sys.WifiSsid();
    m_bts = m_sys.BtDevices();
    if (!m_connecting.empty() && m_ssid == m_connecting) {
        m_connecting.clear();
        KillTimer(m_hwnd, kTimerConnecting);
    }
}

const wchar_t* ControlCenter::PageTitle() const {
    return m_page == Page::Wifi ? L"Wi-Fi" : m_page == Page::Bluetooth ? L"Bluetooth" : L"Sound output";
}

const wchar_t* ControlCenter::PageSettings() const {
    return m_page == Page::Wifi        ? L"ms-settings:network-wifi"
           : m_page == Page::Bluetooth ? L"ms-settings:bluetooth"
                                       : L"ms-settings:sound";
}

std::vector<ControlCenter::PageRow> ControlCenter::PageRows() const {
    std::vector<PageRow> rows;
    if (m_page == Page::Sound) {
        for (const AudioOutput& o : m_outputs) {
            PageRow r;
            r.glyph = kGSpeaker;
            r.title = o.name;
            r.active = o.id == m_defaultOutput;
            r.trailing = r.active ? kGCheck : 0;
            rows.push_back(std::move(r));
        }
    } else if (m_page == Page::Wifi) {
        if (m_sys.Wifi() != SysControls::kOn) return rows;
        if (m_sys.WifiAccessState() == SysControls::kWifiDenied) {
            PageRow r;
            r.glyph = kGLocation;
            r.title = L"Allow location access";
            r.sub = L"Windows needs it to show network names";
            r.action = 1;
            rows.push_back(std::move(r));
        }
        for (const WifiNetwork& n : m_nets) {
            PageRow r;
            r.glyph = n.signal >= 75 ? kGWifi : n.signal >= 50 ? kGWifi3 : n.signal >= 25 ? kGWifi2 : kGWifi1;
            r.title = n.ssid;
            r.sub = n.connected                 ? L"Connected"
                    : n.ssid == m_connecting    ? L"Connecting…"
                    : !n.profile.empty()        ? L"Saved"
                    : n.secure                  ? L"Secured"
                                                : L"Open";
            r.active = n.connected;
            r.trailing = n.secure ? kGLock : 0;
            rows.push_back(std::move(r));
        }
        if (GetTickCount64() < m_scanUntil) {
            PageRow r;
            r.glyph = 0xE72C;  // refresh
            r.title = L"Searching for networks…";
            r.action = 2;  // not clickable
            rows.push_back(std::move(r));
        }
    } else {
        for (const BtDevice& d : m_bts) {
            PageRow r;
            r.glyph = d.audio ? kGHeadphones : kGBt;
            r.title = d.name;
            r.sub = d.connected ? L"Connected" : L"Not connected";
            r.active = d.connected;
            rows.push_back(std::move(r));
        }
    }
    return rows;
}

void ControlCenter::Activate(Part part, int index) {
    auto toggleRadio = [this](int state, bool wifi, const wchar_t* page) {
        if (state == SysControls::kOn || state == SysControls::kOff) {
            const bool on = state != SysControls::kOn;
            if (wifi) m_sys.SetWifi(on);
            else m_sys.SetBluetooth(on);
            if (on && wifi && m_expand.target > 0.5f) m_sys.ScanWifi();
        } else {
            Run(page);
            Close();
        }
    };
    switch (part) {
    case Part::Wifi:
        toggleRadio(m_sys.Wifi(), true, L"ms-settings:network-wifi");
        break;
    case Part::Bluetooth:
        toggleRadio(m_sys.Bluetooth(), false, L"ms-settings:bluetooth");
        break;
    case Part::WifiMore:
        Expand(true, Page::Wifi);
        break;
    case Part::BtMore:
        Expand(true, Page::Bluetooth);
        break;
    case Part::PageToggle:
        if (m_page == Page::Wifi) toggleRadio(m_sys.Wifi(), true, L"ms-settings:network-wifi");
        else if (m_page == Page::Bluetooth) toggleRadio(m_sys.Bluetooth(), false, L"ms-settings:bluetooth");
        break;
    case Part::Hotspot:
        if (m_sys.HotspotBusy()) break;
        if (m_sys.Hotspot() == SysControls::kNone) {
            Run(L"ms-settings:network-mobilehotspot");
            Close();
        } else {
            m_sys.SetHotspot(m_sys.Hotspot() != SysControls::kOn);
        }
        break;
    case Part::Airplane:
        if (m_sys.Airplane() == SysControls::kNone) {
            Run(L"ms-settings:network-airplanemode");
            Close();
        } else {
            m_sys.SetAirplane(m_sys.Airplane() != SysControls::kOn);
        }
        break;
    case Part::Focus:
        m_focus = !m_focus;
        if (onFocus) onFocus(m_focus);
        break;
    case Part::Dark:
        m_dark = !m_dark;
        m_sys.SetDarkMode(m_dark);
        break;
    case Part::Shot:
        Close();
        SetTimer(m_hwnd, kTimerShot, 380, nullptr);  // let the panel get out of the picture first
        break;
    case Part::Night:
        if (m_night < 0) {
            Run(L"ms-settings:nightlight");
            Close();
        } else if (SysControls::SetNightLight(m_night == 0)) {
            m_night = SysControls::NightLight();
        }
        break;
    case Part::Power:
        if (m_power < 0) {
            Run(L"ms-settings:powersleep");
            Close();
        } else if (SysControls::SetPowerMode((m_power + 1) % 3)) {  // efficiency -> balanced -> performance
            m_power = SysControls::PowerMode();
            SysControls::SetAsusMode(m_power);  // on ASUS laptops the fans and power limits follow
        }
        break;
    case Part::Mic:
        if (m_mic < 0) {
            Run(L"ms-settings:sound");
            Close();
        } else if (SysControls::SetMicMuted(m_mic == 0)) {
            m_mic = SysControls::MicMuted();
        }
        break;
    case Part::Cast:
    case Part::Project:
        Close();
        SetTimer(m_hwnd, part == Part::Cast ? kTimerCast : kTimerProject, 200, nullptr);
        break;
    case Part::SoundMore:
        Expand(true, Page::Sound);
        break;
    case Part::Back:
        Expand(false);
        break;
    case Part::AppMute:
        if (index >= 0 && index < static_cast<int>(m_apps.size())) AudioMixer::SetMute(m_apps[index], !m_apps[index].muted);
        Kick();
        break;
    case Part::Link:
        Run(PageSettings());
        Close();
        break;
    case Part::Device: {
        const std::vector<PageRow> rows = PageRows();
        if (index < 0 || index >= static_cast<int>(rows.size())) break;
        if (rows[index].action == 2) break;
        if (rows[index].action == 1) {
            Run(L"ms-settings:privacy-location");
            Close();
            break;
        }
        if (m_page == Page::Sound) {
            if (index < static_cast<int>(m_outputs.size()) && SysControls::SetDefaultOutput(m_outputs[index].id))
                m_defaultOutput = m_outputs[index].id;
        } else if (m_page == Page::Wifi) {
            const int ni = index - (m_sys.WifiAccessState() == SysControls::kWifiDenied ? 1 : 0);
            if (ni < 0 || ni >= static_cast<int>(m_nets.size())) break;
            const WifiNetwork& n = m_nets[ni];
            if (n.connected) {
                m_sys.DisconnectWifi();
            } else if (!n.profile.empty() || !n.secure) {
                m_connecting = n.ssid;
                m_sys.ConnectWifi(n.ssid);
                SetTimer(m_hwnd, kTimerConnecting, 15000, nullptr);  // give up the "Connecting…" label
            } else {  // new secured network: Windows' own list asks for the password
                Run(L"ms-availablenetworks:");
                Close();
            }
        } else {
            Run(L"ms-settings:bluetooth");  // connecting a paired device has no public API
            Close();
        }
        break;
    }
    case Part::Prev:
        if (onMedia) onMedia(0);
        break;
    case Part::Play:
        if (onMedia) onMedia(1);
        break;
    case Part::Next:
        if (onMedia) onMedia(2);
        break;
    case Part::Gear:
        Run(L"ms-settings:");
        Close();
        break;
    case Part::TextGrab:
    case Part::ColorPick:
        Close();
        if (onTool) onTool(part == Part::TextGrab ? 0 : 1);
        break;
    default:
        break;
    }
    Kick();
}

// ---------------------------------------------------------------- frame

void ControlCenter::FinishClose() {
    KillTimer(m_hwnd, kTimerHide);
    m_closingOut = false;
    m_open.Snap();
    m_animating = false;
    ShowWindow(m_hwnd, SW_HIDE);
    m_backdrop->SetActive(m_bdTarget, false);
    m_art.Reset();
    if (onIdle) onIdle();
}

void ControlCenter::Tick() {
    if (!m_hwnd) {
        m_animating = false;
        return;
    }
    if (m_closingOut) {
        m_animating = false;
        return;
    }
    LARGE_INTEGER now;
    now = FrameClock::Time();
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f) * m_settings.animationSpeed;
    if (m_pressPart != Part::None && m_downPart == Part::None) m_press.target = 0.f;
    bool settled = true;
    for (Spring* sp : {&m_open, &m_expand, &m_volFill, &m_brightFill, &m_press, &m_hvA, &m_hvL, &m_hvT, &m_hvR, &m_hvB}) {
        sp->Step(dt);
        settled = settled && sp->Settled();
    }
    for (auto& [part, sp] : m_onSp) {
        sp.Step(dt);
        settled = settled && sp.Settled();
    }
    if (m_open.target == 0.f && m_open.value < 0.02f) {
        FinishClose();
        return;
    }
    if (settled) {
        for (Spring* sp : {&m_open, &m_expand, &m_volFill, &m_brightFill, &m_press, &m_hvA, &m_hvL, &m_hvT, &m_hvR, &m_hvB}) sp->Snap();
        for (auto& [part, sp] : m_onSp) sp.Snap();
        if (m_downPart == Part::None) m_pressPart = Part::None;
    }
    Render();
    m_animating = !settled || m_renderer.Dropped();
}

float ControlCenter::PressScale(Part part) const {
    return part == m_pressPart ? 1.f - 0.06f * std::clamp(m_press.value, -0.6f, 1.f) : 1.f;
}

void ControlCenter::Module(const D2D1_RECT_F& rc, float alpha) {
    m_solid->SetColor(White(0.075f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, kModR, kModR}), m_solid.Get());
    m_solid->SetColor(White(0.07f * alpha));
    m_ctx->DrawRoundedRectangle(Theme::Round({rc, kModR, kModR}), m_solid.Get(), 0.8f);
}

void ControlCenter::Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, float alpha) {
    if (s.empty() || !f) return;
    m_solid->SetColor(White(alpha));
    L10n::DrawText(m_ctx, s.c_str(), static_cast<UINT32>(s.size()), f, rc, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void ControlCenter::Glyph(wchar_t g, IDWriteTextFormat* f, const D2D1_RECT_F& rc, D2D1_COLOR_F color) {
    m_solid->SetColor(color);
    L10n::DrawText(m_ctx, &g, 1, f, rc, m_solid.Get());
}

float ControlCenter::OnAnim(Part part, bool on) {
    auto [it, fresh] = m_onSp.try_emplace(static_cast<int>(part));
    Spring& sp = it->second;
    if (fresh) {
        sp.Configure(784.f, 2.f * 0.92f * 28.f, 0.002f);  // a quick, calm settle: no overshoot to speak of
        sp.SetImmediate(on ? 1.f : 0.f);
    }
    const float target = on ? 1.f : 0.f;
    if (sp.target != target) {
        sp.target = target;
        if (m_open.value < 0.5f) sp.SetImmediate(target);  // state read while opening: no fade-in for it
        else Kick();
    }
    return std::clamp(sp.value, 0.f, 1.f);
}

namespace {
D2D1_COLOR_F Mix(D2D1_COLOR_F a, D2D1_COLOR_F b, float t) {
    return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t, a.a + (b.a - a.a) * t};
}
}  // namespace

D2D1_COLOR_F ControlCenter::Tint(Part part) const {
    switch (part) {
    case Part::Wifi: return D2D1::ColorF(0x2F7CF6);       // blue
    case Part::Bluetooth: return D2D1::ColorF(0x0E9BB8);  // teal
    case Part::Hotspot: return D2D1::ColorF(0x2A9D55);    // green
    case Part::Airplane: return D2D1::ColorF(0xE0761A);   // orange
    case Part::Dark: return D2D1::ColorF(0x5D53D6);       // indigo
    case Part::Focus: return D2D1::ColorF(0x9D4EC4);      // purple
    case Part::Night: return D2D1::ColorF(0xC98A06);      // amber
    case Part::Mic: return D2D1::ColorF(0xD93D48);        // red: muted
    case Part::Power:  // efficiency green, balanced blue, performance red
        return D2D1::ColorF(m_power == 0 ? 0x2A9D55 : m_power == 2 ? 0xD93D48 : 0x2F7CF6);
    default: return kBlue;
    }
}

void ControlCenter::DrawToggle(Part part, D2D1_POINT_2F c, float r, wchar_t glyph, bool on, bool enabled, float alpha) {
    const float t = OnAnim(part, on);
    r *= PressScale(part);
    m_solid->SetColor(Mix(White((enabled ? 0.16f : 0.07f) * alpha), WithAlpha(Tint(part), alpha), t));
    m_ctx->FillEllipse({c, r, r}, m_solid.Get());
    if (t > 0.01f && t < 0.99f) {  // a soft ring blooms out as it turns on
        m_solid->SetColor(WithAlpha(Tint(part), alpha * 0.35f * (1.f - t) * (on ? 1.f : 0.f)));
        m_ctx->DrawEllipse({c, r + 4.f * t, r + 4.f * t}, m_solid.Get(), 1.5f);
    }
    Glyph(glyph, m_fmtGlyph.Get(), {c.x - r, c.y - r, c.x + r, c.y + r},
          Mix(White((enabled ? 1.f : 0.4f) * alpha), D2D1::ColorF(1.f, 1.f, 1.f, alpha), t));
}

void ControlCenter::Slider(const D2D1_RECT_F& t, float value, wchar_t glyph, float alpha) {
    const float cy = Cy(t), kr = 8.5f;
    const float x = t.left + (t.right - t.left) * std::clamp(value, 0.f, 1.f);
    const float kx = std::clamp(x, t.left + kr, t.right - kr);
    m_solid->SetColor(White(0.14f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({{t.left, cy - 3.f, t.right, cy + 3.f}, 3.f, 3.f}), m_solid.Get());
    m_solid->SetColor(WithAlpha(kBlue, alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({{t.left, cy - 3.f, std::max(kx, t.left + 6.f), cy + 3.f}, 3.f, 3.f}), m_solid.Get());
    m_solid->SetColor(D2D1::ColorF(0.f, 0.f, 0.f, 0.22f * alpha));
    m_ctx->FillEllipse({{kx, cy + 1.f}, kr + 1.f, kr + 1.f}, m_solid.Get());
    m_solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, alpha));  // the knob is white in both themes
    m_ctx->FillEllipse({{kx, cy}, kr, kr}, m_solid.Get());
    if (glyph) Glyph(glyph, m_fmtGlyph.Get(), {t.left - 26.f, t.top, t.left - 4.f, t.bottom}, White(0.7f * alpha));
}

void ControlCenter::VSlider(const D2D1_RECT_F& t, float value, wchar_t glyph, float alpha) {
    const float v = std::clamp(value, 0.f, 1.f), r = std::min(24.f, (t.right - t.left) / 2.f);
    m_solid->SetColor(White(0.10f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({t, r, r}), m_solid.Get());
    const float level = t.bottom - (t.bottom - t.top) * v;
    m_ctx->PushAxisAlignedClip({t.left, level, t.right, t.bottom}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    m_solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 0.92f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({t, r, r}), m_solid.Get());
    m_ctx->PopAxisAlignedClip();
    // the icon turns dark once the fill reaches it
    const bool under = level < t.bottom - 26.f;
    Glyph(glyph, m_fmtGlyph.Get(), {t.left, t.bottom - 40.f, t.right, t.bottom - 12.f},
          under ? D2D1_COLOR_F{0.12f, 0.12f, 0.15f, alpha} : White(0.85f * alpha));
    m_solid->SetColor(White(0.08f * alpha));
    m_ctx->DrawRoundedRectangle(Theme::Round({{t.left + 0.5f, t.top + 0.5f, t.right - 0.5f, t.bottom - 0.5f}, r, r}), m_solid.Get(), 1.f);
}

void ControlCenter::DrawSwitch(Part part, const D2D1_RECT_F& rc, bool on, float alpha) {
    const float h = rc.bottom - rc.top, r = h / 2;
    const float t = OnAnim(part, on);
    m_solid->SetColor(Mix(White(0.18f * alpha), WithAlpha(Tint(part), alpha), t));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, r, r}), m_solid.Get());
    const float kr = (r - 2.f) * PressScale(part), kx = rc.left + r + (rc.right - rc.left - 2.f * r) * t;
    m_solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, alpha));  // the knob is white in both themes
    m_ctx->FillEllipse({{kx, Cy(rc)}, kr, kr}, m_solid.Get());
}

void ControlCenter::PageGeometry(const D2D1_RECT_F& r, D2D1_RECT_F& header, D2D1_RECT_F& link, float& rowsTop,
                                 float& rowsBottom) const {
    header = {r.left, r.top, r.right, r.top + 48.f};
    link = {r.left + 6.f, r.bottom - 40.f, r.right - 6.f, r.bottom - 6.f};
    rowsTop = r.top + 50.f;
    rowsBottom = link.top - 6.f;
}

void ControlCenter::BuildHits() {
    m_hits.clear();
    if (m_expand.target > 0.5f) {
        const D2D1_RECT_F full{kPad, kPad, kW - kPad, m_h - kPad};
        D2D1_RECT_F header, link;
        float top, bottom;
        PageGeometry(full, header, link, top, bottom);
        m_hits.push_back({Part::Back, 0, {header.left + 4.f, header.top + 4.f, header.left + 42.f, header.bottom - 4.f}});  // just the arrow
        if (m_page != Page::Sound)
            m_hits.push_back({Part::PageToggle, 0, {header.right - 62.f, header.top + 8.f, header.right - 8.f, header.bottom - 8.f}});
        const int n = static_cast<int>(PageRows().size());
        for (int i = 0; i < n; ++i) {
            const float y = top + i * 44.f;
            if (y + 44.f > bottom) break;
            m_hits.push_back({Part::Device, i, {full.left + 6.f, y, full.right - 6.f, y + 44.f}});
        }
        if (m_page == Page::Sound) {
            const float at = AppsTop(top) + 24.f;
            for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
                const float y = at + i * 46.f;
                if (y + 46.f > bottom) break;
                m_hits.push_back({Part::AppVol, i, {full.left + 48.f, y + 20.f, full.right - 52.f, y + 40.f}});
                m_hits.push_back({Part::AppMute, i, {full.right - 46.f, y + 6.f, full.right - 8.f, y + 40.f}});
            }
        }
        m_hits.push_back({Part::Link, 0, link});
        return;
    }
    {  // each capsule: its icon switches the radio, the rest opens its page
        const float half = (m_rcConn.right - m_rcConn.left - kRadioGap) / 2;
        for (int i = 0; i < 2; ++i) {
            const float l = m_rcConn.left + i * (half + kRadioGap);
            m_hits.push_back({i == 0 ? Part::Wifi : Part::Bluetooth, 0, {l, m_rcConn.top, l + 52.f, m_rcConn.bottom}});
            m_hits.push_back({i == 0 ? Part::WifiMore : Part::BtMore, 0, {l + 52.f, m_rcConn.top, l + half, m_rcConn.bottom}});
        }
    }
    m_hits.push_back({Part::Hotspot, 0, m_rcHot});
    m_hits.push_back({Part::Airplane, 0, m_rcPlane});
    m_hits.push_back({Part::Dark, 0, m_rcDark});
    m_hits.push_back({Part::Focus, 0, m_rcFocus});
    m_hits.push_back({Part::Shot, 0, m_rcShot});
    m_hits.push_back({Part::Night, 0, m_rcNight});
    m_hits.push_back({Part::Power, 0, m_rcPower});
    m_hits.push_back({Part::Mic, 0, m_rcMic});
    m_hits.push_back({Part::Cast, 0, m_rcCast});
    m_hits.push_back({Part::Project, 0, m_rcProject});
    if (!Empty(m_rcDisplay))
        m_hits.push_back({Part::Bright, 0, m_rcDisplay});
    m_hits.push_back({Part::SoundMore, 0, {m_rcSound.left, m_rcSound.top, m_rcSound.right, m_rcSound.top + 36.f}});
    m_hits.push_back({Part::Volume, 0, {m_rcSound.left, m_rcSound.top + 36.f, m_rcSound.right, m_rcSound.bottom}});
    if (m_media.hasSession) {
        const float cy = Cy(m_rcMedia);
        m_hits.push_back({Part::Prev, 0, {m_rcMedia.right - 114.f, cy - 18.f, m_rcMedia.right - 80.f, cy + 18.f}});
        m_hits.push_back({Part::Play, 0, {m_rcMedia.right - 78.f, cy - 18.f, m_rcMedia.right - 44.f, cy + 18.f}});
        m_hits.push_back({Part::Next, 0, {m_rcMedia.right - 42.f, cy - 18.f, m_rcMedia.right - 8.f, cy + 18.f}});
    }
    m_hits.push_back({Part::Gear, 0, {m_rcFoot.right - 34.f, m_rcFoot.top, m_rcFoot.right, m_rcFoot.bottom}});
    m_hits.push_back({Part::ColorPick, 0, {m_rcFoot.right - 70.f, m_rcFoot.top, m_rcFoot.right - 36.f, m_rcFoot.bottom}});
    m_hits.push_back({Part::TextGrab, 0, {m_rcFoot.right - 106.f, m_rcFoot.top, m_rcFoot.right - 72.f, m_rcFoot.bottom}});
}

const ControlCenter::Hit* ControlCenter::HitAt(float x, float y) const {
    for (const Hit& h : m_hits)
        if (x >= h.rc.left && x < h.rc.right && y >= h.rc.top && y < h.rc.bottom) return &h;
    return nullptr;
}

D2D1_RECT_F ControlCenter::RadioRc(int i) const {
    const float half = (m_rcConn.right - m_rcConn.left - kRadioGap) / 2, l = m_rcConn.left + i * (half + kRadioGap);
    return {l, m_rcConn.top, l + half, m_rcConn.bottom};
}

void ControlCenter::DrawConn(const D2D1_RECT_F& rc, float alpha, int only) {
    const bool running = m_sys.IsRunning();
    auto radio = [](int st) {
        return st == SysControls::kOn          ? L"On"
               : st == SysControls::kOff       ? L"Off"
               : st == SysControls::kDisabled  ? L"Turned off"
                                               : L"Not available";
    };
    std::wstring wifiSub = !running ? L"…" : radio(m_sys.Wifi());
    if (running && m_sys.Wifi() == SysControls::kOn && !m_ssid.empty()) wifiSub = m_ssid;
    std::wstring hotSub = L"…";
    if (running) {
        const int hs = m_sys.Hotspot();
        if (m_sys.HotspotBusy()) hotSub = L"Switching…";
        else if (hs == SysControls::kNone) hotSub = L"No internet";
        else if (hs == SysControls::kOff) hotSub = L"Off";
        else {
            const int c = m_sys.HotspotClients();
            hotSub = c == 0 ? L"On" : c == 1 ? L"On · 1 device" : L"On · " + std::to_wstring(c) + L" devices";
        }
    }
    const int ap = running ? m_sys.Airplane() : -2;
    struct Item {
        Part part;
        wchar_t glyph;
        const wchar_t* name;
        bool on, enabled;
        std::wstring sub;
    };
    const Item items[4] = {
        {Part::Wifi, kGWifi, L"Wi-Fi", running && m_sys.Wifi() == SysControls::kOn,
         running && (m_sys.Wifi() == SysControls::kOn || m_sys.Wifi() == SysControls::kOff), wifiSub},
        {Part::Bluetooth, kGBt, L"Bluetooth", running && m_sys.Bluetooth() == SysControls::kOn,
         running && (m_sys.Bluetooth() == SysControls::kOn || m_sys.Bluetooth() == SysControls::kOff),
         !running ? std::wstring(L"…") : std::wstring(radio(m_sys.Bluetooth()))},
        {Part::Hotspot, kGHotspot, L"Hotspot", running && m_sys.Hotspot() == SysControls::kOn,
         running && m_sys.Hotspot() != SysControls::kNone, hotSub},
        {Part::Airplane, kGPlane, L"Airplane mode", ap == SysControls::kOn, true,
         ap == SysControls::kOn ? L"On" : ap == SysControls::kOff ? L"Off" : ap == -2 ? L"…" : L"Settings"},
    };
    // Wi-Fi and Bluetooth as two capsules; the whole capsule takes the accent when the radio is on
    const float half = (rc.right - rc.left - kRadioGap) / 2, h = rc.bottom - rc.top, r = kModR;  // two separate cards
    for (int i = 0; i < 2; ++i) {
        if (only >= 0 && i != only) continue;
        const Item& it = items[i];
        const D2D1_RECT_F c = only >= 0 ? rc
                                        : D2D1_RECT_F{rc.left + i * (half + kRadioGap), rc.top,
                                                      rc.left + i * (half + kRadioGap) + half, rc.bottom};
        const float t = OnAnim(it.part, it.on), k = PressScale(it.part) * (1.f + 0.5f * t * (1.f - t));  // the icon pops as it flips
        m_solid->SetColor(Mix(White((it.enabled ? 0.08f : 0.04f) * alpha), WithAlpha(Tint(it.part), 0.92f * alpha), t));
        m_ctx->FillRoundedRectangle(Theme::Round({c, r, r}), m_solid.Get());
        m_solid->SetColor(White((0.07f + 0.08f * t) * alpha));
        m_ctx->DrawRoundedRectangle(Theme::Round({{c.left + 0.5f, c.top + 0.5f, c.right - 0.5f, c.bottom - 0.5f}, r, r}), m_solid.Get(), 1.f);
        const D2D1_POINT_2F ic{c.left + h / 2, Cy(c)};
        const float ir = (h / 2 - 8.f) * k;
        m_solid->SetColor(Mix(White(0.10f * alpha), White(0.24f * alpha), t));
        m_ctx->FillEllipse({ic, ir, ir}, m_solid.Get());
        Glyph(it.glyph, m_fmtGlyph.Get(), {ic.x - ir, ic.y - ir, ic.x + ir, ic.y + ir}, White((it.enabled ? 1.f : 0.4f) * alpha));
        Text(it.name, m_fmtText.Get(), {c.left + h - 4.f, ic.y - 16.f, c.right - 24.f, ic.y}, alpha * 0.96f);
        Text(it.sub, m_fmtSub.Get(), {c.left + h - 4.f, ic.y, c.right - 24.f, ic.y + 15.f}, alpha * (0.55f + 0.3f * t));
        Glyph(kGChevron, m_fmtGlyph.Get(), {c.right - 26.f, c.top, c.right - 8.f, c.bottom}, White(alpha * 0.55f));
    }
}

void ControlCenter::DrawSoundBody(const D2D1_RECT_F& r, float alpha) {
    const wchar_t g = m_muted ? kGMute : m_volume < 0.34f ? kGVol1 : m_volume < 0.67f ? kGVol2 : kGVol3;
    VSlider(r, m_volFill.value, g, alpha);
    // the chevron at the top opens outputs and per-app volume
    // dark once the white fill has risen behind it
    const bool covered = r.bottom - (r.bottom - r.top) * std::clamp(m_volFill.value, 0.f, 1.f) < r.top + 20.f;
    Glyph(kGChevron, m_fmtGlyph.Get(), {r.left, r.top + 8.f, r.right, r.top + 30.f},
          covered ? D2D1_COLOR_F{0.12f, 0.12f, 0.15f, alpha} : White(alpha * 0.85f));
}

void ControlCenter::DrawApps(const D2D1_RECT_F& r, float top, float bottom, float alpha) {
    if (m_apps.empty()) return;
    Text(L"Apps", m_fmtSub.Get(), {r.left + 16.f, top, r.right - 16.f, top + 20.f}, alpha * 0.55f);
    const float at = top + 24.f;
    for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
        const float y = at + i * 46.f;
        if (y + 46.f > bottom) break;
        MixerApp& app = m_apps[i];
        const D2D1_RECT_F ic{r.left + 14.f, y + 8.f, r.left + 42.f, y + 36.f};
        auto it = m_appIcons.find(app.pid);
        if (it == m_appIcons.end() && !app.icon.empty()) {
            ComPtr<ID2D1Bitmap1> b;
            const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                       D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            m_ctx->CreateBitmap({app.iconW, app.iconH}, app.icon.data(), app.iconW * 4, props, &b);
            it = m_appIcons.emplace(app.pid, b).first;
        }
        if (it != m_appIcons.end() && it->second) {
            L10n::DrawBitmap(m_ctx, it->second.Get(), ic, alpha, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        } else {
            m_solid->SetColor(White(0.12f * alpha));
            m_ctx->FillEllipse({{(ic.left + ic.right) / 2, (ic.top + ic.bottom) / 2}, 14.f, 14.f}, m_solid.Get());
            Glyph(app.system ? static_cast<wchar_t>(0xEA8F) : kGMusic, m_fmtGlyph.Get(), ic, White(alpha * 0.9f));
        }
        Text(app.name, m_fmtSub.Get(), {r.left + 50.f, y + 2.f, r.right - 56.f, y + 20.f}, alpha * 0.9f);
        // track, fill, peak meter, knob
        const float l = r.left + 50.f, rr = r.right - 56.f, ty = y + 30.f;
        m_solid->SetColor(White(0.14f * alpha));
        m_ctx->FillRoundedRectangle(Theme::Round({{l, ty - 2.f, rr, ty + 2.f}, 2.f, 2.f}), m_solid.Get());
        const float v = app.muted ? 0.f : app.volume, kx = l + (rr - l) * v;
        m_solid->SetColor(WithAlpha(kBlue, (app.muted ? 0.35f : 1.f) * alpha));
        m_ctx->FillRoundedRectangle(Theme::Round({{l, ty - 2.f, kx, ty + 2.f}, 2.f, 2.f}), m_solid.Get());
        const float pk = std::clamp(app.peak * v, 0.f, 1.f);
        if (pk > 0.01f) {
            m_solid->SetColor(D2D1::ColorF(0.19f, 0.82f, 0.35f, 0.8f * alpha));
            m_ctx->FillRoundedRectangle(Theme::Round({{l, ty + 5.f, l + (rr - l) * pk, ty + 7.f}, 1.f, 1.f}), m_solid.Get());
        }
        m_solid->SetColor(White(alpha));
        m_ctx->FillEllipse({{kx, ty}, 7.f, 7.f}, m_solid.Get());
        const D2D1_RECT_F mb{r.right - 46.f, y + 8.f, r.right - 14.f, y + 38.f};
        m_solid->SetColor(app.muted ? D2D1::ColorF(1.f, 0.27f, 0.23f, 0.85f * alpha) : White(0.10f * alpha));
        m_ctx->FillEllipse({{(mb.left + mb.right) / 2, (mb.top + mb.bottom) / 2}, 15.f, 15.f}, m_solid.Get());
        Glyph(app.muted ? kGMute : kGVol2, m_fmtGlyph.Get(), mb, White(alpha * 0.95f));
    }
}

void ControlCenter::DrawPage(const D2D1_RECT_F& r, float alpha) {
    D2D1_RECT_F header, link;
    float top, bottom;
    PageGeometry(r, header, link, top, bottom);
    Glyph(kGBack, m_fmtGlyph.Get(), {header.left + 8.f, header.top + 9.f, header.left + 36.f, header.bottom - 9.f},
          White(alpha * 0.8f));
    Text(PageTitle(), m_fmtTitle.Get(), {header.left + 40.f, header.top + 9.f, header.right - 70.f, header.bottom - 9.f}, alpha);
    if (m_page != Page::Sound) {
        const bool on = (m_page == Page::Wifi ? m_sys.Wifi() : m_sys.Bluetooth()) == SysControls::kOn;
        DrawSwitch(Part::PageToggle, {header.right - 56.f, Cy(header) - 11.f, header.right - 16.f, Cy(header) + 11.f}, on, alpha);
    }
    m_solid->SetColor(White(0.08f * alpha));  // hairlines under the header and above the link
    m_ctx->FillRectangle({r.left + 14.f, header.bottom - 1.f, r.right - 14.f, header.bottom - 0.5f}, m_solid.Get());
    m_ctx->FillRectangle({r.left + 14.f, link.top - 3.f, r.right - 14.f, link.top - 2.5f}, m_solid.Get());

    const std::vector<PageRow> rows = PageRows();
    for (int i = 0; i < static_cast<int>(rows.size()); ++i) {
        const float y = top + i * 44.f;
        if (y + 44.f > bottom) break;
        const PageRow& row = rows[i];
        const bool pressed = m_pressPart == Part::Device && m_downIndex == i;
        if (pressed) {
            m_solid->SetColor(White(0.08f * alpha * std::clamp(m_press.value, 0.f, 1.f)));
            m_ctx->FillRoundedRectangle(Theme::Round({{r.left + 6.f, y + 2.f, r.right - 6.f, y + 42.f}, 12.f, 12.f}), m_solid.Get());
        }
        const D2D1_POINT_2F c{r.left + 28.f, y + 22.f};
        m_solid->SetColor(row.active ? WithAlpha(kBlue, alpha) : White(0.12f * alpha));
        m_ctx->FillEllipse({c, 14.f, 14.f}, m_solid.Get());
        Glyph(row.glyph, m_fmtGlyph.Get(), {c.x - 14.f, c.y - 14.f, c.x + 14.f, c.y + 14.f}, White(alpha * 0.95f));
        const float tr = r.right - (row.trailing ? 40.f : 14.f);
        if (row.sub.empty()) {
            Text(row.title, m_fmtText.Get(), {r.left + 52.f, y, tr, y + 44.f}, alpha * 0.95f);
        } else {
            Text(row.title, m_fmtText.Get(), {r.left + 52.f, y + 5.f, tr, y + 23.f}, alpha * 0.95f);
            Text(row.sub, m_fmtSub.Get(), {r.left + 52.f, y + 22.f, tr, y + 38.f}, alpha * 0.55f);
        }
        if (row.trailing)
            Glyph(row.trailing, m_fmtGlyph.Get(), {r.right - 40.f, y, r.right - 12.f, y + 44.f},
                  row.trailing == kGCheck ? WithAlpha(kBlue, alpha) : White(alpha * 0.5f));
    }
    if (rows.empty()) {
        const wchar_t* msg = L"";
        if (m_page == Page::Sound) msg = L"No output devices";
        else if (m_page == Page::Wifi) msg = m_sys.Wifi() == SysControls::kOn
                                                 ? (m_sys.WifiAccessState() == SysControls::kWifiNoAdapter ? L"No Wi-Fi adapter"
                                                                                                           : L"Searching…")
                                                 : L"Wi-Fi is off";
        else msg = m_sys.Bluetooth() == SysControls::kOn ? L"No paired devices" : L"Bluetooth is off";
        Text(msg, m_fmtSub.Get(), {r.left + 18.f, top + 4.f, r.right - 18.f, top + 34.f}, alpha * 0.5f);
    }
    if (m_page == Page::Sound) DrawApps(r, AppsTop(top), bottom, alpha);
    std::wstring linkText = m_page == Page::Wifi ? L"Wi-Fi settings…" : m_page == Page::Bluetooth ? L"Bluetooth settings…"
                                                                                                    : L"Sound settings…";
    Text(linkText, m_fmtText.Get(), {link.left + 10.f, link.top, link.right - 10.f, link.bottom},
         alpha * (m_pressPart == Part::Link ? 0.6f : 0.85f));
}

void ControlCenter::Render() {
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    const float sc = 0.94f + 0.06f * std::min(m_open.value, 1.03f);  // grows from its corner: a small, quick step
    const float pw = kW * sc, ph = m_h * sc;
    // grows from the corner it opens from: top-right under a top bar, bottom-right above a taskbar
    const float left = kM + kW - pw, top = m_bottom ? PanelTop() + m_h - ph : PanelTop();

    const bool shaderGlass = m_renderer.HasGlass();
    if (shaderGlass) {
        ID3D11ShaderResourceView* srv = m_settings.liquid ? m_backdrop->Srv(m_bdTarget) : nullptr;
        GlassParams gp{};
        gp.cx = (left + pw / 2) * s;
        gp.cy = (top + ph / 2) * s;
        gp.hw = pw / 2 * s;
        gp.hh = ph / 2 * s;
        gp.radius = kR * sc * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction;
        gp.blurLod = 3.4f * m_settings.frost * std::sqrt(s);
        gp.darkness = std::min(1.f, m_settings.darkness + 0.12f);
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = std::max(m_settings.glassOpacity, 0.9f);
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = std::ceil((kW + 2 * kM) * s);
        gp.canvasH = std::ceil((m_maxH + 2 * kM) * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, srv);
    }
    m_ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass);
    if (!m_ctx) return;
    if (m_resGen != m_renderer.Generation()) {
        m_resGen = m_renderer.Generation();
        m_solid.Reset();
        m_art.Reset();
        m_ctx->CreateSolidColorBrush(White(1.f), &m_solid);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    if (!shaderGlass) {
        m_solid->SetColor(Theme::Card(0.96f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({{left, top, left + pw, top + ph}, kR, kR}), m_solid.Get());
    }
    BuildHits();
    m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(left, top), kW));

    const float e = std::clamp(m_expand.value, 0.f, 1.f);
    const float rest = a * (1.f - e);  // modules other than the one morphing open

    if (rest > 0.01f) {
        if (m_page == Page::Sound || e < 0.001f) {  // otherwise it is the module morphing open
            DrawConn(m_rcConn, rest);  // two cards of their own: no shared panel behind them
        } else if (m_page != Page::Sound) {  // the other radio stays put while this one opens
            const int other = m_page == Page::Wifi ? 1 : 0;
            DrawConn(RadioRc(other), rest, other);
        }
        if (m_page != Page::Sound) DrawSoundBody(m_rcSound, rest);

        // tiles: the whole tile fills with the accent when on; the icon sits top-left, the name under it
        const bool running = m_sys.IsRunning();
        const int hot = running ? m_sys.Hotspot() : -2, ap = running ? m_sys.Airplane() : -2;
        const struct {
            Part part;
            const D2D1_RECT_F* rc;
            wchar_t glyph;
            const wchar_t* label;
            bool on, enabled;
        } tiles[9] = {
            {Part::Hotspot, &m_rcHot, kGHotspot, m_sys.HotspotBusy() ? L"Switching\u2026" : L"Hotspot", hot == SysControls::kOn,
             running && hot != SysControls::kNone},
            {Part::Airplane, &m_rcPlane, kGPlane, L"Airplane", ap == SysControls::kOn, true},
            {Part::Dark, &m_rcDark, kGMoon, L"Dark mode", m_dark, true},
            {Part::Focus, &m_rcFocus, static_cast<wchar_t>(0xE7ED), m_focus ? L"Focus on" : L"Focus", m_focus, true},
            {Part::Night, &m_rcNight, kGSun, L"Night light", m_night == 1, true},
            {Part::Mic, &m_rcMic, m_mic == 1 ? kGMicOff : kGMic, m_mic == 1 ? L"Muted" : m_mic == 0 ? L"Mic on" : L"No mic",
             m_mic == 1, m_mic >= 0},
            {Part::Power, &m_rcPower, m_power == 0 ? kGLeaf : m_power == 2 ? kGBolt : kGSliders, PowerName(m_power), true, true},  // always lit, in the mode's colour
            {Part::Cast, &m_rcCast, kGCast, L"Cast", false, true},
            {Part::Project, &m_rcProject, kGProject, L"Project", false, true},
        };
        for (const auto& t : tiles) {
            const float on = OnAnim(t.part, t.on);
            const float k = PressScale(t.part) * (1.f + 0.16f * on * (1.f - on));  // a small pop as it flips
            const D2D1_RECT_F& b = *t.rc;
            const float dx = (b.right - b.left) * (1.f - k) / 2.f, dy = (b.bottom - b.top) * (1.f - k) / 2.f;
            const D2D1_RECT_F r{b.left + dx, b.top + dy, b.right - dx, b.bottom - dy};
            m_solid->SetColor(Mix(White(0.065f * rest), WithAlpha(Tint(t.part), 0.9f * rest), on));
            m_ctx->FillRoundedRectangle(Theme::Round({r, 16.f, 16.f}), m_solid.Get());
            m_solid->SetColor(White((0.07f + 0.08f * on) * rest));
            m_ctx->DrawRoundedRectangle(Theme::Round({{r.left + 0.5f, r.top + 0.5f, r.right - 0.5f, r.bottom - 0.5f}, 16.f, 16.f}),
                                        m_solid.Get(), 1.f);
            Glyph(t.glyph, m_fmtGlyph.Get(), {r.left + 8.f, r.top + 6.f, r.left + 36.f, r.top + 32.f},
                  White(rest * (t.enabled ? 0.95f : 0.4f)));
            Text(t.label, m_fmtText.Get(), {r.left + 13.f, r.bottom - 27.f, r.right - 8.f, r.bottom - 9.f},
                 rest * (t.enabled ? 0.82f + 0.18f * on : 0.4f));
        }

        // display: a tall capsule that fills from the bottom
        if (!Empty(m_rcDisplay)) VSlider(m_rcDisplay, m_brightFill.value, kGSun, rest);
        // media
        Module(m_rcMedia, rest);
        {
            const D2D1_RECT_F art{m_rcMedia.left + 12.f, Cy(m_rcMedia) - 24.f, m_rcMedia.left + 60.f, Cy(m_rcMedia) + 24.f};
            if (!m_art && m_artWic) m_ctx->CreateBitmapFromWicBitmap(m_artWic.Get(), nullptr, &m_art);
            if (m_art && m_media.hasSession) {
                ComPtr<ID2D1BitmapBrush> brush;
                const D2D1_SIZE_F sz = m_art->GetSize();
                if (SUCCEEDED(m_ctx->CreateBitmapBrush(m_art.Get(), &brush))) {
                    brush->SetTransform(L10n::Upright(D2D1::Matrix3x2F::Scale(48.f / sz.width, 48.f / sz.height) *
                                                          D2D1::Matrix3x2F::Translation(art.left, art.top),
                                                      (art.left + art.right) / 2));
                    brush->SetOpacity(rest);
                    m_ctx->FillRoundedRectangle(Theme::Round({art, 9.f, 9.f}), brush.Get());
                }
            } else {
                m_solid->SetColor(White(0.10f * rest));
                m_ctx->FillRoundedRectangle(Theme::Round({art, 9.f, 9.f}), m_solid.Get());
                Glyph(kGMusic, m_fmtGlyphBig.Get(), art, White(0.6f * rest));
            }
            const float tx = art.right + 12.f, tr = m_rcMedia.right - (m_media.hasSession ? 118.f : 12.f);
            if (m_media.hasSession) {
                Text(m_media.title.empty() ? L"Unknown" : m_media.title, m_fmtText.Get(),
                     {tx, Cy(m_rcMedia) - 18.f, tr, Cy(m_rcMedia)}, rest * 0.96f);
                Text(m_media.artist, m_fmtSub.Get(), {tx, Cy(m_rcMedia), tr, Cy(m_rcMedia) + 16.f}, rest * 0.55f);
                const float cy = Cy(m_rcMedia);
                const struct {
                    Part part;
                    wchar_t g;
                    float l, r;
                    bool enabled;
                } btn[3] = {{Part::Prev, kGPrev, 114.f, 80.f, m_media.canPrev},
                            {Part::Play, m_media.playing ? kGPause : kGPlay, 78.f, 44.f, true},
                            {Part::Next, kGNext, 42.f, 8.f, m_media.canNext}};
                for (const auto& b : btn) {
                    const float k = PressScale(b.part), bx = m_rcMedia.right - (b.l + b.r) / 2;
                    Glyph(b.g, m_fmtGlyphBig.Get(), {bx - 16.f * k, cy - 16.f * k, bx + 16.f * k, cy + 16.f * k},
                          White(rest * (b.enabled ? 0.95f : 0.35f)));
                }
            } else {
                Text(L"Not playing", m_fmtText.Get(), {tx, Cy(m_rcMedia) - 10.f, tr, Cy(m_rcMedia) + 10.f}, rest * 0.5f);
            }
        }
        // footer
        if (m_hasBattery) {
            wchar_t b[48];
            swprintf_s(b, L"%d%%%s%s", m_battery, m_onAc ? L"  ·  " : L"", m_onAc ? L10n::Tr(L"Charging") : L"");
            Glyph(m_onAc ? kGCharging : kGBattery, m_fmtGlyph.Get(), {m_rcFoot.left + 4.f, m_rcFoot.top, m_rcFoot.left + 28.f,
                                                                    m_rcFoot.bottom},
                  White(rest * 0.75f));
            Text(b, m_fmtSub.Get(), {m_rcFoot.left + 32.f, m_rcFoot.top, m_rcFoot.right - 146.f, m_rcFoot.bottom}, rest * 0.7f);
        }
        // screen tools: Screenshot, Text Extractor and Color Picker
        Glyph(kGCamera, m_fmtGlyph.Get(), m_rcShot, White(rest * 0.8f));
        Glyph(static_cast<wchar_t>(0xE8E9), m_fmtGlyph.Get(), {m_rcFoot.right - 106.f, m_rcFoot.top, m_rcFoot.right - 72.f, m_rcFoot.bottom},
              White(rest * 0.8f));
        Glyph(static_cast<wchar_t>(0xE790), m_fmtGlyph.Get(), {m_rcFoot.right - 70.f, m_rcFoot.top, m_rcFoot.right - 36.f, m_rcFoot.bottom},
              White(rest * 0.8f));
        Glyph(kGGear, m_fmtGlyph.Get(), {m_rcFoot.right - 34.f, m_rcFoot.top, m_rcFoot.right, m_rcFoot.bottom},
              White(rest * 0.8f));
    }

    // the module that morphs open into its page (sound output, Wi-Fi, Bluetooth)
    {
        const D2D1_RECT_F full{kPad, kPad, kW - kPad, m_h - kPad};
        const int radio = m_page == Page::Wifi ? 0 : 1;
        const D2D1_RECT_F src = m_page == Page::Sound ? m_rcSound : RadioRc(radio);
        const D2D1_RECT_F r = LerpRc(src, full, e);
        // Wi-Fi and Bluetooth stand apart: their panel appears only as it opens into a page
        Module(r, m_page == Page::Sound ? a : a * std::min(1.f, e * 4.f));
        m_ctx->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        const float collapsed = a * std::clamp(1.f - e * 2.f, 0.f, 1.f), expanded = a * std::clamp(e * 2.f - 1.f, 0.f, 1.f);
        if (collapsed > 0.01f) {
            if (m_page == Page::Sound) DrawSoundBody(r, collapsed);
            else DrawConn(r, collapsed, radio);
        }
        if (expanded > 0.01f) {
            D2D1_MATRIX_3X2_F still;
            m_ctx->GetTransform(&still);
            m_ctx->SetTransform(D2D1::Matrix3x2F::Translation((1.f - e) * 90.f, 0.f) * still);
            DrawPage(r, expanded);
            m_ctx->SetTransform(still);
        }
        m_ctx->PopAxisAlignedClip();
    }

    if (m_hvA.value > 0.01f && m_drag == Part::None) {  // hover highlight, on top of the module it marks
        const D2D1_RECT_F hr{m_hvL.value, m_hvT.value, m_hvR.value, m_hvB.value};
        const float high = hr.bottom - hr.top;
        const float rad = std::min(hr.right - hr.left > 1.6f * high ? kModR : 16.f, high / 2);
        const float k = std::min(m_hvA.value, 1.f) * a;
        m_solid->SetColor(White(0.14f * k));  // white, not the accent: it must show on a lit tile too
        m_ctx->FillRoundedRectangle(Theme::Round({hr, rad, rad}), m_solid.Get());
        m_solid->SetColor(White(0.90f * k));
        m_ctx->DrawRoundedRectangle(Theme::Round({hr, rad, rad}), m_solid.Get(), 2.f);
    }

    m_ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
    m_ctx = nullptr;
}

void ControlCenter::UpdateHover(const Hit* h) {
    // sliders show their own knob; a hover box around the whole bar would only add noise
    if (h && (h->part == Part::Volume || h->part == Part::Bright || h->part == Part::AppVol)) h = nullptr;
    const Part part = h ? h->part : Part::None;
    const int index = h ? h->index : -1;
    if (part == m_hoverPart && index == m_hoverIndex) return;
    m_hoverPart = part;
    m_hoverIndex = index;
    if (h) {
        const bool snap = true;  // no gliding, stretching box between items: it appears where you point and fades
        float v[4] = {h->rc.left, h->rc.top, h->rc.right, h->rc.bottom};
        // Wi-Fi and Bluetooth have two click areas; the box goes round the whole capsule
        const bool more = part == Part::WifiMore || part == Part::BtMore;
        if (more || part == Part::Wifi || part == Part::Bluetooth) {
            v[0] = h->rc.left - (more ? 52.f : 0.f);
            v[2] = v[0] + (m_rcConn.right - m_rcConn.left - kRadioGap) / 2;
        }
        Spring* sp[4] = {&m_hvL, &m_hvT, &m_hvR, &m_hvB};
        for (int i = 0; i < 4; ++i) {
            if (snap) sp[i]->SetImmediate(v[i]);
            sp[i]->target = v[i];
        }
        m_hvA.target = 1.f;
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
    } else {
        m_hvA.target = 0.f;
    }
    Kick();
}

// ---------------------------------------------------------------- input

float ControlCenter::PanelTop() const { return m_bottom ? kM + std::max(0.f, m_maxH - m_h) : kM; }

D2D1_POINT_2F ControlCenter::ToPanel(LPARAM lp) const {
    const float s = m_dpi / 96.f;
    return {L10n::MirrorX(GET_X_LPARAM(lp) / s - kM, kW), GET_Y_LPARAM(lp) / s - PanelTop()};
}

LRESULT CALLBACK ControlCenter::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<ControlCenter*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<ControlCenter*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT ControlCenter::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case kMsgSys:
        PullSys();
        Kick();
        return 0;
    case kMsgQuick:
        PullQuick();
        Kick();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && m_drag == Part::None) Close();
        return DefWindowProcW(m_hwnd, msg, wp, lp);  // gives us keyboard focus when activated
    case WM_LBUTTONDOWN: {
        const D2D1_POINT_2F p = ToPanel(lp);
        if (p.x < 0 || p.y < 0 || p.x > kW || p.y > m_h) {  // transparent margin = outside
            Close();
            return 0;
        }
        const Hit* h = HitAt(p.x, p.y);
        m_downPart = h ? h->part : Part::None;
        m_downIndex = h ? h->index : -1;
        if (m_downPart == Part::AppVol && h && m_downIndex < static_cast<int>(m_apps.size())) {
            m_drag = Part::AppVol;
            m_dragApp = m_downIndex;
            m_dragRect = h->rc;
            SetCapture(m_hwnd);
            SetSlider(m_drag, p.x, p.y);
        } else if (m_downPart == Part::Volume || m_downPart == Part::Bright) {
            m_drag = m_downPart;
            SetCapture(m_hwnd);
            SetSlider(m_drag, p.x, p.y);
        } else if (m_downPart != Part::None) {
            m_pressPart = m_downPart;  // press: shrinks a little, springs back on release
            m_press.target = 1.f;
            Kick();
        }
        return 0;
    }
    case WM_MOUSEMOVE: {
        if (m_drag != Part::None) {
            SetSlider(m_drag, ToPanel(lp).x, ToPanel(lp).y);
            return 0;
        }
        if (!m_tracking) {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&t) != FALSE;
        }
        const D2D1_POINT_2F p = ToPanel(lp);
        UpdateHover(m_open.target > 0.f ? HitAt(p.x, p.y) : nullptr);
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        UpdateHover(nullptr);
        return 0;
    case WM_SETCURSOR:
        if (LOWORD(lp) == HTCLIENT) {
            SetCursor(LoadCursorW(nullptr, m_hoverPart != Part::None ? IDC_HAND : IDC_ARROW));
            return TRUE;
        }
        break;
    case WM_LBUTTONUP: {
        if (m_drag != Part::None) {
            m_drag = Part::None;
            ReleaseCapture();
            return 0;
        }
        const D2D1_POINT_2F p = ToPanel(lp);
        const Hit* h = HitAt(p.x, p.y);
        const Part down = m_downPart;
        const int index = m_downIndex;
        m_downPart = Part::None;
        m_press.target = 0.f;
        Kick();
        if (h && h->part == down && h->index == index) Activate(down, index);
        return 0;
    }
    case WM_RBUTTONUP: {  // right-click a switch: its Settings page
        const D2D1_POINT_2F p = ToPanel(lp);
        if (const Hit* h = HitAt(p.x, p.y)) {
            const wchar_t* page = h->part == Part::Wifi || h->part == Part::WifiMore   ? L"ms-settings:network-wifi"
                                  : h->part == Part::Bluetooth || h->part == Part::BtMore ? L"ms-settings:bluetooth"
                                  : h->part == Part::Hotspot   ? L"ms-settings:network-mobilehotspot"
                                  : h->part == Part::Airplane  ? L"ms-settings:network-airplanemode"
                                  : h->part == Part::Dark      ? L"ms-settings:colors"
                                  : h->part == Part::Focus     ? L"ms-settings:notifications"
                                  : h->part == Part::Night     ? L"ms-settings:nightlight"
                                  : h->part == Part::Power     ? L"ms-settings:powersleep"
                                  : h->part == Part::Mic       ? L"ms-settings:sound"
                                  : h->part == Part::Cast || h->part == Part::Project ? L"ms-settings:display"
                                  : h->part == Part::Bright    ? L"ms-settings:display"
                                  : h->part == Part::Volume || h->part == Part::SoundMore ? L"ms-settings:sound"
                                                                                           : nullptr;
            if (page) {
                Run(page);
                Close();
            }
        }
        return 0;
    }
    case WM_MOUSEWHEEL: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(m_hwnd, &pt);
        const D2D1_POINT_2F p = ToPanel(MAKELPARAM(pt.x, pt.y));
        const float step = GET_WHEEL_DELTA_WPARAM(wp) / 120.f;
        const Hit* h = HitAt(p.x, p.y);
        if (h && (h->part == Part::Volume || h->part == Part::SoundMore)) {
            const float v = std::clamp(std::round((m_volFill.target + step * 0.02f) * 50.f) / 50.f, 0.f, 1.f);
            m_volFill.target = v;
            if (onVolume) onVolume(v);
        } else if (h && h->part == Part::Bright) {
            m_bright = std::clamp(m_bright + static_cast<int>(step * 5.f), 0, 100);
            m_brightFill.target = m_bright / 100.f;
            m_sys.SetBrightness(m_bright);
        }
        Kick();
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            if (m_expand.target > 0.5f) Expand(false);
            else Close();
        }
        return 0;
    case WM_TIMER:
        if (wp == kTimerHide) {
            FinishClose();
            return 0;
        }
        if (wp == kTimerScan) {
            KillTimer(m_hwnd, kTimerScan);
            BuildHits();
            Kick();
            return 0;
        }
        if (wp == kTimerMixer) {
            if (m_expand.target < 0.5f || m_page != Page::Sound || m_open.target == 0.f) {
                KillTimer(m_hwnd, kTimerMixer);
                return 0;
            }
            if (++m_mixerTicks % 40 == 0 && m_drag != Part::AppVol) {  // every 2 s: apps that started / stopped
                m_apps = m_mixer.List();
                BuildHits();
            } else {
                AudioMixer::Peaks(m_apps);
            }
            Kick();
            return 0;
        }
        if (wp == kTimerShot) {
            KillTimer(m_hwnd, kTimerShot);
            Run(L"ms-screenclip:");
        } else if (wp == kTimerCast || wp == kTimerProject) {
            KillTimer(m_hwnd, wp);
            WinChord(wp == kTimerCast ? 'K' : 'P');
        } else if (wp == kTimerConnecting) {
            KillTimer(m_hwnd, kTimerConnecting);
            m_connecting.clear();
            Kick();
        }
        return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        Layout();
        Kick();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        Kick();
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
