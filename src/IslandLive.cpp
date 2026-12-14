#include "Island.h"
#include "L10n.h"
#include "Theme.h"
#include <algorithm>
#include <cmath>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;
namespace {
D2D1_COLOR_F White(float a) { return D2D1::ColorF(1.f, 1.f, 1.f, a); }
}  // namespace
// ------------------------------------------------------------------ live activities

void Island::DrawRing(ID2D1DeviceContext* ctx, float cx, float cy, float r, float progress, UINT tick, D2D1_COLOR_F c, float a) {
    m_res.solid->SetColor(D2D1::ColorF(c.r, c.g, c.b, 0.25f * a));
    ctx->DrawEllipse({{cx, cy}, r, r}, m_res.solid.Get(), 2.2f);
    // determinate: fill clockwise from the top; indeterminate: a quarter arc that steps round
    // once per update (no per-frame animation: nothing is drawn between updates)
    const bool ind = progress < 0.f;
    const float start = ind ? (tick % 8) * 0.7853982f : 0.f;
    const float sweep = ind ? 1.5707963f : std::clamp(progress, 0.f, 1.f) * 6.2831853f;
    if (sweep < 0.01f) return;
    if (sweep > 6.28f) {
        m_res.solid->SetColor(D2D1::ColorF(c.r, c.g, c.b, a));
        ctx->DrawEllipse({{cx, cy}, r, r}, m_res.solid.Get(), 2.2f);
        return;
    }
    ComPtr<ID2D1Factory> f;
    ctx->GetFactory(&f);
    ComPtr<ID2D1PathGeometry> g;
    ComPtr<ID2D1GeometrySink> sk;
    if (FAILED(f->CreatePathGeometry(&g)) || FAILED(g->Open(&sk))) return;
    const float end = start + sweep;
    sk->BeginFigure({cx + r * std::sin(start), cy - r * std::cos(start)}, D2D1_FIGURE_BEGIN_HOLLOW);
    sk->AddArc({{cx + r * std::sin(end), cy - r * std::cos(end)}, {r, r}, 0.f, D2D1_SWEEP_DIRECTION_CLOCKWISE,
                sweep > 3.14159265f ? D2D1_ARC_SIZE_LARGE : D2D1_ARC_SIZE_SMALL});
    sk->EndFigure(D2D1_FIGURE_END_OPEN);
    sk->Close();
    m_res.solid->SetColor(D2D1::ColorF(c.r, c.g, c.b, a));
    ctx->DrawGeometry(g.Get(), m_res.solid.Get(), 2.2f);
}

