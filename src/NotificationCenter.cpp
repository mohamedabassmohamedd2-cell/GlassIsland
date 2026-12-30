#include "FrameClock.h"
#include "NotificationCenter.h"
#include <shellscalingapi.h>
#include "L10n.h"
#include "Theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <algorithm>
#include <cmath>
#include <sstream>
#include "Log.h"

namespace {
constexpr wchar_t kClass[] = L"GlassIsland.NotificationCenter";
constexpr UINT kMsgStore = WM_APP + 70, kMsgWarm = WM_APP + 71;
constexpr UINT_PTR kTimerRefresh = 1;
constexpr UINT_PTR kTimerHide = 2;

constexpr float kW = 360.f, kM = 36.f, kR = 26.f, kPad = 12.f, kCardR = 18.f, kGapY = 8.f;
constexpr float kCalH = 236.f, kTodayH = 52.f;
constexpr wchar_t kGGear = 0xE713, kGClose = 0xE711, kGLeft = 0xE76B, kGRight = 0xE76C, kGBell = 0xEA8F;

D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light
#define kBlue Theme::Accent()  // follows the wallpaper accent

uint64_t NowFiletime() {
    FILETIME ft;
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

int DaysIn(int y, int m) {
    static const int d[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    const bool leap = (y % 4 == 0 && y % 100 != 0) || y % 400 == 0;
    return m == 2 && leap ? 29 : d[m - 1];
}

int DayOfWeek(int y, int m, int day) {  // 0 = Sunday
    SYSTEMTIME st{};
    st.wYear = static_cast<WORD>(y);
    st.wMonth = static_cast<WORD>(m);
    st.wDay = static_cast<WORD>(day);
    FILETIME ft;
    SystemTimeToFileTime(&st, &ft);
    FileTimeToSystemTime(&ft, &st);
    return st.wDayOfWeek;
}

float CardHeight(const Toast& t) { return t.body.empty() ? 60.f : 80.f; }
constexpr float kCastMs = 340.f, kCastStep = 55.f;  // one card's flight; the gap before the next leaves
constexpr float kLeaveMs = 200.f, kLeaveStep = 35.f, kShiftMs = 220.f;  // a removed card; the gap closing
}  // namespace

NotificationCenter::~NotificationCenter() {
    m_store.Stop();
    if (m_hwnd) DestroyWindow(m_hwnd);
}

bool NotificationCenter::Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop) {
    m_settings = settings;
    m_backdrop = backdrop;
    QueryPerformanceFrequency(&m_freq);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &NotificationCenter::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass,
                             L"GlassIsland Notifications", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
    if (!m_hwnd) return false;
    if (!m_renderer.Init(gpu, m_hwnd, 1, 1)) return false;
    m_renderer.SetNonBlocking(true);

    IDWriteFactory* dw = m_renderer.DWrite();
    auto fmt = [dw](const wchar_t* family, float size, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align, bool wrap,
                    ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                        L"en-us", &out)))
            return;
        out->SetParagraphAlignment(wrap ? DWRITE_PARAGRAPH_ALIGNMENT_NEAR : DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetTextAlignment(align);
        out->SetWordWrapping(wrap ? DWRITE_WORD_WRAPPING_WRAP : DWRITE_WORD_WRAPPING_NO_WRAP);
        DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
        ComPtr<IDWriteInlineObject> sign;
        dw->CreateEllipsisTrimmingSign(out.Get(), &sign);
        out->SetTrimming(&t, sign.Get());
    };
    const auto L = DWRITE_TEXT_ALIGNMENT_LEADING, C = DWRITE_TEXT_ALIGNMENT_CENTER, R = DWRITE_TEXT_ALIGNMENT_TRAILING;
    fmt(L"Segoe UI Variable Display", 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, false, m_fmtHeader);
    fmt(L"Segoe UI Variable Text", 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, false, m_fmtTitle);
    fmt(L"Segoe UI Variable Text", 12.5f, DWRITE_FONT_WEIGHT_NORMAL, L, true, m_fmtBody);
    fmt(L"Segoe UI Variable Text", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, L, false, m_fmtSmall);
    fmt(L"Segoe UI Variable Text", 11.5f, DWRITE_FONT_WEIGHT_NORMAL, R, false, m_fmtSmallR);
    fmt(L"Segoe Fluent Icons", 13.f, DWRITE_FONT_WEIGHT_NORMAL, C, false, m_fmtGlyph);
    fmt(L"Segoe UI Variable Text", 12.5f, DWRITE_FONT_WEIGHT_NORMAL, C, false, m_fmtDay);
    fmt(L"Segoe UI Variable Display", 52.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, C, false, m_fmtClock);

    m_open.Configure(380.f, 2.f * std::sqrt(380.f) * 0.8f, 0.002f);
    m_scroll.Configure(260.f, 2.f * std::sqrt(260.f), 0.2f);
    m_press.Configure(700.f, 2.f * std::sqrt(700.f) * 0.7f, 0.003f);

    // what the user already cleared or dismissed survives restarts
    wchar_t buf[4096]{};
    GetPrivateProfileStringW(L"Notifications", L"ClearedBefore", L"0", buf, 64, m_settings.path.c_str());
    m_clearedBefore = _wcstoui64(buf, nullptr, 10);
    GetPrivateProfileStringW(L"Notifications", L"Dismissed", L"", buf, ARRAYSIZE(buf), m_settings.path.c_str());
    std::wstringstream ss(buf);
    for (std::wstring item; std::getline(ss, item, L',');)
        if (!item.empty()) m_dismissed.insert(_wcstoi64(item.c_str(), nullptr, 10));

    Layout();
    m_store.Start(m_hwnd, kMsgStore);
    return true;
}

void NotificationCenter::ApplySettings(const Settings& settings) {
    m_settings = settings;
    Kick();
}

void NotificationCenter::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void NotificationCenter::OnBackdropUpdated() {
    if (IsShown()) Kick();
}

