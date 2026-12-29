#include "App.h"
#include "Studio.h"
#include "Secret.h"
#include "SysControls.h"
#include "L10n.h"
#include "Log.h"
#include "Theme.h"
#include "WallpaperAccent.h"
#include <algorithm>

void App::SetThemeAccent(const Settings& e) {
    static const float kWindowsBlue[3] = {0.04f, 0.52f, 1.f};
    std::copy_n(e.wallpaperAccent && m_hasWallAccent ? m_wallAccent : kWindowsBlue, 3, Theme::g_accent);
}

void App::UpdateClipboard() {
    if (m_settings.clipHistory && !m_clipHist.Running()) {
        if (!m_clipHist.Start(m_host)) Log(L"Clipboard shelf unavailable: %lu", GetLastError());
        else LoadPins(), LoadTasks();
    } else if (!m_settings.clipHistory && m_clipHist.Running()) {
        m_clipHist.Stop();  // also forgets everything it held
        PushClips(false);
    }
}

void App::ReadClipboard() {
    KillTimer(m_host, kTimerClip);
    const int r = m_clipHist.OnUpdate();
    if (r > 0) PushClips(true);
    else if (r < 0 && ++m_clipRetries <= 5) SetTimer(m_host, kTimerClip, 80, nullptr);  // clipboard busy: retry
}

// Pinned snippets are the one part of the clipboard shelf written to disk (the user chose to
// keep them): [Clipboard] Pins=n, Pin0..Pin(n-1), sealed for this Windows account (older files
// hold plain text with \ \n \r escaped, and are sealed on the first load). Text only.
void App::LoadPins() {
    const int n = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Clipboard", L"Pins", 0, m_settings.path.c_str())), 0,
                             static_cast<int>(ClipboardHistory::kMaxPins));
    std::vector<wchar_t> buf(16384);
    bool plain = false;
    for (int i = 0; i < n; ++i) {
        const std::wstring key = L"Pin" + std::to_wstring(i);
        GetPrivateProfileStringW(L"Clipboard", key.c_str(), L"", buf.data(), static_cast<DWORD>(buf.size()), m_settings.path.c_str());
        std::wstring raw = buf.data(), text;
        if (Secret::IsSealed(raw)) {
            text = Secret::Open(raw);
            if (!text.empty()) m_clipHist.AddPinned(text);
            continue;
        }
        plain = true;
        for (size_t k = 0; k < raw.size(); ++k) {
            if (raw[k] == L'\\' && k + 1 < raw.size()) {
                const wchar_t c = raw[++k];
                text += c == L'n' ? L'\n' : c == L'r' ? L'\r' : c;
            } else {
                text += raw[k];
            }
        }
        m_clipHist.AddPinned(text);
    }
    if (plain) SavePins();
    if (n) PushClips(false);
}

void App::SavePins() {
    const std::vector<std::wstring> pins = m_clipHist.PinnedTexts();
    const int old = static_cast<int>(GetPrivateProfileIntW(L"Clipboard", L"Pins", 0, m_settings.path.c_str()));
    for (size_t i = 0; i < pins.size(); ++i) {
        const std::wstring sealed = Secret::Seal(pins[i]);
        if (!sealed.empty()) IniWrite(L"Clipboard", (L"Pin" + std::to_wstring(i)).c_str(), sealed.c_str(), m_settings.path.c_str());
    }
    for (int i = static_cast<int>(pins.size()); i < old; ++i)
        IniWrite(L"Clipboard", (L"Pin" + std::to_wstring(i)).c_str(), nullptr, m_settings.path.c_str());
    IniWrite(L"Clipboard", L"Pins", std::to_wstring(pins.size()).c_str(), m_settings.path.c_str());
}

void App::PushClips(bool added) {
    std::vector<IslandClip> out;
    for (const auto& e : m_clipHist.Entries()) {
        IslandClip c;
        c.kind = static_cast<IslandClip::Kind>(e.kind);
        if (e.kind == ClipboardHistory::Entry::Text) {  // a short one-paragraph snippet
            bool space = false;
            for (wchar_t ch : e.text) {
                if (c.text.size() >= 200) break;
                const bool ws = ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
                if (ws) {
                    if (!space && !c.text.empty()) c.text += L' ';
                    space = true;
                } else {
                    c.text += ch;
                    space = false;
                }
            }
        } else {
            c.text = e.text;
        }
        c.w = e.thumbW;
        c.h = e.thumbH;
        c.thumb = e.thumb;
        c.pinned = e.pinned;
        out.push_back(std::move(c));
    }
    m_island.SetClips(out, added);
}

