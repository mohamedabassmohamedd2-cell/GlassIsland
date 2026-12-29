#include "Dock.h"
#include "L10n.h"
#include "Theme.h"
#include <algorithm>
#include <cmath>
#include <cwctype>

namespace {
constexpr float kMargin = 8.f;
constexpr float kTipH = 26.f;
D2D1_COLOR_F White(float a) { return Theme::Ink(a); }
}
void Dock::UpdateRegion() {
    const float s = m_dpi / 96.f;
    if (m_showA.target < 0.5f && m_showA.value < 0.05f) {
        // hidden: only a thin strip along the bottom edge, so touching the edge brings it back
        RECT r{0, static_cast<LONG>(std::floor((m_canvasH - 2.f) * s)), static_cast<LONG>(std::ceil(m_canvasW * s)),
               static_cast<LONG>(std::ceil(m_canvasH * s))};
        if (EqualRect(&r, &m_lastRgn)) return;
        m_lastRgn = r;
        SetWindowRgn(m_hwnd, CreateRectRgnIndirect(&r), FALSE);
        return;
    }
    const float bodyB = std::min(m_bodyB, m_canvasH - kMargin);
    float top = bodyB - BodyH();
    for (auto& it : m_items)
        if (it->appear.value > 0.02f) top = std::min(top, it->top);
    if (m_tipA.target > 0.f || m_tipA.value > 0.02f) top = std::min(top, m_tipBottom - kTipH - 2.f);
    top = std::max(top, 0.f);
    // The dock reaches all the way down to the screen edge, and the edge strip it was revealed
    // from stays part of it. Before, the region stopped a few pixels above the edge and beside
    // the dock: a mouse resting on the edge fell out of the shown dock, it hid, the strip
    // caught the mouse again, and the dock kept bobbing up and down.
    const LONG edgeB = static_cast<LONG>(std::ceil(m_canvasH * s));
    RECT r{static_cast<LONG>(std::floor((m_bodyL - 6.f) * s)), static_cast<LONG>(std::floor((top - 4.f) * s)),
           static_cast<LONG>(std::ceil((m_bodyR + 6.f) * s)), edgeB};
    if (EqualRect(&r, &m_lastRgn)) return;
    m_lastRgn = r;
    HRGN rgn = CreateRectRgnIndirect(&r);
    if (m_settings.dockHide != 0) {  // auto-hide: keep the reveal strip along the whole bottom edge
        HRGN strip = CreateRectRgn(0, static_cast<LONG>(std::floor((m_canvasH - 2.f) * s)),
                                   static_cast<LONG>(std::ceil(m_canvasW * s)), edgeB);
        CombineRgn(rgn, rgn, strip, RGN_OR);
        DeleteObject(strip);
    }
    SetWindowRgn(m_hwnd, rgn, FALSE);
}

void Dock::EnsureResources(ID2D1DeviceContext* ctx) {
    if (m_res.generation == m_renderer.Generation()) return;
    m_res.generation = m_renderer.Generation();
    for (auto& it : m_items) {  // device-bound
        it->icon.Reset();
        it->iconRest.Reset();
    }
    m_res.shadow.Reset();
    m_res.gearBig.Reset();
    m_res.gearRest.Reset();

    ctx->CreateSolidColorBrush(White(1.f), &m_res.solid);
    const D2D1_GRADIENT_STOP gloss[] = {{0.f, White(0.10f)}, {1.f, White(0.f)}};
    const D2D1_GRADIENT_STOP rim[] = {{0.f, White(0.42f)}, {0.45f, White(0.07f)}, {1.f, White(0.20f)}};
    ComPtr<ID2D1GradientStopCollection> c;
    const auto linear = D2D1::LinearGradientBrushProperties({0, 0}, {0, 1});
    ctx->CreateGradientStopCollection(gloss, 2, &c);
    ctx->CreateLinearGradientBrush(linear, c.Get(), &m_res.gloss);
    ctx->CreateGradientStopCollection(rim, 3, &c);
    ctx->CreateLinearGradientBrush(linear, c.Get(), &m_res.rim);
}

// Phase 20: measures how much of its square an icon fills. Full-bleed icons (most Store
// apps, round browser logos) stand on their own; small, wide or odd-shaped ones (classic
// desktop apps, folders) get a uniform rounded tile, like the Mac's icon grid.
bool Dock::NeedsTile(IWICBitmap* bmp) {
    UINT w = 0, h = 0;
    if (FAILED(bmp->GetSize(&w, &h)) || !w || !h) return false;
    std::vector<BYTE> px(static_cast<size_t>(w) * h * 4);
    if (FAILED(bmp->CopyPixels(nullptr, w * 4, static_cast<UINT>(px.size()), px.data()))) return false;
    size_t solid = 0;
    UINT x0 = w, y0 = h, x1 = 0, y1 = 0;
    for (UINT y = 0; y < h; ++y)
        for (UINT x = 0; x < w; ++x)
            if (px[(static_cast<size_t>(y) * w + x) * 4 + 3] > 48) {
                ++solid;
                x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y);
            }
    if (!solid) return false;
    const float cover = static_cast<float>(solid) / (static_cast<float>(w) * h);
    const float box = static_cast<float>(x1 - x0 + 1) * (y1 - y0 + 1) / (static_cast<float>(w) * h);
    return cover < 0.52f || box < 0.7f;
}

