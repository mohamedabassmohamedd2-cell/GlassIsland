#include "Island.h"
#include "L10n.h"
#include "Theme.h"
#include "Icons.h"
#include <algorithm>
#include <cmath>
#include <cwchar>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
constexpr float kBtnY = 146.f, kBtnDX = 58.f, kBtnR = 19.f;
constexpr wchar_t kGlyphPlay = 0xE768, kGlyphPause = 0xE769, kGlyphPrev = 0xE892, kGlyphNext = 0xE893;
constexpr wchar_t kGlyphMusic = 0xE8D6;
const float kRed[3] = {1.f, 0.27f, 0.23f};
D2D1_COLOR_F White(float a) { return D2D1::ColorF(1.f, 1.f, 1.f, a); }
D2D1_COLOR_F Rgb(const float c[3], float a) { return D2D1::ColorF(c[0], c[1], c[2], a); }
void FormatSeconds(double s, wchar_t* out, size_t n) {
    const int t = static_cast<int>(std::max(0.0, s));
    if (t >= 3600) swprintf_s(out, n, L"%d:%02d:%02d", t / 3600, (t / 60) % 60, t % 60);
    else swprintf_s(out, n, L"%d:%02d", t / 60, t % 60);
}
}
void Island::DrawGlyph(ID2D1DeviceContext* ctx, wchar_t glyph, IDWriteTextFormat* fmt, const D2D1_RECT_F& rect,
                       const D2D1_COLOR_F& color) {
    m_res.solid->SetColor(color);
    L10n::DrawText(ctx, &glyph, 1, fmt, rect, m_res.solid.Get());
}

void Island::DrawArt(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rect, float radius, float a) {
    if (m_artWic && !m_artBrush) {
        ComPtr<ID2D1Bitmap1> bmp;
        if (SUCCEEDED(ctx->CreateBitmapFromWicBitmap(m_artWic.Get(), nullptr, &bmp)))
            ctx->CreateBitmapBrush(bmp.Get(), &m_artBrush);
    }
    const D2D1_ROUNDED_RECT rr{rect, radius, radius};
    if (m_artBrush && m_artPx) {
        const float sx = (rect.right - rect.left) / m_artPx, sy = (rect.bottom - rect.top) / m_artPx;
        m_artBrush->SetTransform(L10n::Upright(D2D1::Matrix3x2F::Scale(sx, sy) * D2D1::Matrix3x2F::Translation(rect.left, rect.top),
                                               (rect.left + rect.right) / 2));
        m_artBrush->SetInterpolationMode1(D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
        m_artBrush->SetOpacity(a);
        ctx->FillRoundedRectangle(Theme::Round(rr), m_artBrush.Get());
        m_res.solid->SetColor(White(0.14f * a));
        ctx->DrawRoundedRectangle(Theme::Round(rr), m_res.solid.Get(), 1.f);
    } else {
        m_res.solid->SetColor(Rgb(MediaTint(), 0.28f * a));
        ctx->FillRoundedRectangle(Theme::Round(rr), m_res.solid.Get());
        const float side = rect.right - rect.left;
        DrawGlyph(ctx, kGlyphMusic, side > 40 ? m_fmtIconBig.Get() : m_fmtIcon.Get(), rect, White(0.8f * a));
    }
}

void Island::DrawIdleMedia(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float cy = (rc.top + rc.bottom) / 2;
    DrawArt(ctx, {rc.left + 5, cy - 11, rc.left + 27, cy + 11}, 11.f, a);
    if (const std::wstring* line = CurrentLyric(); line && rc.right - rc.left > 300.f) {  // the lyrics pill
        const float la = a * std::clamp(m_lyricA.value, 0.f, 1.f);
        const float dy = (1.f - std::clamp(m_lyricA.value, 0.f, 1.f)) * 6.f;  // rises into place
        m_res.solid->SetColor(White(0.95f * la));
        L10n::DrawText(ctx, line->c_str(), static_cast<UINT32>(line->size()), m_fmtPeekArtist.Get(),
                       {rc.left + 36, cy - 8 + dy, rc.right - 44, cy + 9 + dy}, m_res.solid.Get());
    } else if (rc.right - rc.left > 180.f) {  // between lines, or with no lyrics: the song's name
        m_res.solid->SetColor(White(0.92f * a));
        L10n::DrawText(ctx, m_media.title.c_str(), static_cast<UINT32>(m_media.title.size()), m_fmtPeekArtist.Get(),
                       {rc.left + 36, cy - 8, rc.right - 44, cy + 9}, m_res.solid.Get());
    }

    // equalizer glyph in the album colour (static: no constant redraws)
    const float rest[] = {7.f, 14.f, 10.f, 5.f};
    m_res.solid->SetColor(Rgb(MediaTint(), a));
    float x = rc.right - 34;
    for (int i = 0; i < 4; ++i) {
        const float bh = Bar(i, rest[i]);
        ctx->FillRoundedRectangle(Theme::Round({{x, cy - bh / 2, x + 3, cy + bh / 2}, 1.5f, 1.5f}), m_res.solid.Get());
        x += 5.f;
    }
}

void Island::DrawPeekClock(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float cy = (rc.top + rc.bottom) / 2;
    const float dx = (1.f - a) * -6.f;  // content glides in as it fades

    m_res.solid->SetColor(White(a));
    L10n::DrawText(ctx, m_time, static_cast<UINT32>(wcslen(m_time)), m_fmtTime.Get(),
                  {rc.left + 20 + dx, rc.top, rc.right - 20, rc.bottom}, m_res.solid.Get());

    wchar_t day[32] = L"";  // a short date on the right ("Thu 10 Dec")
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, nullptr, L"ddd d MMM", day, 32, nullptr);
    (void)cy;
    m_res.solid->SetColor(White(0.55f * a));
    L10n::DrawText(ctx, day, static_cast<UINT32>(wcslen(day)), m_fmtLabelR.Get(), {rc.left, rc.top, rc.right - 20, rc.bottom},
                  m_res.solid.Get());

}

