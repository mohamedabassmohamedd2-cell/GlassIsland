#include "FrameClock.h"
#include "PulsePanel.h"
#include "L10n.h"
#include "Theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <algorithm>
#include <cmath>

namespace {
constexpr wchar_t kClass[] = L"GlassIsland.Pulse";
constexpr float kW = 460.f, kM = 36.f, kR = 24.f, kPad = 14.f, kGap = 10.f;
constexpr float kCardsY = 54.f, kCardsH = 156.f;
constexpr float kIoY = kCardsY + kCardsH + kGap, kIoH = 74.f;
constexpr float kAppsY = kIoY + kIoH + 14.f, kRowH = 34.f;
constexpr int kRows = 8;
constexpr float kFootY = kAppsY + 30.f + kRows * kRowH + 8.f, kFootH = 34.f;
constexpr float kH = kFootY + kFootH + kPad;

D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light
#define kBlue Theme::Accent()  // follows the wallpaper accent
const D2D1_COLOR_F kPurple = {0.69f, 0.45f, 1.f, 1.f};
const D2D1_COLOR_F kTeal = {0.25f, 0.8f, 0.9f, 1.f};

D2D1_COLOR_F Heat(float v, float a = 1.f) {
    const D2D1_COLOR_F g{0.2f, 0.84f, 0.35f, a}, y{1.f, 0.72f, 0.1f, a}, r{1.f, 0.27f, 0.23f, a};
    auto mix = [a](const D2D1_COLOR_F& p, const D2D1_COLOR_F& q, float t) {
        t = std::clamp(t, 0.f, 1.f);
        return D2D1_COLOR_F{p.r + (q.r - p.r) * t, p.g + (q.g - p.g) * t, p.b + (q.b - p.b) * t, a};
    };
    return v < 0.5f ? mix(g, y, (v - 0.35f) / 0.15f) : mix(y, r, (v - 0.7f) / 0.2f);
}
D2D1_COLOR_F Alpha(D2D1_COLOR_F c, float a) {
    c.a *= a;
    return c;
}

std::wstring Bytes(double b, bool rate = false) {
    wchar_t t[32];
    const wchar_t* unit = rate ? L"/s" : L"";
    if (b >= 1e9) swprintf_s(t, L"%.1f GB%s", b / 1073741824.0, unit);
    else if (b >= 1e6) swprintf_s(t, L"%.*f MB%s", b >= 1e8 ? 0 : 1, b / 1048576.0, unit);
    else if (b >= 1e3) swprintf_s(t, L"%.0f KB%s", b / 1024.0, unit);
    else swprintf_s(t, L"%.0f B%s", b, unit);
    return t;
}
std::wstring Pct(float v) { return std::to_wstring(static_cast<int>(std::lround(v * 100.f))) + L"%"; }
}  // namespace

PulsePanel::~PulsePanel() {
    if (m_hwnd) DestroyWindow(m_hwnd);
}

bool PulsePanel::Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop) {
    m_settings = settings;
    m_backdrop = backdrop;
    m_h = kH;
    QueryPerformanceFrequency(&m_freq);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &PulsePanel::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass, L"GlassIsland Activity",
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
    fmt(L"Segoe UI Variable Display", 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, m_fmtHeader);
    fmt(L"Segoe UI Variable Display", 24.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, m_fmtBig);
    fmt(L"Segoe UI Variable Text", 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, m_fmtLabel);
    fmt(L"Segoe UI Variable Text", 11.f, DWRITE_FONT_WEIGHT_NORMAL, L, m_fmtSmall);
    fmt(L"Segoe UI Variable Text", 11.f, DWRITE_FONT_WEIGHT_NORMAL, R, m_fmtSmallR);
    fmt(L"Segoe UI Variable Text", 11.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, C, m_fmtSmallC);
    fmt(L"Segoe UI Variable Text", 12.5f, DWRITE_FONT_WEIGHT_NORMAL, L, m_fmtRow);
    fmt(L"Segoe UI Variable Text", 12.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, C, m_fmtButton);

    m_open.Configure(380.f, 2.f * std::sqrt(380.f) * 0.8f, 0.002f);
    m_press.Configure(700.f, 2.f * std::sqrt(700.f) * 0.7f, 0.003f);
    return true;
}

void PulsePanel::ApplySettings(const Settings& settings) {
    m_settings = settings;
    Kick();
}

