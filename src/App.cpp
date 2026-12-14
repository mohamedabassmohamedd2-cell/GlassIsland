#include "BackgroundTasks.h"
#include "AppBarAsync.h"
#include "GlassMenu.h"
#include "App.h"
#include "L10n.h"
#include "Theme.h"
#include "WallpaperAccent.h"
#include <thread>
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <algorithm>
#include <initializer_list>
#include <iterator>
#include "Startup.h"
#include "Log.h"
#include "Installer.h"
#include "Shell.h"
#include "Crash.h"
#include <wtsapi32.h>
#include <dbt.h>

static bool FocusAllows(const std::wstring& list, const Toast& t);

namespace {
enum : UINT { ID_SHOW = 100, ID_STARTUP, ID_EDIT, ID_RELOAD, ID_EXIT, ID_LIQUID, ID_SCREENSHOTS, ID_DOCK, ID_SETTINGS, ID_REPLACE,
              ID_LEAVE_SAFE };
constexpr int kHotkeyRescue = 1;  // Ctrl+Shift+Win+T: bring the Windows taskbar back
constexpr int kHotkeyText = 2, kHotkeyColor = 3;  // Win+Shift+T / Win+Shift+C (if nothing else has them)


// Power setting GUIDs (defined here to avoid needing INITGUID / extra libs)
constexpr GUID kGuidBrightness = {0x8ffee2c6, 0x2d01, 0x46be, {0xad, 0xb9, 0x39, 0x8a, 0xdd, 0xc5, 0xb4, 0xff}};
constexpr GUID kGuidAcDc = {0x5d3e9a59, 0xe9d5, 0x4b00, {0xa6, 0xbd, 0xff, 0x34, 0xff, 0x51, 0x65, 0x48}};
constexpr GUID kGuidBatteryPct = {0xa7ad8041, 0xb45a, 0x4cae, {0x87, 0xa3, 0xee, 0xcb, 0xb4, 0x68, 0xa9, 0xe1}};

// Until our own launcher / control center exist, the bar opens Windows' ones.
void SendKeys(std::initializer_list<WORD> keys) {
    INPUT in[8]{};
    UINT n = 0;
    for (WORD k : keys) {
        in[n].type = INPUT_KEYBOARD;
        in[n++].ki.wVk = k;
    }
    for (auto it = std::rbegin(keys); it != std::rend(keys); ++it) {
        in[n].type = INPUT_KEYBOARD;
        in[n].ki.wVk = *it;
        in[n++].ki.dwFlags = KEYEVENTF_KEYUP;
    }
    SendInput(n, in, sizeof(INPUT));
}
}  // namespace

