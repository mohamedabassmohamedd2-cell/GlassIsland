#include "FrameClock.h"
#include "Island.h"
#include "L10n.h"
#include "TopEdge.h"
#include "Theme.h"
#include "ShelfActions.h"
#include "Icons.h"
#include "Log.h"
#include "AudioMixer.h"
#include "IslandMonitor.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <dwmapi.h>
#include <psapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>

namespace {
constexpr wchar_t kIslandClass[] = L"GlassIsland.Island";

// The window is a fixed transparent canvas (DIPs); the pill morphs inside it and
// the window region tracks the pill so clicks elsewhere fall through to the desktop.
constexpr float kCanvasW = 560.f, kCanvasH = 240.f;
float kTop = 8.f;   // gap between screen edge and pill (smaller inside the top bar)
constexpr float kPad = 10.f;  // shadow room around the pill (part of hit area)
constexpr float kShoulderMax = 20.f;  // notch: widest the concave "shoulders" at the top edge get

constexpr UINT kMsgLyrics = WM_APP + 0x61;

using Shape = IslandShape;
constexpr Shape kShapes[] = {
    {168.f, 32.f, 16.f},   // None (idle)
    {236.f, 32.f, 16.f},   // IdleMedia: art + equalizer
    {300.f, 44.f, 22.f},   // PeekClock
    {360.f, 52.f, 26.f},   // PeekMedia
    {440.f, 184.f, 42.f},  // ExpClock (+ tab bar)
    {440.f, 212.f, 44.f},  // ExpMedia (+ tab bar)
    {340.f, 44.f, 22.f},   // Osd (volume / brightness / battery)
    {440.f, 166.f, 40.f},  // Shelf (files held for later, + tab bar)
    {380.f, 56.f, 28.f},   // Activity (notification / heat alert)
    {440.f, 166.f, 40.f},  // Clips (clipboard shelf, + tab bar)
    {440.f, 204.f, 40.f},  // Timer and stopwatch (+ tab bar)
    {200.f, 32.f, 16.f},   // IdleTimer: a running timer at rest
    {200.f, 32.f, 16.f},   // IdleLive: a live activity (download, script...) at rest
    {440.f, 204.f, 40.f},  // Tasks (+ tab bar)
};
constexpr float kTabH = 36.f, kTabW = 80.f;  // the tab bar along the bottom of the open island
constexpr int kTabCount = 5;
const wchar_t* const kTabNames[kTabCount] = {L"Now", L"Clipboard", L"Shelf", L"Timer", L"Tasks"};
constexpr int kTimerPresets[5] = {1, 5, 10, 15, 25};
constexpr float kTimerTint[3] = {1.f, 0.62f, 0.2f};  // Apple's timer orange
constexpr Shape kIdleShapes[3] = {{110.f, 24.f, 12.f}, {168.f, 32.f, 16.f}, {200.f, 36.f, 18.f}};  // small / medium / large
// Notch style: a slimmer resting notch, and slimmer one-line peeks
constexpr Shape kNotchIdle[3] = {{124.f, 16.f, 8.f}, {164.f, 20.f, 10.f}, {196.f, 24.f, 12.f}};
constexpr Shape kVanishShape = {56.f, 8.f, 4.f};  // what the pill shrinks to as it evaporates

// Segoe Fluent Icons (Windows 11 system icon font)
constexpr wchar_t kGlyphPlay = 0xE768, kGlyphPause = 0xE769, kGlyphPrev = 0xE892, kGlyphNext = 0xE893;
constexpr wchar_t kGlyphMute = 0xE74F, kGlyphVol0 = 0xE992, kGlyphVol1 = 0xE993, kGlyphVol2 = 0xE994,
                  kGlyphVol3 = 0xE995, kGlyphSun = 0xE706, kGlyphMusic = 0xE8D6,
                  kGlyphTray = 0xE7B8, kGlyphBack = 0xE72B, kGlyphClear = 0xE74D, kGlyphBell = 0xEA8F,
                  kGlyphHeat = 0xE945, kGlyphClip = 0xE77F, kGlyphFile = 0xE8A5;
constexpr int kClipCards = 4;

// media control buttons (relative to the expanded media pill)
constexpr float kBtnY = 146.f, kBtnDX = 58.f, kBtnR = 19.f;
constexpr UINT kArtMaxPx = 144;  // album art is stored at most 144x144 (~81 KB)

const float kRed[3] = {1.f, 0.27f, 0.23f};
const float kCamGreen[3] = {0.20f, 0.84f, 0.36f}, kMicOrange[3] = {1.f, 0.60f, 0.10f};

// shelf layout (relative to the shelf pill)
constexpr float kShelfSlot = 64.f, kShelfIcon = 44.f;
constexpr int kShelfSlots = 6;
constexpr size_t kShelfMax = 24;

D2D1_COLOR_F White(float a) { return D2D1::ColorF(1.f, 1.f, 1.f, a); }
D2D1_COLOR_F Rgb(const float c[3], float a) { return D2D1::ColorF(c[0], c[1], c[2], a); }

void FormatSeconds(double s, wchar_t* out, size_t n) {
    const int t = static_cast<int>(std::max(0.0, s));
    if (t >= 3600)
        swprintf_s(out, n, L"%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    else
        swprintf_s(out, n, L"%d:%02d", t / 60, t % 60);
}
}  // namespace

// OLE drop target: files dragged onto the island land on the shelf.
class IslandDropTarget final : public IDropTarget {
public:
    explicit IslandDropTarget(Island* island, HWND hwnd) : m_island(island), m_hwnd(hwnd) {
        CoCreateInstance(CLSID_DragDropHelper, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_helper));
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return InterlockedIncrement(&m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG r = InterlockedDecrement(&m_ref);
        if (!r) delete this;
        return r;
    }
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(IDropTarget)) {
            *out = static_cast<IDropTarget*>(this);
            AddRef();
            return S_OK;
        }
        *out = nullptr;
        return E_NOINTERFACE;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* obj, DWORD, POINTL pt, DWORD* effect) override {
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        m_ok = obj && obj->QueryGetData(&fe) == S_OK;
        *effect = m_ok ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        POINT p{pt.x, pt.y};
        if (m_helper) m_helper->DragEnter(m_hwnd, obj, &p, *effect);
        if (m_ok) m_island->OnDragHover(true);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL pt, DWORD* effect) override {
        *effect = m_ok ? DROPEFFECT_COPY : DROPEFFECT_NONE;
        POINT p{pt.x, pt.y};
        if (m_helper) m_helper->DragOver(&p, *effect);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        if (m_helper) m_helper->DragLeave();
        if (m_ok) m_island->OnDragHover(false);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* obj, DWORD, POINTL pt, DWORD* effect) override {
        POINT p{pt.x, pt.y};
        if (m_helper) m_helper->Drop(obj, &p, *effect);
        std::vector<std::wstring> files;
        FORMATETC fe{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM sm{};
        if (m_ok && SUCCEEDED(obj->GetData(&fe, &sm))) {
            if (auto drop = static_cast<HDROP>(GlobalLock(sm.hGlobal))) {
                const UINT n = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
                for (UINT i = 0; i < n; ++i) {
                    wchar_t path[MAX_PATH * 2];
                    if (DragQueryFileW(drop, i, path, ARRAYSIZE(path))) files.emplace_back(path);
                }
                GlobalUnlock(sm.hGlobal);
            }
            ReleaseStgMedium(&sm);
        }
        *effect = files.empty() ? DROPEFFECT_NONE : DROPEFFECT_COPY;  // we only keep a reference
        m_island->OnFilesDropped(files);
        return S_OK;
    }

private:
    LONG m_ref = 1;
    Island* m_island;
    HWND m_hwnd;
    bool m_ok = false;
    Microsoft::WRL::ComPtr<IDropTargetHelper> m_helper;
};

Island::~Island() {
    if (m_hwnd) {
        RevokeDragDrop(m_hwnd);
        DestroyWindow(m_hwnd);
    }
}

bool Island::Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop) {
    m_settings = settings;
    m_backdrop = backdrop;

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &Island::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_HAND);
    wc.lpszClassName = kIslandClass;
    RegisterClassExW(&wc);

    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(IslandMonitor(m_settings.islandMonitor), &mi);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
                             kIslandClass, L"GlassIsland", WS_POPUP, mi.rcMonitor.left, mi.rcMonitor.top, 1, 1,
                             nullptr, nullptr, instance, this);
    if (!m_hwnd) {
        Log(L"Island window creation failed: %lu", GetLastError());
        return false;
    }

    QueryPerformanceFrequency(&m_freq);
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));

    UINT pw = 0, ph = 0;
    CanvasPixels(pw, ph);
    if (!m_renderer.Init(gpu, m_hwnd, pw, ph)) return false;
    m_renderer.SetNonBlocking(true);
    m_renderer.SetAlwaysDark(true);  // a notch: dark in both themes

    IDWriteFactory* dw = m_renderer.DWrite();
    auto makeFormat = [dw](const wchar_t* family, float size, DWRITE_FONT_WEIGHT weight, DWRITE_TEXT_ALIGNMENT ta,
                           DWRITE_PARAGRAPH_ALIGNMENT pa, bool ellipsis, ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL,
                                        size, L"en-us", &out)))
            return;
        out->SetTextAlignment(ta);
        out->SetParagraphAlignment(pa);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (ellipsis) {
            const DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> sign;
            if (SUCCEEDED(dw->CreateEllipsisTrimmingSign(out.Get(), &sign))) out->SetTrimming(&trim, sign.Get());
        }
    };
    const wchar_t* ui = L"Segoe UI Variable Display";
    const wchar_t* icons = L"Segoe Fluent Icons";
    using A = DWRITE_TEXT_ALIGNMENT;
    using P = DWRITE_PARAGRAPH_ALIGNMENT;
    const A lead = DWRITE_TEXT_ALIGNMENT_LEADING, trail = DWRITE_TEXT_ALIGNMENT_TRAILING,
            mid = DWRITE_TEXT_ALIGNMENT_CENTER;
    const P near_ = DWRITE_PARAGRAPH_ALIGNMENT_NEAR, vmid = DWRITE_PARAGRAPH_ALIGNMENT_CENTER;
    makeFormat(ui, 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, lead, vmid, false, m_fmtTime);
    makeFormat(ui, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, trail, vmid, false, m_fmtLabelR);
    makeFormat(ui, 46.f, DWRITE_FONT_WEIGHT_LIGHT, lead, near_, false, m_fmtBig);
    makeFormat(ui, 14.f, DWRITE_FONT_WEIGHT_NORMAL, lead, near_, false, m_fmtDate);
    makeFormat(ui, 12.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, lead, vmid, false, m_fmtSmall);
    // titles a step bolder and larger than the line under them, so a card reads at a glance
    makeFormat(ui, 17.5f, DWRITE_FONT_WEIGHT_BOLD, lead, near_, true, m_fmtTitle);
    makeFormat(ui, 13.5f, DWRITE_FONT_WEIGHT_NORMAL, lead, near_, true, m_fmtArtist);
    makeFormat(ui, 13.5f, DWRITE_FONT_WEIGHT_BOLD, lead, near_, true, m_fmtPeekTitle);
    makeFormat(ui, 12.f, DWRITE_FONT_WEIGHT_NORMAL, lead, near_, true, m_fmtPeekArtist);
    makeFormat(ui, 11.f, DWRITE_FONT_WEIGHT_NORMAL, lead, vmid, false, m_fmtTimeL);
    makeFormat(ui, 11.f, DWRITE_FONT_WEIGHT_NORMAL, trail, vmid, false, m_fmtTimeR);
    makeFormat(ui, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, trail, vmid, false, m_fmtPercent);
    makeFormat(ui, 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, lead, vmid, false, m_fmtOsdLabel);
    makeFormat(icons, 16.f, DWRITE_FONT_WEIGHT_NORMAL, mid, vmid, false, m_fmtIcon);
    makeFormat(icons, 11.f, DWRITE_FONT_WEIGHT_NORMAL, mid, vmid, false, m_fmtIconSmall);
    makeFormat(icons, 22.f, DWRITE_FONT_WEIGHT_NORMAL, mid, vmid, false, m_fmtIconBig);
    makeFormat(ui, 11.f, DWRITE_FONT_WEIGHT_NORMAL, mid, near_, true, m_fmtShelfName);
    makeFormat(L"Segoe UI Variable Text", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, lead, near_, true, m_fmtClip);
    if (m_fmtClip) m_fmtClip->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);  // a few lines of the snippet
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wic));

    m_springs = {&m_w, &m_h, &m_r, &m_hoverA, &m_specX, &m_osdLevel, &m_camA, &m_micA, &m_vanish, &m_bubA};
    for (auto& s : m_viewA) m_springs.push_back(&s);
    for (auto& s : m_btnA) m_springs.push_back(&s);
    m_springs.push_back(&m_tabX);
    m_springs.push_back(&m_lyricA);

    ConfigureSprings();
    Layout();

    // Boot animation: a tiny bead that springs open into the idle pill.
    m_w.SetImmediate(36.f);
    m_h.SetImmediate(10.f);
    m_r.SetImmediate(5.f);
    m_specX.SetImmediate(kCanvasW / 2);
    m_dropTarget.Attach(new IslandDropTarget(this, m_hwnd));
    if (FAILED(RegisterDragDrop(m_hwnd, m_dropTarget.Get()))) Log(L"Drop shelf unavailable (OLE not initialised?)");
    UpdateTargets();
    return true;
}

void Island::Show() {
    Tick();  // first frame + hit region before the window becomes visible
    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
}

void Island::SetHidden(bool hidden) {
    if (!m_hwnd || hidden == !IsWindowVisible(m_hwnd)) return;
    if (hidden) ShowWindow(m_hwnd, SW_HIDE);
    else Show();
}

void Island::SetSlim(bool slim) {
    if (slim == m_slim) return;
    m_slim = slim;
    if (!m_hwnd) return;
    UpdateTargets();
    Kick();
}

void Island::SetCaptureExcluded(bool excluded) {
    SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void Island::OnBackdropUpdated() { Kick(); }

void Island::ApplySettings(const Settings& settings) {
    const bool moved = settings.islandMonitor != m_settings.islandMonitor;
    m_settings = settings;
    if (moved && m_hwnd) Layout();  // another display was picked
    ApplyTop();
    ConfigureSprings();
    m_res.dirty = true;
    if (!m_settings.showMedia) m_media = MediaInfo{};
    UpdateTargets();
}

void Island::CanvasPixels(UINT& w, UINT& h) const {
    const float s = m_dpi / 96.f;
    w = static_cast<UINT>(std::ceil(kCanvasW * s));
    h = static_cast<UINT>(std::ceil(kCanvasH * s));
}

void Island::Layout() {
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(IslandMonitor(m_settings.islandMonitor), &mi);
    UINT pw = 0, ph = 0;
    CanvasPixels(pw, ph);
    const int monW = mi.rcMonitor.right - mi.rcMonitor.left;
    const int x = mi.rcMonitor.left + (monW - static_cast<int>(pw)) / 2;
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, mi.rcMonitor.top, static_cast<int>(pw), static_cast<int>(ph),
                 SWP_NOACTIVATE);
    m_renderer.Resize(pw, ph);
    m_lastRgn = {};  // force the hit region to be re-applied
    RECT wr;
    GetWindowRect(m_hwnd, &wr);
    m_screenL = wr.left;
    m_screenT = wr.top;
    if (m_bdTarget < 0)
        m_bdTarget = m_backdrop->AddTarget(wr);
    else
        m_backdrop->SetRegion(m_bdTarget, wr);
    if (onWake) onWake();  // snapshot mode: refresh the glass (no-op when live)
}

