#include "FrameClock.h"
#include "SettingsWindow.h"
#include "SettingsFields.h"
#include "L10n.h"
#include <dwmapi.h>
#include <shellapi.h>
#include <commdlg.h>
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include "GlassMenu.h"
#include "Log.h"
#include "Gpu.h"
#include "Startup.h"
#include "Theme.h"

using SettingsCatalog::Field;
using SettingsCatalog::Kind;
using SettingsCatalog::kCorner;
using SettingsCatalog::kFieldCount;
using SettingsCatalog::kFields;
using SettingsCatalog::kTabCount;
using SettingsCatalog::kTabs;

namespace {
constexpr wchar_t kClass[] = L"GlassIsland.Settings";
// layout, DIPs
constexpr float kW = 920.f, kH = 640.f, kSide = 232.f, kTitleH = 52.f, kTabH = 40.f, kTabTop = 92.f;
constexpr float kPadX = 36.f, kRowH = 56.f, kPreviewH = 200.f, kCardR = 10.f, kBtnW = 46.f, kBtnH = 34.f;
constexpr float kContentTop = 84.f, kPictureRowH = 150.f;
constexpr D2D1_RECT_F kSearchRc{kW - kPadX - 240.f, 42.f, kW - kPadX, 72.f};
#define kBlue Theme::Accent()  // follows the wallpaper accent

D2D1_COLOR_F Ink(float a) { return Theme::Ink(a); }
D2D1_COLOR_F WithA(D2D1_COLOR_F c, float a) { return {c.r, c.g, c.b, c.a * a}; }

std::vector<std::wstring> Options(const wchar_t* opts) {
    std::vector<std::wstring> out;
    std::wstring s = opts ? opts : L"";
    for (size_t start = 0;;) {
        const size_t bar = s.find(L'|', start);
        out.push_back(s.substr(start, bar == std::wstring::npos ? std::wstring::npos : bar - start));
        if (bar == std::wstring::npos) break;
        start = bar + 1;
    }
    return out;
}
// short option lists are a segmented control, long ones a dropdown (glass menu)
bool Segmented(const Field& f) {
    if (f.kind != Kind::Choice) return false;
    const auto o = Options(f.options);
    size_t len = 0;
    for (const auto& s : o) len += s.size();
    return o.size() <= 3 && len <= 22;
}

bool TransparencyOn() {
    DWORD v = 1, size = sizeof(v);
    RegGetValueW(HKEY_CURRENT_USER, LR"(Software\Microsoft\Windows\CurrentVersion\Themes\Personalize)",
                 L"EnableTransparency", RRF_RT_REG_DWORD, nullptr, &v, &size);
    return v != 0;
}
}  // namespace

SettingsWindow::~SettingsWindow() {
    if (m_hwnd) DestroyWindow(m_hwnd);
}

void SettingsWindow::Open(HINSTANCE instance, Settings* settings, Gpu* gpu) {
    m_settings = settings;
    m_gpu = gpu;
    if (m_hwnd) {  // already open: bring it forward
        ShowWindow(m_hwnd, SW_RESTORE);
        SetForegroundWindow(m_hwnd);
        return;
    }
    if (!gpu || !gpu->Ready()) {
        Log(L"Settings: GPU not ready");
        return;
    }
    m_instance = instance;
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = &SettingsWindow::WndProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(1));
        wc.lpszClassName = kClass;
        RegisterClassExW(&wc);
        registered = true;
    }
    QueryPerformanceFrequency(&m_freq);
    // centred on the monitor under the cursor (created at its DPI, so no resize on show)
    POINT pt;
    GetCursorPos(&pt);
    HMONITOR mon = MonitorFromPoint(pt, MONITOR_DEFAULTTOPRIMARY);
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    UINT dx = 96, dy = 96;
    using GetDpiForMonitorFn = HRESULT(WINAPI*)(HMONITOR, int, UINT*, UINT*);
    if (HMODULE sh = GetModuleHandleW(L"shcore.dll"); sh || (sh = LoadLibraryW(L"shcore.dll"))) {
        if (auto fn = reinterpret_cast<GetDpiForMonitorFn>(GetProcAddress(sh, "GetDpiForMonitor"))) fn(mon, 0, &dx, &dy);
    }
    const float s0 = static_cast<float>(dx) / 96.f;
    const int w = static_cast<int>(std::ceil(kW * s0)), h = static_cast<int>(std::ceil(kH * s0));
    const int x = (mi.rcWork.left + mi.rcWork.right - w) / 2, y = (mi.rcWork.top + mi.rcWork.bottom - h) / 2;
    m_hwnd = CreateWindowExW(WS_EX_NOREDIRECTIONBITMAP | WS_EX_APPWINDOW, kClass, L"GlassIsland Settings",
                             WS_POPUP | WS_THICKFRAME | WS_SYSMENU | WS_MINIMIZEBOX, x, y, w, h, nullptr, nullptr,
                             instance, this);
    if (!m_hwnd) {
        Log(L"Settings: window creation failed (%lu)", GetLastError());
        return;
    }
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    m_renderer = std::make_unique<Renderer>();
    RECT rc;
    GetClientRect(m_hwnd, &rc);
    if (!m_renderer->Init(gpu, m_hwnd, std::max<UINT>(1, rc.right), std::max<UINT>(1, rc.bottom)) || !CreateText()) {
        Log(L"Settings: renderer unavailable");
        DestroyWindow(m_hwnd);
        return;
    }
    const MARGINS margins{-1, -1, -1, -1};  // the whole window is backdrop
    DwmExtendFrameIntoClientArea(m_hwnd, &margins);
    const int backdrop = 3;                 // DWMSBT_TRANSIENTWINDOW: acrylic
    DwmSetWindowAttribute(m_hwnd, 38 /*DWMWA_SYSTEMBACKDROP_TYPE*/, &backdrop, sizeof(backdrop));
    const int corner = 2;                   // DWMWCP_ROUND
    DwmSetWindowAttribute(m_hwnd, 33 /*DWMWA_WINDOW_CORNER_PREFERENCE*/, &corner, sizeof(corner));
    ApplyFrameTheme();
    SetWindowPos(m_hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);

    m_startup = Startup::IsEnabled();
    m_anim.assign(kFieldCount, Spring{});
    for (int i = 0; i < kFieldCount; ++i) {
        const Field& f = kFields[i];
        Spring& sp = m_anim[i];
        sp.Configure(520.f, 34.f, 0.002f);
        if (f.kind == Kind::Toggle) sp.SetImmediate(m_settings->*f.b ? 1.f : 0.f);
        if (f.kind == Kind::Startup) sp.SetImmediate(m_startup ? 1.f : 0.f);
        if (f.kind == Kind::Choice) sp.SetImmediate(static_cast<float>(m_settings->*f.i));
        if (f.kind == Kind::Slider) {
            sp.Configure(700.f, 50.f, 0.0005f);
            sp.SetImmediate((m_settings->*f.f - f.lo) / (f.hi - f.lo));
        }
    }
    m_tabY.Configure(480.f, 34.f, 0.05f);
    m_scroll.Configure(260.f, 32.f, 0.1f);
    m_page.Configure(300.f, 30.f, 0.002f);
    m_tab = std::clamp(m_tab, 0, kTabCount - 1);
    m_tabY.SetImmediate(kTabTop + m_tab * kTabH);
    m_scroll.SetImmediate(0.f);
    m_page.SetImmediate(0.f);
    m_page.target = 1.f;
    m_hover = m_press = {};
    LayoutTab();
    ShowWindow(m_hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(m_hwnd);
    Kick();
}

void SettingsWindow::Refresh() {
    if (!m_hwnd) return;
    ApplyFrameTheme();
    Kick();
}

void SettingsWindow::ApplyFrameTheme() {
    m_lastLight = Theme::g_light;
    m_opaque = !TransparencyOn();
    const BOOL dark = Theme::g_light ? FALSE : TRUE;
    DwmSetWindowAttribute(m_hwnd, 20 /*DWMWA_USE_IMMERSIVE_DARK_MODE*/, &dark, sizeof(dark));
}

bool SettingsWindow::CreateText() {
    IDWriteFactory* dw = m_renderer->DWrite();
    if (!dw) return false;
    auto make = [&](ComPtr<IDWriteTextFormat>& out, const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight,
                    DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        size, L"en-us", &out)))
            return false;
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetTextAlignment(align);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        return true;
    };
    return make(m_fApp, L"Segoe UI Variable Display", 17.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) &&
           make(m_fTitle, L"Segoe UI Variable Display", 28.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) &&
           make(m_fBody, L"Segoe UI Variable Text", 14.f, DWRITE_FONT_WEIGHT_NORMAL) &&
           make(m_fSmall, L"Segoe UI Variable Text", 12.f, DWRITE_FONT_WEIGHT_NORMAL) &&
           make(m_fSmallR, L"Segoe UI Variable Text", 13.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_TRAILING) &&
           make(m_fGroup, L"Segoe UI Variable Text", 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD) &&
           make(m_fSeg, L"Segoe UI Variable Text", 13.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER) &&
           make(m_fGlyph, L"Segoe Fluent Icons", 16.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER) &&
           make(m_fGlyphS, L"Segoe Fluent Icons", 10.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER) &&
           make(m_fWrap, L"Segoe UI Variable Text", 13.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER) &&
           SUCCEEDED(m_fWrap->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP)) &&
           SUCCEEDED(m_fWrap->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR));
}