namespace {
// milliseconds since this process was created (startup timing)
double SinceStart() {
    FILETIME c, e, k, u, now;
    GetProcessTimes(GetCurrentProcess(), &c, &e, &k, &u);
    GetSystemTimePreciseAsFileTime(&now);
    const auto t = [](FILETIME f) { return (static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime; };
    return (t(now) - t(c)) / 10000.0;
}
}  // namespace

App::~App() {
    // Refuse new background work and give running workers a moment to finish while every window
    // they report to still exists; a request stuck on the network is left to process exit.
    if (!BackgroundTasks::Shutdown(1500)) Log(L"Exit: %zu background task(s) still running", BackgroundTasks::Running());
    if (m_wallThread.joinable()) m_wallThread.join();
    if (m_fgHook) UnhookWinEvent(m_fgHook);
    if (m_winHook) UnhookWinEvent(m_winHook);
    if (m_moveHook) UnhookWinEvent(m_moveHook);
    m_winKey.Stop();
    m_taskbarClicks.Stop();
    if (m_host) WTSUnRegisterSessionNotification(m_host);
    AppBarAsync::Shutdown();  // pending reservations first, then the bars remove theirs
    SetReplaceMode(false);  // never leave the user without a taskbar
    for (HPOWERNOTIFY& h : m_powerNotify)
        if (h) UnregisterPowerSettingNotification(h);
}

bool App::Init(HINSTANCE instance) {
    m_instance = instance;
    {
        // Never let Windows 11 treat the shell as background work: opt out of EcoQoS (efficiency
        // cores, low clocks), and keep the UI thread ahead of normal threads. The thread sleeps in
        // GetMessage when nothing moves, so this costs nothing while idle.
        PROCESS_POWER_THROTTLING_STATE pt{PROCESS_POWER_THROTTLING_CURRENT_VERSION, PROCESS_POWER_THROTTLING_EXECUTION_SPEED, 0};
        SetProcessInformation(GetCurrentProcess(), ProcessPowerThrottling, &pt, sizeof(pt));
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    }
    AppBarAsync::Hold();  // screen reservations once we are on screen (see AppBarAsync.h)
    m_appBarsHeld = true;
    Settings::s_safeMode = Crash::SafeMode();
    Renderer::s_noShaders = Crash::SafeMode();
    if (Crash::SafeMode()) Log(L"Safe mode: taskbar replacement, keyboard/mouse hooks and glass shaders are off");
    m_settings.Load();
    L10n::Init(m_settings.language, m_settings.languageCode);
    m_langStart = m_settings.language;
    {
        SYSTEM_POWER_STATUS ps{};
        m_powerSaver = GetSystemPowerStatus(&ps) && ps.SystemStatusFlag == 1;
    }
    UpdateAccent();  // cached result for this wallpaper, or computed in the background
    m_eff = Effective();
    Theme::g_light = m_eff.light;
    Theme::g_corner = m_settings.corners == 0 ? 0.f : m_settings.corners == 1 ? 2.f : m_settings.corners == 2 ? 6.f : -1.f;
    Theme::g_hairlines = m_settings.hairlines;
    Theme::g_fluent = m_settings.look == 1;
    SetThemeAccent(m_eff);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &App::HostProc;
    wc.hInstance = instance;
    wc.lpszClassName = kHostClass;
    RegisterClassExW(&wc);
    m_host = CreateWindowExW(WS_EX_TOOLWINDOW, kHostClass, L"GlassIsland Host", WS_POPUP, 0, 0, 0, 0, nullptr,
                             nullptr, instance, this);
    if (!m_host) {
        Log(L"Host window creation failed: %lu", GetLastError());
        return false;
    }

    m_taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    UpdateAccent();     // only does work when the wallpaper changed since the cached result
    UpdateClipboard();
    TaskbarShell::RecoverFromPreviousRun();  // a crash or kill last time left Windows' taskbar hidden
    RegisterHotKey(m_host, kHotkeyRescue, MOD_CONTROL | MOD_SHIFT | MOD_WIN | MOD_NOREPEAT, 'T');
    if (!RegisterHotKey(m_host, kHotkeyText, MOD_SHIFT | MOD_WIN | MOD_NOREPEAT, 'T')) Log(L"Win+Shift+T is taken: Text Extractor from the launcher only");
    if (!RegisterHotKey(m_host, kHotkeyColor, MOD_SHIFT | MOD_WIN | MOD_NOREPEAT, 'C')) Log(L"Win+Shift+C is taken: Color Picker from the launcher only");
    WTSRegisterSessionNotification(m_host, NOTIFY_FOR_THIS_SESSION);  // lock / unlock / remote
    m_tray.Add(m_host, WM_APP_TRAY);

    m_island.onContextMenu = [this](POINT pt) { ShowMenu(pt); };
    m_island.onMediaCommand = [this](MediaCommand c) {
        if (c == MediaCommand::PlayPause) m_media.PlayPause();
        else if (c == MediaCommand::Next) m_media.Next();
        else m_media.Previous();
    };
    if (!m_gpu.Create(m_host)) return false;
    m_island.onScrollVolume = [this](float d) { m_volume.Step(d); };
    m_island.peakSource = [this] { return m_volume.Peak(); };
    m_island.onWake = [this] { Snapshot(); };
    m_island.onClipChosen = [this](int i) {
        m_clipHist.Copy(static_cast<size_t>(i));
        PushClips(false);
    };
    m_island.onClipRemoved = [this](int i) {
        const bool pinned = static_cast<size_t>(i) < m_clipHist.Entries().size() && m_clipHist.Entries()[i].pinned;
        m_clipHist.Remove(static_cast<size_t>(i));
        if (pinned) SavePins();
        PushClips(false);
    };
    m_island.onClipsCleared = [this] {
        m_clipHist.Clear();  // pins stay
        PushClips(false);
    };
    m_island.onClipPinned = [this](int i) {
        m_clipHist.TogglePin(static_cast<size_t>(i));
        SavePins();
        PushClips(false);
    };
    m_island.onActivity = [this](const IslandActivity& a, int button) {
        if (a.kind == IslandActivity::Live) {
            if (button && a.trusted && a.id.rfind(L"usb:", 0) == 0 && a.id.size() > 4) Drives::Eject(m_host, a.id[4]);
            else RunActivityAction(a, button == 1 && !a.action1.empty() ? a.action1 : button == 2 ? a.action2 : a.action);
            return;
        }
        if (a.kind == IslandActivity::System) {
            if (button && Crash::SafeMode()) LeaveSafeMode();
            return;
        }
        if (a.kind == IslandActivity::Notification) {
            if (!a.target.empty())
                ShellExecuteW(nullptr, L"open", (L"shell:AppsFolder\\" + a.target).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (button && a.pid) {  // heat alert: Quit = ask its windows to close, else end it
            struct Ctx { DWORD pid; bool any; } ctx{a.pid, false};
            EnumWindows([](HWND w, LPARAM lp) -> BOOL {
                auto* c = reinterpret_cast<Ctx*>(lp);
                DWORD pid = 0;
                GetWindowThreadProcessId(w, &pid);
                if (pid == c->pid && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) {
                    PostMessageW(w, WM_CLOSE, 0, 0);
                    c->any = true;
                }
                return TRUE;
            }, reinterpret_cast<LPARAM>(&ctx));
            if (!ctx.any)
                if (HANDLE h = OpenProcess(PROCESS_TERMINATE, FALSE, a.pid)) {
                    TerminateProcess(h, 1);
                    CloseHandle(h);
                }
        } else if (a.kind == IslandActivity::Heat) {
            ShellExecuteW(nullptr, L"open", L"taskmgr.exe", nullptr, nullptr, SW_SHOWNORMAL);
        }
    };
    m_cpu.onHog = [this](const CpuWatch::Hog& h) {
        if (!m_settings.islandHeat) return;
        IslandActivity a;
        a.kind = IslandActivity::Heat;
        a.title = h.name + L" is working hard";
        wchar_t sub[64];
        swprintf_s(sub, L"%.0f%% CPU for a while", h.share * 100.f);
        a.sub = sub;
        a.button = L"Quit";
        a.pid = h.pid;
        m_island.ShowActivity(a);
    };
    GlassMenu::Init(instance, &m_gpu, &m_eff);
    if (!m_island.Create(instance, m_eff, &m_gpu, &m_backdrop)) return false;
    m_dock.onWake = [this] { Snapshot(); };
    m_dock.onContextMenu = [this](POINT pt) { ShowMenu(pt); };
    m_launcher.onAddToDock = [this](const std::wstring& launch) { m_dock.AddApp(launch); };
    m_dock.onStart = [this] {  // the Launchpad tile: the app grid (Win key / search open Spotlight)
        m_cc.Close();
        m_nc.Close();
        m_pulse.Close();
        if (m_launcher.IsCreated()) m_launcher.OpenGrid();
        else SendKeys({VK_LWIN});
    };
    m_dock.onSearch = [this] {  // Spotlight-style: always opens, typing goes straight to search
        m_cc.Close();
        m_nc.Close();
        m_pulse.Close();
        if (m_launcher.IsCreated()) m_launcher.Open();
        else SendKeys({VK_LWIN, 'S'});  // Windows Search
    };
    m_dock.onIdle = [this] {  // dock settled: hand its frame memory back a little later
        if (m_settings.trimWhenIdle) SetTimer(m_host, kTimerTrim, 8000, nullptr);
    };
    m_settingsWnd.onChanged = [this] { ApplySettings(); };
    m_bar.onWake = [this] { Snapshot(); };
    m_bar.onContextMenu = [this](POINT pt) { ShowMenu(pt); };
    m_bar.onScrollVolume = [this](float d) { m_volume.Step(d); };
    m_bar.onLauncher = [this] {
        m_cc.Close();
        m_nc.Close();
        m_pulse.Close();
        if (m_launcher.IsCreated()) m_launcher.Toggle();
        else SendKeys({VK_LWIN});
    };
    m_launcher.onWake = [this] { Snapshot(); };
    m_launcher.onIdle = [this] {
        if (m_settings.trimWhenIdle) SetTimer(m_host, kTimerTrim, 8000, nullptr);
    };
    m_bar.panelOpen = [this] {  // keeps the bar icon lit while its panel shows
        return m_cc.IsShown() || m_nc.IsShown() || m_pulse.IsShown() || m_launcher.IsShown() || GlassMenu::IsOpen();
    };
    m_bar.onControlCenter = [this] {
        if (!m_cc.IsCreated()) return SendKeys({VK_LWIN, 'A'});
        m_launcher.Close();
        m_nc.Close();
        m_pulse.Close();
        m_cc.Toggle();
    };
    m_bar.onWifi = [this] {
        if (!m_cc.IsCreated()) return SendKeys({VK_LWIN, 'A'});
        m_launcher.Close();
        m_nc.Close();
        m_pulse.Close();
        m_cc.ToggleWifi();
    };
    m_pulse.onWake = [this] { Snapshot(); };
    m_pulse.onIdle = [this] {
        if (m_settings.trimWhenIdle) SetTimer(m_host, kTimerTrim, 8000, nullptr);
    };
    m_pulse.onShownChanged = [this](bool) { UpdateMonitor(); };
    m_pulse.onFreeMemory = [this] { m_monitor.FreeMemory(); };
    m_bar.onPulse = [this](POINT at) {
        m_launcher.Close();
        m_cc.Close();
        m_nc.Close();
        m_pulse.Toggle(at);
    };
    m_dock.onStatsHover = [this](bool on) {
        m_dockStats = on;
        UpdateMonitor();
    };
    m_dock.statsFor = [this](const std::vector<HWND>& windows) -> std::wstring {
        if (!m_settings.pulseDock) return {};
        std::vector<DWORD> pids;
        for (HWND w : windows) {
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            pids.push_back(pid);
        }
        for (const SysMonitor::App& a : m_pulseSample.apps)
            for (DWORD p : a.pids)
                if (std::find(pids.begin(), pids.end(), p) != pids.end()) {
                    wchar_t t[64];
                    const double mb = a.mem / 1048576.0;
                    if (mb >= 1024) swprintf_s(t, L"%d%% CPU  ·  %.1f GB", static_cast<int>(std::lround(a.cpu * 100)), mb / 1024);
                    else swprintf_s(t, L"%d%% CPU  ·  %.0f MB", static_cast<int>(std::lround(a.cpu * 100)), mb);
                    return t;
                }
        return {};
    };
    m_nc.onCounts = [this](const std::map<std::wstring, int>& c) { m_dock.SetBadges(c); };
    m_nc.onWake = [this] { Snapshot(); };
    m_nc.onNewToast = [this](const Toast& t, const IconPixels* icon) {
        if (FocusActive() && !FocusAllows(m_settings.focusAllow, t)) {  // Focus: kept in the center, not shown
            ++m_focusHeld;
            return;
        }
        if (!m_settings.islandNotifications || m_nc.IsOpen()) return;
        IslandActivity a;
        a.title = t.title.empty() ? t.app : t.title;
        a.sub = t.title.empty() ? t.body : (t.body.empty() ? t.app : t.body);
        a.target = t.aumid;
        if (icon && icon->w && icon->bgra.size() == static_cast<size_t>(icon->w) * icon->h * 4) {
            a.iconW = icon->w;
            a.iconH = icon->h;
            a.icon = icon->bgra;
        }
        m_island.ShowActivity(a);
    };
    m_nc.onIdle = [this] {
        if (m_settings.trimWhenIdle) SetTimer(m_host, kTimerTrim, 8000, nullptr);
    };
    m_cc.onWake = [this] { Snapshot(); };
    m_cc.onIdle = [this] {
        if (m_settings.trimWhenIdle) SetTimer(m_host, kTimerTrim, 8000, nullptr);
    };
    m_cc.onVolume = [this](float v) { m_volume.SetLevel(v); };
    m_cc.onMedia = [this](int c) {
        if (c == 0) m_media.Previous();
        else if (c == 1) m_media.PlayPause();
        else m_media.Next();
    };
    m_bar.onNotifications = [this] {
        if (!m_nc.IsCreated()) return SendKeys({VK_LWIN, 'N'});
        m_launcher.Close();
        m_cc.Close();
        m_pulse.Close();
        m_nc.Toggle();
    };
    m_bar.onWeather = m_bar.onNotifications;  // the forecast card sits in the Notification Center
    m_bar.onSwitchDesktop = [](int d) { DesktopWatch::Switch(d); };
    m_bar.onTaskView = [] { SendKeys({VK_LWIN, VK_TAB}); };
    m_focus = Focus::IsOn();
    SyncFocus();
    m_cc.focusState = [this] {
        if (Focus::Available()) m_focus = Focus::IsOn();
        return m_focus;
    };
    m_cc.onFocus = [this](bool on) { SetFocusMode(on); };
    m_cc.onTool = [this](int t) { StartTool(t); };
    m_launcher.onTool = [this](int t) { StartTool(t); };
    m_launcher.onClipboard = [this] { m_island.OpenTab(1); };
    m_launcher.clipsFor = [this] {
        std::vector<Launcher::ClipItem> out;
        int i = 0;
        for (const auto& e : m_clipHist.Entries()) {
            Launcher::ClipItem c;
            c.index = i++;
            c.text = e.text;
            c.picture = e.kind == ClipboardHistory::Entry::Image;
            c.files = e.kind == ClipboardHistory::Entry::Files;
            c.pinned = e.pinned;
            out.push_back(std::move(c));
        }
        return out;
    };
    m_launcher.onClipPin = [this](int i) {
        if (i < 0 || static_cast<size_t>(i) >= m_clipHist.Entries().size()) return;
        m_clipHist.TogglePin(static_cast<size_t>(i));
        SavePins();
        PushClips(false);
    };
    m_launcher.onClipPaste = [this](int i, int mode, HWND target) {
        if (i < 0 || static_cast<size_t>(i) >= m_clipHist.Entries().size()) return;
        const auto& e = m_clipHist.Entries()[static_cast<size_t>(i)];
        if (mode == 1 && e.kind == ClipboardHistory::Entry::Text) {  // plain: trimmed text, no other formats
            std::wstring t = e.text;
            while (!t.empty() && iswspace(t.back())) t.pop_back();
            size_t lead = 0;
            while (lead < t.size() && iswspace(t[lead])) ++lead;
            t.erase(0, lead);
            if (OpenClipboard(m_host)) {
                EmptyClipboard();
                if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t))) {
                    if (void* p = GlobalLock(g)) {
                        memcpy(p, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
                        GlobalUnlock(g);
                        if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
                    } else {
                        GlobalFree(g);
                    }
                }
                CloseClipboard();
            }
        } else {
            m_clipHist.Copy(static_cast<size_t>(i));
            PushClips(false);
        }
        if (mode == 2 || !target || !IsWindow(target)) return;  // copy only, or nowhere to paste
        SetForegroundWindow(target);
        m_pasteTarget = target;
        SetTimer(m_host, kTimerPaste, 140, nullptr);  // let focus land before Ctrl+V
    };
    // quiet mode: a key pressed in the last 1.5 s means "typing"
    m_island.isTyping = [] { const DWORD k = WinKeyHook::LastKeyTick(); return k && GetTickCount() - k < 1500; };
    m_tools.onResult = [this](const std::wstring& title, const std::wstring& sub) {
        IslandActivity a;
        a.kind = IslandActivity::System;
        a.title = title;
        a.sub = sub;
        m_island.ShowActivity(a);
    };
    m_island.onShelfAction = [this](int action, const std::vector<std::wstring>& paths) { ShelfActions::Run(m_host, action, paths); };
    m_island.onTimerDone = [this] {
        if (m_focusTimer) SetFocusMode(false);  // pomodoro over
    };
    if (m_settings.dockEnabled && !m_dock.Create(instance, m_eff, &m_gpu, &m_backdrop, m_host))
        Log(L"Dock unavailable");
    if (!m_launcher.Create(instance, m_eff, &m_gpu, &m_backdrop)) Log(L"Launcher unavailable");
    if (!m_cc.Create(instance, m_eff, &m_gpu, &m_backdrop)) Log(L"Control center unavailable");
    if (!m_nc.Create(instance, m_eff, &m_gpu, &m_backdrop)) Log(L"Notification center unavailable");
    if (!m_pulse.Create(instance, m_eff, &m_gpu, &m_backdrop)) Log(L"Activity panel unavailable");
    m_dock.onFullscreenHint = [this] { PostMessageW(m_host, WM_APP_FULLSCREEN, 0, 0); };
    m_bar.onFullscreenHint = [this] { PostMessageW(m_host, WM_APP_FULLSCREEN, 0, 0); };
    m_bar.onDisplayChange = [this] { PostMessageW(m_host, WM_APP_DISPLAY, 0, 0); };
    s_fsHost = m_host;
    m_fgHook = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, &App::OnForeground, 0, 0,
                               WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    UpdateMaximized();
    m_monitor.Start(m_host, WM_APP_PULSE);
    UpdateHotCorners();
    UpdateKeyHook();
    UpdateLiveSources();
    ConfigureGlass();  // before showing: the first capture must not contain our windows
    m_island.Show();
    if (m_dock.IsCreated()) m_dock.Show(true);

    // Live activities: all event-driven, nothing polls.
    m_media.Start(m_host, WM_APP_MEDIA);
    if (!m_volume.Start(m_host, WM_APP_VOLUME, WM_APP_AUDIODEV)) Log(L"Volume watcher unavailable");
    m_privacy.Start(m_host, WM_APP_PRIVACY);

    SYSTEM_POWER_STATUS sps{};
    m_hasBattery = GetSystemPowerStatus(&sps) && sps.BatteryFlag != 128 && sps.BatteryFlag != 255;
    m_onAc = sps.ACLineStatus != 0;
    m_battery = sps.BatteryLifePercent <= 100 ? sps.BatteryLifePercent : 100;
    {
        bool muted = false;
        const float level = m_volume.Level(&muted);
        m_cc.SetVolume(level, muted);
        m_cc.SetBattery(m_hasBattery, static_cast<int>(m_battery), m_onAc);
        m_cc.SetMedia(m_media.Get());
    }
    const GUID* guids[] = {&kGuidBrightness, &kGuidAcDc, &kGuidBatteryPct, &GUID_POWER_SAVING_STATUS};
    for (int i = 0; i < 4; ++i)
        m_powerNotify[i] = RegisterPowerSettingNotification(m_host, guids[i], DEVICE_NOTIFY_WINDOW_HANDLE);

    if (m_settings.replaceTaskbar) SetReplaceMode(true);

    m_island.SetBattery(static_cast<int>(m_battery), m_onAc);
    UpdateCpuWatch();
    // Once startup is done, hand init-only pages back to Windows.
    SetTimer(m_host, kTimerTrim, 3000, nullptr);
    SetTimer(m_host, kTimerAppBars, 3000, nullptr);  // released earlier when the boot animations settle
    m_startMs = SinceStart();
    return true;
}

int App::Run() {
    struct Anim {
        bool (*animating)(App&);
        HANDLE (*handle)(App&);
        void (*tick)(App&);
    };
    // Stall tracer ([Debug] FrameLog=1): every message or frame that holds the UI thread for
    // more than 12 ms is logged with what it was. All windows share this thread, so any such
    // stall is a dropped frame everywhere. Off: two branches per message, nothing else.
    const bool trace = m_settings.debugFrameLog;
    Renderer::s_trace = trace;
    LARGE_INTEGER qf;
    QueryPerformanceFrequency(&qf);
    const auto nowMs = [&] {
        LARGE_INTEGER c;
        QueryPerformanceCounter(&c);
        return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(qf.QuadPart);
    };
    static const wchar_t* const kAnimNames[] = {L"island", L"dock",  L"bar",      L"launcher", L"cc",
                                                L"nc",     L"pulse", L"settings", L"extra bars"};
    const auto dispatchTimed = [&](MSG& m) {
        if (!trace) return Dispatch(m);
        const double t0 = nowMs();
        Dispatch(m);
        const double ms = nowMs() - t0;
        if (ms > 12.0) {
            wchar_t cls[64] = L"?";
            if (m.hwnd) GetClassNameW(m.hwnd, cls, 64);
            Log(L"Stall %.0f ms: message 0x%04X (wp %llu) to %s", ms, m.message, static_cast<unsigned long long>(m.wParam), cls);
        }
    };
    static const Anim kAnims[] = {
        {[](App& a) { return a.m_island.IsAnimating(); }, [](App& a) { return a.m_island.FrameWaitHandle(); },
         [](App& a) { a.m_island.Tick(); }},
        {[](App& a) { return a.m_dock.IsAnimating(); }, [](App& a) { return a.m_dock.FrameWaitHandle(); },
         [](App& a) { a.m_dock.Tick(); }},
        {[](App& a) { return a.m_bar.IsAnimating(); }, [](App& a) { return a.m_bar.FrameWaitHandle(); },
         [](App& a) { a.m_bar.Tick(); }},
        {[](App& a) { return a.m_launcher.IsAnimating(); }, [](App& a) { return a.m_launcher.FrameWaitHandle(); },
         [](App& a) { a.m_launcher.Tick(); }},
        {[](App& a) { return a.m_cc.IsAnimating(); }, [](App& a) { return a.m_cc.FrameWaitHandle(); },
         [](App& a) { a.m_cc.Tick(); }},
        {[](App& a) { return a.m_nc.IsAnimating(); }, [](App& a) { return a.m_nc.FrameWaitHandle(); },
         [](App& a) { a.m_nc.Tick(); }},
        {[](App& a) { return a.m_pulse.IsAnimating(); }, [](App& a) { return a.m_pulse.FrameWaitHandle(); },
         [](App& a) { a.m_pulse.Tick(); }},
        {[](App& a) { return a.m_settingsWnd.IsAnimating(); }, [](App& a) { return a.m_settingsWnd.FrameWaitHandle(); },
         [](App& a) { a.m_settingsWnd.Tick(); }},
        {[](App& a) {
             for (auto& b : a.m_extraBars)
                 if (b->IsAnimating()) return true;
             return false;
         },
         [](App& a) -> HANDLE {
             for (auto& b : a.m_extraBars)
                 if (b->IsAnimating()) return b->FrameWaitHandle();
             return nullptr;
         },
         [](App& a) {
             for (auto& b : a.m_extraBars)
                 if (b->IsAnimating()) b->Tick();
         }},
    };
    constexpr DWORD kCount = ARRAYSIZE(kAnims);
    GlassMenu::SetBackground(
        [this] {
            for (const Anim& a : kAnims)
                if (a.animating(*this)) return true;
            return false;
        },
        [this] {
            for (const Anim& a : kAnims)
                if (a.animating(*this)) a.tick(*this);
        });
    MSG msg{};
    for (;;) {
        bool active[kCount];
        bool any = false;
        for (DWORD i = 0; i < kCount; ++i) any |= (active[i] = kAnims[i].animating(*this));
        if (any) {
            // Animating: wake on each window's vsync (frame-latency handle) OR on input.
            HANDLE handles[kCount];
            DWORD owner[kCount];
            DWORD n = 0;
            for (DWORD i = 0; i < kCount; ++i)
                if (active[i])
                    if (HANDLE h = kAnims[i].handle(*this)) {
                        handles[n] = h;
                        owner[n++] = i;
                    }
            const DWORD r = MsgWaitForMultipleObjectsEx(n, n ? handles : nullptr, 32, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            const auto tickTimed = [&](DWORD i) {
                if (!trace) return kAnims[i].tick(*this);
                const double t0 = nowMs();
                kAnims[i].tick(*this);
                const double ms = nowMs() - t0;
                if (ms > 12.0) Log(L"Stall %.0f ms: %s frame", ms, i < std::size(kAnimNames) ? kAnimNames[i] : L"?");
            };
            if (r < WAIT_OBJECT_0 + n) {
                tickTimed(owner[r - WAIT_OBJECT_0]);
            } else if (r == WAIT_TIMEOUT) {
                for (DWORD i = 0; i < kCount; ++i)
                    if (active[i]) tickTimed(i);
            }
        } else {
            if (m_appBarsHeld) ReleaseAppBars();  // startup done and on screen
            // Idle: block in GetMessage. Zero CPU, zero frames.
            if (!GetMessageW(&msg, nullptr, 0, 0)) return static_cast<int>(msg.wParam);
            dispatchTimed(msg);
        }
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) return static_cast<int>(msg.wParam);
            dispatchTimed(msg);
        }
        if (m_gpu.Generation() != m_glassGen) ConfigureGlass();  // device was rebuilt: capture follows
    }
}

