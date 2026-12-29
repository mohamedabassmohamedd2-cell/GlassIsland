#include "GlassMenu.h"
#include "L10n.h"
#include "Theme.h"
#include <windowsx.h>
#include <algorithm>
#include <cmath>
#include <string>
#include <vector>
#include "Renderer.h"
#include "Spring.h"
#include "Log.h"

namespace {
constexpr wchar_t kClass[] = L"GlassIsland.Menu";
constexpr float kM = 20.f, kPad = 6.f, kItemH = 30.f, kSepH = 9.f, kR = 14.f;
constexpr wchar_t kGCheck = 0xE73E;

D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light

HINSTANCE g_instance = nullptr;
Gpu* g_gpu = nullptr;
const Settings* g_settings = nullptr;
bool g_open = false;
std::function<bool()> g_bgBusy;
std::function<void()> g_bgTick;

struct Item {
    UINT id = 0;
    std::wstring text, shortcut;
    bool separator = false, disabled = false, checked = false, danger = false;
    float y = 0, h = 0;  // DIP inside the card
};

class Menu {
public:
    UINT Run(HMENU menu, UINT flags, int x, int y, HWND owner);

private:
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);
    bool Read(HMENU menu);
    void Kick();
    void Tick();
    void Render();
    int ItemAt(float x, float y) const;
    void Hover(int index);
    void Step(int dir);
    void Finish(UINT id) {
        if (m_done) return;  // first result wins: hiding the menu deactivates it, which must not undo a pick
        m_result = id;
        m_done = true;
    }

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    std::vector<Item> m_items;
    float m_dpi = 96.f, m_w = 0, m_h = 0;
    bool m_up = false;  // opened upwards (grows from the bottom)
    int m_hover = -1;
    bool m_done = false, m_animating = false, m_immediate = false, m_tracking = false;
    UINT m_result = 0;
    Spring m_open, m_hlY, m_hlA;
    LARGE_INTEGER m_freq{}, m_last{};
    ComPtr<ID2D1SolidColorBrush> m_solid;
    ComPtr<IDWriteTextFormat> m_fmt, m_fmtR, m_fmtGlyph;
};

bool Menu::Read(HMENU menu) {
    const int n = GetMenuItemCount(menu);
    for (int i = 0; i < n; ++i) {
        wchar_t buf[256]{};
        MENUITEMINFOW mii{sizeof(mii)};
        mii.fMask = MIIM_FTYPE | MIIM_STATE | MIIM_ID | MIIM_STRING | MIIM_SUBMENU;
        mii.dwTypeData = buf;
        mii.cch = ARRAYSIZE(buf);
        if (!GetMenuItemInfoW(menu, i, TRUE, &mii)) return false;
        if (mii.hSubMenu) return false;  // not supported: use the native menu
        Item it;
        it.id = mii.wID;
        it.separator = (mii.fType & MFT_SEPARATOR) != 0;
        it.disabled = (mii.fState & MFS_DISABLED) != 0;
        it.checked = (mii.fState & MFS_CHECKED) != 0;
        std::wstring t = buf;
        if (const size_t tab = t.find(L'\t'); tab != std::wstring::npos) {
            it.shortcut = L10n::Tr(std::wstring_view(t).substr(tab + 1));
            t.resize(tab);
        }
        t.erase(std::remove(t.begin(), t.end(), L'&'), t.end());  // mnemonics are not drawn
        it.text = L10n::Tr(std::wstring_view(t));  // menus built in English show in the chosen language
        // things that can't be undone read in red, like on the Mac
        for (const wchar_t* w : {L"Quit", L"Shut down", L"Empty", L"Uninstall", L"Close all"})
            if (t.rfind(w, 0) == 0) it.danger = true;
        m_items.push_back(std::move(it));
    }
    return !m_items.empty();
}