void Dock::EnsureIcon(Item& it, ID2D1DeviceContext* ctx) {
    if (it.kind == Item::kStart || it.kind == Item::kSearch || it.kind == Item::kFolder) return;
    if (!it.iconWic && !it.iconTried && m_wic) {
        it.iconTried = true;
        auto cached = m_iconCache.find(it.iconSource);
        if (cached != m_iconCache.end()) {
            it.iconWic = cached->second;
        } else {
            RequestIcon(it.iconSource);  // arrives as kMsgIcon; the tile is empty until then
        }
    }
    if (it.iconWic && it.tile < 0) it.tile = NeedsTile(it.iconWic.Get()) ? 1 : 0;
    const UINT restPx = m_restPx ? m_restPx : std::max(16u, static_cast<UINT>(std::lround(IconSize() * m_dpi / 96.f)));
    if (it.iconWic && (!it.icon || it.iconGen != m_renderer.Generation() || it.iconRestPx != restPx)) {
        it.icon.Reset();
        it.iconRest.Reset();
        ctx->CreateBitmapFromWicBitmap(it.iconWic.Get(), nullptr, &it.icon);
        UINT w = 0, h = 0;
        it.iconWic->GetSize(&w, &h);
        ComPtr<IWICBitmapScaler> scaler;
        if (w > restPx && m_wic && SUCCEEDED(m_wic->CreateBitmapScaler(&scaler)) &&
            SUCCEEDED(scaler->Initialize(it.iconWic.Get(), restPx, restPx, WICBitmapInterpolationModeHighQualityCubic)))
            ctx->CreateBitmapFromWicBitmap(scaler.Get(), nullptr, &it.iconRest);
        it.iconRestPx = restPx;
        it.iconGen = m_renderer.Generation();
    }
}

// Mac-style app tiles (Phase 20.1). Both are drawn as vectors, so they stay sharp at any
// magnification.
namespace {
void FillTile(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, D2D1_COLOR_F top, D2D1_COLOR_F bottom, float a) {
    const float w = rc.right - rc.left, r = w * 0.225f;
    const D2D1_GRADIENT_STOP stops[] = {{0.f, {top.r, top.g, top.b, top.a * a}}, {1.f, {bottom.r, bottom.g, bottom.b, bottom.a * a}}};
    Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> c;
    Microsoft::WRL::ComPtr<ID2D1LinearGradientBrush> br;
    ctx->CreateGradientStopCollection(stops, 2, &c);
    if (c) ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, rc.top}, {0, rc.bottom}), c.Get(), &br);
    if (br) ctx->FillRoundedRectangle(Theme::Round({rc, r, r}), br.Get());
}
}  // namespace

void Dock::DrawStart(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    if (Fluent()) {  // the Orbit mark: an accent ring with a planet in the middle and a moon on it
        const float w = rc.right - rc.left, cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
        const float R = w * 0.33f;
        D2D1_COLOR_F glow = Theme::Accent(0.22f * a);
        m_res.solid->SetColor(glow);
        ctx->FillEllipse({{cx, cy}, R, R}, m_res.solid.Get());
        m_res.solid->SetColor(Theme::Accent(a));
        ctx->DrawEllipse({{cx, cy}, R, R}, m_res.solid.Get(), w * 0.075f);
        m_res.solid->SetColor(White(0.96f * a));
        ctx->FillEllipse({{cx, cy}, w * 0.12f, w * 0.12f}, m_res.solid.Get());
        const float mx = cx + R * 0.7071f, my = cy - R * 0.7071f;  // the moon, top-right on the ring
        m_res.solid->SetColor(Theme::Card(a));
        ctx->FillEllipse({{mx, my}, w * 0.105f, w * 0.105f}, m_res.solid.Get());  // a gap in the ring around it
        m_res.solid->SetColor(White(0.96f * a));
        ctx->FillEllipse({{mx, my}, w * 0.068f, w * 0.068f}, m_res.solid.Get());
        return;
    }
    // The launcher, like the Mac's Launchpad / Apps icon: a light tile with a 3x3 grid of
    // colourful app squares.
    const float w = rc.right - rc.left;
    FillTile(ctx, rc, {0.97f, 0.97f, 0.98f, 1.f}, {0.80f, 0.81f, 0.84f, 1.f}, a);
    m_res.solid->SetColor(D2D1::ColorF(0, 0, 0, 0.10f * a));
    ctx->DrawRoundedRectangle(Theme::Round({{rc.left + 0.4f, rc.top + 0.4f, rc.right - 0.4f, rc.bottom - 0.4f}, w * 0.225f, w * 0.225f}),
                              m_res.solid.Get(), 0.8f);
    static const D2D1_COLOR_F kColors[9] = {
        {1.00f, 0.36f, 0.33f, 1}, {1.00f, 0.62f, 0.18f, 1}, {1.00f, 0.82f, 0.20f, 1},
        {0.30f, 0.80f, 0.42f, 1}, {0.22f, 0.70f, 0.95f, 1}, {0.36f, 0.45f, 0.98f, 1},
        {0.66f, 0.40f, 0.95f, 1}, {1.00f, 0.38f, 0.64f, 1}, {0.55f, 0.58f, 0.64f, 1}};
    const float inset = w * 0.2f, g = w * 0.065f;
    const float cell = (w - 2 * inset - 2 * g) / 3;
    for (int j = 0; j < 3; ++j)
        for (int i = 0; i < 3; ++i) {
            const float x = rc.left + inset + i * (cell + g), y = rc.top + inset + j * (cell + g);
            D2D1_COLOR_F c = kColors[j * 3 + i];
            c.a = a;
            m_res.solid->SetColor(c);
            ctx->FillRoundedRectangle(Theme::Round({{x, y, x + cell, y + cell}, cell * 0.3f, cell * 0.3f}), m_res.solid.Get());
        }
}