// ---------------------------------------------------------------- layout

void SettingsWindow::LayoutTab() {
    m_rows.clear();
    float y = 0;
    bool inCard = false;
    auto closeCard = [&] {
        if (inCard && !m_rows.empty()) m_rows.back().last = true;
        inCard = false;
    };
    if (!m_query.empty()) {  // search: matching options from every tab, under their tab's name
        int lastTab = -1;
        for (int i = 0; i < kFieldCount; ++i) {
            const Field& f = kFields[i];
            if (f.kind == Kind::Header || f.kind == Kind::Preview || !Shown(f, *m_settings) || !Matches(f)) continue;
            if (f.tab != lastTab) {
                closeCard();
                y += m_rows.empty() ? 0.f : 18.f;
                m_rows.push_back({-1 - f.tab, y, 30.f, false, false});  // a tab-name header
                y += 30.f;
                lastTab = f.tab;
            }
            const float h = f.picture ? kPictureRowH
                            : f.kind == Kind::Buttons && Options(f.options).size() > 2 ? 108.f
                            : f.help ? kRowH + 8.f : kRowH;
            m_rows.push_back({i, y, h, !inCard, false});
            inCard = true;
            y += h;
        }
        closeCard();
        m_contentH = y + 28.f;
        m_scroll.target = std::clamp(m_scroll.target, 0.f, MaxScroll());
        return;
    }
    for (int i = 0; i < kFieldCount; ++i) {
        const Field& f = kFields[i];
        if (f.tab != m_tab) continue;
        if (!Shown(f, *m_settings)) continue;  // doesn't apply with the current choices
        if (f.kind == Kind::Header) {
            closeCard();
            y += m_rows.empty() ? 0.f : 18.f;
            m_rows.push_back({i, y, 30.f, false, false});
            y += 30.f;
            continue;
        }
        if (f.kind == Kind::Preview) {
            closeCard();
            m_rows.push_back({i, y, kPreviewH, false, false});
            y += kPreviewH + 6.f;
            continue;
        }
        const float h = f.picture ? kPictureRowH
                        : f.kind == Kind::Buttons && Options(f.options).size() > 2 ? 108.f
                        : f.help ? kRowH + 8.f : kRowH;
        m_rows.push_back({i, y, h, !inCard, false});
        inCard = true;
        y += h;
    }
    closeCard();
    m_contentH = y + 28.f;
    m_scroll.target = std::clamp(m_scroll.target, 0.f, MaxScroll());
}

float SettingsWindow::MaxScroll() const { return std::max(0.f, m_contentH - (kH - kContentTop)); }

float SettingsWindow::RowTop(const Row& r) const {
    const float slide = (1.f - std::clamp(m_page.value, 0.f, 1.f)) * 32.f;
    return kContentTop + r.y - m_scroll.value + slide;
}

D2D1_RECT_F SettingsWindow::ControlRect(const Row& r) const {
    if (r.field < 0) return {0, 0, 0, 0};
    const Field& f = kFields[r.field];
    const float right = kW - kPadX - 18.f, top = RowTop(r), cy = top + r.h / 2;
    if (f.picture) return {kSide + kPadX + 18.f, top + 58.f, right, top + r.h - 12.f};  // a row of picture tiles
    switch (f.kind) {
    case Kind::Toggle:
    case Kind::Startup: return {right - 44.f, cy - 11.f, right, cy + 11.f};
    case Kind::Slider: return {right - 240.f, cy - 12.f, right, cy + 12.f};
    case Kind::Choice:
        if (Segmented(f)) {
            const float w = 84.f * static_cast<float>(Options(f.options).size());
            return {right - w, cy - 15.f, right, cy + 15.f};
        }
        return {right - 210.f, cy - 16.f, right, cy + 16.f};
    case Kind::OpenFile: return {right - 120.f, cy - 16.f, right, cy + 16.f};
    case Kind::Buttons: {
        const size_t n = Options(f.options).size();
        if (n > 2) return {kSide + kPadX + 18.f, top + 62.f, right, top + 94.f};  // a full-width row of its own
        const float w = 120.f * static_cast<float>(n);
        return {right - w, cy - 16.f, right, cy + 16.f};
    }
    default: return {0, 0, 0, 0};
    }
}

SettingsWindow::Hit SettingsWindow::HitTest(float x, float y) const {
    if (y < kBtnH && x >= kW - kBtnW) return {HitKind::Close, 0};
    if (y < kBtnH && x >= kW - 2 * kBtnW) return {HitKind::Minimize, 0};
    if (m_wizStep >= 0) return WizardHit(x, y);
    if (x < kSide) {
        for (int t = 0; t < kTabCount; ++t) {
            const float top = kTabTop + t * kTabH;
            if (y >= top && y < top + kTabH - 4.f && x >= 10.f && x <= kSide - 10.f) return {HitKind::Tab, t};
        }
        return {};
    }
    if (x >= kSearchRc.left && x <= kSearchRc.right && y >= kSearchRc.top && y <= kSearchRc.bottom)
        return {HitKind::Search, 0};
    if (y < kContentTop - 8.f) return {};
    for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
        const Row& r = m_rows[i];
        if (r.field < 0) continue;  // a search result's tab header
        const Field& f = kFields[r.field];
        if (f.kind == Kind::Header || f.kind == Kind::Preview) continue;
        const float top = RowTop(r);
        if (y >= top && y < top + r.h && x >= kSide + kPadX && x <= kW - kPadX) return {HitKind::Row, i};
    }
    return {};
}

// ---------------------------------------------------------------- input

void SettingsWindow::SelectTab(int tab) {
    tab = (tab % kTabCount + kTabCount) % kTabCount;
    if (!m_query.empty()) {  // leaving the search results for a tab
        m_query.clear();
        m_searchFocus = false;
        if (tab == m_tab) {
            m_scroll.SetImmediate(0.f);
            LayoutTab();
            Kick();
            return;
        }
    }
    if (tab == m_tab) return;
    m_tab = tab;
    m_tabY.target = kTabTop + tab * kTabH;
    m_scroll.SetImmediate(0.f);
    m_page.SetImmediate(0.f);
    m_page.target = 1.f;
    m_drag = -1;
    m_hover = {};
    LayoutTab();
    Kick();
}

void SettingsWindow::ScrollBy(float dy) {
    m_scroll.target = std::clamp(m_scroll.target + dy, 0.f, MaxScroll());
    Kick();
}

void SettingsWindow::Click(const Hit& h, float x, float) {
    switch (h.kind) {
    case HitKind::Close: DestroyWindow(m_hwnd); return;
    case HitKind::Minimize: ShowWindow(m_hwnd, SW_MINIMIZE); return;
    case HitKind::Tab: SelectTab(h.index); return;
    case HitKind::WizCard:
        m_wizChoice[m_wizStep] = h.index;
        Kick();
        return;
    case HitKind::WizNext: WizardNext(true); return;
    case HitKind::WizSkip: m_wizSkipped = true; WizardNext(true); return;
    case HitKind::WizBack:
        if (m_wizStep > 0) {
            --m_wizStep;
            m_wizSel.SetImmediate(static_cast<float>(m_wizChoice[m_wizStep]));
            m_page.SetImmediate(0.f);
            m_page.target = 1.f;
            Kick();
        }
        return;
    case HitKind::Search:
        m_searchFocus = true;
        Kick();
        return;
    case HitKind::Row: break;
    default: return;
    }
    if (h.index < 0 || h.index >= static_cast<int>(m_rows.size())) return;
    const Row r = m_rows[h.index];
    const int fi = r.field;
    const Field& f = kFields[fi];
    const D2D1_RECT_F c = ControlRect(r);
    switch (f.kind) {
    case Kind::Toggle:  // the whole row toggles, like Windows Settings
        m_settings->*f.b = !(m_settings->*f.b);
        Commit(fi, true);
        break;
    case Kind::Startup:
        Startup::SetEnabled(!m_startup);
        m_startup = Startup::IsEnabled();
        break;
    case Kind::Slider:
        if (x >= c.left - 12.f) {
            m_drag = fi;
            SetCapture(m_hwnd);
            SetSlider(fi, x, false);
        }
        break;
    case Kind::Choice: {
        const auto opts = Options(f.options);
        if (Segmented(f) || f.picture) {
            if (x < c.left || x > c.right) break;
            const int n = static_cast<int>(opts.size());
            const int sel = std::clamp(static_cast<int>((x - c.left) / ((c.right - c.left) / n)), 0, n - 1);
            if (sel != m_settings->*f.i) {
                m_settings->*f.i = sel;
                Commit(fi, true);
            }
            break;
        }
        HMENU menu = CreatePopupMenu();
        for (int k = 0; k < static_cast<int>(opts.size()); ++k)
            AppendMenuW(menu, MF_STRING | (k == m_settings->*f.i ? MF_CHECKED : 0), k + 1, L10n::Tr(opts[k].c_str()));
        const float s = m_dpi / 96.f;
        const float visualLeft = L10n::Rtl() ? kW - c.right : c.left;
        POINT pt{static_cast<LONG>(visualLeft * s), static_cast<LONG>((c.bottom + 4.f) * s)};
        ClientToScreen(m_hwnd, &pt);
        HWND self = m_hwnd;
        const UINT id = GlassMenu::Track(menu, TPM_RETURNCMD | TPM_LEFTALIGN | TPM_TOPALIGN, pt.x, pt.y, m_hwnd);
        DestroyMenu(menu);
        if (!IsWindow(self) || !m_hwnd) return;  // closed while the menu was open
        if (id > 0 && static_cast<int>(id) - 1 != m_settings->*f.i) {
            m_settings->*f.i = static_cast<int>(id) - 1;
            Commit(fi, true);
        }
        break;
    }
    case Kind::OpenFile:
        ShellExecuteW(m_hwnd, L"open", L"notepad.exe", m_settings->path.c_str(), nullptr, SW_SHOWNORMAL);
        break;
    case Kind::Buttons:
        if (const int b = ButtonAt(r, x); b >= 0) RunButton(f.action, b);
        return;
    default: break;
    }
    Kick();
}