UINT Menu::Run(HMENU menu, UINT flags, int x, int y, HWND owner) {
    if (!Read(menu)) return TrackPopupMenuEx(menu, flags | TPM_RETURNCMD, x, y, owner, nullptr);
    QueryPerformanceFrequency(&m_freq);
    static bool registered = false;
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = &Menu::WndProc;
        wc.hInstance = g_instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClass;
        wc.style = CS_DROPSHADOW * 0;
        RegisterClassExW(&wc);
        registered = true;
    }
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass, L"GlassIsland Menu",
                             WS_POPUP, x, y, 1, 1, owner, nullptr, g_instance, this);
    if (!m_hwnd || !m_renderer.Init(g_gpu, m_hwnd, 1, 1)) {
        if (m_hwnd) DestroyWindow(m_hwnd);
        return TrackPopupMenuEx(menu, flags | TPM_RETURNCMD, x, y, owner, nullptr);
    }
    IDWriteFactory* dw = m_renderer.DWrite();
    auto fmt = [dw](const wchar_t* family, float size, DWRITE_TEXT_ALIGNMENT a, ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, DWRITE_FONT_WEIGHT_NORMAL, DWRITE_FONT_STYLE_NORMAL,
                                        DWRITE_FONT_STRETCH_NORMAL, size, L"en-us", &out)))
            return;
        out->SetTextAlignment(a);
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    };
    fmt(L"Segoe UI Variable Text", 13.f, DWRITE_TEXT_ALIGNMENT_LEADING, m_fmt);
    fmt(L"Segoe UI Variable Text", 12.f, DWRITE_TEXT_ALIGNMENT_TRAILING, m_fmtR);
    fmt(L"Segoe Fluent Icons", 12.f, DWRITE_TEXT_ALIGNMENT_CENTER, m_fmtGlyph);
    if (!m_fmt) {
        DestroyWindow(m_hwnd);
        return TrackPopupMenuEx(menu, flags | TPM_RETURNCMD, x, y, owner, nullptr);
    }

    // measure
    auto width = [&](const std::wstring& s, IDWriteTextFormat* f) {
        ComPtr<IDWriteTextLayout> l;
        DWRITE_TEXT_METRICS m{};
        if (!s.empty() && SUCCEEDED(dw->CreateTextLayout(s.c_str(), static_cast<UINT32>(s.size()), f, 2000.f, 40.f, &l)))
            l->GetMetrics(&m);
        return m.widthIncludingTrailingWhitespace;
    };
    float textW = 0, cutW = 0, cy = kPad;
    for (Item& it : m_items) {
        it.y = cy;
        it.h = it.separator ? kSepH : kItemH;
        cy += it.h;
        if (!it.separator) {
            textW = std::max(textW, width(it.text, m_fmt.Get()));
            cutW = std::max(cutW, width(it.shortcut, m_fmtR.Get()));
        }
    }
    m_w = std::max(190.f, 34.f + textW + (cutW > 0 ? cutW + 26.f : 0.f) + 16.f);
    m_h = cy + kPad;

    // place like TrackPopupMenu would, then keep it on the monitor
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    const float s = m_dpi / 96.f;
    const int pw = static_cast<int>(std::ceil((m_w + 2 * kM) * s)), ph = static_cast<int>(std::ceil((m_h + 2 * kM) * s));
    const int cw = static_cast<int>(std::ceil(m_w * s)), ch = static_cast<int>(std::ceil(m_h * s));
    const int m = static_cast<int>(std::lround(kM * s));
    int left = x, top = y;
    if (flags & TPM_RIGHTALIGN) left = x - cw;
    else if (flags & TPM_CENTERALIGN) left = x - cw / 2;
    if (flags & TPM_BOTTOMALIGN) top = y - ch;
    else if (flags & TPM_VCENTERALIGN) top = y - ch / 2;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({x, y}, MONITOR_DEFAULTTONEAREST), &mi);
    const RECT& wa = mi.rcWork;
    if (left + cw > wa.right) left = (flags & (TPM_RIGHTALIGN | TPM_CENTERALIGN)) ? wa.right - cw : x - cw;
    if (left < wa.left) left = wa.left;
    if (top + ch > wa.bottom) top = (flags & TPM_BOTTOMALIGN) ? wa.bottom - ch : y - ch;
    if (top < wa.top) top = wa.top;
    m_up = top < y;
    SetWindowPos(m_hwnd, HWND_TOPMOST, left - m, top - m, pw, ph, SWP_NOACTIVATE);
    m_renderer.Resize(static_cast<UINT>(pw), static_cast<UINT>(ph));

    const float sp = g_settings ? std::clamp(g_settings->animationSpeed, 0.25f, 3.f) : 1.f;
    const float ko = 520.f * sp * sp, kh = 900.f * sp * sp;
    m_open.Configure(ko, 2.f * std::sqrt(ko) * 0.8f, 0.003f);
    m_hlY.Configure(kh, 2.f * std::sqrt(kh) * 0.9f, 0.2f);
    m_hlA.Configure(kh, 2.f * std::sqrt(kh), 0.003f);
    m_open.SetImmediate(0.f);
    m_open.target = 1.f;

    ShowWindow(m_hwnd, SW_SHOW);
    {  // take focus so keys work and a click elsewhere closes us
        HWND fg = GetForegroundWindow();
        const DWORD me = GetCurrentThreadId(), other = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
        const bool attached = other && other != me && AttachThreadInput(me, other, TRUE);
        SetForegroundWindow(m_hwnd);
        SetFocus(m_hwnd);
        if (attached) AttachThreadInput(me, other, FALSE);
    }
    Kick();

    // modal loop, like TrackPopupMenu: our own frames + the app's messages
    g_open = true;
    MSG msg;
    const HWND startedOver = GetForegroundWindow();  // normally the menu itself
    while (!m_done) {
        // WA_INACTIVE can be lost after a quick reopen; a foreground that moves to another program closes too
        if (const HWND fg = GetForegroundWindow(); fg && fg != startedOver) {
            DWORD pid = 0;
            GetWindowThreadProcessId(fg, &pid);
            if (pid != GetCurrentProcessId()) {
                Finish(0);
                break;
            }
        }
        if (m_animating && m_immediate) {
            m_immediate = false;
            Tick();
            continue;
        }
        const bool bg = g_bgBusy && g_bgBusy();
        if (m_animating || bg) {
            const HANDLE h = m_animating ? m_renderer.FrameWaitHandle() : nullptr;
            const DWORD r = MsgWaitForMultipleObjects(h ? 1 : 0, h ? &h : nullptr, FALSE, h ? 50 : 15, QS_ALLINPUT);
            if ((h && r == WAIT_OBJECT_0) || r == WAIT_TIMEOUT) {
                if (m_animating) Tick();
                if (bg) g_bgTick();
                continue;
            }
        } else {
            MsgWaitForMultipleObjects(0, nullptr, FALSE, 150, QS_ALLINPUT);  // wake to check the foreground
        }
        while (!m_done && PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) {
                PostQuitMessage(static_cast<int>(msg.wParam));
                m_done = true;
                break;
            }
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    g_open = false;
    DestroyWindow(m_hwnd);
    m_hwnd = nullptr;
    return m_result;
}