void Island::DrawPeekMedia(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float cy = (rc.top + rc.bottom) / 2;
    const float dx = (1.f - a) * -6.f;
    DrawArt(ctx, {rc.left + 9, cy - 17, rc.left + 43, cy + 17}, 10.f, a);

    const float L = rc.left + 53 + dx, R = rc.right - 48;
    m_res.solid->SetColor(White(a));
    L10n::DrawText(ctx, m_media.title.c_str(), static_cast<UINT32>(m_media.title.size()), m_fmtPeekTitle.Get(),
                  {L, cy - 17, R, cy}, m_res.solid.Get());
    if (const std::wstring* line = CurrentLyric()) {  // the current lyric line, in the album colour
        m_res.solid->SetColor(Rgb(MediaTint(), a * std::clamp(m_lyricA.value, 0.f, 1.f)));
        L10n::DrawText(ctx, line->c_str(), static_cast<UINT32>(line->size()), m_fmtPeekArtist.Get(), {L, cy + 1, R, cy + 18},
                       m_res.solid.Get());
    } else {
        m_res.solid->SetColor(White(0.6f * a));
        L10n::DrawText(ctx, m_media.artist.c_str(), static_cast<UINT32>(m_media.artist.size()), m_fmtPeekArtist.Get(),
                      {L, cy + 1, R, cy + 18}, m_res.solid.Get());
    }

    const D2D1_RECT_F icon{rc.right - 42, rc.top, rc.right - 12, rc.bottom};
    if (m_media.playing) {
        const float rest[] = {8.f, 15.f, 11.f};
        m_res.solid->SetColor(Rgb(MediaTint(), a));
        float x = icon.left + 7;
        for (int i = 0; i < 3; ++i) {
            const float bh = Bar(i, rest[i]);
            ctx->FillRoundedRectangle(Theme::Round({{x, cy - bh / 2, x + 3, cy + bh / 2}, 1.5f, 1.5f}), m_res.solid.Get());
            x += 5.f;
        }
    } else {
        DrawGlyph(ctx, kGlyphPlay, m_fmtIcon.Get(), icon, White(0.7f * a));
    }
}