void NotificationCenter::Kick() {
    if (!m_hwnd || m_animating || !IsWindowVisible(m_hwnd)) return;
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

HMONITOR NotificationCenter::PanelMonitor() const {
    MONITORINFO probe{sizeof(probe)};
    if (m_mon && GetMonitorInfoW(m_mon, &probe)) return m_mon;  // still attached
    return MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
}

void NotificationCenter::Layout() {
    const HMONITOR mon = PanelMonitor();
    UINT dx = 96, dy = 96;
    if (FAILED(GetDpiForMonitor(mon, MDT_EFFECTIVE_DPI, &dx, &dy))) dx = GetDpiForWindow(m_hwnd);
    m_dpi = static_cast<float>(dx);
    const float s = m_dpi / 96.f;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(mon, &mi);
    // Open below the top bar even when it reserves no strip ("hide when maximized"), so the
    // icon that opened the panel, and its "open" highlight, stay in view (Mac menu-bar style).
    if (m_settings.replaceTaskbar && BarAtBottom(m_settings))  // the pill is down by the dock: stop above that row
        mi.rcWork.bottom = std::min(mi.rcWork.bottom, mi.rcMonitor.bottom - static_cast<LONG>(std::ceil(BottomRowDip(m_settings) * s)));
    else if (m_settings.replaceTaskbar)
        mi.rcWork.top = std::max(mi.rcWork.top, mi.rcMonitor.top + static_cast<LONG>(std::ceil(32.f * s)));
    // As tall as what is in it, up to the whole column: a mostly empty slab hid half the screen.
    LayoutRows();
    const float tall = std::max(420.f, (mi.rcWork.bottom - mi.rcWork.top) / s - 16.f);
    const size_t nextRows = std::min<size_t>(m_next.size(), 3);
    const float fixed = kPad + 100.f + 10.f + (m_hasWx ? 176.f + 8.f : 0.f) + (nextRows ? 34.f + 30.f * nextRows + 8.f : 0.f) +
                        (CalCompact() ? kTodayH : kCalH) + kPad;
    m_h = std::min(tall, fixed + std::max(m_contentH, 96.f));  // 96: room for "No notifications"
    const int w = static_cast<int>(std::ceil((kW + 2 * kM) * s)), h = static_cast<int>(std::ceil((m_h + 2 * kM) * s));
    const int x = mi.rcWork.right - w + static_cast<int>(std::lround((kM - 8.f) * s));
    // it rises from the pill: bottom-anchored when the pill is at the bottom, else it hangs from the bar
    const int y = m_settings.replaceTaskbar && BarAtBottom(m_settings)
                      ? mi.rcWork.bottom - h + static_cast<int>(std::lround((kM - 8.f) * s))
                      : mi.rcWork.top + static_cast<int>(std::lround((8.f - kM) * s));
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    m_renderer.Resize(static_cast<UINT>(w), static_cast<UINT>(h));
    RECT wr;
    GetWindowRect(m_hwnd, &wr);
    if (m_bdTarget < 0) {
        m_bdTarget = m_backdrop->AddTarget(wr);
        m_backdrop->SetActive(m_bdTarget, IsWindowVisible(m_hwnd) != FALSE);
    } else {
        m_backdrop->SetRegion(m_bdTarget, wr);
    }
    m_rcCal = {kPad, m_h - kPad - (CalCompact() ? kTodayH : kCalH), kW - kPad, m_h - kPad};
    const size_t rows = std::min<size_t>(m_next.size(), 3);
    m_rcNext = rows ? D2D1_RECT_F{kPad, m_rcCal.top - 8.f - (34.f + 30.f * rows), kW - kPad, m_rcCal.top - 8.f} : D2D1_RECT_F{};
    const float above = rows ? m_rcNext.top : m_rcCal.top;
    m_rcWx = m_hasWx ? D2D1_RECT_F{kPad, above - 8.f - 176.f, kW - kPad, above - 8.f} : D2D1_RECT_F{};
    m_listTop = kPad + 100.f;
    m_listBottom = (m_hasWx ? m_rcWx.top : above) - 10.f;
    LayoutRows();  // the scroll limit follows the new list area
}

void NotificationCenter::ForceForeground() {
    HWND fg = GetForegroundWindow();
    const DWORD me = GetCurrentThreadId(), other = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const bool attached = other && other != me && AttachThreadInput(me, other, TRUE);
    SetForegroundWindow(m_hwnd);
    BringWindowToTop(m_hwnd);
    SetFocus(m_hwnd);
    if (attached) AttachThreadInput(me, other, FALSE);
}

void NotificationCenter::Toggle() {
    if (IsOpen()) Close();
    else Open();
}

void NotificationCenter::Warm() {
    if (!m_hwnd || IsWindowVisible(m_hwnd)) return;
    m_open.SetImmediate(0.f);
    Layout();
    Pull(true);
    Render();  // also bakes the weather card's cached image
}

void NotificationCenter::Open() {
    if (!m_hwnd) return;
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    if (!wasShown) {
        m_open.SetImmediate(0.f);
        m_scroll.SetImmediate(0.f);
        m_expanded.clear();
        m_monthOffset = 0;
        m_calOpen = true;  // the month is always there; its title folds it to "Today" if wanted
        POINT cur;
        m_mon = GetCursorPos(&cur) ? MonitorFromPoint(cur, MONITOR_DEFAULTTOPRIMARY) : nullptr;
        m_hoverRow = -1;
        Layout();
        Pull(true);
        m_backdrop->SetActive(m_bdTarget, true);
        if (onWake) onWake();
    }
    // drawn once fully open, then the compositor runs the entrance
    KillTimer(m_hwnd, kTimerHide);
    m_closingOut = false;
    const bool rising = m_open.target != 1.f;
    m_open.SetImmediate(1.f);
    if (rising) Cast(-1);
    ShowWindow(m_hwnd, SW_SHOW);
    ForceForeground();
    SetTimer(m_hwnd, kTimerRefresh, 30000, nullptr);  // "5m ago" stays true
    if (rising) {
        Tick();
        m_renderer.Animate(true, 28.f * m_dpi / 96.f, 0.f, 0.32f / std::max(0.25f, m_settings.animationSpeed), 0.9f,
                           (kM + kW - 30.f) * m_dpi / 96.f, (kM + m_h) * m_dpi / 96.f);
    }
    Kick();
}

void NotificationCenter::Close() {
    CommitLeave();
    if (!m_hwnd || m_open.target == 0.f) return;
    m_open.SetImmediate(0.f);
    if (IsWindowVisible(m_hwnd)) {
        m_closingOut = true;
        const float seconds = 0.12f / std::max(0.25f, m_settings.animationSpeed);
        m_renderer.Animate(false, 28.f * m_dpi / 96.f, 0.f, seconds, 0.93f, (kM + kW - 30.f) * m_dpi / 96.f,
                           (kM + m_h) * m_dpi / 96.f);
        SetTimer(m_hwnd, kTimerHide, static_cast<UINT>(seconds * 1000.f) + 10, nullptr);
    }
    KillTimer(m_hwnd, kTimerRefresh);
    Kick();
}

// ---------------------------------------------------------------- data

void NotificationCenter::Pull(bool fromStore) {
    if (fromStore) {
        m_all = m_store.Toasts();
        for (IconPixels& px : m_store.TakeIcons()) {
            m_iconBmp.erase(px.key);
            m_iconPx[px.key] = std::move(px);
        }
        // Pop the newest arrival into the island (only toasts newer than anything seen before).
        if (!m_all.empty()) {
            const Toast& newest = m_all.front();
            if (m_primed && newest.arrival > m_newestSeen && newest.arrival > m_clearedBefore && onNewToast) {
                auto ic = m_iconPx.find(newest.aumid);
                onNewToast(newest, ic != m_iconPx.end() ? &ic->second : nullptr);
            }
            m_newestSeen = std::max(m_newestSeen, newest.arrival);
        }
        if (m_store.Available()) m_primed = true;
    }
    m_toasts.clear();
    for (const Toast& t : m_all)
        if (t.arrival > m_clearedBefore && !m_dismissed.count(t.id)) m_toasts.push_back(t);
    if (onCounts) {
        std::map<std::wstring, int> counts;
        for (const Toast& t : m_toasts) {
            std::wstring k = t.aumid;
            if (!k.empty()) CharLowerBuffW(k.data(), static_cast<DWORD>(k.size()));
            ++counts[k];
        }
        onCounts(counts);
    }
    const bool compact = CalCompact();
    Regroup();
    if (compact != CalCompact()) Layout();  // the calendar folded or unfolded: the list gets / gives room
    Layout();
}

void NotificationCenter::Regroup() {
    m_groups.clear();
    for (int i = 0; i < static_cast<int>(m_toasts.size()); ++i) {
        const Toast& t = m_toasts[i];
        auto it = std::find_if(m_groups.begin(), m_groups.end(), [&](const Group& g) { return g.aumid == t.aumid; });
        if (it == m_groups.end()) {
            m_groups.push_back({t.aumid, t.app, {}});
            it = m_groups.end() - 1;
        }
        it->toasts.push_back(i);
    }
    auto exp = std::find_if(m_groups.begin(), m_groups.end(), [&](const Group& g) { return g.aumid == m_expanded; });
    if (exp == m_groups.end() || exp->toasts.size() < 2) m_expanded.clear();
}

void NotificationCenter::LayoutRows() {
    m_rows.clear();
    float y = 0;
    for (int g = 0; g < static_cast<int>(m_groups.size()); ++g) {
        const Group& grp = m_groups[g];
        if (grp.aumid == m_expanded) {
            m_rows.push_back({g, -1, true, y, 30.f, 0});
            y += 30.f;
            for (int t : grp.toasts) {
                const float h = CardHeight(m_toasts[t]);
                m_rows.push_back({g, t, false, y, h, 0});
                y += h + kGapY;
            }
        } else {
            const int t = grp.toasts.front();
            const int stack = std::min(static_cast<int>(grp.toasts.size()) - 1, 2);
            const float h = CardHeight(m_toasts[t]);
            m_rows.push_back({g, t, false, y, h, stack});
            y += h + stack * 7.f + kGapY;
        }
    }
    m_contentH = y;
    const float maxScroll = std::max(0.f, m_contentH - (m_listBottom - m_listTop));
    m_scroll.target = std::clamp(m_scroll.target, 0.f, maxScroll);
}

void NotificationCenter::SaveDismissed() {
    std::wstring list;
    int n = 0;
    for (auto it = m_dismissed.rbegin(); it != m_dismissed.rend() && n < 200; ++it, ++n)  // newest ids, bounded
        list += (list.empty() ? L"" : L",") + std::to_wstring(*it);
    IniWrite(L"Notifications", L"Dismissed", list.c_str(), m_settings.path.c_str());
    IniWrite(L"Notifications", L"ClearedBefore", std::to_wstring(m_clearedBefore).c_str(),
                               m_settings.path.c_str());
}

void NotificationCenter::Dismiss(int row) {
    if (row < 0 || row >= static_cast<int>(m_rows.size())) return;
    const Row& r = m_rows[row];
    const Group& g = m_groups[r.group];
    std::set<int64_t> ids;
    if (r.header || (r.stack > 0 && g.aumid != m_expanded)) {  // a collapsed stack goes as a whole
        for (int t : g.toasts) ids.insert(m_toasts[t].id);
    } else if (r.toast >= 0) {
        ids.insert(m_toasts[r.toast].id);
    }
    Leave(std::move(ids), false);
}

float NotificationCenter::Elapsed(ULONGLONG since, float ms) const {
    const float t = static_cast<float>(GetTickCount64() - since) * std::max(0.25f, m_settings.animationSpeed) / ms;
    return std::clamp(t, 0.f, 1.f);
}

void NotificationCenter::Leave(std::set<int64_t> ids, bool all) {
    if (m_leaveAt) CommitLeave();  // a second removal before the first one finished
    if (!all && ids.empty()) return;
    m_leaving = std::move(ids);
    m_leavingAll = all;
    m_leaveAt = GetTickCount64();
    m_hoverRow = -1;
    if (m_settings.reduceMotion == 1) CommitLeave();
    Kick();
}

void NotificationCenter::CommitLeave() {
    if (!m_leaveAt) return;
    std::map<int64_t, float> before;
    for (const Row& r : m_rows)
        if (!r.header) before[m_toasts[r.toast].id] = r.y;
    if (m_leavingAll) {
        for (const Toast& t : m_all) m_clearedBefore = std::max(m_clearedBefore, t.arrival);
        m_dismissed.clear();
        m_expanded.clear();
    } else {
        m_dismissed.insert(m_leaving.begin(), m_leaving.end());
    }
    SaveDismissed();
    m_leaveAt = 0;
    m_leaving.clear();
    m_leavingAll = false;
    m_hoverRow = -1;
    Pull(false);
    m_shift.clear();
    for (const Row& r : m_rows) {
        if (r.header) continue;
        const auto was = before.find(m_toasts[r.toast].id);
        if (was != before.end() && was->second != r.y) m_shift[was->first] = was->second - r.y;
    }
    m_shiftAt = m_shift.empty() || m_settings.reduceMotion == 1 ? 0 : GetTickCount64();
}

std::wstring NotificationCenter::When(uint64_t arrival) const {
    const uint64_t now = NowFiletime();
    const int64_t secs = now > arrival ? static_cast<int64_t>((now - arrival) / 10000000ull) : 0;
    if (secs < 60) return L"now";
    if (secs < 3600) return std::to_wstring(secs / 60) + L"m ago";
    if (secs < 6 * 3600) return std::to_wstring(secs / 3600) + L"h ago";
    FILETIME ft{static_cast<DWORD>(arrival), static_cast<DWORD>(arrival >> 32)}, local;
    SYSTEMTIME st, today;
    FileTimeToLocalFileTime(&ft, &local);
    FileTimeToSystemTime(&local, &st);
    GetLocalTime(&today);
    wchar_t out[64]{};
    if (st.wYear == today.wYear && st.wMonth == today.wMonth && st.wDay == today.wDay)
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, out, 64);
    else if (secs < 6 * 86400)
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"dddd", out, 64, nullptr);
    else
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"d MMM", out, 64, nullptr);
    return out;
}

