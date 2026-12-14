#include "ScreenTools.h"
#include "Log.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <memory>
#include <thread>
#include <vector>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.Streams.h>
#include "BackgroundTasks.h"

namespace wgi = winrt::Windows::Graphics::Imaging;
namespace wmo = winrt::Windows::Media::Ocr;

namespace {
constexpr UINT kMsgOcrDone = WM_APP + 1;  // lParam std::wstring* (nullptr: failed)
constexpr int kZoom = 12, kCells = 11;   // loupe: 11 x 11 pixels, 12x

bool CopyText(HWND owner, const std::wstring& s) {
    if (!OpenClipboard(owner)) return false;
    EmptyClipboard();
    bool ok = false;
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, (s.size() + 1) * sizeof(wchar_t))) {
        memcpy(GlobalLock(h), s.c_str(), (s.size() + 1) * sizeof(wchar_t));
        GlobalUnlock(h);
        ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
        if (!ok) GlobalFree(h);
    }
    CloseClipboard();
    return ok;
}

// OCR on a worker thread: pixels are a top-down BGRA copy of the selection
std::wstring Recognize(std::vector<BYTE> px, int w, int h, bool& ok) {
    ok = false;
    try {
        wmo::OcrEngine engine = wmo::OcrEngine::TryCreateFromUserProfileLanguages();
        if (!engine) engine = wmo::OcrEngine::TryCreateFromLanguage(winrt::Windows::Globalization::Language(L"en-US"));
        if (!engine) return L"";
        wgi::SoftwareBitmap bmp(wgi::BitmapPixelFormat::Bgra8, w, h, wgi::BitmapAlphaMode::Premultiplied);
        winrt::Windows::Storage::Streams::Buffer buf(static_cast<uint32_t>(px.size()));
        memcpy(buf.data(), px.data(), px.size());
        buf.Length(static_cast<uint32_t>(px.size()));
        bmp.CopyFromBuffer(buf);
        const wmo::OcrResult r = engine.RecognizeAsync(bmp).get();
        std::wstring out;
        for (const auto& line : r.Lines()) {
            if (!out.empty()) out += L"\r\n";
            out += line.Text().c_str();
        }
        ok = true;
        return out;
    } catch (const winrt::hresult_error& e) {
        Log(L"Text Extractor: OCR failed (0x%08X)", static_cast<unsigned>(e.code()));
        return L"";
    }
}
}  // namespace

ScreenTools::~ScreenTools() {
    if (m_hwnd) DestroyWindow(m_hwnd);
    Finish();
    if (m_font) DeleteObject(m_font);
    if (m_fontSmall) DeleteObject(m_fontSmall);
}