void Island::ConfigureSprings() {
    const float sp = std::clamp(m_settings.animationSpeed, 0.25f, 3.f);
    const float k = 420.f * sp * sp;
    const float d = 27.f * sp;  // damping ratio ~0.66: a soft, liquid overshoot
    // notch: the width leads and the height follows, so the shape pours out of the edge
    // instead of inflating in place
    const float kw = Notch() ? k * 1.35f : k, kh = Notch() ? k * 0.8f : k;
    m_w.Configure(kw, 2.f * std::sqrt(kw) * (d / (2.f * std::sqrt(k))), 0.2f);
    m_h.Configure(kh, 2.f * std::sqrt(kh) * (d / (2.f * std::sqrt(k))), 0.2f);
    m_r.Configure(k, d, 0.2f);
    const float ka = 300.f * sp * sp;
    const float da = 2.f * std::sqrt(ka);  // critically damped fades
    m_hoverA.Configure(ka, da, 0.003f);
    for (auto& s : m_viewA) s.Configure(ka, da, 0.003f);
    const float kb = 600.f * sp * sp;
    for (auto& s : m_btnA) s.Configure(kb, 2.f * std::sqrt(kb), 0.003f);
    const float kl = 260.f * sp * sp;
    m_osdLevel.Configure(kl, 2.f * std::sqrt(kl), 0.001f);
    const float ks = 160.f * sp * sp;
    m_specX.Configure(ks, 2.f * std::sqrt(ks) * 0.9f, 0.4f);
    const float kd = 380.f * sp * sp;  // privacy dots pop out with a little overshoot
    m_camA.Configure(kd, 2.f * std::sqrt(kd) * 0.6f, 0.003f);
    m_micA.Configure(kd, 2.f * std::sqrt(kd) * 0.6f, 0.003f);
    m_bubA.Configure(kd, 2.f * std::sqrt(kd) * (Calm() ? 1.f : 0.7f), 0.003f);
    m_vanish.Configure(ka, da, 0.003f);
    m_tabX.Configure(320.f, 2.f * std::sqrt(320.f) * 0.82f, 0.002f);  // the tab highlight glides
    m_lyricA.Configure(260.f, 2.f * std::sqrt(260.f), 0.004f);
    m_lyricA.SetImmediate(1.f);
}

bool Island::Vanished() const {
    return m_settings.islandHide && m_view == kNone && m_shelf.empty() && !m_camera && !m_mic;
}

Island::View Island::ActiveView() const {
    if (m_osdActive) return kOsd;
    if (m_activityActive) return kActivity;
    if (m_dragOver) return kShelf;
    const bool hasMedia = m_media.hasSession && !m_media.title.empty();
    switch (m_state) {
    case IslandState::Idle:
        // a running timer / live activity stays visible even over a maximized window
        if (m_timerOn) return kIdleTimer;
        if (!m_lives.empty()) return kIdleLive;
        if (m_slim) return kNone;  // over a fullscreen / maximized window: just the small resting shape
        return hasMedia && m_media.playing ? kIdleMedia : kNone;
    case IslandState::Peek:
        if (m_timerOn) return kIdleTimer;  // hovering a running timer keeps it (and scroll adjusts it)
        if (!m_lives.empty()) return kIdleLive;
        return hasMedia ? kPeekMedia : kPeekClock;
    default:
        if (m_tab == 1) return kClips;
        if (m_tab == 2) return kShelf;
        if (m_tab == 3) return kTimer;
        if (m_tab == 4) return kTasks;
        return hasMedia ? kExpMedia : kExpClock;
    }
}

void Island::UpdateTargets() {
    const View v = ActiveView();
    if (v == kExpMedia && m_view != kExpMedia && !m_media.source.empty()) {
        m_cardVolPct = -1;
        SetTimer(m_hwnd, kTimerAppVolRead, 260, nullptr);
    }
    m_view = v;
    if (const Bubble b = SecondBubble(); b != kBubbleNone || m_bubA.target != 0.f) {
        if (b != kBubbleNone) m_bubbleKind = b;
        m_bubA.target = b != kBubbleNone ? 1.f : 0.f;
        m_lastRgn = {};
    }
    ScheduleLyric();  // lines only tick while a media view is showing
    Shape s = ShapeOf(v);
    m_vanish.target = Vanished() ? 1.f : 0.f;
    if (v == kIdleMedia && !m_media.title.empty()) s.w = std::max(s.w, 280.f);  // room for the song's name
    if (v == kIdleMedia && CurrentLyric()) s.w = 420.f;  // the resting pill makes room for the line
    if (m_vanish.target > 0.5f) s = kVanishShape;  // a drop evaporating
    if (TopEdge::g_pillMinL != INT_MAX && m_screenL != INT_MIN) {  // never grow into the corner pill
        const float sc = m_dpi / 96.f;
        const float room = (TopEdge::g_pillMinL - TopEdge::kGap * sc - (m_screenL + kCanvasW / 2 * sc)) / sc;
        const float maxW = 2.f * (room - 10.f);  // 10: the shoulders of an open notch
        if (s.w > maxW) s.w = std::max(maxW, std::min(s.w, 120.f));
    }
    m_w.target = s.w;
    m_r.target = s.r;
    // The deliberate open: growing taller, the width leads, the height follows a beat later and
    // the new content fades in once there is room for it (no stretched text mid-morph).
    // Shrinking, or a change in place, moves everything at once.
    const ULONGLONG nowMs = GetTickCount64();
    const float curH = m_hPending >= 0.f ? m_hPending : m_h.target;
    if (s.h > curH + 4.f && IsWindowVisible(m_hwnd)) {
        m_hPending = s.h;
        m_holdH = nowMs + 45;
        m_contentPending = v;
        m_holdContent = nowMs + 120;
    } else if (!(m_hPending >= 0.f && std::fabs(s.h - m_hPending) < 0.5f)) {
        m_h.target = s.h;
        m_hPending = -1.f;
    }
    if (m_contentPending >= 0 && m_contentPending != static_cast<int>(v)) m_contentPending = -1;
    for (int i = 0; i < kViewCount; ++i) m_viewA[i].target = (i == v && m_contentPending != i) ? 1.f : 0.f;

    const bool clockView = v == kPeekClock || v == kExpClock ||
                           (v == kNone && (m_settings.islandIdle == 1 || m_settings.islandIdle == 4) && !Vanished());
    if (clockView && !m_clockOn) {
        UpdateInfo();
        ScheduleClock();
        m_clockOn = true;
    } else if (!clockView && m_clockOn) {
        KillTimer(m_hwnd, kTimerClock);
        m_clockOn = false;
    }

    // The progress bar is the only thing that changes on its own: 1 frame per second,
    // and only while the expanded media card is open and playing.
    if (v == kExpMedia && m_media.playing && m_media.duration > 0)
        SetTimer(m_hwnd, kTimerProgress, 1000, nullptr);
    else
        KillTimer(m_hwnd, kTimerProgress);
    // Audio-reactive equalizer: 20 samples/s, only while bars are on screen and music plays.
    const bool meter = m_settings.reactiveBars && peakSource && m_media.playing && (v == kIdleMedia || v == kPeekMedia || v == kExpMedia);
    if (meter != m_meterOn) {
        m_meterOn = meter;
        if (meter)
            SetTimer(m_hwnd, kTimerMeter, 50, nullptr);
        else
            KillTimer(m_hwnd, kTimerMeter);
    }
    m_backdrop->SetFast(m_bdTarget, m_state != IslandState::Idle);  // ~30 fps glass while in use, ~5 fps at rest
    Kick();
}

void Island::SetState(IslandState state) {
    const bool waking = m_state == IslandState::Idle && state != IslandState::Idle;
    m_state = state;
    if (state == IslandState::Idle) {
        if (m_clipSearch || !m_clipQuery.empty()) {
            m_clipSearch = false;
            m_clipQuery.clear();
            RebuildClipView();
        }
        // next time it opens: held files first, then a running timer, else Now
        SelectTab(!m_shelf.empty() ? 2 : m_timerOn ? 3 : m_settings.islandRememberTab ? m_tab : 0);
    }
    if (state != IslandState::Idle) UpdateInfo();
    // open: above the top bar's corner pill and other topmost windows (never activates)
    if (state != IslandState::Idle && m_hwnd)
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    if (waking && onWake) onWake();  // screenshot-visible mode: refresh the glass when touched
    UpdateTargets();
}

void Island::ShowExpanded(UINT autoCollapseMs) {
    SetState(IslandState::Expanded);
    Impulse(0.6f);
    if (!m_hovered) SetTimer(m_hwnd, kTimerCollapse, autoCollapseMs, nullptr);
}

void Island::ShowOsd(OsdKind kind, float level, bool muted) {
    level = std::clamp(level, 0.f, 1.f);
    const bool battery = kind == OsdKind::Charging || kind == OsdKind::LowBattery || kind == OsdKind::Full;
    if (!m_osdActive || m_osdKind != kind) {
        // fresh OSD: battery fills up from empty, sliders start where they are
        m_osdLevel.SetImmediate(battery ? 0.f : level);
        Impulse(0.5f);
    }
    m_osdLevel.target = level;
    m_osdKind = kind;
    m_osdMuted = muted;
    m_osdValue = level;
    m_osdActive = true;
    SetTimer(m_hwnd, kTimerOsd, battery ? 3200 : 1600, nullptr);
    UpdateTargets();
}

void Island::SetMedia(const MediaInfo& info) {
    // Players report their position every few seconds; only the expanded card shows it,
    // so position-only updates must not wake the renderer in the other views.
    const bool looksDifferent = info.title != m_media.title || info.artist != m_media.artist ||
                                info.playing != m_media.playing || info.thumbId != m_media.thumbId ||
                                info.canPrev != m_media.canPrev || info.canNext != m_media.canNext ||
                                info.canSeek != m_media.canSeek ||
                                info.hasSession != m_media.hasSession;
    const bool visibleBefore =
        m_view == kExpMedia || (looksDifferent && (m_view == kIdleMedia || m_view == kPeekMedia));
    m_media = info;
    if (m_settings.islandLyrics && info.hasSession && !info.title.empty()) {
        const std::wstring key = info.title + L'\x1f' + info.artist;
        if (key != m_lyricsKey) {
            m_lyricsKey = key;
            m_lyrics.clear();
            m_lyricIdx = -1;
            Lyrics::Fetch(m_hwnd, kMsgLyrics, info.title, info.artist, info.duration);
        }
    }
    if (info.thumbId != m_artId) {
        m_artId = info.thumbId;
        m_artWic.Reset();
        m_artBrush.Reset();
        m_hasTint = false;
        if (info.thumb && !info.thumb->empty()) DecodeArt(*info.thumb);
    }
    const View before = m_view;
    if (ActiveView() != before || visibleBefore) UpdateTargets();  // morph or redraw once
    ScheduleLyric();  // a seek or pause moves the next line
}

int Island::LyricIndex() const {
    if (m_lyrics.empty()) return -1;
    const double pos = MediaPosition() + 0.12;  // a hair early: the line lands on the beat
    int idx = -1;
    for (int i = 0; i < static_cast<int>(m_lyrics.size()) && m_lyrics[i].t <= pos; ++i) idx = i;
    return idx;
}

const std::wstring* Island::CurrentLyric() const {
    if (!m_settings.islandLyrics || m_lyrics.empty() || !m_media.hasSession) return nullptr;
    const int i = m_lyricIdx;
    if (i < 0 || i >= static_cast<int>(m_lyrics.size()) || m_lyrics[i].text.empty()) return nullptr;
    return &m_lyrics[i].text;
}

// One timer per line change: no frames between lines.
void Island::ScheduleLyric() {
    if (!m_hwnd) return;
    const int idx = LyricIndex();
    if (idx != m_lyricIdx) {
        const bool hadLine = CurrentLyric() != nullptr;
        m_lyricIdx = idx;
        m_lyricA.SetImmediate(0.f);
        m_lyricA.target = 1.f;
        if ((CurrentLyric() != nullptr) != hadLine) UpdateTargets();  // the resting pill widens / shrinks
        Kick();
    }
    const bool shown = m_view == kIdleMedia || m_view == kPeekMedia || m_view == kExpMedia;
    if (m_lyrics.empty() || !m_media.playing || !shown || idx + 1 >= static_cast<int>(m_lyrics.size())) {
        KillTimer(m_hwnd, kTimerLyric);
        return;
    }
    const double wait = m_lyrics[idx + 1].t - 0.12 - MediaPosition();
    SetTimer(m_hwnd, kTimerLyric, static_cast<UINT>(std::clamp(wait * 1000.0 + 5.0, 15.0, 15000.0)), nullptr);
}

void Island::SetNextEvent(const std::wstring& title, ULONGLONG startUtc) {
    if (title == m_nextTitle && startUtc == m_nextStart) return;
    m_nextTitle = title;
    m_nextStart = title.empty() ? 0 : startUtc;
    if (m_settings.islandIdle == 4) {
        UpdateTargets();
        Kick();
    }
}

bool Island::NextSoon(int* minutes) const {
    if (m_nextTitle.empty() || !m_nextStart) return false;
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    const ULONGLONG now = (static_cast<ULONGLONG>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
    if (m_nextStart <= now || m_nextStart - now > 60ull * 600000000ull) return false;
    if (minutes) *minutes = static_cast<int>((m_nextStart - now + 300000000ull) / 600000000ull);  // rounded
    return true;
}

void Island::SetFocusTint(bool on) {
    if (m_focusTint == on) return;
    m_focusTint = on;
    Kick();
}

void Island::Kick() {
    if (!m_animating) {
        m_animating = true;
        QueryPerformanceCounter(&m_last);
    }
}

void Island::Impulse(float strength) {
    if (Calm()) {  // calm: it just moves where it is going, no squash-and-stretch
        Kick();
        return;
    }
    m_h.velocity -= 90.f * strength;  // squash...
    m_w.velocity += 70.f * strength;  // ...and stretch; the springs bounce it back
    Kick();
}

void Island::UpdateInfo() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, m_time, 32);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &st, nullptr, m_date, 64, nullptr);

    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    if (GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&pmc), sizeof(pmc)))
        swprintf_s(m_stats, L"RAM %.1f MB  ·  private %.1f MB", pmc.WorkingSetSize / 1048576.0,
                   pmc.PrivateUsage / 1048576.0);
}

void Island::ScheduleClock() {
    SYSTEMTIME st;
    GetLocalTime(&st);
    const UINT ms = (60u - st.wSecond) * 1000u - st.wMilliseconds + 30u;  // just after the next minute
    SetTimer(m_hwnd, kTimerClock, ms, nullptr);
}

double Island::MediaPosition() const {
    double p = m_media.position;
    if (m_media.playing && m_media.stampQpc) {
        LARGE_INTEGER now;
        QueryPerformanceCounter(&now);
        p += static_cast<double>(now.QuadPart - m_media.stampQpc) / static_cast<double>(m_freq.QuadPart);
    }
    return m_media.duration > 0 ? std::clamp(p, 0.0, m_media.duration) : std::max(p, 0.0);
}

int Island::HitButton(float x, float y) const {
    if (m_view != kExpMedia) return -1;
    const float cx = kCanvasW / 2, by = kTop + kBtnY;
    for (int i = 0; i < 3; ++i) {
        const float dx = x - (cx + (i - 1) * kBtnDX), dy = y - by;
        if (dx * dx + dy * dy <= (kBtnR + 5.f) * (kBtnR + 5.f)) return i;
    }
    return -1;
}

