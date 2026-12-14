#include "Theme.h"
#include "GameOverlay.h"
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ShellScalingApi.h>

namespace {
constexpr wchar_t kClass[] = L"GlassIsland.GameOverlay";
constexpr float kH = 26.f, kPad = 10.f, kMargin = 12.f;

D2D1_COLOR_F Heat(float v) {  // green -> amber -> red
    if (v < 0.6f) return D2D1::ColorF(0.42f, 0.9f, 0.52f);
    if (v < 0.85f) return D2D1::ColorF(1.f, 0.78f, 0.3f);
    return D2D1::ColorF(1.f, 0.42f, 0.38f);
}
}  // namespace

GameOverlay::~GameOverlay() {
    if (m_hwnd) DestroyWindow(m_hwnd);
}

bool GameOverlay::Create(HINSTANCE instance, Gpu* gpu) {
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &GameOverlay::WndProc;
    wc.hInstance = instance;
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    // layered + transparent: clicks and the mouse go straight to the game underneath
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT |
                                 WS_EX_NOREDIRECTIONBITMAP,
                             kClass, L"GlassIsland Overlay", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
    if (!m_hwnd) return false;
    SetLayeredWindowAttributes(m_hwnd, 0, 255, LWA_ALPHA);
    if (!m_renderer.Init(gpu, m_hwnd, 1, 1)) return false;
    IDWriteFactory* dw = m_renderer.DWrite();
    auto fmt = [dw](DWRITE_FONT_WEIGHT w, float size, ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, w, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &out)))
            return;
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    fmt(DWRITE_FONT_WEIGHT_SEMI_BOLD, 10.f, m_fmtLabel);
    fmt(DWRITE_FONT_WEIGHT_BOLD, 12.f, m_fmtValue);
    return m_fmtLabel && m_fmtValue;
}

void GameOverlay::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void GameOverlay::Show(HMONITOR monitor) {
    if (!m_hwnd) return;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(monitor, &mi)) return;
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = GetDpiForWindow(m_hwnd);
    m_dpi = static_cast<float>(dx);
    const float s = m_dpi / 96.f;
    m_w = 330.f;
    m_h = kH;
    const int pw = static_cast<int>(std::ceil(m_w * s)), ph = static_cast<int>(std::ceil(m_h * s));
    SetWindowPos(m_hwnd, HWND_TOPMOST, mi.rcMonitor.left + static_cast<int>(kMargin * s),
                 mi.rcMonitor.top + static_cast<int>(kMargin * s), pw, ph, SWP_NOACTIVATE);
    m_renderer.Resize(static_cast<UINT>(pw), static_cast<UINT>(ph));
    Render();
    ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
}

void GameOverlay::Hide() {
    if (m_hwnd) ShowWindow(m_hwnd, SW_HIDE);
}

void GameOverlay::SetStats(const Stats& s) {
    m_stats = s;
    if (IsShown()) {
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);  // stay above the game
        Render();
    }
}

void GameOverlay::Render() {
    ID2D1DeviceContext* ctx = m_renderer.BeginDraw(m_dpi, true);
    if (!ctx) return;
    if (m_gen != m_renderer.Generation()) {
        m_gen = m_renderer.Generation();
        m_solid.Reset();
        ctx->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f), &m_solid);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        return;
    }
    struct Cell {
        const wchar_t* label;
        std::wstring value;
        float heat;  // < 0: plain white
    };
    wchar_t buf[48];
    Cell cells[6];
    int n = 0;
    auto pct = [&](float v) {
        swprintf_s(buf, L"%.0f%%", std::clamp(v, 0.f, 1.f) * 100.f);
        return std::wstring(buf);
    };
    cells[n++] = {L"CPU", pct(m_stats.cpu), m_stats.cpu};
    if (m_stats.hasGpu) cells[n++] = {L"GPU", pct(m_stats.gpu), m_stats.gpu};
    cells[n++] = {L"RAM", pct(m_stats.ram), m_stats.ram};
    if (m_stats.vramTotalGb > 0.1) {
        swprintf_s(buf, L"%.1f/%.0f GB", m_stats.vramUsedGb, m_stats.vramTotalGb);
        cells[n++] = {L"VRAM", buf, static_cast<float>(m_stats.vramUsedGb / m_stats.vramTotalGb)};
    }
    if (m_stats.battery >= 0) {
        swprintf_s(buf, L"%d%%", m_stats.battery);
        cells[n++] = {L"BAT", buf, m_stats.battery <= 20 ? 1.f : -1.f};
    }
    SYSTEMTIME st;
    GetLocalTime(&st);
    swprintf_s(buf, L"%02u:%02u", st.wHour, st.wMinute);
    cells[n++] = {L"", buf, -1.f};

    // measure, then size the pill to its content
    IDWriteFactory* dw = m_renderer.DWrite();
    auto width = [&](const std::wstring& t, IDWriteTextFormat* f) {
        ComPtr<IDWriteTextLayout> l;
        DWRITE_TEXT_METRICS m{};
        if (!t.empty() && SUCCEEDED(dw->CreateTextLayout(t.c_str(), static_cast<UINT32>(t.size()), f, 500.f, kH, &l)))
            l->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    };
    float lw[6], vw[6], total = kPad;
    for (int i = 0; i < n; ++i) {
        lw[i] = width(cells[i].label, m_fmtLabel.Get());
        vw[i] = width(cells[i].value, m_fmtValue.Get());
        total += lw[i] + (lw[i] > 0 ? 4.f : 0.f) + vw[i] + 12.f;
    }
    total = std::min(total - 12.f + kPad, m_w);
    m_solid->SetColor(D2D1::ColorF(0.04f, 0.04f, 0.05f, 0.62f));
    ctx->FillRoundedRectangle(Theme::Round({{0.5f, 0.5f, total - 0.5f, kH - 0.5f}, kH / 2, kH / 2}), m_solid.Get());
    m_solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 0.12f));
    ctx->DrawRoundedRectangle(Theme::Round({{0.5f, 0.5f, total - 0.5f, kH - 0.5f}, kH / 2, kH / 2}), m_solid.Get(), 1.f);
    float x = kPad;
    for (int i = 0; i < n; ++i) {
        if (lw[i] > 0) {
            m_solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, 0.55f));
            ctx->DrawText(cells[i].label, static_cast<UINT32>(wcslen(cells[i].label)), m_fmtLabel.Get(),
                          {x, 0, x + lw[i] + 1.f, kH}, m_solid.Get());
            x += lw[i] + 4.f;
        }
        m_solid->SetColor(cells[i].heat < 0 ? D2D1::ColorF(1.f, 1.f, 1.f, 0.95f) : Heat(cells[i].heat));
        ctx->DrawText(cells[i].value.c_str(), static_cast<UINT32>(cells[i].value.size()), m_fmtValue.Get(),
                      {x, 0, x + vw[i] + 1.f, kH}, m_solid.Get());
        x += vw[i] + 12.f;
    }
    m_renderer.EndDrawAndPresent();
}

LRESULT CALLBACK GameOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCHITTEST) return HTTRANSPARENT;
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_PAINT) {
        ValidateRect(hwnd, nullptr);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}
