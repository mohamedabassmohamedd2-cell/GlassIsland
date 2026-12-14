#include "SettingsWindow.h"
#include "L10n.h"
#include "Gpu.h"
#include "Log.h"
#include "Theme.h"
#include <algorithm>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
constexpr float kW = 920.f;
#define kBlue Theme::Accent()
D2D1_COLOR_F Ink(float a) { return Theme::Ink(a); }
D2D1_COLOR_F WithA(D2D1_COLOR_F c, float a) { return {c.r, c.g, c.b, c.a * a}; }
}
// ---------------------------------------------------------------- setup wizard (v1.0 Phase 6)

namespace {
// one screen, three profiles (about 30 seconds): everything stays changeable in Settings
constexpr int kCards = 3;
constexpr float kCardW = 264.f, kCardH = 290.f, kCardGap = 20.f, kCardTop = 170.f;
constexpr float kCardX0 = (kW - kCards * kCardW - (kCards - 1) * kCardGap) / 2;
struct Profile { const wchar_t *name, *desc; int pictoStep, pictoCard; };
const Profile kProfiles[kCards] = {
    {L"Minimalist", L"The island and the Start search only. Windows' own taskbar stays exactly as it is.", 0, 1},
    {L"Full workspace", L"Top bar, dock, island and Start search: GlassIsland takes over the taskbar.", 1, 1},
    {L"Performance", L"Square corners, crisp edges, no blur and no desktop capture. The lightest on your PC.", 2, 0},
};
constexpr float kWizBtnTop = 556.f, kWizBtnH = 38.f, kWizBtnW = 130.f;
struct WizText { const wchar_t *title, *sub, *a, *aDesc, *b, *bDesc; };
D2D1_RECT_F CardRect(int i) {
    const float x = kCardX0 + i * (kCardW + kCardGap);
    return {x, kCardTop, x + kCardW, kCardTop + kCardH};
}
bool In(const D2D1_RECT_F& r, float x, float y) { return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom; }
const D2D1_RECT_F kWizBack{kCardX0, kWizBtnTop, kCardX0 + kWizBtnW, kWizBtnTop + kWizBtnH};
const D2D1_RECT_F kWizNext{kW - kCardX0 - kWizBtnW, kWizBtnTop, kW - kCardX0, kWizBtnTop + kWizBtnH};
}  // namespace

void SettingsWindow::OpenWizard(HINSTANCE instance, Settings* settings, Gpu* gpu) {
    // start from what's set now, so running it again changes only what you change
    // start from the profile closest to what's set now
    m_wizChoice[0] = settings->replaceTaskbar || settings->dockEnabled ? 1 : (settings->hairlines && !settings->nativeGlass) ? 2 : 0;
    m_wizStep = 0;
    m_wizSel.Configure(420.f, 32.f, 0.002f);
    m_wizSel.SetImmediate(static_cast<float>(m_wizChoice[0]));
    Open(instance, settings, gpu);
    if (m_hwnd) SetWindowTextW(m_hwnd, L10n::Tr(L"Welcome to GlassIsland"));
}

SettingsWindow::Hit SettingsWindow::WizardHit(float x, float y) const {
    for (int i = 0; i < kCards; ++i)
        if (In(CardRect(i), x, y)) return {HitKind::WizCard, i};
    if (In(kWizNext, x, y)) return {HitKind::WizNext, 0};
    if (In(kWizBack, x, y)) return {m_wizStep == 0 ? HitKind::WizSkip : HitKind::WizBack, 0};
    return {};
}

void SettingsWindow::WizardNext(bool finish) {
    (void)finish;  // a single screen: Next and Skip both finish (Skip keeps the current settings)
    const wchar_t* ini = m_settings->path.c_str();
    const int p = std::clamp(m_wizChoice[0], 0, kCards - 1);
    if (!m_wizSkipped) {
        const bool full = p == 1, perf = p == 2;
        IniWrite(L"Dock", L"Enabled", full ? L"1" : L"0", ini);
        IniWrite(L"Shell", L"ReplaceTaskbar", full ? L"1" : L"0", ini);
        if (full) IniWrite(L"TopBar", L"Style", L"1", ini);  // replacing the taskbar: a full menu bar
        IniWrite(L"Glass", L"Native", perf ? L"0" : L"1", ini);  // Performance: no blur at all
        IniWrite(L"Glass", L"Liquid", L"0", ini);                // no desktop capture in any profile
        // only Performance changes the look; leaving it puts back the default look
        if (perf || (m_settings->hairlines && !m_settings->nativeGlass)) {
            IniWrite(L"Appearance", L"Corners", perf ? L"0" : L"2", ini);
            IniWrite(L"Appearance", L"Hairlines", perf ? L"1" : L"0", ini);
            IniWrite(L"Island", L"Effects", perf ? L"0" : L"1", ini);
        }
        Log(L"Setup: %s profile", kProfiles[p].name);
    }
    m_wizSkipped = false;
    IniWrite(L"General", L"SetupDone", L"1", ini);
    m_wizStep = -1;
    Reloaded();
    DestroyWindow(m_hwnd);
}

