// Launcher: Quick Look, Launchpad and Spotlight layouts.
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

// =============================================================== Quick Look

std::wstring Launcher::QuickLookTarget() const {
    if (m_query.empty()) {  // home: the recent file under the mouse
        if (m_hoverPart == Part::Recent && m_hoverIndex >= 0 && m_hoverIndex < static_cast<int>(m_recent.size()))
            return m_recent[m_hoverIndex].path;
        return {};
    }
    if (m_sel >= 0 && m_sel < static_cast<int>(m_results.size())) {
        const Result& r = m_results[m_sel];
        if (r.kind == Kind::File || r.kind == Kind::Folder) return r.target;
    }
    return {};
}

void Launcher::OpenQuickLook(const std::wstring& path) {
    if (path.empty() || !m_hwnd || (path == m_qlPath && m_qlA.target > 0.f)) return;
    m_qlPath = path;
    ++m_qlGen;  // a slower load for the previous file is ignored when it arrives
    m_ql.reset();
    m_qlBmp.Reset();
    m_qlA.target = 1.f;
    QuickLook::LoadAsync(m_hwnd, kMsgQuickLook, path, m_qlGen);
    Kick();
}

void Launcher::CloseQuickLook() {
    if (m_qlA.target == 0.f) return;
    m_qlA.target = 0.f;
    ++m_qlGen;
    Kick();
}

D2D1_RECT_F Launcher::QuickLookRect() const { return {kM + 16.f, kM + 20.f, kW - kM - 16.f, kH - kM - 16.f}; }