// Accent from the wallpaper: cached per wallpaper (path + timestamp) in settings.ini, so
// startup never decodes an image; a new wallpaper is sampled on a background thread.
void App::UpdateAccent() {
    if (m_host) SetTimer(m_host, kTimerWallpaper, 10 * 60 * 1000, nullptr);
    if (!m_settings.wallpaperAccent) return;
    const std::wstring sig = WallpaperAccent::Signature();
    if (sig == m_wallSig || m_accentBusy) return;
    m_wallSig = sig;
    wchar_t cache[600]{};
    GetPrivateProfileStringW(L"Appearance", L"WallpaperAccentCache", L"", cache, 600, m_settings.path.c_str());
    const wchar_t* bar = wcschr(cache, L'|');
    if (bar && sig == bar + 1) {
        const unsigned long rgb = wcstoul(cache, nullptr, 16);
        m_wallAccent[0] = ((rgb >> 16) & 0xFF) / 255.f;
        m_wallAccent[1] = ((rgb >> 8) & 0xFF) / 255.f;
        m_wallAccent[2] = (rgb & 0xFF) / 255.f;
        const bool had = m_hasWallAccent;
        m_hasWallAccent = true;
        if (had && m_host) PostMessageW(m_host, WM_APP_ACCENT, 1, static_cast<LPARAM>(rgb));
        return;
    }
    if (!m_host) {
        m_wallSig.clear();
        return;
    }
    m_accentBusy = true;
    if (m_wallThread.joinable()) m_wallThread.join();
    m_wallThread = std::thread([host = m_host] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        float c[3];
        const bool ok = WallpaperAccent::Compute(c);
        CoUninitialize();
        const LPARAM rgb = ok ? (static_cast<LPARAM>(c[0] * 255.f + 0.5f) << 16) |
                                    (static_cast<LPARAM>(c[1] * 255.f + 0.5f) << 8) | static_cast<LPARAM>(c[2] * 255.f + 0.5f)
                              : 0;
        PostMessageW(host, WM_APP_ACCENT, ok ? 1 : 0, rgb);
    });
}

void App::UpdateExtraBars() {
    std::vector<HMONITOR> mons;
    if (m_replacing && m_settings.barAllMonitors)
        EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM lp) -> BOOL {
            MONITORINFO mi{sizeof(mi)};
            if (GetMonitorInfoW(m, &mi) && !(mi.dwFlags & MONITORINFOF_PRIMARY))
                reinterpret_cast<std::vector<HMONITOR>*>(lp)->push_back(m);
            return TRUE;
        }, reinterpret_cast<LPARAM>(&mons));
    for (auto it = m_extraBars.begin(); it != m_extraBars.end();) {
        if (std::find(mons.begin(), mons.end(), (*it)->Monitor()) == mons.end()) {
            (*it)->Show(false);
            it = m_extraBars.erase(it);
        } else {
            ++it;
        }
    }
    for (HMONITOR m : mons) {
        if (std::any_of(m_extraBars.begin(), m_extraBars.end(), [m](const auto& b) { return b->Monitor() == m; }))
            continue;
        auto b = std::make_unique<TopBar>();
        b->onWake = m_bar.onWake;
        b->onLauncher = m_bar.onLauncher;
        b->onControlCenter = m_bar.onControlCenter;
        b->onWifi = m_bar.onWifi;
        b->onNotifications = m_bar.onNotifications;
        b->onContextMenu = m_bar.onContextMenu;
        b->onScrollVolume = m_bar.onScrollVolume;
        b->onPulse = m_bar.onPulse;
        b->onWeather = m_bar.onWeather;
        b->onSwitchDesktop = m_bar.onSwitchDesktop;
        b->onTaskView = m_bar.onTaskView;
        b->panelOpen = m_bar.panelOpen;
        b->onFullscreenHint = [this] { PostMessageW(m_host, WM_APP_FULLSCREEN, 0, 0); };
        if (!b->Create(m_instance, m_eff, &m_gpu, &m_backdrop, nullptr, m)) continue;
        b->SetCaptureExcluded(CaptureHidden());
        bool muted = false;
        b->SetVolume(m_volume.Level(&muted), muted);
        b->SetBattery(m_hasBattery, static_cast<int>(m_battery ? m_battery : 100), m_onAc);
        ApplyDeskWeather(*b);
        b->Show(true);
        m_extraBars.push_back(std::move(b));
    }
    UpdateMonitor();
}

