// Launcher: classic panel drawing (icons, home grid, results, preview, footer).
#include "GlassMenu.h"
#include "Launcher.h"
#include "LauncherCalc.h"
#include "LauncherSearch.h"
#include "L10n.h"
#include "Convert.h"
#include "Theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <powrprof.h>
#define SECURITY_WIN32
#include <security.h>
#include <secext.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <cwctype>
#include "Log.h"
#include <tlhelp32.h>
#include <mutex>
#include <thread>
#include <atomic>
#include "LauncherInternal.h"

using namespace LauncherDetail;

ID2D1Bitmap1* Launcher::IconFor(const std::wstring& key) {
    if (key.empty()) return nullptr;
    auto it = m_icons.find(key);
    if (it == m_icons.end()) {
        m_icons[key].requested = true;
        m_wantIcons.push_back(key);
        return nullptr;
    }
    Icon& ic = it->second;
    if (!ic.bmp && !ic.px.empty() && m_ctx) {
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
        m_ctx->CreateBitmap(D2D1::SizeU(ic.w, ic.h), ic.px.data(), ic.w * 4, &props, &ic.bmp);
        std::vector<BYTE>().swap(ic.px);  // the GPU copy is enough
    }
    return ic.bmp.Get();
}

void Launcher::DrawIcon(const std::wstring& key, const D2D1_RECT_F& rc, float alpha) {
    if (ID2D1Bitmap1* bmp = IconFor(key)) {
        L10n::DrawBitmap(m_ctx, bmp, rc, alpha, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
    } else {
        m_solid->SetColor(White(0.07f * alpha));
        const float r = (rc.right - rc.left) * 0.22f;
        m_ctx->FillRoundedRectangle(Theme::Round({rc, r, r}), m_solid.Get());
    }
}

void Launcher::DrawText(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, float alpha) {
    if (s.empty() || !f) return;
    m_solid->SetColor(White(alpha));
    L10n::DrawText(m_ctx, s.c_str(), static_cast<UINT32>(s.size()), f, rc, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

// A result title with the letters the query matched in the accent colour ("vsc" -> Visual Studio Code).
void Launcher::DrawMatchedTitle(const std::wstring& title, const D2D1_RECT_F& rc, float alpha) {
    const auto ranges = LauncherSearch::MatchRanges(Lower(title), m_matchQ);
    ComPtr<IDWriteTextLayout> layout;
    ComPtr<ID2D1SolidColorBrush> accent;
    if (ranges.empty() || L10n::Rtl() ||
        FAILED(m_renderer.DWrite()->CreateTextLayout(title.c_str(), static_cast<UINT32>(title.size()), m_fmtTitle.Get(),
                                                      rc.right - rc.left, rc.bottom - rc.top, &layout)) ||
        FAILED(m_ctx->CreateSolidColorBrush(Theme::Accent(alpha), &accent))) {
        DrawText(title, m_fmtTitle.Get(), rc, alpha);
        return;
    }
    DWRITE_TRIMMING trim{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
    layout->SetTrimming(&trim, nullptr);
    for (const auto& [start, len] : ranges) {
        layout->SetDrawingEffect(accent.Get(), {start, len});
        layout->SetFontWeight(DWRITE_FONT_WEIGHT_BOLD, {start, len});
    }
    m_solid->SetColor(White(alpha));
    m_ctx->PushAxisAlignedClip(rc, D2D1_ANTIALIAS_MODE_ALIASED);
    L10n::DrawTextLayout(m_ctx, {rc.left, rc.top}, layout.Get(), m_solid.Get());
    m_ctx->PopAxisAlignedClip();
}

void Launcher::DrawGlyph(wchar_t g, IDWriteTextFormat* f, const D2D1_RECT_F& rc, float alpha) {
    m_solid->SetColor(White(alpha));
    L10n::DrawText(m_ctx, &g, 1, f, rc, m_solid.Get());
}

void Launcher::DrawHome(float x0, float al) {
    DrawText(L"Pinned", m_fmtHeader.Get(), {x0 + 36.f, kTop, x0 + 300.f, kTop + 24.f}, al * 0.75f);
    const D2D1_RECT_F all{x0 + kW - 36.f - 100.f, kTop - 2.f, x0 + kW - 36.f, kTop + 26.f};
    m_solid->SetColor(White(0.08f * al));
    m_ctx->FillRoundedRectangle(Theme::Round({all, 14.f, 14.f}), m_solid.Get());
    DrawText(L"All apps", m_fmtSub.Get(), {all.left + 14.f, all.top, all.right - 20.f, all.bottom}, al * 0.9f);
    DrawGlyph(kGlyphChevron, m_fmtGlyph.Get(), {all.right - 28.f, all.top, all.right - 6.f, all.bottom}, al * 0.6f);

    int shown = 0;
    for (const std::wstring& id : m_pins) {
        const AppEntry* a = FindApp(id);
        if (!a) continue;
        const int col = shown % kCols, row = shown / kCols;
        const D2D1_RECT_F cell{x0 + 24.f + col * kCellW, kListTop + row * kCellH, x0 + 24.f + (col + 1) * kCellW,
                               kListTop + (row + 1) * kCellH};
        const float cx = Cx(cell);
        DrawIcon(L"app:" + a->id, {cx - 22.f, cell.top + 8.f, cx + 22.f, cell.top + 52.f}, al);
        DrawText(a->name, m_fmtLabel.Get(), {cell.left + 6.f, cell.top + 56.f, cell.right - 6.f, cell.top + 76.f}, al * 0.92f);
        if (++shown >= kMaxPins) break;
    }
    if (!shown && !m_apps.empty())
        DrawText(L"Right-click any app in All apps to pin it here", m_fmtSub.Get(),
                 {x0 + 36.f, kListTop + 20.f, x0 + kW - 36.f, kListTop + 44.f}, al * 0.5f);

    const float ry = kListTop + 3 * kCellH + 8.f;
    DrawText(L"Recent", m_fmtHeader.Get(), {x0 + 36.f, ry, x0 + 300.f, ry + 24.f}, al * 0.75f);
    if (m_recent.empty())
        DrawText(L"Files you open will show up here", m_fmtSub.Get(), {x0 + 36.f, ry + 34.f, x0 + kW - 36.f, ry + 56.f},
                 al * 0.5f);
    for (int i = 0; i < static_cast<int>(m_recent.size()) && i < kMaxRecentShown; ++i) {
        const FileEntry& f = m_recent[i];
        const float colW = (kW - 48.f) / 2;
        const D2D1_RECT_F rc{x0 + 24.f + (i % 2) * colW, ry + 30.f + (i / 2) * kRowH, x0 + 24.f + (i % 2 + 1) * colW,
                             ry + 30.f + (i / 2 + 1) * kRowH};
        DrawIcon(f.path, {rc.left + 12.f, rc.top + 10.f, rc.left + 44.f, rc.top + 42.f}, al);
        DrawText(f.name, m_fmtTitle.Get(), {rc.left + 54.f, rc.top + 7.f, rc.right - 10.f, rc.top + 27.f}, al * 0.95f);
        DrawText(L"in " + LastComponent(f.folder), m_fmtSub.Get(), {rc.left + 54.f, rc.top + 27.f, rc.right - 10.f, rc.top + 45.f},
                 al * 0.55f);
    }
}

void Launcher::DrawAllApps(float x0, float al) {
    DrawText(L"All apps", m_fmtHeader.Get(), {x0 + 36.f, kTop, x0 + 300.f, kTop + 24.f}, al * 0.75f);
    const D2D1_RECT_F back{x0 + kW - 36.f - 84.f, kTop - 2.f, x0 + kW - 36.f, kTop + 26.f};
    m_solid->SetColor(White(0.08f * al));
    m_ctx->FillRoundedRectangle(Theme::Round({back, 14.f, 14.f}), m_solid.Get());
    DrawGlyph(kGlyphBack, m_fmtGlyph.Get(), {back.left + 6.f, back.top, back.left + 28.f, back.bottom}, al * 0.6f);
    DrawText(L"Back", m_fmtSub.Get(), {back.left + 30.f, back.top, back.right - 8.f, back.bottom}, al * 0.9f);

    const float top = kListTop - 4.f;
    m_ctx->PushAxisAlignedClip({x0, top, x0 + kW, kBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    for (const Row& r : m_rows) {
        const float y = top + r.y - m_scroll.value;
        if (y + r.h < top || y > kBottom) continue;
        if (r.letter) {
            const std::wstring l(1, r.letter);
            DrawText(l, m_fmtLetter.Get(), {x0 + 36.f, y, x0 + 200.f, y + r.h}, al * 0.55f);
            continue;
        }
        for (int k = 0; k < r.count; ++k) {
            const AppEntry& a = m_apps[r.first + k];
            const D2D1_RECT_F cell{x0 + 24.f + k * kCellW, y, x0 + 24.f + (k + 1) * kCellW, y + kCellH};
            const float cx = Cx(cell);
            DrawIcon(L"app:" + a.id, {cx - 22.f, cell.top + 8.f, cx + 22.f, cell.top + 52.f}, al);
            DrawText(a.name, m_fmtLabel.Get(), {cell.left + 6.f, cell.top + 56.f, cell.right - 6.f, cell.top + 76.f}, al * 0.92f);
        }
    }
    m_ctx->PopAxisAlignedClip();
    const float view = kBottom - top, maxScroll = std::max(0.f, m_rowsHeight - view);
    if (maxScroll > 0.f) {  // slim scroll indicator
        const float h = std::max(30.f, view * view / m_rowsHeight);
        const float y = top + (view - h) * std::clamp(m_scroll.value / maxScroll, 0.f, 1.f);
        m_solid->SetColor(White(0.22f * al));
        m_ctx->FillRoundedRectangle(Theme::Round({{x0 + kW - 12.f, y, x0 + kW - 8.f, y + h}, 2.f, 2.f}), m_solid.Get());
    }
}

void Launcher::DrawResults(float al, float width) {
    if (m_results.empty()) return;
    {  // the selected result: accent tint and outline, with a bar at its start
        const D2D1_RECT_F sel{24.f, m_selY.value, width - 12.f, m_selY.value + kRowH};
        m_solid->SetColor(Theme::Accent(0.30f * al));
        m_ctx->FillRoundedRectangle(Theme::Round({sel, 12.f, 12.f}), m_solid.Get());
        m_solid->SetColor(Theme::Accent(0.95f * al));
        m_ctx->DrawRoundedRectangle(Theme::Round({sel, 12.f, 12.f}), m_solid.Get(), 1.5f);
        m_ctx->FillRoundedRectangle(Theme::Round({{sel.left + 4.f, sel.top + 14.f, sel.left + 7.f, sel.bottom - 14.f}, 1.5f, 1.5f}),
                                    m_solid.Get());
    }
    const int count = static_cast<int>(m_results.size());
    const int first = Orbit() ? std::clamp(m_resultTop, 0, std::max(0, count - 1)) : 0;
    const int last = Orbit() ? std::min(count, first + kOrbitRows) : count;
    if (Orbit() && count > kOrbitRows) {  // where the list is: a thin thumb at the right edge
        const float track = kOrbitRows * kRowH, h = std::max(24.f, track * kOrbitRows / count);
        const float y = kTop + (track - h) * first / (count - kOrbitRows);
        m_solid->SetColor(White(0.22f * al));
        m_ctx->FillRoundedRectangle(Theme::Round({{width - 10.f, y, width - 7.f, y + h}, 1.5f, 1.5f}), m_solid.Get());
    }
    for (int i = first; i < last; ++i) {
        const Result& r = m_results[i];
        const float y = kTop + (i - first) * kRowH;
        const D2D1_RECT_F ic{38.f, y + 10.f, 70.f, y + 42.f};
        if (r.swatch >= 0) {  // a colour: the colour itself
            m_solid->SetColor(D2D1::ColorF((r.swatch >> 16) / 255.f, (r.swatch >> 8 & 255) / 255.f, (r.swatch & 255) / 255.f, al));
            m_ctx->FillRoundedRectangle(Theme::Round({ic, 9.f, 9.f}), m_solid.Get());
            m_solid->SetColor(White(0.25f * al));
            m_ctx->DrawRoundedRectangle(Theme::Round({ic, 9.f, 9.f}), m_solid.Get(), 1.f);
        } else if (r.glyph) {
            m_solid->SetColor(White(0.10f * al));
            m_ctx->FillRoundedRectangle(Theme::Round({ic, 9.f, 9.f}), m_solid.Get());
            DrawGlyph(r.glyph, m_fmtGlyph.Get(), ic, al * 0.9f);
        } else {
            DrawIcon(r.icon, ic, al);
        }
        if (r.kind == Kind::App || r.kind == Kind::Setting || r.kind == Kind::File || r.kind == Kind::Folder)
            DrawMatchedTitle(r.title, {84.f, y + 7.f, width - 24.f, y + 28.f}, al * 0.96f);
        else
            DrawText(r.title, m_fmtTitle.Get(), {84.f, y + 7.f, width - 24.f, y + 28.f}, al * 0.96f);
        DrawText(r.subtitle, m_fmtSub.Get(), {84.f, y + 27.f, width - 24.f, y + 45.f}, al * 0.55f);
    }
}

void Launcher::DrawLivePreview(float alpha, const D2D1_RECT_F& rc) {
    m_solid->SetColor(Theme::Card(0.92f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, 16.f, 16.f}), m_solid.Get());
    m_solid->SetColor(White(0.12f * alpha));
    m_ctx->DrawRoundedRectangle(Theme::Round({rc, 16.f, 16.f}), m_solid.Get(), 1.f);
    const float left = rc.left + 16.f, right = rc.right - 16.f;
    const std::wstring name = m_ql ? m_ql->name : m_qlPath.substr(m_qlPath.find_last_of(L"\\/") + 1);
    DrawText(name, m_fmtTitle.Get(), {left, rc.top + 14.f, right, rc.top + 38.f}, alpha);
    DrawText(m_ql ? m_ql->info : L"Loading preview…", m_fmtSub.Get(), {left, rc.top + 40.f, right, rc.top + 62.f}, 0.62f * alpha);
    D2D1_RECT_F body{left, rc.top + 72.f, right, rc.bottom - 12.f};
    m_solid->SetColor(White(0.05f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({body, 10.f, 10.f}), m_solid.Get());
    if (!m_ql) {
        DrawText(L"Loading…", m_fmtLabel.Get(), body, 0.55f * alpha);
    } else if (!m_ql->lines.empty()) {
        m_ctx->PushAxisAlignedClip(body, D2D1_ANTIALIAS_MODE_ALIASED);
        float y = body.top + 8.f;
        for (const auto& line : m_ql->lines) {
            if (y + 18.f > body.bottom) break;
            DrawText(line, m_fmtMono.Get(), {body.left + 10.f, y, body.right - 10.f, y + 18.f}, 0.82f * alpha);
            y += 19.f;
        }
        m_ctx->PopAxisAlignedClip();
    } else if (!m_ql->px.empty()) {
        if (!m_qlBmp || m_qlBmpGen != m_renderer.Generation()) {
            m_qlBmp.Reset();
            const auto props = D2D1::BitmapProperties1(
                D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
            m_ctx->CreateBitmap({m_ql->w, m_ql->h}, m_ql->px.data(), m_ql->w * 4, props, &m_qlBmp);
            m_qlBmpGen = m_renderer.Generation();
        }
        if (m_qlBmp) {
            const float bw = body.right - body.left - 12.f, bh = body.bottom - body.top - 12.f;
            const float scale = std::min({bw / m_ql->w, bh / m_ql->h, 2.f});
            const float w = m_ql->w * scale, h = m_ql->h * scale;
            const float cx = (body.left + body.right) / 2.f, cy = (body.top + body.bottom) / 2.f;
            L10n::DrawBitmap(m_ctx, m_qlBmp.Get(), {cx - w / 2.f, cy - h / 2.f, cx + w / 2.f, cy + h / 2.f},
                             alpha, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr);
        }
    }
}
void Launcher::DrawFolderCard(float alpha) {
    if (m_openFolder < 0 || m_openFolder >= static_cast<int>(m_folders.size())) return;
    const float cardW = 620.f, cardH = 420.f;
    const float x = (m_lpW - cardW) / 2.f, y = (m_lpH - cardH) / 2.f;
    m_solid->SetColor(D2D1::ColorF(0.02f, 0.025f, 0.04f, 0.30f * alpha));
    m_ctx->FillRectangle({0, 0, m_lpW, m_lpH}, m_solid.Get());
    const D2D1_RECT_F card{x, y, x + cardW, y + cardH};
    m_solid->SetColor(Theme::Card(0.96f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({card, 24.f, 24.f}), m_solid.Get());
    m_solid->SetColor(White(0.15f * alpha));
    m_ctx->DrawRoundedRectangle(Theme::Round({card, 24.f, 24.f}), m_solid.Get(), 1.f);
    const auto& folder = m_folders[m_openFolder];
    DrawText(folder.name.empty() ? L"App Folder" : folder.name, m_fmtTitle.Get(),
             {x + 28.f, y + 16.f, x + cardW - 70.f, y + 48.f}, alpha);
    DrawText(L"Type to rename · Esc to close", m_fmtSub.Get(), {x + 28.f, y + 48.f, x + cardW - 70.f, y + 68.f},
             0.55f * alpha);
    m_solid->SetColor(White(0.10f * alpha));
    m_ctx->FillRoundedRectangle(Theme::Round({{x + cardW - 56.f, y + 12.f, x + cardW - 16.f, y + 48.f}, 12.f, 12.f}), m_solid.Get());
    DrawGlyph(0xE711, m_fmtGlyph.Get(), {x + cardW - 56.f, y + 12.f, x + cardW - 16.f, y + 48.f}, alpha * 0.7f);
    for (size_t n = 0; n < folder.apps.size() && n < 12; ++n) {
        const float tx = x + 30.f + (n % 4) * 140.f, ty = y + 74.f + (n / 4) * 100.f;
        for (const AppEntry& app : m_apps) if (app.id == folder.apps[n]) {
            DrawIcon(L"app:" + app.id, {tx + 38.f, ty + 4.f, tx + 82.f, ty + 48.f}, alpha);
            DrawText(app.name, m_fmtLabel.Get(), {tx + 4.f, ty + 53.f, tx + 116.f, ty + 78.f}, alpha * 0.95f);
            break;
        }
    }
}
void Launcher::DrawFooter(float al) {
    m_solid->SetColor(White(0.08f * al));
    m_ctx->FillRectangle({24.f, kBottom, kW - 24.f, kBottom + 1.f}, m_solid.Get());
    const D2D1_RECT_F pic{36.f, kH - 48.f, 68.f, kH - 16.f};
    ID2D1Bitmap1* bmp = m_userPic.empty() ? nullptr : IconFor(m_userPic);
    if (bmp) {
        ComPtr<ID2D1BitmapBrush> brush;
        const D2D1_SIZE_F sz = bmp->GetSize();
        if (SUCCEEDED(m_ctx->CreateBitmapBrush(bmp, &brush))) {
            brush->SetTransform(L10n::Upright(D2D1::Matrix3x2F::Scale(32.f / sz.width, 32.f / sz.height) *
                                                  D2D1::Matrix3x2F::Translation(pic.left, pic.top),
                                              (pic.left + pic.right) / 2));
            brush->SetOpacity(al);
            m_ctx->FillEllipse({{Cx(pic), Cy(pic)}, 16.f, 16.f}, brush.Get());
        }
    } else {
        m_solid->SetColor(D2D1::ColorF(m_settings.accent[0], m_settings.accent[1], m_settings.accent[2], 0.9f * al));
        m_ctx->FillEllipse({{Cx(pic), Cy(pic)}, 16.f, 16.f}, m_solid.Get());
        if (!m_user.empty()) {
            const std::wstring initial(1, static_cast<wchar_t>(towupper(m_user[0])));
            DrawText(initial, m_fmtLabel.Get(), pic, al);
        }
    }
    DrawText(m_user, m_fmtTitle.Get(), {78.f, kH - 48.f, 360.f, kH - 16.f}, al * 0.9f);
    const wchar_t glyphs[3] = {kGlyphSettings, kGlyphFolder, kGlyphPower};
    for (int i = 0; i < 3; ++i) {
        const float r = kW - 36.f - (2 - i) * 44.f;
        DrawGlyph(glyphs[i], m_fmtGlyph.Get(), {r - 36.f, kH - 50.f, r, kH - 14.f}, al * 0.85f);
    }
}

void Launcher::BuildHits() {
    if (Lp()) {
        BuildHitsLp();
        return;
    }
    m_hits.clear();
    m_hits.push_back({Part::Search, 0, kSearchRc});
    if (!m_query.empty()) {
        for (int i = 0; i < static_cast<int>(m_results.size()); ++i)
            m_hits.push_back({Part::Result, i, {24.f, kTop + i * kRowH, kW - 24.f, kTop + (i + 1) * kRowH}});
    } else if (m_page.target < 0.5f) {
        m_hits.push_back({Part::AllAppsBtn, 0, {kW - 36.f - 100.f, kTop - 2.f, kW - 36.f, kTop + 26.f}});
        int shown = 0;
        for (int i = 0; i < static_cast<int>(m_pins.size()) && shown < kMaxPins; ++i) {
            if (!FindApp(m_pins[i])) continue;
            const int col = shown % kCols, row = shown / kCols;
            m_hits.push_back({Part::Pin, i, {24.f + col * kCellW, kListTop + row * kCellH, 24.f + (col + 1) * kCellW,
                                             kListTop + (row + 1) * kCellH}});
            ++shown;
        }
        const float ry = kListTop + 3 * kCellH + 8.f, colW = (kW - 48.f) / 2;
        for (int i = 0; i < static_cast<int>(m_recent.size()) && i < kMaxRecentShown; ++i)
            m_hits.push_back({Part::Recent, i, {24.f + (i % 2) * colW, ry + 30.f + (i / 2) * kRowH,
                                                24.f + (i % 2 + 1) * colW, ry + 30.f + (i / 2 + 1) * kRowH}});
    } else {
        m_hits.push_back({Part::BackBtn, 0, {kW - 36.f - 84.f, kTop - 2.f, kW - 36.f, kTop + 26.f}});
        const float top = kListTop - 4.f;
        for (const Row& r : m_rows) {
            const float y = top + r.y - m_scroll.target;
            if (r.letter || y + r.h < top || y > kBottom) continue;
            for (int k = 0; k < r.count; ++k) {
                D2D1_RECT_F cell{24.f + k * kCellW, y, 24.f + (k + 1) * kCellW, y + kCellH};
                cell.top = std::max(cell.top, top);
                cell.bottom = std::min(cell.bottom, kBottom);
                if (cell.bottom - cell.top > 20.f) m_hits.push_back({Part::AllApp, r.first + k, cell});
            }
        }
    }
    m_hits.push_back({Part::User, 0, {28.f, kH - 52.f, 360.f, kH - 12.f}});
    const Part parts[3] = {Part::SettingsBtn, Part::FilesBtn, Part::Power};
    for (int i = 0; i < 3; ++i) {
        const float r = kW - 36.f - (2 - i) * 44.f;
        m_hits.push_back({parts[i], 0, {r - 36.f, kH - 50.f, r, kH - 14.f}});
    }
}

const Launcher::Hit* Launcher::HitAt(float x, float y) const {
    for (const Hit& h : m_hits)
        if (x >= h.rc.left && x < h.rc.right && y >= h.rc.top && y < h.rc.bottom) return &h;
    return nullptr;
}

void Launcher::Render() {
    if (Lp()) {
        RenderLp();
        return;
    }
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    const float sc = 0.9f + 0.1f * std::min(m_open.value, 1.08f);  // grows down from its top edge
    const float pw = kW * sc, ph = kH * sc;
    const float left = kM + (kW - pw) / 2, top = kM;

    const bool shaderGlass = m_renderer.HasGlass();
    if (shaderGlass) {
        ID3D11ShaderResourceView* srv = m_settings.liquid ? m_backdrop->Srv(m_bdTarget) : nullptr;
        GlassParams gp{};
        gp.cx = (left + pw / 2) * s;
        gp.cy = (top + ph / 2) * s;
        gp.hw = pw / 2 * s;
        gp.hh = ph / 2 * s;
        gp.radius = kR * sc * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction;
        gp.blurLod = 3.4f * m_settings.frost * std::sqrt(s);  // frostier than the bar: text sits on it
        gp.darkness = std::min(1.f, m_settings.darkness + 0.15f);
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = std::max(m_settings.glassOpacity, 0.9f);
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = std::ceil((kW + 2 * kM) * s);
        gp.canvasH = std::ceil((kH + 2 * kM) * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, srv);
    }
    m_ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass);
    if (!m_ctx) return;
    if (m_resGen != m_renderer.Generation()) {  // new device: brushes and every bitmap are gone
        m_resGen = m_renderer.Generation();
        m_solid.Reset();
        m_ctx->CreateSolidColorBrush(White(1.f), &m_solid);
        for (auto it = m_icons.begin(); it != m_icons.end();)  // uploaded ones lost their pixels: fetch again
            it = it->second.bmp ? m_icons.erase(it) : std::next(it);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    if (!shaderGlass) {
        m_solid->SetColor(Theme::Card(0.96f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({{left, top, left + pw, top + ph}, kR, kR}), m_solid.Get());
    }
    BuildHits();
    m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Scale(sc, sc) * D2D1::Matrix3x2F::Translation(left, top), kW));

    // hover highlight (behind content)
    if (m_hlA.value > 0.01f) {
        const float r = std::min(12.f, m_hlH.value / 2);
        m_solid->SetColor(White(0.10f * std::min(m_hlA.value, 1.f) * a));
        m_ctx->FillRoundedRectangle(Theme::Round({{m_hlX.value - m_hlW.value / 2, m_hlY.value - m_hlH.value / 2,
                                      m_hlX.value + m_hlW.value / 2, m_hlY.value + m_hlH.value / 2},
                                     r, r}),
                                    m_solid.Get());
    }

    // search field
    m_solid->SetColor(White(0.09f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({kSearchRc, 24.f, 24.f}), m_solid.Get());
    m_solid->SetColor(White(0.10f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({kSearchRc, 24.f, 24.f}), m_solid.Get(), 1.f);
    DrawGlyph(kGlyphSearch, m_fmtGlyphBig.Get(), {kSearchRc.left + 12.f, kSearchRc.top, kSearchRc.left + 46.f, kSearchRc.bottom},
              a * 0.7f);
    const D2D1_RECT_F textRc{kSearchRc.left + 52.f, kSearchRc.top, kSearchRc.right - 20.f, kSearchRc.bottom};
    if (m_query.empty()) {
        DrawText(L"Search apps, files and settings", m_fmtSearch.Get(), textRc, a * 0.42f);
    } else {
        float tw = 0.f;
        ComPtr<IDWriteTextLayout> layout;
        if (SUCCEEDED(m_renderer.DWrite()->CreateTextLayout(m_query.c_str(), static_cast<UINT32>(m_query.size()),
                                                            m_fmtSearch.Get(), 5000.f, 48.f, &layout))) {
            DWRITE_TEXT_METRICS tm{};
            layout->GetMetrics(&tm);
            tw = tm.widthIncludingTrailingWhitespace;
        }
        const float shift = std::max(0.f, tw - (textRc.right - textRc.left - 4.f));  // long query: keep the end visible
        m_ctx->PushAxisAlignedClip(textRc, D2D1_ANTIALIAS_MODE_ALIASED);
        if (m_selectAll) {
            m_solid->SetColor(D2D1::ColorF(m_settings.accent[0], m_settings.accent[1], m_settings.accent[2], 0.45f * a));
            m_ctx->FillRectangle({textRc.left - shift, Cy(textRc) - 12.f, textRc.left - shift + tw, Cy(textRc) + 12.f},
                                 m_solid.Get());
        }
        DrawText(m_query, m_fmtSearch.Get(), Offset({textRc.left, textRc.top, textRc.left + 5000.f, textRc.bottom}, -shift, 0),
                 a);
        m_ctx->PopAxisAlignedClip();
        if (m_caretOn && !m_selectAll && GetForegroundWindow() == m_hwnd) {
            const float cx = textRc.left + tw - shift + 1.f;
            m_solid->SetColor(White(0.9f * a));
            m_ctx->FillRectangle({cx, Cy(textRc) - 11.f, cx + 1.5f, Cy(textRc) + 11.f}, m_solid.Get());
        }
    }
    if (m_query.empty() && m_caretOn && GetForegroundWindow() == m_hwnd) {
        m_solid->SetColor(White(0.9f * a));
        m_ctx->FillRectangle({textRc.left + 1.f, Cy(textRc) - 11.f, textRc.left + 2.5f, Cy(textRc) + 11.f}, m_solid.Get());
    }

    // pages: home / all apps slide sideways, search results fade over them
    const float home = a * (1.f - std::clamp(m_search.value, 0.f, 1.f));
    if (home > 0.005f) {
        m_ctx->PushAxisAlignedClip({0.f, kTop - 8.f, kW, kBottom}, D2D1_ANTIALIAS_MODE_ALIASED);
        const float pg = m_page.value;
        if (pg < 0.999f) DrawHome(-pg * kW, home);
        if (pg > 0.001f) DrawAllApps((1.f - pg) * kW, home);
        m_ctx->PopAxisAlignedClip();
    }
    const float res = a * std::clamp(m_search.value, 0.f, 1.f);
    bool splitPreview = m_sel >= 0 && m_sel < static_cast<int>(m_results.size()) &&
                        m_results[m_sel].kind == Kind::File && m_results[m_sel].target == m_qlPath &&
                        m_qlA.value > 0.005f;
    if (res > 0.005f) {
        DrawResults(res, splitPreview ? 338.f : kW);
        if (splitPreview)
            DrawLivePreview(res, {360.f, kTop - 10.f, kW - 24.f, kTop + m_results.size() * kRowH + 10.f});
    }
    DrawFooter(a);
    const bool selectedFile = m_sel >= 0 && m_sel < static_cast<int>(m_results.size()) &&
                              m_results[m_sel].kind == Kind::File && m_results[m_sel].target == m_qlPath;
    if (m_qlA.value > 0.005f && !selectedFile) DrawQuickLook(a * std::clamp(m_qlA.value, 0.f, 1.f));

    m_ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
    m_ctx = nullptr;
    if (!m_wantIcons.empty()) m_data.RequestIcons(std::move(m_wantIcons), m_iconPx);
    m_wantIcons.clear();
}