void Launcher::DrawQuickLook(float a) {
    // the launcher dims behind the preview card, which scales up from 94%
    m_solid->SetColor(Theme::Card(0.55f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({{kM, kM, kW - kM, kH - kM}, kR, kR}), m_solid.Get());
    const D2D1_RECT_F card = QuickLookRect();
    const float cx = (card.left + card.right) / 2, cy = (card.top + card.bottom) / 2;
    const float sc = 0.94f + 0.06f * std::clamp(m_qlA.value, 0.f, 1.1f);
    D2D1_MATRIX_3X2_F base;
    m_ctx->GetTransform(&base);
    m_ctx->SetTransform(D2D1::Matrix3x2F::Scale(sc, sc, {cx, cy}) * base);

    m_solid->SetColor(Theme::Card(0.97f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({card, 20, 20}), m_solid.Get());
    m_solid->SetColor(White(0.14f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({card, 20, 20}), m_solid.Get(), 1.f);

    const float L = card.left + 22, R = card.right - 22;
    const std::wstring name = m_ql ? m_ql->name : m_qlPath.substr(m_qlPath.find_last_of(L"\\/") + 1);
    DrawText(name, m_fmtTitle.Get(), {L, card.top + 14, R, card.top + 38}, a);
    if (m_ql) DrawText(m_ql->info, m_fmtSub.Get(), {L, card.top + 38, R, card.top + 58}, 0.6f * a);
    const D2D1_RECT_F body{L, card.top + 70, R, card.bottom - 44};
    m_solid->SetColor(White(0.05f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({body, 12, 12}), m_solid.Get());

    if (!m_ql) {
        DrawText(L"Loading\u2026", m_fmtLabel.Get(), body, 0.5f * a);
    } else if (!m_ql->lines.empty()) {
        m_ctx->PushAxisAlignedClip(body, D2D1_ANTIALIAS_MODE_ALIASED);
        float y = body.top + 10;
        for (const auto& line : m_ql->lines) {
            if (y > body.bottom - 16) break;
            DrawText(line, m_fmtMono.Get(), {body.left + 12, y, body.right - 12, y + 17}, 0.85f * a);
            y += 17.f;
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
            const float bw = body.right - body.left - 24, bh = body.bottom - body.top - 24;
            const float s = std::min({bw / m_ql->w, bh / m_ql->h, 2.f});  // small icons don't blow up into mush
            const float w = m_ql->w * s, h = m_ql->h * s, mx = (body.left + body.right) / 2, my = (body.top + body.bottom) / 2;
            L10n::DrawBitmap(m_ctx, m_qlBmp.Get(), {mx - w / 2, my - h / 2, mx + w / 2, my + h / 2}, a,
                              D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr);
        }
    } else {
        DrawText(L"No preview", m_fmtLabel.Get(), body, 0.5f * a);
    }
    DrawText(L"Space  close     \u21B5  open     Ctrl+\u21B5  show in folder     \u2191\u2193  next", m_fmtLabel.Get(),
             {L, card.bottom - 38, R, card.bottom - 12}, 0.5f * a);
    m_ctx->SetTransform(base);
}

// =============================================================== Launchpad (Phase 20.7)
// Every app on a full-screen grid of pages over a dimmed, heavily blurred desktop, like the
// Mac's Launchpad: it zooms in as it opens, the wheel / arrow keys / dots turn pages, a click
// on empty space puts it away, and typing searches (apps, settings, files, maths, the web)
// in a column under the search field.

void Launcher::LpGrid(float& left, float& top, float& cellW, float& cellH) const {
    // Bento: the grid fills the left of the card, the rail takes the right
    const float gridW = std::max(300.f, GridRight() - 32.f), gridH = std::max(200.f, m_lpH - 124.f - 64.f);
    cellW = gridW / LpCols();
    cellH = std::min(gridH / LpRows(), cellW * 0.95f);
    left = 32.f;
    top = 124.f + (gridH - cellH * LpRows()) / 2.f;  // below the search field and the tabs
}

int Launcher::LpPages() const {
    const int n = static_cast<int>(m_lpOrder.size());
    return std::max(1, (n + LpCols() * LpRows() - 1) / (LpCols() * LpRows()));
}

void Launcher::LpGoPage(int page) {
    const int clamped = std::clamp(page, 0, LpPages() - 1);
    if (clamped != page) m_page.velocity += (page > clamped ? -1.f : 1.f) * 1.2f;  // rubber-band at the ends
    m_page.target = static_cast<float>(clamped);
    m_hoverPart = Part::None;  // the grid moved under the pointer
    m_hlA.target = 0.f;
    Kick();
}

void Launcher::BuildHitsLp() {
    m_hits.clear();
    if (SpotMode()) {
        BuildHitsSpot();
        return;
    }
    // Folders and pins come first; remaining apps retain their A-Z order.
    m_lpOrder.clear();
    std::vector<char> used(m_apps.size(), 0);
    for (size_t fi = 0; fi < m_folders.size(); ++fi) {
        bool valid = false;
        for (const auto& id : m_folders[fi].apps)
            for (size_t i = 0; i < m_apps.size(); ++i)
                if (!used[i] && m_apps[i].id == id) { used[i] = 1; valid = true; }
        if (valid) m_lpOrder.push_back(-static_cast<int>(fi) - 1);
    }
    for (const std::wstring& id : m_pins)
        for (size_t i = 0; i < m_apps.size(); ++i)
            if (!used[i] && m_apps[i].id == id) {
                m_lpOrder.push_back(static_cast<int>(i));
                used[i] = 1;
                break;
            }
    for (size_t i = 0; i < m_apps.size(); ++i)
        if (!used[i]) m_lpOrder.push_back(static_cast<int>(i));
    if (m_lpCat > 0) {  // a filter pill is on: folders step aside, only that kind of app stays
        std::vector<int> kept;
        for (int item : m_lpOrder) {
            if (item < 0) continue;
            const AppEntry& app = m_apps[item];
            const bool keep = m_lpCat == 1 ? IsPinned(app.id) : LauncherSearch::InTab(m_lpCat, LauncherSearch::AppCategory(app.lower + L" " + Lower(app.id)));
            if (keep) kept.push_back(item);
        }
        m_lpOrder = std::move(kept);
    }

    const bool spotlight = false;  // Spotlight has its own layout (BuildHitsSpot)
    const D2D1_RECT_F search{32.f, 30.f, 32.f + 380.f, 72.f};  // Bento header: search on the left
    m_hits.push_back({Part::Search, 0, search});
    if (spotlight && m_query.empty()) return;
    if (!m_query.empty()) {
        const D2D1_POINT_2F o = LpColumn();
        for (int i = 0; i < static_cast<int>(m_results.size()); ++i)
            m_hits.push_back({Part::Result, i, Offset({24.f, kTop + i * kRowH, (m_sel >= 0 && m_sel < static_cast<int>(m_results.size()) && m_results[m_sel].kind == Kind::File && m_results[m_sel].target == m_qlPath && m_qlA.value > 0.005f ? 338.f : kPanelW - 12.f), kTop + (i + 1) * kRowH}, o.x, o.y)});
        return;
    }
    if (m_openFolder < 0 && !spotlight) {  // filter pills under the search field
        float total = 0.f;
        std::vector<float> widths;
        for (const wchar_t* c : kCategories) {
            const std::wstring label = L10n::Tr(std::wstring_view(c));
            ComPtr<IDWriteTextLayout> l;
            DWRITE_TEXT_METRICS tm{};
            if (SUCCEEDED(m_renderer.DWrite()->CreateTextLayout(label.c_str(), static_cast<UINT32>(label.size()), m_fmtLabel.Get(),
                                                                1000.f, 30.f, &l)))
                l->GetMetrics(&tm);
            widths.push_back(tm.widthIncludingTrailingWhitespace + 26.f);
            total += widths.back() + 6.f;
        }
        float x = 32.f;  // tabs under the search field, left-aligned
        for (int i = 0; i < static_cast<int>(widths.size()); ++i) {
            m_hits.push_back({Part::Category, i, {x, 86.f, x + widths[i] - 8.f, 114.f}});
            x += widths[i] + 2.f;
        }
        // the rail: recent files, tool tiles, power
        const float rx = RailX(), rw = 300.f;
        for (int i = 0; i < 4 && i < static_cast<int>(m_recent.size()); ++i)
            m_hits.push_back({Part::Recent, i, {rx, 118.f + i * 52.f, rx + rw, 166.f + i * 52.f}});
        const float ty = 118.f + 4 * 52.f + 44.f, tw = (rw - 10.f) / 2.f;
        for (int i = 0; i < 4; ++i) {
            const float x0 = rx + (i % 2) * (tw + 10.f), y0 = ty + (i / 2) * 74.f;
            m_hits.push_back({Part::Tool, i, {x0, y0, x0 + tw, y0 + 64.f}});
        }
        const float pw = (rw - 4 * 8.f) / 5.f, py = m_lpH - 28.f - 48.f;
        for (int i = 0; i < 5; ++i) m_hits.push_back({Part::PowerAct, i, {rx + i * (pw + 8.f), py, rx + i * (pw + 8.f) + pw, py + 48.f}});
    }
    if (m_openFolder >= 0 && m_openFolder < static_cast<int>(m_folders.size())) {
        const float cardW = 620.f, cardH = 420.f;
        const float cardX = (m_lpW - cardW) / 2.f, cardY = (m_lpH - cardH) / 2.f;
        m_hits.push_back({Part::BackBtn, 0, {cardX + cardW - 56.f, cardY + 12.f, cardX + cardW - 16.f, cardY + 48.f}});
        const auto& folder = m_folders[m_openFolder];
        for (size_t n = 0; n < folder.apps.size() && n < 12; ++n) {
            for (size_t ai = 0; ai < m_apps.size(); ++ai)
                if (m_apps[ai].id == folder.apps[n]) {
                    const float x = cardX + 30.f + (n % 4) * 140.f;
                    const float y = cardY + 74.f + (n / 4) * 100.f;
                    m_hits.push_back({Part::FolderApp, static_cast<int>(ai), {x, y, x + 120.f, y + 90.f}});
                    break;
                }
        }
        return;
    }
    float left, top, cw, ch;
    LpGrid(left, top, cw, ch);
    const int per = LpCols() * LpRows(), page = static_cast<int>(std::lround(m_page.target));
    for (int k = 0; k < per; ++k) {
        const int at = page * per + k;
        if (at >= static_cast<int>(m_lpOrder.size())) break;
        const float x = left + (k % LpCols()) * cw, y = top + (k / LpCols()) * ch;
        m_hits.push_back({Part::AllApp, m_lpOrder[at], {x + 6.f, y + 4.f, x + cw - 6.f, y + ch - 4.f}});
    }
    const int pages = LpPages();
    if (pages > 1) {
        const float y = m_lpH - 40.f, x0 = (32.f + GridRight()) / 2 - (pages - 1) * 9.f;
        for (int i = 0; i < pages; ++i) m_hits.push_back({Part::PageDot, i, {x0 + i * 18.f - 8.f, y - 8.f, x0 + i * 18.f + 8.f, y + 8.f}});
    }
}

// =============================================================== Spotlight (v1.0 redesign)
// macOS 26-style: a wide glass search bar floats near the top of the screen. Empty, it shows
// quick buttons (Apps, Files, Settings, Tools, Web). As results come in, the same piece of
// glass grows down into a card: results on the left, a live preview of the selected one on
// the right. The desktop stays visible around it.
namespace {
constexpr float kSpotW = 760.f, kSpotTop = 132.f, kSpotBarH = 60.f, kSpotChipsH = 50.f, kSpotColW = 400.f;
const wchar_t* const kChipLabels[] = {L"Apps", L"Files", L"Settings", L"Tools", L"Web"};
constexpr wchar_t kChipGlyphs[] = {0xE71D, 0xE8B7, 0xE713, 0xE90F, 0xE774};

// Orbit: a compact glass card that rises from the Start button. Laid out top-down inside its
// full height, so as the card grows upward it uncovers its contents instead of sliding them:
//   head     the search field; the account picture and the time on the right
//   chips    All / Pinned / Recent / Tools (while typing: All / Files / Settings / Web)
//   body     a 4 x 4 grid of pinned tiles and "Recent & Shortcuts", or the results, or All apps
//   bar      Power, Sleep, Lock, Settings and "Show all apps"
// The height never changes while it is open, so the field never jumps as you type.
constexpr float kOrbitW = 384.f, kOrbitPad = 14.f, kOrbitR = 34.f, kOrbitHeadH = 84.f, kOrbitChipH = 26.f,
                kOrbitTileH = 72.f, kOrbitGap = 6.f, kOrbitBarH = 40.f, kOrbitRecentRowH = 34.f, kOrbitSearchH = 44.f;
constexpr int kOrbitCols = 4, kOrbitGridRows = 3, kOrbitMaxRows = kOrbitRows;
constexpr float kOrbitNowH = 62.f;  // the player under the two widgets
constexpr float kOrbitHeadT = kOrbitPad, kOrbitNowT = kOrbitHeadT + kOrbitHeadH + 8.f,
                kOrbitChipT = kOrbitNowT + kOrbitNowH + 10.f,
                kOrbitBodyT = kOrbitChipT + kOrbitChipH + 8.f,
                kOrbitGridH = kOrbitGridRows * kOrbitTileH + (kOrbitGridRows - 1) * kOrbitGap,
                kOrbitRecentH = 30.f + 2 * kOrbitRecentRowH + 4.f,
                kOrbitBodyB = kOrbitBodyT + kOrbitGridH + 8.f + kOrbitRecentH,
                kOrbitSearchT = kOrbitBodyB + 10.f, kOrbitBarT = kOrbitSearchT + kOrbitSearchH + 8.f,
                kOrbitH = kOrbitBarT + kOrbitBarH + kOrbitPad;
// All apps, in place of the chips and body: a title row and an A-Z list
constexpr float kOrbitAllTitleH = 44.f, kOrbitAllSecH = 30.f, kOrbitAllCellH = 64.f, kOrbitAllRailW = 18.f;
constexpr int kOrbitAllCols = 4;
constexpr float kOrbitAllListT = kOrbitHeadT + kOrbitAllTitleH,  // the list takes the widgets' room too
                kOrbitAllListH = kOrbitBodyB - kOrbitAllListT;
constexpr float kOrbitAllGridW = kOrbitW - 2.f * kOrbitPad - kOrbitAllRailW;
const wchar_t* const kOrbitTabs[] = {L"All", L"Pinned", L"Recent", L"Tools"};
const wchar_t* const kOrbitScopeNames[] = {L"All", L"Files", L"Settings", L"Web"};
const wchar_t* const kOrbitScopePrefix[] = {L"", L"file: ", L"set: ", L"web: "};
constexpr float kOrbitChipW[] = {52.f, 78.f, 76.f, 66.f};

int OrbitScopeOf(const std::wstring& q) {  // which scope chip the typed prefix selects
    for (int i = 1; i < 4; ++i) {
        std::wstring pre = kOrbitScopePrefix[i];
        pre.pop_back();  // "file:" with or without the space
        if (q.rfind(pre, 0) == 0) return i;
    }
    return 0;
}

// Every Orbit rectangle, from the card's left edge and its bottom (the full height, not the
// animating one)
struct OrbitGeo {
    float L, R, T;
    D2D1_RECT_F field, avatar, time, day, body, bar, now;
    D2D1_RECT_F chip[4];
};
OrbitGeo MakeOrbitGeo(float left, float bottom) {
    OrbitGeo g{};
    g.T = bottom - kOrbitH;
    g.L = left + kOrbitPad;
    g.R = left + kOrbitW - kOrbitPad;
    const float ht = g.T + kOrbitHeadT;
    const float mid = (g.L + g.R) / 2.f;
    g.field = {g.L, g.T + kOrbitSearchT, g.R, g.T + kOrbitSearchT + kOrbitSearchH};
    g.day = {g.L, ht, mid - 5.f, ht + kOrbitHeadH};
    g.time = {mid + 5.f, ht, g.R, ht + kOrbitHeadH};
    g.now = {g.L, g.T + kOrbitNowT, g.R, g.T + kOrbitNowT + kOrbitNowH};
    g.avatar = {g.R - 38.f, ht + 10.f, g.R - 10.f, ht + 38.f};  // on the clock widget, the right one
    float x = g.L;
    for (int i = 0; i < 4; ++i) {
        g.chip[i] = {x, g.T + kOrbitChipT, x + kOrbitChipW[i], g.T + kOrbitChipT + kOrbitChipH};
        x += kOrbitChipW[i] + 8.f;
    }
    g.body = {g.L, g.T + kOrbitBodyT, g.R, g.T + kOrbitBodyB};
    g.bar = {g.L, g.T + kOrbitBarT, g.R, g.T + kOrbitBarT + kOrbitBarH};
    return g;
}
D2D1_RECT_F OrbitTile(const OrbitGeo& g, int n) {
    const float w = (g.R - g.L - 3.f * kOrbitGap) / kOrbitCols;
    const float x = g.L + (n % kOrbitCols) * (w + kOrbitGap), y = g.body.top + (n / kOrbitCols) * (kOrbitTileH + kOrbitGap);
    return {x, y, x + w, y + kOrbitTileH};
}

int LetterSlot(const std::wstring& name) {  // 0 "#", 1..26 A..Z
    const wchar_t up = name.empty() ? L'#' : static_cast<wchar_t>(towupper(name[0]));
    return up >= L'A' && up <= L'Z' ? up - L'A' + 1 : 0;
}

// The All apps sections: per app its cell (x, y from the list's top-left), per letter where its
// heading sits (-1 = no apps). Apps keep their A-Z order; "#" (digits, symbols) comes first.
struct OrbitAllLayout {
    struct Cell { int app; float x, y; };
    std::vector<Cell> cells;
    float letterY[27];
    float total = 0.f;
};
OrbitAllLayout BuildOrbitAll(const std::vector<AppEntry>& apps) {
    OrbitAllLayout l;
    std::fill(std::begin(l.letterY), std::end(l.letterY), -1.f);
    std::vector<int> bySlot[27];
    for (int i = 0; i < static_cast<int>(apps.size()); ++i)
        if (!apps[i].id.empty()) bySlot[LetterSlot(apps[i].name)].push_back(i);
    const float cellW = kOrbitAllGridW / kOrbitAllCols;
    float y = 0.f;
    for (int k = 0; k < 27; ++k) {
        if (bySlot[k].empty()) continue;
        l.letterY[k] = y;
        y += kOrbitAllSecH;
        for (size_t n = 0; n < bySlot[k].size(); ++n)
            l.cells.push_back({bySlot[k][n], (n % kOrbitAllCols) * cellW, y + (n / kOrbitAllCols) * kOrbitAllCellH});
        y += ((bySlot[k].size() + kOrbitAllCols - 1) / kOrbitAllCols) * kOrbitAllCellH + 6.f;
    }
    l.total = y;
    return l;
}

// All apps is asked for several times a frame while it scrolls: sort and place once per app list.
const OrbitAllLayout& LayoutOrbitAll(const std::vector<AppEntry>& apps) {
    static OrbitAllLayout cache;
    static const AppEntry* data = nullptr;
    static size_t count = 0;
    if (apps.data() != data || apps.size() != count) {
        cache = BuildOrbitAll(apps);
        data = apps.data();
        count = apps.size();
    }
    return cache;
}
}  // namespace

void Launcher::SetWidgets(const WeatherInfo* weather, const MediaInfo& media) {
    m_hasWx = weather != nullptr;
    if (weather) m_wx = *weather;
    m_np = media;
    if (m_hwnd && IsWindowVisible(m_hwnd)) Kick();
}

// Orbit lives on a window the size of its card, not on a full-screen surface: a frame is about a
// seventh of the pixels. A click anywhere else deactivates it, which closes it.
constexpr float kOrbitMargin = 24.f;  // room for the rise on open and close

void Launcher::PlaceOrbit() {
    // under the mouse when it came from the taskbar, else centred at the bottom of the screen
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    POINT pt{};
    GetCursorPos(&pt);
    LONG bottom = mi.rcWork.bottom;
    APPBARDATA abd{sizeof(abd)};
    if (SHAppBarMessage(ABM_GETTASKBARPOS, &abd) && abd.uEdge == ABE_BOTTOM) bottom = std::min(bottom, abd.rc.top);
    const bool fromBar = pt.y >= bottom - 4 && pt.y <= mi.rcMonitor.bottom && pt.x >= mi.rcMonitor.left && pt.x < mi.rcMonitor.right;
    LONG anchorY = bottom - static_cast<LONG>(std::lround(12.f * m_dpi / 96.f));
    if (m_settings.dockEnabled)  // it stays up with the menu: stand on top of it
        anchorY = std::min(anchorY, mi.rcMonitor.bottom - static_cast<LONG>(std::lround(BottomRowDip(m_settings) * m_dpi / 96.f)));
    (void)fromBar;
    m_orbitAnchor = {(mi.rcMonitor.left + mi.rcMonitor.right) / 2, anchorY};  // always the same place
    m_orbitPlaced = true;
    FitOrbit();
}

void Launcher::FitOrbit() {
    const float s = m_dpi / 96.f;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    const int w = static_cast<int>(std::ceil((kOrbitW + 2.f * kOrbitMargin) * s));
    const int h = static_cast<int>(std::ceil((kOrbitH + 2.f * kOrbitMargin) * s));
    const int edge = static_cast<int>(std::lround((kOrbitMargin - 12.f) * s));  // the card keeps 12 DIP from a screen edge
    const int x = std::clamp(static_cast<int>(m_orbitAnchor.x) - w / 2, static_cast<int>(mi.rcMonitor.left) - edge,
                             std::max(static_cast<int>(mi.rcMonitor.left) - edge, static_cast<int>(mi.rcMonitor.right) + edge - w));
    const int y = static_cast<int>(m_orbitAnchor.y) + static_cast<int>(std::lround(kOrbitMargin * s)) - h;
    m_winW = m_lpW = w / s;
    m_winH = m_lpH = h / s;
    m_cardX = m_cardY = 0.f;
    m_orbitX = m_winW / 2.f;
    m_orbitBottom = m_winH - kOrbitMargin;
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    m_renderer.Resize(static_cast<UINT>(w), static_cast<UINT>(h));
    const RECT wr{x, y, x + w, y + h};
    if (m_bdTarget < 0) {
        m_bdTarget = m_backdrop->AddTarget(wr);
        m_backdrop->SetActive(m_bdTarget, false);
    } else {
        m_backdrop->SetRegion(m_bdTarget, wr);
    }
}

float Launcher::SpotTargetH() const {
    if (Orbit()) {
        return kOrbitH;
    }
    if (m_query.empty()) return kSpotBarH + kSpotChipsH;
    if (m_results.empty()) return kSpotBarH;
    return kSpotBarH + std::max(static_cast<float>(m_results.size()) * kRowH + 20.f, 300.f);
}

D2D1_RECT_F Launcher::SpotPanel() const {
    if (Orbit()) {  // grows upwards from just above the taskbar
        const float h = std::max(m_spotH.value, kOrbitHeadH + 2.f * kOrbitPad);
        const float left = m_orbitX - kOrbitW / 2.f, bottom = m_orbitBottom;
        return {left, bottom - h, left + kOrbitW, bottom};
    }
    const float h = std::max(m_spotH.value, kSpotBarH);
    const float left = (m_lpW - kSpotW) / 2.f;
    return {left, kSpotTop, left + kSpotW, kSpotTop + h};
}

float Launcher::OrbitAllMaxScroll() const {
    return std::max(0.f, LayoutOrbitAll(m_apps).total - kOrbitAllListH + 8.f);
}

float Launcher::OrbitAllLetterY(int letter) const {
    const OrbitAllLayout& l = LayoutOrbitAll(m_apps);
    for (int k = std::clamp(letter, 0, 26); k < 27; ++k)  // a letter with no apps: the next one that has some
        if (l.letterY[k] >= 0.f) return l.letterY[k];
    return l.total;
}

void Launcher::BuildHitsSpot() {
    const D2D1_RECT_F p = SpotPanel();
    if (Orbit()) {
        const OrbitGeo g = MakeOrbitGeo(p.left, p.bottom);
        m_hits.push_back({Part::Search, 0, g.field});
        const bool home = !(m_query.empty() && m_orbitAll);
        if (home) m_hits.push_back({Part::User, 0, g.avatar});
        if (home && m_np.hasSession)
            for (int i = 0; i < 3; ++i) {  // previous, play / pause, next
                const float x = g.now.right - 114.f + i * 36.f;
                m_hits.push_back({Part::Player, i, {x, Cy(g.now) - 17.f, x + 34.f, Cy(g.now) + 17.f}});
            }
        {  // the bar: Power, Sleep, Lock, Settings; "Show all apps" (or Back) on the right
            const float by = (g.bar.top + g.bar.bottom) / 2.f - 17.f;
            const Part parts[] = {Part::Power, Part::PowerAct, Part::PowerAct, Part::SettingsBtn};
            const int idx[] = {0, 1, 0, 0};  // PowerAct 1 = Sleep, 0 = Lock
            for (int i = 0; i < 4; ++i) {
                const float x = g.L + 6.f + i * 40.f;
                m_hits.push_back({parts[i], idx[i], {x, by, x + 34.f, by + 34.f}});
            }
            m_hits.push_back({m_orbitAll ? Part::BackBtn : Part::Chip, 0, {g.R - 130.f, by, g.R - 6.f, by + 34.f}});
        }
        if (m_query.empty() && m_orbitAll) {
            const float listT = g.T + kOrbitAllListT, listB = listT + kOrbitAllListH;
            const OrbitAllLayout& l = LayoutOrbitAll(m_apps);
            const float gx = g.L, gy = listT + 4.f - m_scroll.value;
            const float cellW = kOrbitAllGridW / kOrbitAllCols;
            for (const auto& c : l.cells) {
                const float y = gy + c.y;
                if (y + kOrbitAllCellH > listT && y < listB)
                    m_hits.push_back({Part::AllApp, c.app, {gx + c.x + 2.f, std::max(y + 2.f, listT), gx + c.x + cellW - 2.f,
                                                            std::min(y + kOrbitAllCellH - 2.f, listB)}});
            }
            const float railL = g.R - kOrbitAllRailW + 4.f, slot = (kOrbitAllListH - 8.f) / 27.f;
            for (int k = 0; k < 27; ++k)
                m_hits.push_back({Part::PageDot, k, {railL, listT + 4.f + k * slot, p.right - 4.f, listT + 4.f + (k + 1) * slot}});
            return;
        }
        for (int i = 0; i < 4; ++i) m_hits.push_back({Part::Category, i, g.chip[i]});
        if (m_query.empty()) {
            if (m_orbitTab <= 1) {  // pinned tiles: 4 x 4 under All, as many as fit under Pinned
                const int cap = m_orbitTab == 0 ? kOrbitCols * kOrbitGridRows : 20;
                int shown = 0;
                for (int i = 0; i < static_cast<int>(m_pins.size()) && shown < cap; ++i) {
                    if (!FindApp(m_pins[i])) continue;
                    m_hits.push_back({Part::Pin, i, OrbitTile(g, shown)});
                    ++shown;
                }
            }
            if (m_orbitTab == 0 || m_orbitTab == 2) {  // recent files: three in the card, or a full list
                const float top = m_orbitTab == 0 ? g.body.top + kOrbitGridH + 8.f + 30.f : g.body.top + 36.f;
                const int cap = m_orbitTab == 0 ? 2 : 8;
                for (int i = 0; i < static_cast<int>(m_recent.size()) && i < cap; ++i)
                    m_hits.push_back({Part::Recent, i, {g.L + 6.f, top + i * kOrbitRecentRowH, g.R - 6.f, top + (i + 1) * kOrbitRecentRowH}});
            }
            if (m_orbitTab == 3) {  // tools: four big tiles
                const float w = (g.R - g.L - kOrbitGap) / 2.f, h = 74.f;
                for (int i = 0; i < 8; ++i) {
                    const float x = g.L + (i % 2) * (w + kOrbitGap), y = g.body.top + (i / 2) * (h + kOrbitGap);
                    m_hits.push_back({Part::Tool, i, {x, y, x + w, y + h}});
                }
            }
            return;
        }
        const int rows = std::min(static_cast<int>(m_results.size()) - m_resultTop, kOrbitMaxRows);
        const float y0 = g.body.top + 2.f;
        for (int i = 0; i < rows; ++i)
            m_hits.push_back({Part::Result, m_resultTop + i, {p.left + 8.f, y0 + i * kRowH, p.right - 8.f, y0 + (i + 1) * kRowH}});
        return;
    }
    m_hits.push_back({Part::Search, 0, {p.left, p.top, p.right, p.top + kSpotBarH}});
    if (m_query.empty()) {
        float x = p.left + 18.f;
        for (int i = 0; i < 5; ++i) {
            const float w = 118.f;
            m_hits.push_back({Part::Chip, i, {x, p.top + kSpotBarH + 4.f, x + w, p.top + kSpotBarH + 38.f}});
            x += w + 10.f;
        }
        return;
    }
    const float y0 = p.top + kSpotBarH + 10.f;
    for (int i = 0; i < static_cast<int>(m_results.size()); ++i)
        m_hits.push_back({Part::Result, i, {p.left + 8.f, y0 + i * kRowH, p.left + kSpotColW, y0 + (i + 1) * kRowH}});
}

void Launcher::DrawSpotPreview(const D2D1_RECT_F& rc, float al) {
    if (m_sel < 0 || m_sel >= static_cast<int>(m_results.size())) return;
    const Result& r = m_results[m_sel];
    if (r.kind == Kind::File && r.target == m_qlPath && m_qlA.value > 0.005f) {
        DrawLivePreview(al, rc);
        return;
    }
    const float cx = (rc.left + rc.right) / 2.f;
    const D2D1_RECT_F big{cx - 40.f, rc.top + 34.f, cx + 40.f, rc.top + 114.f};
    if (r.swatch >= 0) {
        m_solid->SetColor(D2D1::ColorF((r.swatch >> 16) / 255.f, (r.swatch >> 8 & 255) / 255.f, (r.swatch & 255) / 255.f, al));
        m_ctx->FillRoundedRectangle(Theme::Round({big, 18.f, 18.f}), m_solid.Get());
        m_solid->SetColor(White(0.3f * al));
        m_ctx->DrawRoundedRectangle(Theme::Round({big, 18.f, 18.f}), m_solid.Get(), 1.f);
    } else if (r.kind == Kind::App) {
        DrawIcon(r.icon, big, al);
    } else if (r.glyph) {
        m_solid->SetColor(White(0.10f * al));
        m_ctx->FillRoundedRectangle(Theme::Round({big, 20.f, 20.f}), m_solid.Get());
        DrawGlyph(r.glyph, m_fmtGlyphBig.Get(), big, 0.9f * al);
    } else {
        DrawIcon(r.icon, big, al);
    }
    const bool calc = r.kind == Kind::Calc;
    DrawText(r.title, calc ? m_fmtSearch.Get() : m_fmtTitle.Get(), {rc.left + 20.f, rc.top + 128.f, rc.right - 20.f, rc.top + 160.f}, al);
    const wchar_t* kind = r.kind == Kind::App ? L"Application" : r.kind == Kind::Setting ? L"Windows Settings"
                        : r.kind == Kind::Web ? L"Web" : r.kind == Kind::Folder ? L"Folder" : r.kind == Kind::Tool ? L"Tool"
                        : r.kind == Kind::Command ? L"Command" : r.kind == Kind::Clip ? L"Clipboard" : L"";
    DrawText(r.subtitle.empty() ? std::wstring(kind) : r.subtitle, m_fmtSub.Get(),
             {rc.left + 20.f, rc.top + 160.f, rc.right - 20.f, rc.top + 200.f}, 0.6f * al);
    const wchar_t* hint = calc ? L"\u21B5  Copy   \u00B7   Tab  More" : r.kind == Kind::Web ? L"\u21B5  Open   \u00B7   Tab  More"
                        : r.kind == Kind::Clip ? L"\u21B5  Paste   \u00B7   Tab  More"
                        : r.kind == Kind::App || r.kind == Kind::File || r.kind == Kind::Folder ? L"\u21B5  Open   \u00B7   Tab  More"
                        : L"\u21B5  Run";
    m_solid->SetColor(White(0.08f * al));
    const D2D1_RECT_F pill{cx - 100.f, rc.bottom - 52.f, cx + 100.f, rc.bottom - 22.f};
    m_ctx->FillRoundedRectangle(Theme::Round({pill, 15.f, 15.f}), m_solid.Get());
    DrawText(hint, m_fmtLabel.Get(), {pill.left, pill.top + 6.f, pill.right, pill.bottom}, 0.8f * al);
}

void Launcher::RenderSpot() {
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    m_spotH.target = SpotTargetH();
    const float drop = (1.f - a) * (Orbit() ? 14.f : -14.f);  // Spotlight drops in, Orbit rises from the taskbar
    D2D1_RECT_F p = SpotPanel();
    p.top += drop;
    p.bottom += drop;
    const float radius = std::min(Orbit() ? kOrbitR : 26.f, (p.bottom - p.top) / 2.f);
    const bool glass = m_renderer.HasGlass();
    if (glass) {
        ID3D11ShaderResourceView* srv = m_backdrop->Srv(m_bdTarget);
        GlassParams gp{};
        gp.cx = (p.left + p.right) / 2.f * s;
        gp.cy = (p.top + p.bottom) / 2.f * s;
        gp.hw = (p.right - p.left) / 2.f * s;
        gp.hh = (p.bottom - p.top) / 2.f * s;
        gp.radius = radius * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction * 0.6f;
        gp.blurLod = 4.2f * std::max(m_settings.frost, 0.7f) * std::sqrt(s);
        gp.darkness = std::min(1.f, m_settings.darkness + 0.18f);
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = 1.f;
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = std::round(m_lpW * s);
        gp.canvasH = std::round(m_lpH * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, srv);
    }
    m_ctx = m_renderer.BeginDraw(m_dpi, !glass);
    if (!m_ctx) return;
    if (m_resGen != m_renderer.Generation()) {
        m_resGen = m_renderer.Generation();
        m_solid.Reset();
        m_ctx->CreateSolidColorBrush(White(1.f), &m_solid);
        for (auto it = m_icons.begin(); it != m_icons.end();) it = it->second.bmp ? m_icons.erase(it) : std::next(it);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    BuildHits();
    m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Translation(0.f, drop), m_lpW));
    const D2D1_RECT_F panel = SpotPanel();
    const D2D1_ROUNDED_RECT shape{panel, radius, radius};
    m_solid->SetColor(Theme::Card((glass ? (Orbit() ? 0.58f : 0.30f) : 0.96f) * a));  // a light tint keeps text readable on any wallpaper
    m_ctx->FillRoundedRectangle(Theme::Round(shape), m_solid.Get());
    m_solid->SetColor(Theme::Rim(a));
    m_ctx->DrawRoundedRectangle(Theme::Round({{panel.left + 0.5f, panel.top + 0.5f, panel.right - 0.5f, panel.bottom - 0.5f}, radius, radius}),
                                m_solid.Get(), 1.f);

    // the bar: a magnifier, the query and a caret. Orbit's is an inset field at the top of the card.
    D2D1_RECT_F bar = D2D1_RECT_F{panel.left, panel.top, panel.right, panel.top + kSpotBarH};
    D2D1_RECT_F glyphRc{bar.left + 14.f, bar.top, bar.left + 58.f, bar.bottom};
    D2D1_RECT_F tr{bar.left + 62.f, bar.top, bar.right - 20.f, bar.bottom};
    if (Orbit()) {  // the field takes the accent edge while you type
        const OrbitGeo g = MakeOrbitGeo(panel.left, panel.bottom);
        bar = g.field;
        const float fr = (bar.bottom - bar.top) / 2.f;
        m_solid->SetColor(White(0.07f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({bar, fr, fr}), m_solid.Get());
        if (!m_query.empty()) {  // a soft accent glow around the field while it is in use
            m_solid->SetColor(Theme::Accent(0.28f * a));
            m_ctx->DrawRoundedRectangle(Theme::Round({{bar.left - 1.5f, bar.top - 1.5f, bar.right + 1.5f, bar.bottom + 1.5f}, fr + 2.f, fr + 2.f}),
                                        m_solid.Get(), 3.f);
        }
        m_solid->SetColor(m_query.empty() ? White(0.16f * a) : Theme::Accent(0.95f * a));
        m_ctx->DrawRoundedRectangle(Theme::Round({{bar.left + 0.5f, bar.top + 0.5f, bar.right - 0.5f, bar.bottom - 0.5f}, fr, fr}), m_solid.Get(), 1.2f);
        glyphRc = {bar.left + 10.f, bar.top, bar.left + 44.f, bar.bottom};
        tr = {bar.left + 48.f, bar.top, bar.right - 16.f, bar.bottom};
    }
    DrawGlyph(kGlyphSearch, (Orbit() ? m_fmtGlyph : m_fmtGlyphBig).Get(), glyphRc, a * 0.75f);
    const bool focused = GetForegroundWindow() == m_hwnd;
    float tw = 0.f;
    if (m_query.empty()) {
        DrawText(Orbit() ? L"Search apps and files\u2026" : L"Spotlight Search", Orbit() ? m_fmtTitle.Get() : m_fmtSearch.Get(), tr, a * 0.45f);
    } else {
        ComPtr<IDWriteTextLayout> layout;
        if (SUCCEEDED(m_renderer.DWrite()->CreateTextLayout(m_query.c_str(), static_cast<UINT32>(m_query.size()),
                                                            m_fmtSearch.Get(), 5000.f, 40.f, &layout))) {
            DWRITE_TEXT_METRICS tm{};
            layout->GetMetrics(&tm);
            tw = tm.widthIncludingTrailingWhitespace;
        }
        const float shift = std::max(0.f, tw - (tr.right - tr.left - 4.f));
        m_ctx->PushAxisAlignedClip(tr, D2D1_ANTIALIAS_MODE_ALIASED);
        if (m_selectAll) {
            m_solid->SetColor(Theme::Accent(0.45f * a));
            m_ctx->FillRectangle({tr.left - shift, Cy(tr) - 12.f, tr.left - shift + tw, Cy(tr) + 12.f}, m_solid.Get());
        }
        DrawText(m_query, m_fmtSearch.Get(), Offset({tr.left, tr.top, tr.left + 5000.f, tr.bottom}, -shift, 0), a);
        m_ctx->PopAxisAlignedClip();
        tw -= shift;
    }
    if (m_caretOn && !m_selectAll && focused) {
        m_solid->SetColor(Theme::Accent(0.95f * a));
        m_ctx->FillRectangle({tr.left + tw + 1.f, Cy(tr) - 12.f, tr.left + tw + 3.f, Cy(tr) + 12.f}, m_solid.Get());
    }

    if (Orbit()) {
        const OrbitGeo g = MakeOrbitGeo(panel.left, panel.bottom);
        m_ctx->PushAxisAlignedClip({panel.left, panel.top, panel.right, panel.bottom}, D2D1_ANTIALIAS_MODE_ALIASED);
        DrawOrbitHome({panel.left, g.T, panel.right, panel.bottom}, a);  // head, chips, bar; tiles when the field is empty
        if (!m_query.empty()) {
            const float ra = a * std::clamp(m_search.value, 0.f, 1.f);
            if (m_results.empty()) {
                DrawText(L"No matches", m_fmtLabel.Get(), {g.L, g.body.top + 40.f, g.R, g.body.top + 64.f}, 0.5f * a);
            } else {
                const float y0 = g.body.top + 2.f;
                m_ctx->PushAxisAlignedClip(g.body, D2D1_ANTIALIAS_MODE_ALIASED);
                m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Translation(panel.left - 16.f + SwapShift(), y0 - kTop + drop), m_lpW));
                DrawResults(ra * SwapAlpha(), kOrbitW + 20.f);
                m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Translation(0.f, drop), m_lpW));
                m_ctx->PopAxisAlignedClip();
            }
        }
        m_ctx->PopAxisAlignedClip();
        m_ctx->SetTransform(D2D1::Matrix3x2F::Identity());
        m_renderer.EndDrawAndPresent();
        m_ctx = nullptr;
        if (!m_wantIcons.empty()) m_data.RequestIcons(std::move(m_wantIcons), m_iconPx);
        m_wantIcons.clear();
        return;
    }
    const float below = panel.bottom - bar.bottom;
    if (below > 4.f) {  // a hairline between the bar and what grew under it
        m_solid->SetColor(White(0.08f * a));
        m_ctx->FillRectangle({panel.left + 16.f, bar.bottom, panel.right - 16.f, bar.bottom + 1.f}, m_solid.Get());
    }
    m_ctx->PushAxisAlignedClip({panel.left, bar.bottom + 1.f, panel.right, panel.bottom}, D2D1_ANTIALIAS_MODE_ALIASED);
    if (m_query.empty()) {  // quick buttons
        const float ca = a * std::clamp((below - 10.f) / 30.f, 0.f, 1.f);
        for (const Hit& h : m_hits) {
            if (h.part != Part::Chip) continue;
            const bool hover = m_hoverPart == Part::Chip && m_hoverIndex == h.index;
            m_solid->SetColor(White((hover ? 0.16f : 0.08f) * ca));
            m_ctx->FillRoundedRectangle(Theme::Round({h.rc, 17.f, 17.f}), m_solid.Get());
            DrawGlyph(kChipGlyphs[h.index], m_fmtGlyph.Get(), {h.rc.left + 10.f, h.rc.top, h.rc.left + 36.f, h.rc.bottom}, 0.85f * ca);
            DrawText(kChipLabels[h.index], m_fmtSub.Get(), {h.rc.left + 38.f, h.rc.top + 8.f, h.rc.right - 6.f, h.rc.bottom}, 0.9f * ca);
        }
    } else if (!m_results.empty()) {
        const float ra = a * std::clamp(m_search.value, 0.f, 1.f);
        const float y0 = bar.bottom + 10.f;
        // results column: DrawResults works in its own coordinates (rows from kTop, icons at x 38)
        m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Translation(panel.left - 16.f, y0 - kTop + drop), m_lpW));
        DrawResults(ra, kSpotColW + 28.f);
        m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Translation(0.f, drop), m_lpW));
        m_solid->SetColor(White(0.07f * ra));
        m_ctx->FillRectangle({panel.left + kSpotColW + 12.f, y0, panel.left + kSpotColW + 13.f, panel.bottom - 12.f}, m_solid.Get());
        DrawSpotPreview({panel.left + kSpotColW + 20.f, y0, panel.right - 14.f, panel.bottom - 12.f}, ra);
    }
    m_ctx->PopAxisAlignedClip();

    m_ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
    m_ctx = nullptr;
    if (!m_wantIcons.empty()) m_data.RequestIcons(std::move(m_wantIcons), m_iconPx);
    m_wantIcons.clear();
}