void Island::DecodeArt(const std::vector<uint8_t>& bytes) {
    if (!m_wic && FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wic))))
        return;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapClipper> clipper;
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    UINT w = 0, h = 0;
    if (FAILED(m_wic->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
        FAILED(m_wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) || !w || !h)
        return;

    // centre-crop to a square, shrink, convert to premultiplied BGRA, then keep only that
    const UINT side = std::min(w, h);
    const WICRect crop{static_cast<INT>((w - side) / 2), static_cast<INT>((h - side) / 2), static_cast<INT>(side),
                       static_cast<INT>(side)};
    const UINT out = std::min(side, kArtMaxPx);
    if (FAILED(m_wic->CreateBitmapClipper(&clipper)) || FAILED(clipper->Initialize(frame.Get(), &crop)) ||
        FAILED(m_wic->CreateBitmapScaler(&scaler)) ||
        FAILED(scaler->Initialize(clipper.Get(), out, out, WICBitmapInterpolationModeHighQualityCubic)) ||
        FAILED(m_wic->CreateFormatConverter(&converter)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr,
                                     0.0, WICBitmapPaletteTypeMedianCut)) ||
        FAILED(m_wic->CreateBitmapFromSource(converter.Get(), WICBitmapCacheOnLoad, &m_artWic)))
        return;
    m_artPx = out;

    // Adaptive tint: the album's dominant colour (saturated pixels weigh more)
    // colours the progress bar and equalizer.
    ComPtr<IWICBitmapLock> lock;
    const WICRect all{0, 0, static_cast<INT>(out), static_cast<INT>(out)};
    if (FAILED(m_artWic->Lock(&all, WICBitmapLockRead, &lock))) return;
    UINT stride = 0, size = 0;
    BYTE* data = nullptr;
    lock->GetStride(&stride);
    lock->GetDataPointer(&size, &data);
    double r = 0, g = 0, b = 0, n = 0;
    for (UINT y = 0; y < out; y += 2) {
        const BYTE* row = data + y * stride;
        for (UINT x = 0; x < out; x += 2) {
            const BYTE* p = row + x * 4;  // B G R A
            const int mx = std::max({p[0], p[1], p[2]}), mn = std::min({p[0], p[1], p[2]});
            const double wgt = (mx - mn) / 255.0 * (mx / 255.0) + 0.02;
            b += p[0] * wgt;
            g += p[1] * wgt;
            r += p[2] * wgt;
            n += wgt;
        }
    }
    if (n <= 0) return;
    float c[3] = {static_cast<float>(r / n / 255.0), static_cast<float>(g / n / 255.0), static_cast<float>(b / n / 255.0)};
    const float mx = std::max({c[0], c[1], c[2]});
    if (mx < 0.08f) return;  // nearly black art: keep the accent colour
    // A grey cover would wash the black card out to grey: only real colours tint it.
    if (mx - std::min({c[0], c[1], c[2]}) < 0.22f * mx) return;
    for (int i = 0; i < 3; ++i) m_artTint[i] = std::min(1.f, c[i] / mx * 0.92f) * 0.8f + 0.2f;  // bright pastel
    m_hasTint = true;
}

const float* Island::MediaTint() const { return m_hasTint ? m_artTint : m_settings.accent; }

void Island::Tick() {
    LARGE_INTEGER now;
    now = FrameClock::Time();
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f);  // never "teleport" after a stall

    const ULONGLONG nowMs = GetTickCount64();
    if (m_hPending >= 0.f && nowMs >= m_holdH) {  // the height follows the width
        m_h.target = m_hPending;
        m_hPending = -1.f;
    }
    if (m_contentPending >= 0 && nowMs >= m_holdContent) {  // then the content fades in
        if (m_contentPending == static_cast<int>(m_view)) m_viewA[m_contentPending].target = 1.f;
        m_contentPending = -1;
    }
    bool settled = m_hPending < 0.f && m_contentPending < 0;
    for (Spring* s : m_springs) {
        s->Step(dt);
        settled = s->Settled() && settled;
    }
    if (settled)
        for (Spring* s : m_springs) s->Snap();

    Render();
    UpdateRegion();
    PublishEdges();
    if (settled && !m_renderer.Dropped()) {
        m_animating = false;  // last frame drawn: go fully idle
        if (m_settings.trimWhenIdle && m_state == IslandState::Idle && !m_osdActive && !m_trimPending) {
            SetTimer(m_hwnd, kTimerTrim, 8000, nullptr);
            m_trimPending = true;
        }
    }
}

void Island::PublishEdges() {
    if (m_screenL == INT_MIN) return;
    const float sc = m_dpi / 96.f;
    const float shown = 1.f - std::clamp(m_vanish.value, 0.f, 1.f);
    const float sr = Theme::Sharp() ? 0.f : std::min(6.f + m_h.value * 0.05f, kShoulderMax);
    const float half = shown > 0.02f && IsWindowVisible(m_hwnd) ? (m_w.value / 2 + sr) * shown : 0.f;
    const float cx = m_screenL + kCanvasW / 2 * sc;
    TopEdge::PublishNotch(static_cast<int>(std::floor(cx - half * sc)), static_cast<int>(std::ceil(cx + half * sc)),
                          half > 0.f ? m_screenT + static_cast<int>(std::ceil((kTop + m_h.value) * sc)) : 0);
}

void Island::UpdateRegion() {
    const float s = m_dpi / 96.f;
    const float cx = kCanvasW / 2;
    // While it morphs, cover where it is AND where it is going (plus room for a bounce), so the
    // window is reshaped once per change of target instead of on every frame: each reshape is a
    // round trip to the desktop compositor. It tightens to the exact shape when it comes to rest.
    const bool moving = !m_w.Settled() || !m_h.Settled();
    const float slack = moving ? 24.f : 0.f;
    const float w = std::max(moving ? std::max(m_w.value, m_w.target) + slack : m_w.value, 1.f);
    const float h = std::max(moving ? std::max(m_h.value, m_h.target) + slack : m_h.value, 1.f);
    const float side = kPad + (Notch() ? kShoulderMax : 0.f);
    RECT r{static_cast<LONG>(std::floor((cx - w / 2 - side) * s)), 0,
           static_cast<LONG>(std::ceil((cx + w / 2 + side) * s)),
           static_cast<LONG>(std::ceil((kTop + h + kPad) * s))};
    if (m_vanish.target > 0.5f)  // vanished: a thin strip at the top edge still wakes it on hover
        r = {static_cast<LONG>(std::floor((cx - 90.f) * s)), 0, static_cast<LONG>(std::ceil((cx + 90.f) * s)),
             static_cast<LONG>(std::ceil((kTop + 10.f) * s))};
    if (m_camA.target > 0.f || m_micA.target > 0.f || m_camA.value > 0.01f || m_micA.value > 0.01f)
        r.right += static_cast<LONG>(std::ceil(32.f * s));  // privacy dots sit just right of the pill
    if (m_bubA.target > 0.f || m_bubA.value > 0.01f)
        r.left -= static_cast<LONG>(std::ceil((h + 12.f) * s));  // the second bubble sits just left of it
    if (EqualRect(&r, &m_lastRgn)) return;
    m_lastRgn = r;
    SetWindowRgn(m_hwnd, CreateRectRgnIndirect(&r), FALSE);  // window takes ownership
}

void Island::EnsureResources(ID2D1DeviceContext* ctx) {
    if (m_res.generation == m_renderer.Generation() && !m_res.dirty) return;
    if (m_res.generation != m_renderer.Generation()) {  // device-bound
        m_artBrush.Reset();
        for (auto& it : m_shelf) it.bmp.Reset();
        for (auto& c : m_clips) c.bmp.Reset();
    }
    m_res.generation = m_renderer.Generation();
    m_res.dirty = false;

    ctx->CreateSolidColorBrush(White(1.f), &m_res.solid);
    if (!m_res.dash) {
        ComPtr<ID2D1Factory> factory;
        ctx->GetFactory(&factory);
        const auto props = D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                       D2D1_CAP_STYLE_ROUND, D2D1_LINE_JOIN_ROUND, 10.f,
                                                       D2D1_DASH_STYLE_DASH);
        factory->CreateStrokeStyle(props, nullptr, 0, &m_res.dash);
    }

    const float op = std::clamp(m_settings.glassOpacity, 0.3f, 1.f);
    const D2D1_GRADIENT_STOP body[] = {
        {0.f, D2D1::ColorF(0.13f, 0.13f, 0.15f, op)},
        {1.f, D2D1::ColorF(0.03f, 0.03f, 0.04f, std::min(1.f, op + 0.08f))},
    };
    const D2D1_GRADIENT_STOP gloss[] = {{0.f, White(0.11f)}, {1.f, White(0.f)}};
    const D2D1_GRADIENT_STOP rim[] = {{0.f, White(0.40f)}, {0.45f, White(0.06f)}, {1.f, White(0.18f)}};
    const D2D1_GRADIENT_STOP spec[] = {{0.f, White(0.22f)}, {1.f, White(0.f)}};

    ComPtr<ID2D1GradientStopCollection> c;
    const auto linear = D2D1::LinearGradientBrushProperties({0, 0}, {0, 1});
    ctx->CreateGradientStopCollection(body, 2, &c);
    ctx->CreateLinearGradientBrush(linear, c.Get(), &m_res.body);
    ctx->CreateGradientStopCollection(gloss, 2, &c);
    ctx->CreateLinearGradientBrush(linear, c.Get(), &m_res.gloss);
    ctx->CreateGradientStopCollection(rim, 3, &c);
    ctx->CreateLinearGradientBrush(linear, c.Get(), &m_res.rim);
    ctx->CreateGradientStopCollection(spec, 2, &c);
    ctx->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0, 0}, {0, 0}, 1, 1), c.Get(), &m_res.spec);
}

void Island::Render() {
    if (Notch()) {
        RenderNotch();
        return;
    }
    const float cx = kCanvasW / 2;
    // Liquid squash: while the pill is stretching fast sideways it gets slightly
    // thinner, like a drop of liquid being pulled.
    const float squash = Calm() ? 0.f : std::clamp(std::fabs(m_w.velocity) * 0.004f, 0.f, 5.f);
    const float w = m_w.value;
    const float h = std::max(m_h.value - squash, 1.f);
    const float r = std::clamp(m_r.value, 0.f, h / 2);

    // Pass 1 (GPU shader): shadow + liquid glass body, refracting the captured desktop.
    const bool shaderGlass = m_renderer.HasGlass();
    const bool gone = m_vanish.value > 0.98f;  // fully evaporated: draw nothing at all
    if (shaderGlass && !gone) {
        const float s = m_dpi / 96.f;
        UINT pw = 0, ph = 0;
        CanvasPixels(pw, ph);
        ID3D11ShaderResourceView* srv = m_settings.liquid ? m_backdrop->Srv(m_bdTarget) : nullptr;
        GlassParams gp{};
        gp.cx = cx * s;
        gp.cy = (kTop + h / 2) * s;
        gp.hw = std::max(w, 1.f) / 2 * s;
        gp.hh = h / 2 * s;
        gp.radius = r * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction;
        gp.blurLod = 2.6f * m_settings.frost * std::sqrt(s);  // same visual blur at any scaling
        gp.darkness = m_settings.darkness;
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = m_settings.glassOpacity;
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = static_cast<float>(pw);
        gp.canvasH = static_cast<float>(ph);
        gp.fadeOut = std::clamp(m_vanish.value, 0.f, 1.f);
        m_renderer.DrawGlass(gp, srv);
    }

    // Pass 2 (Direct2D): highlights, rim, content.
    ID2D1DeviceContext* ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass || gone);
    if (!ctx) return;
    EnsureResources(ctx);
    ctx->SetTransform(L10n::Frame(D2D1::Matrix3x2F::Identity(), kCanvasW));  // right-to-left: mirrored
    const float shown = 1.f - std::clamp(m_vanish.value, 0.f, 1.f);
    const bool layer = shown < 0.999f;
    if (layer) ctx->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                     D2D1::IdentityMatrix(), shown), nullptr);

    if (w > 1.f && m_res.solid && !gone) {
        const D2D1_RECT_F rc{cx - w / 2, kTop, cx + w / 2, kTop + h};
        const D2D1_ROUNDED_RECT pill{rc, r, r};

        if (!shaderGlass) {  // fallback: drawn glass (no shader available)
            for (int i = 3; i >= 1; --i) {
                const float g = i * 2.5f, off = i * 1.5f;
                m_res.solid->SetColor(D2D1::ColorF(0, 0, 0, 0.10f / i));
                ctx->FillRoundedRectangle(Theme::Round(
                    {{rc.left - g, rc.top - g + off, rc.right + g, rc.bottom + g + off}, r + g, r + g}),
                    m_res.solid.Get());
            }
            m_res.body->SetStartPoint({cx, rc.top});
            m_res.body->SetEndPoint({cx, rc.bottom});
            ctx->FillRoundedRectangle(Theme::Round(pill), m_res.body.Get());
        }

        // 3. specular highlight that follows the cursor
        if (m_hoverA.value > 0.005f && !Calm()) {
            m_res.spec->SetCenter({m_specX.value, rc.top});
            m_res.spec->SetRadiusX(std::max(w * 0.38f, 40.f));
            m_res.spec->SetRadiusY(std::max(h * 0.9f, 24.f));
            m_res.spec->SetOpacity(m_hoverA.value);
            ctx->FillRoundedRectangle(Theme::Round(pill), m_res.spec.Get());
        }

        // 4. top gloss
        if (!Calm()) {
            m_res.gloss->SetStartPoint({cx, rc.top});
            m_res.gloss->SetEndPoint({cx, rc.top + std::min(h * 0.55f, 34.f)});
            ctx->FillRoundedRectangle(Theme::Round(pill), m_res.gloss.Get());
        }

        // 5. rim light (bright top edge, faint sides, soft bottom bounce). The Fluent look skips it:
        // its accent outline and the indicator bar already define the edge, a third line is clutter.
        if (!Theme::g_fluent) {
            m_res.rim->SetStartPoint({cx, rc.top});
            m_res.rim->SetEndPoint({cx, rc.bottom});
            ctx->DrawRoundedRectangle(Theme::Round({{rc.left + 0.5f, rc.top + 0.5f, rc.right - 0.5f, rc.bottom - 0.5f},
                                       std::max(r - 0.5f, 0.f), std::max(r - 0.5f, 0.f)}),
                                      m_res.rim.Get(), 1.f);
        }
        if (Theme::g_hairlines) {  // crisp outline (accent-coloured in the Fluent look)
            m_res.solid->SetColor(Theme::Hairline());
            ctx->DrawRoundedRectangle(Theme::Round({{rc.left + 0.5f, rc.top + 0.5f, rc.right - 0.5f, rc.bottom - 0.5f},
                                       std::max(r - 0.5f, 0.f), std::max(r - 0.5f, 0.f)}),
                                      m_res.solid.Get(), 1.f);
        }
        if (m_focusTint) {  // Focus: a quiet amber edge says notifications are being held
            m_res.solid->SetColor(D2D1::ColorF(1.f, 0.69f, 0.2f, 0.85f));
            ctx->DrawRoundedRectangle(Theme::Round({{rc.left + 0.6f, rc.top + 0.6f, rc.right - 0.6f, rc.bottom - 0.6f},
                                       std::max(r - 0.6f, 0.f), std::max(r - 0.6f, 0.f)}),
                                      m_res.solid.Get(), 1.2f);
        }

        // 6. content: every view that is still visible (cross-fade)
        DrawViews(ctx, rc);

        // 7. Fluent look: an indicator bar under the content, like the one under the active app on the
        // Windows taskbar. It widens while hovered and takes the album's colour while music plays.
        if (Theme::g_fluent && h > 14.f && w > 40.f) {
            const float hover = std::clamp(m_hoverA.value, 0.f, 1.f);
            const float iw = std::min(16.f + 14.f * hover, w * 0.4f), ih = 3.f;
            const float* t = m_media.hasSession && m_media.playing ? MediaTint() : Theme::g_accent;
            m_res.solid->SetColor(D2D1::ColorF(t[0], t[1], t[2], 0.85f + 0.15f * hover));
            const float iy = rc.bottom - 4.f - ih;
            ctx->FillRoundedRectangle({{cx - iw / 2, iy, cx + iw / 2, iy + ih}, ih / 2, ih / 2}, m_res.solid.Get());
        }
    }
    if (layer) ctx->PopLayer();
    if (m_res.solid) DrawPrivacy(ctx, cx + w / 2, kTop + h / 2);
    if (m_res.solid && m_bubA.value > 0.01f) DrawBubble(ctx, cx - w / 2, kTop + h / 2, h);
    m_renderer.EndDrawAndPresent();
}