// A folder stack: a frosted tile holding its first four apps as a 2 x 2 grid.
void Dock::DrawFolder(ID2D1DeviceContext* ctx, Item& folder, const D2D1_RECT_F& rc, float a) {
    const float w = rc.right - rc.left, r = w * 0.24f;
    const D2D1_RECT_F tile{rc.left + w * 0.03f, rc.top + w * 0.03f, rc.right - w * 0.03f, rc.bottom - w * 0.03f};
    m_res.solid->SetColor(Theme::g_light ? D2D1::ColorF(0.f, 0.f, 0.f, 0.10f * a) : White(0.14f * a));
    ctx->FillRoundedRectangle(Theme::Round({tile, r, r}), m_res.solid.Get());
    m_res.solid->SetColor(Theme::g_light ? D2D1::ColorF(0.f, 0.f, 0.f, 0.14f * a) : White(0.22f * a));
    ctx->DrawRoundedRectangle(Theme::Round({{tile.left + 0.5f, tile.top + 0.5f, tile.right - 0.5f, tile.bottom - 0.5f}, r, r}),
                              m_res.solid.Get(), 1.f);
    const std::vector<Item*> m = FolderMembers(folder);
    const float pad = w * 0.17f, gap = w * 0.07f, cell = (w - 2 * pad - gap) / 2;
    for (size_t i = 0; i < m.size() && i < 4; ++i) {
        EnsureIcon(*m[i], ctx);
        if (!m[i]->icon) continue;
        const float x = rc.left + pad + (i % 2) * (cell + gap), y = rc.top + pad + (i / 2) * (cell + gap);
        L10n::DrawBitmap(ctx, m[i]->icon.Get(), {x, y, x + cell, y + cell}, a, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC,
                         nullptr, nullptr);
    }
}

void Dock::DrawSearch(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float w = rc.right - rc.left, cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
    if (Fluent()) {  // no tile: a clean glass lens and handle, the same weight as the Orbit mark
        ComPtr<ID2D1Factory> fac;
        ctx->GetFactory(&fac);
        ComPtr<ID2D1StrokeStyle> cap;
        fac->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND),
                               nullptr, 0, &cap);
        const float r = w * 0.22f, lx = cx - w * 0.07f, ly = cy - w * 0.07f;
        m_res.solid->SetColor(Theme::Accent(0.20f * a));
        ctx->FillEllipse({{lx, ly}, r, r}, m_res.solid.Get());
        m_res.solid->SetColor(White(0.95f * a));
        ctx->DrawEllipse({{lx, ly}, r, r}, m_res.solid.Get(), w * 0.075f);
        const float d = r * 0.7071f + w * 0.035f;
        ctx->DrawLine({lx + d, ly + d}, {lx + d + w * 0.2f, ly + d + w * 0.2f}, m_res.solid.Get(), w * 0.095f, cap.Get());
        m_res.solid->SetColor(White(0.55f * a));  // a glint on the lens
        ctx->DrawLine({lx - r * 0.45f, ly - r * 0.15f}, {lx - r * 0.15f, ly - r * 0.45f}, m_res.solid.Get(), w * 0.045f, cap.Get());
        return;
    }
    // Search, like the Mac's Spotlight glass: a magnifier on a deep graphite-blue tile.
    FillTile(ctx, rc, {0.36f, 0.40f, 0.52f, 1.f}, {0.13f, 0.15f, 0.22f, 1.f}, a);
    m_res.solid->SetColor(D2D1::ColorF(1, 1, 1, 0.14f * a));
    ctx->DrawRoundedRectangle(Theme::Round({{rc.left + 0.5f, rc.top + 0.5f, rc.right - 0.5f, rc.bottom - 0.5f}, w * 0.225f, w * 0.225f}),
                              m_res.solid.Get(), 0.8f);
    const float r = w * 0.19f, lx = cx - w * 0.06f, ly = cy - w * 0.06f;
    m_res.solid->SetColor(D2D1::ColorF(1, 1, 1, 0.12f * a));  // a hint of glass in the lens
    ctx->FillEllipse({{lx, ly}, r, r}, m_res.solid.Get());
    m_res.solid->SetColor(D2D1::ColorF(1, 1, 1, 0.96f * a));
    ctx->DrawEllipse({{lx, ly}, r, r}, m_res.solid.Get(), w * 0.075f);
    ComPtr<ID2D1Factory> f;
    ctx->GetFactory(&f);
    ComPtr<ID2D1StrokeStyle> round;
    f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND),
                         nullptr, 0, &round);
    const float d = r * 0.7071f + w * 0.03f;
    ctx->DrawLine({lx + d, ly + d}, {lx + d + w * 0.17f, ly + d + w * 0.17f}, m_res.solid.Get(), w * 0.1f, round.Get());
}