void App::Dispatch(MSG& msg) {
    if (m_settingsWnd.IsDialogMessage(&msg)) return;  // Tab / Space / Esc in the settings window
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
}

void App::SetCaptureExcluded(bool excluded) {
    m_island.SetCaptureExcluded(excluded);
    m_dock.SetCaptureExcluded(excluded);
    m_bar.SetCaptureExcluded(excluded);
    for (auto& b : m_extraBars) b->SetCaptureExcluded(excluded);
    m_overlay.SetCaptureExcluded(excluded);
    m_launcher.SetCaptureExcluded(excluded);
    m_cc.SetCaptureExcluded(excluded);
    m_nc.SetCaptureExcluded(excluded);
    m_pulse.SetCaptureExcluded(excluded);
}

void App::ConfigureGlass() {
    m_glassGen = m_gpu.Generation();
    const bool live = m_eff.liquid && !m_eff.visibleInScreenshots;
    // Native glass (v1.0) needs no capture at all: the compositor blurs behind each shape.
    Renderer::s_native = !m_eff.liquid && m_eff.nativeGlass && NativeGlass::Startup();
    // Live glass must not see itself, so our windows are hidden from all capture
    // (including screenshots). Snapshot mode keeps them visible instead.
    SetCaptureExcluded(CaptureHidden());
    if (!m_eff.liquid || !m_gpu.Ready()) {
        m_backdrop.Shutdown();
    } else {
        if (!m_backdrop.IsReady() || m_backdrop.Device() != m_gpu.Device())
            m_backdrop.Init(m_gpu.Device(), MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY));
        if (live) {
            m_backdrop.StartLive(m_host, WM_APP_BACKDROP);
        } else {
            m_backdrop.StopLive();
            Snapshot();
        }
    }
    m_island.OnBackdropUpdated();
    m_dock.OnBackdropUpdated();
    m_bar.OnBackdropUpdated();
    m_launcher.OnBackdropUpdated();
    m_cc.OnBackdropUpdated();
    m_nc.OnBackdropUpdated();
    m_pulse.OnBackdropUpdated();
}

