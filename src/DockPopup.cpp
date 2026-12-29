#include "FrameClock.h"
#include "DockPopup.h"
#include "L10n.h"
#include "Theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shobjidl.h>
#include <algorithm>
#include <cmath>

namespace {
constexpr UINT_PTR kTimerFade = 1;
constexpr wchar_t kClass[] = L"GlassIsland.DockPopup";
constexpr float kM = 24.f, kR = 20.f, kPad = 12.f, kGap = 10.f;
constexpr float kThumbW = 220.f, kThumbH = 136.f, kTitleH = 26.f;
constexpr float kFileW = 96.f, kFileH = 100.f, kHeadH = 32.f, kFootH = 40.f;
constexpr int kMaxWindows = 6, kFileCols = 4, kMaxFiles = 12;
constexpr wchar_t kGClose = 0xE711, kGAdd = 0xE710;
constexpr float kNewW = 76.f;

D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light
}  // namespace

DockPopup::~DockPopup() {
    ClearThumbs();
    if (m_hwnd) DestroyWindow(m_hwnd);
}

bool DockPopup::Create(HINSTANCE instance, Gpu* gpu, const Settings& settings) {
    m_settings = settings;
    QueryPerformanceFrequency(&m_freq);
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &DockPopup::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP, kClass,
                             L"GlassIsland Dock Preview", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
    if (!m_hwnd) return false;
    if (!m_renderer.Init(gpu, m_hwnd, 1, 1)) return false;
    m_renderer.SetNonBlocking(true);
    IDWriteFactory* dw = m_renderer.DWrite();
    auto fmt = [dw](float size, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align, bool wrap, const wchar_t* family,
                    ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                        L"en-us", &out)))
            return;
        out->SetTextAlignment(align);
        out->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> sign;
        dw->CreateEllipsisTrimmingSign(out.Get(), &sign);
        out->SetTrimming(&t, sign.Get());
    };
    fmt(13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, DWRITE_TEXT_ALIGNMENT_LEADING, false, L"Segoe UI Variable Text", m_fmtTitle);
    fmt(12.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false, L"Segoe UI Variable Text", m_fmtCell);
    fmt(11.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, true, L"Segoe UI Variable Text", m_fmtFile);
    fmt(10.f, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_TEXT_ALIGNMENT_CENTER, false, L"Segoe Fluent Icons", m_fmtGlyph);
    m_open.Configure(420.f, 2.f * std::sqrt(420.f) * 0.75f, 0.003f);
    return true;
}