bool ScreenTools::Start(HINSTANCE instance, Mode mode) {
    if (m_active) return false;
    m_instance = instance;
    m_mode = mode;
    m_dragging = false;
    m_virt = {GetSystemMetrics(SM_XVIRTUALSCREEN), GetSystemMetrics(SM_YVIRTUALSCREEN), 0, 0};
    m_virt.right = m_virt.left + GetSystemMetrics(SM_CXVIRTUALSCREEN);
    m_virt.bottom = m_virt.top + GetSystemMetrics(SM_CYVIRTUALSCREEN);
    const int w = m_virt.right - m_virt.left, h = m_virt.bottom - m_virt.top;

    // freeze the screen: one capture, then everything is drawn from it
    HDC screen = GetDC(nullptr);
    BITMAPINFO bi{};
    bi.bmiHeader = {sizeof(BITMAPINFOHEADER), w, -h, 1, 32, BI_RGB};
    m_memShot = CreateCompatibleDC(screen);
    m_shot = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, reinterpret_cast<void**>(&m_pixels), nullptr, 0);
    m_oldShot = SelectObject(m_memShot, m_shot);
    BitBlt(m_memShot, 0, 0, w, h, screen, m_virt.left, m_virt.top, SRCCOPY | CAPTUREBLT);
    m_memDim = CreateCompatibleDC(screen);
    m_dim = CreateCompatibleBitmap(screen, w, h);
    m_oldDim = SelectObject(m_memDim, m_dim);
    BitBlt(m_memDim, 0, 0, w, h, m_memShot, 0, 0, SRCCOPY);
    if (mode == Text) {  // the dimmed copy the selection is cut out of
        HDC black = CreateCompatibleDC(screen);
        HBITMAP bb = CreateCompatibleBitmap(screen, 1, 1);
        HGDIOBJ ob = SelectObject(black, bb);
        SetPixel(black, 0, 0, RGB(0, 0, 0));
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 110, 0};
        AlphaBlend(m_memDim, 0, 0, w, h, black, 0, 0, 1, 1, bf);
        SelectObject(black, ob);
        DeleteObject(bb);
        DeleteDC(black);
    }
    m_memBack = CreateCompatibleDC(screen);
    m_back = CreateCompatibleBitmap(screen, w, h);
    m_oldBack = SelectObject(m_memBack, m_back);
    ReleaseDC(nullptr, screen);
    GdiFlush();

    if (!m_font) {
        m_font = CreateFontW(-22, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Segoe UI Variable Text");
        m_fontSmall = CreateFontW(-16, 0, 0, 0, FW_SEMIBOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, L"Cascadia Mono");
    }
    if (!m_hwnd) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = &ScreenTools::WndProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_CROSS);
        wc.lpszClassName = L"GlassIsland.ScreenTool";
        RegisterClassExW(&wc);
        m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, wc.lpszClassName, L"GlassIsland screen tool", WS_POPUP, 0, 0, 0, 0,
                                 nullptr, nullptr, instance, this);
    }
    if (!m_hwnd) {
        Finish();
        return false;
    }
    SetWindowDisplayAffinity(m_hwnd, excludeFromCapture ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
    GetCursorPos(&m_cur);
    m_cur.x -= m_virt.left;
    m_cur.y -= m_virt.top;
    m_active = true;
    SetWindowPos(m_hwnd, HWND_TOPMOST, m_virt.left, m_virt.top, w, h, SWP_SHOWWINDOW);
    SetForegroundWindow(m_hwnd);
    SetFocus(m_hwnd);
    SetCapture(m_hwnd);
    InvalidateRect(m_hwnd, nullptr, FALSE);
    return true;
}

void ScreenTools::Finish() {
    const bool was = m_active;
    m_active = false;  // first: ReleaseCapture below comes back as WM_CAPTURECHANGED
    if (m_hwnd && was) {
        ReleaseCapture();
        ShowWindow(m_hwnd, SW_HIDE);
    }
    auto drop = [](HDC& dc, HBITMAP& b, HGDIOBJ& old) {
        if (dc) SelectObject(dc, old), DeleteDC(dc);
        if (b) DeleteObject(b);
        dc = nullptr, b = nullptr, old = nullptr;
    };
    drop(m_memShot, m_shot, m_oldShot);
    drop(m_memDim, m_dim, m_oldDim);
    drop(m_memBack, m_back, m_oldBack);
    m_pixels = nullptr;
}

COLORREF ScreenTools::PixelAt(POINT p) const {
    const int w = m_virt.right - m_virt.left, h = m_virt.bottom - m_virt.top;
    if (!m_pixels || p.x < 0 || p.y < 0 || p.x >= w || p.y >= h) return 0;
    const BYTE* q = m_pixels + (static_cast<size_t>(p.y) * w + p.x) * 4;
    return RGB(q[2], q[1], q[0]);
}