void App::Snapshot() {
    if (!m_backdrop.IsReady() || m_backdrop.IsLive()) return;
    const bool visible = IsWindowVisible(m_island.Hwnd()) || m_dock.IsShown() || m_bar.IsShown() || m_launcher.IsShown() || m_cc.IsShown() ||
                         m_nc.IsShown() || m_pulse.IsShown();
    if (visible) {
        // Hide from capture for a moment (they stay on screen) and grab two frames later. This
        // used to wait right here (DwmFlush twice + up to 60 ms), freezing every animation each
        // time a panel woke up; now the UI thread carries on and a timer finishes the grab.
        if (m_snapPending) return;
        m_snapPending = true;
        SetCaptureExcluded(true);
        SetTimer(m_host, kTimerSnap, 34, nullptr);
        return;
    }
    m_backdrop.CaptureNow(250);
    SnapshotDone();
}

void App::FinishSnapshot() {
    KillTimer(m_host, kTimerSnap);
    m_snapPending = false;
    m_backdrop.CaptureNow(16);
    SetCaptureExcluded(false);
    SnapshotDone();
}

void App::SnapshotDone() {
    m_island.OnBackdropUpdated();
    m_dock.OnBackdropUpdated();
    m_bar.OnBackdropUpdated();
    m_launcher.OnBackdropUpdated();
    m_cc.OnBackdropUpdated();
    m_nc.OnBackdropUpdated();
    m_pulse.OnBackdropUpdated();
}

void App::SetReplaceMode(bool on) {
    if (on == m_replacing) return;
    if (on) {
        if (!m_bar.IsCreated() && !m_bar.Create(m_instance, m_eff, &m_gpu, &m_backdrop, &m_trayHost)) {
            Log(L"Top bar unavailable: keeping the Windows taskbar");
            return;
        }
        if (!m_watchdog) {
            TaskbarShell::StartWatchdog();  // restores the taskbar even if we are killed
            m_watchdog = true;
        }
        m_replacing = true;
        m_taskbarClicks.Stop();  // Explorer's taskbar is hidden while ours replaces it
        PostMessageW(m_host, WM_APP_PRIVACY, m_privacyBits, 0);
        // new window: capture mode before it shows (the rest of the glass setup is unchanged)
        m_bar.SetCaptureExcluded(CaptureHidden());
        m_bar.OnBackdropUpdated();
        bool muted = false;
        const float level = m_volume.Level(&muted);
        m_bar.SetVolume(level, muted);
        m_bar.SetBattery(m_hasBattery, static_cast<int>(m_battery ? m_battery : 100), m_onAc);
        m_bar.Show(true);
        UpdateMonitor();
        TaskbarShell::Hide(m_host);
        // Our tray window shares Explorer's class name, so SHAppBarMessage would find it first:
        // start it only after the queued reservations and taskbar state reached Explorer.
        AppBarAsync::Post([host = m_host] { PostMessageW(host, WM_APP_TRAYSTART, 0, 0); });
        m_explorerTray = TaskbarShell::ExplorerTray();
        m_island.SetTopInset(2.f);  // the island hangs from the bar like a notch
        UpdateExtraBars();
    } else {
        m_replacing = false;
        PostMessageW(m_host, WM_APP_PRIVACY, m_privacyBits, 0);
        TaskbarShell::Restore();
        m_trayHost.Stop();  // hands the icons back to Explorer
        if (m_bar.IsCreated()) m_bar.Show(false);
        UpdateExtraBars();
        UpdateMonitor();
        m_island.SetTopInset(8.f);
    }
}

void App::UpdateKeyHook() {
    const bool tap = m_settings.launcherWinKey && m_launcher.IsCreated();
    const bool winA = m_settings.ccWinA && m_cc.IsCreated();
    const bool winN = m_settings.ncWinN && m_nc.IsCreated();
    WinKeyHook::SetOptions(tap, winA, winN);
    if (tap || winA || winN) m_winKey.Start(m_host, WM_APP_WINKEY);
    else m_winKey.Stop();
    // Windows' own taskbar (not while we replace it): its Start / quick settings / clock open ours
    if (m_settings.taskbarButtons && !m_replacing && m_launcher.IsCreated()) m_taskbarClicks.Start(m_host, WM_APP_TASKBARCLICK);
    else m_taskbarClicks.Stop();
}

void App::OnTaskbarCreated() {
    m_tray.Remove();  // our own icon follows whichever tray is current
    m_tray.Add(m_host, WM_APP_TRAY);
    m_taskbarClicks.Invalidate();
    if (!m_replacing) return;
    HWND tray = TaskbarShell::ExplorerTray();
    if (tray && tray != m_explorerTray) {  // Explorer restarted: hide its new taskbar, take the icons back
        m_explorerTray = tray;
        TaskbarShell::Reassert();
        m_trayHost.Stop();
        m_trayHost.Start(m_host, WM_APP_TRAYICONS);
    }
}

void App::UpdateMonitor() {
    unsigned d = 0;
    if (m_settings.pulseBar && m_bar.IsShown()) d |= SysMonitor::kBar;
    if (m_overlay.IsShown()) d |= SysMonitor::kBar;
    if (m_pulse.IsShown()) d |= SysMonitor::kPanel | SysMonitor::kApps;
    if (m_dockStats && m_settings.pulseDock) d |= SysMonitor::kApps;
    m_monitor.SetDemand(d);
}

void App::UpdateCpuWatch() {
    // Sample only when something uses it: the heat alert or the resting pulse dot.
    if (m_settings.islandHeat || m_settings.islandIdle == 3) {
        m_cpu.Sample();
        SetTimer(m_host, kTimerCpu, 3000, nullptr);
    } else {
        KillTimer(m_host, kTimerCpu);
    }
}

Settings App::Effective() const {
    Settings e = m_settings;
    const bool lite = e.liteMode == 2 || (e.liteMode == 1 && m_powerSaver);
    if (lite) {  // battery saver: no desktop capture, no magnification frames, no live thumbnails
        e.liquid = false;
        e.dockMagnify = 1.f;
        e.dockPreviews = false;
    }
    e.light = e.theme == 2 || (e.theme == 0 && Theme::SystemLight());
    if (e.wallpaperAccent && m_hasWallAccent) std::copy(m_wallAccent, m_wallAccent + 3, e.accent);
    BOOL anim = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &anim, 0);
    const bool reduce = e.reduceMotion == 1 || (e.reduceMotion == 0 && !anim);
    if (reduce) {  // shorter, calmer motion: no magnification wave, springs settle quickly
        e.dockMagnify = 1.f;
        e.animationSpeed = std::max(e.animationSpeed, 2.5f);
    }
    return e;
}

void App::ApplySettings() {
    if (m_settings.language != m_langStart) {  // every surface's text and direction change: restart
        m_langStart = m_settings.language;
        Log(L"Language changed: restarting");
        Crash::Restart(L" --settings");
        SetReplaceMode(false);
        m_tray.Remove();
        PostQuitMessage(0);
        return;
    }
    {
        const Settings e = Effective();
        if (e.liquid != m_eff.liquid && m_settings.liquid)
            Log(L"Lite mode %s", e.liquid ? L"off" : L"on");
        m_eff = e;
        Theme::g_light = e.light;
        Theme::g_corner = m_settings.corners == 0 ? 0.f : m_settings.corners == 1 ? 2.f : m_settings.corners == 2 ? 6.f : -1.f;
        Theme::g_hairlines = m_settings.hairlines;
        Theme::g_fluent = m_settings.look == 1;
        SetThemeAccent(e);
    }
    struct CornersLater { App* a; ~CornersLater() { a->UpdateHotCorners(); } } cornersLater{this};
    UpdateLiveSources();
    m_island.ApplySettings(m_eff);
    m_island.SetBattery(static_cast<int>(m_battery), m_onAc);
    UpdateCpuWatch();
    if (m_settings.dockEnabled && !m_dock.IsCreated()) {
        if (m_dock.Create(m_instance, m_eff, &m_gpu, &m_backdrop, m_host)) {
            m_glassGen = 0xFFFFFFFF;  // new window: re-apply capture mode before it shows
            ConfigureGlass();
        }
    } else if (m_dock.IsCreated()) {
        m_dock.ApplySettings(m_eff);
    }
    if (m_dock.IsCreated()) m_dock.Show(m_settings.dockEnabled);
    if (m_bar.IsCreated()) m_bar.ApplySettings(m_eff);
    if (m_launcher.IsCreated()) m_launcher.ApplySettings(m_eff);
    if (m_cc.IsCreated()) m_cc.ApplySettings(m_eff);
    if (m_nc.IsCreated()) m_nc.ApplySettings(m_eff);
    if (m_pulse.IsCreated()) m_pulse.ApplySettings(m_eff);
    for (auto& b : m_extraBars) b->ApplySettings(m_eff);
    UpdateExtraBars();
    CheckFullscreen(true);  // re-apply the fullscreen state with the new options
    UpdateMaximized();
    UpdateMonitor();
    UpdateKeyHook();
    UpdateClipboard();
    m_settingsWnd.Refresh();  // re-tint its frame if the theme changed; controls follow the values
    SetReplaceMode(m_settings.replaceTaskbar);
    ConfigureGlass();
}

void App::SetThemeAccent(const Settings& e) {
    static const float kWindowsBlue[3] = {0.04f, 0.52f, 1.f};
    std::copy_n(e.wallpaperAccent && m_hasWallAccent ? m_wallAccent : kWindowsBlue, 3, Theme::g_accent);
}