void PulsePanel::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void PulsePanel::OnBackdropUpdated() {
    if (IsShown()) Kick();
}

void PulsePanel::Kick() {
    if (!m_hwnd || m_animating || !IsWindowVisible(m_hwnd)) return;
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

void PulsePanel::Layout() {
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    const float s = m_dpi / 96.f;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint(m_anchor, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int w = static_cast<int>(std::ceil((kW + 2 * kM) * s)), h = static_cast<int>(std::ceil((m_h + 2 * kM) * s));
    const int margin = static_cast<int>(std::lround(8.f * s)), m = static_cast<int>(std::lround(kM * s));
    int x = m_anchor.x - w / 2;
    x = std::clamp(x, static_cast<int>(mi.rcWork.left) + margin - m, static_cast<int>(mi.rcWork.right) - w + m - margin);
    const int y = std::max(static_cast<int>(m_anchor.y), static_cast<int>(mi.rcWork.top)) + static_cast<int>(std::lround(6.f * s)) - m;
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

void PulsePanel::ForceForeground() {
    HWND fg = GetForegroundWindow();
    const DWORD me = GetCurrentThreadId(), other = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const bool attached = other && other != me && AttachThreadInput(me, other, TRUE);
    SetForegroundWindow(m_hwnd);
    BringWindowToTop(m_hwnd);
    SetFocus(m_hwnd);
    if (attached) AttachThreadInput(me, other, FALSE);
}

void PulsePanel::Toggle(POINT anchor) {
    if (IsOpen()) Close();
    else Open(anchor);
}

void PulsePanel::Open(POINT anchor) {
    if (!m_hwnd) return;
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    m_anchor = anchor;
    if (!wasShown) {
        m_open.SetImmediate(0.f);
        m_hoverRow = -1;
        m_freedText.clear();
        Layout();
        m_backdrop->SetActive(m_bdTarget, true);
        if (onWake) onWake();
    }
    m_open.target = 1.f;
    ShowWindow(m_hwnd, SW_SHOW);
    ForceForeground();
    if (!wasShown) {
        if (onShownChanged) onShownChanged(true);
        Tick();
    }
    Kick();
}

void PulsePanel::Close() {
    if (!m_hwnd || m_open.target == 0.f) return;
    m_open.target = 0.f;
    Kick();
}

void PulsePanel::SetSample(SysMonitor::Sample&& s) {
    m_s = std::move(s);
    m_windowPids.clear();
    EnumWindows(
        [](HWND w, LPARAM lp) -> BOOL {
            if (IsWindowVisible(w) && !GetWindow(w, GW_OWNER) && GetWindowTextLengthW(w) > 0) {
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                reinterpret_cast<std::set<DWORD>*>(lp)->insert(pid);
            }
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&m_windowPids));
    Kick();
}

void PulsePanel::OnFreed(int64_t bytes) {
    m_freeing = false;
    m_freedText = bytes > (8 << 20) ? L"Freed " + Bytes(static_cast<double>(bytes)) : L"Memory already tidy";
    Kick();
}

std::vector<int> PulsePanel::Order() const {
    std::vector<int> idx(m_s.apps.size());
    for (size_t i = 0; i < idx.size(); ++i) idx[i] = static_cast<int>(i);
    auto& a = m_s.apps;
    std::stable_sort(idx.begin(), idx.end(), [&](int x, int y) {
        if (m_sort == 1) return a[x].mem > a[y].mem;
        if (m_sort == 2) return a[x].gpu != a[y].gpu ? a[x].gpu > a[y].gpu : a[x].cpu > a[y].cpu;
        return a[x].cpu != a[y].cpu ? a[x].cpu > a[y].cpu : a[x].mem > a[y].mem;
    });
    if (idx.size() > kRows) idx.resize(kRows);
    return idx;
}

void PulsePanel::QuitApp(int index) {
    if (index < 0 || index >= static_cast<int>(m_s.apps.size())) return;
    // Only apps with windows get a Quit button; they're asked politely (WM_CLOSE),
    // exactly like closing them yourself, so they can save or ask first.
    struct Ctx { const std::vector<DWORD>* pids; } ctx{&m_s.apps[index].pids};
    EnumWindows(
        [](HWND w, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (IsWindowVisible(w) && !GetWindow(w, GW_OWNER) &&
                std::find(c->pids->begin(), c->pids->end(), pid) != c->pids->end())
                PostMessageW(w, WM_CLOSE, 0, 0);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&ctx));
}

// ---------------------------------------------------------------- drawing

void PulsePanel::Tick() {
    if (!m_hwnd) {
        m_animating = false;
        return;
    }
    LARGE_INTEGER now;
    now = FrameClock::Time();
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f) * m_settings.animationSpeed;
    if (m_downPart == Part::None) m_press.target = 0.f;
    bool settled = true;
    for (Spring* sp : {&m_open, &m_press}) {
        sp->Step(dt);
        settled = settled && sp->Settled();
    }
    if (m_open.target == 0.f && m_open.value < 0.02f) {
        m_open.Snap();
        m_animating = false;
        ShowWindow(m_hwnd, SW_HIDE);
        m_backdrop->SetActive(m_bdTarget, false);
        m_iconBmp.clear();
        if (onShownChanged) onShownChanged(false);
        if (onIdle) onIdle();
        return;
    }
    if (settled)
        for (Spring* sp : {&m_open, &m_press}) sp->Snap();
    Render();
    m_animating = !settled || m_renderer.Dropped();
}

void PulsePanel::Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, D2D1_COLOR_F c) {
    if (s.empty() || !f) return;
    m_solid->SetColor(c);
    L10n::DrawText(m_ctx, s.c_str(), static_cast<UINT32>(s.size()), f, rc, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

void PulsePanel::Card(const D2D1_RECT_F& rc) {
    m_solid->SetColor(White(0.06f));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, 16.f, 16.f}), m_solid.Get());
    m_solid->SetColor(White(0.07f));
    m_ctx->DrawRoundedRectangle(Theme::Round({{rc.left + 0.5f, rc.top + 0.5f, rc.right - 0.5f, rc.bottom - 0.5f}, 15.5f, 15.5f}),
                                m_solid.Get(), 1.f);
}