// Orbit's card: the account picture and time beside the field, the chips, the bar, and under the
// chips the pinned tiles with "Recent & Shortcuts" (or the Pinned, Recent and Tools views, or
// All apps). `area` spans the card's full height.
int Launcher::ChipIndex() const {
    return std::clamp(m_query.empty() ? m_orbitTab : OrbitScopeOf(m_query), 0, 3);
}

void Launcher::DrawOrbitHome(const D2D1_RECT_F& area, float al) {
    if (al <= 0.01f) return;
    const OrbitGeo g = MakeOrbitGeo(area.left, area.bottom);
    const auto hovered = [&](Part part, int index) { return m_hoverPart == part && m_hoverIndex == index; };
    const auto squash = [&](const D2D1_RECT_F& rc, Part part, int index) {  // the haptic press, about the centre
        const float k = TapScale(part, index);
        const float dx = (rc.right - rc.left) * (1.f - k) / 2.f, dy = (rc.bottom - rc.top) * (1.f - k) / 2.f;
        return D2D1_RECT_F{rc.left + dx, rc.top + dy, rc.right - dx, rc.bottom - dy};
    };
    const auto card = [&](const D2D1_RECT_F& rc, float r, float fill, float rim) {
        m_solid->SetColor(White(fill * al));
        m_ctx->FillRoundedRectangle(Theme::Round({rc, r, r}), m_solid.Get());
        m_solid->SetColor(White(rim * al));
        m_ctx->DrawRoundedRectangle(Theme::Round({{rc.left + 0.5f, rc.top + 0.5f, rc.right - 0.5f, rc.bottom - 0.5f}, r, r}), m_solid.Get(), 1.f);
    };

    const auto mark = [&](const D2D1_RECT_F& rc, float r, float) {  // where you are: a frosted lift with a bright rim
        card(rc, r, 0.10f, 0.28f);
    };

    if (!(m_query.empty() && m_orbitAll)) {  // widgets the way a phone's home screen starts: clock, weather, what is playing
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t day[64]{}, clock[32]{};
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, m_hasWx ? L"dddd d MMM" : L"d MMMM yyyy", day, 64, nullptr);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS | TIME_NOTIMEMARKER, &st, nullptr, clock, 32);
        const auto put = [&](const std::wstring& t, IDWriteTextFormat* f, const D2D1_RECT_F& rc, float opacity) {
            m_solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, opacity * al));
            L10n::DrawText(m_ctx, t.c_str(), static_cast<UINT32>(t.size()), f, rc, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        };
        const auto paint = [&](const D2D1_RECT_F& rc, UINT32 from, UINT32 to) {  // a coloured widget
            const D2D1_GRADIENT_STOP stops[2] = {{0.f, D2D1::ColorF(from, al)}, {1.f, D2D1::ColorF(to, al)}};
            ComPtr<ID2D1GradientStopCollection> ramp;
            ComPtr<ID2D1LinearGradientBrush> wash;
            if (SUCCEEDED(m_ctx->CreateGradientStopCollection(stops, 2, &ramp)) &&
                SUCCEEDED(m_ctx->CreateLinearGradientBrush(
                    D2D1::LinearGradientBrushProperties({rc.left, rc.top}, {rc.right, rc.bottom}), ramp.Get(), &wash)))
                m_ctx->FillRoundedRectangle(Theme::Round({rc, 22.f, 22.f}), wash.Get());
        };
        paint(g.time, 0x5457E8, 0x9A46D6);
        put(m_user.substr(0, m_user.find(L' ')), m_fmtSub.Get(), {g.time.left + 14.f, g.time.top + 10.f, g.avatar.left - 4.f, g.time.top + 28.f}, 0.85f);
        put(clock, m_fmtWidget.Get(), {g.time.left + 13.f, g.time.top + 24.f, g.time.right - 8.f, g.time.top + 66.f}, 1.f);
        put(day, m_fmtSub.Get(), {g.time.left + 14.f, g.time.top + 62.f, g.time.right - 8.f, g.time.bottom - 4.f}, 0.85f);

        paint(g.day, 0x1E7BEA, 0x4CC3EE);
        const D2D1_RECT_F& w = g.day;
        if (m_hasWx) {
            put(m_wx.place, m_fmtSub.Get(), {w.left + 14.f, w.top + 10.f, w.right - 10.f, w.top + 28.f}, 0.85f);
            put(std::to_wstring(m_wx.temp) + L"\u00B0", m_fmtWidget.Get(), {w.left + 13.f, w.top + 24.f, w.right - 8.f, w.top + 66.f}, 1.f);
            put(m_wx.text, m_fmtSub.Get(), {w.left + 14.f, w.top + 62.f, w.right - 8.f, w.bottom - 4.f}, 0.9f);
        } else {  // no forecast: a calendar page
            wchar_t weekday[64]{}, month[64]{};
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"dddd", weekday, 64, nullptr);
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"MMMM", month, 64, nullptr);
            put(weekday, m_fmtSub.Get(), {w.left + 14.f, w.top + 10.f, w.right - 10.f, w.top + 28.f}, 0.85f);
            put(std::to_wstring(st.wDay), m_fmtWidget.Get(), {w.left + 13.f, w.top + 24.f, w.right - 8.f, w.top + 66.f}, 1.f);
            put(month, m_fmtSub.Get(), {w.left + 14.f, w.top + 62.f, w.right - 8.f, w.bottom - 4.f}, 0.9f);
        }

        paint(g.now, 0xD83E74, 0xEE8438);
        const D2D1_RECT_F& n = g.now;
        DrawGlyph(0xE8D6, m_fmtGlyph.Get(), {n.left + 8.f, n.top + 14.f, n.left + 42.f, n.bottom - 14.f}, al);
        if (m_np.hasSession) {
            put(m_np.title, m_fmtTitle.Get(), {n.left + 48.f, n.top + 13.f, n.right - 120.f, n.top + 33.f}, 1.f);
            put(m_np.artist, m_fmtSub.Get(), {n.left + 48.f, n.top + 33.f, n.right - 120.f, n.bottom - 8.f}, 0.82f);
            for (const Hit& h : m_hits) {
                if (h.part != Part::Player) continue;
                const D2D1_RECT_F b = squash(h.rc, h.part, h.index);
                if (hovered(h.part, h.index) || h.index == 1) {
                    m_solid->SetColor(D2D1::ColorF(1.f, 1.f, 1.f, (hovered(h.part, h.index) ? 0.32f : 0.2f) * al));
                    m_ctx->FillEllipse({{Cx(b), Cy(b)}, 17.f, 17.f}, m_solid.Get());
                }
                const wchar_t glyph = h.index == 0 ? 0xE892 : h.index == 2 ? 0xE893 : m_np.playing ? 0xE769 : 0xE768;
                DrawGlyph(glyph, m_fmtGlyph.Get(), b, al);
            }
        } else {
            put(L10n::Tr(L"Not playing"), m_fmtTitle.Get(), {n.left + 48.f, n.top + 21.f, n.right - 12.f, n.bottom - 10.f}, 0.9f);
        }
        const D2D1_RECT_F pic = g.avatar;
        const float cx = Cx(pic), cy = Cy(pic), r = (pic.right - pic.left) / 2.f;
        ID2D1Bitmap1* bmp = m_userPic.empty() ? nullptr : IconFor(m_userPic);
        ComPtr<ID2D1BitmapBrush> brush;
        if (bmp && SUCCEEDED(m_ctx->CreateBitmapBrush(bmp, &brush))) {
            const D2D1_SIZE_F sz = bmp->GetSize();
            brush->SetTransform(L10n::Upright(D2D1::Matrix3x2F::Scale(2.f * r / sz.width, 2.f * r / sz.height) *
                                                  D2D1::Matrix3x2F::Translation(pic.left, pic.top), cx));
            brush->SetOpacity(al);
            m_ctx->FillEllipse({{cx, cy}, r, r}, brush.Get());
        }
        m_solid->SetColor(White((hovered(Part::User, 0) ? 0.9f : 0.4f) * al));
        m_ctx->DrawEllipse({{cx, cy}, r + 0.5f, r + 0.5f}, m_solid.Get(), 1.2f);
    }

    // the bar along the bottom
    m_solid->SetColor(White(0.08f * al));
    m_ctx->FillRectangle({g.L + 4.f, g.bar.top - 3.f, g.R - 4.f, g.bar.top - 2.f}, m_solid.Get());
    for (const Hit& h : m_hits) {
        wchar_t glyph = 0;
        if (h.part == Part::Power) glyph = kGlyphPower;
        else if (h.part == Part::PowerAct) glyph = h.index == 1 ? 0xE708 : 0xE72E;  // Sleep (moon), Lock
        else if (h.part == Part::SettingsBtn) glyph = kGlyphSettings;
        const D2D1_RECT_F hr = squash(h.rc, h.part, h.index);
        if (glyph) {
            if (hovered(h.part, h.index)) mark(hr, 10.f, 0.22f);
            DrawGlyph(glyph, m_fmtGlyph.Get(), hr, 0.9f * al);
        } else if ((h.part == Part::Chip && h.index == 0) || h.part == Part::BackBtn) {
            if (hovered(h.part, h.index)) mark(hr, 10.f, 0.22f);
            DrawText(h.part == Part::BackBtn ? L"\u2039  Back" : L"Show all apps  \u203A", m_fmtLabel.Get(), hr, 0.8f * al);
        }
    }

    // from here on it is the page: it slides and fades in when you move between views
    D2D1_MATRIX_3X2_F still;
    m_ctx->GetTransform(&still);
    const auto slidePage = [&] {
        al *= SwapAlpha();
        m_ctx->SetTransform(D2D1::Matrix3x2F::Translation(SwapShift(), 0.f) * still);
    };
    if (m_query.empty() && m_orbitAll) {  // All apps: a title row, then an A-Z list with letter marks
        slidePage();
        const float listT = g.T + kOrbitAllListT, listB = listT + kOrbitAllListH, titleT = g.T + kOrbitHeadT;
        int count = 0;
        for (const AppEntry& e : m_apps) count += e.id.empty() ? 0 : 1;
        DrawText(L"All apps", m_fmtTitle.Get(), {g.L + 2.f, titleT, g.R - 90.f, titleT + 30.f}, 0.95f * al);
        DrawText(std::to_wstring(count) + L" apps", m_fmtSub.Get(), {g.R - 70.f, titleT + 2.f, g.R, titleT + 30.f}, 0.5f * al);
        m_solid->SetColor(White(0.07f * al));
        m_ctx->FillRectangle({g.L, listT - 1.f, g.R, listT}, m_solid.Get());
        const OrbitAllLayout& lay = LayoutOrbitAll(m_apps);
        const float gx = g.L, gy = listT + 4.f - m_scroll.value, cellW = kOrbitAllGridW / kOrbitAllCols;
        m_ctx->PushAxisAlignedClip({area.left, listT, g.R - kOrbitAllRailW, listB}, D2D1_ANTIALIAS_MODE_ALIASED);
        int current = 0;  // the section at the top of the view, lit on the rail
        for (int k = 0; k < 27; ++k) {
            if (lay.letterY[k] < 0.f) continue;
            if (lay.letterY[k] <= m_scroll.value + 2.f) current = k;
            const float y = gy + lay.letterY[k];
            if (y + kOrbitAllSecH < listT || y > listB) continue;
            const wchar_t l[2] = {k == 0 ? L'#' : static_cast<wchar_t>(L'A' + k - 1), 0};
            const D2D1_RECT_F tag{gx + 2.f, y + 7.f, gx + 24.f, y + 25.f};
            m_solid->SetColor(Theme::Accent(0.22f * al));
            m_ctx->FillRoundedRectangle(Theme::Round({tag, 6.f, 6.f}), m_solid.Get());
            m_solid->SetColor(Theme::Accent(al));
            L10n::DrawText(m_ctx, l, 1, m_fmtRail.Get(), tag, m_solid.Get());
            m_solid->SetColor(White(0.07f * al));
            m_ctx->FillRectangle({tag.right + 8.f, y + 15.5f, gx + kOrbitAllGridW - 4.f, y + 16.5f}, m_solid.Get());
        }
        for (const auto& c : lay.cells) {
            const float y = gy + c.y;
            if (y + kOrbitAllCellH < listT || y > listB) continue;
            const AppEntry& app = m_apps[c.app];
            const D2D1_RECT_F cell = squash({gx + c.x + 2.f, y + 2.f, gx + c.x + cellW - 2.f, y + kOrbitAllCellH - 2.f}, Part::AllApp, c.app);
            if (hovered(Part::AllApp, c.app)) mark(cell, 10.f, 0.22f);
            const float cx = (cell.left + cell.right) / 2.f;
            DrawIcon(L"app:" + app.id, {cx - 14.f, cell.top + 6.f, cx + 14.f, cell.top + 34.f}, al);
            DrawText(app.name, m_fmtLabel.Get(), {cell.left + 3.f, cell.top + 38.f, cell.right - 3.f, cell.top + 55.f}, 0.88f * al);
        }
        m_ctx->PopAxisAlignedClip();
        for (const Hit& h : m_hits) {  // the A-Z rail
            if (h.part != Part::PageDot || h.index < 0 || h.index > 26) continue;
            const int k = h.index;
            const wchar_t l[2] = {k == 0 ? L'#' : static_cast<wchar_t>(L'A' + k - 1), 0};
            const bool has = lay.letterY[k] >= 0.f, on = k == current;
            if (on) {
                m_solid->SetColor(Theme::Accent(0.9f * al));
                m_ctx->FillEllipse(D2D1::Ellipse({Cx(h.rc), Cy(h.rc)}, 6.5f, 6.5f), m_solid.Get());
            }
            m_solid->SetColor(on ? White(al) : White((has ? (hovered(Part::PageDot, k) ? 0.95f : 0.6f) : 0.2f) * al));
            L10n::DrawText(m_ctx, l, 1, m_fmtRail.Get(), h.rc, m_solid.Get());
        }
        m_ctx->SetTransform(still);
        return;
    }

    // the chips: home views while the field is empty, search scopes while typing
    D2D1_RECT_F chips[4]{};
    for (const Hit& h : m_hits) {
        if (h.part != Part::Category || h.index < 0 || h.index > 3) continue;
        chips[h.index] = squash(h.rc, Part::Category, h.index);
        const float r = (chips[h.index].bottom - chips[h.index].top) / 2.f;
        card(chips[h.index], r, hovered(Part::Category, h.index) ? 0.12f : 0.05f, 0.f);
    }
    {  // the selection is one pill that glides between them
        const float at = std::clamp(m_chip.value, 0.f, 3.f);
        const int i = std::min(static_cast<int>(at), 2);
        const float f = at - i;
        const D2D1_RECT_F &from = chips[i], &to = chips[i + 1];
        const D2D1_RECT_F pill{from.left + (to.left - from.left) * f, from.top, from.right + (to.right - from.right) * f,
                               from.bottom};
        if (pill.right > pill.left) {
            const float r = (pill.bottom - pill.top) / 2.f;
            m_solid->SetColor(White(0.92f * al));
            m_ctx->FillRoundedRectangle(Theme::Round({pill, r, r}), m_solid.Get());
        }
    }
    const int scope = OrbitScopeOf(m_query);
    for (const Hit& h : m_hits) {
        if (h.part != Part::Category || h.index < 0 || h.index > 3) continue;
        const bool on = m_query.empty() ? m_orbitTab == h.index : scope == h.index;
        const wchar_t* name = L10n::Tr(m_query.empty() ? kOrbitTabs[h.index] : kOrbitScopeNames[h.index]);
        m_solid->SetColor(on ? Theme::Card(al) : White(0.72f * al));
        L10n::DrawText(m_ctx, name, static_cast<UINT32>(wcslen(name)), m_fmtLabel.Get(), chips[h.index], m_solid.Get());
    }
    if (!m_query.empty()) return;
    slidePage();

    // pinned tiles: an icon over its name on a soft glass card
    int shown = 0;
    for (const Hit& h : m_hits) {
        if (h.part != Part::Pin || h.index >= static_cast<int>(m_pins.size())) continue;
        const AppEntry* app = FindApp(m_pins[h.index]);
        if (!app) continue;
        ++shown;
        const bool hot = hovered(Part::Pin, h.index);
        const D2D1_RECT_F tr = squash(h.rc, Part::Pin, h.index);
        const float k = TapScale(Part::Pin, h.index);
        const float cx = Cx(tr), cy = Cy(h.rc);
        const auto at = [&](float y) { return cy + (y - cy) * k; };  // the content squashes with its tile
        // a soft rounded square behind the icon, so every app reads like a phone's
        const D2D1_RECT_F well{cx - 26.f * k, at(h.rc.top + 2.f), cx + 26.f * k, at(h.rc.top + 54.f)};
        if (hot) mark(well, 16.f, 0.30f);
        DrawIcon(L"app:" + app->id, {cx - 20.f * k, at(h.rc.top + 9.f), cx + 20.f * k, at(h.rc.top + 49.f)}, al);
        DrawText(app->name, m_fmtLabel.Get(), {tr.left + 2.f, at(h.rc.top + 56.f), tr.right - 2.f, at(h.rc.top + 72.f)}, 0.95f * al);
    }
    if (!shown && m_orbitTab <= 1 && !m_apps.empty())
        DrawText(L"Right-click an app in All apps to pin it here", m_fmtLabel.Get(),
                 {g.L, g.body.top + 88.f, g.R, g.body.top + 108.f}, 0.5f * al);

    // Recent & Shortcuts: a card under the tiles, or the whole body in the Recent view
    if (m_orbitTab == 0 || m_orbitTab == 2) {
        const float top = m_orbitTab == 0 ? g.body.top + kOrbitGridH + 8.f : g.body.top;
        int rows = 0;
        for (const Hit& h : m_hits) rows += h.part == Part::Recent ? 1 : 0;
        const D2D1_RECT_F box{g.L, top, g.R, m_orbitTab == 0 ? g.body.bottom : top + 36.f + std::max(rows, 1) * kOrbitRecentRowH + 6.f};
        m_solid->SetColor(White(0.08f * al));
        m_ctx->FillRectangle({box.left + 4.f, top, box.right - 4.f, top + 1.f}, m_solid.Get());
        DrawText(m_orbitTab == 0 ? L"Recent & Shortcuts" : L"Recent", m_fmtHeader.Get(), {box.left + 12.f, top + 6.f, box.right - 12.f, top + 28.f}, 0.75f * al);
        for (const Hit& h : m_hits) {
            if (h.part != Part::Recent || h.index >= static_cast<int>(m_recent.size())) continue;
            const FileEntry& f = m_recent[h.index];
            if (hovered(Part::Recent, h.index)) {
                mark(squash(h.rc, Part::Recent, h.index), 8.f, 0.22f);
            }
            DrawIcon(f.path, {h.rc.left + 8.f, h.rc.top + 7.f, h.rc.left + 32.f, h.rc.top + 31.f}, al);
            DrawText(f.name, m_fmtTitle.Get(), {h.rc.left + 40.f, h.rc.top + 2.f, h.rc.right - 8.f, h.rc.top + 20.f}, al);
            DrawText(f.folder, m_fmtSub.Get(), {h.rc.left + 40.f, h.rc.top + 19.f, h.rc.right - 8.f, h.rc.bottom - 1.f}, 0.5f * al);
        }
        if (!rows) DrawText(L"Nothing opened recently", m_fmtLabel.Get(), {box.left, top + 44.f, box.right, top + 66.f}, 0.45f * al);
    }

    if (m_orbitTab == 3) {  // tools: a big glyph over its name
        static const wchar_t* const kTools[] = {L"Text Extractor", L"Color Picker", L"Clipboard",      L"Windows Settings",
                                              L"Teleprompter",   L"Camera Mirror", L"Listening Room", L"Record Screen"};
        static const wchar_t kToolGlyph[] = {0xE8A9, 0xE790, 0xE77F, 0xE713, 0xE8BD, 0xE722, 0xE8D6, 0xE714};
        for (const Hit& h : m_hits) {
            if (h.part != Part::Tool || h.index < 0 || h.index > 7) continue;
            const bool hot = hovered(Part::Tool, h.index);
            const D2D1_RECT_F tr = squash(h.rc, Part::Tool, h.index);
            card(tr, 12.f, 0.045f, 0.07f);
            if (hot) mark(tr, 12.f, 0.22f);
            DrawGlyph(kToolGlyph[h.index], m_fmtGlyphBig.Get(), {tr.left, tr.top + 10.f, tr.right, tr.top + 44.f}, 0.9f * al);
            DrawText(kTools[h.index], m_fmtLabel.Get(), {tr.left + 6.f, tr.top + 50.f, tr.right - 6.f, tr.top + 70.f}, 0.9f * al);
        }
    }
    m_ctx->SetTransform(still);
}