// ---------------------------------------------------------------- actions

void NotificationCenter::Activate(Part part, int index) {
    switch (part) {
    case Part::Clear:
        Leave({}, true);
        break;
    case Part::Gear:
        ShellExecuteW(nullptr, L"open", L"ms-settings:notifications", nullptr, nullptr, SW_SHOWNORMAL);
        Close();
        break;
    case Part::Dismiss:
        Dismiss(index);
        break;
    case Part::ShowLess:
        m_expanded.clear();
        Layout();
        break;
    case Part::Card: {
        if (index < 0 || index >= static_cast<int>(m_rows.size())) break;
        const Row r = m_rows[index];
        const Group& g = m_groups[r.group];
        if (g.aumid != m_expanded && g.toasts.size() > 1) {  // fan the stack out
            m_expanded = g.aumid;
            Cast(r.group);
            Layout();
            break;
        }
        const std::wstring target = L"shell:AppsFolder\\" + g.aumid;  // opens the app the toast came from
        ShellExecuteW(nullptr, L"open", target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (r.toast >= 0) {
            m_dismissed.insert(m_toasts[r.toast].id);
            SaveDismissed();
            Pull(false);
        }
        Close();
        break;
    }
    case Part::CalPrev:
        --m_monthOffset;
        break;
    case Part::CalNext:
        ++m_monthOffset;
        break;
    case Part::CalTitle:
        if (m_monthOffset == 0 && m_calOpen && !m_groups.empty()) {  // this month again: fold back to "Today"
            m_calOpen = false;
            Layout();
        }
        m_monthOffset = 0;
        break;
    case Part::CalToday:
        m_calOpen = true;
        Layout();
        break;
    default:
        break;
    }
    Kick();
}

// ---------------------------------------------------------------- frame

void NotificationCenter::FinishClose() {
    KillTimer(m_hwnd, kTimerHide);
    m_closingOut = false;
    m_open.Snap();
    m_animating = false;
    ShowWindow(m_hwnd, SW_HIDE);
    m_backdrop->SetActive(m_bdTarget, false);
    m_iconBmp.clear();
    if (onIdle) onIdle();
}

void NotificationCenter::Cast(int group) {
    m_castGroup = group;
    m_castAt = m_settings.reduceMotion == 1 ? 0 : GetTickCount64();
}

float NotificationCenter::CastPhase(int order) const {
    if (!m_castAt) return 1.f;
    const float ms = static_cast<float>(GetTickCount64() - m_castAt) - std::min(order, 8) * kCastStep;
    const float t = std::clamp(ms * std::max(0.25f, m_settings.animationSpeed) / kCastMs, 0.f, 1.f) - 1.f;
    return 1.f + 2.4f * t * t * t + 1.4f * t * t;  // ease-out with a small overshoot
}

void NotificationCenter::Tick() {
    if (!m_hwnd) {
        m_animating = false;
        return;
    }
    if (m_closingOut) {
        m_animating = false;
        return;
    }
    LARGE_INTEGER now;
    now = FrameClock::Time();
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f) * m_settings.animationSpeed;
    if (m_downPart == Part::None) m_press.target = 0.f;
    bool settled = true;
    for (Spring* sp : {&m_open, &m_scroll, &m_press}) {
        sp->Step(dt);
        settled = settled && sp->Settled();
    }
    if (m_leaveAt) {  // the last card of "Clear all" starts 6 steps late
        if (Elapsed(m_leaveAt, kLeaveMs + (m_leavingAll ? 6 * kLeaveStep : 0.f)) >= 1.f) CommitLeave();
        settled = false;
    }
    if (m_shiftAt) {
        if (Elapsed(m_shiftAt, kShiftMs) >= 1.f) m_shiftAt = 0;
        settled = false;
    }
    if (m_castAt) {
        if (GetTickCount64() - m_castAt < static_cast<ULONGLONG>((kCastMs + 8 * kCastStep) / std::max(0.25f, m_settings.animationSpeed)))
            settled = false;
        else
            m_castAt = 0;
    }
    if (m_open.target == 0.f && m_open.value < 0.02f) {
        FinishClose();
        return;
    }
    if (settled) {
        for (Spring* sp : {&m_open, &m_scroll, &m_press}) sp->Snap();
        if (m_downPart == Part::None) m_pressRow = -1;
    }
    Render();
    m_animating = !settled || m_renderer.Dropped();
}