void SettingsWindow::DrawWizard(float a) {
    const int st = 0;
    const WizText t{L"Pick a starting point", L"It takes a moment, and you can change anything later in Settings.", L"", L"", L"", L""};
    const float slide = (1.f - a) * 18.f;
    Text(L"Welcome to GlassIsland", m_fSeg.Get(), {0, 58.f, kW, 80.f}, Ink(0.55f * a));
    {
        // centred title / subtitle: the shared formats are leading-aligned, so measure-free centring via m_fSeg-like formats
        const DWRITE_TEXT_ALIGNMENT old = m_fTitle->GetTextAlignment();
        m_fTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(t.title, m_fTitle.Get(), {0, 84.f + slide, kW, 124.f + slide}, Ink(0.97f * a));
        m_fTitle->SetTextAlignment(old);
    }
    Text(t.sub, m_fSeg.Get(), {0, 128.f + slide, kW, 150.f + slide}, Ink(0.6f * a));

    // the selection ring glides between the two cards
    const float sx = kCardX0 + std::clamp(m_wizSel.value, -0.1f, 1.1f) * (kCardW + kCardGap);
    for (int i = 0; i < kCards; ++i) {
        D2D1_RECT_F c = CardRect(i);
        c.top += slide;
        c.bottom += slide;
        const bool hot = m_hover.kind == HitKind::WizCard && m_hover.index == i;
        const bool sel = m_wizChoice[st] == i;
        Fill(c, 16.f, Ink(((sel ? 0.09f : hot ? 0.075f : 0.055f)) * a));
        Stroke(c, 16.f, Ink(0.07f * a), 0.8f);
        DrawPicto(kProfiles[i].pictoStep, kProfiles[i].pictoCard, {c.left + 20.f, c.top + 20.f, c.right - 20.f, c.top + 150.f}, a);
        Text(kProfiles[i].name, m_fApp.Get(), {c.left + 20.f, c.top + 162.f, c.right - 20.f, c.top + 188.f}, Ink(0.96f * a));
        Text(kProfiles[i].desc, m_fWrap.Get(), {c.left + 22.f, c.top + 194.f, c.right - 22.f, c.bottom - 10.f}, Ink(0.62f * a));
        if (sel) Glyph(0xE73E, {c.right - 40.f, c.top + 12.f, c.right - 12.f, c.top + 40.f}, WithA(kBlue, a));
    }
    {
        const D2D1_RECT_F ring{sx - 3.f, kCardTop - 3.f + slide, sx + kCardW + 3.f, kCardTop + kCardH + 3.f + slide};
        Stroke(ring, 18.f, WithA(kBlue, a), 2.2f);
    }

    // Back (or Skip on the first step) and Next / Finish
    const bool hBack = m_hover.kind == HitKind::WizBack || m_hover.kind == HitKind::WizSkip;
    const bool hNext = m_hover.kind == HitKind::WizNext;
    Fill(kWizBack, 9.f, Ink((hBack ? 0.1f : 0.06f) * a));
    Stroke(kWizBack, 9.f, Ink(0.08f * a), 0.8f);
    Text(L"Skip setup", m_fSeg.Get(), kWizBack, Ink(0.9f * a));
    D2D1_COLOR_F blue = kBlue;
    if (hNext) blue = {std::min(1.f, blue.r * 1.12f), std::min(1.f, blue.g * 1.12f), std::min(1.f, blue.b * 1.12f), 1.f};
    Fill(kWizNext, 9.f, WithA(blue, a));
    Text(L"Start", m_fSeg.Get(), kWizNext, D2D1::ColorF(1.f, 1.f, 1.f, a));
    (void)st;
}

