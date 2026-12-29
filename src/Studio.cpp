#include "Studio.h"

#include <d2d1.h>
#include <dwrite.h>
#include <endpointvolume.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <mmdeviceapi.h>
#include <wincodec.h>
#include <windowsx.h>
#include <wrl/client.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "Log.h"
#include "Lyrics.h"

using Microsoft::WRL::ComPtr;

namespace Studio {
namespace {

HINSTANCE g_instance = nullptr;
Player g_player;
ComPtr<ID2D1Factory> g_d2d;
ComPtr<IDWriteFactory> g_dwrite;

constexpr UINT kMsgFrame = WM_APP + 1, kMsgWords = WM_APP + 2;
constexpr UINT_PTR kTimer = 1;

D2D1_COLOR_F Rgb(float r, float g, float b, float a = 1.f) { return {r, g, b, a}; }

// A borderless top-most window drawn with Direct2D. Deletes itself when destroyed.
class Window {
public:
    virtual ~Window() = default;
    HWND hwnd = nullptr;

    bool Create(const wchar_t* title, int x, int y, int w, int h) {
        static bool registered = false;
        if (!registered) {
            WNDCLASSEXW wc{sizeof(wc)};
            wc.lpfnWndProc = Proc;
            wc.hInstance = g_instance;
            wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
            wc.lpszClassName = L"GlassIsland.Studio";
            registered = RegisterClassExW(&wc) != 0;
        }
        if (!g_d2d && FAILED(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, g_d2d.GetAddressOf()))) return false;
        if (!g_dwrite && FAILED(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                                    reinterpret_cast<IUnknown**>(g_dwrite.GetAddressOf()))))
            return false;
        CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, L"GlassIsland.Studio", title, WS_POPUP, x, y, w, h, nullptr, nullptr,
                        g_instance, this);
        if (!hwnd) return false;
        ShowWindow(hwnd, SW_SHOW);
        SetForegroundWindow(hwnd);
        return true;
    }

protected:
    ComPtr<ID2D1HwndRenderTarget> rt;
    ComPtr<ID2D1SolidColorBrush> brush;

    virtual void Draw(float w, float h) = 0;  // DIPs
    virtual LRESULT Message(UINT msg, WPARAM wp, LPARAM lp) { return DefWindowProcW(hwnd, msg, wp, lp); }
    virtual void Lost() {}  // the render target went away: drop bitmaps

    void Repaint() { InvalidateRect(hwnd, nullptr, FALSE); }
    float Scale() const { return static_cast<float>(GetDpiForWindow(hwnd)) / 96.f; }

    ComPtr<IDWriteTextFormat> Format(float size, DWRITE_FONT_WEIGHT weight, bool centered) {
        ComPtr<IDWriteTextFormat> f;
        g_dwrite->CreateTextFormat(L"Segoe UI Variable Display", nullptr, weight, DWRITE_FONT_STYLE_NORMAL,
                                   DWRITE_FONT_STRETCH_NORMAL, size, L"", &f);
        if (f && centered) f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        return f;
    }
    void Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, const D2D1_COLOR_F& c) {
        if (!f || s.empty()) return;
        brush->SetColor(c);
        rt->DrawTextW(s.c_str(), static_cast<UINT32>(s.size()), f, rc, brush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }

private:
    void Paint() {
        RECT c{};
        GetClientRect(hwnd, &c);
        const D2D1_SIZE_U size = D2D1::SizeU(c.right, c.bottom);
        if (!rt) {
            const float dpi = Scale() * 96.f;
            auto props = D2D1::RenderTargetProperties();
            props.dpiX = props.dpiY = dpi;
            if (FAILED(g_d2d->CreateHwndRenderTarget(props, D2D1::HwndRenderTargetProperties(hwnd, size), &rt))) return;
            rt->CreateSolidColorBrush(D2D1::ColorF(1.f, 1.f, 1.f), &brush);
            Lost();
        }
        if (rt->GetPixelSize().width != size.width || rt->GetPixelSize().height != size.height) rt->Resize(size);
        rt->BeginDraw();
        const D2D1_SIZE_F s = rt->GetSize();
        Draw(s.width, s.height);
        if (rt->EndDraw() == D2DERR_RECREATE_TARGET) {
            brush.Reset();
            rt.Reset();
        }
    }

    static LRESULT CALLBACK Proc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        auto* self = reinterpret_cast<Window*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<Window*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
            self->hwnd = h;
            SetWindowLongPtrW(h, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (!self) return DefWindowProcW(h, msg, wp, lp);
        switch (msg) {
        case WM_PAINT: {
            self->Paint();
            ValidateRect(h, nullptr);
            return 0;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                DestroyWindow(h);
                return 0;
            }
            break;
        case WM_NCDESTROY: {
            const LRESULT r = DefWindowProcW(h, msg, wp, lp);
            SetWindowLongPtrW(h, GWLP_USERDATA, 0);
            self->Message(WM_NCDESTROY, 0, 0);
            delete self;
            return r;
        }
        }
        return self->Message(msg, wp, lp);
    }
};