std::wstring ScreenTools::ColorText(COLORREF c) const {
    const int r = GetRValue(c), g = GetGValue(c), b = GetBValue(c);
    wchar_t s[64];
    if (m_format == 0) {
        swprintf_s(s, L"#%02X%02X%02X", r, g, b);
    } else if (m_format == 1) {
        swprintf_s(s, L"rgb(%d, %d, %d)", r, g, b);
    } else {
        const float rf = r / 255.f, gf = g / 255.f, bf = b / 255.f;
        const float mx = std::max({rf, gf, bf}), mn = std::min({rf, gf, bf}), l = (mx + mn) / 2, d = mx - mn;
        float hue = 0, sat = 0;
        if (d > 1e-6f) {
            sat = l > 0.5f ? d / (2 - mx - mn) : d / (mx + mn);
            if (mx == rf) hue = (gf - bf) / d + (gf < bf ? 6 : 0);
            else if (mx == gf) hue = (bf - rf) / d + 2;
            else hue = (rf - gf) / d + 4;
            hue *= 60;
        }
        swprintf_s(s, L"hsl(%d, %d%%, %d%%)", static_cast<int>(std::lround(hue)) % 360, static_cast<int>(std::lround(sat * 100)),
                   static_cast<int>(std::lround(l * 100)));
    }
    return s;
}

