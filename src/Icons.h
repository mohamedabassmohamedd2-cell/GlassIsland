#pragma once
#include <d2d1_1.h>
#include <wrl/client.h>
#include <algorithm>
#include <cmath>

// Phase 20: status icons drawn as vectors instead of font glyphs, so they stay crisp at
// any scaling and can show levels smoothly (Wi-Fi strength, volume, battery charge).
// Every function draws around a centre point, in DIPs, at roughly a 16 DIP size.
namespace Icons {
using Microsoft::WRL::ComPtr;

inline ComPtr<ID2D1StrokeStyle> RoundCaps(ID2D1DeviceContext* ctx) {
    ComPtr<ID2D1Factory> f;
    ctx->GetFactory(&f);
    ComPtr<ID2D1StrokeStyle> st;
    f->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                     D2D1_LINE_JOIN_ROUND),
                         nullptr, 0, &st);
    return st;
}

// circular arc around (cx, cy), angles in degrees (0 = right, -90 = up)
inline void Arc(ID2D1DeviceContext* ctx, ID2D1Brush* b, ID2D1StrokeStyle* st, float cx, float cy, float r, float a0,
                float a1, float width) {
    ComPtr<ID2D1Factory> f;
    ctx->GetFactory(&f);
    ComPtr<ID2D1PathGeometry> g;
    ComPtr<ID2D1GeometrySink> s;
    if (FAILED(f->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return;
    const float k = 3.14159265f / 180.f;
    s->BeginFigure({cx + r * std::cos(a0 * k), cy + r * std::sin(a0 * k)}, D2D1_FIGURE_BEGIN_HOLLOW);
    s->AddArc({{cx + r * std::cos(a1 * k), cy + r * std::sin(a1 * k)}, {r, r}, 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
               (a1 - a0) > 180.f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
    s->EndFigure(D2D1_FIGURE_END_OPEN);
    s->Close();
    ctx->DrawGeometry(g.Get(), b, width, st);
}

// Wi-Fi fan: a dot and three arcs; arcs above the signal level are faint.
// level 0..1, offline = everything faint.
inline void Wifi(ID2D1DeviceContext* ctx, ID2D1SolidColorBrush* b, float cx, float cy, float level, D2D1_COLOR_F c) {
    auto st = RoundCaps(ctx);
    const float ox = cx, oy = cy + 5.5f;  // the fan's origin sits low
    const int bars = level <= 0.f ? 0 : level < 0.34f ? 1 : level < 0.67f ? 2 : 3;
    const float radii[3] = {4.6f, 8.0f, 11.4f};
    for (int i = 0; i < 3; ++i) {
        D2D1_COLOR_F k = c;
        if (i >= bars) k.a *= 0.3f;
        b->SetColor(k);
        Arc(ctx, b, st.Get(), ox, oy, radii[i], -135.f, -45.f, 1.9f);
    }
    D2D1_COLOR_F k = c;
    if (bars == 0) k.a *= 0.3f;
    b->SetColor(k);
    ctx->FillEllipse({{ox, oy - 0.4f}, 1.5f, 1.5f}, b);
}

// Ethernet: three small linked squares
inline void Ethernet(ID2D1DeviceContext* ctx, ID2D1SolidColorBrush* b, float cx, float cy, D2D1_COLOR_F c) {
    b->SetColor(c);
    ctx->DrawRoundedRectangle({{cx - 2.5f, cy - 7.f, cx + 2.5f, cy - 2.f}, 1.f, 1.f}, b, 1.4f);
    ctx->DrawRoundedRectangle({{cx - 8.5f, cy + 2.f, cx - 3.5f, cy + 7.f}, 1.f, 1.f}, b, 1.4f);
    ctx->DrawRoundedRectangle({{cx + 3.5f, cy + 2.f, cx + 8.5f, cy + 7.f}, 1.f, 1.f}, b, 1.4f);
    ctx->DrawLine({cx, cy - 2.f}, {cx, cy}, b, 1.4f);
    ctx->DrawLine({cx - 6.f, cy}, {cx + 6.f, cy}, b, 1.4f);
    ctx->DrawLine({cx - 6.f, cy}, {cx - 6.f, cy + 2.f}, b, 1.4f);
    ctx->DrawLine({cx + 6.f, cy}, {cx + 6.f, cy + 2.f}, b, 1.4f);
}

// Speaker: a filled cone and up to three sound waves (by volume); a small x when muted.
inline void Speaker(ID2D1DeviceContext* ctx, ID2D1SolidColorBrush* b, float cx, float cy, float level, bool muted,
                    D2D1_COLOR_F c) {
    ComPtr<ID2D1Factory> f;
    ctx->GetFactory(&f);
    ComPtr<ID2D1PathGeometry> g;
    ComPtr<ID2D1GeometrySink> s;
    const float x = cx - 7.f;
    if (SUCCEEDED(f->CreatePathGeometry(&g)) && SUCCEEDED(g->Open(&s))) {
        s->BeginFigure({x, cy - 2.6f}, D2D1_FIGURE_BEGIN_FILLED);
        s->AddLine({x + 3.f, cy - 2.6f});
        s->AddLine({x + 7.f, cy - 6.5f});
        s->AddLine({x + 7.f, cy + 6.5f});
        s->AddLine({x + 3.f, cy + 2.6f});
        s->AddLine({x, cy + 2.6f});
        s->EndFigure(D2D1_FIGURE_END_CLOSED);
        s->Close();
        b->SetColor(c);
        ctx->FillGeometry(g.Get(), b);
    }
    auto st = RoundCaps(ctx);
    if (muted) {
        b->SetColor(c);
        ctx->DrawLine({x + 9.5f, cy - 2.8f}, {x + 15.f, cy + 2.8f}, b, 1.6f, st.Get());
        ctx->DrawLine({x + 15.f, cy - 2.8f}, {x + 9.5f, cy + 2.8f}, b, 1.6f, st.Get());
        return;
    }
    const int waves = level <= 0.01f ? 0 : level < 0.34f ? 1 : level < 0.67f ? 2 : 3;
    for (int i = 0; i < 3; ++i) {
        D2D1_COLOR_F k = c;
        if (i >= waves) k.a *= 0.25f;
        b->SetColor(k);
        Arc(ctx, b, st.Get(), x + 7.f, cy, 3.4f + i * 3.f, -42.f, 42.f, 1.6f);
    }
}

// Battery, in the Mac style: a thin rounded outline with a nub, a fill that follows the
// charge, red when low, and a lightning bolt while charging.
inline void Battery(ID2D1DeviceContext* ctx, ID2D1SolidColorBrush* b, float cx, float cy, float level, bool charging,
                    D2D1_COLOR_F ink, D2D1_COLOR_F accent) {
    const float w = 24.f, h = 12.f, x = cx - w / 2 - 1.f, y = cy - h / 2;
    D2D1_COLOR_F outline = ink;
    outline.a *= 0.55f;
    b->SetColor(outline);
    ctx->DrawRoundedRectangle({{x + 0.5f, y + 0.5f, x + w - 0.5f, y + h - 0.5f}, 3.6f, 3.6f}, b, 1.f);
    ctx->FillRoundedRectangle({{x + w + 0.8f, cy - 2.2f, x + w + 2.6f, cy + 2.2f}, 1.f, 1.f}, b);
    level = std::clamp(level, 0.f, 1.f);
    const bool low = level <= 0.2f && !charging;
    D2D1_COLOR_F fill = charging ? accent : low ? D2D1_COLOR_F{1.f, 0.27f, 0.23f, ink.a} : ink;
    fill.a *= 0.95f;
    b->SetColor(fill);
    const float fw = std::max(2.4f, (w - 4.f) * level);
    ctx->FillRoundedRectangle({{x + 2.f, y + 2.f, x + 2.f + fw, y + h - 2.f}, 1.8f, 1.8f}, b);
    if (!charging) return;
    ComPtr<ID2D1Factory> f;
    ctx->GetFactory(&f);
    ComPtr<ID2D1PathGeometry> g;
    ComPtr<ID2D1GeometrySink> s;
    if (FAILED(f->CreatePathGeometry(&g)) || FAILED(g->Open(&s))) return;
    const float bx = x + w / 2;  // the bolt, cut out of the fill with a dark outline
    s->BeginFigure({bx + 1.2f, cy - 6.2f}, D2D1_FIGURE_BEGIN_FILLED);
    s->AddLine({bx - 3.4f, cy + 0.9f});
    s->AddLine({bx - 0.2f, cy + 0.9f});
    s->AddLine({bx - 1.2f, cy + 6.2f});
    s->AddLine({bx + 3.4f, cy - 0.9f});
    s->AddLine({bx + 0.2f, cy - 0.9f});
    s->EndFigure(D2D1_FIGURE_END_CLOSED);
    s->Close();
    b->SetColor({0.f, 0.f, 0.f, 0.55f * ink.a});
    ctx->DrawGeometry(g.Get(), b, 1.6f);
    b->SetColor({1.f, 1.f, 1.f, ink.a});
    ctx->FillGeometry(g.Get(), b);
}
// Sun for brightness: the rays grow with the level
inline void Sun(ID2D1DeviceContext* ctx, ID2D1SolidColorBrush* b, float cx, float cy, float level, D2D1_COLOR_F c) {
    auto st = RoundCaps(ctx);
    b->SetColor(c);
    ctx->FillEllipse({{cx, cy}, 3.6f, 3.6f}, b);
    const float len = 1.2f + 2.6f * std::clamp(level, 0.f, 1.f);
    for (int i = 0; i < 8; ++i) {
        const float t = i * 3.14159265f / 4.f, c0 = std::cos(t), s0 = std::sin(t);
        ctx->DrawLine({cx + c0 * 5.6f, cy + s0 * 5.6f}, {cx + c0 * (5.6f + len), cy + s0 * (5.6f + len)}, b, 1.6f,
                      st.Get());
    }
}
}  // namespace Icons