// small pictures of each choice: a screen with the notch, the dock, the bar or the glass
void SettingsWindow::DrawPicto(int step, int card, const D2D1_RECT_F& r, float a) {
    const float w = r.right - r.left, h = r.bottom - r.top, cx = (r.left + r.right) / 2;
    // wallpaper: a soft sky with two coloured hills, clipped to the little screen
    ComPtr<ID2D1RoundedRectangleGeometry> clip;
    m_gpu->D2DFactory()->CreateRoundedRectangleGeometry(Theme::Round({r, 10.f, 10.f}), &clip);
    if (!clip) return;
    m_ctx->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), clip.Get(), D2D1_ANTIALIAS_MODE_PER_PRIMITIVE), nullptr);
    Fill(r, 10.f, D2D1::ColorF(0.18f, 0.22f, 0.42f, a));
    m_brush->SetColor(D2D1::ColorF(0.42f, 0.3f, 0.62f, 0.9f * a));
    m_ctx->FillEllipse({{r.left + w * 0.3f, r.bottom + h * 0.15f}, w * 0.45f, h * 0.55f}, m_brush.Get());
    m_brush->SetColor(D2D1::ColorF(0.95f, 0.55f, 0.4f, 0.85f * a));
    m_ctx->FillEllipse({{r.left + w * 0.78f, r.bottom + h * 0.25f}, w * 0.4f, h * 0.5f}, m_brush.Get());
    const D2D1_COLOR_F black = D2D1::ColorF(0.02f, 0.02f, 0.03f, a);
    auto notch = [&] { Fill({cx - w * 0.14f, r.top - 1.f, cx + w * 0.14f, r.top + 13.f}, 6.f, black); };
    auto dock = [&] {
        const D2D1_RECT_F d{cx - w * 0.27f, r.bottom - 26.f, cx + w * 0.27f, r.bottom - 8.f};
        Fill(d, 7.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.28f * a));
        const D2D1_COLOR_F tiles[5] = {{0.2f, 0.6f, 1.f, a}, {0.3f, 0.85f, 0.4f, a}, {1.f, 0.75f, 0.2f, a},
                                       {0.95f, 0.35f, 0.4f, a}, {0.7f, 0.5f, 1.f, a}};
        for (int i = 0; i < 5; ++i) {
            const float x = d.left + 8.f + i * ((d.right - d.left - 16.f) / 5.f);
            Fill({x + 2.f, d.top + 3.f, x + 14.f, d.bottom - 3.f}, 3.f, tiles[i]);
        }
    };
    auto taskbar = [&] {
        Fill({r.left, r.bottom - 16.f, r.right, r.bottom}, 0.f, D2D1::ColorF(0.12f, 0.12f, 0.14f, 0.92f * a));
        for (int i = -2; i <= 2; ++i) Fill({cx + i * 14.f - 5.f, r.bottom - 12.f, cx + i * 14.f + 5.f, r.bottom - 4.f}, 2.f, Ink(0.55f * a));
    };
    auto topbar = [&] {
        Fill({r.left, r.top, r.right, r.top + 13.f}, 0.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.22f * a));
        for (int i = 0; i < 3; ++i) Fill({r.left + 10.f + i * 18.f, r.top + 4.f, r.left + 22.f + i * 18.f, r.top + 9.f}, 2.f, Ink(0.6f * a));
        for (int i = 0; i < 3; ++i) Fill({r.right - 24.f - i * 14.f, r.top + 4.f, r.right - 14.f - i * 14.f, r.top + 9.f}, 2.f, Ink(0.6f * a));
    };
    switch (step) {
    case 0:
        notch();
        if (card == 0) dock();
        else taskbar();
        break;
    case 1:
        if (card == 0) {
            taskbar();
            notch();
        } else {
            topbar();
            notch();
            if (m_wizChoice[0] == 0) dock();
        }
        break;
    default: {
        notch();
        const D2D1_RECT_F p{r.left + w * 0.2f, r.top + h * 0.28f, r.right - w * 0.2f, r.bottom - h * 0.18f};
        if (card == 0) {  // frosted: an even milky pane
            Fill(p, 12.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.26f * a));
            Stroke(p, 12.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.35f * a), 1.f);
        } else {          // liquid: clearer pane with bright, bent rims
            Fill(p, 12.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.1f * a));
            Stroke(p, 12.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.85f * a), 2.f);
            Stroke({p.left + 3.f, p.top + 3.f, p.right - 3.f, p.bottom - 3.f}, 10.f, D2D1::ColorF(0.6f, 0.85f, 1.f, 0.45f * a), 1.5f);
            Fill({p.left + 10.f, p.top + 6.f, p.left + (p.right - p.left) * 0.45f, p.top + 9.f}, 1.5f,
                 D2D1::ColorF(1.f, 1.f, 1.f, 0.8f * a));
        }
        Fill({p.left + 14.f, p.top + 18.f, p.left + 60.f, p.top + 24.f}, 3.f, D2D1::ColorF(1.f, 1.f, 1.f, 0.75f * a));
        Fill({p.left + 14.f, p.top + 30.f, p.right - 30.f, p.top + 35.f}, 2.5f, D2D1::ColorF(1.f, 1.f, 1.f, 0.45f * a));
        break;
    }
    }
    m_ctx->PopLayer();
    Stroke(r, 10.f, Ink(0.12f * a), 0.8f);
}