int SettingsWindow::ButtonAt(const Row& r, float x) const {
    const Field& f = kFields[r.field];
    const D2D1_RECT_F c = ControlRect(r);
    const int n = static_cast<int>(Options(f.options).size());
    if (x < c.left || x > c.right || n <= 0) return -1;
    return std::clamp(static_cast<int>((x - c.left) / ((c.right - c.left) / n)), 0, n - 1);
}

// ---------------------------------------------------------------- presets, backup, setup

void SettingsWindow::RunButton(int action, int index) {
    if (action == 1) ApplyPreset(index);
    else if (action == 4) ApplyIslandLook(index);
    else if (action == 2 && index == 0) ExportSettings();
    else if (action == 2) ImportSettings();
    else if (action == 3) {
        m_wizStep = 0;
        m_wizSel.SetImmediate(static_cast<float>(m_wizChoice[0]));
        m_page.SetImmediate(0.f);
        m_page.target = 1.f;
        m_hover = m_press = {};
        Kick();
    }
}

void SettingsWindow::ApplyPreset(int preset) {
    struct KV { const wchar_t *section, *key, *value; };
    static const std::vector<KV> kPresets[5] = {
        // macOS style: notch, full menu bar instead of the taskbar, magnifying dock, Launchpad
        {{L"Island", L"Style", L"0"}, {L"Island", L"NotchLook", L"0"}, {L"TopBar", L"Style", L"1"},
         {L"Shell", L"ReplaceTaskbar", L"1"}, {L"Dock", L"Enabled", L"1"}, {L"Dock", L"Magnify", L"1.60"},
         {L"Dock", L"Hide", L"3"}, {L"Dock", L"IconTiles", L"1"}, {L"Launcher", L"Style", L"0"},
         {L"Glass", L"Native", L"1"}, {L"Glass", L"Liquid", L"0"}, {L"Pulse", L"Bar", L"1"}, {L"Weather", L"Enabled", L"1"}},
        // minimal notch: just the notch, Windows' taskbar stays
        {{L"Island", L"Style", L"0"}, {L"Island", L"NotchLook", L"0"}, {L"Island", L"IdleContent", L"0"},
         {L"TopBar", L"Style", L"0"}, {L"Shell", L"ReplaceTaskbar", L"0"}, {L"Dock", L"Enabled", L"0"},
         {L"Pulse", L"Bar", L"0"}, {L"Weather", L"Enabled", L"0"}, {L"Glass", L"Native", L"1"}, {L"Glass", L"Liquid", L"0"}},
        // gaming / zero overhead: nothing captured, nothing animated in the background, all hidden in games
        {{L"Glass", L"Liquid", L"0"}, {L"Glass", L"Native", L"1"}, {L"Performance", L"LiteMode", L"2"},
         {L"Performance", L"TrimWhenIdle", L"1"}, {L"Fullscreen", L"HideAll", L"1"}, {L"Dock", L"Previews", L"0"},
         {L"Dock", L"Hide", L"1"}, {L"Pulse", L"Bar", L"0"}, {L"Pulse", L"DockStats", L"0"}, {L"Island", L"MusicGlow", L"0"},
         {L"Activities", L"ReactiveBars", L"0"}, {L"Weather", L"Enabled", L"0"}},
        // Windows glass (Fluent): frosted floating pill with an accent edge and indicator bar, no top bar
        // and no dock: Windows' own taskbar keeps every app, the tray and the clock
        {{L"Island", L"Style", L"1"}, {L"Island", L"NotchLook", L"1"}, {L"TopBar", L"Style", L"0"},
         {L"Shell", L"ReplaceTaskbar", L"0"}, {L"Dock", L"Enabled", L"0"}, {L"Glass", L"Native", L"1"},
         {L"Glass", L"Liquid", L"0"}, {L"Appearance", L"Theme", L"0"}, {L"Appearance", L"Look", L"1"},
         {L"Appearance", L"Hairlines", L"1"}, {L"Appearance", L"Corners", L"2"}, {L"Shell", L"TaskbarButtons", L"1"}},
        // Sharp: square corners and 1 px hairlines instead of soft shadows; native blur, no capture.
        // Only the look changes: which surfaces are on stays as it is.
        {{L"Appearance", L"Corners", L"0"}, {L"Appearance", L"Hairlines", L"1"}, {L"Glass", L"Native", L"1"},
         {L"Glass", L"Liquid", L"0"}},
    };
    if (preset < 0 || preset > 4) return;
    for (const KV& kv : kPresets[preset]) IniWrite(kv.section, kv.key, kv.value, m_settings->path.c_str());
    Log(L"Settings: preset %d applied", preset);
    Reloaded();
}

// Island tab "Quick looks": only the island's appearance keys, nothing else changes.
void SettingsWindow::ApplyIslandLook(int look) {
    struct KV { const wchar_t *section, *key, *value; };
    static const std::vector<KV> kLooks[3] = {
        // Clean: a calm frosted pill, crisp corners, a fine outline, no extra effects
        {{L"Island", L"Style", L"1"}, {L"Island", L"NotchLook", L"1"}, {L"Appearance", L"Look", L"0"},
         {L"Appearance", L"Hairlines", L"1"}, {L"Appearance", L"Corners", L"1"}, {L"Island", L"Effects", L"0"}},
        // Fluent: the frosted pill with an accent edge and indicator bar, still calm
        {{L"Island", L"Style", L"1"}, {L"Island", L"NotchLook", L"1"}, {L"Appearance", L"Look", L"1"},
         {L"Appearance", L"Hairlines", L"1"}, {L"Appearance", L"Corners", L"2"}, {L"Island", L"Effects", L"0"}},
        // Notch: the original black cut-out with all its motion
        {{L"Island", L"Style", L"0"}, {L"Island", L"NotchLook", L"0"}, {L"Appearance", L"Look", L"0"},
         {L"Appearance", L"Hairlines", L"0"}, {L"Appearance", L"Corners", L"2"}, {L"Island", L"Effects", L"1"}},
    };
    if (look < 0 || look > 2) return;
    for (const KV& kv : kLooks[look]) IniWrite(kv.section, kv.key, kv.value, m_settings->path.c_str());
    Log(L"Settings: island look %d applied", look);
    Reloaded();
}

void SettingsWindow::Reloaded() {
    m_settings->Load();
    m_startup = Startup::IsEnabled();
    if (onChanged) onChanged();
    LayoutTab();
    Kick();
}

void SettingsWindow::ExportSettings() {
    wchar_t file[MAX_PATH] = L"GlassIsland.glassisland";
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"GlassIsland settings (*.glassisland)\0*.glassisland\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"glassisland";
    ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameW(&ofn)) return;
    if (CopyFileW(m_settings->path.c_str(), file, FALSE)) Log(L"Settings exported to %s", file);
    else MessageBoxW(m_hwnd, L10n::Tr(L"Couldn't save the file."), L"GlassIsland", MB_ICONWARNING);
}