void Menu::Kick() {
    if (!m_animating) {
        m_animating = true;
        m_immediate = true;  // the swap chain may not signal again until we present
        QueryPerformanceCounter(&m_last);
    }
}

void Menu::Tick() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    const float dt = std::clamp(static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart), 0.f,
                                1.f / 30.f);
    m_last = now;
    bool settled = true;
    for (Spring* sp : {&m_open, &m_hlY, &m_hlA}) {
        sp->Step(dt);
        settled = settled && sp->Settled();
    }
    if (settled)
        for (Spring* sp : {&m_open, &m_hlY, &m_hlA}) sp->Snap();
    Render();
    m_animating = !settled;
}

void Menu::Render() {
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    // grows out of the click point: a little scale + slide toward it
    const float sc = 0.94f + 0.06f * std::min(m_open.value, 1.04f);
    const float oy = (1.f - std::min(a, 1.f)) * (m_up ? 6.f : -6.f);
    const float cx = kM + m_w / 2, cyc = kM + m_h / 2 + oy;
    const float w = m_w * sc, h = m_h * sc;
    const bool glass = m_renderer.HasGlass();
    if (glass) {
        GlassParams gp{};
        gp.cx = cx * s;
        gp.cy = cyc * s;
        gp.hw = w / 2 * s;
        gp.hh = h / 2 * s;
        gp.radius = kR * s;
        gp.scale = s;
        gp.darkness = g_settings ? std::min(1.f, g_settings->darkness + 0.25f) : 0.6f;
        gp.hasBackdrop = 0.f;
        gp.opacity = 0.95f;
        gp.canvasW = std::ceil((m_w + 2 * kM) * s);
        gp.canvasH = std::ceil((m_h + 2 * kM) * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, nullptr);
    }
    ID2D1DeviceContext* ctx = m_renderer.BeginDraw(m_dpi, !glass);
    if (!ctx) return;
    if (!m_solid) ctx->CreateSolidColorBrush(White(1.f), &m_solid);
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        return;
    }
    if (!glass) {
        m_solid->SetColor(Theme::Card(0.97f * a));
        ctx->FillRoundedRectangle(Theme::Round({{cx - w / 2, cyc - h / 2, cx + w / 2, cyc + h / 2}, kR, kR}), m_solid.Get());
    }
    ctx->SetTransform(L10n::Frame(D2D1::Matrix3x2F::Scale(sc, sc, {cx, cyc}) * D2D1::Matrix3x2F::Translation(0, oy), m_w + 2 * kM));
    ctx->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE,
                                          D2D1::IdentityMatrix(), a),
                   nullptr);
    // rim
    m_solid->SetColor(White(0.14f));
    ctx->DrawRoundedRectangle(Theme::Round({{kM + 0.5f, kM + 0.5f, kM + m_w - 0.5f, kM + m_h - 0.5f}, kR, kR}), m_solid.Get(), 1.f);
    // gliding highlight
    if (m_hlA.value > 0.01f) {
        m_solid->SetColor(White(0.14f * std::min(m_hlA.value, 1.f)));
        ctx->FillRoundedRectangle(Theme::Round({{kM + kPad, kM + m_hlY.value, kM + m_w - kPad, kM + m_hlY.value + kItemH}, 8.f, 8.f}),
                                  m_solid.Get());
    }
    for (const Item& it : m_items) {
        const float top = kM + it.y;
        if (it.separator) {
            m_solid->SetColor(White(0.12f));
            ctx->FillRectangle({kM + 12.f, top + kSepH / 2 - 0.5f, kM + m_w - 12.f, top + kSepH / 2 + 0.5f}, m_solid.Get());
            continue;
        }
        const float alpha = it.disabled ? 0.35f : 0.95f;
        if (it.checked) {
            m_solid->SetColor(White(alpha));
            L10n::DrawText(ctx, &kGCheck, 1, m_fmtGlyph.Get(), {kM + 8.f, top, kM + 30.f, top + it.h}, m_solid.Get());
        }
        m_solid->SetColor(it.danger && !it.disabled ? D2D1::ColorF(1.f, 0.42f, 0.38f, 1.f) : White(alpha));
        L10n::DrawText(ctx, it.text.c_str(), static_cast<UINT32>(it.text.size()), m_fmt.Get(),
                      {kM + 34.f, top, kM + m_w - 12.f, top + it.h}, m_solid.Get());
        if (!it.shortcut.empty()) {
            m_solid->SetColor(White(0.45f));
            L10n::DrawText(ctx, it.shortcut.c_str(), static_cast<UINT32>(it.shortcut.size()), m_fmtR.Get(),
                          {kM + 34.f, top, kM + m_w - 14.f, top + it.h}, m_solid.Get());
        }
    }
    ctx->PopLayer();
    ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
}