void NotificationCenter::Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, D2D1_COLOR_F c) {
    if (s.empty() || !f) return;
    m_solid->SetColor(c);
    L10n::DrawText(m_ctx, s.c_str(), static_cast<UINT32>(s.size()), f, rc, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
}

ID2D1Bitmap1* NotificationCenter::Icon(const std::wstring& aumid) {
    auto it = m_iconBmp.find(aumid);
    if (it != m_iconBmp.end()) return it->second.Get();
    auto px = m_iconPx.find(aumid);
    if (px == m_iconPx.end() || px->second.bgra.empty()) return nullptr;
    ComPtr<ID2D1Bitmap1> bmp;
    const D2D1_BITMAP_PROPERTIES1 props =
        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE, D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED));
    m_ctx->CreateBitmap({px->second.w, px->second.h}, px->second.bgra.data(), px->second.w * 4, props, &bmp);
    m_iconBmp[aumid] = bmp;
    return bmp.Get();
}

const NotificationCenter::Hit* NotificationCenter::HitAt(float x, float y) const {
    for (const Hit& h : m_hits)
        if (x >= h.rc.left && x < h.rc.right && y >= h.rc.top && y < h.rc.bottom) return &h;
    return nullptr;
}

void NotificationCenter::DrawCard(const Row& r, float y, float a) {
    const Group& g = m_groups[r.group];
    const int index = static_cast<int>(&r - m_rows.data());
    const bool hover = index == m_hoverRow;
    if (r.header) {  // expanded stack: app name + "Show less"
        Text(g.app, m_fmtTitle.Get(), {kPad + 6.f, y, kW - kPad - 100.f, y + 26.f}, White(0.9f * a));
        const D2D1_RECT_F pill{kW - kPad - 88.f, y + 3.f, kW - kPad, y + 25.f};
        m_solid->SetColor(White(0.12f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({pill, 11.f, 11.f}), m_solid.Get());
        ComPtr<IDWriteTextFormat> f = m_fmtSmall;
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(L"Show less", f.Get(), pill, White(0.85f * a));
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_hits.push_back({Part::ShowLess, index, pill});
        return;
    }
    const Toast& t = m_toasts[r.toast];
    const float k = index == m_pressRow ? 1.f - 0.03f * std::clamp(m_press.value, 0.f, 1.2f) : 1.f;  // press: sinks a little
    const float cw = (kW - 2 * kPad) * k, cx = kW / 2;
    const D2D1_RECT_F rc{cx - cw / 2, y, cx + cw / 2, y + r.h * k};
    if (r.stack > 0)
        m_ctx->PushAxisAlignedClip({rc.left, rc.bottom, rc.right, rc.bottom + 7.f * r.stack + 1.f}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (int i = r.stack; i >= 1; --i) {  // the stack peeking out below
        const float inset = 9.f * i;
        const D2D1_RECT_F l{rc.left + inset, rc.bottom - 20.f + 7.f * i, rc.right - inset, rc.bottom + 7.f * i};
        m_solid->SetColor(White((0.07f - 0.015f * i) * a));
        m_ctx->FillRoundedRectangle(Theme::Round({l, 12.f, 12.f}), m_solid.Get());
    }
    if (r.stack > 0) m_ctx->PopAxisAlignedClip();
    m_solid->SetColor(White((hover ? 0.15f : 0.12f) * a));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get());
    m_solid->SetColor(White(0.07f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get(), 0.8f);

    const D2D1_RECT_F ic{rc.left + 12.f, rc.top + 11.f, rc.left + 50.f, rc.top + 49.f};
    if (ID2D1Bitmap1* bmp = Icon(g.aumid)) {
        L10n::DrawBitmap(m_ctx, bmp, ic, a, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, nullptr, nullptr);
    } else {
        m_solid->SetColor(White(0.12f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({ic, 8.f, 8.f}), m_solid.Get());
        m_solid->SetColor(White(0.7f * a));
        const wchar_t bell = kGBell;
        L10n::DrawText(m_ctx, &bell, 1, m_fmtGlyph.Get(), ic, m_solid.Get());
    }
    const float tx = rc.left + 62.f, tr = rc.right - 12.f;
    std::wstring app = g.app;
    if (r.stack > 0) app += L"  ·  " + std::to_wstring(g.toasts.size());
    Text(app, m_fmtSmall.Get(), {tx, rc.top + 8.f, tr - 70.f, rc.top + 24.f}, White(0.55f * a));
    Text(When(t.arrival), m_fmtSmallR.Get(), {tr - 70.f, rc.top + 8.f, tr, rc.top + 24.f}, White(0.5f * a));
    Text(t.title, m_fmtTitle.Get(), {tx, rc.top + 24.f, tr, rc.top + 42.f}, White(0.95f * a));
    if (!t.body.empty()) Text(t.body, m_fmtBody.Get(), {tx, rc.top + 42.f, tr, rc.bottom - 6.f}, White(0.75f * a));

    if (hover) {  // dismiss button on the corner, Mac style
        const D2D1_POINT_2F c{rc.left + 6.f, rc.top + 6.f};
        const D2D1_RECT_F br{c.x - 10.f, c.y - 10.f, c.x + 10.f, c.y + 10.f};
        m_solid->SetColor(D2D1::ColorF(0.25f, 0.25f, 0.28f, a));
        m_ctx->FillEllipse({c, 10.f, 10.f}, m_solid.Get());
        m_solid->SetColor(White(0.15f * a));
        m_ctx->DrawEllipse({c, 10.f, 10.f}, m_solid.Get(), 0.8f);
        ComPtr<IDWriteTextFormat> f = m_fmtGlyph;
        const wchar_t x = kGClose;
        m_solid->SetColor(White(0.9f * a));
        ComPtr<IDWriteTextLayout> layout;
        m_renderer.DWrite()->CreateTextLayout(&x, 1, f.Get(), 20.f, 20.f, &layout);
        if (layout) {
            DWRITE_TEXT_RANGE all{0, 1};
            layout->SetFontSize(9.f, all);
            L10n::DrawTextLayout(m_ctx, {br.left, br.top}, layout.Get(), m_solid.Get());
        }
        m_hits.push_back({Part::Dismiss, index, br});
    }
    m_hits.push_back({Part::Card, index, {rc.left, std::max(rc.top, m_listTop), rc.right, std::min(rc.bottom + r.stack * 7.f, m_listBottom)}});
}

void NotificationCenter::SetUpNext(std::vector<UpNext> items) {
    const bool rowsChanged = std::min<size_t>(items.size(), 3) != std::min<size_t>(m_next.size(), 3);
    m_next = std::move(items);
    if (!m_hwnd) return;
    if (rowsChanged) Layout();
    if (IsWindowVisible(m_hwnd)) Kick();
}

void NotificationCenter::SetWeather(const WeatherInfo* w) {
    const bool had = m_hasWx;
    m_hasWx = w != nullptr;
    if (w) m_wx = *w;
    ++m_wxGen;
    if (!m_hwnd) return;
    if (had != m_hasWx) Layout();
    if (IsWindowVisible(m_hwnd)) Kick();
    else PostMessageW(m_hwnd, kMsgWarm, 0, 0);  // re-bake the card now, not on the next open
}

void NotificationCenter::DrawWeather(const D2D1_RECT_F& rc, float a) {
    const float w = rc.right - rc.left, h = rc.bottom - rc.top;
    if (w <= 0.f || h <= 0.f) return;
    if (!m_wxBmp || m_wxBmpGen != m_wxGen || m_wxBmpRes != m_renderer.Generation() || m_wxBmpDpi != m_dpi ||
        m_wxBmpW != w || m_wxBmpH != h) {
        m_wxBmp.Reset();
        ComPtr<ID2D1BitmapRenderTarget> rt;
        ComPtr<ID2D1DeviceContext> dc;
        if (SUCCEEDED(m_ctx->CreateCompatibleRenderTarget(D2D1::SizeF(w, h), &rt)) && SUCCEEDED(rt.As(&dc))) {
            ID2D1DeviceContext* const main = m_ctx;
            m_ctx = dc.Get();
            dc->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
            dc->BeginDraw();
            dc->Clear(D2D1::ColorF(0, 0, 0, 0));
            DrawWeatherContent({0.f, 0.f, w, h}, 1.f);
            const HRESULT hr = dc->EndDraw();
            m_ctx = main;
            if (SUCCEEDED(hr)) rt->GetBitmap(&m_wxBmp);
        }
        m_wxBmpGen = m_wxGen;
        m_wxBmpRes = m_renderer.Generation();
        m_wxBmpDpi = m_dpi;
        m_wxBmpW = w;
        m_wxBmpH = h;
    }
    if (m_wxBmp) m_ctx->DrawBitmap(m_wxBmp.Get(), &rc, a, D2D1_INTERPOLATION_MODE_LINEAR, nullptr, nullptr);
    else DrawWeatherContent(rc, a);
}

void NotificationCenter::DrawWeatherContent(const D2D1_RECT_F& rc, float a) {
    m_solid->SetColor(White(0.075f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get());
    m_solid->SetColor(White(0.07f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get(), 0.8f);
    auto emoji = [&](const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& r) {
        m_solid->SetColor(White(a));
        L10n::DrawText(m_ctx, s.c_str(), static_cast<UINT32>(s.size()), f, r, m_solid.Get(), D2D1_DRAW_TEXT_OPTIONS_ENABLE_COLOR_FONT);
    };
    const wchar_t unit = m_wx.fahrenheit ? L'F' : L'C';
    // now: icon, big temperature, condition
    emoji(m_wx.icon, m_fmtHeader.Get(), {rc.left + 14.f, rc.top + 8.f, rc.left + 50.f, rc.top + 40.f});
    Text(std::to_wstring(m_wx.temp) + L"\u00B0" + unit, m_fmtHeader.Get(), {rc.left + 50.f, rc.top + 8.f, rc.left + 130.f, rc.top + 40.f},
         White(0.97f * a));
    std::wstring today = m_wx.text;
    if (!m_wx.days.empty())
        today += L"   H:" + std::to_wstring(m_wx.days[0].hi) + L"\u00B0  L:" + std::to_wstring(m_wx.days[0].lo) + L"\u00B0";
    Text(today, m_fmtSmallR.Get(), {rc.left + 120.f, rc.top + 14.f, rc.right - 16.f, rc.top + 36.f}, White(0.6f * a));
    m_solid->SetColor(White(0.07f * a));
    m_ctx->FillRectangle({rc.left + 14.f, rc.top + 44.f, rc.right - 14.f, rc.top + 44.5f}, m_solid.Get());
    // next hours and next days, as columns
    m_fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    m_fmtTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
    const float w = rc.right - rc.left - 16.f;
    const size_t nh = m_wx.hours.size();
    for (size_t i = 0; i < nh; ++i) {
        const float l = rc.left + 8.f + w * i / nh, r = rc.left + 8.f + w * (i + 1) / nh;
        Text(m_wx.hours[i].label, m_fmtSmall.Get(), {l, rc.top + 50.f, r, rc.top + 66.f}, White(0.55f * a));
        emoji(m_wx.hours[i].icon, m_fmtTitle.Get(), {l, rc.top + 66.f, r, rc.top + 86.f});
        Text(std::to_wstring(m_wx.hours[i].temp) + L"\u00B0", m_fmtTitle.Get(), {l, rc.top + 86.f, r, rc.top + 106.f},
             White(0.92f * a));
    }
    m_solid->SetColor(White(0.07f * a));
    m_ctx->FillRectangle({rc.left + 14.f, rc.top + 110.f, rc.right - 14.f, rc.top + 110.5f}, m_solid.Get());
    const size_t nd = m_wx.days.size();
    for (size_t i = 0; i < nd; ++i) {
        const float l = rc.left + 8.f + w * i / nd, r = rc.left + 8.f + w * (i + 1) / nd;
        const auto& d = m_wx.days[i];
        Text(d.label, m_fmtSmall.Get(), {l, rc.top + 116.f, r, rc.top + 132.f}, White(0.55f * a));
        emoji(d.icon, m_fmtTitle.Get(), {l, rc.top + 132.f, r, rc.top + 152.f});
        Text(std::to_wstring(d.hi) + L"\u00B0 " + std::to_wstring(d.lo) + L"\u00B0", m_fmtSmall.Get(),
             {l, rc.top + 153.f, r, rc.top + 170.f}, White(0.85f * a));
    }
    m_fmtSmall->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    m_fmtTitle->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
}

void NotificationCenter::DrawUpNext(const D2D1_RECT_F& rc, float a) {
    m_solid->SetColor(White(0.075f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get());
    m_solid->SetColor(White(0.07f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get(), 0.8f);
    Text(L"Up Next", m_fmtSmall.Get(), {rc.left + 16.f, rc.top + 9.f, rc.right - 16.f, rc.top + 27.f}, White(0.55f * a));
    float y = rc.top + 32.f;
    for (size_t i = 0; i < m_next.size() && i < 3; ++i, y += 30.f) {
        const UpNext& e = m_next[i];
        m_solid->SetColor(e.now ? D2D1::ColorF(1.f, 0.27f, 0.23f, a) : D2D1::ColorF(1.f, 0.62f, 0.04f, 0.9f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({{rc.left + 16.f, y + 3.f, rc.left + 19.f, y + 25.f}, 1.5f, 1.5f}), m_solid.Get());
        Text(e.title, m_fmtTitle.Get(), {rc.left + 28.f, y, rc.right - 110.f, y + 28.f}, White(0.95f * a));
        Text(e.when, m_fmtSmallR.Get(), {rc.right - 120.f, y + 4.f, rc.right - 16.f, y + 26.f},
             e.now ? D2D1::ColorF(1.f, 0.45f, 0.4f, a) : White(0.6f * a));
    }
}

// The folded calendar: "Monday 14 December" with the day number in a dot; click for the month.
void NotificationCenter::DrawToday(const D2D1_RECT_F& rc, float a) {
    m_solid->SetColor(White(0.075f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get());
    m_solid->SetColor(White(0.07f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get(), 0.8f);
    SYSTEMTIME today;
    GetLocalTime(&today);
    const float cy = (rc.top + rc.bottom) / 2, r = 15.f, cx = rc.left + 14.f + r;
    m_solid->SetColor(Theme::Accent(a));
    m_ctx->FillEllipse({{cx, cy}, r, r}, m_solid.Get());
    const std::wstring day = std::to_wstring(today.wDay);
    Text(day, m_fmtDay.Get(), {cx - r, cy - r, cx + r, cy + r}, White(a));
    wchar_t wd[64]{}, md[64]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &today, L"dddd", wd, 64, nullptr);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &today, L"d MMMM", md, 64, nullptr);
    Text(wd, m_fmtTitle.Get(), {cx + r + 12.f, cy - 18.f, rc.right - 60.f, cy + 1.f}, White(0.95f * a));
    Text(md, m_fmtSmall.Get(), {cx + r + 12.f, cy + 1.f, rc.right - 60.f, cy + 18.f}, White(0.55f * a));
    const wchar_t gr = kGRight;
    m_solid->SetColor(White(0.55f * a));
    L10n::DrawText(m_ctx, &gr, 1, m_fmtGlyph.Get(), {rc.right - 40.f, cy - 13.f, rc.right - 12.f, cy + 13.f}, m_solid.Get());
    m_hits.push_back({Part::CalToday, 0, rc});
}

void NotificationCenter::DrawCalendar(const D2D1_RECT_F& rc, float a) {
    m_solid->SetColor(White(0.075f * a));
    m_ctx->FillRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get());
    m_solid->SetColor(White(0.07f * a));
    m_ctx->DrawRoundedRectangle(Theme::Round({rc, kCardR, kCardR}), m_solid.Get(), 0.8f);

    SYSTEMTIME today;
    GetLocalTime(&today);
    int y = today.wYear, m = today.wMonth + m_monthOffset;
    while (m < 1) { m += 12; --y; }
    while (m > 12) { m -= 12; ++y; }
    SYSTEMTIME first{};
    first.wYear = static_cast<WORD>(y);
    first.wMonth = static_cast<WORD>(m);
    first.wDay = 1;
    wchar_t title[64]{};
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &first, L"MMMM yyyy", title, 64, nullptr);
    const D2D1_RECT_F rt{rc.left + 16.f, rc.top + 10.f, rc.right - 80.f, rc.top + 36.f};
    Text(title, m_fmtHeader.Get(), rt, m_monthOffset == 0 ? D2D1_COLOR_F{1, 0.38f, 0.33f, a} : White(0.95f * a));
    m_hits.push_back({Part::CalTitle, 0, rt});
    const D2D1_RECT_F prev{rc.right - 70.f, rc.top + 10.f, rc.right - 42.f, rc.top + 36.f};
    const D2D1_RECT_F next{rc.right - 40.f, rc.top + 10.f, rc.right - 12.f, rc.top + 36.f};
    const wchar_t gl = kGLeft, gr = kGRight;
    m_solid->SetColor(White(0.75f * a));
    L10n::DrawText(m_ctx, &gl, 1, m_fmtGlyph.Get(), prev, m_solid.Get());
    L10n::DrawText(m_ctx, &gr, 1, m_fmtGlyph.Get(), next, m_solid.Get());
    m_hits.push_back({Part::CalPrev, 0, prev});
    m_hits.push_back({Part::CalNext, 0, next});

    // weekday initials from the user's locale, starting on their first day of the week
    wchar_t fd[4]{};
    GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_IFIRSTDAYOFWEEK, fd, 4);
    const int firstDay = (fd[0] - L'0' + 1) % 7;  // locale: 0 = Monday; ours: 0 = Sunday
    const float cw = (rc.right - rc.left - 16.f) / 7.f, x0 = rc.left + 8.f, rowH = 26.f;
    float yy = rc.top + 42.f;
    for (int i = 0; i < 7; ++i) {
        const int dow = (firstDay + i) % 7;  // 0 Sunday
        wchar_t name[16]{};
        GetLocaleInfoEx(LOCALE_NAME_USER_DEFAULT, LOCALE_SSHORTESTDAYNAME1 + (dow + 6) % 7, name, 16);
        Text(name, m_fmtDay.Get(), {x0 + i * cw, yy, x0 + (i + 1) * cw, yy + 20.f}, White(0.45f * a));
    }
    yy += 22.f;
    const int lead = (DayOfWeek(y, m, 1) - firstDay + 7) % 7;
    const int days = DaysIn(y, m);
    const int py = m == 1 ? y - 1 : y, pm = m == 1 ? 12 : m - 1, prevDays = DaysIn(py, pm);
    for (int cell = 0; cell < 42; ++cell) {
        const int row = cell / 7, col = cell % 7;
        int day = cell - lead + 1;
        bool inMonth = true;
        if (day < 1) {
            day += prevDays;
            inMonth = false;
        } else if (day > days) {
            day -= days;
            inMonth = false;
        }
        const D2D1_RECT_F c{x0 + col * cw, yy + row * rowH, x0 + (col + 1) * cw, yy + (row + 1) * rowH};
        const bool isToday = inMonth && y == today.wYear && m == today.wMonth && day == today.wDay;
        if (isToday) {
            m_solid->SetColor(D2D1::ColorF(1.f, 0.27f, 0.23f, a));
            m_ctx->FillEllipse({{(c.left + c.right) / 2, (c.top + c.bottom) / 2}, 11.5f, 11.5f}, m_solid.Get());
        }
        Text(std::to_wstring(day), m_fmtDay.Get(), c, White((isToday ? 1.f : inMonth ? 0.88f : 0.28f) * a));
    }
}

void NotificationCenter::Render() {
    const float s = m_dpi / 96.f;
    const float a = std::clamp(m_open.value, 0.f, 1.f);
    const float dx = (1.f - std::min(m_open.value, 1.f)) * 44.f;  // slides in from the right edge
    const float left = kM + dx, top = kM;

    const bool shaderGlass = m_renderer.HasGlass();
    if (shaderGlass) {
        ID3D11ShaderResourceView* srv = m_settings.liquid ? m_backdrop->Srv(m_bdTarget) : nullptr;
        GlassParams gp{};
        gp.cx = (left + kW / 2) * s;
        gp.cy = (top + m_h / 2) * s;
        gp.hw = kW / 2 * s;
        gp.hh = m_h / 2 * s;
        gp.radius = kR * s;
        gp.scale = s;
        gp.refraction = m_settings.refraction;
        gp.blurLod = 3.4f * m_settings.frost * std::sqrt(s);
        gp.darkness = std::min(1.f, m_settings.darkness + 0.12f);
        gp.hasBackdrop = srv ? 1.f : 0.f;
        gp.opacity = std::max(m_settings.glassOpacity, 0.9f);
        gp.maxLod = m_backdrop->MaxLod(m_bdTarget);
        gp.canvasW = std::ceil((kW + 2 * kM) * s);
        gp.canvasH = std::ceil((m_h + 2 * kM) * s);
        gp.fadeOut = 1.f - a;
        m_renderer.DrawGlass(gp, srv);
    }
    m_ctx = m_renderer.BeginDraw(m_dpi, !shaderGlass);
    if (!m_ctx) return;
    if (m_resGen != m_renderer.Generation()) {
        m_resGen = m_renderer.Generation();
        m_solid.Reset();
        m_iconBmp.clear();
        m_ctx->CreateSolidColorBrush(White(1.f), &m_solid);
    }
    if (!m_solid) {
        m_renderer.EndDrawAndPresent();
        m_ctx = nullptr;
        return;
    }
    if (!shaderGlass) {
        m_solid->SetColor(Theme::Card(0.96f * a));
        m_ctx->FillRoundedRectangle(Theme::Round({{left, top, left + kW, top + m_h}, kR, kR}), m_solid.Get());
    }
    m_hits.clear();
    m_ctx->SetTransform(L10n::Local(D2D1::Matrix3x2F::Translation(left, top), kW));

    // header
    {
        SYSTEMTIME st;
        GetLocalTime(&st);
        wchar_t date[64]{}, clock[32]{};
        GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &st, L"dddd, d MMMM", date, 64, nullptr);
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS | TIME_NOTIMEMARKER, &st, nullptr, clock, 32);
        m_fmtDay->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(date, m_fmtDay.Get(), {kPad, kPad + 14.f, kW - kPad, kPad + 32.f}, White(0.85f * a));
        Text(clock, m_fmtClock.Get(), {kPad, kPad + 30.f, kW - kPad, kPad + 96.f}, White(0.97f * a));
    }
    const D2D1_RECT_F gear{kW - kPad - 34.f, kPad + 6.f, kW - kPad - 4.f, kPad + 34.f};
    const wchar_t g = kGGear;
    m_solid->SetColor(White(0.75f * a));
    L10n::DrawText(m_ctx, &g, 1, m_fmtGlyph.Get(), gear, m_solid.Get());
    m_hits.push_back({Part::Gear, 0, gear});
    if (!m_toasts.empty()) {
        const D2D1_RECT_F clear{kPad + 4.f, kPad + 8.f, kPad + 72.f, kPad + 32.f};  // left of the date
        m_solid->SetColor(White((m_downPart == Part::Clear ? 0.2f : 0.12f) * a));
        m_ctx->FillRoundedRectangle(Theme::Round({clear, 12.f, 12.f}), m_solid.Get());
        ComPtr<IDWriteTextFormat> f = m_fmtSmall;
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(L"Clear all", f.Get(), clear, White(0.9f * a));
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        m_hits.push_back({Part::Clear, 0, clear});
    }

    // list (clipped, spring-scrolled); hits are added front to back so the corner button wins
    m_ctx->PushAxisAlignedClip({0, m_listTop - 8.f, kW, m_listBottom + 2.f}, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    if (m_toasts.empty()) {
        ComPtr<IDWriteTextFormat> f = m_fmtTitle;
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        Text(m_store.Available() ? L"No notifications" : L"Notifications unavailable", f.Get(),
             {kPad, m_listTop + 40.f, kW - kPad, m_listTop + 70.f}, White(0.45f * a));
        f->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    }
    std::vector<Hit> cardHits;
    int order = 0, leaveOrder = 0;
    float stackTop = 0.f;
    bool seenStack = false;
    for (const Row& r : m_rows) {
        float y = m_listTop + r.y - m_scroll.value;
        if (y + r.h + 20.f < m_listTop - 8.f || y > m_listBottom) continue;
        const size_t before = m_hits.size();
        float shown = 1.f, aside = 0.f;
        const int64_t id = r.header ? 0 : m_toasts[r.toast].id;
        if (m_shiftAt) {  // closing the gap a removed card left
            const auto moved = m_shift.find(id);
            const float remaining = 1.f - Elapsed(m_shiftAt, kShiftMs);
            if (moved != m_shift.end()) y += moved->second * remaining * remaining * remaining;
        }
        if (m_castAt && (m_castGroup < 0 || r.group == m_castGroup)) {
            if (!seenStack) stackTop = y, seenStack = true;
            const float p = CastPhase(order++);
            shown = std::clamp(p * 1.4f, 0.f, 1.f);
            // on opening each card rises into place; a stack's cards slide down out of its top
            y += m_castGroup < 0 ? (1.f - p) * 34.f : (stackTop - y) * (1.f - p);
        }
        if (m_leaveAt && (m_leavingAll || m_leaving.count(id))) {  // slide out to the side and fade
            const float delay = m_leavingAll ? std::min(leaveOrder++, 6) * kLeaveStep : 0.f;
            const float ms = static_cast<float>(GetTickCount64() - m_leaveAt) * std::max(0.25f, m_settings.animationSpeed);
            const float t = std::clamp(ms - delay, 0.f, kLeaveMs) / kLeaveMs;
            aside = t * t * (kW - kPad);
            shown *= 1.f - t;
        }
        D2D1_MATRIX_3X2_F was;
        m_ctx->GetTransform(&was);
        if (aside != 0.f) m_ctx->SetTransform(D2D1::Matrix3x2F::Translation(L10n::Rtl() ? -aside : aside, 0.f) * was);
        DrawCard(r, y, a * shown);
        m_ctx->SetTransform(was);
        cardHits.insert(cardHits.end(), m_hits.begin() + static_cast<std::ptrdiff_t>(before), m_hits.end());
        m_hits.resize(before);
    }
    for (const Hit& h : cardHits)  // corner buttons before card bodies
        if (h.part == Part::Dismiss || h.part == Part::ShowLess) m_hits.push_back(h);
    for (const Hit& h : cardHits)
        if (h.part == Part::Card) m_hits.push_back(h);
    m_ctx->PopAxisAlignedClip();

    if (CalCompact()) DrawToday(m_rcCal, a);
    else DrawCalendar(m_rcCal, a);
    if (!m_next.empty()) DrawUpNext(m_rcNext, a);
    if (m_hasWx) DrawWeather(m_rcWx, a);

    m_ctx->SetTransform(D2D1::Matrix3x2F::Identity());
    m_renderer.EndDrawAndPresent();
    m_ctx = nullptr;
}

// ---------------------------------------------------------------- input

D2D1_POINT_2F NotificationCenter::ToPanel(LPARAM lp) const {
    const float s = m_dpi / 96.f;
    return {L10n::MirrorX(GET_X_LPARAM(lp) / s - kM, kW), GET_Y_LPARAM(lp) / s - kM};
}

LRESULT CALLBACK NotificationCenter::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<NotificationCenter*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<NotificationCenter*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT NotificationCenter::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case kMsgStore:
        Pull(true);
        Kick();
        return 0;
    case kMsgWarm:
        Warm();
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE) Close();
        return DefWindowProcW(m_hwnd, msg, wp, lp);
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const D2D1_POINT_2F p = ToPanel(lp);
        int hover = -1;
        if (p.y >= m_listTop - 8.f && p.y <= m_listBottom && p.x >= 0 && p.x <= kW)
            for (int i = 0; i < static_cast<int>(m_rows.size()); ++i) {
                const Row& r = m_rows[i];
                const float y = m_listTop + r.y - m_scroll.value;
                if (!r.header && p.y >= y - 8.f && p.y < y + r.h + r.stack * 7.f) hover = i;
            }
        if (hover != m_hoverRow) {
            m_hoverRow = hover;
            Kick();
        }
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        if (m_hoverRow >= 0) {
            m_hoverRow = -1;
            Kick();
        }
        return 0;
    case WM_LBUTTONDOWN: {
        const D2D1_POINT_2F p = ToPanel(lp);
        if (p.x < 0 || p.y < 0 || p.x > kW || p.y > m_h) {  // the transparent margin is outside
            Close();
            return 0;
        }
        const Hit* h = HitAt(p.x, p.y);
        m_downPart = h ? h->part : Part::None;
        m_downIndex = h ? h->index : -1;
        if (m_downPart == Part::Card) {
            m_pressRow = m_downIndex;
            m_press.target = 1.f;
        }
        Kick();
        return 0;
    }
    case WM_LBUTTONUP: {
        const D2D1_POINT_2F p = ToPanel(lp);
        const Hit* h = HitAt(p.x, p.y);
        const Part down = m_downPart;
        const int index = m_downIndex;
        m_downPart = Part::None;
        m_press.target = 0.f;
        Kick();
        if (h && h->part == down && h->index == index) Activate(down, index);
        return 0;
    }
    case WM_MOUSEWHEEL: {
        const float maxScroll = std::max(0.f, m_contentH - (m_listBottom - m_listTop));
        m_scroll.target = std::clamp(m_scroll.target - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 70.f, 0.f, maxScroll);
        m_hoverRow = -1;
        Kick();
        return 0;
    }
    case WM_KEYDOWN:
        if (wp == VK_ESCAPE) {
            if (!m_expanded.empty()) {
                m_expanded.clear();
                Layout();
                Kick();
            } else {
                Close();
            }
        }
        return 0;
    case WM_TIMER:
        if (wp == kTimerHide) {
            FinishClose();
            return 0;
        }
        if (wp == kTimerRefresh) Kick();
        return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        Layout();
        Kick();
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