void App::StartTool(int tool) {
    if (tool == 2) return Studio::ToggleTeleprompter();
    if (tool == 3) return Studio::ToggleMirror();
    if (tool == 4) return Studio::ToggleListeningRoom();
    if (tool == 5) {  // Win+Shift+R: the Snipping Tool's screen recorder
        const WORD keys[] = {VK_LWIN, VK_SHIFT, 'R'};
        INPUT in[6]{};
        for (int i = 0; i < 3; ++i) {
            in[i].type = in[5 - i].type = INPUT_KEYBOARD;
            in[i].ki.wVk = in[5 - i].ki.wVk = keys[i];
            in[5 - i].ki.dwFlags = KEYEVENTF_KEYUP;
        }
        SendInput(6, in, sizeof(INPUT));
        return;
    }
    if (m_tools.Active()) return;
    m_launcher.Close();
    m_cc.Close();
    m_pendingTool = tool;
    SetTimer(m_host, kTimerTool, 320, nullptr);
}

bool App::FocusActive() const {
    return Focus::Available() ? Focus::IsOn() : m_focus;
}

void App::SyncFocus() {
    const bool on = FocusActive();
    m_island.SetFocusTint(on);
    if (on == m_focusShown) return;
    m_focusShown = on;
    if (on) {
        m_focusHeld = 0;
        SetTimer(m_host, kTimerFocus, 2000, nullptr);
        return;
    }
    KillTimer(m_host, kTimerFocus);
    if (m_focusHeld > 0) {
        IslandActivity a;
        a.kind = IslandActivity::System;
        a.title = L10n::Tr(L"Focus ended");
        a.sub = L10n::Fmt(m_focusHeld == 1 ? L"%d notification arrived; it's in the notification center"
                                           : L"%d notifications arrived; they're in the notification center",
                          m_focusHeld);
        m_island.ShowActivity(a);
    }
    m_focusHeld = 0;
}

void App::SetFocusMode(bool on) {
    m_focus = on;
    const bool windows = Focus::Set(on);
    Log(L"Focus %s%s", on ? L"on" : L"off", windows ? L"" : L" (GlassIsland only: Windows did not take it)");
    IslandActivity a;
    a.kind = IslandActivity::System;
    a.title = L10n::Tr(on ? L"Focus on" : L"Focus off");
    a.sub = L10n::Tr(on ? (m_settings.focusPomodoro ? L"25 minutes; notifications are silenced" : L"Notifications are silenced")
                        : L"Notifications are back");
    m_island.ShowActivity(a);
    if (on && m_settings.focusPomodoro) {
        m_island.StartTimer(25);
        m_focusTimer = true;
    } else if (!on) {
        m_focusTimer = false;
    }
    m_focusShown = on;
    if (on) {
        m_focusHeld = 0;
        SetTimer(m_host, kTimerFocus, 2000, nullptr);
    } else {
        KillTimer(m_host, kTimerFocus);
        if (m_focusHeld > 0) {
            IslandActivity s;
            s.kind = IslandActivity::System;
            s.title = L10n::Tr(L"Focus off");
            s.sub = L10n::Fmt(m_focusHeld == 1 ? L"%d notification waiting in the notification center"
                                               : L"%d notifications waiting in the notification center",
                              m_focusHeld);
            m_island.ShowActivity(s);
        }
        m_focusHeld = 0;
    }
    m_island.SetFocusTint(on);
}

void App::ApplyDeskWeather(TopBar& b) const {
    b.SetDesktop(m_desk.index, m_desk.count, m_desk.name);
    if (m_hasWx && m_settings.weather) b.SetWeather(m_wx.icon, std::to_wstring(m_wx.temp) + L"\u00B0");
    else b.SetWeather(L"", L"");
}