void PulsePanel::Graph(const D2D1_RECT_F& rc, const std::vector<float>& h, float maxV, D2D1_COLOR_F c, bool fill) {
    const int n = static_cast<int>(h.size());
    if (n < 2 || maxV <= 0) return;
    ComPtr<ID2D1Factory> factory;
    m_ctx->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> area, line;
    factory->CreatePathGeometry(&area);
    factory->CreatePathGeometry(&line);
    ComPtr<ID2D1GeometrySink> sa, sl;
    area->Open(&sa);
    line->Open(&sl);
    auto pt = [&](int j) {
        const float v = std::clamp(h[j] / maxV, 0.f, 1.f);
        return D2D1::Point2F(rc.left + (rc.right - rc.left) * j / (n - 1), rc.bottom - (rc.bottom - rc.top) * v);
    };
    sa->BeginFigure({rc.left, rc.bottom}, D2D1_FIGURE_BEGIN_FILLED);
    sl->BeginFigure(pt(0), D2D1_FIGURE_BEGIN_HOLLOW);
    for (int j = 0; j < n; ++j) {
        sa->AddLine(pt(j));
        if (j) sl->AddLine(pt(j));
    }
    sa->AddLine({rc.right, rc.bottom});
    sa->EndFigure(D2D1_FIGURE_END_CLOSED);
    sl->EndFigure(D2D1_FIGURE_END_OPEN);
    sa->Close();
    sl->Close();
    if (fill) {
        // soft vertical fade under the line
        const D2D1_GRADIENT_STOP stops[] = {{0.f, Alpha(c, 0.38f)}, {1.f, Alpha(c, 0.02f)}};
        ComPtr<ID2D1GradientStopCollection> col;
        ComPtr<ID2D1LinearGradientBrush> grad;
        m_ctx->CreateGradientStopCollection(stops, 2, &col);
        if (col && SUCCEEDED(m_ctx->CreateLinearGradientBrush(
                       D2D1::LinearGradientBrushProperties({rc.left, rc.top}, {rc.left, rc.bottom}), col.Get(), &grad)))
            m_ctx->FillGeometry(area.Get(), grad.Get());
    }
    m_solid->SetColor(c);
    m_ctx->DrawGeometry(line.Get(), m_solid.Get(), 1.4f);
}