// The Bento rail on the right of the app grid: date, recent files, tool tiles, power.
void Launcher::DrawRail(float a) {
    const float rx = RailX(), rw = 300.f;
    {  // a quiet status pill: today's date and the time
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t date[64] = L"", time[32] = L"";
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"ddd d MMM", date, 64, nullptr);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, time, 32);
        const D2D1_RECT_F pill{rx, 34.f, rx + rw, 68.f};
        m_solid->SetColor(White(0.07f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({pill, 17.f, 17.f}), m_solid.Get());
        DrawText(std::wstring(date) + L"   \u00B7   " + time, m_fmtSub.Get(), {pill.left, pill.top + 8.f, pill.right, pill.bottom}, 0.85f * a);
    }
    DrawText(L"Recent", m_fmtHeader.Get(), {rx, 88.f, rx + rw, 112.f}, 0.6f * a);
    const auto hovered = [&](Part p, int i) { return m_hoverPart == p && m_hoverIndex == i; };
    for (const Hit& h : m_hits) {
        if (h.part == Part::Recent && h.index < static_cast<int>(m_recent.size())) {
            const FileEntry& f = m_recent[h.index];
            m_solid->SetColor(White((hovered(Part::Recent, h.index) ? 0.12f : 0.05f) * a));
            m_ctx->FillRoundedRectangle(Theme::Round({h.rc, 10.f, 10.f}), m_solid.Get());
            DrawIcon(f.path, {h.rc.left + 8.f, h.rc.top + 6.f, h.rc.left + 44.f, h.rc.top + 42.f}, a);
            DrawText(f.name, m_fmtTitle.Get(), {h.rc.left + 54.f, h.rc.top + 6.f, h.rc.right - 8.f, h.rc.top + 26.f}, a);
            DrawText(f.folder, m_fmtSub.Get(), {h.rc.left + 54.f, h.rc.top + 26.f, h.rc.right - 8.f, h.rc.bottom - 2.f}, 0.5f * a);
        } else if (h.part == Part::Tool) {
            static const wchar_t* const kTools[] = {L"Text Extractor", L"Color Picker", L"Clipboard", L"Settings"};
            static const wchar_t kToolGlyph[] = {0xE8A9, 0xE790, 0xE77F, 0xE713};
            m_solid->SetColor(White((hovered(Part::Tool, h.index) ? 0.14f : 0.07f) * a));
            m_ctx->FillRoundedRectangle(Theme::Round({h.rc, 12.f, 12.f}), m_solid.Get());
            m_solid->SetColor(Theme::Rim(a));
            m_ctx->DrawRoundedRectangle(Theme::Round({h.rc, 12.f, 12.f}), m_solid.Get(), 1.f);
            DrawGlyph(kToolGlyph[h.index], m_fmtGlyph.Get(), {h.rc.left + 10.f, h.rc.top + 8.f, h.rc.left + 36.f, h.rc.top + 32.f}, 0.9f * a);
            DrawText(kTools[h.index], m_fmtSub.Get(), {h.rc.left + 12.f, h.rc.top + 36.f, h.rc.right - 6.f, h.rc.bottom - 4.f}, 0.9f * a);
        } else if (h.part == Part::PowerAct) {
            static const wchar_t kPowerGlyph[] = {0xE72E, 0xE708, 0xE823, 0xE777, 0xE7E8};  // lock, moon, clock, restart, power
            const bool hov = hovered(Part::PowerAct, h.index);
            m_solid->SetColor(h.index == 4 && hov ? D2D1::ColorF(0.9f, 0.22f, 0.2f, 0.85f * a) : White((hov ? 0.14f : 0.06f) * a));
            m_ctx->FillRoundedRectangle(Theme::Round({h.rc, 10.f, 10.f}), m_solid.Get());
            DrawGlyph(kPowerGlyph[h.index], m_fmtGlyph.Get(), h.rc, 0.9f * a);
        }
    }
    if (m_recent.empty()) DrawText(L"No recent files", m_fmtSub.Get(), {rx, 130.f, rx + rw, 150.f}, 0.45f * a);
    DrawText(L"Tools", m_fmtHeader.Get(), {rx, 118.f + 4 * 52.f + 14.f, rx + rw, 118.f + 4 * 52.f + 38.f}, 0.6f * a);
    DrawText(L"Power", m_fmtHeader.Get(), {rx, m_lpH - 28.f - 48.f - 30.f, rx + rw, m_lpH - 28.f - 48.f - 6.f}, 0.6f * a);
}