void ScreenTools::Paint(HDC dc) {
    const int w = m_virt.right - m_virt.left, h = m_virt.bottom - m_virt.top;
    HDC b = m_memBack;
    BitBlt(b, 0, 0, w, h, m_memDim, 0, 0, SRCCOPY);
    SetBkMode(b, TRANSPARENT);
    if (m_mode == Text) {
        HPEN pen = CreatePen(PS_SOLID, 1, RGB(255, 255, 255));
        HGDIOBJ op = SelectObject(b, pen);
        if (m_dragging) {
            RECT r{std::min(m_down.x, m_cur.x), std::min(m_down.y, m_cur.y), std::max(m_down.x, m_cur.x), std::max(m_down.y, m_cur.y)};
            BitBlt(b, r.left, r.top, r.right - r.left, r.bottom - r.top, m_memShot, r.left, r.top, SRCCOPY);
            HPEN blue = CreatePen(PS_SOLID, 2, RGB(10, 132, 255));
            SelectObject(b, blue);
            SelectObject(b, GetStockObject(NULL_BRUSH));
            Rectangle(b, r.left - 1, r.top - 1, r.right + 1, r.bottom + 1);
            SelectObject(b, pen);
            DeleteObject(blue);
        } else {  // crosshair
            MoveToEx(b, 0, m_cur.y, nullptr);
            LineTo(b, w, m_cur.y);
            MoveToEx(b, m_cur.x, 0, nullptr);
            LineTo(b, m_cur.x, h);
        }
        SelectObject(b, op);
        DeleteObject(pen);
        // hint, top centre of the monitor under the pointer
        POINT sp{m_cur.x + m_virt.left, m_cur.y + m_virt.top};
        MONITORINFO mi{sizeof(mi)};
        GetMonitorInfoW(MonitorFromPoint(sp, MONITOR_DEFAULTTONEAREST), &mi);
        RECT hint{mi.rcMonitor.left - m_virt.left, mi.rcMonitor.top - m_virt.top + 70, mi.rcMonitor.right - m_virt.left,
                  mi.rcMonitor.top - m_virt.top + 110};
        SelectObject(b, m_font);
        SetTextColor(b, RGB(255, 255, 255));
        DrawTextW(b, L"Drag over text to copy it  \u00B7  Esc to cancel", -1, &hint, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    } else {
        // loupe: 11 x 11 pixels around the pointer, magnified, with a grid and the centre marked
        const int size = kCells * kZoom;
        int lx = m_cur.x + 24, ly = m_cur.y + 24;
        if (lx + size + 8 > w) lx = m_cur.x - 24 - size;
        if (ly + size + 44 > h) ly = m_cur.y - 24 - size - 36;
        HBRUSH frame = CreateSolidBrush(RGB(28, 28, 30));
        RECT fr{lx - 4, ly - 4, lx + size + 4, ly + size + 40};
        FillRect(b, &fr, frame);
        DeleteObject(frame);
        SetStretchBltMode(b, COLORONCOLOR);
        StretchBlt(b, lx, ly, size, size, m_memShot, m_cur.x - kCells / 2, m_cur.y - kCells / 2, kCells, kCells, SRCCOPY);
        HPEN grid = CreatePen(PS_SOLID, 1, RGB(60, 60, 64));
        HGDIOBJ op = SelectObject(b, grid);
        for (int i = 1; i < kCells; ++i) {
            MoveToEx(b, lx + i * kZoom, ly, nullptr);
            LineTo(b, lx + i * kZoom, ly + size);
            MoveToEx(b, lx, ly + i * kZoom, nullptr);
            LineTo(b, lx + size, ly + i * kZoom);
        }
        const COLORREF c = PixelAt(m_cur);
        const int lum = (GetRValue(c) * 299 + GetGValue(c) * 587 + GetBValue(c) * 114) / 1000;
        HPEN mark = CreatePen(PS_SOLID, 2, lum > 140 ? RGB(0, 0, 0) : RGB(255, 255, 255));
        SelectObject(b, mark);
        SelectObject(b, GetStockObject(NULL_BRUSH));
        const int c0 = lx + (kCells / 2) * kZoom, r0 = ly + (kCells / 2) * kZoom;
        Rectangle(b, c0, r0, c0 + kZoom + 1, r0 + kZoom + 1);
        SelectObject(b, op);
        DeleteObject(grid);
        DeleteObject(mark);
        // swatch + value
        HBRUSH sw = CreateSolidBrush(c);
        RECT swr{lx + 2, ly + size + 8, lx + 26, ly + size + 32};
        FillRect(b, &swr, sw);
        DeleteObject(sw);
        SelectObject(b, m_fontSmall);
        SetTextColor(b, RGB(240, 240, 240));
        RECT tr{lx + 32, ly + size + 6, lx + size + 2, ly + size + 34};
        const std::wstring t = ColorText(c);
        DrawTextW(b, t.c_str(), -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
    }
    BitBlt(dc, 0, 0, w, h, b, 0, 0, SRCCOPY);
}

void ScreenTools::CopyColor() {
    const std::wstring t = ColorText(PixelAt(m_cur));
    const bool ok = CopyText(m_hwnd, t);
    Finish();
    if (onResult) onResult(ok ? L"Colour copied" : L"Couldn't copy the colour", t);
}

void ScreenTools::RunOcr(RECT r) {
    const int vw = m_virt.right - m_virt.left;
    const int w = r.right - r.left, h = r.bottom - r.top;
    std::vector<BYTE> px;
    int ow = w, oh = h;
    if (m_pixels && w >= 4 && h >= 4) {
        // small text reads better larger: up to 3x, within the engine's 10000 px limit
        const int scale = std::clamp(600 / std::max(1, h), 1, 3);
        ow = std::min(w * scale, 9000);
        oh = std::min(h * scale, 9000);
        px.resize(static_cast<size_t>(ow) * oh * 4);
        for (int y = 0; y < oh; ++y)
            for (int x = 0; x < ow; ++x) {
                const BYTE* s = m_pixels + (static_cast<size_t>(r.top + y * h / oh) * vw + (r.left + x * w / ow)) * 4;
                BYTE* d = px.data() + (static_cast<size_t>(y) * ow + x) * 4;
                d[0] = s[0], d[1] = s[1], d[2] = s[2], d[3] = 255;
            }
    }
    Finish();
    if (px.empty()) return;
    HWND target = m_hwnd;
    BackgroundTasks::Start(L"text recognition", [target, px = std::move(px), ow, oh]() mutable {
        winrt::init_apartment(winrt::apartment_type::multi_threaded);
        bool ok = false;
        auto* text = new std::wstring(Recognize(std::move(px), ow, oh, ok));
        if (!ok) {
            delete text;
            text = nullptr;
        }
        if (!BackgroundTasks::Post(target, kMsgOcrDone, 0, reinterpret_cast<LPARAM>(text))) delete text;
        winrt::uninit_apartment();
    });
}

LRESULT CALLBACK ScreenTools::WndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* s = reinterpret_cast<ScreenTools*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        s->m_hwnd = h;
        SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(s));
    }
    auto* self = reinterpret_cast<ScreenTools*>(GetWindowLongPtrW(h, GWLP_USERDATA));
    return self ? self->Handle(msg, wp, lp) : DefWindowProcW(h, msg, wp, lp);
}