void App::UpdateLiveSources() {
    m_desktops.Start(m_host);
    if (m_settings.snapToNotch && !Settings::s_safeMode) {
        m_snap.Start(m_instance);
        m_snap.SetCaptureExcluded(CaptureHidden());
    } else {
        m_snap.Stop();
    }
    static int s_units = -1;
    if (m_settings.weather && s_units != m_settings.weatherUnits && s_units != -1) m_weather.Stop();
    s_units = m_settings.weatherUnits;
    if (m_settings.weather) {
        m_weather.Start(m_host, m_settings.weatherUnits);
    } else {
        m_weather.Stop();
        m_nc.SetWeather(nullptr);
        ForEachBar([&](TopBar& b) { ApplyDeskWeather(b); });
    }
    if (m_settings.liveApi) m_liveServer.Start(m_host);
    else m_liveServer.Stop();
    if (m_settings.liveDownloads) m_downloads.Start(m_host);
    else m_downloads.Stop();
    if (m_settings.liveBluetooth) m_bluetooth.Start(m_host);
    else m_bluetooth.Stop();
    if (m_settings.liveCalendar) {
        CreateDirectoryW((m_settings.path.substr(0, m_settings.path.find_last_of(L'\\')) + L"\\calendars").c_str(), nullptr);
        m_agenda.Start(m_host, m_settings.calendarIcs);
    } else {
        m_agenda.Stop();
        m_agendaItems.clear();
        m_nc.SetUpNext({});
        KillTimer(m_host, kTimerAgenda);
    }
}