void App::UpdateClipboard() {
    if (m_settings.clipHistory && !m_clipHist.Running()) {
        if (!m_clipHist.Start(m_host)) Log(L"Clipboard shelf unavailable: %lu", GetLastError());
        else LoadPins();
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
// keep them): [Clipboard] Pins=n, Pin0..Pin(n-1), with \ \n \r escaped. Text only.
void App::LoadPins() {
    const int n = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Clipboard", L"Pins", 0, m_settings.path.c_str())), 0,
                             static_cast<int>(ClipboardHistory::kMaxPins));
    std::vector<wchar_t> buf(16384);
    for (int i = 0; i < n; ++i) {
        const std::wstring key = L"Pin" + std::to_wstring(i);
        GetPrivateProfileStringW(L"Clipboard", key.c_str(), L"", buf.data(), static_cast<DWORD>(buf.size()), m_settings.path.c_str());
        std::wstring raw = buf.data(), text;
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
    if (n) PushClips(false);
}

void App::SavePins() {
    const std::vector<std::wstring> pins = m_clipHist.PinnedTexts();
    const int old = static_cast<int>(GetPrivateProfileIntW(L"Clipboard", L"Pins", 0, m_settings.path.c_str()));
    for (size_t i = 0; i < pins.size(); ++i) {
        std::wstring esc;
        for (wchar_t c : pins[i]) {
            if (c == L'\\') esc += L"\\\\";
            else if (c == L'\n') esc += L"\\n";
            else if (c == L'\r') esc += L"\\r";
            else esc += c;
        }
        IniWrite(L"Clipboard", (L"Pin" + std::to_wstring(i)).c_str(), esc.c_str(), m_settings.path.c_str());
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
    if (!m_host) {  // too early for a worker's reply: try again once the host window exists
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
            (*it)->Show(false);  // gives its reservation back
            it = m_extraBars.erase(it);
        } else {
            ++it;
        }
    }
    for (HMONITOR m : mons) {
        if (std::any_of(m_extraBars.begin(), m_extraBars.end(), [m](const auto& b) { return b->Monitor() == m; }))
            continue;
        auto b = std::make_unique<TopBar>();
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
        if (!b->Create(m_instance, m_eff, &m_gpu, nullptr, nullptr, m)) continue;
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

// Screen tools freeze the screen: wait for any panel that opened them to finish closing
void App::StartTool(int tool) {
    if (m_tools.Active()) return;
    m_launcher.Close();
    m_cc.Close();
    m_pendingTool = tool;
    SetTimer(m_host, kTimerTool, 320, nullptr);
}

// [Focus] Allow: ';'-separated names; a toast shows during Focus if its app name or id contains one.
static bool FocusAllows(const std::wstring& list, const Toast& t) {
    size_t start = 0;
    while (start <= list.size()) {
        size_t end = list.find(L';', start);
        if (end == std::wstring::npos) end = list.size();
        std::wstring name = list.substr(start, end - start);
        while (!name.empty() && iswspace(name.front())) name.erase(name.begin());
        while (!name.empty() && iswspace(name.back())) name.pop_back();
        if (!name.empty()) {
            for (const std::wstring* hay : {&t.app, &t.aumid}) {
                std::wstring h = *hay, n = name;
                for (wchar_t& c : h) c = static_cast<wchar_t>(towlower(c));
                for (wchar_t& c : n) c = static_cast<wchar_t>(towlower(c));
                if (h.find(n) != std::wstring::npos) return true;
            }
        }
        start = end + 1;
    }
    return false;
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
        SetTimer(m_host, kTimerFocus, 2000, nullptr);  // Windows can end Focus on its own (its timer, the user)
        return;
    }
    KillTimer(m_host, kTimerFocus);
    if (m_focusHeld > 0) {
        IslandActivity a;
        a.kind = IslandActivity::System;
        a.title = L"Focus ended";
        a.sub = std::to_wstring(m_focusHeld) + (m_focusHeld == 1 ? L" notification" : L" notifications") +
                L" arrived; they're in the notification center";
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
    a.title = on ? L"Focus on" : L"Focus off";
    a.sub = on ? (m_settings.focusPomodoro ? L"25 minutes; notifications are silenced" : L"Notifications are silenced")
               : L"Notifications are back";
    m_island.ShowActivity(a);
    if (on && m_settings.focusPomodoro) {
        m_island.StartTimer(25);
        m_focusTimer = true;
    } else if (!on) {
        m_focusTimer = false;
    }
    m_focusShown = on;  // this path shows its own message; the summary below only adds the count
    if (on) {
        m_focusHeld = 0;
        SetTimer(m_host, kTimerFocus, 2000, nullptr);
    } else {
        KillTimer(m_host, kTimerFocus);
        if (m_focusHeld > 0) {
            IslandActivity s;
            s.kind = IslandActivity::System;
            s.title = L"Focus off";
            s.sub = std::to_wstring(m_focusHeld) + (m_focusHeld == 1 ? L" notification" : L" notifications") +
                    L" waiting in the notification center";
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
    m_desktops.Start(m_host);  // registry-change driven: no cost while nothing changes
    if (m_settings.snapToNotch && !Settings::s_safeMode) {
        m_snap.Start(m_instance);
        m_snap.SetCaptureExcluded(CaptureHidden());
    } else {
        m_snap.Stop();
    }
    static int s_units = -1;
    if (m_settings.weather && s_units != m_settings.weatherUnits && s_units != -1) m_weather.Stop();  // new units: refetch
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
    auto clock = [](const FILETIME& utc) {
        FILETIME loc;
        SYSTEMTIME st;
        FileTimeToLocalFileTime(&utc, &loc);
        FileTimeToSystemTime(&loc, &st);
        wchar_t t[32]{};
        GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &st, nullptr, t, 32);
        return std::wstring(t);
    };
    // "Up Next": what hasn't ended, today and tomorrow (local days)
    SYSTEMTIME lt;
    GetLocalTime(&lt);
    lt.wHour = lt.wMinute = lt.wSecond = lt.wMilliseconds = 0;
    FILETIME midLocal, midUtc;
    SystemTimeToFileTime(&lt, &midLocal);
    LocalFileTimeToFileTime(&midLocal, &midUtc);
    const ULONGLONG endOfTomorrow = u(midUtc) + 2 * 864000000000ull;
    std::vector<NotificationCenter::UpNext> next;
    bool soon = false;
    std::wstring nextTitle;  // the island's Smart resting content: the next timed meeting
    ULONGLONG nextStart = 0;
    for (const AgendaItem& e : m_agendaItems) {
        const ULONGLONG s = u(e.start), en = u(e.end) > s ? u(e.end) : s + 1;
        if (en <= now || s >= endOfTomorrow) continue;
        NotificationCenter::UpNext n;
        n.title = e.title;
        n.now = s <= now;
        n.when = e.allDay ? (s < u(midUtc) + 864000000000ull ? L"Today" : L"Tomorrow")
                 : n.now ? L"Now"
                 : (s >= u(midUtc) + 864000000000ull ? L"Tmrw " : L"") + clock(e.start);
        if (next.size() < 3) next.push_back(std::move(n));
        if (e.allDay) continue;
        if (s > now && (nextStart == 0 || s < nextStart)) {
            nextStart = s;
            nextTitle = e.title;
        }
        if (s > now && s - now <= 24 * 60 * minute) soon = true;
        // the reminder: once, about ten minutes before
        const std::wstring key = e.title + L"|" + std::to_wstring(s);
        if (s > now && s - now <= 10 * minute + minute / 2 && !m_reminded.count(key)) {
            m_reminded.insert(key);
            const int mins = static_cast<int>((s - now + minute / 2) / minute);
            IslandActivity a;
            a.kind = IslandActivity::Live;
            a.id = L"cal:" + key;
            a.trusted = true;
            a.title = mins <= 1 ? L"Starting now: " + e.title : L"In " + std::to_wstring(mins) + L" min: " + e.title;
            a.sub = clock(e.start) + (e.where.empty() ? L"" : L"  \u00b7  " + e.where);
            a.accent = 0xFF453A;
            a.hasAccent = true;
            a.durationMs = 8000;
            m_island.UpdateLive(std::move(a), true);
        }
    }
    const bool any = !next.empty();
    m_nc.SetUpNext(std::move(next));
    m_island.SetNextEvent(nextTitle, nextStart);
    // re-check every 30 s only while something is coming up (else every 10 min with the refresh)
    if (soon || any) SetTimer(m_host, kTimerAgenda, 30000, nullptr);
    else KillTimer(m_host, kTimerAgenda);
}

void App::RunActivityAction(const IslandActivity& a, const std::wstring& action) {
    std::wstring act = action;
    if (act.empty()) return;
    if (act.rfind(L"copy:", 0) == 0) {  // put text on the clipboard ("Copy error log")
        const std::wstring t = act.substr(5);
        if (OpenClipboard(m_host)) {
            EmptyClipboard();
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t))) {
                if (void* p = GlobalLock(g)) {
                    memcpy(p, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
                    GlobalUnlock(g);
                    if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
                } else {
                    GlobalFree(g);
                }
            }
            CloseClipboard();
        }
        return;
    }
    if (act.rfind(L"focus:", 0) == 0) {  // bring a window forward: "focus:pid:1234" or "focus:title:part of a title"
        struct Find {
            DWORD pid = 0;
            std::wstring title;
            HWND found = nullptr;
        } f;
        const std::wstring what = act.substr(6);
        if (what.rfind(L"pid:", 0) == 0) f.pid = static_cast<DWORD>(_wtoi(what.c_str() + 4));
        else if (what.rfind(L"title:", 0) == 0) f.title = what.substr(6);
        else return;
        for (wchar_t& c : f.title) c = static_cast<wchar_t>(towlower(c));
        if (!f.pid && f.title.empty()) return;
        EnumWindows([](HWND w, LPARAM lp) -> BOOL {
            auto* f = reinterpret_cast<Find*>(lp);
            if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
            if (f->pid) {
                DWORD p = 0;
                GetWindowThreadProcessId(w, &p);
                if (p != f->pid) return TRUE;
            } else {
                wchar_t t[512];
                GetWindowTextW(w, t, 512);
                std::wstring s = t;
                for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
                if (s.find(f->title) == std::wstring::npos) return TRUE;
            }
            f->found = w;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&f));
        if (f.found) {
            if (IsIconic(f.found)) ShowWindowAsync(f.found, SW_RESTORE);
            if (!SetForegroundWindow(f.found)) SwitchToThisWindow(f.found, TRUE);
        }
        return;
    }
    auto exists = [](const std::wstring& p) { return GetFileAttributesW(p.c_str()) != INVALID_FILE_ATTRIBUTES; };
    if (act.rfind(L"reveal:", 0) == 0) {  // show a file in File Explorer (safe from any source)
        const std::wstring p = act.substr(7);
        if (!exists(p)) return;
        ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + p + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
        return;
    }
    if (act.rfind(L"open:", 0) == 0) {  // GlassIsland's own cards only (a drive root)
        if (a.trusted && exists(act.substr(5))) ShellExecuteW(nullptr, L"open", act.substr(5).c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (_wcsnicmp(act.c_str(), L"https://", 8) == 0 || _wcsnicmp(act.c_str(), L"http://", 7) == 0) {
        ShellExecuteW(nullptr, L"open", act.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    // A path from a script: folders open; documents open; anything that runs code is only shown.
    if (!exists(act)) return;
    if (GetFileAttributesW(act.c_str()) & FILE_ATTRIBUTE_DIRECTORY) {
        ShellExecuteW(nullptr, L"open", act.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    static const wchar_t* risky[] = {L".exe", L".com", L".bat", L".cmd", L".ps1", L".psm1", L".vbs", L".vbe", L".js", L".jse",
                                     L".wsf", L".wsh", L".msi", L".msp", L".msix", L".appx", L".scr", L".pif", L".lnk", L".url",
                                     L".hta", L".cpl", L".reg", L".jar", L".inf", L".scf", L".application", L".appref-ms",
                                     L".dll", L".sys", L".library-ms", L".search-ms", L".settingcontent-ms"};
    const size_t dot = act.find_last_of(L'.');
    const std::wstring ext = dot == std::wstring::npos ? L"" : act.substr(dot);
    for (const wchar_t* r : risky)
        if (!_wcsicmp(ext.c_str(), r)) {
            ShellExecuteW(nullptr, L"open", L"explorer.exe", (L"/select,\"" + act + L"\"").c_str(), nullptr, SW_SHOWNORMAL);
            return;
        }
    ShellExecuteW(nullptr, L"open", act.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

void App::ClosePanels() {
    if (m_cc.IsShown()) m_cc.Close();
    if (m_nc.IsShown()) m_nc.Close();
    if (m_pulse.IsShown()) m_pulse.Close();
    if (m_launcher.IsShown()) m_launcher.Close();
}

void App::ScheduleRecover(const wchar_t* why) {
    m_recoverWhy = why;
    SetTimer(m_host, kTimerRecover, 1500, nullptr);  // let Windows settle first
}

void App::Recover() {
    Log(L"Recovering after %s", m_recoverWhy);
    // GPU: a driver reset during sleep removes the device; every window rebuilds on its next frame.
    if (ID3D11Device* d = m_gpu.Device(); d && d->GetDeviceRemovedReason() != S_OK) {
        Log(L"  GPU device was lost: recreating");
        m_gpu.Recover();
    }
    // Hooks: Windows may have dropped them silently while the session was away.
    if (m_winKey.IsRunning()) {
        m_winKey.Stop();
        UpdateKeyHook();
    }
    if (m_corners.Running()) {
        m_corners.Stop();
        UpdateHotCorners();
    }
    // Screen reservations (work area) and the replaced taskbar.
    if (m_bar.IsCreated()) m_bar.Reassert();
    for (auto& b : m_extraBars) b->Reassert();
    if (m_dock.IsCreated()) m_dock.Reassert();
    if (m_replacing) {
        TaskbarShell::Reassert();
        OnTaskbarCreated();
    }
    ConfigureGlass();  // desktop duplication (liquid glass) does not survive a lock or a mode change
    SetTimer(m_host, kTimerMaximized, 120, nullptr);
    SetTimer(m_host, kTimerFullscreen, 200, nullptr);
}

void App::LeaveSafeMode() {
    Log(L"Leaving safe mode");
    Crash::RestartNormally();  // a normal instance starts once this one has exited
    SetReplaceMode(false);
    m_tray.Remove();
    PostQuitMessage(0);
}

void App::ReleaseAppBars() {
    if (!m_appBarsHeld) return;
    m_appBarsHeld = false;
    KillTimer(m_host, kTimerAppBars);
    Log(L"Started in %.0f ms (init %.0f ms)", SinceStart(), m_startMs);
    m_warmStep = 0;
    SetTimer(m_host, kTimerWarm, 1500, nullptr);  // once settled, prepare the panels in the background
    AppBarAsync::Release();
    // first start (no settings.ini yet), or --wizard: the three setup questions
    if (m_settings.firstRun || wcsstr(GetCommandLineW(), L"--wizard")) {
        m_settings.firstRun = false;
        m_settingsWnd.OpenWizard(m_instance, &m_settings, &m_gpu);
    }
    std::wstring dump;
    const bool crashed = Crash::PreviousCrash(dump);
    if (crashed) Log(L"Recovered from a crash%s%s", dump.empty() ? L"" : L"; dump: ", dump.c_str());
    if (Crash::SafeMode() || crashed) {  // say so once, in the island
        IslandActivity a;
        a.kind = IslandActivity::System;
        if (Crash::SafeMode()) {
            a.title = L"Safe mode";
            a.sub = L"GlassIsland crashed twice, so hooks and effects are off";
            a.button = L"Restart";
        } else {
            a.title = L"GlassIsland restarted";
            a.sub = L"It recovered from a problem";
        }
        m_island.ShowActivity(a);
    }
}

void App::UpdateHotCorners() {
    const bool corners = m_settings.hotTL || m_settings.hotTR || m_settings.hotBL || m_settings.hotBR;
    const bool edge = m_settings.dockFollowMouse && m_dock.IsCreated() && GetSystemMetrics(SM_CMONITORS) > 1;
    const UINT edgeMsg = edge ? WM_APP_DOCKEDGE : 0;
    if (m_corners.Running() && (m_corners.EdgeMsg() != edgeMsg || !(corners || edge))) m_corners.Stop();
    if ((corners || edge) && !m_corners.Running()) m_corners.Start(m_host, WM_APP_HOTCORNER, edgeMsg);
}

void App::RunCorner(int action) {
    POINT pt;
    GetCursorPos(&pt);
    switch (action) {
    case 1:
        if (m_bar.onLauncher) m_bar.onLauncher();
        break;
    case 2:
        if (m_bar.onControlCenter) m_bar.onControlCenter();
        break;
    case 3:
        m_launcher.Close();
        m_cc.Close();
        m_pulse.Close();
        if (m_nc.IsCreated()) m_nc.Toggle();
        else SendKeys({VK_LWIN, 'N'});
        break;
    case 4:
        m_launcher.Close();
        m_cc.Close();
        m_nc.Close();
        m_pulse.Toggle(pt);
        break;
    case 5:
        SendKeys({VK_LWIN, VK_TAB});
        break;
    case 6:
        SendKeys({VK_LWIN, 'D'});
        break;
    case 7:
        LockWorkStation();
        break;
    }
}

void App::ShowMenu(POINT pt) {
    HMENU menu = CreatePopupMenu();
    if (Crash::SafeMode()) {
        AppendMenuW(menu, MF_STRING, ID_LEAVE_SAFE, L"Safe mode: restart normally");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    }
    AppendMenuW(menu, MF_STRING, ID_SHOW, L"Show island");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (m_settings.dockEnabled ? MF_CHECKED : 0), ID_DOCK, L"Glass dock");
    AppendMenuW(menu, MF_STRING | (m_settings.replaceTaskbar ? MF_CHECKED : 0), ID_REPLACE,
                L"Replace Windows taskbar\tCtrl+Shift+Win+T restores");
    AppendMenuW(menu, MF_STRING | (m_settings.liquid ? MF_CHECKED : 0), ID_LIQUID, L"Liquid glass");
    AppendMenuW(menu, MF_STRING | (m_settings.visibleInScreenshots ? MF_CHECKED : 0) | (m_settings.liquid || m_settings.nativeGlass ? 0 : MF_GRAYED),
                ID_SCREENSHOTS, L"Show in screenshots");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING | (Startup::IsEnabled() ? MF_CHECKED : 0), ID_STARTUP, L"Start with Windows");
    AppendMenuW(menu, MF_STRING, ID_SETTINGS, L"Settings…");
    AppendMenuW(menu, MF_STRING, ID_RELOAD, L"Reload settings");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, ID_EXIT, L"Quit GlassIsland");

    SetForegroundWindow(m_host);  // required so the menu closes when clicking elsewhere
    const UINT cmd = GlassMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY, pt.x, pt.y, m_host);
    PostMessageW(m_host, WM_NULL, 0, 0);
    DestroyMenu(menu);

    switch (cmd) {
    case ID_SHOW:
        m_island.ShowExpanded(3000);
        break;
    case ID_STARTUP:
        Startup::SetEnabled(!Startup::IsEnabled());
        break;
    case ID_LIQUID:
        m_settings.liquid = !m_settings.liquid;
        IniWrite(L"Glass", L"Liquid", m_settings.liquid ? L"1" : L"0", m_settings.path.c_str());
        ApplySettings();
        break;
    case ID_SCREENSHOTS:
        m_settings.visibleInScreenshots = !m_settings.visibleInScreenshots;
        IniWrite(L"Glass", L"VisibleInScreenshots", m_settings.visibleInScreenshots ? L"1" : L"0",
                                   m_settings.path.c_str());
        ApplySettings();
        break;
    case ID_DOCK:
        m_settings.dockEnabled = !m_settings.dockEnabled;
        IniWrite(L"Dock", L"Enabled", m_settings.dockEnabled ? L"1" : L"0", m_settings.path.c_str());
        ApplySettings();
        break;
    case ID_REPLACE:
        m_settings.replaceTaskbar = !m_settings.replaceTaskbar;
        IniWrite(L"Shell", L"ReplaceTaskbar", m_settings.replaceTaskbar ? L"1" : L"0",
                                   m_settings.path.c_str());
        ApplySettings();
        break;
    case ID_SETTINGS:
        m_settingsWnd.Open(m_instance, &m_settings, &m_gpu);
        break;
    case ID_EDIT:
        ShellExecuteW(nullptr, L"open", L"notepad.exe", m_settings.path.c_str(), nullptr, SW_SHOWNORMAL);
        break;
    case ID_RELOAD:
        m_settings.Load();
        ApplySettings();
        if (m_dock.IsCreated()) m_dock.Refresh();  // pick up newly pinned apps
        if (m_settings.showMedia) m_island.SetMedia(m_media.Get());
        m_island.ShowExpanded(2000);
        break;
    case ID_EXIT:
        SetReplaceMode(false);
        m_tray.Remove();
        PostQuitMessage(0);
        break;
    case ID_LEAVE_SAFE:
        LeaveSafeMode();
        break;
    }
}

void App::OnPowerSetting(const POWERBROADCAST_SETTING* s) {
    if (s->DataLength < sizeof(DWORD)) return;
    const DWORD v = *reinterpret_cast<const DWORD*>(s->Data);

    if (IsEqualGUID(s->PowerSetting, GUID_POWER_SAVING_STATUS)) {  // battery saver on / off
        if ((v != 0) != m_powerSaver) {
            m_powerSaver = v != 0;
            if (m_settings.liteMode == 1) ApplySettings();
        }
        return;
    }
    if (IsEqualGUID(s->PowerSetting, kGuidBrightness)) {
        m_cc.SetBrightness(true, static_cast<int>(v));
        if (m_haveBrightness && v != m_brightness && m_settings.showBrightness && !m_cc.IsOpen())
            m_island.ShowOsd(OsdKind::Brightness, v / 100.f);
        m_brightness = v;
        m_haveBrightness = true;
    } else if (IsEqualGUID(s->PowerSetting, kGuidAcDc)) {
        const bool ac = v == 0;  // 0 = AC, 1 = battery, 2 = short-term (UPS)
        if (m_haveAc && ac && !m_onAc && m_hasBattery && m_settings.showBattery)
            m_island.ShowOsd(OsdKind::Charging, m_battery / 100.f);
        m_onAc = ac;
        m_haveAc = true;
        ForEachBar([&](TopBar& b) { b.SetBattery(m_hasBattery, static_cast<int>(m_battery), m_onAc); });
        m_cc.SetBattery(m_hasBattery, static_cast<int>(m_battery), m_onAc);
        m_island.SetBattery(static_cast<int>(m_battery), m_onAc);
    } else if (IsEqualGUID(s->PowerSetting, kGuidBatteryPct)) {
        if (m_haveBattery && m_hasBattery && m_settings.showBattery) {
            const bool crossedLow = (m_battery > 20 && v <= 20) || (m_battery > 10 && v <= 10);
            if (!m_onAc && crossedLow)
                m_island.ShowOsd(OsdKind::LowBattery, v / 100.f);
            else if (m_onAc && m_battery < 100 && v >= 100)
                m_island.ShowOsd(OsdKind::Full, 1.f);
        }
        m_battery = v;
        m_haveBattery = true;
        ForEachBar([&](TopBar& b) { b.SetBattery(m_hasBattery, static_cast<int>(m_battery), m_onAc); });
        m_cc.SetBattery(m_hasBattery, static_cast<int>(m_battery), m_onAc);
        m_island.SetBattery(static_cast<int>(m_battery), m_onAc);
    }
}

LRESULT CALLBACK App::HostProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* app = reinterpret_cast<App*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(app));
        app->m_host = hwnd;
    }
    auto* self = reinterpret_cast<App*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleHost(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT App::HandleHost(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == m_taskbarCreated && m_taskbarCreated) {  // Explorer restarted, or a tray took over
        OnTaskbarCreated();
        return 0;
    }
    switch (msg) {
    case WM_APP_TRAY:
        switch (LOWORD(lp)) {
        case WM_CONTEXTMENU:
            ShowMenu({GET_X_LPARAM(wp), GET_Y_LPARAM(wp)});
            break;
        case NIN_SELECT:
        case NIN_KEYSELECT:
            m_island.ShowExpanded(3000);
            break;
        }
        return 0;
    case WM_APP_ACTIVATE:  // second launch: wParam 1 = "--settings"
        if (wp == 1)
            OpenSettings();
        else
            m_island.ShowExpanded(3000);
        return 0;
    case WM_APP_VOLUME:
        ForEachBar([&](TopBar& b) { b.SetVolume(static_cast<float>(wp) / 1000.f, lp != 0); });
        m_cc.SetVolume(static_cast<float>(wp) / 1000.f, lp != 0);
        if (m_settings.showVolume && !m_cc.IsOpen()) m_island.ShowOsd(OsdKind::Volume, static_cast<float>(wp) / 1000.f, lp != 0);
        return 0;
    case WM_APP_AUDIODEV:
        m_volume.Rebind();
        return 0;
    case WM_APP_MEDIA:
        if (m_settings.showMedia) m_island.SetMedia(m_media.Get());
        m_cc.SetMedia(m_media.Get());
        return 0;
    case Installer::kQuitMsg:  // the installer is replacing / removing us
        SetReplaceMode(false);
        m_tray.Remove();
        PostQuitMessage(0);
        return 0;
    case WM_APP_PRIVACY: {  // one indicator: in the top bar when it is up, else on the island
        const bool cam = (wp & 1) != 0, mic = (wp & 2) != 0, bar = m_bar.IsCreated() && m_replacing;
        m_privacyBits = static_cast<unsigned>(wp);
        ForEachBar([&](TopBar& b) { b.SetPrivacy(bar && cam, bar && mic); });
        m_island.SetPrivacy(!bar && cam, !bar && mic);
        return 0;
    }
    case WM_APP_BACKDROP: {
        const unsigned mask = m_backdrop.OnFrameReady();
        auto hit = [mask](int id) { return id >= 0 && (mask & (1u << id)); };
        if (hit(m_island.BackdropTarget())) m_island.OnBackdropUpdated();
        if (hit(m_dock.BackdropTarget())) m_dock.OnBackdropUpdated();
        if (m_bar.IsShown() && hit(m_bar.BackdropTarget())) m_bar.OnBackdropUpdated();
        if (m_launcher.IsShown() && hit(m_launcher.BackdropTarget())) m_launcher.OnBackdropUpdated();
        if (m_cc.IsShown() && hit(m_cc.BackdropTarget())) m_cc.OnBackdropUpdated();
        if (m_nc.IsShown() && hit(m_nc.BackdropTarget())) m_nc.OnBackdropUpdated();
        if (m_pulse.IsShown() && hit(m_pulse.BackdropTarget())) m_pulse.OnBackdropUpdated();
        return 0;
    }
    case WM_APP_PULSE: {
        if (wp == 1) {
            m_pulse.OnFreed(m_monitor.LastFreed());
            return 0;
        }
        m_pulseSample = m_monitor.Get();
        if (m_bar.IsShown() && m_settings.pulseBar) {
            TopBar::Pulse p;
            p.cpu = m_pulseSample.cpu;
            p.gpu = m_pulseSample.gpu;
            p.ram = m_pulseSample.ram;
            p.hCpu = m_pulseSample.hCpu;
            p.hGpu = m_pulseSample.hGpu;
            p.hRam = m_pulseSample.hRam;
            p.hasGpu = m_pulseSample.hasGpu;
            ForEachBar([&](TopBar& b) { b.SetPulse(p); });
        }
        if (m_dockStats) m_dock.RefreshTip();
        if (m_pulse.IsShown()) m_pulse.SetSample(SysMonitor::Sample(m_pulseSample));
        if (m_overlay.IsShown()) {
            GameOverlay::Stats o;
            o.cpu = m_pulseSample.cpu;
            o.gpu = m_pulseSample.gpu;
            o.ram = m_pulseSample.ram;
            o.hasGpu = m_pulseSample.hasGpu;
            o.vramUsedGb = m_pulseSample.vramUsed / 1073741824.0;
            o.vramTotalGb = m_pulseSample.vramTotal / 1073741824.0;
            o.battery = m_hasBattery && !m_onAc ? static_cast<int>(m_battery) : -1;
            m_overlay.SetStats(o);
        }
        return 0;
    }
    case WM_APP_DOCKEDGE:
        if (m_settings.dockFollowMouse && m_dock.IsCreated() && !m_fsMon)
            m_dock.MoveToMonitor(reinterpret_cast<HMONITOR>(wp));
            SetTimer(m_host, kTimerMaximized, 120, nullptr);  // re-check that screen for full-screen windows
        return 0;
    case WM_APP_DISPLAY:
        UpdateExtraBars();
        UpdateHotCorners();
        return 0;
    case WM_SETTINGCHANGE:
        if (wp == SPI_SETCLIENTAREAANIMATION && m_settings.reduceMotion == 0) ApplySettings();
        if (wp == SPI_SETDESKWALLPAPER) UpdateAccent();
        if (lp && m_settings.theme == 0 && lstrcmpiW(reinterpret_cast<const wchar_t*>(lp), L"ImmersiveColorSet") == 0 &&
            Theme::SystemLight() != m_eff.light)
            ApplySettings();  // Windows switched between light and dark mode
        break;
    case WM_APP_MOVED:
        KeepBelowBar(reinterpret_cast<HWND>(wp));
        return 0;
    case WM_APP_FULLSCREEN:
        CheckFullscreen();
        return 0;
    case WM_APP_TRAYSTART:
        if (m_replacing) m_trayHost.Start(m_host, WM_APP_TRAYICONS);  // apps re-add their icons to us
        return 0;
    case WM_APP_HOTCORNER:
        m_corner = static_cast<int>(wp);
        SetTimer(m_host, kTimerCorner, 140, nullptr);  // dwell: a flick across the corner does nothing
        return 0;
    case WM_APP_WINKEY:
        if (wp == WinKeyHook::kWinA) {
            m_launcher.Close();
            m_nc.Close();
            m_cc.Toggle();
        } else if (wp == WinKeyHook::kWinN) {
            m_launcher.Close();
            m_cc.Close();
            m_nc.Toggle();
        } else if (m_launcher.IsCreated()) {
            m_cc.Close();
            m_nc.Close();
            m_launcher.Toggle();
        }
        return 0;
    case WM_APP_TASKBARCLICK:  // a click on Windows' taskbar buttons: open ours instead
        if (wp == TaskbarButtons::kStart) PostMessageW(m_host, WM_APP_WINKEY, WinKeyHook::kWinTap, 0);
        else if (wp == TaskbarButtons::kQuick && m_cc.IsCreated()) PostMessageW(m_host, WM_APP_WINKEY, WinKeyHook::kWinA, 0);
        else if (wp == TaskbarButtons::kNotify && m_nc.IsCreated()) PostMessageW(m_host, WM_APP_WINKEY, WinKeyHook::kWinN, 0);
        return 0;
    case WM_APP_TRAYICONS:
        if (m_bar.IsCreated()) m_bar.OnTrayChanged();
        return 0;
    case TaskbarShell::kMsgTaskbarShown:  // Explorer re-showed its taskbar and the hook hid it again
        return 0;
    case WM_HOTKEY:
        if (wp == kHotkeyText || wp == kHotkeyColor) {
            StartTool(wp == kHotkeyText ? 0 : 1);
            return 0;
        }
        if (wp == kHotkeyRescue && m_settings.replaceTaskbar) {
            m_settings.replaceTaskbar = false;
            IniWrite(L"Shell", L"ReplaceTaskbar", L"0", m_settings.path.c_str());
            ApplySettings();
        }
        return 0;
    case WM_ENDSESSION:
        if (wp) SetReplaceMode(false);  // sign-out / shutdown: leave Explorer as we found it
        return 0;
    case WM_POWERBROADCAST:
        if (wp == PBT_POWERSETTINGCHANGE && lp)
            OnPowerSetting(reinterpret_cast<const POWERBROADCAST_SETTING*>(lp));
        else if (wp == PBT_APMSUSPEND)
            ClosePanels();
        else if (wp == PBT_APMRESUMEAUTOMATIC || wp == PBT_APMRESUMESUSPEND)
            ScheduleRecover(L"wake from sleep");
        return TRUE;
    case WM_APP_LIVE: {
        std::unique_ptr<LiveEvent> e(reinterpret_cast<LiveEvent*>(lp));
        if (!e || e->act.id.empty()) return 0;
        if (e->op == LiveEvent::Dismiss) m_island.DismissLive(e->act.id);
        else m_island.UpdateLive(std::move(e->act), e->op == LiveEvent::Announce);
        return 0;
    }
    case WM_APP_DESKTOP: {
        std::unique_ptr<DesktopState> d(reinterpret_cast<DesktopState*>(lp));
        if (!d) return 0;
        m_desk = *d;
        ForEachBar([&](TopBar& b) { ApplyDeskWeather(b); });
        if (m_dock.IsCreated()) m_dock.RescanSoon();
        return 0;
    }
    case WM_APP_WEATHER: {
        std::unique_ptr<WeatherInfo> w(reinterpret_cast<WeatherInfo*>(lp));
        if (!w) return 0;  // keep the last forecast through a failed refresh
        if (!m_hasWx) Log(L"Weather: %d, %s", w->temp, w->text.c_str());
        m_wx = std::move(*w);
        m_hasWx = true;
        if (m_settings.weather) m_nc.SetWeather(&m_wx);
        ForEachBar([&](TopBar& b) { ApplyDeskWeather(b); });
        return 0;
    }
    case WM_APP_AGENDA: {
        std::unique_ptr<std::vector<AgendaItem>> items(reinterpret_cast<std::vector<AgendaItem>*>(lp));
        if (items) m_agendaItems = std::move(*items);
        OnAgenda();
        return 0;
    }
    case WM_DEVICECHANGE:
        if ((wp == DBT_DEVICEARRIVAL || wp == DBT_DEVICEREMOVECOMPLETE) && lp && m_settings.liveUsb) {
            const auto* h = reinterpret_cast<const DEV_BROADCAST_HDR*>(lp);
            if (h->dbch_devicetype == DBT_DEVTYP_VOLUME) {
                const auto* v = reinterpret_cast<const DEV_BROADCAST_VOLUME*>(lp);
                if (!(v->dbcv_flags & DBTF_NET)) {
                    if (wp == DBT_DEVICEARRIVAL) Drives::OnArrival(m_host, v->dbcv_unitmask);
                    else Drives::OnRemoved(m_host, v->dbcv_unitmask);
                }
            }
        }
        return TRUE;
    case WM_WTSSESSION_CHANGE:
        if (wp == WTS_SESSION_LOCK || wp == WTS_CONSOLE_DISCONNECT || wp == WTS_REMOTE_DISCONNECT)
            ClosePanels();
        else if (wp == WTS_SESSION_UNLOCK || wp == WTS_CONSOLE_CONNECT || wp == WTS_REMOTE_CONNECT)
            ScheduleRecover(L"unlock");
        return 0;
    case WM_DISPLAYCHANGE:
        m_taskbarClicks.Invalidate();
        ScheduleRecover(L"display change");
        return 0;
    case WM_CLIPBOARDUPDATE:
        m_clipRetries = 0;
        ReadClipboard();
        return 0;
    case WM_APP_ACCENT:
        m_accentBusy = false;
        if (wp) {
            m_wallAccent[0] = ((lp >> 16) & 0xFF) / 255.f;
            m_wallAccent[1] = ((lp >> 8) & 0xFF) / 255.f;
            m_wallAccent[2] = (lp & 0xFF) / 255.f;
            wchar_t cache[600];
            swprintf_s(cache, L"%06lX|%s", static_cast<unsigned long>(lp & 0xFFFFFF), m_wallSig.c_str());
            IniWrite(L"Appearance", L"WallpaperAccentCache", cache, m_settings.path.c_str());
        }
        if (static_cast<bool>(wp) != m_hasWallAccent || wp) {
            m_hasWallAccent = wp != 0;
            Log(L"Wallpaper accent %s", wp ? L"updated" : L"unavailable (keeping the default)");
            ApplySettings();
        }
        return 0;
    case WM_TIMER:
        if (wp == kTimerClip) {
            ReadClipboard();
            return 0;
        }
        if (wp == kTimerWallpaper) {
            UpdateAccent();  // slideshows change the file without telling anyone
            return 0;
        }
        if (wp == kTimerSnap) {
            FinishSnapshot();
            return 0;
        }
        if (wp == kTimerMaximized) {
            KillTimer(m_host, kTimerMaximized);
            UpdateMaximized();
            return 0;
        }
        if (wp == kTimerFullscreen) {
            CheckFullscreen();
            return 0;
        }
        if (wp == kTimerTool) {
            KillTimer(m_host, kTimerTool);
            m_tools.excludeFromCapture = CaptureHidden();
            if (m_pendingTool >= 0) m_tools.Start(m_instance, m_pendingTool == 0 ? ScreenTools::Text : ScreenTools::Color);
            m_pendingTool = -1;
            return 0;
        }
        if (wp == kTimerAgenda) {
            OnAgenda();
            return 0;
        }
        if (wp == kTimerFocus) {
            SyncFocus();
            return 0;
        }
        if (wp == kTimerPaste) {
            KillTimer(m_host, kTimerPaste);
            if (m_pasteTarget && GetForegroundWindow() == m_pasteTarget) SendKeys({VK_CONTROL, 'V'});
            else Log(L"Clip paste skipped: the target window did not take focus");
            m_pasteTarget = nullptr;
            return 0;
        }
        if (wp == kTimerWarm) {  // one panel per tick, so no single moment does all the work
            const bool busy = m_island.IsAnimating() || m_dock.IsAnimating() || m_bar.IsAnimating() || m_launcher.IsShown() ||
                              m_cc.IsShown() || m_nc.IsShown();
            if (busy) return 0;  // try again on the next tick
            switch (m_warmStep++) {
            case 0: if (m_launcher.IsCreated()) m_launcher.Warm(); break;
            case 1: if (m_cc.IsCreated()) m_cc.Warm(); break;
            case 2: if (m_nc.IsCreated()) m_nc.Warm(); break;
            default: KillTimer(m_host, kTimerWarm); break;
            }
            if (m_warmStep == 1) SetTimer(m_host, kTimerWarm, 400, nullptr);
            return 0;
        }
        if (wp == kTimerRecover) {
            KillTimer(m_host, kTimerRecover);
            Recover();
            return 0;
        }
        if (wp == kTimerAppBars) {
            ReleaseAppBars();
            return 0;
        }
        if (wp == kTimerCorner) {
            KillTimer(m_host, kTimerCorner);
            POINT pt;
            GetCursorPos(&pt);
            if (m_corner < 0 || HotCorners::CornerAt(pt) != m_corner || GlassMenu::IsOpen() || m_fsMon) return 0;
            if (GetAsyncKeyState(VK_LBUTTON) & 0x8000) return 0;
            QUERY_USER_NOTIFICATION_STATE q{};
            if (SUCCEEDED(SHQueryUserNotificationState(&q)) &&
                (q == QUNS_BUSY || q == QUNS_RUNNING_D3D_FULL_SCREEN || q == QUNS_PRESENTATION_MODE))
                return 0;  // games / fullscreen video / presentations
            const int actions[4] = {m_settings.hotTL, m_settings.hotTR, m_settings.hotBL, m_settings.hotBR};
            RunCorner(actions[m_corner]);
            return 0;
        }
        if (wp == kTimerCpu) {
            m_cpu.Sample();
            m_island.SetCpuLoad(m_cpu.Load());
            return 0;
        }
        if (wp == kTimerTrim) {
            KillTimer(m_host, kTimerTrim);
            if (!m_island.IsAnimating() && !m_dock.IsAnimating() && !m_bar.IsAnimating() &&
                !m_launcher.IsShown() && !m_cc.IsShown() && !m_nc.IsShown() && !m_pulse.IsShown())
                SetProcessWorkingSetSize(GetCurrentProcess(), static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1));
        }
        return 0;
    }
    return DefWindowProcW(m_host, msg, wp, lp);
}