void Island::DrawViews(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc) {
    {
        ctx->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_ALIASED);
        using DrawFn = void (Island::*)(ID2D1DeviceContext*, const D2D1_RECT_F&, float);
        static constexpr DrawFn kDraw[kViewCount] = {&Island::DrawIdle,
                                                     &Island::DrawIdleMedia,
                                                     &Island::DrawPeekClock,
                                                     &Island::DrawPeekMedia,
                                                     &Island::DrawExpClock,
                                                     &Island::DrawExpMedia,
                                                     &Island::DrawOsd,
                                                     &Island::DrawShelf,
                                                     &Island::DrawActivity,
                                                     &Island::DrawClips,
                                                     &Island::DrawTimer,
                                                     &Island::DrawIdleTimer,
                                                     &Island::DrawIdleLive,
                                                     &Island::DrawTasks};
        // Notch: staged like the Dynamic Island. Outgoing content clears fast, incoming
        // content waits until the shape has nearly arrived, so two layouts never overlap.
        const float arrived = Notch() ? std::clamp(1.f - std::fabs(m_h.target - m_h.value) / 36.f, 0.f, 1.f) *
                                            std::clamp(1.f - std::fabs(m_w.target - m_w.value) / 70.f, 0.f, 1.f)
                                      : 1.f;
        float tabA = 0.f;
        const D2D1_RECT_F body{rc.left, rc.top, rc.right, rc.bottom - kTabH};  // tabbed views sit above the bar
        for (int i = 0; i < kViewCount; ++i) {
            float va = m_viewA[i].value;
            if (Notch()) va = i == m_view ? va * arrived * arrived : va * va * va;
            if (Tabbed(static_cast<View>(i))) tabA += std::max(va, 0.f);
            if (va > 0.01f) (this->*kDraw[i])(ctx, Tabbed(static_cast<View>(i)) ? body : rc, va);
        }
        if (tabA > 0.01f) DrawTabs(ctx, rc, std::min(tabA, 1.f));
        ctx->PopAxisAlignedClip();
    }
}

// The notch: solid black, fixed to the top edge, meeting it with two concave
// "shoulders" like the cut-out of a MacBook screen. It never floats or drops as a
// whole: it pours out of the edge. While it grows downwards it gets narrower and
// rounder at the bottom (a drop of ink being pulled), and when it snaps back up the
// shoulders flare out for a moment, as if the edge swallowed it.
void Island::RenderNotch() {
    const float cx = kCanvasW / 2;
    const float vh = m_h.velocity, vw = m_w.velocity;
    const float calm = Calm() ? 0.f : 1.f;  // calm: a plain shape, no ink-drop stretching
    const float pull = calm * std::clamp(vh * 0.035f, 0.f, 14.f);   // growing down: narrower ...
    const float swallow = calm * std::clamp(-vh * 0.02f, 0.f, 8.f); // going back up: wider shoulders
    const float squash = calm * std::clamp(std::fabs(vw) * 0.004f, 0.f, 4.f);
    const float w = std::max(m_w.value - pull, 1.f);
    const float h = std::max(m_h.value - squash, 1.f);
    // a hardware notch has small bottom corners; the open island keeps its big ones
    float rb = std::clamp(std::min(m_r.value, h * 0.36f) + std::clamp(vh * 0.02f, 0.f, 10.f), 0.f,
                                std::min(h, w / 2));
    float sr = std::clamp(6.f + h * 0.05f + swallow, 0.f, std::min(kShoulderMax, h));
    if (Theme::Sharp()) {  // architectural: straight walls meet the screen edge, near-square corners
        sr = 0.f;
        rb = std::min(rb, Theme::g_corner);
    }

    // Frosted look: the glass shader blurs the desktop behind the notch. Its top corners sit
    // above the screen edge, so it meets the edge flat, like the black notch does.
    const bool frost = m_settings.islandLook == 1 && !m_slim && m_renderer.HasGlass() && m_vanish.value < 0.98f && w > 1.f;
    if (frost) {
        const float s = m_dpi / 96.f;
        UINT pw = 0, ph = 0;
        CanvasPixels(pw, ph);
        ID3D11ShaderResourceView* srv = m_backdrop->Srv(m_bdTarget);
        GlassParams gp{};
        gp.cx = cx * s;
        gp.cy = (kTop + (h - rb) / 2) * s;
        gp.hw = w / 2 * s;
        gp.hh = (h + rb) / 2 * s;
        gp.radius = rb * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction * 0.5f;
        gp.blurLod = 3.4f * std::max(m_settings.frost, 0.6f) * std::sqrt(s);  // heavy frost: content stays readable
        gp.darkness = std::min(1.f, m_settings.darkness + 0.22f);
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = std::max(m_settings.glassOpacity, 0.85f);
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = static_cast<float>(pw);
        gp.canvasH = static_cast<float>(ph);
        gp.fadeOut = std::clamp(m_vanish.value, 0.f, 1.f);
        m_renderer.DrawGlass(gp, srv);
    }

    ID2D1DeviceContext* ctx = m_renderer.BeginDraw(m_dpi, !frost);
    if (!ctx) return;
    EnsureResources(ctx);
    ctx->SetTransform(L10n::Frame(D2D1::Matrix3x2F::Identity(), kCanvasW));
    const bool gone = m_vanish.value > 0.98f;
    const float shown = 1.f - std::clamp(m_vanish.value, 0.f, 1.f);
    if (w > 1.f && m_res.solid && !gone) {
        ComPtr<ID2D1Factory> factory;
        ctx->GetFactory(&factory);
        ComPtr<ID2D1PathGeometry> path;
        ComPtr<ID2D1GeometrySink> sink;
        const float L = cx - w / 2, R = cx + w / 2, T = kTop, B = kTop + h;
        if (SUCCEEDED(factory->CreatePathGeometry(&path)) && SUCCEEDED(path->Open(&sink))) {
            const auto arc = [&](D2D1_POINT_2F to, float r, D2D1_SWEEP_DIRECTION dir) {
                if (r < 0.05f) sink->AddLine(to);  // a sharp corner
                else sink->AddArc({to, {r, r}, 0.f, dir, D2D1_ARC_SIZE_SMALL});
            };
            sink->BeginFigure({L - sr, T - 1.f}, D2D1_FIGURE_BEGIN_FILLED);  // 1 px above: no seam at the edge
            sink->AddLine({R + sr, T - 1.f});
            sink->AddLine({R + sr, T});
            arc({R, T + sr}, sr, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
            sink->AddLine({R, B - rb});
            arc({R - rb, B}, rb, D2D1_SWEEP_DIRECTION_CLOCKWISE);
            sink->AddLine({L + rb, B});
            arc({L, B - rb}, rb, D2D1_SWEEP_DIRECTION_CLOCKWISE);
            sink->AddLine({L, T + sr});
            arc({L - sr, T}, sr, D2D1_SWEEP_DIRECTION_COUNTER_CLOCKWISE);
            sink->EndFigure(D2D1_FIGURE_END_CLOSED);
            sink->Close();
        }
        // soft shadow that deepens as the island drops further out of the edge
        const float depth = std::clamp((h - 34.f) / 120.f, 0.f, 1.f);
        if (depth > 0.01f && path && !Theme::g_hairlines) {  // the Sharp look uses a hairline instead
            for (int i = 3; i >= 1; --i) {
                // straight down only: it never spreads sideways toward the top bar
                ctx->SetTransform(L10n::Frame(D2D1::Matrix3x2F::Translation(0, i * 1.5f), kCanvasW));
                m_res.solid->SetColor(D2D1::ColorF(0, 0, 0, 0.08f * depth * shown / i));
                ctx->FillGeometry(path.Get(), m_res.solid.Get());
            }
            ctx->SetTransform(L10n::Frame(D2D1::Matrix3x2F::Identity(), kCanvasW));
        }
        if (path) {
            // obsidian, not pure black: it reads as hardware on OLED-black wallpapers; frosted: a light tint
            m_res.solid->SetColor(frost ? D2D1::ColorF(0.f, 0.f, 0.f, 0.22f * shown) : Theme::Obsidian(shown));
            ctx->FillGeometry(path.Get(), m_res.solid.Get());
            if (!frost && h > 12.f && R - L > 2.f * rb + 4.f) {  // a hairline of light along the bottom edge
                m_res.solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 0.08f * shown));
                ctx->DrawLine({L + rb, B - 0.75f}, {R - rb, B - 0.75f}, m_res.solid.Get(), 0.75f);
            }
            // a whisper of a rim so it reads on black wallpapers too; brighter while hovered
            m_res.rim->SetStartPoint({cx, B});
            m_res.rim->SetEndPoint({cx, T});
            m_res.rim->SetOpacity((0.22f + 0.35f * std::clamp(m_hoverA.value, 0.f, 1.f)) * shown);
            ctx->DrawGeometry(path.Get(), m_res.rim.Get(), 0.8f);
            m_res.rim->SetOpacity(1.f);
            if (Theme::g_hairlines) {  // crisp 1 px outline separates it from the top bar without a shadow
                m_res.solid->SetColor(Theme::Hairline(shown));
                ctx->DrawGeometry(path.Get(), m_res.solid.Get(), 1.f);
            }
            if (m_focusTint) {  // Focus: amber edge
                m_res.solid->SetColor(D2D1::ColorF(1.f, 0.69f, 0.2f, 0.85f * shown));
                ctx->DrawGeometry(path.Get(), m_res.solid.Get(), 1.2f);
            }
            if (m_settings.islandGlow && !Calm() && m_media.hasSession && m_media.playing) {  // glows in the album's colour
                const float* t = MediaTint();
                m_res.solid->SetColor(D2D1::ColorF(t[0], t[1], t[2], 0.14f * shown));
                ctx->DrawGeometry(path.Get(), m_res.solid.Get(), 6.f);
                m_res.solid->SetColor(D2D1::ColorF(t[0], t[1], t[2], 0.65f * shown));
                ctx->DrawGeometry(path.Get(), m_res.solid.Get(), 1.4f);
            }
        }
        const bool layer = shown < 0.999f;
        if (layer) ctx->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                                         D2D1::IdentityMatrix(), shown), nullptr);
        DrawViews(ctx, {L, T, R, B});
        if (layer) ctx->PopLayer();
    }
    if (m_res.solid) DrawPrivacy(ctx, cx + w / 2 + sr * 0.5f, kTop + h / 2);
    m_renderer.EndDrawAndPresent();
}