void Island::DrawExpClock(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float L = rc.left + 26, R = rc.right - 26, T = rc.top + (1.f - a) * 10.f;  // rises into place

    m_res.solid->SetColor(White(a));
    L10n::DrawText(ctx, m_time, static_cast<UINT32>(wcslen(m_time)), m_fmtBig.Get(), {L - 2, T + 14, R, T + 76},
                  m_res.solid.Get());

    m_res.solid->SetColor(White(0.72f * a));
    L10n::DrawText(ctx, m_date, static_cast<UINT32>(wcslen(m_date)), m_fmtDate.Get(), {L, T + 76, R, T + 98},
                  m_res.solid.Get());

    // two widgets beside the clock: the next task and the timer; a click opens their tab
    const auto widget = [&](int i, const wchar_t* head, const std::wstring& body) {
        D2D1_RECT_F w = ClockWidget(rc, i);
        w.top += T - rc.top;
        w.bottom += T - rc.top;
        m_res.solid->SetColor(White(0.10f * a));
        ctx->FillRoundedRectangle(Theme::Round({w, 18.f, 18.f}), m_res.solid.Get());
        m_res.solid->SetColor(Theme::Accent(a));
        L10n::DrawText(ctx, head, static_cast<UINT32>(wcslen(head)), m_fmtSmall.Get(), {w.left + 12.f, w.top + 8.f, w.right - 8.f, w.top + 26.f},
                       m_res.solid.Get());
        ctx->PushAxisAlignedClip({w.left + 12.f, w.top, w.right - 10.f, w.bottom}, D2D1_ANTIALIAS_MODE_ALIASED);
        m_res.solid->SetColor(White(0.95f * a));
        L10n::DrawText(ctx, body.c_str(), static_cast<UINT32>(body.size()), m_fmtArtist.Get(),
                       {w.left + 12.f, w.top + 28.f, w.right + 600.f, w.bottom - 4.f}, m_res.solid.Get());
        ctx->PopAxisAlignedClip();
    };
    widget(0, L"Tasks", m_tasks.empty() ? std::wstring(L"Nothing to do") : m_tasks[0]);
    wchar_t clock[24] = L"Off";
    if (m_timerOn) {
        const ULONGLONG secs = (TimerLeft() + 999) / 1000;
        swprintf_s(clock, L"%llu:%02llu", secs / 60, secs % 60);
    } else if (m_swOn || m_swHeld) {
        const ULONGLONG ms = StopwatchMs();
        swprintf_s(clock, L"%02llu:%02llu", ms / 60000, ms / 1000 % 60);
    }
    widget(1, m_timerOn || !(m_swOn || m_swHeld) ? L"Timer" : L"Stopwatch", clock);
}