bool Dock::IsWindowsSettings(const Item& it) {
    for (const std::wstring* k : {&it.path, &it.aumid, &it.iconSource, &it.launch}) {
        std::wstring l = *k;
        for (auto& ch : l) ch = static_cast<wchar_t>(towlower(ch));
        if (l.find(L"immersivecontrolpanel") != std::wstring::npos || l.find(L"systemsettings.exe") != std::wstring::npos ||
            l.rfind(L"ms-settings:", 0) == 0)
            return true;
    }
    return false;
}

void Dock::DrawSettingsIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    float dpiX = 96.f, dpiY = 96.f;
    ctx->GetDpi(&dpiX, &dpiY);
    const auto bake = [&](ComPtr<ID2D1Bitmap1>& bmp, UINT& have, UINT px) {
        if (bmp && have == px) return;
        bmp.Reset();
        have = px;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpiX, dpiY);
        if (FAILED(ctx->CreateBitmap({px, px}, nullptr, 0, props, &bmp))) return;
        ComPtr<ID2D1Image> old;
        ctx->GetTarget(&old);
        D2D1_MATRIX_3X2_F oldM;
        ctx->GetTransform(&oldM);
        ctx->SetTarget(bmp.Get());
        ctx->SetTransform(D2D1::Matrix3x2F::Identity());
        ctx->Clear(D2D1::ColorF(0, 0, 0, 0));
        const float side = px * 96.f / dpiX;
        DrawSettingsVector(ctx, {0, 0, side, side}, 1.f);
        ctx->SetTarget(old.Get());
        ctx->SetTransform(oldM);
    };
    const UINT restPx = std::max(16u, static_cast<UINT>(std::lround(IconSize() * dpiX / 96.f)));
    bake(m_res.gearBig, m_res.gearBigPx, m_iconPx);
    bake(m_res.gearRest, m_res.gearRestPx, restPx);
    const float px = (rc.right - rc.left) * dpiX / 96.f;
    ID2D1Bitmap1* b = px <= restPx * 1.12f && m_res.gearRest ? m_res.gearRest.Get() : m_res.gearBig.Get();
    if (!b) return DrawSettingsVector(ctx, rc, a);
    IconShadow(ctx, rc, a);
    L10n::DrawBitmap(ctx, b, rc, a, D2D1_INTERPOLATION_MODE_LINEAR, nullptr, nullptr);
}