void PulsePanel::Ring(D2D1_POINT_2F c, float r, float v, D2D1_COLOR_F color) {
    m_solid->SetColor(White(0.10f));
    m_ctx->DrawEllipse({c, r, r}, m_solid.Get(), 8.f);
    v = std::clamp(v, 0.f, 1.f);
    if (v <= 0.001f) return;
    m_solid->SetColor(color);
    if (v >= 0.999f) {
        m_ctx->DrawEllipse({c, r, r}, m_solid.Get(), 8.f);
        return;
    }
    ComPtr<ID2D1Factory> factory;
    m_ctx->GetFactory(&factory);
    ComPtr<ID2D1PathGeometry> arc;
    factory->CreatePathGeometry(&arc);
    ComPtr<ID2D1GeometrySink> sink;
    arc->Open(&sink);
    const float a = v * 6.2831853f;
    sink->BeginFigure({c.x, c.y - r}, D2D1_FIGURE_BEGIN_HOLLOW);
    sink->AddArc(D2D1::ArcSegment({c.x + r * std::sin(a), c.y - r * std::cos(a)}, {r, r}, 0.f,
                                  D2D1_SWEEP_DIRECTION_CLOCKWISE, v > 0.5f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL));
    sink->EndFigure(D2D1_FIGURE_END_OPEN);
    sink->Close();
    ComPtr<ID2D1StrokeStyle> round;
    factory->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND), nullptr, 0, &round);
    m_ctx->DrawGeometry(arc.Get(), m_solid.Get(), 8.f, round.Get());
}

void PulsePanel::Button(Part part, const D2D1_RECT_F& rc, const std::wstring& label, bool accent) {
    const bool hover = m_hoverPart == part;
    const float press = m_downPart == part ? m_press.value : 0.f;
    const D2D1_RECT_F r{rc.left + press * 2.f, rc.top + press * 1.f, rc.right - press * 2.f, rc.bottom - press * 1.f};
    m_solid->SetColor(accent ? Alpha(kBlue, hover ? 1.f : 0.85f) : White(hover ? 0.16f : 0.10f));
    m_ctx->FillRoundedRectangle(Theme::Round({r, 12.f, 12.f}), m_solid.Get());
    Text(label, m_fmtButton.Get(), r, White(0.96f));
    m_hits.push_back({part, 0, rc});
}

ID2D1Bitmap1* PulsePanel::Icon(const std::wstring& path) {
    if (path.empty() || m_iconFailed.count(path)) return nullptr;
    auto b = m_iconBmp.find(path);
    if (b != m_iconBmp.end()) return b->second.Get();
    auto p = m_iconPx.find(path);
    if (p == m_iconPx.end()) {
        IconPixels px;
        ComPtr<IShellItemImageFactory> f;
        HBITMAP hbm = nullptr;
        const int size = static_cast<int>(std::lround(20.f * m_dpi / 96.f));
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f))) &&
            SUCCEEDED(f->GetImage({size, size}, SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm)) && hbm) {
            BitmapToPixels(hbm, px);
            DeleteObject(hbm);
        }
        if (px.bgra.empty()) {
            m_iconFailed.insert(path);
            return nullptr;
        }
        p = m_iconPx.emplace(path, std::move(px)).first;
    }
    ComPtr<ID2D1Bitmap1> bmp;
    const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                               D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    m_ctx->CreateBitmap({p->second.w, p->second.h}, p->second.bgra.data(), p->second.w * 4, props, &bmp);
    m_iconBmp[path] = bmp;
    return bmp.Get();
}