void DockPopup::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void DockPopup::Kick() {
    if (!m_hwnd || m_animating) return;
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

void DockPopup::Place(float w, float h, int anchorX, int bottomY) {
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    const float s = m_dpi / 96.f;
    m_w = w;
    m_h = h;
    const int pw = static_cast<int>(std::ceil((w + 2 * kM) * s)), ph = static_cast<int>(std::ceil((h + 2 * kM) * s));
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({anchorX, bottomY}, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int m = static_cast<int>(std::lround(kM * s)), edge = static_cast<int>(std::lround(8.f * s));
    const int x = std::clamp(anchorX - pw / 2, static_cast<int>(mi.rcMonitor.left) + edge - m,
                             static_cast<int>(mi.rcMonitor.right) - pw + m - edge);
    const int y = bottomY - ph + m;
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, pw, ph, SWP_NOACTIVATE);
    m_renderer.Resize(static_cast<UINT>(pw), static_cast<UINT>(ph));
}

void DockPopup::ClearThumbs() {
    for (Cell& c : m_cells)
        if (c.thumb) {
            DwmUnregisterThumbnail(c.thumb);
            c.thumb = nullptr;
        }
}

void DockPopup::ShowWindows(const std::vector<HWND>& windows, int anchorX, int bottomY, const std::wstring& newLaunch) {
    if (!m_hwnd || windows.empty()) return;
    m_anchorX = anchorX;
    m_bottomY = bottomY;
    // Same set already showing: just keep it (hover moved within the same app).
    if (IsShown() && !m_files && newLaunch == m_newLaunch && m_cells.size() == std::min<size_t>(windows.size(), kMaxWindows)) {
        bool same = true;
        for (size_t i = 0; i < m_cells.size(); ++i) same = same && m_cells[i].hwnd == windows[i];
        if (same) return;
    }
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    ClearThumbs();
    m_cells.clear();
    m_files = false;
    m_iconMode = false;
    m_hoverCell = -1;
    m_hoverNew = false;
    m_newLaunch = newLaunch;
    const int n = static_cast<int>(std::min<size_t>(windows.size(), kMaxWindows));
    for (int i = 0; i < n; ++i) {
        Cell c;
        c.hwnd = windows[i];
        wchar_t t[160]{};
        GetWindowTextW(c.hwnd, t, 160);
        c.title = t;
        c.minimized = IsIconic(c.hwnd) != FALSE;
        c.rc = {kPad + i * (kThumbW + kGap), kPad, kPad + i * (kThumbW + kGap) + kThumbW, kPad + kThumbH + kTitleH};
        c.img = {c.rc.left, c.rc.top, c.rc.right, c.rc.top + kThumbH};
        m_cells.push_back(std::move(c));
    }
    float w = 2 * kPad + n * kThumbW + (n - 1) * kGap;
    if (!m_newLaunch.empty()) {  // a narrow "+ New window" tile after the previews
        m_newRc = {w - kPad + kGap, kPad, w - kPad + kGap + kNewW, kPad + kThumbH};
        w += kGap + kNewW;
    }
    Place(w, 2 * kPad + kThumbH + kTitleH - 4.f, anchorX, bottomY);
    for (Cell& c : m_cells)
        if (!c.minimized) DwmRegisterThumbnail(m_hwnd, c.hwnd, &c.thumb);
    KillTimer(m_hwnd, kTimerFade);
    m_closingOut = false;
    m_renderer.ResetMotion();
    if (!wasShown) m_open.SetImmediate(0.f);
    m_open.target = 1.f;
    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    UpdateThumbs();
    Kick();
}

void DockPopup::ShowFiles(const std::wstring& title, const std::wstring& folder, int anchorX, int bottomY) {
    if (!m_hwnd) return;
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    ClearThumbs();
    m_cells.clear();
    m_files = true;
    m_iconMode = false;
    m_title = title;
    m_folder = folder;
    m_hoverCell = -1;
    // newest files first (what you just downloaded is what you want)
    std::vector<std::pair<ULONGLONG, std::wstring>> found;
    WIN32_FIND_DATAW fd{};
    HANDLE f = FindFirstFileW((folder + L"\\*").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do {
            if (fd.cFileName[0] == L'.' || (fd.dwFileAttributes & (FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_SYSTEM))) continue;
            const ULONGLONG t = (static_cast<ULONGLONG>(fd.ftLastWriteTime.dwHighDateTime) << 32) | fd.ftLastWriteTime.dwLowDateTime;
            found.emplace_back(t, fd.cFileName);
        } while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(found.begin(), found.end(), [](auto& a, auto& b) { return a.first > b.first; });
    std::vector<std::pair<std::wstring, std::wstring>> cells;
    for (size_t i = 0; i < found.size() && i < kMaxFiles; ++i)
        cells.emplace_back(found[i].second, folder + L"\\" + found[i].second);
    ShowGrid(cells, anchorX, bottomY);
    (void)wasShown;
}

void DockPopup::ShowApps(const std::wstring& title, const std::vector<std::pair<std::wstring, std::wstring>>& apps,
                         int anchorX, int bottomY) {
    if (!m_hwnd) return;
    ClearThumbs();
    m_files = true;
    m_iconMode = false;
    m_title = title;
    m_folder.clear();  // no "Open in File Explorer" footer
    ShowGrid(apps, anchorX, bottomY);
}

float DockPopup::FootH() const { return m_folder.empty() ? 8.f : kFootH; }

void DockPopup::ShowGrid(const std::vector<std::pair<std::wstring, std::wstring>>& cells, int anchorX, int bottomY) {
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    m_cells.clear();
    m_hoverCell = -1;
    m_hoverFooter = false;
    const int n = static_cast<int>(std::min<size_t>(cells.size(), kMaxFiles));
    for (int i = 0; i < n; ++i) {
        Cell c;
        c.title = cells[i].first;
        c.path = cells[i].second;
        const int col = i % kFileCols, row = i / kFileCols;
        c.rc = {kPad + col * kFileW, kHeadH + row * kFileH, kPad + (col + 1) * kFileW, kHeadH + (row + 1) * kFileH};
        const float cx = (c.rc.left + c.rc.right) / 2;
        c.img = {cx - 24.f, c.rc.top + 8.f, cx + 24.f, c.rc.top + 56.f};
        m_cells.push_back(std::move(c));
    }
    const int rows = std::max(1, (n + kFileCols - 1) / kFileCols);
    Place(2 * kPad + kFileCols * kFileW, kHeadH + rows * kFileH + FootH(), anchorX, bottomY);
    Appear(wasShown);
}

void DockPopup::ShowIcons(const std::vector<std::pair<std::wstring, ComPtr<IWICBitmapSource>>>& icons, int anchorX,
                          int bottomY) {
    if (!m_hwnd || icons.empty()) return;
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    ClearThumbs();
    m_cells.clear();
    m_files = false;
    m_iconMode = true;
    m_newLaunch.clear();
    m_folder.clear();
    m_hoverCell = -1;
    m_hoverClose = m_hoverFooter = m_hoverNew = false;
    m_wicBmp.clear();
    constexpr int kCols = 5;
    constexpr float kCell = 44.f, kHead = 30.f;
    const int n = static_cast<int>(std::min<size_t>(icons.size(), 30));
    for (int i = 0; i < n; ++i) {
        Cell c;
        c.title = icons[i].first;
        if (const size_t nl = c.title.find_first_of(L"\r\n"); nl != std::wstring::npos) c.title.resize(nl);
        c.wic = icons[i].second;
        const int col = i % kCols, row = i / kCols;
        c.rc = {kPad + col * kCell, kHead + row * kCell, kPad + (col + 1) * kCell, kHead + (row + 1) * kCell};
        c.img = {c.rc.left + 4.f, c.rc.top + 4.f, c.rc.right - 4.f, c.rc.bottom - 4.f};
        m_cells.push_back(std::move(c));
    }
    const int cols = std::min(n, kCols), rows = (n + kCols - 1) / kCols;
    Place(2 * kPad + std::max(cols, 4) * kCell, kHead + rows * kCell + kPad, anchorX, bottomY);
    Appear(wasShown);
}

void DockPopup::Appear(bool wasShown) {
    KillTimer(m_hwnd, kTimerFade);
    m_closingOut = false;
    const bool rising = !wasShown || m_open.target != 1.f;
    m_open.SetImmediate(1.f);
    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    Kick();
    if (rising) {
        Tick();  // the frame the compositor brings in
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        m_renderer.Animate(true, 0.f, 10.f * m_dpi / 96.f, 0.28f / std::max(0.25f, m_settings.animationSpeed), 0.86f,
                           rc.right / 2.f, static_cast<float>(rc.bottom));
    }
}

void DockPopup::Hide() {
    if (!m_hwnd || m_open.target == 0.f) return;
    if ((m_files || m_iconMode) && IsWindowVisible(m_hwnd)) {
        m_open.SetImmediate(0.f);
        m_closingOut = true;
        const float seconds = 0.1f / std::max(0.25f, m_settings.animationSpeed);
        RECT rc{};
        GetClientRect(m_hwnd, &rc);
        m_renderer.Animate(false, 0.f, 10.f * m_dpi / 96.f, seconds, 0.9f, rc.right / 2.f, static_cast<float>(rc.bottom));
        SetTimer(m_hwnd, kTimerFade, static_cast<UINT>(seconds * 1000.f) + 10, nullptr);
    } else {
        m_open.target = 0.f;
    }
    Kick();
}

void DockPopup::UpdateThumbs() {
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    const float dy = (1.f - a) * 10.f;
    for (Cell& c : m_cells) {
        if (!c.thumb) continue;
        SIZE src{};
        DwmQueryThumbnailSourceSize(c.thumb, &src);
        if (src.cx <= 0 || src.cy <= 0) continue;
        const float bw = c.img.right - c.img.left - 8.f, bh = c.img.bottom - c.img.top - 8.f;
        const float k = std::min(bw / src.cx, bh / src.cy) * s;  // fit, keep aspect (pixels per source pixel)
        const float w = src.cx * k, h = src.cy * k;
        const float cx = (kM + (c.img.left + c.img.right) / 2) * s, cy = (kM + dy + (c.img.top + c.img.bottom) / 2) * s;
        DWM_THUMBNAIL_PROPERTIES p{};
        p.dwFlags = DWM_TNP_RECTDESTINATION | DWM_TNP_VISIBLE | DWM_TNP_OPACITY | DWM_TNP_SOURCECLIENTAREAONLY;
        p.rcDestination = {static_cast<LONG>(cx - w / 2), static_cast<LONG>(cy - h / 2), static_cast<LONG>(cx + w / 2),
                           static_cast<LONG>(cy + h / 2)};
        p.fVisible = a > 0.05f;
        p.opacity = static_cast<BYTE>(std::lround(255.f * a));
        p.fSourceClientAreaOnly = FALSE;
        DwmUpdateThumbnailProperties(c.thumb, &p);
    }
}

void DockPopup::FinishHide() {
    KillTimer(m_hwnd, kTimerFade);
    m_closingOut = false;
    m_open.Snap();
    m_animating = false;
    ClearThumbs();
    m_cells.clear();
    m_iconBmp.clear();
    ShowWindow(m_hwnd, SW_HIDE);
    m_hovered = false;
    if (onHidden) onHidden();
}

void DockPopup::Tick() {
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
    m_open.Step(dt);
    const bool settled = m_open.Settled();
    if (settled) m_open.Snap();
    if (m_open.target == 0.f && m_open.value < 0.03f) {
        FinishHide();
        return;
    }
    UpdateThumbs();
    Render();
    m_animating = !settled || m_renderer.Dropped();
}

ID2D1Bitmap1* DockPopup::FileIcon(const std::wstring& path, ID2D1DeviceContext* ctx) {
    auto b = m_iconBmp.find(path);
    if (b != m_iconBmp.end()) return b->second.Get();
    auto p = m_iconPx.find(path);
    if (p == m_iconPx.end()) {
        IconPixels px;
        ComPtr<IShellItemImageFactory> f;
        HBITMAP hbm = nullptr;
        const int size = static_cast<int>(std::lround(48.f * m_dpi / 96.f));
        // thumbnails for pictures / videos, icons for everything else
        if (SUCCEEDED(SHCreateItemFromParsingName(path.c_str(), nullptr, IID_PPV_ARGS(&f))) &&
            SUCCEEDED(f->GetImage({size, size}, SIIGBF_BIGGERSIZEOK, &hbm)) && hbm) {
            BitmapToPixels(hbm, px);
            DeleteObject(hbm);
        }
        if (m_iconPx.size() > 64) m_iconPx.clear();
        p = m_iconPx.emplace(path, std::move(px)).first;
    }
    ComPtr<ID2D1Bitmap1> bmp;
    if (!p->second.bgra.empty()) {
        const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                                   D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        ctx->CreateBitmap({p->second.w, p->second.h}, p->second.bgra.data(), p->second.w * 4, props, &bmp);
    }
    m_iconBmp[path] = bmp;
    return bmp.Get();
}

void DockPopup::Render() {
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    const float dy = (1.f - a) * 10.f;
    const bool shaderGlass = m_renderer.HasGlass();
    if (shaderGlass) {
        GlassParams gp{};
        gp.cx = (kM + m_w / 2) * s;
        gp.cy = (kM + dy + m_h / 2) * s;
        gp.hw = m_w / 2 * s;
        gp.hh = m_h / 2 * s;
        gp.radius = kR * s;
        gp.scale = s;
        gp.refraction = 0.f;
        gp.blurLod = 0.f;
        gp.darkness = std::min(1.f, m_settings.darkness + 0.2f);
        gp.hasBackdrop = 0.f;
        gp.opacity = 0.94f;
        gp.maxLod = 0.f;
        gp.canvasW = std::ceil((m_w + 2 * kM) * s);
        gp.canvasH = std::ceil((m_h + 2 * kM) * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, nullptr);
    }
    ID2D1DeviceContext* ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass);
    if (!ctx) return;
    if (m_resGen != m_renderer.Generation()) {
        m_resGen = m_renderer.Generation();
        m_solid.Reset();
        m_iconBmp.clear();
        m_wicBmp.clear();
        ctx->CreateSolidColorBrush(White(1.f), &m_solid);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        return;
    }
    if (!shaderGlass) {
        m_solid->SetColor(Theme::Card(0.95f * a));
        ctx->FillRoundedRectangle(Theme::Round({{kM, kM + dy, kM + m_w, kM + dy + m_h}, kR, kR}), m_solid.Get());
    }
    ctx->SetTransform(D2D1::Matrix3x2F::Translation(kM, kM + dy));
    ctx->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                          D2D1::IdentityMatrix(), a),
                   nullptr);
    auto text = [&](const std::wstring& t, IDWriteTextFormat* f, const D2D1_RECT_F& rc, D2D1_COLOR_F c) {
        if (t.empty() || !f) return;
        m_solid->SetColor(c);
        L10n::DrawText(ctx, t.c_str(), static_cast<UINT32>(t.size()), f, rc, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    };
    if (m_iconMode) {
        const std::wstring head = m_hoverCell >= 0 && m_hoverCell < static_cast<int>(m_cells.size()) &&
                                          !m_cells[m_hoverCell].title.empty()
                                      ? m_cells[m_hoverCell].title
                                      : std::wstring(L"Hidden icons");
        text(head, m_fmtCell.Get(), {kPad + 4.f, 4.f, m_w - kPad, 28.f}, White(0.85f));
        for (int i = 0; i < static_cast<int>(m_cells.size()); ++i) {
            Cell& c = m_cells[i];
            if (i == m_hoverCell) {
                m_solid->SetColor(White(0.14f));
                ctx->FillRoundedRectangle(Theme::Round({c.img, 9.f, 9.f}), m_solid.Get());
            }
            if (!c.wic) continue;
            auto& bmp = m_wicBmp[c.wic.Get()];
            if (!bmp) ctx->CreateBitmapFromWicBitmap(c.wic.Get(), nullptr, &bmp);
            if (!bmp) continue;
            const float cx = (c.img.left + c.img.right) / 2, cy = (c.img.top + c.img.bottom) / 2, h = 12.f;
            L10n::DrawBitmap(ctx, bmp.Get(), {cx - h, cy - h, cx + h, cy + h}, 1.f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                             nullptr, nullptr);
        }
    } else if (!m_files) {
        for (int i = 0; i < static_cast<int>(m_cells.size()); ++i) {
            const Cell& c = m_cells[i];
            const bool hover = i == m_hoverCell;
            m_solid->SetColor(White(hover ? 0.14f : 0.06f));
            ctx->FillRoundedRectangle(Theme::Round({c.img, 12.f, 12.f}), m_solid.Get());
            if (hover) {
                m_solid->SetColor(White(0.35f));
                ctx->DrawRoundedRectangle(Theme::Round({{c.img.left + 0.5f, c.img.top + 0.5f, c.img.right - 0.5f, c.img.bottom - 0.5f}, 12.f, 12.f}),
                                          m_solid.Get(), 1.5f);
            }
            if (c.minimized || !c.thumb)
                text(L"Minimized", m_fmtCell.Get(), c.img, White(0.45f));
            text(c.title, m_fmtCell.Get(), {c.rc.left + 24.f, c.img.bottom + 2.f, c.rc.right - 24.f, c.rc.bottom}, White(0.9f));
        }
        if (!m_newLaunch.empty()) {
            m_solid->SetColor(White(m_hoverNew ? 0.14f : 0.05f));
            ctx->FillRoundedRectangle(Theme::Round({m_newRc, 12.f, 12.f}), m_solid.Get());
            m_solid->SetColor(White(m_hoverNew ? 0.35f : 0.14f));
            ctx->DrawRoundedRectangle(Theme::Round({{m_newRc.left + 0.5f, m_newRc.top + 0.5f, m_newRc.right - 0.5f, m_newRc.bottom - 0.5f}, 12.f, 12.f}),
                                      m_solid.Get(), 1.f);
            const float cx = (m_newRc.left + m_newRc.right) / 2, cy = (m_newRc.top + m_newRc.bottom) / 2 - 10.f;
            m_solid->SetColor(White(m_hoverNew ? 1.f : 0.75f));
            if (m_fmtGlyph)
                L10n::DrawText(ctx, &kGAdd, 1, m_fmtGlyph.Get(), {cx - 12.f, cy - 12.f, cx + 12.f, cy + 12.f}, m_solid.Get());
            text(L"New window", m_fmtCell.Get(), {m_newRc.left + 2.f, cy + 14.f, m_newRc.right - 2.f, cy + 34.f},
                 White(m_hoverNew ? 0.95f : 0.65f));
        }
    } else {
        text(m_title, m_fmtTitle.Get(), {kPad + 6.f, 4.f, m_w - kPad, kHeadH}, White(0.95f));
        if (m_cells.empty()) text(L"Empty", m_fmtCell.Get(), {0, kHeadH, m_w, m_h - FootH()}, White(0.45f));
        for (int i = 0; i < static_cast<int>(m_cells.size()); ++i) {
            const Cell& c = m_cells[i];
            if (i == m_hoverCell) {
                m_solid->SetColor(White(0.10f));
                ctx->FillRoundedRectangle(Theme::Round({{c.rc.left + 3.f, c.rc.top + 2.f, c.rc.right - 3.f, c.rc.bottom - 2.f}, 10.f, 10.f}),
                                          m_solid.Get());
            }
            if (ID2D1Bitmap1* bmp = FileIcon(c.path, ctx)) {
                const D2D1_SIZE_F sz = bmp->GetSize();  // DIP at our dpi
                const float k = std::min(48.f / std::max(sz.width, 1.f), 48.f / std::max(sz.height, 1.f));
                const float w = sz.width * k, h = sz.height * k, cx = (c.img.left + c.img.right) / 2, cy = (c.img.top + c.img.bottom) / 2;
                L10n::DrawBitmap(ctx, bmp, {cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2}, 1.f,
                                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            }
            text(c.title, m_fmtFile.Get(), {c.rc.left + 6.f, c.img.bottom + 4.f, c.rc.right - 6.f, c.rc.bottom - 2.f}, White(0.88f));
        }
        if (!m_folder.empty()) {
            const D2D1_RECT_F foot{kPad, m_h - kFootH + 4.f, m_w - kPad, m_h - 8.f};
            m_solid->SetColor(White(m_hoverFooter ? 0.16f : 0.08f));
            ctx->FillRoundedRectangle(Theme::Round({foot, 12.f, 12.f}), m_solid.Get());
            text(L"Open in File Explorer", m_fmtCell.Get(), foot, White(0.92f));
        }
    }
    ctx->PopLayer();
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    // DWM draws live thumbnails above our own content, so the ✕ lives in the title row.
    if (!m_files && !m_iconMode && m_hoverCell >= 0 && m_hoverCell < static_cast<int>(m_cells.size())) {
        const Cell& c = m_cells[m_hoverCell];
        const D2D1_POINT_2F p{kM + c.rc.right - 11.f, kM + dy + c.img.bottom + 13.f};
        m_solid->SetColor(m_hoverClose ? D2D1::ColorF(1.f, 0.27f, 0.23f, a) : D2D1::ColorF(0.25f, 0.25f, 0.28f, a));
        ctx->FillEllipse({p, 10.f, 10.f}, m_solid.Get());
        m_solid->SetColor(White(a));
        L10n::DrawText(ctx, &kGClose, 1, m_fmtGlyph.Get(), {p.x - 10.f, p.y - 10.f, p.x + 10.f, p.y + 10.f}, m_solid.Get());
    }
    m_renderer.EndDrawAndPresent();
}

int DockPopup::CellAt(float x, float y) const {
    for (int i = 0; i < static_cast<int>(m_cells.size()); ++i) {
        const D2D1_RECT_F& r = m_cells[i].rc;
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return i;
    }
    return -1;
}

bool DockPopup::OnNewTile(float x, float y) const {
    return !m_files && !m_newLaunch.empty() && x >= m_newRc.left && x <= m_newRc.right && y >= m_newRc.top &&
           y <= m_newRc.bottom;
}

void DockPopup::CloseCell(int cell) {
    if (cell < 0 || cell >= static_cast<int>(m_cells.size())) return;
    PostMessageW(m_cells[cell].hwnd, WM_CLOSE, 0, 0);
    std::vector<HWND> rest;
    for (int i = 0; i < static_cast<int>(m_cells.size()); ++i)
        if (i != cell && IsWindow(m_cells[i].hwnd)) rest.push_back(m_cells[i].hwnd);
    if (rest.empty()) {
        Hide();
        return;
    }
    ShowWindows(rest, m_anchorX, m_bottomY, m_newLaunch);  // the others stay, re-laid out
}

bool DockPopup::OnClose(float x, float y, int cell) const {
    if (m_files || m_iconMode || cell < 0) return false;
    const Cell& c = m_cells[cell];
    const float dx = x - (c.rc.right - 11.f), dy = y - (c.img.bottom + 13.f);
    return dx * dx + dy * dy <= 12.f * 12.f;
}

LRESULT CALLBACK DockPopup::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<DockPopup*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<DockPopup*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT DockPopup::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    const float s = m_dpi / 96.f;
    auto pt = [&] { return D2D1::Point2F(GET_X_LPARAM(lp) / s - kM, GET_Y_LPARAM(lp) / s - kM); };
    switch (msg) {
    case WM_TIMER:
        if (wp == kTimerFade) FinishHide();
        return 0;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const D2D1_POINT_2F p = pt();
        const bool inside = p.x >= 0 && p.y >= 0 && p.x <= m_w && p.y <= m_h;
        if (inside != m_hovered) {
            m_hovered = inside;
            if (onHover) onHover(inside);
        }
        const int cell = inside ? CellAt(p.x, p.y) : -1;
        const bool close = OnClose(p.x, p.y, cell);
        const bool footer = m_files && !m_folder.empty() && inside && p.y > m_h - kFootH;
        const bool newTile = inside && OnNewTile(p.x, p.y);
        if (cell != m_hoverCell || close != m_hoverClose || footer != m_hoverFooter || newTile != m_hoverNew) {
            m_hoverCell = cell;
            m_hoverClose = close;
            m_hoverFooter = footer;
            m_hoverNew = newTile;
            Kick();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        if (m_hovered) {
            m_hovered = false;
            if (onHover) onHover(false);
        }
        m_hoverCell = -1;
        m_hoverClose = m_hoverFooter = m_hoverNew = false;
        Kick();
        return 0;
    case WM_RBUTTONUP: {
        if (!m_iconMode) return 0;
        const D2D1_POINT_2F p = pt();
        const int cell = CellAt(p.x, p.y);
        if (cell >= 0 && onIconClick) {
            Hide();
            onIconClick(cell, true);
        }
        return 0;
    }
    case WM_MBUTTONUP: {  // middle-click a window preview: close that window, like a browser tab
        if (m_files || m_iconMode) return 0;
        const D2D1_POINT_2F p = pt();
        const int cell = CellAt(p.x, p.y);
        if (cell < 0) return 0;
        CloseCell(cell);
        return 0;
    }
    case WM_LBUTTONUP: {
        const D2D1_POINT_2F p = pt();
        const int cell = CellAt(p.x, p.y);
        if (m_iconMode) {
            if (cell >= 0 && onIconClick) {
                Hide();
                onIconClick(cell, false);
            }
            return 0;
        }
        if (m_files) {
            if (m_hoverFooter) {
                ShellExecuteW(nullptr, L"open", m_folder.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                Hide();
            } else if (cell >= 0) {
                ShellExecuteW(nullptr, L"open", m_cells[cell].path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                Hide();
            }
            return 0;
        }
        if (OnNewTile(p.x, p.y)) {
            ShellExecuteW(nullptr, L"open", m_newLaunch.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            Hide();
            return 0;
        }
        if (cell < 0) return 0;
        HWND h = m_cells[cell].hwnd;
        if (OnClose(p.x, p.y, cell)) {
            CloseCell(cell);
            return 0;
        }
        if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
        if (!SetForegroundWindow(h)) SwitchToThisWindow(h, TRUE);
        Hide();
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        Kick();
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