int Menu::ItemAt(float x, float y) const {
    if (x < 0 || x > m_w) return -1;
    for (int i = 0; i < static_cast<int>(m_items.size()); ++i) {
        const Item& it = m_items[i];
        if (y >= it.y && y < it.y + it.h) return it.separator || it.disabled ? -1 : i;
    }
    return -1;
}

void Menu::Hover(int index) {
    if (index == m_hover) return;
    if (index >= 0) {
        if (m_hover < 0 && m_hlA.value < 0.05f) m_hlY.SetImmediate(m_items[index].y);
        m_hlY.target = m_items[index].y;
        m_hlA.target = 1.f;
    } else {
        m_hlA.target = 0.f;
    }
    m_hover = index;
    Kick();
}

void Menu::Step(int dir) {
    const int n = static_cast<int>(m_items.size());
    int i = m_hover;
    for (int k = 0; k < n; ++k) {
        i = (i < 0 ? (dir > 0 ? -1 : n) : i) + dir;
        i = (i % n + n) % n;
        if (!m_items[i].separator && !m_items[i].disabled) {
            Hover(i);
            return;
        }
    }
}

LRESULT CALLBACK Menu::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<Menu*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }
    auto* self = reinterpret_cast<Menu*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self && self->m_hwnd == hwnd ? self->Handle(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Menu::Handle(UINT msg, WPARAM wp, LPARAM lp) {
    const float s = m_dpi / 96.f;
    auto pos = [&](float& x, float& y) {
        x = L10n::MirrorX(GET_X_LPARAM(lp) / s - kM, m_w);
        y = GET_Y_LPARAM(lp) / s - kM;
    };
    switch (msg) {
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) Finish(0);  // clicked somewhere else
        return 0;
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        float x, y;
        pos(x, y);
        Hover(ItemAt(x, y));
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        Hover(-1);
        return 0;
    case WM_LBUTTONDOWN:
    case WM_RBUTTONDOWN: {
        float x, y;
        pos(x, y);
        if (x < 0 || y < 0 || x > m_w || y > m_h) Finish(0);  // the transparent shadow margin
        return 0;
    }
    case WM_LBUTTONUP:
    case WM_RBUTTONUP: {
        float x, y;
        pos(x, y);
        const int i = ItemAt(x, y);
        if (i >= 0) Finish(m_items[i].id);
        return 0;
    }
    case WM_KEYDOWN:
        switch (wp) {
        case VK_ESCAPE:
        case VK_LEFT:
            Finish(0);
            break;
        case VK_UP:
            Step(-1);
            break;
        case VK_DOWN:
        case VK_TAB:
            Step(1);
            break;
        case VK_RETURN:
        case VK_SPACE:
            if (m_hover >= 0) Finish(m_items[m_hover].id);
            break;
        }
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
}  // namespace

namespace GlassMenu {
void Init(HINSTANCE instance, Gpu* gpu, const Settings* settings) {
    g_instance = instance;
    g_gpu = gpu;
    g_settings = settings;
}

UINT Track(HMENU menu, UINT flags, int x, int y, HWND owner) {
    if (!g_gpu || !g_instance || g_open) return TrackPopupMenuEx(menu, flags | TPM_RETURNCMD, x, y, owner, nullptr);
    Menu m;
    return m.Run(menu, flags, x, y, owner);
}

bool IsOpen() { return g_open; }

void SetBackground(std::function<bool()> busy, std::function<void()> tick) {
    g_bgBusy = std::move(busy);
    g_bgTick = std::move(tick);
}
}  // namespace GlassMenu