RECT PrimaryMonitor(bool work) {
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    return work ? mi.rcWork : mi.rcMonitor;
}

std::wstring ClipboardText(HWND owner) {
    std::wstring text;
    if (!OpenClipboard(owner)) return text;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT))
        if (auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            text.assign(p, wcsnlen(p, GlobalSize(h) / sizeof(wchar_t)));
            GlobalUnlock(h);
        }
    CloseClipboard();
    return text.substr(0, 60000);
}

// ---------------------------------------------------------------- teleprompter

class Prompter : public Window {
public:
    static inline Prompter* s = nullptr;
    void Load() {
        m_text = ClipboardText(hwnd);
        m_scroll = 0.f;
        Run(false);
        Repaint();
    }
    void Run(bool on) {
        m_on = on && !m_text.empty();
        m_last = GetTickCount64();
        if (m_on) SetTimer(hwnd, kTimer, 16, nullptr);
        else KillTimer(hwnd, kTimer);
        Repaint();
    }

private:
    std::wstring m_text;
    float m_scroll = 0.f, m_speed = 40.f, m_size = 26.f, m_height = 0.f;
    bool m_on = false;
    ULONGLONG m_last = 0;

    void Draw(float w, float h) override {
        rt->Clear(Rgb(0.04f, 0.045f, 0.06f));
        const float top = 14.f, bottom = h - 34.f;
        auto f = Format(m_size, DWRITE_FONT_WEIGHT_SEMI_BOLD, true);
        ComPtr<IDWriteTextLayout> layout;
        const std::wstring shown = m_text.empty() ? L"Copy your script, then press Ctrl+V here" : m_text;
        if (f && SUCCEEDED(g_dwrite->CreateTextLayout(shown.c_str(), static_cast<UINT32>(shown.size()), f.Get(), w - 48.f,
                                                      100000.f, &layout))) {
            DWRITE_TEXT_METRICS m{};
            layout->GetMetrics(&m);
            m_height = m.height;
            rt->PushAxisAlignedClip(D2D1::RectF(0, top, w, bottom), D2D1_ANTIALIAS_MODE_ALIASED);
            brush->SetColor(Rgb(1, 1, 1, m_text.empty() ? 0.55f : 0.96f));
            rt->DrawTextLayout({24.f, top + 6.f - m_scroll}, layout.Get(), brush.Get());
            rt->PopAxisAlignedClip();
        }
        auto foot = Format(12.f, DWRITE_FONT_WEIGHT_NORMAL, true);
        wchar_t hint[160];
        swprintf_s(hint, L"%s  \u00B7  speed %.0f (\u2191\u2193)  \u00B7  size (+ \u2212)  \u00B7  Ctrl+V reload  \u00B7  Esc close",
                   m_on ? L"Space: pause" : L"Space: start", m_speed);
        Text(hint, foot.Get(), D2D1::RectF(0, h - 24.f, w, h), Rgb(1, 1, 1, 0.45f));
        brush->SetColor(Rgb(0.42f, 0.49f, 1.f));
        rt->DrawRectangle(D2D1::RectF(0.5f, 0.5f, w - 0.5f, h - 0.5f), brush.Get(), 1.f);
    }