LRESULT ScreenTools::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(m_hwnd, &ps);
        if (m_active) Paint(dc);
        EndPaint(m_hwnd, &ps);
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_MOUSEMOVE:
        if (!m_active) break;
        m_cur = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        InvalidateRect(m_hwnd, nullptr, FALSE);
        return 0;
    case WM_LBUTTONDOWN:
        if (!m_active) break;
        if (m_mode == Text) {
            m_down = m_cur = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            m_dragging = true;
        }
        return 0;
    case WM_LBUTTONUP:
        if (!m_active) break;
        m_cur = {GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        if (m_mode == Color) {
            CopyColor();
        } else if (m_dragging) {
            m_dragging = false;
            RECT r{std::min(m_down.x, m_cur.x), std::min(m_down.y, m_cur.y), std::max(m_down.x, m_cur.x), std::max(m_down.y, m_cur.y)};
            if (r.right - r.left < 6 || r.bottom - r.top < 6) {  // a click, not a drag: keep going
                InvalidateRect(m_hwnd, nullptr, FALSE);
                return 0;
            }
            RunOcr(r);
        }
        return 0;
    case WM_RBUTTONUP:
        if (m_active && m_mode == Color) {
            m_format = (m_format + 1) % 3;
            InvalidateRect(m_hwnd, nullptr, FALSE);
        } else if (m_active) {
            Finish();
        }
        return 0;
    case WM_KEYDOWN:
        if (!m_active) break;
        if (wp == VK_ESCAPE) {
            Finish();
        } else if (m_mode == Color && (wp == VK_LEFT || wp == VK_RIGHT || wp == VK_UP || wp == VK_DOWN)) {
            POINT p;  // nudge the pointer one pixel
            GetCursorPos(&p);
            p.x += wp == VK_LEFT ? -1 : wp == VK_RIGHT ? 1 : 0;
            p.y += wp == VK_UP ? -1 : wp == VK_DOWN ? 1 : 0;
            SetCursorPos(p.x, p.y);
        } else if (m_mode == Color && (wp == VK_RETURN || wp == VK_SPACE)) {
            CopyColor();
        }
        return 0;
    case WM_CAPTURECHANGED:
    case WM_ACTIVATE:
        if (m_active && ((msg == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) ||
                         (msg == WM_CAPTURECHANGED && reinterpret_cast<HWND>(lp) != m_hwnd)))
            Finish();  // another window took over: give the screen back
        break;
    case kMsgOcrDone: {
        std::unique_ptr<std::wstring> text(reinterpret_cast<std::wstring*>(lp));
        if (!text) {
            if (onResult) onResult(L"Text Extractor unavailable", L"Windows has no OCR language installed");
        } else if (text->empty()) {
            if (onResult) onResult(L"No text found", L"Try a larger area");
        } else {
            const bool ok = CopyText(m_hwnd, *text);
            std::wstring preview = text->substr(0, 80);
            std::replace(preview.begin(), preview.end(), L'\r', L' ');
            std::replace(preview.begin(), preview.end(), L'\n', L' ');
            if (onResult) onResult(ok ? L"Text copied" : L"Couldn't copy the text", preview);
        }
        return 0;
    }
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