void Island::DrawExpMedia(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float L = rc.left + 22, R = rc.right - 22, T = rc.top + (1.f - a) * 10.f;
    const float* tint = MediaTint();

    if (m_hasTint) {  // the cover colours the card, strongest beside the artwork
        const D2D1_ROUNDED_RECT card = Theme::Round({{rc.left + 3.f, rc.top + 3.f, rc.right - 3.f, rc.bottom - 3.f}, 40.f, 40.f});
        m_res.solid->SetColor(Rgb(tint, 0.18f * a));
        ctx->FillRoundedRectangle(card, m_res.solid.Get());
        // a soft halo that fades to nothing, so it has no edge of its own
        const D2D1_GRADIENT_STOP stops[2] = {{0.f, Rgb(tint, 0.20f * a)}, {1.f, Rgb(tint, 0.f)}};
        Microsoft::WRL::ComPtr<ID2D1GradientStopCollection> halo;
        Microsoft::WRL::ComPtr<ID2D1RadialGradientBrush> brush;
        if (SUCCEEDED(ctx->CreateGradientStopCollection(stops, 2, &halo)) &&
            SUCCEEDED(ctx->CreateRadialGradientBrush(
                D2D1::RadialGradientBrushProperties({L + 36.f, T + 56.f}, {0.f, 0.f}, 170.f, 120.f), halo.Get(), &brush)))
            ctx->FillRoundedRectangle(card, brush.Get());
    }
    DrawArt(ctx, {L, T + 20, L + 72, T + 92}, 14.f, a);

    m_res.solid->SetColor(White(a));
    L10n::DrawText(ctx, m_media.title.c_str(), static_cast<UINT32>(m_media.title.size()), m_fmtTitle.Get(),
                  {L + 88, T + 32, R - 34.f, T + 56}, m_res.solid.Get());
    // the equalizer beside the title: follows the sound, rests low when paused
    for (int i = 0; i < 4; ++i) {
        const float h = Bar(i, 4.f) * 1.25f, x = R - 24.f + i * 6.f, cy = T + 44.f;
        m_res.solid->SetColor(Rgb(tint, 0.95f * a));
        ctx->FillRoundedRectangle(Theme::Round({{x, cy - h / 2, x + 3.5f, cy + h / 2}, 1.75f, 1.75f}), m_res.solid.Get());
    }
    if (const std::wstring* line = CurrentLyric()) {
        m_res.solid->SetColor(Rgb(tint, a * std::clamp(m_lyricA.value, 0.f, 1.f)));
        L10n::DrawText(ctx, line->c_str(), static_cast<UINT32>(line->size()), m_fmtArtist.Get(), {L + 88, T + 57, R, T + 78},
                       m_res.solid.Get());
    } else {
        m_res.solid->SetColor(White(0.62f * a));
        L10n::DrawText(ctx, m_media.artist.c_str(), static_cast<UINT32>(m_media.artist.size()), m_fmtArtist.Get(),
                      {L + 88, T + 57, R, T + 78}, m_res.solid.Get());
    }

    // output picker: a speaker button at the top right, left of the volume
    m_outRc = a > 0.95f ? D2D1_RECT_F{R - 82.f, T + 1.f, R - 58.f, T + 21.f} : D2D1_RECT_F{};
    if (a > 0.95f) {
        if (m_hoverOut) {
            m_res.solid->SetColor(White(0.14f * a));
            ctx->FillRoundedRectangle(Theme::Round({m_outRc, 7.f, 7.f}), m_res.solid.Get());
        }
        DrawGlyph(ctx, 0xE7F5, m_fmtIconSmall.Get(), {m_outRc.left + 5.f, T + 4.f, m_outRc.right - 5.f, T + 18.f},
                  White((m_hoverOut ? 0.9f : 0.5f) * a));
    }
    if (m_cardVolPct >= 0) {  // the music app's own volume, top right ("scroll here to change it")
        wchar_t v[16];
        swprintf_s(v, L"%d%%", m_cardVolPct);
        const wchar_t glyph = m_cardVolPct == 0 ? 0xE74F : m_cardVolPct < 34 ? 0xE993 : m_cardVolPct < 67 ? 0xE994 : 0xE995;
        DrawGlyph(ctx, glyph, m_fmtIconSmall.Get(), {R - 50.f, T + 4.f, R - 36.f, T + 18.f}, White(0.5f * a));
        m_res.solid->SetColor(White(0.5f * a));
        L10n::DrawText(ctx, v, static_cast<UINT32>(wcslen(v)), m_fmtTimeR.Get(), {R - 36.f, T + 4.f, R, T + 18.f}, m_res.solid.Get());
    }
    if (m_appVolPct >= 0) {  // the music app's own volume, while the wheel moves it
        const float y = T + 106;
        m_res.solid->SetColor(White(0.16f * a));
        ctx->FillRoundedRectangle(Theme::Round({{L, y, R, y + 4}, 2, 2}), m_res.solid.Get());
        m_res.solid->SetColor(White(0.9f * a));
        ctx->FillRoundedRectangle(Theme::Round({{L, y, L + (R - L) * m_appVolPct / 100.f, y + 4}, 2, 2}), m_res.solid.Get());
        const std::wstring pct = L10n::Fmt(L"App volume  %d%%", m_appVolPct);
        m_res.solid->SetColor(White(0.62f * a));
        L10n::DrawText(ctx, pct.c_str(), static_cast<UINT32>(pct.size()), m_fmtTimeL.Get(), {L, y + 7, R, y + 22}, m_res.solid.Get());
    } else if (m_media.duration > 0) {
        const double pos = m_seeking ? m_seekFrac * m_media.duration : MediaPosition();
        const float frac = static_cast<float>(pos / m_media.duration);
        const float y = T + 106;
        m_seekRc = a > 0.95f && m_media.canSeek ? D2D1_RECT_F{L - 4.f, y - 8.f, R + 4.f, y + 12.f} : D2D1_RECT_F{};
        const bool big = m_seeking || m_hoverSeek;  // the bar thickens and grows a knob under the pointer
        const float th = big ? 6.f : 4.f, y0 = y + 2.f - th / 2;
        m_res.solid->SetColor(White(0.16f * a));
        ctx->FillRoundedRectangle(Theme::Round({{L, y0, R, y0 + th}, th / 2, th / 2}), m_res.solid.Get());
        m_res.solid->SetColor(Rgb(tint, a));
        const float fx = L + (R - L) * std::clamp(frac, 0.f, 1.f);
        ctx->FillRoundedRectangle(Theme::Round({{L, y0, fx, y0 + th}, th / 2, th / 2}), m_res.solid.Get());
        if (big) {
            m_res.solid->SetColor(White(a));
            ctx->FillEllipse({{fx, y + 2.f}, 6.f, 6.f}, m_res.solid.Get());
        }

        wchar_t el[24], rem[24] = L"-";
        FormatSeconds(pos, el, 24);
        FormatSeconds(m_media.duration - pos, rem + 1, 23);
        m_res.solid->SetColor(White(0.5f * a));
        L10n::DrawText(ctx, el, static_cast<UINT32>(wcslen(el)), m_fmtTimeL.Get(), {L, y + 7, R, y + 22}, m_res.solid.Get());
        L10n::DrawText(ctx, rem, static_cast<UINT32>(wcslen(rem)), m_fmtTimeR.Get(), {L, y + 7, R, y + 22},
                      m_res.solid.Get());
    }

    const float cx = (rc.left + rc.right) / 2, by = T + kBtnY;
    const wchar_t glyphs[3] = {kGlyphPrev, m_media.playing ? kGlyphPause : kGlyphPlay, kGlyphNext};
    const bool enabled[3] = {m_media.canPrev, true, m_media.canNext};
    for (int i = 0; i < 3; ++i) {
        const float bx = cx + (i - 1) * kBtnDX;
        if (m_btnA[i].value > 0.01f) {
            m_res.solid->SetColor(White(0.13f * m_btnA[i].value * a));
            ctx->FillEllipse({{bx, by}, kBtnR, kBtnR}, m_res.solid.Get());
        }
        DrawGlyph(ctx, glyphs[i], i == 1 ? m_fmtIconBig.Get() : m_fmtIcon.Get(),
                  {bx - kBtnR, by - kBtnR, bx + kBtnR, by + kBtnR}, White((enabled[i] ? 0.95f : 0.3f) * a));
    }
}