void SettingsWindow::ImportSettings() {
    wchar_t file[MAX_PATH] = L"";
    OPENFILENAMEW ofn{sizeof(ofn)};
    ofn.hwndOwner = m_hwnd;
    ofn.lpstrFilter = L"GlassIsland settings (*.glassisland)\0*.glassisland\0All files\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&ofn)) return;
    // must look like a GlassIsland settings file: an INI with at least one of our sections
    wchar_t probe[8]{};
    bool ours = false;
    for (const wchar_t* sec : {L"Glass", L"Island", L"Dock", L"TopBar", L"Appearance"}) {
        wchar_t keys[64]{};
        if (GetPrivateProfileSectionW(sec, keys, 64, file) > 0) ours = true;
    }
    (void)probe;
    if (!ours) {
        MessageBoxW(m_hwnd, L10n::Tr(L"That isn't a GlassIsland settings file."), L"GlassIsland", MB_ICONWARNING);
        return;
    }
    // crash-safe swap, like every other settings write
    const std::wstring tmp = m_settings->path + L".tmp";
    if (!CopyFileW(file, tmp.c_str(), FALSE) ||
        !MoveFileExW(tmp.c_str(), m_settings->path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        MessageBoxW(m_hwnd, L10n::Tr(L"Couldn't load the file."), L"GlassIsland", MB_ICONWARNING);
        return;
    }
    Log(L"Settings imported from %s", file);
    Reloaded();
}

void SettingsWindow::SetSlider(int fi, float x, bool final) {
    const Field& f = kFields[fi];
    for (const Row& r : m_rows) {
        if (r.field != fi) continue;
        const D2D1_RECT_F c = ControlRect(r);
        const float t = std::clamp((x - c.left) / (c.right - c.left), 0.f, 1.f);
        float v = f.lo + t * (f.hi - f.lo);
        v = std::clamp(std::round(v / f.step) * f.step, f.lo, f.hi);
        const bool changed = std::fabs(v - m_settings->*f.f) > 1e-5f;
        m_settings->*f.f = v;
        if (changed || final) Commit(fi, final);
        break;
    }
    Kick();
}

void SettingsWindow::Commit(int fi, bool final) {
    const Field& f = kFields[fi];
    wchar_t text[32];
    if (f.kind == Kind::Choice) {
        swprintf_s(text, L"%d", m_settings->*f.i);
    } else if (f.kind == Kind::Toggle) {
        wcscpy_s(text, m_settings->*f.b ? L"1" : L"0");
    } else if (f.kind == Kind::Slider) {
        swprintf_s(text, L"%.2f", m_settings->*f.f);
        if (!final && !f.live) return;  // expensive: wait until the thumb is released
    } else {
        return;
    }
    if (final && f.section && f.key) IniWrite(f.section, f.key, text, m_settings->path.c_str());
    if (onChanged) onChanged();  // the real bar, dock and panels are the live preview
    if (final && f.kind != Kind::Slider) LayoutTab();  // options that depend on this one appear / go
}

bool SettingsWindow::Matches(const Field& f) const {
    auto has = [&](const wchar_t* s) {
        if (!s || !*s) return false;
        std::wstring t = L10n::Tr(s), q = m_query;
        CharLowerBuffW(t.data(), static_cast<DWORD>(t.size()));
        CharLowerBuffW(q.data(), static_cast<DWORD>(q.size()));
        return t.find(q) != std::wstring::npos;
    };
    return has(f.label) || has(f.help) || has(f.options);
}

void SettingsWindow::SetQuery(std::wstring q) {
    if (q == m_query) return;
    m_query = std::move(q);
    m_scroll.SetImmediate(0.f);
    m_hover = {};
    m_drag = -1;
    LayoutTab();
    Kick();
}

LRESULT CALLBACK SettingsWindow::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<SettingsWindow*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<SettingsWindow*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self && self->m_hwnd == hwnd ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT SettingsWindow::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    const float s = m_dpi / 96.f;
    auto dipX = [&](LPARAM l) { return L10n::MirrorX(static_cast<float>(GET_X_LPARAM(l)) / s, kW); };
    auto dipY = [&](LPARAM l) { return static_cast<float>(GET_Y_LPARAM(l)) / s; };
    switch (msg) {
    case WM_NCCALCSIZE:
        if (wp) return 0;  // no title bar or borders: the whole window is ours (DWM keeps shadow + corners)
        break;
    case WM_NCHITTEST: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ScreenToClient(m_hwnd, &pt);
        const float x = L10n::MirrorX(pt.x / s, kW), y = pt.y / s;
        if (y < kBtnH && x >= kW - 2 * kBtnW) return HTCLIENT;  // our caption buttons
        if (y < kTitleH && (x >= kSide || y < 80.f)) return HTCAPTION;
        if (x < kSide && y < kTabTop - 6.f) return HTCAPTION;
        return HTCLIENT;
    }
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        Kick();
        return 0;
    case WM_ERASEBKGND: return 1;
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const float x = dipX(lp), y = dipY(lp);
        m_mouse = {static_cast<LONG>(x), static_cast<LONG>(y)};
        if (m_drag >= 0) {
            SetSlider(m_drag, x, false);
            return 0;
        }
        m_hover = HitTest(x, y);
        Kick();  // hover highlight + the preview dock's magnification
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        m_hover = {};
        m_mouse = {-1, -1};
        Kick();
        return 0;
    case WM_LBUTTONDOWN:
        m_press = HitTest(dipX(lp), dipY(lp));
        if (m_press.kind != HitKind::Search && m_searchFocus) {
            m_searchFocus = false;
            Kick();
        }
        if (m_press.kind == HitKind::Row) Click(m_press, dipX(lp), dipY(lp));  // rows act on press (sliders drag)
        Kick();
        return 0;
    case WM_LBUTTONUP: {
        if (m_drag >= 0) {
            const int fi = m_drag;
            m_drag = -1;
            ReleaseCapture();
            SetSlider(fi, dipX(lp), true);
        } else {
            const Hit h = HitTest(dipX(lp), dipY(lp));
            if (h == m_press && h.kind != HitKind::Row) Click(h, dipX(lp), dipY(lp));
        }
        m_press = {};
        Kick();
        return 0;
    }
    case WM_CAPTURECHANGED:
        if (m_drag >= 0 && reinterpret_cast<HWND>(lp) != m_hwnd) {  // capture stolen mid-drag: keep the value
            const int fi = m_drag;
            m_drag = -1;
            Commit(fi, true);
        }
        return 0;
    case WM_CHAR:  // typing anywhere searches (like Windows Settings)
        if (m_wizStep < 0 && wp >= 0x20 && wp != 0x7F && GetKeyState(VK_CONTROL) >= 0 && m_query.size() < 40) {
            m_searchFocus = true;
            SetQuery(m_query + static_cast<wchar_t>(wp));
        }
        return 0;
    case WM_MOUSEWHEEL:
        ScrollBy(-static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / WHEEL_DELTA * 72.f);
        return 0;
    case WM_KEYDOWN: {
        const bool ctrl = GetKeyState(VK_CONTROL) < 0, shift = GetKeyState(VK_SHIFT) < 0;
        if (m_wizStep >= 0) {
            const bool rtl = L10n::Rtl();
            switch (wp) {
            case VK_ESCAPE: m_wizSkipped = true; WizardNext(true); return 0;  // skip: settings stay as they are
            case VK_RETURN: WizardNext(true); return 0;
            case VK_LEFT:
            case VK_RIGHT:
                m_wizChoice[0] = std::clamp(m_wizChoice[0] + ((wp == VK_RIGHT) != rtl ? 1 : -1), 0, 2);
                Kick();
                return 0;
            case VK_BACK:
                if (m_wizStep > 0) {
                    --m_wizStep;
                    m_wizSel.SetImmediate(static_cast<float>(m_wizChoice[m_wizStep]));
                    m_page.SetImmediate(0.f);
                    Kick();
                }
                return 0;
            }
            break;
        }
        if (ctrl && wp == 'F') {
            m_searchFocus = true;
            Kick();
            return 0;
        }
        if (m_searchFocus || !m_query.empty()) {
            if (wp == VK_ESCAPE) {  // first Esc clears the search, the next one closes
                m_searchFocus = false;
                SetQuery(L"");
                return 0;
            }
            if (wp == VK_BACK && !m_query.empty()) {
                SetQuery(ctrl ? std::wstring() : m_query.substr(0, m_query.size() - 1));
                return 0;
            }
        }
        switch (wp) {
        case VK_ESCAPE: DestroyWindow(m_hwnd); return 0;
        case VK_TAB:
            if (ctrl) SelectTab(m_tab + (shift ? -1 : 1));
            return 0;
        case VK_UP: SelectTab(m_tab - 1); return 0;
        case VK_DOWN: SelectTab(m_tab + 1); return 0;
        case VK_PRIOR: ScrollBy(-(kH - kContentTop) * 0.8f); return 0;
        case VK_NEXT: ScrollBy((kH - kContentTop) * 0.8f); return 0;
        case VK_HOME: ScrollBy(-1e6f); return 0;
        case VK_END: ScrollBy(1e6f); return 0;
        }
        break;
    }
    case WM_DPICHANGED: {
        m_dpi = static_cast<float>(HIWORD(wp));
        const RECT* r = reinterpret_cast<const RECT*>(lp);
        SetWindowPos(m_hwnd, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        return 0;
    }
    case WM_SIZE:
        if (m_renderer && LOWORD(lp) && HIWORD(lp)) {
            m_renderer->Resize(LOWORD(lp), HIWORD(lp));
            Kick();
        }
        return 0;
    case WM_SETTINGCHANGE:
        if (lp && lstrcmpiW(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0) Refresh();
        break;
    case WM_CLOSE: DestroyWindow(m_hwnd); return 0;
    case WM_DESTROY:
            m_brush.Reset();
        for (IDWriteTextFormat** f : {m_fApp.ReleaseAndGetAddressOf(), m_fTitle.ReleaseAndGetAddressOf(),
                                      m_fBody.ReleaseAndGetAddressOf(), m_fSmall.ReleaseAndGetAddressOf(),
                                      m_fSmallR.ReleaseAndGetAddressOf(), m_fGroup.ReleaseAndGetAddressOf(),
                                      m_fGlyph.ReleaseAndGetAddressOf(), m_fGlyphS.ReleaseAndGetAddressOf(),
                                      m_fSeg.ReleaseAndGetAddressOf()})
            (void)f;  // ReleaseAndGetAddressOf already released them
        m_renderer.reset();
        m_animating = false;
        m_drag = -1;
        m_hwnd = nullptr;
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- animation

void SettingsWindow::Kick() {
    if (!m_hwnd || m_animating) return;
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

void SettingsWindow::Tick() {
    if (!m_hwnd || !m_renderer) {
        m_animating = false;
        return;
    }
    LARGE_INTEGER now;
    now = FrameClock::Time();
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f) * std::max(0.25f, m_settings->animationSpeed);
    if (Theme::g_light != m_lastLight) ApplyFrameTheme();

    // controls follow the settings, whoever changed them (this window, the tray menu, the control center)
    bool settled = true;
    for (int i = 0; i < kFieldCount; ++i) {
        const Field& f = kFields[i];
        Spring& sp = m_anim[i];
        if (f.kind == Kind::Toggle) sp.target = m_settings->*f.b ? 1.f : 0.f;
        else if (f.kind == Kind::Startup) sp.target = m_startup ? 1.f : 0.f;
        else if (f.kind == Kind::Choice) sp.target = static_cast<float>(m_settings->*f.i);
        else if (f.kind == Kind::Slider) sp.target = (m_settings->*f.f - f.lo) / (f.hi - f.lo);
        else continue;
        if (m_drag == i) sp.Snap();  // the thumb stays under the cursor
        sp.Step(dt);
        settled = settled && sp.Settled();
    }
    if (m_wizStep >= 0) m_wizSel.target = static_cast<float>(m_wizChoice[m_wizStep]);
    for (Spring* sp : {&m_tabY, &m_scroll, &m_page, &m_wizSel}) {
        sp->Step(dt);
        settled = settled && sp->Settled();
    }
    Render();
    if (settled) m_animating = false;
}

// ---------------------------------------------------------------- drawing

void SettingsWindow::Fill(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c) {
    m_brush->SetColor(c);
    if (radius > 0) m_ctx->FillRoundedRectangle(Theme::Round({r, radius, radius}), m_brush.Get());
    else m_ctx->FillRectangle(r, m_brush.Get());
}

void SettingsWindow::Stroke(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c, float w) {
    m_brush->SetColor(c);
    m_ctx->DrawRoundedRectangle(Theme::Round({r, radius, radius}), m_brush.Get(), w);
}

void SettingsWindow::Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& r, D2D1_COLOR_F c) {
    if (s.empty() || !f) return;
    m_brush->SetColor(c);
    L10n::DrawText(m_ctx, s.c_str(), static_cast<UINT32>(s.size()), f, r, m_brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void SettingsWindow::Glyph(wchar_t g, const D2D1_RECT_F& r, D2D1_COLOR_F c, IDWriteTextFormat* f) {
    m_brush->SetColor(c);
    L10n::DrawText(m_ctx, &g, 1, f ? f : m_fGlyph.Get(), r, m_brush.Get());
}

void SettingsWindow::Render() {
    ID2D1DeviceContext* ctx = m_renderer->BeginDraw(m_dpi, true);
    if (!ctx) return;
    m_ctx = ctx;
    ctx->SetTransform(L10n::Frame(D2D1::Matrix3x2F::Identity(), kW));  // right-to-left: mirrored
    if (!m_brush || m_gen != m_renderer->Generation()) {
        m_brush.Reset();
        ctx->CreateSolidColorBrush(Ink(1.f), &m_brush);
        m_gen = m_renderer->Generation();
    }
    if (!m_brush) {
        m_renderer->EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    const bool light = Theme::g_light;
    // window tint over the acrylic backdrop (opaque when Windows' transparency effects are off)
    const float tint = m_opaque ? 1.f : (light ? 0.55f : 0.62f);
    Fill({0, 0, kW, kH}, 0, Theme::Card(tint));
    if (m_wizStep >= 0) {
        DrawWizard(std::clamp(m_page.value, 0.f, 1.f));
        m_renderer->EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    Fill({0, 0, kSide, kH}, 0, Ink(light ? 0.025f : 0.03f));

    // caption buttons
    const bool hClose = m_hover.kind == HitKind::Close, hMin = m_hover.kind == HitKind::Minimize;
    if (hClose) Fill({kW - kBtnW, 0, kW, kBtnH}, 0, D2D1::ColorF(0.77f, 0.17f, 0.12f, 1.f));
    if (hMin) Fill({kW - 2 * kBtnW, 0, kW - kBtnW, kBtnH}, 0, Ink(0.07f));
    Glyph(0xE8BB, {kW - kBtnW, 0, kW, kBtnH}, hClose ? D2D1::ColorF(1, 1, 1, 1) : Ink(0.85f), m_fGlyphS.Get());
    Glyph(0xE921, {kW - 2 * kBtnW, 0, kW - kBtnW, kBtnH}, Ink(0.85f), m_fGlyphS.Get());

    // sidebar: the app's mark (a tiny island) and name
    Fill({24.f, 31.f, 60.f, 43.f}, 6.f, D2D1::ColorF(0.02f, 0.02f, 0.03f, 1.f));
    if (!light) Stroke({24.f, 31.f, 60.f, 43.f}, 6.f, Ink(0.15f), 0.8f);
    m_brush->SetColor(D2D1::ColorF(0.2f, 0.84f, 0.35f, 1.f));
    ctx->FillEllipse({{52.f, 37.f}, 2.f, 2.f}, m_brush.Get());
    Text(L"GlassIsland", m_fApp.Get(), {70.f, 20.f, kSide, 42.f}, Ink(0.95f));
    Text(L"Settings", m_fSmall.Get(), {70.f, 40.f, kSide, 56.f}, Ink(0.55f));

    // sidebar: tabs with a gliding selection
    const float selTop = m_tabY.value;
    Fill({10.f, selTop, kSide - 10.f, selTop + kTabH - 4.f}, 7.f, Theme::Accent(light ? 0.22f : 0.34f));
    const float barH = 16.f;
    Fill({10.f, selTop + (kTabH - 4.f - barH) / 2, 13.f, selTop + (kTabH - 4.f + barH) / 2}, 1.5f, kBlue);
    for (int t = 0; t < kTabCount; ++t) {
        const float top = kTabTop + t * kTabH;
        if (m_hover.kind == HitKind::Tab && m_hover.index == t && t != m_tab)
            Fill({10.f, top, kSide - 10.f, top + kTabH - 4.f}, 7.f, Ink(0.04f));
        Glyph(kTabs[t].glyph, {22.f, top, 50.f, top + kTabH - 4.f}, Ink(t == m_tab ? 0.95f : 0.75f));
        Text(kTabs[t].name, m_fBody.Get(), {58.f, top, kSide - 14.f, top + kTabH - 4.f}, Ink(t == m_tab ? 0.97f : 0.8f));
    }
    Text(L"Changes apply instantly", m_fSmall.Get(), {24.f, kH - 44.f, kSide, kH - 20.f}, Ink(0.42f));

    // page
    const float pa = std::clamp(m_page.value, 0.f, 1.f);
    Text(m_query.empty() ? std::wstring(kTabs[m_tab].name) : std::wstring(L"Search"), m_fTitle.Get(),
         {kSide + kPadX, 18.f, kSearchRc.left - 12.f, 66.f}, Ink(0.97f * pa));
    {  // the search box
        const bool hot = m_hover.kind == HitKind::Search;
        Fill(kSearchRc, 8.f, Ink((m_searchFocus ? 0.1f : hot ? 0.08f : 0.06f)));
        Stroke(kSearchRc, 8.f, m_searchFocus ? kBlue : Ink(0.08f), m_searchFocus ? 1.5f : 0.8f);
        Glyph(0xE721, {kSearchRc.left + 6.f, kSearchRc.top, kSearchRc.left + 30.f, kSearchRc.bottom}, Ink(0.6f), m_fGlyphS.Get());
        const D2D1_RECT_F tr{kSearchRc.left + 34.f, kSearchRc.top, kSearchRc.right - 8.f, kSearchRc.bottom};
        if (m_query.empty()) {
            Text(L"Search settings", m_fSmall.Get(), tr, Ink(0.45f));
        } else {
            Text(m_query, m_fBody.Get(), tr, Ink(0.95f));
        }
        if (m_searchFocus) {  // caret after the text
            float cx = tr.left;
            ComPtr<IDWriteTextLayout> lay;
            ComPtr<IDWriteFactory> dw;
            if (!m_query.empty() &&
                SUCCEEDED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dw.GetAddressOf()))) &&
                SUCCEEDED(dw->CreateTextLayout(m_query.c_str(), static_cast<UINT32>(m_query.size()), m_fBody.Get(), 400.f, 30.f, &lay))) {
                DWRITE_TEXT_METRICS tm{};
                lay->GetMetrics(&tm);
                cx += tm.widthIncludingTrailingWhitespace;
            }
            Fill({cx + 1.f, kSearchRc.top + 8.f, cx + 2.5f, kSearchRc.bottom - 8.f}, 0, Ink(0.85f));
        }
    }
    if (!m_query.empty() && m_rows.empty())
        Text(L"No settings match", m_fBody.Get(), {kSide + kPadX + 4.f, kContentTop, kW - kPadX, kContentTop + 40.f}, Ink(0.5f * pa));
    ctx->PushAxisAlignedClip({kSide, kContentTop - 10.f, kW, kH}, D2D1_ANTIALIAS_MODE_ALIASED);
    // cards: one rounded rectangle behind each run of rows
    for (size_t i = 0; i < m_rows.size(); ++i) {
        if (!m_rows[i].first) continue;
        size_t j = i;
        while (j + 1 < m_rows.size() && !m_rows[j].last) ++j;
        const float top = RowTop(m_rows[i]), bottom = RowTop(m_rows[j]) + m_rows[j].h;
        if (bottom < kContentTop - 10.f || top > kH) continue;
        const D2D1_RECT_F card{kSide + kPadX, top, kW - kPadX, bottom};
        Fill(card, kCardR, Ink((light ? 0.045f : 0.055f) * pa));
        Stroke(card, kCardR, Ink((light ? 0.06f : 0.05f) * pa), 0.8f);
    }
    for (const Row& r : m_rows) {
        const float top = RowTop(r);
        if (top > kH || top + r.h < kContentTop - 10.f) continue;
        DrawRow(r, top, pa);
    }
    ctx->PopAxisAlignedClip();
    // scroll indicator
    if (MaxScroll() > 0.f) {
        const float view = kH - kContentTop, track = view - 16.f;
        const float h = std::max(30.f, track * view / m_contentH);
        const float y = kContentTop + 8.f + (track - h) * std::clamp(m_scroll.value / MaxScroll(), 0.f, 1.f);
        Fill({kW - 8.f, y, kW - 5.f, y + h}, 1.5f, Ink(0.22f));
    }
    m_renderer->EndDrawAndPresent();
    m_ctx = nullptr;
}

void SettingsWindow::DrawRow(const Row& r, float top, float a) {
    const float left = kSide + kPadX, right = kW - kPadX;
    if (r.field < 0) {  // search results: the tab they're on
        Text(kTabs[-1 - r.field].name, m_fGroup.Get(), {left + 2.f, top, right, top + r.h}, Ink(0.8f * a));
        return;
    }
    const Field& f = kFields[r.field];
    if (f.kind == Kind::Header) {
        Text(f.label, m_fGroup.Get(), {left + 2.f, top, right, top + r.h}, Ink(0.8f * a));
        return;
    }
    if (f.kind == Kind::Preview) {
        DrawPreview({left, top, right, top + r.h - 6.f}, a);
        return;
    }
    const bool hover = m_hover.kind == HitKind::Row && m_hover.index >= 0 &&
                       m_hover.index < static_cast<int>(m_rows.size()) && m_rows[m_hover.index].field == r.field;
    if (hover) Fill({left + 3.f, top + 3.f, right - 3.f, top + r.h - 3.f}, kCardR - 3.f, Ink(0.03f * a));
    if (!r.first) Fill({left + 16.f, top, right - 16.f, top + 1.f}, 0, Ink(0.07f * a));

    const float tx = left + 18.f;
    if (f.picture || (f.kind == Kind::Buttons && Options(f.options).size() > 2)) {  // label and help above a full-width row
        Text(f.label, m_fBody.Get(), {tx, top + 10.f, right - 18.f, top + 34.f}, Ink(0.95f * a));
        if (f.help) Text(f.help, m_fSmall.Get(), {tx, top + 34.f, right - 18.f, top + 54.f}, Ink(0.55f * a));
    } else if (f.help) {
        Text(f.label, m_fBody.Get(), {tx, top + 9.f, right - 270.f, top + r.h / 2 + 2.f}, Ink(0.95f * a));
        Text(f.help, m_fSmall.Get(), {tx, top + r.h / 2 + 1.f, right - 250.f, top + r.h - 9.f}, Ink(0.55f * a));
    } else {
        Text(f.label, m_fBody.Get(), {tx, top, right - 270.f, top + r.h}, Ink(0.95f * a));
    }

    const D2D1_RECT_F c = ControlRect(r);
    const float cy = (c.top + c.bottom) / 2;
    const Spring& sp = m_anim[r.field];
    if (f.picture) {  // picture tiles: a sketch of each option with its name under it
        const auto opts = Options(f.options);
        const int n = static_cast<int>(opts.size());
        const float tw = (c.right - c.left) / n;
        const int hot = hover ? std::clamp(static_cast<int>((static_cast<float>(m_mouse.x) - c.left) / tw), -1, n - 1) : -1;
        const int sel = f.kind == Kind::Choice ? m_settings->*f.i : -1;
        for (int k = 0; k < n; ++k) {
            const D2D1_RECT_F t{c.left + k * tw + (k ? 5.f : 0.f), c.top, c.left + (k + 1) * tw - (k + 1 < n ? 5.f : 0.f), c.bottom};
            const D2D1_RECT_F pic{t.left + 6.f, t.top + 6.f, t.right - 6.f, t.bottom - 26.f};
            Fill(t, 9.f, Ink((hot == k ? 0.09f : 0.05f) * a));
            DrawPicture(f.picture, k, pic, a);
            if (k == sel) Stroke({t.left + 1.f, t.top + 1.f, t.right - 1.f, t.bottom - 1.f}, 9.f, WithA(kBlue, a), 2.f);
            else Stroke(t, 9.f, Ink(0.08f * a), 0.8f);
            Text(opts[k], m_fSeg.Get(), {t.left, t.bottom - 26.f, t.right, t.bottom - 4.f}, Ink((k == sel ? 1.f : 0.8f) * a));
        }
        return;
    }
    switch (f.kind) {
    case Kind::Toggle:
    case Kind::Startup: {
        const float t = std::clamp(sp.value, 0.f, 1.f), h = c.bottom - c.top, rad = h / 2;
        const D2D1_COLOR_F off = Ink(Theme::g_light ? 0.16f : 0.2f), on = kBlue;
        const D2D1_COLOR_F mix{off.r + (on.r - off.r) * t, off.g + (on.g - off.g) * t, off.b + (on.b - off.b) * t,
                               (off.a + (on.a - off.a) * t) * a};
        Fill(c, rad, mix);
        const float kr = rad - 3.f, kx = c.left + rad + (c.right - c.left - 2 * rad) * sp.value;
        m_brush->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, a));
        m_ctx->FillEllipse({{kx, cy}, kr, kr}, m_brush.Get());
        break;
    }
    case Kind::Slider: {
        const float t = std::clamp(sp.value, 0.f, 1.f);
        Fill({c.left, cy - 2.f, c.right, cy + 2.f}, 2.f, Ink(0.16f * a));
        const float tx2 = c.left + (c.right - c.left) * t;
        Fill({c.left, cy - 2.f, tx2, cy + 2.f}, 2.f, WithA(kBlue, a));
        m_brush->SetColor(Theme::g_light ? D2D1::ColorF(1.f, 1.f, 1.f, a) : D2D1::ColorF(0.27f, 0.27f, 0.3f, a));
        m_ctx->FillEllipse({{tx2, cy}, 10.f, 10.f}, m_brush.Get());
        m_brush->SetColor(Ink(0.12f * a));
        m_ctx->DrawEllipse({{tx2, cy}, 10.f, 10.f}, m_brush.Get(), 1.f);
        m_brush->SetColor(WithA(kBlue, a));
        const float inner = m_drag == r.field ? 7.f : (hover ? 6.f : 5.f);
        m_ctx->FillEllipse({{tx2, cy}, inner, inner}, m_brush.Get());
        wchar_t text[32];
        swprintf_s(text, f.fmt, m_settings->*f.f * f.display);
        Text(text, m_fSmallR.Get(), {c.left - 90.f, c.top, c.left - 16.f, c.bottom}, Ink(0.7f * a));
        break;
    }
    case Kind::Choice: {
        const auto opts = Options(f.options);
        if (Segmented(f)) {
            const int n = static_cast<int>(opts.size());
            const float segW = (c.right - c.left) / n;
            Fill(c, 8.f, Ink((Theme::g_light ? 0.07f : 0.08f) * a));
            const float sx = c.left + segW * std::clamp(sp.value, 0.f, static_cast<float>(n - 1));
            const D2D1_RECT_F pill{sx + 3.f, c.top + 3.f, sx + segW - 3.f, c.bottom - 3.f};
            Fill(pill, 6.f, Theme::g_light ? D2D1::ColorF(1.f, 1.f, 1.f, a) : D2D1::ColorF(0.3f, 0.3f, 0.34f, a));
            if (Theme::g_light) Stroke(pill, 6.f, Ink(0.08f * a), 0.8f);
            for (int k = 0; k < n; ++k) {
                const bool sel = k == m_settings->*f.i;
                Text(opts[k], m_fSeg.Get(), {c.left + k * segW, c.top, c.left + (k + 1) * segW, c.bottom},
                     Ink((sel ? 1.f : 0.7f) * a));
            }
        } else {
            Fill(c, 7.f, Ink((hover ? 0.1f : 0.07f) * a));
            Stroke(c, 7.f, Ink(0.08f * a), 0.8f);
            const int sel = std::clamp(m_settings->*f.i, 0, static_cast<int>(opts.size()) - 1);
            Text(opts[sel], m_fBody.Get(), {c.left + 12.f, c.top, c.right - 30.f, c.bottom}, Ink(0.92f * a));
            Glyph(0xE70D, {c.right - 30.f, c.top, c.right - 6.f, c.bottom}, Ink(0.7f * a), m_fGlyphS.Get());
        }
        break;
    }
    case Kind::OpenFile:
        Fill(c, 7.f, Ink((hover ? 0.1f : 0.07f) * a));
        Stroke(c, 7.f, Ink(0.08f * a), 0.8f);
        Text(L"Open", m_fSeg.Get(), c, Ink(0.92f * a));
        break;
    case Kind::Buttons: {
        const auto opts = Options(f.options);
        const int n = static_cast<int>(opts.size());
        const float bw = (c.right - c.left) / n;
        const int hot = hover ? ButtonAt(r, static_cast<float>(m_mouse.x)) : -1;
        for (int k = 0; k < n; ++k) {
            const D2D1_RECT_F b{c.left + k * bw + (k ? 4.f : 0.f), c.top, c.left + (k + 1) * bw - (k + 1 < n ? 4.f : 0.f), c.bottom};
            const bool pressed = hot == k && m_press.kind == HitKind::Row && GetKeyState(VK_LBUTTON) < 0;
            Fill(b, 7.f, Ink((pressed ? 0.14f : hot == k ? 0.1f : 0.07f) * a));
            Stroke(b, 7.f, Ink(0.08f * a), 0.8f);
            Text(opts[k], m_fSeg.Get(), b, Ink(0.92f * a));
        }
        break;
    }
    default: break;
    }
}

// Sketches for picture choices: a little screen (top edge, bottom edge) with the option's shape.
void SettingsWindow::DrawPicture(int id, int opt, const D2D1_RECT_F& r, float a) {
    const bool light = Theme::g_light;
    const D2D1_COLOR_F screen = light ? D2D1::ColorF(0.80f, 0.85f, 0.92f, a) : D2D1::ColorF(0.16f, 0.19f, 0.26f, a);
    const D2D1_COLOR_F glass = light ? D2D1::ColorF(0.98f, 0.98f, 1.f, 0.95f * a) : D2D1::ColorF(0.07f, 0.08f, 0.10f, 0.95f * a);
    const D2D1_COLOR_F accent = WithA(kBlue, a), dim = Ink(0.35f * a), faint = Ink(0.18f * a);
    Fill(r, 6.f, screen);
    const float w = r.right - r.left, h = r.bottom - r.top, cx = (r.left + r.right) / 2;
    auto dot = [&](float x, float y, float rad, D2D1_COLOR_F c) {
        m_brush->SetColor(c);
        m_ctx->FillEllipse({{x, y}, rad, rad}, m_brush.Get());
    };
    switch (id) {
    case 1:    // quick looks: Clean | Fluent | Notch
    case 3: {  // island style: Notch | Floating
        const bool notch = (id == 1 && opt == 2) || (id == 3 && opt == 0);
        if (notch) {
            Fill({cx - w * 0.2f, r.top, cx + w * 0.2f, r.top + h * 0.2f}, 6.f, D2D1::ColorF(0, 0, 0, a));
            Fill({cx - w * 0.2f, r.top, cx + w * 0.2f, r.top + 6.f}, 0, D2D1::ColorF(0, 0, 0, a));  // square top: grows from the edge
        } else {
            const D2D1_RECT_F pill{cx - w * 0.22f, r.top + 6.f, cx + w * 0.22f, r.top + 6.f + h * 0.18f};
            Fill(pill, h * 0.09f, glass);
            if (id == 1 && opt == 1) {  // Fluent: accent edge and an indicator bar
                Stroke(pill, h * 0.09f, accent, 1.5f);
                Fill({cx - w * 0.06f, pill.bottom - 3.f, cx + w * 0.06f, pill.bottom - 1.5f}, 1.f, accent);
            }
        }
        dot(cx + w * 0.12f, r.top + (notch ? h * 0.1f : 6.f + h * 0.09f), 1.6f, WithA(D2D1::ColorF(0.2f, 0.84f, 0.35f), a));
        break;
    }
    case 2: {  // launcher: Launchpad | Panel | Spotlight | Orbit
        if (opt == 0) {  // a full-screen grid of apps
            Fill(r, 6.f, Ink(0.12f * a));
            for (int y = 0; y < 3; ++y)
                for (int x = 0; x < 5; ++x)
                    Fill({r.left + w * (0.12f + x * 0.16f), r.top + h * (0.18f + y * 0.24f), r.left + w * (0.12f + x * 0.16f) + w * 0.08f,
                          r.top + h * (0.18f + y * 0.24f) + w * 0.08f}, 2.f, dim);
        } else if (opt == 1) {  // a centred panel above the taskbar
            const D2D1_RECT_F p{cx - w * 0.28f, r.top + h * 0.18f, cx + w * 0.28f, r.bottom - h * 0.14f};
            Fill(p, 5.f, glass);
            Fill({p.left + 6.f, p.top + 5.f, p.right - 6.f, p.top + 10.f}, 2.5f, faint);
            for (int y = 0; y < 2; ++y)
                for (int x = 0; x < 4; ++x)
                    Fill({p.left + 8.f + x * (p.right - p.left - 16.f) / 4, p.top + 16.f + y * 13.f,
                          p.left + 16.f + x * (p.right - p.left - 16.f) / 4, p.top + 24.f + y * 13.f}, 2.f, dim);
        } else if (opt == 2) {  // a search bar, results under it
            const D2D1_RECT_F bar{cx - w * 0.34f, r.top + h * 0.22f, cx + w * 0.34f, r.top + h * 0.22f + 12.f};
            Fill(bar, 6.f, glass);
            dot(bar.left + 8.f, (bar.top + bar.bottom) / 2, 2.f, dim);
            Fill({bar.left, bar.bottom + 3.f, bar.right, bar.bottom + 24.f}, 5.f, WithA(glass, 0.8f * a));
            Fill({bar.left + 6.f, bar.bottom + 8.f, bar.left + w * 0.4f, bar.bottom + 11.f}, 1.5f, accent);
            Fill({bar.left + 6.f, bar.bottom + 16.f, bar.left + w * 0.3f, bar.bottom + 19.f}, 1.5f, faint);
        } else {  // Orbit: a small card above the Start button, apps in a ring
            Fill({r.left, r.bottom - 8.f, r.right, r.bottom}, 0, WithA(glass, 0.7f * a));
            dot(cx - w * 0.32f, r.bottom - 4.f, 2.2f, accent);
            const D2D1_RECT_F card{cx - w * 0.42f, r.top + h * 0.12f, cx - w * 0.02f, r.bottom - 12.f};
            Fill(card, 6.f, glass);
            const float ox = (card.left + card.right) / 2, oy = (card.top + card.bottom) / 2, rr = std::min(card.right - card.left, card.bottom - card.top) * 0.32f;
            for (int i = 0; i < 8; ++i) {
                const float ang = 6.2831853f * i / 8;
                dot(ox + rr * std::sin(ang), oy - rr * std::cos(ang), 2.2f, dim);
            }
            dot(ox, oy, 3.f, accent);
        }
        break;
    }
    case 4: {  // dock look: Classic | Fluent
        const D2D1_RECT_F dock{cx - w * 0.4f, r.bottom - h * 0.34f, cx + w * 0.4f, r.bottom - 6.f};
        Fill(dock, 6.f, glass);
        const int n = 6;
        const float slot = (dock.right - dock.left - 8.f) / n, base = slot * 0.62f;
        for (int i = 0; i < n; ++i) {
            const float mx = dock.left + 4.f + slot * (i + 0.5f);
            float s = base;
            if (opt == 0) s *= i == 2 ? 1.5f : (i == 1 || i == 3) ? 1.2f : 1.f;  // magnified under the pointer
            const float bottom = dock.bottom - 5.f;
            if (opt == 1 && i == 2) Fill({mx - slot * 0.46f, dock.top + 2.f, mx + slot * 0.46f, dock.bottom - 2.f}, 4.f, Ink(0.12f * a));
            Fill({mx - s / 2, bottom - s, mx + s / 2, bottom}, 2.5f, i == 2 ? accent : dim);
            if (opt == 1 && i == 2) Fill({mx - 3.f, dock.bottom - 3.f, mx + 3.f, dock.bottom - 1.5f}, 1.f, accent);
            if (opt == 0 && i == 4) dot(mx, dock.bottom - 2.5f, 1.2f, Ink(0.7f * a));
        }
        break;
    }
    default: break;
    }
}

// A miniature desktop drawn with the current theme, tint, opacity, island size,
// icon size and magnification; hovering its dock plays the magnification wave.
void SettingsWindow::DrawPreview(const D2D1_RECT_F& r, float a) {
    const bool light = Theme::g_light;
    const float w = r.right - r.left, h = r.bottom - r.top;
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    m_gpu->D2DFactory()->CreateRoundedRectangleGeometry(Theme::Round({r, 12.f, 12.f}), &clip);
    if (!clip) return;
    m_ctx->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), clip.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            D2D1::IdentityMatrix(), a),
                     nullptr);
    // wallpaper
    {
        D2D1_GRADIENT_STOP stops[] = {
            {0.f, light ? D2D1::ColorF(0.80f, 0.85f, 0.98f, 1.f) : D2D1::ColorF(0.07f, 0.06f, 0.16f, 1.f)},
            {1.f, light ? D2D1::ColorF(0.98f, 0.82f, 0.88f, 1.f) : D2D1::ColorF(0.30f, 0.08f, 0.26f, 1.f)}};
        ComPtr<ID2D1GradientStopCollection> coll;
        ComPtr<ID2D1LinearGradientBrush> lin;
        m_ctx->CreateGradientStopCollection(stops, 2, &coll);
        if (coll)
            m_ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({r.left, r.top}, {r.right, r.bottom}),
                                             coll.Get(), &lin);
        if (lin) m_ctx->FillRectangle(r, lin.Get());
        const D2D1_COLOR_F blob[2] = {light ? D2D1::ColorF(1.f, 0.6f, 0.75f, 0.8f) : D2D1::ColorF(0.95f, 0.2f, 0.45f, 0.75f),
                                      light ? D2D1::ColorF(0.55f, 0.7f, 1.f, 0.8f) : D2D1::ColorF(0.35f, 0.3f, 0.95f, 0.6f)};
        const D2D1_POINT_2F at[2] = {{r.left + w * 0.28f, r.top + h * 0.62f}, {r.left + w * 0.78f, r.top + h * 0.35f}};
        for (int i = 0; i < 2; ++i) {
            D2D1_GRADIENT_STOP st[] = {{0.f, blob[i]}, {1.f, {blob[i].r, blob[i].g, blob[i].b, 0.f}}};
            ComPtr<ID2D1GradientStopCollection> c2;
            ComPtr<ID2D1RadialGradientBrush> rad;
            m_ctx->CreateGradientStopCollection(st, 2, &c2);
            if (c2)
                m_ctx->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties(at[i], {0, 0}, w * 0.3f, h * 0.55f),
                                                 c2.Get(), &rad);
            if (rad) m_ctx->FillEllipse({at[i], w * 0.3f, h * 0.55f}, rad.Get());
        }
    }
    // glass colour, roughly as the real windows draw it
    const Settings& st = *m_settings;
    D2D1_COLOR_F glass;
    if (st.liquid) {
        const float k = light ? 0.35f + 0.5f * st.darkness : 0.25f + 0.6f * st.darkness;
        glass = light ? D2D1::ColorF(0.97f, 0.97f, 0.98f, k) : D2D1::ColorF(0.02f, 0.02f, 0.03f, k);
    } else {
        glass = Theme::Card(st.glassOpacity);
    }
    const D2D1_COLOR_F rim = D2D1::ColorF(1.f, 1.f, 1.f, st.liquid ? 0.18f + 0.12f * st.refraction : 0.08f);
    // top bar
    const D2D1_RECT_F bar{r.left, r.top, r.right, r.top + 20.f};
    Fill(bar, 0, glass);
    Fill({bar.left, bar.bottom - 1.f, bar.right, bar.bottom}, 0, Ink(0.08f));
    for (int i = 0; i < 4; ++i)  // launcher glyph
        Fill({bar.left + 10.f + (i % 2) * 5.f, bar.top + 6.f + (i / 2) * 5.f, bar.left + 13.5f + (i % 2) * 5.f,
              bar.top + 9.5f + (i / 2) * 5.f},
             1.f, Ink(0.85f));
    Text(L"Wed 9 Dec   9:41", m_fSmallR.Get(), {bar.right - 160.f, bar.top, bar.right - 10.f, bar.bottom}, Ink(0.9f));
    for (int i = 0; i < 3; ++i)
        Fill({bar.right - 210.f + i * 12.f, bar.top + 7.f, bar.right - 203.f + i * 12.f, bar.top + 13.f}, 2.f, Ink(0.6f));
    // island: dark in both themes
    const float iw = st.islandSize == 2 ? 96.f : st.islandSize == 1 ? 82.f : 70.f;
    Fill({r.left + w / 2 - iw / 2, r.top + 3.f, r.left + w / 2 + iw / 2, r.top + 17.f}, 7.f,
         D2D1::ColorF(0.02f, 0.02f, 0.03f, 1.f));
    // a window
    const D2D1_RECT_F win{r.left + w * 0.18f, r.top + 38.f, r.left + w * 0.62f, r.top + h - 62.f};
    Fill(win, 6.f, light ? D2D1::ColorF(1.f, 1.f, 1.f, 0.92f) : D2D1::ColorF(0.13f, 0.13f, 0.15f, 0.95f));
    Fill({win.left, win.top, win.right, win.top + 14.f}, 6.f, Ink(0.05f));
    for (int i = 0; i < 3; ++i)
        Fill({win.left + 14.f, win.top + 26.f + i * 12.f, win.left + 14.f + (win.right - win.left) * (0.7f - i * 0.15f),
              win.top + 31.f + i * 12.f},
             2.5f, Ink(0.12f));
    // dock: icon size and magnification (the wave follows the cursor over the preview)
    if (st.dockEnabled) {
        const D2D1_COLOR_F icons[] = {{0.25f, 0.55f, 1.f, 1.f},  {1.f, 0.78f, 0.2f, 1.f},   {0.2f, 0.78f, 0.45f, 1.f},
                                      {0.95f, 0.3f, 0.35f, 1.f}, {0.62f, 0.4f, 0.95f, 1.f}, {0.2f, 0.75f, 0.9f, 1.f},
                                      {1.f, 0.52f, 0.2f, 1.f},   {0.85f, 0.85f, 0.9f, 1.f}};
        constexpr int n = static_cast<int>(ARRAYSIZE(icons));
        const float base = std::clamp(st.dockIconSize * 0.45f, 13.f, 32.f), gap = 5.f;
        const float rowW = n * base + (n - 1) * gap, x0 = r.left + (w - rowW) / 2;
        const bool over = m_mouse.y >= r.bottom - 60.f && m_mouse.y <= r.bottom && m_mouse.x >= r.left &&
                          m_mouse.x <= r.right;
        float sizes[n], total = (n - 1) * gap;
        for (int i = 0; i < n; ++i) {
            const float cx = x0 + i * (base + gap) + base / 2;
            float sc = 1.f;
            if (over && st.dockMagnify > 1.f) {
                const float d = std::fabs(static_cast<float>(m_mouse.x) - cx) / (base * 2.4f);
                sc = 1.f + (st.dockMagnify - 1.f) * std::cos(std::min(d, 1.f) * 1.5708f);
            }
            sizes[i] = base * sc;
            total += sizes[i];
        }
        const float bottom = r.bottom - 8.f;
        const D2D1_RECT_F dock{r.left + (w - total) / 2 - 8.f, bottom - base - 12.f, r.left + (w + total) / 2 + 8.f,
                               bottom};
        Fill(dock, 12.f, glass);
        Stroke(dock, 12.f, rim, 0.8f);
        float x = dock.left + 8.f;
        for (int i = 0; i < n; ++i) {
            const float sz = sizes[i];
            Fill({x, bottom - 6.f - sz, x + sz, bottom - 6.f}, sz * 0.24f, icons[i]);
            x += sz + gap;
        }
    }
    m_ctx->PopLayer();
    Stroke(r, 12.f, Ink(0.1f * a), 1.f);
}