void PulsePanel::Render() {
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    const float dy = (1.f - std::min(m_open.value, 1.f)) * -14.f;  // drops down from the bar
    const float left = kM, top = kM + dy;

    const bool shaderGlass = m_renderer.HasGlass();
    if (shaderGlass) {
        ID3D11ShaderResourceView* srv = m_settings.liquid ? m_backdrop->Srv(m_bdTarget) : nullptr;
        GlassParams gp{};
        gp.cx = (left + kW / 2) * s;
        gp.cy = (top + m_h / 2) * s;
        gp.hw = kW / 2 * s;
        gp.hh = m_h / 2 * s;
        gp.radius = kR * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction;
        gp.blurLod = 3.4f * m_settings.frost * std::sqrt(s);
        gp.darkness = std::min(1.f, m_settings.darkness + 0.12f);
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = std::max(m_settings.glassOpacity, 0.9f);
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = std::ceil((kW + 2 * kM) * s);
        gp.canvasH = std::ceil((m_h + 2 * kM) * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, srv);
    }
    m_ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass);
    if (!m_ctx) return;
    if (m_resGen != m_renderer.Generation()) {
        m_resGen = m_renderer.Generation();
        m_solid.Reset();
        m_iconBmp.clear();
        m_ctx->CreateSolidColorBrush(White(1.f), &m_solid);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    if (!shaderGlass) {
        m_solid->SetColor(Theme::Card(0.96f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({{left, top, left + kW, top + m_h}, kR, kR}), m_solid.Get());
    }
    m_hits.clear();
    m_ctx->SetTransform(D2D1::Matrix3x2F::Translation(left, top));
    m_ctx->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                            D2D1::IdentityMatrix(), a),
                     nullptr);

    // header
    Text(L"Activity", m_fmtHeader.Get(), {kPad + 6.f, kPad, kW / 2, kPad + 30.f}, White(0.95f));
    {
        const ULONGLONG m = m_s.uptimeMs / 60000;
        wchar_t up[48];
        if (m >= 1440) swprintf_s(up, L"Up %llud %lluh", m / 1440, (m / 60) % 24);
        else swprintf_s(up, L"Up %lluh %llum", m / 60, m % 60);
        Text(up, m_fmtSmallR.Get(), {kW / 2, kPad, kW - kPad - 6.f, kPad + 30.f}, White(0.5f));
    }

    // three cards: CPU, GPU, Memory
    const float cw = (kW - 2 * kPad - 2 * kGap) / 3.f;
    auto cardRc = [&](int i) { return D2D1_RECT_F{kPad + i * (cw + kGap), kCardsY, kPad + i * (cw + kGap) + cw, kCardsY + kCardsH}; };
    {  // CPU
        const D2D1_RECT_F rc = cardRc(0);
        Card(rc);
        Text(L"CPU", m_fmtLabel.Get(), {rc.left + 12.f, rc.top + 8.f, rc.right, rc.top + 24.f}, White(0.55f));
        Text(Pct(m_s.cpu), m_fmtBig.Get(), {rc.left + 12.f, rc.top + 22.f, rc.right, rc.top + 54.f}, Heat(m_s.cpu));
        Graph({rc.left + 10.f, rc.top + 60.f, rc.right - 10.f, rc.top + 108.f}, m_s.hCpu, 1.f, Heat(m_s.cpu));
        const int n = static_cast<int>(m_s.cores.size());
        if (n > 0) {  // one tiny bar per logical core
            const float bx0 = rc.left + 10.f, bx1 = rc.right - 10.f, by0 = rc.top + 118.f, by1 = rc.bottom - 12.f;
            const float bw = (bx1 - bx0) / n;
            for (int i = 0; i < n; ++i) {
                const float v = m_s.cores[i];
                const float x0 = bx0 + i * bw + 0.8f, x1 = bx0 + (i + 1) * bw - 0.8f;
                m_solid->SetColor(White(0.08f));
                m_ctx->FillRoundedRectangle(Theme::Round({{x0, by0, x1, by1}, 1.5f, 1.5f}), m_solid.Get());
                m_solid->SetColor(Heat(v));
                m_ctx->FillRoundedRectangle(Theme::Round({{x0, by1 - (by1 - by0) * std::max(v, 0.05f), x1, by1}, 1.5f, 1.5f}),
                                            m_solid.Get());
            }
        } else {
            Text(L"per-core loading…", m_fmtSmall.Get(), {rc.left + 12.f, rc.top + 116.f, rc.right, rc.bottom - 8.f}, White(0.4f));
        }
    }
    {  // GPU
        const D2D1_RECT_F rc = cardRc(1);
        Card(rc);
        Text(L"GPU", m_fmtLabel.Get(), {rc.left + 12.f, rc.top + 8.f, rc.right - 10.f, rc.top + 24.f}, White(0.55f));
        if (m_s.hasGpu) {
            Text(Pct(m_s.gpu), m_fmtBig.Get(), {rc.left + 12.f, rc.top + 22.f, rc.right, rc.top + 54.f}, Alpha(kPurple, 1.f));
            Graph({rc.left + 10.f, rc.top + 60.f, rc.right - 10.f, rc.top + 98.f}, m_s.hGpu, 1.f, kPurple);
            wchar_t eng[64];
            swprintf_s(eng, L"3D %d%%  ·  Video %d%%", static_cast<int>(std::lround(m_s.gpu3d * 100)),
                       static_cast<int>(std::lround(m_s.gpuVideo * 100)));
            Text(eng, m_fmtSmall.Get(), {rc.left + 12.f, rc.top + 102.f, rc.right - 8.f, rc.top + 118.f}, White(0.6f));
            if (m_s.vramTotal) {
                const float v = static_cast<float>(static_cast<double>(m_s.vramUsed) / m_s.vramTotal);
                wchar_t vr[48];
                swprintf_s(vr, L"VRAM %.1f / %.1f GB", m_s.vramUsed / 1073741824.0, m_s.vramTotal / 1073741824.0);
                Text(vr, m_fmtSmall.Get(), {rc.left + 12.f, rc.top + 118.f, rc.right - 8.f, rc.top + 134.f}, White(0.6f));
                const D2D1_RECT_F bar{rc.left + 12.f, rc.bottom - 14.f, rc.right - 12.f, rc.bottom - 10.f};
                m_solid->SetColor(White(0.1f));
                m_ctx->FillRoundedRectangle(Theme::Round({bar, 2.f, 2.f}), m_solid.Get());
                m_solid->SetColor(kPurple);
                m_ctx->FillRoundedRectangle(Theme::Round({{bar.left, bar.top, bar.left + (bar.right - bar.left) * std::clamp(v, 0.02f, 1.f), bar.bottom}, 2.f, 2.f}),
                                            m_solid.Get());
            }
        } else {
            Text(L"Not available", m_fmtSmall.Get(), {rc.left + 12.f, rc.top + 30.f, rc.right, rc.top + 50.f}, White(0.45f));
        }
    }
    {  // Memory ring
        const D2D1_RECT_F rc = cardRc(2);
        Card(rc);
        Text(L"MEMORY", m_fmtLabel.Get(), {rc.left + 12.f, rc.top + 8.f, rc.right, rc.top + 24.f}, White(0.55f));
        const D2D1_POINT_2F c{(rc.left + rc.right) / 2, rc.top + 74.f};
        Ring(c, 36.f, m_s.ram, Heat(m_s.ram));
        Text(Pct(m_s.ram), m_fmtButton.Get(), {c.x - 34.f, c.y - 12.f, c.x + 34.f, c.y + 12.f}, White(0.95f));
        const std::wstring used = Bytes(static_cast<double>(m_s.ramUsed)) + L" of " + Bytes(static_cast<double>(m_s.ramTotal));
        Text(used, m_fmtSmallC.Get(), {rc.left + 4.f, rc.bottom - 40.f, rc.right - 4.f, rc.bottom - 24.f}, White(0.8f));
        if (m_s.commitLimit)
            Text(L"Committed " + Bytes(static_cast<double>(m_s.commit)), m_fmtSmallC.Get(),
                 {rc.left + 4.f, rc.bottom - 24.f, rc.right - 4.f, rc.bottom - 8.f}, White(0.45f));
    }

    // network + disk
    {
        const float hw = (kW - 2 * kPad - kGap) / 2;
        const D2D1_RECT_F net{kPad, kIoY, kPad + hw, kIoY + kIoH}, disk{kPad + hw + kGap, kIoY, kW - kPad, kIoY + kIoH};
        Card(net);
        Card(disk);
        float netMax = 64 * 1024.f;
        for (float v : m_s.hNetDown) netMax = std::max(netMax, v);
        for (float v : m_s.hNetUp) netMax = std::max(netMax, v);
        Text(L"NETWORK", m_fmtLabel.Get(), {net.left + 12.f, net.top + 6.f, net.right, net.top + 22.f}, White(0.55f));
        Text(L"↓ " + Bytes(m_s.netDown, true), m_fmtSmall.Get(), {net.left + 12.f, net.top + 22.f, net.left + hw / 2 + 6.f, net.top + 38.f}, kTeal);
        Text(L"↑ " + Bytes(m_s.netUp, true), m_fmtSmall.Get(), {net.left + hw / 2, net.top + 22.f, net.right - 8.f, net.top + 38.f}, kPurple);
        const D2D1_RECT_F ng{net.left + 10.f, net.top + 42.f, net.right - 10.f, net.bottom - 8.f};
        Graph(ng, m_s.hNetDown, netMax, kTeal);
        Graph(ng, m_s.hNetUp, netMax, kPurple, false);

        float diskMax = 1024 * 1024.f;
        for (float v : m_s.hDisk) diskMax = std::max(diskMax, v);
        Text(L"DISK", m_fmtLabel.Get(), {disk.left + 12.f, disk.top + 6.f, disk.right, disk.top + 22.f}, White(0.55f));
        Text(L"R " + Bytes(m_s.diskRead, true) + L"   W " + Bytes(m_s.diskWrite, true), m_fmtSmall.Get(),
             {disk.left + 12.f, disk.top + 22.f, disk.right - 8.f, disk.top + 38.f}, White(0.8f));
        Graph({disk.left + 10.f, disk.top + 42.f, disk.right - 10.f, disk.bottom - 8.f}, m_s.hDisk, diskMax,
              D2D1::ColorF(1.f, 0.62f, 0.25f, 1.f));
    }

    // top apps
    {
        Text(L"Top apps", m_fmtHeader.Get(), {kPad + 6.f, kAppsY, kW / 2, kAppsY + 26.f}, White(0.92f));
        const wchar_t* chips[3] = {L"CPU", L"Memory", L"GPU"};
        const Part parts[3] = {Part::SortCpu, Part::SortMem, Part::SortGpu};
        float x = kW - kPad;
        for (int i = 2; i >= 0; --i) {
            const float w = i == 1 ? 66.f : 46.f;
            const D2D1_RECT_F rc{x - w, kAppsY + 2.f, x, kAppsY + 24.f};
            x -= w + 4.f;
            const bool on = m_sort == i;
            m_solid->SetColor(on ? White(0.22f) : White(m_hoverPart == parts[i] ? 0.12f : 0.05f));
            m_ctx->FillRoundedRectangle(Theme::Round({rc, 11.f, 11.f}), m_solid.Get());
            Text(chips[i], m_fmtSmallC.Get(), rc, White(on ? 0.98f : 0.7f));
            m_hits.push_back({parts[i], i, rc});
        }
        const std::vector<int> order = Order();
        float y = kAppsY + 30.f;
        if (order.empty())
            Text(L"Measuring…", m_fmtSmall.Get(), {kPad + 10.f, y, kW, y + kRowH}, White(0.45f));
        for (int r = 0; r < static_cast<int>(order.size()); ++r, y += kRowH) {
            const SysMonitor::App& app = m_s.apps[order[r]];
            const D2D1_RECT_F row{kPad, y, kW - kPad, y + kRowH - 2.f};
            const bool hover = m_hoverRow == r;
            if (hover) {
                m_solid->SetColor(White(0.08f));
                m_ctx->FillRoundedRectangle(Theme::Round({row, 10.f, 10.f}), m_solid.Get());
            }
            const float cy = (row.top + row.bottom) / 2;
            if (ID2D1Bitmap1* ic = Icon(app.path))
                L10n::DrawBitmap(m_ctx, ic, {row.left + 10.f, cy - 10.f, row.left + 30.f, cy + 10.f}, 1.f,
                                  D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            else {
                m_solid->SetColor(White(0.15f));
                m_ctx->FillRoundedRectangle(Theme::Round({{row.left + 10.f, cy - 10.f, row.left + 30.f, cy + 10.f}, 5.f, 5.f}), m_solid.Get());
            }
            const bool canQuit = std::any_of(app.pids.begin(), app.pids.end(), [&](DWORD p) { return m_windowPids.count(p) > 0; });
            const float valuesRight = row.right - 8.f;
            // columns: CPU | Memory | GPU, the sorted one brighter
            const float colW[3] = {48.f, 70.f, 44.f};
            const std::wstring vals[3] = {Pct(app.cpu), Bytes(static_cast<double>(app.mem)), app.gpu > 0.005f ? Pct(app.gpu) : L"–"};
            float cx = valuesRight;
            float nameRight = row.right;
            for (int c = 2; c >= 0; --c) {
                const D2D1_RECT_F cr{cx - colW[c], row.top, cx, row.bottom};
                cx -= colW[c];
                if (hover && canQuit) continue;  // Quit button takes the columns' place
                D2D1_COLOR_F col = White(m_sort == c ? 0.95f : 0.6f);
                if (c == 0 && app.cpu > 0.25f) col = Heat(std::min(1.f, app.cpu * 1.2f));
                Text(vals[c], m_fmtSmallR.Get(), cr, col);
            }
            nameRight = cx - 6.f;
            if (hover && canQuit) {
                const D2D1_RECT_F q{row.right - 70.f, cy - 12.f, row.right - 8.f, cy + 12.f};
                const bool qh = m_hoverPart == Part::Quit;
                m_solid->SetColor(D2D1::ColorF(1.f, 0.27f, 0.23f, qh ? 0.95f : 0.75f));
                m_ctx->FillRoundedRectangle(Theme::Round({q, 12.f, 12.f}), m_solid.Get());
                Text(L"Quit", m_fmtSmallC.Get(), q, White(1.f));
                m_hits.push_back({Part::Quit, order[r], q});
                nameRight = q.left - 8.f;
            }
            std::wstring name = app.name;
            if (app.pids.size() > 1) name += L" (" + std::to_wstring(app.pids.size()) + L")";
            Text(name, m_fmtRow.Get(), {row.left + 40.f, row.top, nameRight, row.bottom}, White(0.92f));
            m_hits.push_back({Part::Row, r, row});
        }
    }

    // footer
    {
        const D2D1_RECT_F free{kPad, kFootY, kPad + 150.f, kFootY + kFootH};
        Button(Part::Free, free, m_freeing ? L"Freeing…" : L"Free up RAM", true);
        if (!m_freedText.empty())
            Text(m_freedText, m_fmtSmall.Get(), {free.right + 12.f, kFootY, kW - 150.f, kFootY + kFootH}, White(0.7f));
        Button(Part::TaskMgr, {kW - kPad - 130.f, kFootY, kW - kPad, kFootY + kFootH}, L"Task Manager", false);
    }

    m_ctx->PopLayer();
    m_ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
    m_ctx = nullptr;
}