    LRESULT Message(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_TIMER: {
            const ULONGLONG now = GetTickCount64();
            m_scroll += m_speed * static_cast<float>(now - m_last) / 1000.f;
            m_last = now;
            if (m_scroll >= std::max(0.f, m_height - 40.f)) Run(false);
            Repaint();
            return 0;
        }
        case WM_LBUTTONUP:
            Run(!m_on);
            return 0;
        case WM_MOUSEWHEEL:
            m_scroll = std::clamp(m_scroll - GET_WHEEL_DELTA_WPARAM(wp) / 3.f, 0.f, std::max(0.f, m_height - 40.f));
            Repaint();
            return 0;
        case WM_KEYDOWN:
            if (wp == VK_SPACE) Run(!m_on);
            else if (wp == VK_UP) m_speed = std::min(200.f, m_speed + 10.f);
            else if (wp == VK_DOWN) m_speed = std::max(10.f, m_speed - 10.f);
            else if (wp == VK_OEM_PLUS || wp == VK_ADD) m_size = std::min(60.f, m_size + 2.f);
            else if (wp == VK_OEM_MINUS || wp == VK_SUBTRACT) m_size = std::max(16.f, m_size - 2.f);
            else if (wp == 'V' && GetKeyState(VK_CONTROL) < 0) Load();
            Repaint();
            return 0;
        case WM_NCHITTEST: {  // the top strip drags the window
            POINT p{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
            ScreenToClient(hwnd, &p);
            return p.y < 14 * Scale() ? HTCAPTION : HTCLIENT;
        }
        case WM_NCDESTROY:
            s = nullptr;
            return 0;
        }
        return Window::Message(msg, wp, lp);
    }
};

// ---------------------------------------------------------------- camera mirror

class Mirror : public Window {
public:
    static inline Mirror* s = nullptr;
    void Start() {
        m_stop = false;
        m_thread = std::thread([this] { Read(); });
    }
    ~Mirror() override { Stop(); }

private:
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::mutex m_lock;
    std::vector<BYTE> m_pixels;  // guarded by m_lock, with the size below
    UINT m_w = 0, m_h = 0;
    std::wstring m_error;
    ComPtr<ID2D1Bitmap> m_bmp;

