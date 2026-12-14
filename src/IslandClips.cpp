#include "Island.h"
#include "L10n.h"
#include "Theme.h"
#include <algorithm>
#include <cwctype>

namespace {
constexpr int kClipCards = 4;
constexpr wchar_t kGlyphClear = 0xE74D, kGlyphFile = 0xE8A5;
D2D1_COLOR_F White(float a) { return D2D1::ColorF(1.f, 1.f, 1.f, a); }
D2D1_COLOR_F Rgb(const float c[3], float a) { return D2D1::ColorF(c[0], c[1], c[2], a); }
}
void Island::SetClips(const std::vector<IslandClip>& clips, bool added) {
    m_clips.clear();
    for (const auto& c : clips) m_clips.push_back({c, nullptr, 0xFFFFFFFF});
    RebuildClipView();
    if (added) Impulse(0.2f);  // a small nod: "got it"
    UpdateTargets();
}

void Island::RebuildClipView() {
    m_clipView.clear();
    const std::wstring q = m_clipQuery;
    for (int i = 0; i < static_cast<int>(m_clips.size()); ++i) {
        const std::wstring& t = m_clips[i].clip.text;
        if (q.empty() || std::search(t.begin(), t.end(), q.begin(), q.end(), [](wchar_t a, wchar_t b) {
                             return towlower(a) == towlower(b);
                         }) != t.end())
            m_clipView.push_back(i);
    }
    m_clipFirst = std::clamp(m_clipFirst, 0, std::max(0, static_cast<int>(m_clipView.size()) - kClipCards));
}

void Island::EndClipSearch() {
    if (!m_clipSearch && m_clipQuery.empty()) return;
    m_clipSearch = false;
    m_clipQuery.clear();
    RebuildClipView();
    Kick();
}

int Island::HitShelfPill(float x, float y) const {
    if (m_view != kShelf || m_shelf.empty()) return -1;
    for (const auto& [id, r] : m_shelfPills)
        if (x >= r.left && x <= r.right && y >= r.top && y <= r.bottom) return id;
    return -1;
}

int Island::HitClipPin(float x, float y) const {
    const int idx = HitClip(x, y);
    if (idx < 0) return -1;
    const D2D1_RECT_F rc = PillRect(kClips);
    const float L = rc.left + 22, R = rc.right - 22, gap = 8.f;
    const float cw = (R - L - gap * (kClipCards - 1)) / kClipCards;
    const int i = static_cast<int>((x - L) / (cw + gap));
    const float right = L + i * (cw + gap) + cw;
    return x > right - 24 && y < rc.top + 40 + 22 ? idx : -1;  // the pin in the card's top-right corner
}

int Island::HitClip(float x, float y) const {
    if (m_view != kClips || m_clipView.empty()) return -1;
    const D2D1_RECT_F rc = PillRect(kClips);
    const float L = rc.left + 22, R = rc.right - 22, gap = 8.f;
    const float cw = (R - L - gap * (kClipCards - 1)) / kClipCards;
    if (y < rc.top + 40 || y > rc.top + 108 || x < L || x > R) return -1;
    const int i = static_cast<int>((x - L) / (cw + gap));
    if (x > L + i * (cw + gap) + cw) return -1;  // in the gap
    const int v = m_clipFirst + i;
    return i < kClipCards && v < static_cast<int>(m_clipView.size()) ? m_clipView[v] : -1;
}