void Dock::DrawSettingsVector(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    // Windows Settings, dressed like the Mac's System Settings: a silver gear with fine
    // teeth around a darker ring and a small inner gear, on a graphite tile.
    const float w = rc.right - rc.left, cx = (rc.left + rc.right) / 2, cy = (rc.top + rc.bottom) / 2;
    FillTile(ctx, rc, {0.56f, 0.57f, 0.60f, 1.f}, {0.30f, 0.31f, 0.34f, 1.f}, a);
    ComPtr<ID2D1Factory> f;
    ctx->GetFactory(&f);
    auto gear = [&](float rOut, float rIn, int teeth, float duty) {
        ComPtr<ID2D1PathGeometry> g;
        ComPtr<ID2D1GeometrySink> sk;
        if (FAILED(f->CreatePathGeometry(&g)) || FAILED(g->Open(&sk))) return g;
        const float step = 6.2831853f / teeth;
        for (int t = 0; t < teeth; ++t) {
            const float a0 = t * step, a1 = a0 + step * duty * 0.5f, a2 = a0 + step * duty, a3 = a0 + step;
            const float pts[4][2] = {{rIn, a0}, {rOut, a0 + step * 0.08f}, {rOut, a2 - step * 0.08f}, {rIn, a2}};
            (void)a1;
            for (int k = 0; k < 4; ++k) {
                const D2D1_POINT_2F p{cx + pts[k][0] * std::cos(pts[k][1]), cy + pts[k][0] * std::sin(pts[k][1])};
                if (t == 0 && k == 0) sk->BeginFigure(p, D2D1_FIGURE_BEGIN_FILLED);
                else sk->AddLine(p);
            }
            sk->AddArc({{cx + rIn * std::cos(a3), cy + rIn * std::sin(a3)}, {rIn, rIn}, 0.f,
                        D2D1_SWEEP_DIRECTION_CLOCKWISE, D2D1_ARC_SIZE_SMALL});
        }
        sk->EndFigure(D2D1_FIGURE_END_CLOSED);
        sk->Close();
        return g;
    };
    const D2D1_GRADIENT_STOP silver[] = {{0.f, {0.97f, 0.97f, 0.98f, a}}, {1.f, {0.66f, 0.67f, 0.70f, a}}};
    ComPtr<ID2D1GradientStopCollection> sc;
    ComPtr<ID2D1LinearGradientBrush> metal;
    ctx->CreateGradientStopCollection(silver, 2, &sc);
    if (sc) ctx->CreateLinearGradientBrush(D2D1::LinearGradientBrushProperties({0, cy - w * 0.4f}, {0, cy + w * 0.4f}),
                                           sc.Get(), &metal);
    if (!metal) return;
    if (auto outer = gear(w * 0.40f, w * 0.345f, 36, 0.5f)) ctx->FillGeometry(outer.Get(), metal.Get());
    m_res.solid->SetColor(D2D1::ColorF(0.22f, 0.23f, 0.26f, a));  // dark ring
    ctx->FillEllipse({{cx, cy}, w * 0.30f, w * 0.30f}, m_res.solid.Get());
    if (auto inner = gear(w * 0.205f, w * 0.15f, 8, 0.55f)) ctx->FillGeometry(inner.Get(), metal.Get());
    m_res.solid->SetColor(D2D1::ColorF(0.22f, 0.23f, 0.26f, a));  // hub
    ctx->FillEllipse({{cx, cy}, w * 0.075f, w * 0.075f}, m_res.solid.Get());
    m_res.solid->SetColor(D2D1::ColorF(1, 1, 1, 0.18f * a));  // spoke highlights
    for (int i = 0; i < 3; ++i) {
        const float t = i * 2.0943951f - 1.5707963f;
        ctx->DrawLine({cx + w * 0.09f * std::cos(t), cy + w * 0.09f * std::sin(t)},
                      {cx + w * 0.14f * std::cos(t), cy + w * 0.14f * std::sin(t)}, m_res.solid.Get(), w * 0.02f);
    }
}

// A soft contact shadow under an icon, like the Mac dock: one radial gradient ellipse, cheap.
void Dock::IconShadow(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    if (!m_res.shadow) {
        const D2D1_GRADIENT_STOP stops[] = {{0.f, {0.f, 0.f, 0.f, 0.30f}}, {1.f, {0.f, 0.f, 0.f, 0.f}}};
        ComPtr<ID2D1GradientStopCollection> col;
        if (FAILED(ctx->CreateGradientStopCollection(stops, 2, &col))) return;
        ctx->CreateRadialGradientBrush(D2D1::RadialGradientBrushProperties({0, 0}, {0, 0}, 1.f, 1.f), col.Get(), &m_res.shadow);
        if (!m_res.shadow) return;
    }
    const float w = rc.right - rc.left;
    const D2D1_POINT_2F c{(rc.left + rc.right) / 2, rc.bottom - w * 0.04f};
    m_res.shadow->SetCenter(c);
    m_res.shadow->SetRadiusX(w * 0.42f);
    m_res.shadow->SetRadiusY(w * 0.12f);
    m_res.shadow->SetOpacity(Theme::g_light ? 0.6f * a : a);
    ctx->FillEllipse({c, w * 0.42f, w * 0.12f}, m_res.shadow.Get());
}