LRESULT CALLBACK Island::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* cs = reinterpret_cast<CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
        reinterpret_cast<Island*>(cs->lpCreateParams)->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<Island*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Island::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    const float scale = m_dpi / 96.f;
    switch (msg) {
    case kMsgLyrics: {
        std::unique_ptr<LyricsResult> r(reinterpret_cast<LyricsResult*>(lp));
        if (r && r->key == m_lyricsKey) {
            m_lyrics = std::move(r->lines);
            m_lyricIdx = -1;
            ScheduleLyric();
            UpdateTargets();
        }
        return 0;
    }
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;  // clicking the island never steals focus

    case WM_MOUSEMOVE: {
        const float x = L10n::MirrorX(m_hwnd, GET_X_LPARAM(lp)) / scale, y = GET_Y_LPARAM(lp) / scale;
        if (!m_tracking) {
            TRACKMOUSEEVENT t{sizeof(t), TME_LEAVE, m_hwnd, 0};
            TrackMouseEvent(&t);
            m_tracking = true;
        }
        if (!m_hovered) {
            m_hovered = true;
            KillTimer(m_hwnd, kTimerCollapse);
            m_hoverA.target = 1.f;  // the glow answers at once...
            // ...the shape waits 70 ms of "hover intent", so sweeping the mouse across the top of
            // the screen doesn't pop the island open on the way past.
            if (m_state == IslandState::Idle && !m_settings.islandClickOnly) SetTimer(m_hwnd, kTimerHoverIntent, 70, nullptr);
            Kick();
        }
        if (std::fabs(m_specX.target - x) > 0.5f) {
            m_specX.target = x;
            Kick();
        }
        if (m_seeking) {
            const float f = std::clamp((x - (m_seekRc.left + 4.f)) / std::max(m_seekRc.right - m_seekRc.left - 8.f, 1.f), 0.f, 1.f);
            if (std::fabs(f - m_seekFrac) > 0.0005f) {
                m_seekFrac = f;
                Kick();
            }
            return 0;
        }
        if (const bool hs = m_view == kExpMedia && InRect(m_seekRc, x, y), ho = m_view == kExpMedia && InRect(m_outRc, x, y);
            hs != m_hoverSeek || ho != m_hoverOut) {
            m_hoverSeek = hs;
            m_hoverOut = ho;
            Kick();
        }
        if (m_pressShelf >= 0 && (GetKeyState(VK_LBUTTON) & 0x8000)) {
            const int dx = GET_X_LPARAM(lp) - m_pressPt.x, dy = GET_Y_LPARAM(lp) - m_pressPt.y;
            if (dx * dx + dy * dy > 36) {  // moved: drag the file out of the shelf
                const int idx = m_pressShelf;
                m_pressShelf = -1;
                ReleaseCapture();
                DragOut(idx);
                return 0;
            }
        }
        if (const int hp = HitShelfPill(x, y); hp != m_hoverPill) {
            m_hoverPill = hp;
            Kick();
        }
        if (const int hc = HitClip(x, y); hc != m_hoverClip) {
            m_hoverClip = hc;
            Kick();
        }
        if (const int ht = HitTab(x, y); ht != m_hoverTab) {
            m_hoverTab = ht;
            Kick();
        }
        if (const int task = HitTask(x, y); task != m_hoverTask) {
            m_hoverTask = task;
            Kick();
        }
        if (const int hm = HitTimer(x, y); hm != m_hoverTimer) {
            m_hoverTimer = hm;
            Kick();
        }
        const int btn = HitButton(x, y);
        if (btn != m_hoverBtn) {
            m_hoverBtn = btn;
            for (int i = 0; i < 3; ++i) m_btnA[i].target = i == btn ? 1.f : 0.f;
            Kick();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        m_hovered = false;
        m_hoverBtn = -1;
        m_hoverClip = -1;
        m_hoverTab = m_hoverTimer = m_hoverTask = -1;
        for (auto& b : m_btnA) b.target = 0.f;
        m_hoverA.target = 0.f;
        SetTimer(m_hwnd, kTimerCollapse, m_state == IslandState::Expanded ? 1200 : 300, nullptr);
        Kick();
        return 0;

    case WM_LBUTTONDOWN: {
        const float x = L10n::MirrorX(m_hwnd, GET_X_LPARAM(lp)) / scale, y = GET_Y_LPARAM(lp) / scale;
        if (HitBubble(x, y)) {  // the second bubble: open what it shows
            if (m_bubbleKind == kBubbleLive && !m_lives.empty()) {
                ShowActivity(m_lives.back().act);
            } else {
                KillTimer(m_hwnd, kTimerHoverIntent);
                m_tab = 0;
                SetState(IslandState::Expanded);
                Impulse(1.f);
            }
            m_openedOnPress = true;
            return 0;
        }
        if (m_view == kExpMedia && m_media.duration > 0 && InRect(m_seekRc, x, y)) {
            m_seeking = true;
            m_seekFrac = std::clamp((x - (m_seekRc.left + 4.f)) / std::max(m_seekRc.right - m_seekRc.left - 8.f, 1.f), 0.f, 1.f);
            SetCapture(m_hwnd);
            KillTimer(m_hwnd, kTimerCollapse);
            Kick();
            return 0;
        }
        m_pressShelf = HitShelf(x, y);
        m_pressClip = HitClip(x, y);
        if (m_pressShelf >= 0) {
            m_pressPt = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            SetCapture(m_hwnd);
        }
        // Open on press, not release: the spring starts ~100 ms sooner, which is what makes a
        // click feel instant. (Only a plain click on a closed island; buttons still act on release.)
        if (m_view == kIdleLive && !m_lives.empty()) {  // a resting live activity: its card
            ShowActivity(LiveShown());
            return 0;
        }
        if (m_state != IslandState::Expanded && m_view != kActivity && m_view != kOsd && m_pressShelf < 0 &&
            m_pressClip < 0 && HitButton(x, y) < 0) {
            KillTimer(m_hwnd, kTimerHoverIntent);
            SetState(IslandState::Expanded);
            Impulse(1.f);
            m_openedOnPress = true;
        }
        return 0;
    }
    case WM_CAPTURECHANGED:
        m_pressShelf = -1;
        if (m_seeking) {  // lost the mouse mid-drag: drop it, the bar goes back to the real position
            m_seeking = false;
            Kick();
        }
        return 0;
    case WM_MOUSEWHEEL:  // scroll over the island = volume, 2% per notch
        if ((m_view == kTimer || m_view == kIdleTimer) && m_timerOn) {  // ... over a timer: +/- one minute
            const LONGLONG step = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? 60000 : -60000;
            const ULONGLONG left = TimerLeft();
            const ULONGLONG next = static_cast<ULONGLONG>(std::max<LONGLONG>(1000, static_cast<LONGLONG>(left) + step));
            if (m_timerPaused) m_timerLeftPaused = next;
            else m_timerEnd = GetTickCount64() + next;
            m_timerTotal = std::max(m_timerTotal, next);
            m_timerShownSec = 0;
            Impulse(0.2f);
            Kick();
            return 0;
        }
        if (m_view == kClips) {  // ... except over the clipboard shelf: page through it
            const int maxFirst = std::max(0, static_cast<int>(m_clipView.size()) - kClipCards);
            m_clipFirst = std::clamp(m_clipFirst + (GET_WHEEL_DELTA_WPARAM(wp) < 0 ? 1 : -1), 0, maxFirst);
            Kick();
            return 0;
        }
        if (m_view == kIdleLive && m_lives.size() > 1) {  // ... over stacked activities: step through them
            const int n = static_cast<int>(m_lives.size());
            int cur = m_liveSel < 0 || m_liveSel >= n ? n - 1 : m_liveSel;
            cur = (cur + (GET_WHEEL_DELTA_WPARAM(wp) < 0 ? 1 : n - 1)) % n;
            m_liveSel = cur == n - 1 ? -1 : cur;
            Kick();
            return 0;
        }
        if (m_view == kExpMedia && !m_media.source.empty()) {  // ... over the music card: just the music app
            float level = 0.f;
            const float delta = GET_WHEEL_DELTA_WPARAM(wp) / static_cast<float>(WHEEL_DELTA) * 0.05f;
            if (AudioMixer::NudgeSource(m_media.source, delta, level)) {
                m_appVolPct = static_cast<int>(std::lround(level * 100.f));
                m_cardVolPct = m_appVolPct;
                SetTimer(m_hwnd, kTimerAppVol, 1500, nullptr);
                Kick();
                return 0;
            }
        }
        if (onScrollVolume) onScrollVolume(GET_WHEEL_DELTA_WPARAM(wp) / static_cast<float>(WHEEL_DELTA) * 0.02f);
        return 0;
    case WM_MOUSEHWHEEL: {  // sideways swipe (touchpad / tilt wheel) = next / previous track
        m_hscroll += GET_WHEEL_DELTA_WPARAM(wp);
        if (std::abs(m_hscroll) >= 2 * WHEEL_DELTA) {
            const DWORD now = GetTickCount();
            if (m_media.hasSession && now - m_lastSkip > 700 && onMediaCommand) {
                onMediaCommand(m_hscroll > 0 ? MediaCommand::Next : MediaCommand::Previous);
                if (!Calm()) m_w.velocity += (m_hscroll > 0 ? 1.f : -1.f) * 160.f;  // the pill lurches the way you swiped
                Kick();
                m_lastSkip = now;
            }
            m_hscroll = 0;
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const float x = L10n::MirrorX(m_hwnd, GET_X_LPARAM(lp)) / scale, y = GET_Y_LPARAM(lp) / scale;
        if (m_seeking) {  // let go of the progress bar: jump there
            m_seeking = false;
            ReleaseCapture();
            const double to = m_seekFrac * m_media.duration;
            m_media.position = to;  // optimistic, like play / pause
            LARGE_INTEGER now;
            QueryPerformanceCounter(&now);
            m_media.stampQpc = now.QuadPart;
            if (onSeek) onSeek(to);
            Kick();
            return 0;
        }
        if (m_openedOnPress) {  // the press already opened it
            m_openedOnPress = false;
            return 0;
        }
        if (m_view == kExpMedia && InRect(m_outRc, x, y)) {
            if (onOutputMenu) {
                POINT pt;
                GetCursorPos(&pt);
                onOutputMenu(pt);
            }
            return 0;
        }
        if (m_pressShelf >= 0) {  // click without dragging: open the file
            const int idx = m_pressShelf;
            m_pressShelf = -1;
            ReleaseCapture();
            if (HitShelf(x, y) == idx && idx < static_cast<int>(m_shelf.size()))
                ShellExecuteW(nullptr, nullptr, m_shelf[idx].path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            return 0;
        }
        if (const int tab = HitTab(x, y); tab >= 0) {
            if (tab != m_tab) {
                SelectTab(tab);
                UpdateTargets();
                Impulse(0.35f);
            }
            return 0;
        }
        if (m_view == kExpClock && m_state == IslandState::Expanded) {
            const D2D1_RECT_F pill = PillRect(kExpClock);
            for (int i = 0; i < 2; ++i) {
                const D2D1_RECT_F w = ClockWidget(pill, i);
                if (x >= w.left && x <= w.right && y >= w.top && y <= w.bottom) {
                    SelectTab(i == 0 ? 4 : 3);
                    UpdateTargets();
                    Impulse(0.35f);
                    return 0;
                }
            }
        }
        if (const int task = HitTask(x, y); task >= 0) {
            if (onTaskDone) onTaskDone(task);
            return 0;
        }
        if (const int t = HitTimer(x, y); t == 20 || t == 21) {  // stopwatch: start / stop, reset
            if (t == 21) {
                m_swOn = false;
                m_swHeld = 0;
                KillTimer(m_hwnd, kTimerStopwatch);
            } else if (m_swOn) {
                m_swHeld = StopwatchMs();
                m_swOn = false;
                KillTimer(m_hwnd, kTimerStopwatch);
            } else {
                m_swStart = GetTickCount64();
                m_swOn = true;
                SetTimer(m_hwnd, kTimerStopwatch, 100, nullptr);
            }
            Kick();
            return 0;
        } else if (t >= 0) {
            if (t < 5) {
                StartTimer(kTimerPresets[t]);
            } else if (t == 10) {  // pause / resume
                if (m_timerPaused) {
                    m_timerEnd = GetTickCount64() + m_timerLeftPaused;
                    m_timerPaused = false;
                    SetTimer(m_hwnd, kTimerCountdown, 250, nullptr);
                } else {
                    m_timerLeftPaused = TimerLeft();
                    m_timerPaused = true;
                    KillTimer(m_hwnd, kTimerCountdown);
                }
            } else {  // cancel
                m_timerOn = m_timerPaused = false;
                KillTimer(m_hwnd, kTimerCountdown);
            }
            UpdateTargets();
            Impulse(0.4f);
            Kick();
            return 0;
        }
        if (const int pill = HitShelfPill(x, y); pill > 0) {
            std::vector<std::wstring> paths;
            for (const auto& it : m_shelf) paths.push_back(it.path);
            if (onShelfAction) onShelfAction(pill, paths);
            Impulse(0.4f);
            return 0;
        }
        switch (HitShelfButton(x, y)) {
        case 3:
            m_shelf.clear();
            UpdateTargets();
            Impulse(0.6f);
            return 0;
        case 6:
            if (onClipsCleared) onClipsCleared();  // comes back as SetClips({})
            Impulse(0.6f);
            return 0;
        case 7:  // search: take the keyboard (the click was ours, so Windows allows it)
            m_clipSearch = !m_clipSearch;
            if (m_clipSearch) {
                SetForegroundWindow(m_hwnd);
                SetFocus(m_hwnd);
            } else {
                EndClipSearch();
            }
            Impulse(0.3f);
            Kick();
            return 0;
        }
        if (m_pressClip >= 0 && HitClipPin(x, y) == m_pressClip) {
            const int idx = m_pressClip;
            m_pressClip = -1;
            if (onClipPinned) onClipPinned(idx);
            Impulse(0.4f);
            Kick();
            return 0;
        }
        if (m_pressClip >= 0) {
            const int idx = m_pressClip;
            m_pressClip = -1;
            if (HitClip(x, y) == idx && onClipChosen) {
                EndClipSearch();
                onClipChosen(idx);  // the app copies it; it moves to the front
                m_copiedAt = GetTickCount();
                m_clipFirst = 0;
                Impulse(0.5f);
                KillTimer(m_hwnd, kTimerCollapse);
                SetTimer(m_hwnd, kTimerCollapse, 900, nullptr);  // "Copied", then out of the way
                Kick();
            }
            return 0;
        }
        const int btn = HitButton(x, y);
        if (btn >= 0) {
            if (btn == 1) {  // optimistic: flip play state now, the session confirms shortly
                m_media.position = MediaPosition();
                LARGE_INTEGER now;
                QueryPerformanceCounter(&now);
                m_media.stampQpc = now.QuadPart;
                m_media.playing = !m_media.playing;
                UpdateTargets();
            }
            if (onMediaCommand) onMediaCommand(static_cast<MediaCommand>(btn));
            m_btnA[btn].velocity += 12.f;  // button flash
            Impulse(0.35f);
            return 0;
        }
        if (m_view == kActivity) {
            const D2D1_RECT_F rc = PillRect(kActivity), b = ActivityButton(rc, 1), b2 = ActivityButton(rc, 2);
            const int button = !m_activity.button.empty() && x >= b.left && x <= b.right && y >= b.top && y <= b.bottom ? 1
                               : !m_activity.button2.empty() && x >= b2.left && x <= b2.right && y >= b2.top && y <= b2.bottom ? 2
                                                                                                                            : 0;
            const IslandActivity act = m_activity;
            m_activityActive = false;
            KillTimer(m_hwnd, kTimerActivity);
            UpdateTargets();
            Impulse(0.5f);
            if (onActivity) onActivity(act, button);
            return 0;
        }
        if (m_view == kOsd) {  // tap to dismiss
            m_osdActive = false;
            KillTimer(m_hwnd, kTimerOsd);
            UpdateTargets();
            return 0;
        }
        // click-only: a click on the open island closes it; otherwise it steps back to the peek
        SetState(m_state == IslandState::Expanded ? (m_settings.islandClickOnly ? IslandState::Idle : IslandState::Peek)
                                                  : IslandState::Expanded);
        Impulse(1.f);
        return 0;
    }
    case WM_CHAR:
        if (!m_clipSearch) break;
        if (wp == VK_ESCAPE) {
            EndClipSearch();
            SetState(IslandState::Idle);
        } else if (wp == VK_BACK) {
            if (!m_clipQuery.empty()) m_clipQuery.pop_back();
        } else if (wp == VK_RETURN) {  // copy the first match
            if (!m_clipView.empty() && onClipChosen) {
                const int idx = m_clipView[0];
                EndClipSearch();
                onClipChosen(idx);
                m_copiedAt = GetTickCount();
                SetTimer(m_hwnd, kTimerCollapse, 900, nullptr);
            }
        } else if (wp >= 32 && m_clipQuery.size() < 40) {
            m_clipQuery += static_cast<wchar_t>(wp);
        }
        m_clipFirst = 0;
        RebuildClipView();
        Kick();
        return 0;
    case WM_KILLFOCUS:
        if (m_clipSearch) {
            m_clipSearch = false;  // keep the filter until the island closes
            Kick();
            if (!m_hovered) SetTimer(m_hwnd, kTimerCollapse, 400, nullptr);
        }
        break;
    case WM_RBUTTONUP: {
        const int item = HitShelf(L10n::MirrorX(m_hwnd, GET_X_LPARAM(lp)) / scale, GET_Y_LPARAM(lp) / scale);
        const int clip = HitClip(L10n::MirrorX(m_hwnd, GET_X_LPARAM(lp)) / scale, GET_Y_LPARAM(lp) / scale);
        if (clip >= 0) {  // right-click a clip: forget it
            if (onClipRemoved) onClipRemoved(clip);
            Impulse(0.3f);
            return 0;
        }
        if (item >= 0) {  // right-click a held file: take it off the shelf
            m_shelf.erase(m_shelf.begin() + item);
            UpdateTargets();
            Impulse(0.3f);
            return 0;
        }
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(m_hwnd, &pt);
        if (onContextMenu) onContextMenu(pt);
        return 0;
    }
    case WM_TIMER:
        switch (wp) {
        case kTimerStopwatch:  // only worth drawing while it can be seen
            if (m_view == kTimer) Kick();
            return 0;
        case kTimerAppVolRead: {  // the card has opened: now read the music app's volume (off the opening frames)
            KillTimer(m_hwnd, kTimerAppVolRead);
            float level = 0.f;
            if (m_view == kExpMedia && AudioMixer::SourceVolume(m_media.source, level)) {
                m_cardVolPct = static_cast<int>(std::lround(level * 100.f));
                Kick();
            }
            return 0;
        }
        case kTimerAppVol:
            KillTimer(m_hwnd, kTimerAppVol);
            m_appVolPct = -1;
            Kick();
            return 0;
        case kTimerHoverIntent:
            KillTimer(m_hwnd, kTimerHoverIntent);
            if (m_hovered && m_state == IslandState::Idle)
                SetState(m_settings.islandHoverOpen ? IslandState::Expanded : IslandState::Peek);
            break;
        case kTimerCollapse:
            KillTimer(m_hwnd, kTimerCollapse);
            if (!m_hovered && !m_clipSearch) SetState(IslandState::Idle);
            break;
        case kTimerClipCaret:
            KillTimer(m_hwnd, kTimerClipCaret);
            if (m_clipSearch && m_view == kClips) Kick();
            break;
        case kTimerClock:
            KillTimer(m_hwnd, kTimerClock);
            m_clockOn = false;
            if (m_view == kPeekClock || m_view == kExpClock ||
                (m_view == kNone && (m_settings.islandIdle == 1 || m_settings.islandIdle == 4) && !Vanished())) {
                UpdateInfo();
                ScheduleClock();
                m_clockOn = true;
                if (m_view == kNone && m_settings.islandIdle == 4) UpdateTargets();  // a meeting came within the hour
                Kick();  // one frame to show the new minute
            }
            break;
        case kTimerOsd:
            KillTimer(m_hwnd, kTimerOsd);
            m_osdActive = false;
            UpdateTargets();
            break;
        case kTimerActivity:
            KillTimer(m_hwnd, kTimerActivity);
            if (m_hovered) {  // reading it: stay until the mouse leaves
                SetTimer(m_hwnd, kTimerActivity, 1500, nullptr);
                break;
            }
            m_activityActive = false;
            UpdateTargets();
            Impulse(0.3f);
            break;
        case kTimerProgress:
            Kick();  // one frame: move the progress bar
            break;
        case kTimerLyric:
            ScheduleLyric();
            break;
        case kTimerQuiet:  // typing paused (or held long enough): show what was waiting, newest last
            if (isTyping && isTyping() && GetTickCount64() - m_heldSince < 20000) break;
            KillTimer(m_hwnd, kTimerQuiet);
            if (!m_held.empty()) {
                std::vector<IslandActivity> held;
                held.swap(m_held);
                const bool quiet = m_settings.quietWhileBusy;
                m_settings.quietWhileBusy = false;  // don't hold it again
                ShowActivity(held.back());
                m_settings.quietWhileBusy = quiet;
            }
            break;
        case kTimerCountdown:
            TimerTick();
            break;
        case kTimerLiveGc:
            ExpireLives();
            break;
        case kTimerMeter:
            UpdateMeter();
            break;
        case kTimerTrim:
            KillTimer(m_hwnd, kTimerTrim);
            m_trimPending = false;
            // Only trim while truly at rest; otherwise the next settle re-arms the timer.
            if (m_state == IslandState::Idle && !m_osdActive && !m_animating)
                SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
            break;
        }
        return 0;


    case WM_DPICHANGED:
        m_dpi = static_cast<float>(HIWORD(wp));
        Layout();
        Kick();
        return 0;

    case WM_DISPLAYCHANGE:
    case WM_SETTINGCHANGE:
        Layout();
        Kick();
        return 0;

    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}

// ---------------------------------------------------------------- Phase 5

void Island::SetTopInset(float inset) {
    m_insetWanted = inset;
    ApplyTop();
}

void Island::ApplyTop() {
    const float inset = Notch() ? 0.f : m_insetWanted;  // a notch hangs from the very edge
    if (kTop == inset) return;
    kTop = inset;
    if (m_hwnd) {
        Layout();
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    Kick();
}

void Island::SetPrivacy(bool camera, bool microphone) {
    if (camera == m_camera && microphone == m_mic) return;
    const bool newlyOn = (camera && !m_camera) || (microphone && !m_mic);
    m_camera = camera;
    m_mic = microphone;
    m_camA.target = camera ? 1.f : 0.f;
    m_micA.target = microphone ? 1.f : 0.f;
    m_lastRgn = {};
    if (newlyOn) Impulse(0.25f);
    UpdateTargets();  // "hide while idle" reappears while the camera or mic is in use
}

Island::Bubble Island::SecondBubble() const {
    if (Notch() || m_state != IslandState::Idle || m_vanish.target > 0.5f) return kBubbleNone;
    const bool music = m_media.hasSession && !m_media.title.empty() && m_media.playing;
    if (m_view == kIdleTimer) return !m_lives.empty() ? kBubbleLive : music ? kBubbleMusic : kBubbleNone;
    if (m_view == kIdleLive) return music ? kBubbleMusic : kBubbleNone;
    return kBubbleNone;
}

void Island::DrawBubble(ID2D1DeviceContext* ctx, float left, float cy, float h) {
    const float a = std::clamp(m_bubA.value, 0.f, 1.f), k = std::clamp(m_bubA.value, 0.f, 1.15f);
    const float r = h / 2 * k, bx = left - 6.f - h / 2;
    if (r < 0.5f) return;
    m_res.solid->SetColor(D2D1::ColorF(0, 0, 0, 0.35f * a));  // soft halo: readable on any wallpaper
    ctx->FillEllipse({{bx, cy + 1.f}, r + 1.5f, r + 1.5f}, m_res.solid.Get());
    m_res.solid->SetColor(Theme::Card(0.96f * a));
    ctx->FillEllipse({{bx, cy}, r, r}, m_res.solid.Get());
    m_res.solid->SetColor(White(0.14f * a));
    ctx->DrawEllipse({{bx, cy}, r - 0.5f, r - 0.5f}, m_res.solid.Get(), 1.f);
    if (m_bubbleKind == kBubbleMusic) {
        const float ar = r - 3.f;
        DrawArt(ctx, {bx - ar, cy - ar, bx + ar, cy + ar}, ar, a);
    } else if (m_bubbleKind == kBubbleLive && !m_lives.empty()) {
        // the activity the pill isn't showing (with a timer up, that's the newest one)
        const IslandActivity& l = m_lives.back().act;
        const D2D1_COLOR_F col = l.hasAccent ? D2D1::ColorF(((l.accent >> 16) & 0xFF) / 255.f, ((l.accent >> 8) & 0xFF) / 255.f,
                                                            (l.accent & 0xFF) / 255.f)
                                             : Theme::Accent(1.f);
        DrawRing(ctx, bx, cy, r - 4.5f, l.progress, l.tick, col, a);
    }
}

bool Island::HitBubble(float x, float y) const {
    if (m_bubA.target < 0.5f) return false;
    const float h = std::max(m_h.value, 1.f), cx = kCanvasW / 2 - std::max(m_w.value, 1.f) / 2 - 6.f - h / 2;
    const float cy = kTop + h / 2, dx = x - cx, dy = y - cy;
    return dx * dx + dy * dy <= (h / 2 + 3.f) * (h / 2 + 3.f);
}

void Island::DrawPrivacy(ID2D1DeviceContext* ctx, float right, float cy) {
    float x = right + 4.f;
    const struct {
        float a;
        const float* color;
    } dots[2] = {{m_camA.value, kCamGreen}, {m_micA.value, kMicOrange}};
    for (const auto& d : dots) {
        if (d.a < 0.01f) continue;
        const float a = std::clamp(d.a, 0.f, 1.2f);
        x += 10.f * a;  // springs out of the pill
        const float o = std::min(a, 1.f);
        m_res.solid->SetColor(D2D1::ColorF(0, 0, 0, 0.45f * o));  // halo: readable on any wallpaper
        ctx->FillEllipse({{x, cy}, 6.5f, 6.5f}, m_res.solid.Get());
        m_res.solid->SetColor(Rgb(d.color, 0.35f * o));
        ctx->FillEllipse({{x, cy}, 5.5f, 5.5f}, m_res.solid.Get());
        m_res.solid->SetColor(Rgb(d.color, o));
        ctx->FillEllipse({{x, cy}, 3.6f * a, 3.6f * a}, m_res.solid.Get());
        x += 5.f;
    }
}

float Island::Bar(int i, float fallback) const {
    if (!m_meterOn) return fallback;
    return 3.f + 13.f * m_bars[i];
}

void Island::UpdateMeter() {
    if (!peakSource) return;
    m_meterT += 0.05;
    const float p = std::pow(std::clamp(peakSource(), 0.f, 1.f), 0.6f);
    static constexpr float kFreq[4] = {7.1f, 11.3f, 5.3f, 9.7f};
    bool changed = false;
    for (int i = 0; i < 4; ++i) {
        // one peak meter, four "bands": each bar wobbles at its own rate around the level
        const float wob = 0.55f + 0.45f * std::sin(static_cast<float>(m_meterT) * kFreq[i] + i * 1.7f);
        const float target = std::clamp(p * wob * 1.25f, 0.08f, 1.f);
        const float k = target > m_bars[i] ? 0.65f : 0.22f;  // fast attack, slow release
        const float next = m_bars[i] + (target - m_bars[i]) * k;
        changed = changed || std::fabs(next - m_bars[i]) > 0.01f;
        m_bars[i] = next;
    }
    if (changed) Kick();  // silence: no frames at all
}

IslandShape Island::ShapeOf(View v) const {
    const int size = std::clamp(m_settings.islandSize, 0, 2);
    if (v == kNone && Notch() && m_slim) return {84.f, 7.f, 3.5f};  // a thin sliver over fullscreen / maximized windows
    if (v == kNone && m_slim) {  // the floating pill over fullscreen / maximized windows: a quarter of its size
        const Shape idle = kIdleShapes[size];
        return {idle.w / 2.f, idle.h / 2.f, idle.r / 2.f};
    }
    if (v == kNone) {
        Shape idle = Notch() ? kNotchIdle[size] : kIdleShapes[size];
        if (m_settings.islandIdle == 4 && NextSoon()) idle.w = std::max(idle.w, 210.f);  // room for "Standup · 12m"
        return idle;
    }
    Shape s = kShapes[v];
    if (Notch()) {  // one-line views: thinner, still room for their content
        if (v == kIdleMedia) s.h = 28.f;
        else if (v == kPeekClock || v == kOsd) s.h = 34.f;
        else if (v == kPeekMedia) s.h = 44.f;
        else if (v == kActivity) s.h = 46.f;
        else if (v == kIdleTimer || v == kIdleLive) s = {184.f, 24.f, 12.f};
    }
    if (v == kActivity && !m_activity.button2.empty()) s.w += 86.f;  // room for the second button
    if (v == kShelf && !m_shelf.empty() && !m_dragOver) s.h += 30.f;  // a row of actions for the held files
    return s;
}

D2D1_RECT_F Island::PillRect(View v) const {
    const Shape s = ShapeOf(v);
    const float cx = kCanvasW / 2;
    return {cx - s.w / 2, kTop, cx + s.w / 2, kTop + s.h};
}

void Island::OnDragHover(bool over) {
    m_dragOver = over;
    KillTimer(m_hwnd, kTimerCollapse);
    if (over) {
        if (m_state == IslandState::Idle)
            SetState(IslandState::Expanded);
        else
            UpdateTargets();
        Impulse(0.4f);
    } else {
        UpdateTargets();
        if (!m_hovered) SetTimer(m_hwnd, kTimerCollapse, 400, nullptr);
    }
}

void Island::OnFilesDropped(const std::vector<std::wstring>& files) {
    m_dragOver = false;
    for (const auto& f : files) {
        bool dup = false;
        for (const auto& it : m_shelf) dup = dup || !_wcsicmp(it.path.c_str(), f.c_str());
        if (dup || m_shelf.size() >= kShelfMax) continue;
        ShelfItem item;
        item.path = f;
        const size_t slash = f.find_last_of(L"\\/");
        item.name = slash == std::wstring::npos ? f : f.substr(slash + 1);
        m_shelf.push_back(std::move(item));
    }
    if (!m_shelf.empty()) SelectTab(2);
    SetState(IslandState::Expanded);
    Impulse(0.8f);
    if (!m_hovered) SetTimer(m_hwnd, kTimerCollapse, 2500, nullptr);
}

int Island::HitShelf(float x, float y) const {
    if (m_view != kShelf || m_shelf.empty()) return -1;
    const D2D1_RECT_F rc = PillRect(kShelf);
    if (y < rc.top + 38 || y > rc.top + 112) return -1;
    const int visible = static_cast<int>(std::min<size_t>(m_shelf.size(), kShelfSlots));
    const int i = static_cast<int>(std::floor((x - (rc.left + 22)) / kShelfSlot));
    if (i < 0 || i >= visible) return -1;
    if (i == kShelfSlots - 1 && m_shelf.size() > kShelfSlots) return -1;  // the "+N" tile
    return i;
}

int Island::HitShelfButton(float x, float y) const {
    auto near_ = [&](float bx, float by) { return (x - bx) * (x - bx) + (y - by) * (y - by) <= 15.f * 15.f; };
    if (m_view == kClips && !m_clips.empty()) {
        const D2D1_RECT_F rc = PillRect(kClips);
        if (near_(rc.right - 34, rc.top + 24)) return 6;
        if (near_(rc.right - 64, rc.top + 24)) return 7;
    }
    if (m_view == kShelf && !m_dragOver && !m_shelf.empty()) {
        const D2D1_RECT_F rc = PillRect(kShelf);
        if (near_(rc.right - 34, rc.top + 24)) return 3;
    }
    return -1;
}

void Island::DrawShelfButton(ID2D1DeviceContext* ctx, wchar_t glyph, float x, float y, float a) {
    m_res.solid->SetColor(White(0.12f * a));
    ctx->FillEllipse({{x, y}, 13.f, 13.f}, m_res.solid.Get());
    DrawGlyph(ctx, glyph, m_fmtIcon.Get(), {x - 13, y - 13, x + 13, y + 13}, White(0.9f * a));
    if (glyph == kGlyphTray) {  // count badge
        wchar_t n[8];
        swprintf_s(n, L"%zu", m_shelf.size());
        m_res.solid->SetColor(Rgb(m_settings.accent, a));
        ctx->FillEllipse({{x + 10, y - 9}, 7.f, 7.f}, m_res.solid.Get());
        m_res.solid->SetColor(D2D1::ColorF(0, 0, 0, a));
        L10n::DrawText(ctx, n, static_cast<UINT32>(wcslen(n)), m_fmtShelfName.Get(), {x + 3, y - 17, x + 17, y - 1},
                      m_res.solid.Get());
    }
}

void Island::EnsureShelfIcon(ShelfItem& item, ID2D1DeviceContext* ctx) {
    if (!item.wic && !item.tried && m_wic) {
        item.tried = true;
        ComPtr<IShellItemImageFactory> factory;
        HBITMAP hbm = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(item.path.c_str(), nullptr, IID_PPV_ARGS(&factory))) &&
            SUCCEEDED(factory->GetImage({96, 96}, SIIGBF_BIGGERSIZEOK, &hbm))) {  // thumbnails for photos too
            m_wic->CreateBitmapFromHBITMAP(hbm, nullptr, WICBitmapUsePremultipliedAlpha, &item.wic);
            DeleteObject(hbm);
            // Photo thumbnails come back with alpha = 0: make them opaque.
            UINT w = 0, h = 0;
            ComPtr<IWICBitmapLock> lock;
            if (item.wic && SUCCEEDED(item.wic->GetSize(&w, &h))) {
                const WICRect all{0, 0, static_cast<INT>(w), static_cast<INT>(h)};
                if (SUCCEEDED(item.wic->Lock(&all, WICBitmapLockRead | WICBitmapLockWrite, &lock))) {
                    UINT size = 0, stride = 0;
                    BYTE* px = nullptr;
                    lock->GetStride(&stride);
                    if (SUCCEEDED(lock->GetDataPointer(&size, &px)) && px) {
                        bool anyAlpha = false;
                        for (UINT i = 3; i < size && !anyAlpha; i += 4) anyAlpha = px[i] != 0;
                        if (!anyAlpha)
                            for (UINT i = 3; i < size; i += 4) px[i] = 0xFF;
                    }
                }
            }
        }
    }
    if (item.wic && (!item.bmp || item.gen != m_renderer.Generation())) {
        item.bmp.Reset();
        ctx->CreateBitmapFromWicBitmap(item.wic.Get(), nullptr, &item.bmp);
        item.gen = m_renderer.Generation();
    }
}

void Island::DrawIdle(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    if (m_slim) {  // a small light dash, so the island can still be found on a dark window
        const float x = (rc.left + rc.right) / 2, y = (rc.top + rc.bottom) / 2;
        const float w = std::min(rc.right - rc.left - 12.f, 56.f) / 2;
        m_res.solid->SetColor(White(0.75f * a));
        ctx->FillRoundedRectangle(Theme::Round({{x - w, y - 2.f, x + w, y + 2.f}, 2.f, 2.f}), m_res.solid.Get());
        return;
    }
    const float cy = (rc.top + rc.bottom) / 2, cx = (rc.left + rc.right) / 2;
    switch (m_settings.islandIdle) {
    case 1:  // clock
        if (m_shelf.empty()) {
            m_res.solid->SetColor(White(0.9f * a));
            ComPtr<IDWriteTextFormat> f = m_fmtSmall;
            const DWRITE_TEXT_ALIGNMENT old = f->GetTextAlignment();
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            L10n::DrawText(ctx, m_time, static_cast<UINT32>(wcslen(m_time)), f.Get(), rc, m_res.solid.Get());
            f->SetTextAlignment(old);
        }
        break;
    case 2: {  // battery: a tiny cell + percent, right-aligned
        const float bx = rc.right - 30.f;
        m_res.solid->SetColor(White(0.85f * a));
        ctx->DrawRoundedRectangle(Theme::Round({{bx, cy - 4.5f, bx + 17.f, cy + 4.5f}, 2.5f, 2.5f}), m_res.solid.Get(), 1.f);
        ctx->FillRectangle({bx + 18.f, cy - 1.5f, bx + 19.2f, cy + 1.5f}, m_res.solid.Get());
        const float lvl = std::clamp(m_battery / 100.f, 0.f, 1.f);
        m_res.solid->SetColor(m_charging ? D2D1::ColorF(0.2f, 0.84f, 0.35f, a)
                              : m_battery <= 20 ? D2D1::ColorF(1.f, 0.27f, 0.23f, a) : White(0.9f * a));
        ctx->FillRoundedRectangle(Theme::Round({{bx + 1.8f, cy - 2.7f, bx + 1.8f + 13.4f * lvl, cy + 2.7f}, 1.2f, 1.2f}), m_res.solid.Get());
        wchar_t pct[8];
        swprintf_s(pct, L"%d%%", m_battery);
        m_res.solid->SetColor(White(0.8f * a));
        L10n::DrawText(ctx, pct, static_cast<UINT32>(wcslen(pct)), m_fmtSmall.Get(), {rc.right - 72.f, rc.top, bx - 4.f, rc.bottom},
                      m_res.solid.Get());
        break;
    }
    case 4:  // smart: the next meeting in the last hour before it, else the time
        if (m_shelf.empty()) {
            int mins = 0;
            const bool soon = NextSoon(&mins);
            std::wstring text = m_time;
            if (soon) text = m_nextTitle + (mins <= 1 ? L"  \u00B7  now" : L"  \u00B7  " + std::to_wstring(mins) + L"m");
            m_res.solid->SetColor(soon && mins <= 10 ? D2D1::ColorF(1.f, 0.72f, 0.3f, 0.95f * a) : White(0.9f * a));
            ComPtr<IDWriteTextFormat> f = m_fmtSmall;
            const DWRITE_TEXT_ALIGNMENT old = f->GetTextAlignment();
            f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            L10n::DrawText(ctx, text.c_str(), static_cast<UINT32>(text.size()), f.Get(), {rc.left + 10.f, rc.top, rc.right - 10.f, rc.bottom},
                           m_res.solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            f->SetTextAlignment(old);
        }
        break;
    case 3: {  // CPU pulse: a dot that turns amber / red under load
        const D2D1_COLOR_F c = m_cpuBand == 2 ? D2D1::ColorF(1.f, 0.27f, 0.23f, a)
                               : m_cpuBand == 1 ? D2D1::ColorF(1.f, 0.7f, 0.1f, a)
                                                : D2D1::ColorF(0.2f, 0.84f, 0.35f, a);
        m_res.solid->SetColor({c.r, c.g, c.b, 0.25f * a});
        ctx->FillEllipse({{cx, cy}, 7.f, 7.f}, m_res.solid.Get());  // soft glow
        m_res.solid->SetColor(c);
        ctx->FillEllipse({{cx, cy}, 3.5f, 3.5f}, m_res.solid.Get());
        break;
    }
    default:
        break;
    }
    if (m_shelf.empty()) return;
    // tiny "you are holding files" hint at the left of the resting pill
    DrawGlyph(ctx, kGlyphTray, m_fmtIcon.Get(), {rc.left + 8, cy - 12, rc.left + 32, cy + 12}, White(0.75f * a));
    wchar_t n[8];
    swprintf_s(n, L"%zu", m_shelf.size());
    m_res.solid->SetColor(White(0.75f * a));
    L10n::DrawText(ctx, n, static_cast<UINT32>(wcslen(n)), m_fmtSmall.Get(), {rc.left + 34, rc.top, rc.left + 60, rc.bottom},
                  m_res.solid.Get());
}

void Island::DrawShelf(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float L = rc.left + 22, R = rc.right - 22, T = rc.top + (1.f - a) * 8.f;

    wchar_t title[48];
    if (m_shelf.empty())
        swprintf_s(title, L"Shelf");
    else
        swprintf_s(title, L10n::Tr(m_shelf.size() == 1 ? L"Shelf  ·  %zu file" : L"Shelf  ·  %zu files"), m_shelf.size());
    m_res.solid->SetColor(White(0.6f * a));
    L10n::DrawText(ctx, title, static_cast<UINT32>(wcslen(title)), m_fmtSmall.Get(), {L, T + 14, R, T + 34},
                  m_res.solid.Get());
    if (!m_dragOver && !m_shelf.empty()) DrawShelfButton(ctx, kGlyphClear, rc.right - 34, rc.top + 24, a);

    if (m_shelf.empty()) {  // empty shelf: show where to drop
        const D2D1_ROUNDED_RECT zone{{L, T + 42, R, T + 112}, 16, 16};
        m_res.solid->SetColor(White(0.35f * a));
        ctx->DrawRoundedRectangle(Theme::Round(zone), m_res.solid.Get(), 1.5f, m_res.dash.Get());
        const wchar_t hint[] = L"Drop to hold files here";
        m_res.solid->SetColor(White(0.8f * a));
        L10n::DrawText(ctx, hint, ARRAYSIZE(hint) - 1, m_fmtShelfName.Get(), {L, T + 70, R, T + 88}, m_res.solid.Get());
        return;
    }

    const size_t count = m_shelf.size();
    const size_t shown = count > kShelfSlots ? kShelfSlots - 1 : count;
    for (size_t i = 0; i < shown; ++i) {
        ShelfItem& it = m_shelf[i];
        EnsureShelfIcon(it, ctx);
        const float sx = L + i * kShelfSlot, cxs = sx + kShelfSlot / 2;
        const float lift = (m_pressShelf == static_cast<int>(i)) ? -2.f : 0.f;
        D2D1_RECT_F box{cxs - kShelfIcon / 2, T + 42 + lift, cxs + kShelfIcon / 2, T + 42 + kShelfIcon + lift};
        if (it.bmp) {
            const D2D1_SIZE_F bs = it.bmp->GetSize();
            const float sc = std::min(kShelfIcon / std::max(bs.width, 1.f), kShelfIcon / std::max(bs.height, 1.f));
            const float bw = bs.width * sc, bh = bs.height * sc;
            const D2D1_RECT_F dst{cxs - bw / 2, box.bottom - bh, cxs + bw / 2, box.bottom};
            L10n::DrawBitmap(ctx, it.bmp.Get(), dst, a, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
        } else {
            m_res.solid->SetColor(White(0.15f * a));
            ctx->FillRoundedRectangle(Theme::Round({box, 10, 10}), m_res.solid.Get());
        }
        m_res.solid->SetColor(White(0.8f * a));
        L10n::DrawText(ctx, it.name.c_str(), static_cast<UINT32>(it.name.size()), m_fmtShelfName.Get(),
                      {sx + 3, T + 92, sx + kShelfSlot - 3, T + 108}, m_res.solid.Get());
    }
    // actions: Zip, Copy paths, and picture conversions when there are pictures
    m_shelfPills.clear();
    if (!m_dragOver) {
        bool images = false;
        for (const auto& it : m_shelf) images |= ShelfActions::IsImage(it.path);
        struct P { int id; const wchar_t* label; };
        std::vector<P> pills = {{ShelfActions::Zip, L"Zip"}, {ShelfActions::CopyPaths, L"Copy paths"}};
        if (images) {
            pills.push_back({ShelfActions::ToPng, L"\u2192 PNG"});
            pills.push_back({ShelfActions::ToJpg, L"\u2192 JPG"});
            if (ShelfActions::CanWriteWebp()) pills.push_back({ShelfActions::ToWebp, L"\u2192 WebP"});
        }
        float px = L;
        const float py = T + 116;
        for (const P& p : pills) {
            const float w = 22.f + 6.6f * wcslen(p.label);
            const D2D1_RECT_F r{px, py, px + w, py + 24};
            const bool hot = m_hoverPill == p.id;
            m_res.solid->SetColor(White((hot ? 0.2f : 0.1f) * a));
            ctx->FillRoundedRectangle(Theme::Round({r, 12, 12}), m_res.solid.Get());
            m_res.solid->SetColor(White(0.9f * a));
            L10n::DrawText(ctx, p.label, static_cast<UINT32>(wcslen(p.label)), m_fmtShelfName.Get(), {r.left, r.top + 4, r.right, r.bottom},
                          m_res.solid.Get());
            m_shelfPills.push_back({p.id, r});
            px += w + 6.f;
        }
    }
    if (count > shown) {
        const float sx = L + shown * kShelfSlot, cxs = sx + kShelfSlot / 2;
        m_res.solid->SetColor(White(0.12f * a));
        ctx->FillRoundedRectangle(Theme::Round({{cxs - 22, T + 42, cxs + 22, T + 86}, 12, 12}), m_res.solid.Get());
        wchar_t more[16];
        swprintf_s(more, L"+%zu", count - shown);
        m_res.solid->SetColor(White(0.85f * a));
        L10n::DrawText(ctx, more, static_cast<UINT32>(wcslen(more)), m_fmtShelfName.Get(), {sx, T + 57, sx + kShelfSlot, T + 73},
                      m_res.solid.Get());
    }
}

void Island::DragOut(int index) {
    if (index < 0 || index >= static_cast<int>(m_shelf.size())) return;
    const std::wstring path = m_shelf[index].path;
    ComPtr<IShellItem> item;
    ComPtr<IDataObject> data;
    if (FAILED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&item))) ||
        FAILED(item->BindToHandler(nullptr, BHID_DataObject, IID_PPV_ARGS(&data)))) {
        Log(L"Shelf: cannot drag %s", path.c_str());
        return;
    }
    DWORD effect = DROPEFFECT_NONE;
    SHDoDragDrop(m_hwnd, data.Get(), nullptr, DROPEFFECT_COPY | DROPEFFECT_MOVE | DROPEFFECT_LINK, &effect);
    // Moved away (or deleted meanwhile): it no longer belongs on the shelf.
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        for (size_t i = 0; i < m_shelf.size(); ++i)
            if (m_shelf[i].path == path) {
                m_shelf.erase(m_shelf.begin() + static_cast<std::ptrdiff_t>(i));
                break;
            }
        UpdateTargets();
    }
    Kick();
}

// ---------------------------------------------------------------- Island 2.0: activities, resting content

void Island::ShowActivity(const IslandActivity& activity) {
    // Quiet while you work: GlassIsland's own notices always show; other cards never pop out over
    // a fullscreen app (they're kept in the Notification Center) and wait while the user types.
    if (m_settings.quietWhileBusy && activity.kind != IslandActivity::System) {
        if (m_slim && activity.kind == IslandActivity::Notification) return;
        if (isTyping && isTyping()) {
            if (m_held.empty()) m_heldSince = GetTickCount64();
            if (m_held.size() < 4) m_held.push_back(activity);
            SetTimer(m_hwnd, kTimerQuiet, 600, nullptr);
            return;
        }
    }
    if (m_hwnd) SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    m_activity = activity;
    m_activityBmp.Reset();
    m_activityActive = true;
    // shorter than before: a glance, then out of the way
    const UINT ms = activity.durationMs ? std::clamp<UINT>(activity.durationMs, 1500, 60000)
                    : activity.kind != IslandActivity::Notification ? 6000 : 3500;
    SetTimer(m_hwnd, kTimerActivity, ms, nullptr);
    if (onWake) onWake();
    UpdateTargets();
    Impulse(0.9f);  // drops out with a bounce
}

void Island::SetBattery(int percent, bool charging) {
    if (percent == m_battery && charging == m_charging) return;
    m_battery = percent;
    m_charging = charging;
    if (m_view == kNone && m_settings.islandIdle == 2) Kick();
}

void Island::SetCpuLoad(float load) {
    const int band = load > 0.85f ? 2 : load > 0.5f ? 1 : 0;
    if (band == m_cpuBand) return;
    m_cpuBand = band;
    if (m_view == kNone && m_settings.islandIdle == 3) {
        Impulse(0.15f);  // a little heartbeat when the band changes
    }
}

D2D1_RECT_F Island::ActivityButton(const D2D1_RECT_F& rc, int which) const {
    const float cy = (rc.top + rc.bottom) / 2;
    const float shift = which == 2 ? 86.f : 0.f;
    return {rc.right - 92.f - shift, cy - 14.f, rc.right - 14.f - shift, cy + 14.f};
}

void Island::DrawActivity(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float cy = (rc.top + rc.bottom) / 2;
    const D2D1_RECT_F ic{rc.left + 14.f, cy - 16.f, rc.left + 46.f, cy + 16.f};
    if (!m_activityBmp && !m_activity.icon.empty()) {
        const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                   D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ctx->CreateBitmap({m_activity.iconW, m_activity.iconH}, m_activity.icon.data(), m_activity.iconW * 4, props,
                          &m_activityBmp);
    }
    if (m_activityBmp) {
        L10n::DrawBitmap(ctx, m_activityBmp.Get(), ic, a, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
    } else if (m_activity.kind == IslandActivity::Live && m_activity.progress != IslandActivity::kNoProgress) {
        const UINT32 c = m_activity.hasAccent ? m_activity.accent : 0x0A84FF;
        DrawRing(ctx, (ic.left + ic.right) / 2, cy, 13.f, m_activity.progress, m_activity.tick,
                 D2D1::ColorF(((c >> 16) & 0xFF) / 255.f, ((c >> 8) & 0xFF) / 255.f, (c & 0xFF) / 255.f), a);
        if (m_activity.progress >= 1.f)
            DrawGlyph(ctx, static_cast<wchar_t>(0xE73E), m_fmtIcon.Get(), ic,
                      D2D1::ColorF(((c >> 16) & 0xFF) / 255.f, ((c >> 8) & 0xFF) / 255.f, (c & 0xFF) / 255.f, a));
    } else {
        const bool heat = m_activity.kind == IslandActivity::Heat;
        const UINT32 c = m_activity.accent;
        m_res.solid->SetColor(heat ? D2D1::ColorF(1.f, 0.36f, 0.2f, a)
                              : m_activity.hasAccent ? D2D1::ColorF(((c >> 16) & 0xFF) / 255.f, ((c >> 8) & 0xFF) / 255.f, (c & 0xFF) / 255.f, 0.85f * a)
                                                     : White(0.14f * a));
        ctx->FillEllipse({{(ic.left + ic.right) / 2, cy}, 16.f, 16.f}, m_res.solid.Get());
        wchar_t glyph = heat ? kGlyphHeat : kGlyphBell;
        if (m_activity.kind == IslandActivity::Live) {
            const std::wstring& id = m_activity.id;
            auto is = [&](const wchar_t* p) { return id.rfind(p, 0) == 0; };
            glyph = m_activity.progress >= 1.f && m_activity.accent == 0xFF453A ? 0xE783  // error
                    : m_activity.progress >= 1.f ? 0xE73E      // check
                    : is(L"cal:")              ? 0xE787      // calendar
                    : is(L"btlow:")            ? 0xEBA0      // battery low
                    : is(L"bt:")               ? 0xE702      // bluetooth
                    : is(L"usb:")              ? 0xE88E      // USB
                    : is(L"dl:")               ? 0xE896      // download
                    : is(L"shelf:")            ? 0xE7B8      // shelf
                                               : kGlyphBell;
        }
        DrawGlyph(ctx, glyph, m_fmtIcon.Get(), ic, White(0.95f * a));
    }
    const float tx = ic.right + 12.f,
                tr = rc.right - (m_activity.button.empty() ? 18.f : m_activity.button2.empty() ? 100.f : 186.f);
    m_res.solid->SetColor(White(0.96f * a));
    L10n::DrawText(ctx, m_activity.title.c_str(), static_cast<UINT32>(m_activity.title.size()), m_fmtPeekTitle.Get(),
                  {tx, cy - 19.f, tr, cy + 1.f}, m_res.solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    m_res.solid->SetColor(White(0.6f * a));
    L10n::DrawText(ctx, m_activity.sub.c_str(), static_cast<UINT32>(m_activity.sub.size()), m_fmtPeekArtist.Get(),
                  {tx, cy + 1.f, tr, cy + 19.f}, m_res.solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    for (int which = 1; which <= 2; ++which) {
        const std::wstring& label = which == 1 ? m_activity.button : m_activity.button2;
        if (label.empty() || (which == 2 && m_activity.button.empty())) continue;
        const D2D1_RECT_F b = ActivityButton(rc, which);
        const bool heat = m_activity.kind == IslandActivity::Heat;
        m_res.solid->SetColor(heat ? D2D1::ColorF(1.f, 0.27f, 0.23f, 0.9f * a) : White((which == 1 ? 0.16f : 0.10f) * a));
        ctx->FillRoundedRectangle(Theme::Round({b, 14.f, 14.f}), m_res.solid.Get());
        m_res.solid->SetColor(White(a));
        ComPtr<IDWriteTextFormat> f = m_fmtSmall;
        const DWRITE_TEXT_ALIGNMENT old = f->GetTextAlignment();
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        L10n::DrawText(ctx, label.c_str(), static_cast<UINT32>(label.size()), f.Get(), {b.left + 4.f, b.top, b.right - 4.f, b.bottom},
                       m_res.solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        f->SetTextAlignment(old);
    }
}

// ------------------------------------------------------------------ clipboard shelf

// ------------------------------------------------------------------ tabs (Phase 20.2)

D2D1_RECT_F Island::TabRect(const D2D1_RECT_F& pill, int i) const {
    const float cx = (pill.left + pill.right) / 2, x0 = cx - kTabW * kTabCount / 2;
    return {x0 + i * kTabW, pill.bottom - 32.f, x0 + (i + 1) * kTabW, pill.bottom - 8.f};
}

int Island::HitTab(float x, float y) const {
    if (!Tabbed(m_view) || m_dragOver || m_state != IslandState::Expanded) return -1;
    const D2D1_RECT_F pill = PillRect(m_view);
    for (int i = 0; i < kTabCount; ++i) {
        const D2D1_RECT_F r = TabRect(pill, i);
        if (x >= r.left && x < r.right && y >= r.top - 4 && y <= r.bottom + 4) return i;
    }
    return -1;
}

void Island::OpenTab(int tab) {
    SelectTab(tab);
    SetState(IslandState::Expanded);
}

void Island::SelectTab(int tab) {
    m_tab = std::clamp(tab, 0, kTabCount - 1);
    m_tabX.target = static_cast<float>(m_tab);
    if (m_state == IslandState::Idle) m_tabX.SetImmediate(static_cast<float>(m_tab));  // opens already there
    if (m_tab == 1) {
        m_clipFirst = 0;
        m_copiedAt = 0;
    }
}

void Island::DrawTabs(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const D2D1_RECT_F first = TabRect(rc, 0), last = TabRect(rc, kTabCount - 1);
    m_res.solid->SetColor(White(0.07f * a));  // the track
    ctx->FillRoundedRectangle(Theme::Round({{first.left - 3, first.top - 3, last.right + 3, last.bottom + 3}, 15, 15}), m_res.solid.Get());
    if (m_hoverTab >= 0 && m_hoverTab != m_tab) {
        const D2D1_RECT_F h = TabRect(rc, m_hoverTab);
        m_res.solid->SetColor(White(0.06f * a));
        ctx->FillRoundedRectangle(Theme::Round({h, 12, 12}), m_res.solid.Get());
    }
    const float sx = first.left + m_tabX.value * kTabW;  // the selection glides between tabs
    m_res.solid->SetColor(Theme::Accent(0.55f * a));
    ctx->FillRoundedRectangle(Theme::Round({{sx, first.top, sx + kTabW, first.bottom}, 12, 12}), m_res.solid.Get());

    IDWriteTextFormat* f = m_fmtSmall.Get();
    const DWRITE_TEXT_ALIGNMENT oldA = f->GetTextAlignment();
    const DWRITE_PARAGRAPH_ALIGNMENT oldP = f->GetParagraphAlignment();
    f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    f->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    for (int i = 0; i < kTabCount; ++i) {
        const D2D1_RECT_F r = TabRect(rc, i);
        const float sel = std::clamp(1.f - std::fabs(m_tabX.value - i), 0.f, 1.f);
        m_res.solid->SetColor(White((0.55f + 0.43f * sel) * a));
        L10n::DrawText(ctx, kTabNames[i], static_cast<UINT32>(wcslen(kTabNames[i])), f, r, m_res.solid.Get());
        if (i == 3 && m_timerOn) {  // a timer is running: an orange dot on its tab
            m_res.solid->SetColor(Rgb(kTimerTint, a));
            ctx->FillEllipse({{r.right - 10, r.top + 7}, 2.5f, 2.5f}, m_res.solid.Get());
        }
    }
    f->SetTextAlignment(oldA);
    f->SetParagraphAlignment(oldP);
}

// ------------------------------------------------------------------ timer (Phase 20.2)

namespace {
void FormatLeft(ULONGLONG ms, wchar_t* out, size_t n) {
    const ULONGLONG secs = (ms + 999) / 1000;
    const unsigned h = static_cast<unsigned>(secs / 3600), m = static_cast<unsigned>(secs / 60 % 60),
                   s = static_cast<unsigned>(secs % 60);
    if (h) swprintf_s(out, n, L"%u:%02u:%02u", h, m, s);
    else swprintf_s(out, n, L"%u:%02u", m, s);
}
}  // namespace

ULONGLONG Island::TimerLeft() const {
    if (!m_timerOn) return 0;
    if (m_timerPaused) return m_timerLeftPaused;
    const ULONGLONG now = GetTickCount64();
    return m_timerEnd > now ? m_timerEnd - now : 0;
}

void Island::StartTimer(int minutes) {
    m_timerTotal = static_cast<ULONGLONG>(minutes) * 60000;
    m_timerEnd = GetTickCount64() + m_timerTotal;
    m_timerOn = true;
    m_timerPaused = false;
    m_timerShownSec = 0;
    SetTimer(m_hwnd, kTimerCountdown, 250, nullptr);
}

void Island::TimerTick() {
    if (!m_timerOn || m_timerPaused) {
        KillTimer(m_hwnd, kTimerCountdown);
        return;
    }
    const ULONGLONG left = TimerLeft();
    if (left == 0) {  // done: chime, and say so from the notch
        m_timerOn = false;
        KillTimer(m_hwnd, kTimerCountdown);
        MessageBeep(MB_ICONASTERISK);
        IslandActivity act;
        act.title = L"Timer done";
        wchar_t sub[48];
        swprintf_s(sub, L"%llu-minute timer finished", m_timerTotal / 60000);
        act.sub = sub;
        ShowActivity(act);
        if (onTimerDone) onTimerDone();
        return;
    }
    const ULONGLONG sec = (left + 999) / 1000;
    if (sec != m_timerShownSec) {  // redraw only when the number changes
        m_timerShownSec = sec;
        if (m_view == kTimer || m_view == kIdleTimer) Kick();
    }
}

int Island::HitTimer(float x, float y) const {
    if (m_view != kTimer || m_state != IslandState::Expanded) return -1;
    const D2D1_RECT_F rc = PillRect(kTimer);
    const float L = rc.left + 22, R = rc.right - 22, T = rc.top;
    if (y >= T + 118 && y <= T + 156) {
        if ((x - (R - 70)) * (x - (R - 70)) <= 18.f * 18.f) return 20;
        if ((x - (R - 20)) * (x - (R - 20)) <= 18.f * 18.f) return 21;
    }
    if (!m_timerOn) {
        const float gap = 10.f, cw = (R - L - gap * 4) / 5;
        if (y < T + 44 || y > T + 106) return -1;
        for (int i = 0; i < 5; ++i) {
            const float cx = L + i * (cw + gap);
            if (x >= cx && x <= cx + cw) return i;
        }
        return -1;
    }
    auto near_ = [&](float bx, float by) { return (x - bx) * (x - bx) + (y - by) * (y - by) <= 22.f * 22.f; };
    if (near_(R - 70, T + 66)) return 10;
    if (near_(R - 20, T + 66)) return 11;
    return -1;
}

ULONGLONG Island::StopwatchMs() const { return m_swHeld + (m_swOn ? GetTickCount64() - m_swStart : 0); }

void Island::DrawStopwatch(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float L = rc.left + 22, R = rc.right - 22, T = rc.top + (1.f - a) * 8.f;
    m_res.solid->SetColor(White(0.10f * a));
    ctx->FillRectangle({L, T + 114, R, T + 115}, m_res.solid.Get());
    m_res.solid->SetColor(White(0.6f * a));
    L10n::DrawText(ctx, L"Stopwatch", 9, m_fmtSmall.Get(), {L, T + 128, L + 90, T + 148}, m_res.solid.Get());
    const ULONGLONG ms = StopwatchMs();
    wchar_t txt[24];
    swprintf_s(txt, L"%02llu:%02llu.%llu", ms / 60000, ms / 1000 % 60, ms / 100 % 10);
    m_res.solid->SetColor(m_swOn ? Rgb(kTimerTint, a) : White(0.95f * a));
    L10n::DrawText(ctx, txt, static_cast<UINT32>(wcslen(txt)), m_fmtTitle.Get(), {L + 100, T + 124, R - 110, T + 150}, m_res.solid.Get());
    const float by = rc.top + 137;
    m_res.solid->SetColor(Theme::Accent((m_hoverTimer == 20 ? 0.6f : 0.4f) * a));
    ctx->FillEllipse({{R - 70, by}, 16, 16}, m_res.solid.Get());
    DrawGlyph(ctx, m_swOn ? kGlyphPause : kGlyphPlay, m_fmtIcon.Get(), {R - 90, by - 20, R - 50, by + 20}, White(0.95f * a));
    m_res.solid->SetColor(White((m_hoverTimer == 21 ? 0.24f : 0.14f) * a));
    ctx->FillEllipse({{R - 20, by}, 16, 16}, m_res.solid.Get());
    DrawGlyph(ctx, 0xE72C, m_fmtIcon.Get(), {R - 40, by - 20, R, by + 20}, White(0.9f * a));  // reset
}

void Island::SetTasks(const std::vector<std::wstring>& tasks) {
    m_tasks = tasks;
    m_hoverTask = -1;
    Kick();
}

void Island::OpenTasks() { OpenTab(4); }

D2D1_RECT_F Island::ClockWidget(const D2D1_RECT_F& pill, int i) const {
    const float right = pill.right - 18.f, top = pill.top + 16.f + i * 64.f;
    return {right - 168.f, top, right, top + 58.f};
}

int Island::HitTask(float x, float y) const {
    if (m_view != kTasks || m_state != IslandState::Expanded) return -1;
    const D2D1_RECT_F rc = PillRect(kTasks);
    if (x < rc.left + 16 || x > rc.right - 16 || y < rc.top + 40) return -1;
    const int i = static_cast<int>((y - rc.top - 40) / 30.f);
    return i < std::min<int>(static_cast<int>(m_tasks.size()), 4) ? i : -1;
}

void Island::DrawTasks(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float L = rc.left + 22, R = rc.right - 22, T = rc.top + (1.f - a) * 8.f;
    const std::wstring title = m_tasks.size() > 4 ? L"Tasks  \u00B7  " + std::to_wstring(m_tasks.size()) : std::wstring(L"Tasks");
    m_res.solid->SetColor(White(0.6f * a));
    L10n::DrawText(ctx, title.c_str(), static_cast<UINT32>(title.size()), m_fmtSmall.Get(), {L, T + 14, R, T + 34}, m_res.solid.Get());
    if (m_tasks.empty()) {
        const wchar_t* hint = L"Type  todo buy milk  in the Start menu";
        m_res.solid->SetColor(White(0.45f * a));
        L10n::DrawText(ctx, hint, static_cast<UINT32>(wcslen(hint)), m_fmtSmall.Get(), {L, T + 72, R, T + 94}, m_res.solid.Get());
        return;
    }
    for (int i = 0; i < std::min<int>(static_cast<int>(m_tasks.size()), 4); ++i) {
        const float y = T + 40 + i * 30.f;
        const bool hot = m_hoverTask == i;
        if (hot) {
            m_res.solid->SetColor(Theme::Accent(0.28f * a));
            ctx->FillRoundedRectangle(Theme::Round({{L - 8, y, R + 8, y + 28}, 10, 10}), m_res.solid.Get());
        }
        m_res.solid->SetColor(hot ? Theme::Accent(a) : White(0.55f * a));
        ctx->DrawEllipse({{L + 7, y + 14}, 7, 7}, m_res.solid.Get(), 1.6f);
        if (hot) ctx->FillEllipse({{L + 7, y + 14}, 3.5f, 3.5f}, m_res.solid.Get());
        ctx->PushAxisAlignedClip({L + 22, y, R, y + 28}, D2D1_ANTIALIAS_MODE_ALIASED);
        m_res.solid->SetColor(White(0.95f * a));
        L10n::DrawText(ctx, m_tasks[i].c_str(), static_cast<UINT32>(m_tasks[i].size()), m_fmtSmall.Get(), {L + 24, y + 6, R + 600, y + 26},
                       m_res.solid.Get());
        ctx->PopAxisAlignedClip();
    }
}

void Island::DrawTimer(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    DrawStopwatch(ctx, rc, a);
    const float L = rc.left + 22, R = rc.right - 22, T = rc.top + (1.f - a) * 8.f;
    const wchar_t* title = !m_timerOn ? L"Timer  ·  pick a length" : m_timerPaused ? L"Timer  ·  paused" : L"Timer";
    m_res.solid->SetColor(White(0.6f * a));
    L10n::DrawText(ctx, title, static_cast<UINT32>(wcslen(title)), m_fmtSmall.Get(), {L, T + 14, R, T + 34}, m_res.solid.Get());

    if (!m_timerOn) {  // presets
        const float gap = 10.f, cw = (R - L - gap * 4) / 5;
        IDWriteTextFormat* big = m_fmtTitle.Get();
        IDWriteTextFormat* fsm = m_fmtSmall.Get();
        const DWRITE_TEXT_ALIGNMENT ob = big->GetTextAlignment(), os = fsm->GetTextAlignment();
        big->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        fsm->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        for (int i = 0; i < 5; ++i) {
            const float x = L + i * (cw + gap);
            const D2D1_RECT_F chip{x, T + 44, x + cw, T + 104};
            m_res.solid->SetColor(White((m_hoverTimer == i ? 0.17f : 0.09f) * a));
            ctx->FillRoundedRectangle(Theme::Round({chip, 14, 14}), m_res.solid.Get());
            wchar_t n[8];
            swprintf_s(n, L"%d", kTimerPresets[i]);
            m_res.solid->SetColor(m_hoverTimer == i ? Rgb(kTimerTint, a) : White(0.95f * a));
            L10n::DrawText(ctx, n, static_cast<UINT32>(wcslen(n)), big, {chip.left, chip.top + 10, chip.right, chip.top + 36},
                          m_res.solid.Get());
            m_res.solid->SetColor(White(0.5f * a));
            L10n::DrawText(ctx, L"min", 3, fsm, {chip.left, chip.top + 36, chip.right, chip.bottom - 4}, m_res.solid.Get());
        }
        big->SetTextAlignment(ob);
        fsm->SetTextAlignment(os);
        return;
    }

    const ULONGLONG left = TimerLeft();
    wchar_t txt[24];
    FormatLeft(left, txt, 24);
    m_res.solid->SetColor(m_timerPaused ? White(0.6f * a) : Rgb(kTimerTint, a));
    L10n::DrawText(ctx, txt, static_cast<UINT32>(wcslen(txt)), m_fmtBig.Get(), {L - 2, T + 34, R - 100, T + 96}, m_res.solid.Get());

    const float frac = m_timerTotal ? static_cast<float>(left) / static_cast<float>(m_timerTotal) : 0.f;
    m_res.solid->SetColor(White(0.14f * a));
    ctx->FillRoundedRectangle(Theme::Round({{L, T + 104, R, T + 108}, 2, 2}), m_res.solid.Get());
    m_res.solid->SetColor(Rgb(kTimerTint, (m_timerPaused ? 0.5f : 1.f) * a));
    ctx->FillRoundedRectangle(Theme::Round({{L, T + 104, L + (R - L) * std::clamp(frac, 0.f, 1.f), T + 108}, 2, 2}), m_res.solid.Get());

    const float by = rc.top + 66;  // buttons stay put while the content rises in
    m_res.solid->SetColor(D2D1::ColorF(kTimerTint[0], kTimerTint[1], kTimerTint[2], (m_hoverTimer == 10 ? 0.38f : 0.25f) * a));
    ctx->FillEllipse({{R - 70, by}, 20, 20}, m_res.solid.Get());
    DrawGlyph(ctx, m_timerPaused ? kGlyphPlay : kGlyphPause, m_fmtIcon.Get(), {R - 90, by - 20, R - 50, by + 20},
              Rgb(kTimerTint, a));
    m_res.solid->SetColor(White((m_hoverTimer == 11 ? 0.24f : 0.14f) * a));
    ctx->FillEllipse({{R - 20, by}, 20, 20}, m_res.solid.Get());
    DrawGlyph(ctx, 0xE711, m_fmtIcon.Get(), {R - 40, by - 20, R, by + 20}, White(0.9f * a));  // cancel
}

void Island::DrawIdleTimer(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    // At rest a running timer is the live activity: a draining orange ring on the left and
    // the time left on the right, like the iPhone's timer in the Dynamic Island.
    const float cy = (rc.top + rc.bottom) / 2, h = rc.bottom - rc.top;
    const float r = std::clamp(h * 0.3f, 5.f, 8.f), cx = rc.left + 10.f + r;
    const float frac = m_timerTotal ? std::clamp(static_cast<float>(TimerLeft()) / static_cast<float>(m_timerTotal), 0.f, 1.f) : 0.f;
    m_res.solid->SetColor(D2D1::ColorF(kTimerTint[0], kTimerTint[1], kTimerTint[2], 0.25f * a));
    ctx->DrawEllipse({{cx, cy}, r, r}, m_res.solid.Get(), 2.2f);
    if (frac > 0.002f) {
        ComPtr<ID2D1Factory> f;
        ctx->GetFactory(&f);
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> sk;
        if (SUCCEEDED(f->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&sk))) {
            const float ang = std::min(frac, 0.9999f) * 6.2831853f;
            sk->BeginFigure({cx, cy - r}, D2D1_FIGURE_BEGIN_HOLLOW);
            sk->AddArc({{cx + r * std::sin(ang), cy - r * std::cos(ang)}, {r, r}, 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                        ang > 3.14159265f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
            sk->EndFigure(D2D1_FIGURE_END_OPEN);
            sk->Close();
            m_res.solid->SetColor(Rgb(kTimerTint, a));
            ctx->DrawGeometry(g.Get(), m_res.solid.Get(), 2.2f);
        }
    }
    wchar_t txt[24];
    FormatLeft(TimerLeft(), txt, 24);
    m_res.solid->SetColor(m_timerPaused ? White(0.6f * a) : Rgb(kTimerTint, a));
    L10n::DrawText(ctx, txt, static_cast<UINT32>(wcslen(txt)), m_fmtLabelR.Get(), {rc.left, rc.top, rc.right - 14, rc.bottom},
                  m_res.solid.Get());
}