void Island::DrawClips(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    const float L = rc.left + 22, R = rc.right - 22, T = rc.top + (1.f - a) * 8.f;
    const bool copied = m_copiedAt && GetTickCount() - m_copiedAt < 1500;
    wchar_t title[96];
    if (copied)
        swprintf_s(title, L"Copied");
    else if (m_clipSearch || !m_clipQuery.empty())
        swprintf_s(title, L"\U0001F50D  %s%s   ·  %zu", m_clipQuery.c_str(),
                   m_clipSearch && (GetTickCount() / 530) % 2 ? L"|" : L"", m_clipView.size());
    else if (static_cast<int>(m_clipView.size()) > kClipCards)
        swprintf_s(title, L10n::Tr(L"Clipboard  ·  %zu  ·  scroll for more"), m_clipView.size());
    else
        swprintf_s(title, L10n::Tr(L"Clipboard  ·  %zu"), m_clipView.size());
    m_res.solid->SetColor(copied ? Rgb(m_settings.accent, a) : White((m_clipSearch ? 0.95f : 0.6f) * a));
    L10n::DrawText(ctx, title, static_cast<UINT32>(wcslen(title)), m_fmtSmall.Get(), {L, T + 14, R - 80, T + 34},
                  m_res.solid.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT | D2D1_DRAW_TEXT_OPTIONS_CLIP);
    if (m_clipSearch) {  // the caret blinks
        KillTimer(m_hwnd, kTimerClipCaret);
        SetTimer(m_hwnd, kTimerClipCaret, 530, nullptr);
    }
    if (!m_clips.empty()) DrawShelfButton(ctx, 0xE721, rc.right - 64, rc.top + 24, a);  // search
    if (m_clips.empty()) {
        const D2D1_ROUNDED_RECT zone{{L, T + 42, R, T + 108}, 16, 16};
        m_res.solid->SetColor(White(0.25f * a));
        ctx->DrawRoundedRectangle(Theme::Round(zone), m_res.solid.Get(), 1.5f, m_res.dash.Get());
        const wchar_t hint[] = L"Things you copy will show up here";
        m_res.solid->SetColor(White(0.7f * a));
        L10n::DrawText(ctx, hint, ARRAYSIZE(hint) - 1, m_fmtShelfName.Get(), {L, T + 66, R, T + 84}, m_res.solid.Get());
        return;
    }
    DrawShelfButton(ctx, kGlyphClear, rc.right - 34, rc.top + 24, a);

    const float gap = 8.f, cw = (R - L - gap * (kClipCards - 1)) / kClipCards;
    const auto props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
                                               D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    if (m_clipView.empty()) {
        const wchar_t none[] = L"No matches";
        m_res.solid->SetColor(White(0.55f * a));
        L10n::DrawText(ctx, none, ARRAYSIZE(none) - 1, m_fmtShelfName.Get(), {L, T + 66, R, T + 84}, m_res.solid.Get());
    }
    for (int i = 0; i < kClipCards; ++i) {
        const int v = m_clipFirst + i;
        if (v >= static_cast<int>(m_clipView.size())) break;
        const int idx = m_clipView[v];
        ClipSlot& slot = m_clips[idx];
        const IslandClip& c = slot.clip;
        const float x = L + i * (cw + gap);
        const float lift = m_pressClip == idx ? 1.f : 0.f;
        const D2D1_RECT_F card{x, T + 40 + lift, x + cw, T + 106 + lift};
        const bool hover = m_hoverClip == idx;
        m_res.solid->SetColor(White((hover ? 0.16f : 0.09f) * a));
        ctx->FillRoundedRectangle(Theme::Round({card, 12, 12}), m_res.solid.Get());
        if (c.pinned || hover) {  // pin: always on pinned cards, on hover for the rest
            const D2D1_RECT_F pin{card.right - 22, card.top + 2, card.right - 2, card.top + 22};
            DrawGlyph(ctx, c.pinned ? 0xE840 : 0xE718, m_fmtIconSmall.Get(), pin,
                      c.pinned ? Rgb(m_settings.accent, a) : White(0.6f * a));
        }
        if (idx == 0 && !c.pinned) {  // the newest: what's on the clipboard right now
            m_res.solid->SetColor(Rgb(m_settings.accent, 0.9f * a));
            ctx->DrawRoundedRectangle(Theme::Round({card, 12, 12}), m_res.solid.Get(), 1.2f);
        }
        const D2D1_RECT_F in{card.left + 8, card.top + 7, card.right - 7, card.bottom - 6};
        switch (c.kind) {
        case IslandClip::Text:
            m_res.solid->SetColor(White(0.88f * a));
            L10n::DrawText(ctx, c.text.c_str(), static_cast<UINT32>(c.text.size()), m_fmtClip.Get(), in, m_res.solid.Get(),
                          D2D1_DRAW_TEXT_OPTIONS_CLIP);
            break;
        case IslandClip::Image: {
            if (!slot.bmp || slot.gen != m_renderer.Generation()) {
                slot.bmp.Reset();
                if (!c.thumb.empty()) ctx->CreateBitmap({c.w, c.h}, c.thumb.data(), c.w * 4, props, &slot.bmp);
                slot.gen = m_renderer.Generation();
            }
            if (slot.bmp) {
                const D2D1_RECT_F box{card.left + 5, card.top + 5, card.right - 5, card.bottom - 19};
                const float bw = box.right - box.left, bh = box.bottom - box.top;
                const float sc = std::min(bw / std::max(1.f, static_cast<float>(c.w)), bh / std::max(1.f, static_cast<float>(c.h)));
                const float w = c.w * sc, h = c.h * sc, cx = (box.left + box.right) / 2, cy = (box.top + box.bottom) / 2;
                L10n::DrawBitmap(ctx, slot.bmp.Get(), {cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2}, a,
                                D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
            }
            m_res.solid->SetColor(White(0.55f * a));
            L10n::DrawText(ctx, c.text.c_str(), static_cast<UINT32>(c.text.size()), m_fmtShelfName.Get(),
                          {card.left + 4, card.bottom - 18, card.right - 4, card.bottom - 3}, m_res.solid.Get());
            break;
        }
        case IslandClip::Files:
            DrawGlyph(ctx, kGlyphFile, m_fmtIconBig.Get(), {card.left, card.top + 6, card.right, card.top + 38},
                      White(0.85f * a));
            m_res.solid->SetColor(White(0.8f * a));
            L10n::DrawText(ctx, c.text.c_str(), static_cast<UINT32>(c.text.size()), m_fmtShelfName.Get(),
                          {card.left + 5, card.top + 42, card.right - 5, card.bottom - 6}, m_res.solid.Get());
            break;
        }
    }
    if (copied) Kick();  // the "Copied" title times out on its own
}