void Dock::Render(double now) {
    {
        LARGE_INTEGER t;
        QueryPerformanceCounter(&t);
        m_iconDeadline = t.QuadPart + m_freq.QuadPart * 6 / 1000;  // ~6 ms of icon loading per frame
        m_iconsPending = false;
        m_iconsLoaded = 0;
    }
    const float s = m_dpi / 96.f;
    const float bodyH = BodyH();
    const float bodyB = m_bodyB, bodyT = bodyB - bodyH;
    const float bodyW = std::max(m_bodyR - m_bodyL, 1.f);
    const float r = std::min(bodyH * 0.36f, bodyW / 2);
    const float cx = (m_bodyL + m_bodyR) / 2;

    // Pass 1: liquid glass body (shared shader with the island).
    const bool shaderGlass = m_renderer.HasGlass();
    if (shaderGlass) {
        ID3D11ShaderResourceView* srv = m_settings.liquid ? m_backdrop->Srv(m_bdTarget) : nullptr;
        GlassParams gp{};
        gp.cx = cx * s;
        gp.cy = (bodyT + bodyH / 2) * s;
        gp.hw = bodyW / 2 * s;
        gp.hh = bodyH / 2 * s;
        gp.radius = r * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction;
        gp.blurLod = 2.6f * m_settings.frost * std::sqrt(s);
        gp.darkness = m_settings.darkness * 0.7f;  // a bit lighter than the island: icons carry the colour
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = m_settings.glassOpacity;
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = std::round(m_canvasW * s);
        gp.canvasH = std::ceil(m_canvasH * s);
        m_renderer.DrawGlass(gp, srv);
    }

    // Pass 2: highlights, icons, indicators, tooltip.
    ID2D1DeviceContext* ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass);
    if (!ctx) return;
    EnsureResources(ctx);
    if (!m_res.solid) {
        m_renderer.EndDrawAndPresent();
        return;
    }
    const D2D1_RECT_F body{m_bodyL, bodyT, m_bodyR, bodyB};
    const D2D1_ROUNDED_RECT pill{body, r, r};
    if (!shaderGlass) {
        m_res.solid->SetColor(D2D1::ColorF(0.08f, 0.08f, 0.10f, m_settings.glassOpacity));
        ctx->FillRoundedRectangle(Theme::Round(pill), m_res.solid.Get());
    }
    const D2D1_ROUNDED_RECT edge{{body.left + 0.5f, body.top + 0.5f, body.right - 0.5f, body.bottom - 0.5f}, r - 0.5f, r - 0.5f};
    if (Fluent()) {  // flat glass with one even edge, like the status pill beside it: no shine
        m_res.solid->SetColor(Theme::g_hairlines ? Theme::Hairline() : White(0.16f));
        ctx->DrawRoundedRectangle(Theme::Round(edge), m_res.solid.Get(), 1.f);
    } else {
        m_res.gloss->SetStartPoint({cx, bodyT});
        m_res.gloss->SetEndPoint({cx, bodyT + bodyH * 0.5f});
        ctx->FillRoundedRectangle(Theme::Round(pill), m_res.gloss.Get());
        m_res.rim->SetStartPoint({cx, bodyT});
        m_res.rim->SetEndPoint({cx, bodyB});
        ctx->DrawRoundedRectangle(Theme::Round(edge), m_res.rim.Get(), 1.f);
    }

    if (m_sepA.value > 0.01f)
        for (float sx : m_seps) {
            // a 1 x 18 hairline, centred on the icons
            const float my = (bodyT + bodyB) / 2;
            m_res.solid->SetColor(White(0.22f * std::min(m_sepA.value, 1.f)));
            ctx->FillRectangle({sx - 0.5f, my - 9.f, sx + 0.5f, my + 9.f}, m_res.solid.Get());
        }

    for (auto& p : m_items) {
        Item& it = *p;
        const float a = std::clamp(it.appear.value, 0.f, 1.f);
        if (a < 0.02f || it.size < 1.f) continue;
        const D2D1_RECT_F rc{it.x - it.size / 2, it.top, it.x + it.size / 2, it.top + it.size};
        if (Fluent()) {  // a soft tile behind the hovered icon, a fainter one behind the app in front
            const float hov = std::clamp(it.hov.value, 0.f, 1.f);
            const float act = std::clamp(it.act.value, 0.f, 1.f) * std::clamp(it.run.value, 0.f, 1.f);
            const float fill = 0.10f * hov + 0.06f * act * (1.f - hov);
            if (fill > 0.004f) {
                const float base = IconSize() * a, pad = std::max(4.f, base * 0.16f);
                const float tx = it.x, tb = bodyB - 4.f;
                const D2D1_ROUNDED_RECT tile{{tx - base / 2 - pad, tb - base - 2.f * pad + 2.f, tx + base / 2 + pad, tb}, 14.f, 14.f};
                m_res.solid->SetColor(White(fill * a));
                ctx->FillRoundedRectangle(Theme::Round(tile), m_res.solid.Get());
                if (hov > 0.01f) {  // the one you are on: accent, like every other list
                    m_res.solid->SetColor(Theme::Accent(0.24f * hov * a));
                    ctx->FillRoundedRectangle(Theme::Round(tile), m_res.solid.Get());
                    m_res.solid->SetColor(Theme::Accent(0.95f * hov * a));
                    ctx->DrawRoundedRectangle(Theme::Round(tile), m_res.solid.Get(), 1.f);
                }
            }
        }
        if (it.kind == Item::kStart) {
            DrawStart(ctx, rc, a);
        } else if (it.kind == Item::kSearch) {
            DrawSearch(ctx, rc, a);
        } else if (it.kind == Item::kFolder) {
            DrawFolder(ctx, it, rc, a);
        } else {
            EnsureIcon(it, ctx);
            if (IsWindowsSettings(it)) {
                DrawSettingsIcon(ctx, rc, a);
            } else if (it.icon && m_settings.dockTiles) {  // every app on the same rounded square
                const float w = rc.right - rc.left, tr = w * 0.225f;
                const D2D1_ROUNDED_RECT tile{{rc.left + w * 0.03f, rc.top + w * 0.03f, rc.right - w * 0.03f,
                                              rc.bottom - w * 0.03f}, tr, tr};
                m_res.solid->SetColor(Theme::g_light ? D2D1::ColorF(0.98f, 0.98f, 0.99f, 0.96f * a)
                                                     : D2D1::ColorF(0.24f, 0.24f, 0.28f, 0.92f * a));
                ctx->FillRoundedRectangle(Theme::Round(tile), m_res.solid.Get());
                m_res.gloss->SetStartPoint({0, rc.top});
                m_res.gloss->SetEndPoint({0, rc.top + w * 0.7f});
                m_res.gloss->SetOpacity(a);
                ctx->FillRoundedRectangle(Theme::Round(tile), m_res.gloss.Get());
                m_res.gloss->SetOpacity(1.f);
                m_res.solid->SetColor(Theme::g_light ? D2D1::ColorF(0, 0, 0, 0.08f * a) : White(0.16f * a));
                ctx->DrawRoundedRectangle(Theme::Round(tile), m_res.solid.Get(), 0.8f);
                const float in = w * 0.10f;
                L10n::DrawBitmap(ctx, it.icon.Get(), {rc.left + in, rc.top + in, rc.right - in, rc.bottom - in}, a,
                                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            } else if (it.icon) {
                IconShadow(ctx, rc, a);
                // at rest: the pre-scaled copy, pixel-snapped, drawn 1:1 (sharp, nearly free);
                // magnified: the big source, linear (it's never more than ~1.3x away from 1:1)
                const float ds = m_dpi / 96.f;
                const float px = it.size * ds;
                if (it.iconRest && std::fabs(px - static_cast<float>(it.iconRestPx)) <= 1.5f) {
                    // at rest: the copy made at exactly this size, drawn pixel for pixel on whole pixels
                    const auto snap = [ds](float v) { return std::round(v * ds) / ds; };
                    const float side = static_cast<float>(it.iconRestPx) / ds;
                    const float l = snap(it.x - side / 2), t = snap(it.top + (it.size - side) / 2);
                    L10n::DrawBitmap(ctx, it.iconRest.Get(), {l, t, l + side, t + side}, a,
                                     D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR, nullptr, nullptr);
                } else {  // moving or magnified: a high-quality resample of the big source
                    L10n::DrawBitmap(ctx, it.icon.Get(), rc, a, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
                }
            } else {  // no icon: a frosted tile with the first letter would be nicer; keep it simple
                m_res.solid->SetColor(White(0.18f * a));
                ctx->FillRoundedRectangle(Theme::Round({rc, it.size * 0.24f, it.size * 0.24f}), m_res.solid.Get());
            }
        }
        // notification badge (unread toasts from this app)
        if (m_settings.dockBadges && !it.aumid.empty() && m_fmtBadge) {
            auto b = m_badges.find(it.aumid);
            if (b != m_badges.end() && b->second > 0) {
                const std::wstring n = b->second > 99 ? L"99+" : std::to_wstring(b->second);
                const float k = it.size / IconSize();
                const float rb = 8.5f * k, w = std::max(2 * rb, (6.f + 6.5f * n.size()) * k);
                const D2D1_POINT_2F c{rc.right - rb * 0.55f, rc.top + rb * 0.55f};
                const D2D1_RECT_F br{c.x - w / 2, c.y - rb, c.x + w / 2, c.y + rb};
                m_res.solid->SetColor(D2D1::ColorF(1.f, 0.23f, 0.19f, a));
                ctx->FillRoundedRectangle(Theme::Round({br, rb, rb}), m_res.solid.Get());
                m_res.solid->SetColor(White(a));
                L10n::DrawText(ctx, n.c_str(), static_cast<UINT32>(n.size()), m_fmtBadge.Get(), br, m_res.solid.Get());
            }
        }
        // progress ring (a download, a build...): a small dial on the icon's lower-right corner
        if (const auto* pr = ProgressFor(it)) {
            const float k = it.size / IconSize();
            const float pr0 = 7.f * k, pcx = rc.right - pr0 * 0.7f, pcy = rc.bottom - pr0 * 0.7f;
            m_res.solid->SetColor(D2D1::ColorF(0.06f, 0.07f, 0.09f, 0.88f * a));
            ctx->FillEllipse({{pcx, pcy}, pr0 + 1.6f * k, pr0 + 1.6f * k}, m_res.solid.Get());
            m_res.solid->SetColor(White(0.22f * a));
            ctx->DrawEllipse({{pcx, pcy}, pr0 - 0.6f * k, pr0 - 0.6f * k}, m_res.solid.Get(), 1.8f * k);
            const bool ind = pr->first < -1.5f;
            const float start = ind ? static_cast<float>(pr->second % 8) * 0.7853982f : 0.f;
            const float sweep = ind ? 1.5707963f : std::clamp(pr->first, 0.f, 1.f) * 6.2831853f;
            m_res.solid->SetColor(Theme::Accent(a));
            const float rr = pr0 - 0.6f * k;
            if (sweep > 6.28f) {
                ctx->DrawEllipse({{pcx, pcy}, rr, rr}, m_res.solid.Get(), 1.8f * k);
            } else if (sweep > 0.02f) {
                ComPtr<ID2D1Factory> f;
                ctx->GetFactory(&f);
                ComPtr<ID2D1PathGeometry> g;
                ComPtr<ID2D1GeometrySink> sk;
                if (SUCCEEDED(f->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&sk))) {
                    const float end = start + sweep;
                    sk->BeginFigure({pcx + rr * std::sin(start), pcy - rr * std::cos(start)}, D2D1_FIGURE_BEGIN_HOLLOW);
                    sk->AddArc({{pcx + rr * std::sin(end), pcy - rr * std::cos(end)}, {rr, rr}, 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                                sweep > 3.14159265f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
                    sk->EndFigure(D2D1_FIGURE_END_OPEN);
                    sk->Close();
                    ctx->DrawGeometry(g.Get(), m_res.solid.Get(), 1.8f * k);
                }
            }
        }
        // running indicator: one dot per window (up to 3); a single window's dot stretches when focused
        const float run = std::clamp(it.run.value, 0.f, 1.f) * a;
        if (Fluent()) {  // a short bar: grey when open, a longer accent bar for the app in front; it pulses while launching
            const float act = std::clamp(it.act.value, 0.f, 1.f);
            float w = 6.f + 10.f * act, al = run;
            D2D1_COLOR_F col = act > 0.5f ? Theme::Accent(1.f) : White(0.6f);
            if (now < it.bounceEnd) {
                const double ph = std::fmod(now - it.bounceStart, 0.7) / 0.7;
                w = 6.f + 10.f * static_cast<float>(0.5 - 0.5 * std::cos(6.2831853 * ph));
                al = a;
                col = Theme::Accent(1.f);
            }
            if (al > 0.01f) {
                col.a *= al;
                m_res.solid->SetColor(col);
                const float y = bodyB - 3.5f;
                ctx->FillRoundedRectangle(Theme::Round({{it.x - w / 2, y - 1.5f, it.x + w / 2, y + 1.5f}, 1.5f, 1.5f}), m_res.solid.Get());
            }
        } else if (run > 0.01f) {
            const float act = std::clamp(it.act.value, 0.f, 1.f);
            const int n = std::clamp(static_cast<int>(it.windows.size()), 1, 3);
            const float y = bodyB - 4.5f;
            if (n == 1) {  // a 12 x 3 pill when focused (6 wide otherwise), with a soft glow
                const float w = 6.f + 6.f * act;
                if (act > 0.01f) {
                    m_res.solid->SetColor(Theme::Accent(0.28f * run * act));
                    ctx->FillRoundedRectangle(Theme::Round({{it.x - w / 2 - 3.f, y - 3.5f, it.x + w / 2 + 3.f, y + 3.5f}, 3.5f, 3.5f}),
                                              m_res.solid.Get());
                }
                m_res.solid->SetColor(White(run * (0.55f + 0.4f * act)));
                ctx->FillRoundedRectangle(Theme::Round({{it.x - w / 2, y - 1.5f, it.x + w / 2, y + 1.5f}, 1.5f, 1.5f}), m_res.solid.Get());
            } else {
                m_res.solid->SetColor(White(run * (0.55f + 0.4f * act)));
                for (int k = 0; k < n; ++k)
                    ctx->FillEllipse({{it.x + (k - (n - 1) / 2.f) * 6.f, y}, 2.f, 2.f}, m_res.solid.Get());
            }
        }
    }

    // tooltip pill that glides between icons
    if (m_tipA.value > 0.01f && m_tipLayout) {
        const float a = std::clamp(m_tipA.value, 0.f, 1.f);
        const float w = m_tipW + 22.f;
        const float x = std::clamp(m_tipX.value, w / 2 + 4.f, m_canvasW - w / 2 - 4.f);
        const float bottom = m_tipBottom + (1.f - a) * 6.f;
        const D2D1_ROUNDED_RECT tip{{x - w / 2, bottom - kTipH, x + w / 2, bottom}, kTipH / 2, kTipH / 2};
        m_res.solid->SetColor(Theme::Card(0.72f * a));
        ctx->FillRoundedRectangle(Theme::Round(tip), m_res.solid.Get());
        m_res.solid->SetColor(White(0.16f * a));
        ctx->DrawRoundedRectangle(Theme::Round(tip), m_res.solid.Get(), 1.f);
        m_res.solid->SetColor(White(0.95f * a));
        L10n::DrawTextLayout(ctx, {x - m_tipW / 2, bottom - kTipH}, m_tipLayout.Get(), m_res.solid.Get());
    }
    m_renderer.EndDrawAndPresent();
}