    void Stop() {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
    }
    void Fail(const wchar_t* why) {
        {
            std::lock_guard<std::mutex> g(m_lock);
            m_error = why;
        }
        PostMessageW(hwnd, kMsgFrame, 0, 0);
    }
    void Read() {
        const HRESULT co = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(MFStartup(MF_VERSION))) {
            Capture();
            MFShutdown();
        } else {
            Fail(L"Media Foundation is not available");
        }
        if (SUCCEEDED(co)) CoUninitialize();
    }
    void Capture() {
        ComPtr<IMFAttributes> want;
        IMFActivate** devices = nullptr;
        UINT32 count = 0;
        if (FAILED(MFCreateAttributes(&want, 1)) ||
            FAILED(want->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) ||
            FAILED(MFEnumDeviceSources(want.Get(), &devices, &count)) || !count)
            return Fail(L"No camera found");
        ComPtr<IMFMediaSource> source;
        const HRESULT opened = devices[0]->ActivateObject(IID_PPV_ARGS(&source));
        for (UINT32 i = 0; i < count; ++i) devices[i]->Release();
        CoTaskMemFree(devices);
        if (FAILED(opened)) return Fail(L"The camera is busy, or Windows blocks it for desktop apps");

        ComPtr<IMFAttributes> options;
        ComPtr<IMFSourceReader> reader;
        ComPtr<IMFMediaType> type, got;
        bool ok = SUCCEEDED(MFCreateAttributes(&options, 1)) &&
                  SUCCEEDED(options->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) &&
                  SUCCEEDED(MFCreateSourceReaderFromMediaSource(source.Get(), options.Get(), &reader)) &&
                  SUCCEEDED(MFCreateMediaType(&type)) && SUCCEEDED(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
                  SUCCEEDED(type->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) &&
                  SUCCEEDED(reader->SetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), nullptr, type.Get())) &&
                  SUCCEEDED(reader->GetCurrentMediaType(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &got));
        UINT32 w = 0, h = 0;
        if (ok) ok = SUCCEEDED(MFGetAttributeSize(got.Get(), MF_MT_FRAME_SIZE, &w, &h)) && w && h;
        if (!ok) {
            source->Shutdown();
            return Fail(L"This camera's picture format is not supported");
        }
        const LONG stride = static_cast<LONG>(MFGetAttributeUINT32(got.Get(), MF_MT_DEFAULT_STRIDE, w * 4));
        while (!m_stop) {
            DWORD flags = 0;
            ComPtr<IMFSample> sample;
            if (FAILED(reader->ReadSample(static_cast<DWORD>(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, nullptr,
                                          &sample)) ||
                (flags & (MF_SOURCE_READERF_ENDOFSTREAM | MF_SOURCE_READERF_ERROR)))
                break;
            if (!sample) continue;
            ComPtr<IMFMediaBuffer> buffer;
            BYTE* data = nullptr;
            DWORD length = 0;
            if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || FAILED(buffer->Lock(&data, nullptr, &length))) continue;
            if (length >= w * h * 4) {
                std::lock_guard<std::mutex> g(m_lock);
                m_pixels.resize(static_cast<size_t>(w) * h * 4);
                for (UINT32 y = 0; y < h; ++y) {  // mirrored left to right; bottom-up when the stride is negative
                    const UINT32 from = stride < 0 ? h - 1 - y : y;
                    const DWORD* src = reinterpret_cast<const DWORD*>(data) + static_cast<size_t>(from) * w;
                    DWORD* dst = reinterpret_cast<DWORD*>(m_pixels.data()) + static_cast<size_t>(y) * w;
                    for (UINT32 x = 0; x < w; ++x) dst[x] = src[w - 1 - x];
                }
                m_w = w;
                m_h = h;
            }
            buffer->Unlock();
            PostMessageW(hwnd, kMsgFrame, 0, 0);
        }
        source->Shutdown();  // the camera light goes off here
    }

    void Lost() override { m_bmp.Reset(); }
    void Draw(float w, float h) override {
        rt->Clear(Rgb(0, 0, 0));
        std::wstring error;
        {
            std::lock_guard<std::mutex> g(m_lock);
            error = m_error;
            if (m_w && m_h) {
                if (!m_bmp || m_bmp->GetPixelSize().width != m_w)
                    rt->CreateBitmap(D2D1::SizeU(m_w, m_h),
                                     D2D1::BitmapProperties(D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_IGNORE)),
                                     &m_bmp);
                if (m_bmp) m_bmp->CopyFromMemory(nullptr, m_pixels.data(), m_w * 4);
            }
        }
        if (m_bmp) {  // fill the window, cropping the longer side
            const D2D1_SIZE_F b = m_bmp->GetSize();
            const float k = std::max(w / b.width, h / b.height), dw = b.width * k, dh = b.height * k;
            rt->DrawBitmap(m_bmp.Get(), D2D1::RectF((w - dw) / 2, (h - dh) / 2, (w + dw) / 2, (h + dh) / 2));
        }
        auto f = Format(14.f, DWRITE_FONT_WEIGHT_NORMAL, true);
        if (!error.empty()) Text(error, f.Get(), D2D1::RectF(16, h / 2 - 20, w - 16, h / 2 + 20), Rgb(1, 1, 1, 0.9f));
        else if (!m_bmp) Text(L"Starting the camera\u2026", f.Get(), D2D1::RectF(0, h / 2 - 12, w, h / 2 + 12), Rgb(1, 1, 1, 0.7f));
    }
    LRESULT Message(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case kMsgFrame:
            Repaint();
            return 0;
        case WM_NCHITTEST:
            return HTCAPTION;  // drag it anywhere
        case WM_ACTIVATE:
            if (LOWORD(wp) == WA_INACTIVE) PostMessageW(hwnd, WM_CLOSE, 0, 0);  // never leave the camera on unseen
            return 0;
        case WM_DESTROY:
            Stop();
            return 0;
        case WM_NCDESTROY:
            s = nullptr;
            return 0;
        }
        return Window::Message(msg, wp, lp);
    }
};

// ---------------------------------------------------------------- listening room

class Room : public Window {
public:
    static inline Room* s = nullptr;
    void Start() {
        ComPtr<IMMDeviceEnumerator> devices;
        ComPtr<IMMDevice> out;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&devices))) &&
            SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eMultimedia, &out)))
            out->Activate(__uuidof(IAudioMeterInformation), CLSCTX_ALL, nullptr, &m_meter);
        Refresh();
        SetTimer(hwnd, kTimer, 33, nullptr);
    }