void Island::DrawOsd(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float cy = (rc.top + rc.bottom) / 2;
    const float level = std::clamp(m_osdLevel.value, 0.f, 1.f);
    wchar_t pct[16];
    swprintf_s(pct, L"%d%%", static_cast<int>(std::lround(m_osdValue * 100.f)));

    if (m_osdKind == OsdKind::Volume || m_osdKind == OsdKind::Brightness) {
        // vector icons that follow the live level: waves appear one by one, the sun's rays grow
        const float icx = rc.left + 28, icy = (rc.top + rc.bottom) / 2;
        if (m_osdKind == OsdKind::Volume)
            Icons::Speaker(ctx, m_res.solid.Get(), icx, icy, level, m_osdMuted, White(a));
        else
            Icons::Sun(ctx, m_res.solid.Get(), icx, icy, level, White(a));

        const float x0 = rc.left + 52, x1 = rc.right - 62;
        m_res.solid->SetColor(White(0.16f * a));
        ctx->FillRoundedRectangle(Theme::Round({{x0, cy - 3, x1, cy + 3}, 3, 3}), m_res.solid.Get());
        m_res.solid->SetColor(White((m_osdMuted ? 0.35f : 1.f) * a));
        if (level > 0.001f)
            ctx->FillRoundedRectangle(Theme::Round({{x0, cy - 3, x0 + std::max((x1 - x0) * level, 6.f), cy + 3}, 3, 3}),
                                      m_res.solid.Get());
        m_res.solid->SetColor(White(0.9f * a));
        L10n::DrawText(ctx, pct, static_cast<UINT32>(wcslen(pct)), m_fmtPercent.Get(), {x1, rc.top, rc.right - 18, rc.bottom},
                      m_res.solid.Get());
        return;
    }

    // battery: outline, animated fill, nub
    const float* color = m_osdKind == OsdKind::LowBattery ? kRed : m_settings.accent;
    const float bx = rc.left + 18;
    m_res.solid->SetColor(White(0.85f * a));
    ctx->DrawRoundedRectangle(Theme::Round({{bx, cy - 6.5f, bx + 26, cy + 6.5f}, 3.5f, 3.5f}), m_res.solid.Get(), 1.2f);
    ctx->FillRoundedRectangle(Theme::Round({{bx + 27, cy - 2.5f, bx + 29, cy + 2.5f}, 1, 1}), m_res.solid.Get());
    m_res.solid->SetColor(Rgb(color, a));
    if (level > 0.001f)
        ctx->FillRoundedRectangle(Theme::Round({{bx + 2.2f, cy - 4.3f, bx + 2.2f + 21.6f * level, cy + 4.3f}, 2, 2}),
                                  m_res.solid.Get());

    const wchar_t* label = m_osdKind == OsdKind::Charging     ? L"Charging"
                           : m_osdKind == OsdKind::LowBattery ? L"Low battery"
                                                              : L"Fully charged";
    m_res.solid->SetColor(White(a));
    L10n::DrawText(ctx, label, static_cast<UINT32>(wcslen(label)), m_fmtOsdLabel.Get(), {bx + 42, rc.top, rc.right, rc.bottom},
                  m_res.solid.Get());
    m_res.solid->SetColor(Rgb(color, a));
    L10n::DrawText(ctx, pct, static_cast<UINT32>(wcslen(pct)), m_fmtPercent.Get(), {rc.left, rc.top, rc.right - 18, rc.bottom},
                  m_res.solid.Get());
}