void Island::DrawIdleLive(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a) {
    if (m_lives.empty()) return;
    const IslandActivity& l = LiveShown();
    const float cy = (rc.top + rc.bottom) / 2, h = rc.bottom - rc.top;
    const float r = std::clamp(h * 0.3f, 5.f, 8.f), cx = rc.left + 10.f + r;
    // its own colour if it has one, else the accent (red stays for warnings)
    const D2D1_COLOR_F col = l.hasAccent
                                 ? D2D1::ColorF(((l.accent >> 16) & 0xFF) / 255.f, ((l.accent >> 8) & 0xFF) / 255.f, (l.accent & 0xFF) / 255.f)
                                 : D2D1::ColorF(Theme::g_accent[0], Theme::g_accent[1], Theme::g_accent[2]);
    DrawRing(ctx, cx, cy, r, l.progress, l.tick, col, a);
    std::wstring txt = l.compact;
    if (txt.empty() && l.progress >= 0.f) txt = std::to_wstring(static_cast<int>(l.progress * 100.f + 0.5f)) + L"%";
    float textR = rc.right - 14.f;
    if (m_lives.size() > 1) {  // one dot per activity; the shown one is bright. Scroll to step through them.
        const int n = static_cast<int>(std::min<size_t>(m_lives.size(), 5));
        const int shown = m_liveSel < 0 || m_liveSel >= static_cast<int>(m_lives.size()) ? static_cast<int>(m_lives.size()) - 1 : m_liveSel;
        const float dx = 7.f, x0 = rc.right - 12.f - (n - 1) * dx;
        for (int i = 0; i < n; ++i) {
            const bool on = i == std::min(shown, n - 1);
            m_res.solid->SetColor(on ? D2D1::ColorF(col.r, col.g, col.b, a) : White(0.3f * a));
            ctx->FillEllipse({{x0 + i * dx, cy}, on ? 2.4f : 1.8f, on ? 2.4f : 1.8f}, m_res.solid.Get());
        }
        textR = x0 - 10.f;
    }
    m_res.solid->SetColor(D2D1::ColorF(col.r, col.g, col.b, a));
    L10n::DrawText(ctx, txt.c_str(), static_cast<UINT32>(txt.size()), m_fmtLabelR.Get(), {rc.left + 30.f, rc.top, textR, rc.bottom},
                  m_res.solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

bool Island::HasLive(const std::wstring& id) const {
    return std::any_of(m_lives.begin(), m_lives.end(), [&](const LiveItem& l) { return l.act.id == id; });
}

void Island::UpdateLive(IslandActivity act, bool announce) {
    act.kind = IslandActivity::Live;
    auto it = std::find_if(m_lives.begin(), m_lives.end(), [&](const LiveItem& l) { return l.act.id == act.id; });
    const bool known = it != m_lives.end() || (m_activityActive && m_activity.id == act.id);
    if (it != m_lives.end()) {
        act.tick = it->act.tick + 1;
        if (act.icon.empty() && !it->act.icon.empty()) {  // updates needn't resend the icon
            act.icon = it->act.icon;
            act.iconW = it->act.iconW;
            act.iconH = it->act.iconH;
        }
        m_lives.erase(it);
    }
    const bool ongoing = act.progress == IslandActivity::kIndeterminate || (act.progress >= 0.f && act.progress < 1.f);
    if (ongoing) {
        m_lives.push_back({act, GetTickCount64()});
        SetTimer(m_hwnd, kTimerLiveGc, 30000, nullptr);
    }
    if (announce || !known) {
        ShowActivity(act);
    } else if (m_activityActive && m_activity.id == act.id) {
        const bool iconChanged = act.icon.size() != m_activity.icon.size();
        m_activity = act;  // same card: update in place, no new bounce
        if (iconChanged) m_activityBmp.Reset();
    }
    UpdateTargets();
    Kick();
    if (onLivesChanged) onLivesChanged();
}

std::map<std::wstring, std::pair<float, UINT>> Island::LiveProgress() const {
    std::map<std::wstring, std::pair<float, UINT>> out;
    for (const auto& l : m_lives) {
        const std::wstring key = l.act.id.rfind(L"dl:", 0) == 0 ? std::wstring(L"::downloads") : l.act.target;
        if (key.empty()) continue;
        auto [it, fresh] = out.try_emplace(key, l.act.progress, l.act.tick);
        if (!fresh) {  // several at once: indeterminate wins, else the least done
            auto& v = it->second;
            if (l.act.progress == IslandActivity::kIndeterminate || v.first == IslandActivity::kIndeterminate)
                v = {IslandActivity::kIndeterminate, v.second + l.act.tick};
            else v.first = std::min(v.first, l.act.progress);
        }
    }
    return out;
}

void Island::DismissLive(const std::wstring& id) {
    const auto n = m_lives.size();
    m_lives.erase(std::remove_if(m_lives.begin(), m_lives.end(), [&](const LiveItem& l) { return l.act.id == id; }), m_lives.end());
    if (m_activityActive && m_activity.id == id) {
        m_activityActive = false;
        KillTimer(m_hwnd, kTimerActivity);
    }
    if (m_lives.empty()) KillTimer(m_hwnd, kTimerLiveGc);
    if (n != m_lives.size() || !m_activityActive) {
        UpdateTargets();
        Kick();
    }
    if (n != m_lives.size() && onLivesChanged) onLivesChanged();
}

void Island::ExpireLives() {
    // A script that died never says "done": drop activities not updated for 10 minutes.
    const ULONGLONG now = GetTickCount64();
    const auto n = m_lives.size();
    m_lives.erase(std::remove_if(m_lives.begin(), m_lives.end(), [&](const LiveItem& l) { return now - l.updated > 600000; }),
                  m_lives.end());
    if (m_lives.empty()) KillTimer(m_hwnd, kTimerLiveGc);
    if (n != m_lives.size()) {
        UpdateTargets();
        Kick();
        if (onLivesChanged) onLivesChanged();
    }
}