private:
    static constexpr int kBars = 48;
    ComPtr<IAudioMeterInformation> m_meter;
    ComPtr<ID2D1Bitmap> m_art;
    MediaInfo m_info;
    std::wstring m_key;
    std::vector<LyricLine> m_lines;
    uint32_t m_artId = 0;
    D2D1_COLOR_F m_tint{0.16f, 0.12f, 0.24f, 1.f};
    float m_level[kBars] = {}, m_phase = 0.f;
    int m_ticks = 0;

    void Refresh() {
        if (g_player.media) m_info = g_player.media();
        const std::wstring key = m_info.title + L'\x1f' + m_info.artist;
        if (key != m_key) {
            m_key = key;
            m_lines.clear();
            if (!m_info.title.empty()) Lyrics::Fetch(hwnd, kMsgWords, m_info.title, m_info.artist, m_info.duration);
        }
        if (m_info.thumbId != m_artId) m_art.Reset();
    }
    double Position() const {
        double p = m_info.position;
        if (m_info.playing && m_info.stampQpc) {
            LARGE_INTEGER now, f;
            QueryPerformanceCounter(&now);
            QueryPerformanceFrequency(&f);
            p += static_cast<double>(now.QuadPart - m_info.stampQpc) / static_cast<double>(f.QuadPart);
        }
        return p;
    }
    void Lost() override { m_art.Reset(); }

    void LoadArt() {
        m_artId = m_info.thumbId;
        m_tint = {0.16f, 0.12f, 0.24f, 1.f};
        if (!m_info.thumb || m_info.thumb->empty()) return;
        ComPtr<IWICImagingFactory> wic;
        ComPtr<IWICStream> stream;
        ComPtr<IWICBitmapDecoder> decoder;
        ComPtr<IWICBitmapFrameDecode> frame;
        ComPtr<IWICFormatConverter> conv;
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic))) ||
            FAILED(wic->CreateStream(&stream)) ||
            FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(m_info.thumb->data()), static_cast<DWORD>(m_info.thumb->size()))) ||
            FAILED(wic->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
            FAILED(decoder->GetFrame(0, &frame)) || FAILED(wic->CreateFormatConverter(&conv)) ||
            FAILED(conv->Initialize(frame.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone, nullptr, 0.f,
                                    WICBitmapPaletteTypeMedianCut)))
            return;
        rt->CreateBitmapFromWicBitmap(conv.Get(), &m_art);
        ComPtr<IWICBitmapScaler> one;  // the cover as one pixel: its average colour
        BYTE px[4] = {};
        if (SUCCEEDED(wic->CreateBitmapScaler(&one)) && SUCCEEDED(one->Initialize(conv.Get(), 1, 1, WICBitmapInterpolationModeFant)) &&
            SUCCEEDED(one->CopyPixels(nullptr, 4, 4, px)))
            m_tint = {px[2] / 255.f * 0.45f, px[1] / 255.f * 0.45f, px[0] / 255.f * 0.45f, 1.f};
    }

    void Draw(float w, float h) override {
        rt->Clear(m_tint);
        if (m_info.thumbId != m_artId || (!m_art && m_info.thumb)) LoadArt();
        const float art = std::min(h * 0.46f, w * 0.3f), left = w * 0.1f, top = h * 0.16f;
        const D2D1_RECT_F cover = D2D1::RectF(left, top, left + art, top + art);
        if (m_art) rt->DrawBitmap(m_art.Get(), cover);
        else {
            brush->SetColor(Rgb(1, 1, 1, 0.08f));
            rt->FillRectangle(cover, brush.Get());
        }
        auto title = Format(30.f, DWRITE_FONT_WEIGHT_BOLD, false), sub = Format(18.f, DWRITE_FONT_WEIGHT_NORMAL, false);
        Text(m_info.hasSession ? m_info.title : L"Nothing is playing", title.Get(),
             D2D1::RectF(left, top + art + 20, left + art, top + art + 104), Rgb(1, 1, 1, 0.98f));
        Text(m_info.artist, sub.Get(), D2D1::RectF(left, top + art + 106, left + art, top + art + 140), Rgb(1, 1, 1, 0.65f));

        // lyrics: the line being sung large, its neighbours faint
        const float lx = left + art + w * 0.06f, lr = w - w * 0.06f, cy = top + art / 2;
        auto big = Format(36.f, DWRITE_FONT_WEIGHT_BOLD, false), other = Format(22.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, false);
        int now = -1;
        const double pos = Position();
        for (int i = 0; i < static_cast<int>(m_lines.size()) && m_lines[i].t <= pos; ++i) now = i;
        for (int d = -3; d <= 3 && !m_lines.empty(); ++d) {
            const int i = now + d;
            if (i < 0 || i >= static_cast<int>(m_lines.size())) continue;
            const float y = cy + d * 62.f + (d > 0 ? 34.f : 0.f) - (d < 0 ? 0.f : 0.f);
            Text(m_lines[i].text, d == 0 ? big.Get() : other.Get(), D2D1::RectF(lx, y - 20, lr, y + (d == 0 ? 80.f : 36.f)),
                 Rgb(1, 1, 1, d == 0 ? 1.f : 0.38f - std::abs(d) * 0.07f));
        }
        if (m_lines.empty()) Text(L"No synced lyrics for this song", other.Get(), D2D1::RectF(lx, cy - 20, lr, cy + 20), Rgb(1, 1, 1, 0.4f));

        const float bw = w * 0.8f / kBars, base = h - 70.f;
        for (int i = 0; i < kBars; ++i) {
            const float bh = 4.f + m_level[i] * h * 0.14f, x = w * 0.1f + i * bw;
            brush->SetColor(Rgb(1, 1, 1, 0.55f));
            rt->FillRoundedRectangle(D2D1::RoundedRect(D2D1::RectF(x + 2, base - bh, x + bw - 2, base), 3, 3), brush.Get());
        }
        auto foot = Format(13.f, DWRITE_FONT_WEIGHT_NORMAL, true);
        Text(L"Space play / pause  \u00B7  \u2190 \u2192 previous / next  \u00B7  Esc close", foot.Get(), D2D1::RectF(0, h - 40, w, h - 16),
             Rgb(1, 1, 1, 0.45f));
    }

    LRESULT Message(UINT msg, WPARAM wp, LPARAM lp) override {
        switch (msg) {
        case WM_TIMER: {
            if (++m_ticks % 15 == 0) Refresh();  // twice a second is enough for the song and position
            float peak = 0.f;
            if (m_meter && m_info.playing) m_meter->GetPeakValue(&peak);
            m_phase += 0.35f;
            for (int i = 0; i < kBars; ++i) {  // one loudness value, shaped into a moving wave
                const float shape = 0.55f + 0.45f * std::sin(m_phase + i * 0.55f) * std::sin(i * 0.23f + m_phase * 0.37f);
                m_level[i] += (peak * shape - m_level[i]) * 0.35f;
            }
            Repaint();
            return 0;
        }
        case kMsgWords: {
            std::unique_ptr<LyricsResult> r(reinterpret_cast<LyricsResult*>(lp));
            if (r && r->key == m_key) m_lines = std::move(r->lines);
            return 0;
        }
        case WM_KEYDOWN:
            if (wp == VK_SPACE && g_player.playPause) g_player.playPause();
            else if (wp == VK_RIGHT && g_player.next) g_player.next();
            else if (wp == VK_LEFT && g_player.previous) g_player.previous();
            return 0;
        case WM_LBUTTONDBLCLK:
            DestroyWindow(hwnd);
            return 0;
        case WM_NCDESTROY:
            s = nullptr;
            return 0;
        }
        return Window::Message(msg, wp, lp);
    }
};

}  // namespace