void App::OnAgenda() {
    FILETIME ftNow;
    GetSystemTimeAsFileTime(&ftNow);
    auto u = [](const FILETIME& f) { return (static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    const ULONGLONG now = u(ftNow), minute = 600000000ull;
    for (auto it = m_reminded.begin(); it != m_reminded.end();) {
        if (it->second + 60 * minute < now) it = m_reminded.erase(it);
        else ++it;
    }
    auto clock = [](const FILETIME& utc) {
        FILETIME loc;
        SYSTEMTIME st;
        FileTimeToLocalFileTime(&utc, &loc);
        FileTimeToSystemTime(&loc, &st);
        wchar_t t[32]{};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, t, 32);
        return std::wstring(t);
    };
    SYSTEMTIME lt;
    GetLocalTime(&lt);
    lt.wHour = lt.wMinute = lt.wSecond = lt.wMilliseconds = 0;
    FILETIME midLocal, midUtc;
    SystemTimeToFileTime(&lt, &midLocal);
    LocalFileTimeToFileTime(&midLocal, &midUtc);
    const ULONGLONG endOfTomorrow = u(midUtc) + 2 * 864000000000ull;
    std::vector<NotificationCenter::UpNext> next;
    bool soon = false;
    std::wstring nextTitle;
    ULONGLONG nextStart = 0;
    for (const AgendaItem& e : m_agendaItems) {
        const ULONGLONG s = u(e.start), en = u(e.end) > s ? u(e.end) : s + 1;
        if (en <= now || s >= endOfTomorrow) continue;
        NotificationCenter::UpNext n;
        n.title = e.title;
        n.now = s <= now;
        n.when = e.allDay ? L10n::Tr(s < u(midUtc) + 864000000000ull ? L"Today" : L"Tomorrow")
                 : n.now ? std::wstring(L10n::Tr(L"Now"))
                 : (s >= u(midUtc) + 864000000000ull ? L10n::Fmt(L"Tmrw %s", clock(e.start).c_str()) : clock(e.start));
        if (next.size() < 3) next.push_back(std::move(n));
        if (e.allDay) continue;
        if (s > now && (nextStart == 0 || s < nextStart)) {
            nextStart = s;
            nextTitle = e.title;
        }
        if (s > now && s - now <= 24 * 60 * minute) soon = true;
        const std::wstring key = e.title + L"|" + std::to_wstring(s);
        if (s > now && s - now <= 10 * minute + minute / 2 && !m_reminded.count(key)) {
            m_reminded.emplace(key, s);
            const int mins = static_cast<int>((s - now + minute / 2) / minute);
            IslandActivity a;
            a.kind = IslandActivity::Live;
            a.id = L"cal:" + key;
            a.trusted = true;
            a.title = mins <= 1 ? L10n::Fmt(L"Starting now: %s", e.title.c_str())
                                : L10n::Fmt(L"In %d min: %s", mins, e.title.c_str());
            a.sub = clock(e.start) + (e.where.empty() ? L"" : L"  \u00b7  " + e.where);
            a.durationMs = 8000;
            m_island.UpdateLive(std::move(a), true);
        }
    }
    const bool any = !next.empty();
    m_nc.SetUpNext(std::move(next));
    m_island.SetNextEvent(nextTitle, nextStart);
    if (soon || any) SetTimer(m_host, kTimerAgenda, 30000, nullptr);
    else KillTimer(m_host, kTimerAgenda);
}

// Tasks typed in the Start menu ("todo ...") and ticked off in the island: [Tasks], sealed.
void App::LoadTasks() {
    const int n = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Tasks", L"Count", 0, m_settings.path.c_str())), 0, 20);
    std::vector<wchar_t> buf(4096);
    m_taskList.clear();
    for (int i = 0; i < n; ++i) {
        GetPrivateProfileStringW(L"Tasks", (L"T" + std::to_wstring(i)).c_str(), L"", buf.data(), static_cast<DWORD>(buf.size()),
                                 m_settings.path.c_str());
        const std::wstring text = Secret::Open(buf.data());
        if (!text.empty()) m_taskList.push_back(text);
    }
    m_island.SetTasks(m_taskList);
}

void App::SaveTasks() {
    const int old = static_cast<int>(GetPrivateProfileIntW(L"Tasks", L"Count", 0, m_settings.path.c_str()));
    for (size_t i = 0; i < m_taskList.size(); ++i)
        IniWrite(L"Tasks", (L"T" + std::to_wstring(i)).c_str(), Secret::Seal(m_taskList[i]).c_str(), m_settings.path.c_str());
    for (int i = static_cast<int>(m_taskList.size()); i < old; ++i)
        IniWrite(L"Tasks", (L"T" + std::to_wstring(i)).c_str(), nullptr, m_settings.path.c_str());
    IniWrite(L"Tasks", L"Count", std::to_wstring(m_taskList.size()).c_str(), m_settings.path.c_str());
    m_island.SetTasks(m_taskList);
}

void App::AddTask(const std::wstring& text) {
    if (text.empty()) return;
    if (m_taskList.size() >= 20) m_taskList.pop_back();
    m_taskList.insert(m_taskList.begin(), text.substr(0, 200));
    SaveTasks();
    m_island.OpenTasks();
}

// Ctrl+Alt+M: the default microphone, for every app at once.
void App::ToggleMic() {
    const int muted = SysControls::MicMuted();
    IslandActivity a;
    a.kind = IslandActivity::System;
    if (muted < 0 || !SysControls::SetMicMuted(muted == 0)) {
        a.title = L"No microphone";
        a.sub = L"Windows has no default microphone";
    } else {
        a.title = muted == 0 ? L"Microphone muted" : L"Microphone on";
        a.sub = L"Ctrl+Alt+M (or Ctrl+Shift+Alt+M) switches it";
    }
    m_island.ShowActivity(a);
}

// While any app holds the microphone the island counts the call. A few seconds pass first, so a
// short blip (a voice search) is not announced.
void App::CallTick() {
    const ULONGLONG seconds = (GetTickCount64() - m_callStart) / 1000;
    if (seconds < 5) return;
    wchar_t clock[16];
    swprintf_s(clock, L"%llu:%02llu", seconds / 60, seconds % 60);
    IslandActivity a;
    a.id = L"glass:call";
    a.trusted = true;
    a.progress = IslandActivity::kIndeterminate;
    a.compact = clock;
    a.title = SysControls::MicMuted() == 1 ? L"On a call  \u00B7  muted" : L"On a call";
    a.sub = std::wstring(clock) + L"  \u00B7  Ctrl+Shift+Alt+M mutes";
    m_island.UpdateLive(std::move(a), false);
}