void Launcher::RenderLp() {
    if (SpotMode()) {
        RenderSpot();
        return;
    }
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    const bool shaderGlass = m_renderer.HasGlass();
    const bool spotlight = false;
    if (shaderGlass && !spotlight) {
        ID3D11ShaderResourceView* srv = m_backdrop->Srv(m_bdTarget);
        GlassParams gp{};
        gp.cx = (m_cardX + m_lpW / 2) * s;  // the floating card
        gp.cy = (m_cardY + m_lpH / 2) * s;
        gp.hw = m_lpW / 2 * s;
        gp.hh = m_lpH / 2 * s;
        gp.radius = 30.f * s;
        gp.scale = s;
        gp.refraction = 0.f;
        gp.blurLod = 4.6f * std::max(m_settings.frost, 0.7f) * std::sqrt(s) * m_settings.launcherBackdropBlur;
        gp.darkness = std::min(1.f, m_settings.darkness + m_settings.launcherBackdropDim);
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = 1.f;
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = std::round(m_winW * s);
        gp.canvasH = std::round(m_winH * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, srv);
    }
    m_ctx = m_renderer.BeginDraw(m_dpi, !(shaderGlass && !spotlight));
    if (!m_ctx) return;
    if (m_resGen != m_renderer.Generation()) {
        m_resGen = m_renderer.Generation();
        m_solid.Reset();
        m_ctx->CreateSolidColorBrush(White(1.f), &m_solid);
        for (auto it = m_icons.begin(); it != m_icons.end();) it = it->second.bmp ? m_icons.erase(it) : std::next(it);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    BuildHits();
    // zooms in from slightly larger as it opens (and back out as it closes)
    const float zoom = 1.f + 0.08f * (1.f - std::min(m_open.value, 1.f));
    const D2D1::Matrix3x2F base =
        D2D1::Matrix3x2F::ReinterpretBaseType(&static_cast<const D2D1_MATRIX_3X2_F&>(
            L10n::Local(D2D1::Matrix3x2F::Scale(zoom, zoom, {m_lpW / 2, m_lpH / 2}), m_lpW) *
            D2D1::Matrix3x2F::Translation(m_cardX, m_cardY)))[0];
    m_ctx->SetTransform(base);
    {  // the floating card: a light tint over the glass (solid without glass) and a rim
        const D2D1_ROUNDED_RECT card{{0.f, 0.f, m_lpW, m_lpH}, 30.f, 30.f};
        m_solid->SetColor(Theme::Card((shaderGlass ? 0.32f : 0.95f) * a));
        m_ctx->FillRoundedRectangle(Theme::Round(card), m_solid.Get());
        m_solid->SetColor(Theme::Rim(a));
        m_ctx->DrawRoundedRectangle(Theme::Round({{0.5f, 0.5f, m_lpW - 0.5f, m_lpH - 0.5f}, 30.f, 30.f}), m_solid.Get(), 1.f);
    }
    m_ctx->PushAxisAlignedClip({2.f, 2.f, m_lpW - 2.f, m_lpH - 2.f}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);  // pages slide inside it

    // search field: a small capsule at the top centre
    const D2D1_RECT_F sr{32.f, 30.f, 32.f + 380.f, 72.f};
    m_solid->SetColor(White(0.12f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({sr, 18.f, 18.f}), m_solid.Get());
    m_solid->SetColor(White(0.16f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({sr, 18.f, 18.f}), m_solid.Get(), 1.f);
    DrawGlyph(kGlyphSearch, m_fmtGlyph.Get(), {sr.left + 10.f, sr.top, sr.left + 38.f, sr.bottom}, a * 0.7f);
    const D2D1_RECT_F tr{sr.left + 40.f, sr.top, sr.right - 14.f, sr.bottom};
    const bool focused = GetForegroundWindow() == m_hwnd;
    if (m_query.empty()) {
        DrawText(L"Search", m_fmtSearch.Get(), tr, a * 0.5f);
        if (m_caretOn && focused) {
            m_solid->SetColor(White(0.9f * a));
            m_ctx->FillRectangle({tr.left + 1.f, Cy(tr) - 10.f, tr.left + 2.5f, Cy(tr) + 10.f}, m_solid.Get());
        }
    } else {
        float tw = 0.f;
        ComPtr<IDWriteTextLayout> layout;
        if (SUCCEEDED(m_renderer.DWrite()->CreateTextLayout(m_query.c_str(), static_cast<UINT32>(m_query.size()),
                                                            m_fmtSearch.Get(), 5000.f, 40.f, &layout))) {
            DWRITE_TEXT_METRICS tm{};
            layout->GetMetrics(&tm);
            tw = tm.widthIncludingTrailingWhitespace;
        }
        const float shift = std::max(0.f, tw - (tr.right - tr.left - 4.f));
        m_ctx->PushAxisAlignedClip(tr, D2D1_ANTIALIAS_MODE_ALIASED);
        if (m_selectAll) {
            m_solid->SetColor(D2D1::ColorF(m_settings.accent[0], m_settings.accent[1], m_settings.accent[2], 0.45f * a));
            m_ctx->FillRectangle({tr.left - shift, Cy(tr) - 11.f, tr.left - shift + tw, Cy(tr) + 11.f}, m_solid.Get());
        }
        DrawText(m_query, m_fmtSearch.Get(), Offset({tr.left, tr.top, tr.left + 5000.f, tr.bottom}, -shift, 0), a);
        m_ctx->PopAxisAlignedClip();
        if (m_caretOn && !m_selectAll && focused) {
            const float cx = tr.left + tw - shift + 1.f;
            m_solid->SetColor(White(0.9f * a));
            m_ctx->FillRectangle({cx, Cy(tr) - 10.f, cx + 1.5f, Cy(tr) + 10.f}, m_solid.Get());
        }
    }

    const float gridA = (spotlight || m_openFolder >= 0) ? 0.f : a * (1.f - std::clamp(m_search.value, 0.f, 1.f));
    if (gridA > 0.005f) {
        float left, top, cw, ch;
        LpGrid(left, top, cw, ch);
        const int per = LpCols() * LpRows(), pages = LpPages();
        const float icon = std::clamp(std::min(72.f, ch - 34.f) * m_settings.launcherIconScale, 24.f, ch - 28.f);
        // hover: a soft rounded glow behind the app
        if (m_hlA.value > 0.01f && m_query.empty()) {
            m_solid->SetColor(White(0.09f * std::min(m_hlA.value, 1.f) * gridA));
            m_ctx->FillRoundedRectangle(Theme::Round({{m_hlX.value - m_hlW.value / 2, m_hlY.value - m_hlH.value / 2,
                                          m_hlX.value + m_hlW.value / 2, m_hlY.value + m_hlH.value / 2},
                                         18.f, 18.f}),
                                        m_solid.Get());
        }
        for (const Hit& h : m_hits) {  // category tabs: plain labels, the chosen one underlined
            if (h.part != Part::Category) continue;
            const bool on = h.index == m_lpCat;
            const bool hover = m_hoverPart == Part::Category && m_hoverIndex == h.index;
            DrawText(kCategories[h.index], m_fmtLabel.Get(), {h.rc.left, h.rc.top + 4.f, h.rc.right, h.rc.bottom},
                     (on ? 1.f : hover ? 0.85f : 0.6f) * gridA);
            if (on) {
                const float ux = h.rc.left + 10.f, uw = h.rc.right - h.rc.left - 20.f;
                if (m_tabUW.value <= 0.f) {
                    m_tabUX.SetImmediate(ux);
                    m_tabUW.SetImmediate(uw);
                }
                m_tabUX.target = ux;
                m_tabUW.target = uw;
            }
        }
        m_solid->SetColor(Theme::Accent(gridA));  // the underline glides between tabs
        m_ctx->FillRectangle({m_tabUX.value, 112.f, m_tabUX.value + m_tabUW.value, 114.f}, m_solid.Get());
        m_solid->SetColor(White(0.08f * gridA));
        m_ctx->FillRectangle({32.f, 114.f, m_lpW - 28.f, 115.f}, m_solid.Get());
        DrawRail(gridA);
        // the grid's own slot: pages slide inside it, never under the rail
        m_ctx->PushAxisAlignedClip({left - 6.f, 118.f, GridRight() + 6.f, m_lpH - 20.f}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
        if (m_lpOrder.empty()) {
            DrawText(m_lpCat == 1 ? L"Right-click any app in All apps to pin it here" : L"No apps in this group",
                     m_fmtLabel.Get(), {0.f, m_lpH / 2 - 12.f, m_lpW, m_lpH / 2 + 12.f}, 0.55f * gridA);
        }
        const int first = std::max(0, static_cast<int>(std::floor(m_page.value)));
        for (int pg = first; pg <= first + 1 && pg < pages; ++pg) {  // at most two pages are ever on screen
            const float pageW = GridRight() - 32.f + 40.f;
            const float dx = (pg - m_page.value) * pageW;
            if (dx <= -pageW || dx >= pageW) continue;
            for (int k = 0; k < per; ++k) {
                const int at = pg * per + k;
                if (at >= static_cast<int>(m_lpOrder.size())) break;
                const int item = m_lpOrder[at];
                const float x = dx + left + (k % LpCols()) * cw, y = top + (k / LpCols()) * ch;
                const float cx = x + cw / 2;
                const float iy = y + (ch - icon - 26.f) / 2;
                if (item >= 0) {
                    const AppEntry& app = m_apps[item];
                    // entrance wave: icons scale 0.88 -> 1 and fade in, rippling out from the centre ~10 ms per step
                    float wave = 1.f;
                    if (m_lpOpenAt.QuadPart && pg == first) {
                        LARGE_INTEGER nowT;
                        QueryPerformanceCounter(&nowT);
                        const float since = static_cast<float>(nowT.QuadPart - m_lpOpenAt.QuadPart) / static_cast<float>(m_freq.QuadPart);
                        const float dist = std::hypot(cx - dx - (32.f + GridRight()) / 2, iy + icon / 2 - m_lpH / 2) / std::max(cw, 1.f);
                        const float t = std::clamp((since - dist * 0.010f * 4.f) / 0.22f, 0.f, 1.f);
                        wave = 1.f - (1.f - t) * (1.f - t) * (1.f - t);  // ease-out cubic
                    }
                    const float is = icon * (0.88f + 0.12f * wave);
                    const float icy = iy + icon / 2;
                    DrawIcon(L"app:" + app.id, {cx - is / 2, icy - is / 2, cx + is / 2, icy + is / 2}, gridA * wave);
                    DrawText(app.name, m_fmtLabel.Get(), {x + 8.f, iy + icon + 6.f, x + cw - 8.f, iy + icon + 24.f}, gridA * 0.95f * wave);
                } else {
                    const int folderIndex = -item - 1;
                    if (folderIndex < 0 || folderIndex >= static_cast<int>(m_folders.size())) continue;
                    const D2D1_RECT_F tile{cx - 31.f, iy + 1.f, cx + 31.f, iy + 63.f};
                    m_solid->SetColor(Theme::Card(0.58f * gridA));
                    m_ctx->FillRoundedRectangle(Theme::Round({tile, 13.f, 13.f}), m_solid.Get());
                    m_solid->SetColor(White(0.16f * gridA));
                    m_ctx->DrawRoundedRectangle(Theme::Round({tile, 13.f, 13.f}), m_solid.Get(), 1.f);
                    const auto& folder = m_folders[folderIndex];
                    for (size_t mini = 0; mini < folder.apps.size() && mini < 4; ++mini) {
                        for (const AppEntry& member : m_apps) if (member.id == folder.apps[mini]) {
                            const float mx = tile.left + 19.f + (mini % 2) * 26.f;
                            const float my = tile.top + 19.f + (mini / 2) * 25.f;
                            DrawIcon(L"app:" + member.id, {mx - 9.f, my - 9.f, mx + 9.f, my + 9.f}, gridA);
                            break;
                        }
                    }
                    DrawText(folder.name, m_fmtLabel.Get(), {x + 8.f, tile.bottom + 6.f, x + cw - 8.f, tile.bottom + 24.f}, gridA * 0.95f);
                }
            }
        }
        m_ctx->PopAxisAlignedClip();
        if (pages > 1) {  // page dots
            const float y = m_lpH - 40.f, x0 = (32.f + GridRight()) / 2 - (pages - 1) * 9.f;
            for (int i = 0; i < pages; ++i) {
                const float on = std::clamp(1.f - std::fabs(m_page.value - i), 0.f, 1.f);
                m_solid->SetColor(White((0.32f + 0.6f * on) * gridA));
                m_ctx->FillEllipse({{x0 + i * 18.f, y}, 3.6f, 3.6f}, m_solid.Get());
            }
        }
        if (m_apps.empty()) DrawText(L"Loading apps…", m_fmtSub.Get(), {m_lpW / 2 - 80.f, m_lpH / 2 - 10.f, m_lpW / 2 + 80.f, m_lpH / 2 + 10.f}, gridA * 0.6f);
    }

    // search results: a frosted column under the field
    const float res = a * std::clamp(m_search.value, 0.f, 1.f);
    const D2D1_POINT_2F o = LpColumn();
    if (res > 0.005f && !m_results.empty()) {
        const bool splitPreview = m_sel >= 0 && m_sel < static_cast<int>(m_results.size()) &&
                                  m_results[m_sel].kind == Kind::File && m_results[m_sel].target == m_qlPath &&
                                  m_qlA.value > 0.005f;
        const float resultW = splitPreview ? 338.f : kPanelW - 12.f;
        const float bottom = kTop + m_results.size() * kRowH + 10.f;
        m_ctx->SetTransform(D2D1::Matrix3x2F::Translation(o.x, o.y) * base);
        m_solid->SetColor(D2D1::ColorF(0.08f, 0.08f, 0.10f, 0.55f * res));
        m_ctx->FillRoundedRectangle(Theme::Round({{12.f, kTop - 10.f, resultW, bottom}, 20.f, 20.f}), m_solid.Get());
        m_solid->SetColor(White(0.10f * res));
        m_ctx->DrawRoundedRectangle(Theme::Round({{12.f, kTop - 10.f, resultW, bottom}, 20.f, 20.f}), m_solid.Get(), 1.f);
        DrawResults(res, resultW);
        if (splitPreview) DrawLivePreview(res, {resultW + 16.f, kTop - 10.f, kPanelW - 12.f, bottom});
    }
    if (m_openFolder >= 0 && m_query.empty()) DrawFolderCard(a);
    const bool selectedFile = m_sel >= 0 && m_sel < static_cast<int>(m_results.size()) &&
                              m_results[m_sel].kind == Kind::File && m_results[m_sel].target == m_qlPath;
    if (m_qlA.value > 0.005f && !selectedFile) {
        m_ctx->SetTransform(L10n::Frame(D2D1::Matrix3x2F::Translation(o.x, o.y + 60.f), m_lpW) *
                            D2D1::Matrix3x2F::Translation(m_cardX, m_cardY));
        DrawQuickLook(a * std::clamp(m_qlA.value, 0.f, 1.f));
    }

    m_ctx->PopAxisAlignedClip();
    m_ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
    m_ctx = nullptr;
    if (!m_wantIcons.empty()) m_data.RequestIcons(std::move(m_wantIcons), m_iconPx);
    m_wantIcons.clear();
}