// ---------------------------------------------------------------- input

const PulsePanel::Hit* PulsePanel::HitAt(float x, float y) const {
    // Later hits sit on top (Quit over its row), so search from the back.
    for (auto it = m_hits.rbegin(); it != m_hits.rend(); ++it)
        if (x >= it->rc.left && x <= it->rc.right && y >= it->rc.top && y <= it->rc.bottom) return &*it;
    return nullptr;
}

D2D1_POINT_2F PulsePanel::ToPanel(LPARAM lp) const {
    const float s = m_dpi / 96.f;
    return {GET_X_LPARAM(lp) / s - kM, GET_Y_LPARAM(lp) / s - kM};
}

LRESULT CALLBACK PulsePanel::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<PulsePanel*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<PulsePanel*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT PulsePanel::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) Close();
        return DefWindowProcW(m_hwnd, msg, wp, lp);
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const D2D1_POINT_2F p = ToPanel(lp);
        const Hit* h = HitAt(p.x, p.y);
        const Part part = h ? h->part : Part::None;
        int row = -1;
        for (const Hit& hit : m_hits)
            if (hit.part == Part::Row && p.x >= hit.rc.left && p.x <= hit.rc.right && p.y >= hit.rc.top && p.y <= hit.rc.bottom)
                row = hit.index;
        if (part != m_hoverPart || row != m_hoverRow) {
            m_hoverPart = part;
            m_hoverRow = row;
            Kick();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        m_hoverPart = Part::None;
        m_hoverRow = -1;
        Kick();
        return 0;
    case WM_LBUTTONDOWN: {
        const D2D1_POINT_2F p = ToPanel(lp);
        if (p.x < 0 || p.y < 0 || p.x > kW || p.y > m_h) {
            Close();
            return 0;
        }
        const Hit* h = HitAt(p.x, p.y);
        m_downPart = h ? h->part : Part::None;
        m_downIndex = h ? h->index : -1;
        if (m_downPart != Part::None) m_press.target = 1.f;
        Kick();
        return 0;
    }
    case WM_LBUTTONUP: {
        const D2D1_POINT_2F p = ToPanel(lp);
        const Hit* h = HitAt(p.x, p.y);
        const Part down = m_downPart;
        const int index = m_downIndex;
        m_downPart = Part::None;
        m_press.target = 0.f;
        Kick();
        if (!h || h->part != down || h->index != index) return 0;
        switch (down) {
        case Part::SortCpu:
        case Part::SortMem:
        case Part::SortGpu:
            m_sort = index;
            break;
        case Part::Quit:
            QuitApp(index);
            m_hoverRow = -1;
            break;
        case Part::Free:
            if (!m_freeing && onFreeMemory) {
                m_freeing = true;
                m_freedText.clear();
                onFreeMemory();
            }
            break;
        case Part::TaskMgr:
            Close();
            ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
            break;
        default:
            break;
        }
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) Close();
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