void Init(HINSTANCE instance) { g_instance = instance; }
void SetPlayer(Player player) { g_player = std::move(player); }

void ToggleTeleprompter() {
    if (Prompter::s) {
        DestroyWindow(Prompter::s->hwnd);
        return;
    }
    const RECT m = PrimaryMonitor(true);
    const float k = GetDpiForSystem() / 96.f;
    const int w = static_cast<int>(640 * k), h = static_cast<int>(230 * k);
    auto* p = new Prompter();
    if (!p->Create(L"GlassIsland Teleprompter", (m.left + m.right - w) / 2, m.top, w, h)) {
        delete p;
        return;
    }
    Prompter::s = p;
    SetWindowDisplayAffinity(p->hwnd, WDA_EXCLUDEFROMCAPTURE);  // not seen in screen shares or recordings
    p->Load();
}

void ToggleMirror() {
    if (Mirror::s) {
        DestroyWindow(Mirror::s->hwnd);
        return;
    }
    const RECT m = PrimaryMonitor(true);
    const float k = GetDpiForSystem() / 96.f;
    const int w = static_cast<int>(440 * k), h = static_cast<int>(330 * k);
    auto* p = new Mirror();
    if (!p->Create(L"GlassIsland Mirror", (m.left + m.right - w) / 2, m.top + static_cast<int>(48 * k), w, h)) {
        delete p;
        return;
    }
    Mirror::s = p;
    p->Start();
}

void ToggleListeningRoom() {
    if (Room::s) {
        DestroyWindow(Room::s->hwnd);
        return;
    }
    const RECT m = PrimaryMonitor(false);
    auto* p = new Room();
    if (!p->Create(L"GlassIsland Listening Room", m.left, m.top, m.right - m.left, m.bottom - m.top)) {
        delete p;
        return;
    }
    Room::s = p;
    p->Start();
}

void CloseAll() {
    if (Prompter::s) DestroyWindow(Prompter::s->hwnd);
    if (Mirror::s) DestroyWindow(Mirror::s->hwnd);
    if (Room::s) DestroyWindow(Room::s->hwnd);
}

}  // namespace Studio
