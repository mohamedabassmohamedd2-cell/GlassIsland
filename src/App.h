#pragma once
#include <windows.h>
#include <memory>
#include <thread>
#include <vector>
#include "Audio.h"
#include "Backdrop.h"
#include "Dock.h"
#include "Gpu.h"
#include "Island.h"
#include "Media.h"
#include "Privacy.h"
#include "SettingsWindow.h"
#include "Settings.h"
#include "Tray.h"
#include "TopBar.h"
#include "TrayHost.h"
#include "Launcher.h"
#include "WinKey.h"
#include "ControlCenter.h"
#include "NotificationCenter.h"
#include "CpuWatch.h"
#include "HotCorners.h"
#include "TaskbarClicks.h"
#include "GameOverlay.h"
#include "PulsePanel.h"
#include "SysMonitor.h"
#include "ClipboardHistory.h"
#include "Live.h"
#include "Extras.h"
#include "SnapZone.h"
#include "ScreenTools.h"
#include "ShelfActions.h"
#include <map>
#include "ExplorerMenus.h"

constexpr wchar_t kHostClass[] = L"GlassIsland.Host";
constexpr UINT WM_APP_TRAY = WM_APP + 1;
constexpr UINT WM_APP_EXPLORERGONE = WM_APP + 72;  // the Explorer holding our menu library exited
constexpr UINT WM_APP_ACTIVATE = WM_APP + 2;  // sent by a second instance
constexpr UINT WM_APP_VOLUME = WM_APP + 3;    // wParam = level*1000, lParam = muted
constexpr UINT WM_APP_AUDIODEV = WM_APP + 4;  // default speaker changed
constexpr UINT WM_APP_MEDIA = WM_APP + 5;     // media session changed
constexpr UINT WM_APP_BACKDROP = WM_APP + 6;  // capture thread: new desktop frame ready
constexpr UINT WM_APP_PRIVACY = WM_APP + 7;   // wParam bit0 camera, bit1 microphone in use
constexpr UINT WM_APP_TRAYICONS = WM_APP + 9; // tray host: icons added/changed/removed
constexpr UINT WM_APP_HOTCORNER = WM_APP + 12;  // HotCorners: cursor reached corner wParam
constexpr UINT WM_APP_FULLSCREEN = WM_APP + 15;
constexpr UINT WM_APP_FOCUSLEFT = WM_APP + 71;  // another program took the foreground
constexpr UINT WM_APP_DOCKEDGE = WM_APP + 16;   // cursor reached a monitor's bottom edge (wParam HMONITOR)
constexpr UINT WM_APP_DISPLAY = WM_APP + 17;
constexpr UINT WM_APP_MOVED = WM_APP + 19;      // a window was dropped after a drag (wParam HWND)
constexpr UINT WM_APP_ACCENT = WM_APP + 18;     // wallpaper accent computed (wParam ok, lParam 0xRRGGBB)    // monitors were added / removed / rearranged  // re-check whether a fullscreen app is in front
constexpr UINT WM_APP_TRAYSTART = WM_APP + 14;  // Explorer has our reservations: take over the tray
constexpr UINT WM_APP_PULSE = WM_APP + 11;    // SysMonitor: new sample (wParam 1 = memory freed)
constexpr UINT WM_APP_TASKBARCLICK = WM_APP + 20;  // TaskbarClicks: wParam TaskbarButtons::Target
constexpr UINT WM_APP_WINKEY = WM_APP + 10;   // Win tap / Ctrl+Esc: toggle the launcher

// Owns everything and runs the event loop. A hidden host window receives tray,
// audio, media and power callbacks (a message-only window would miss Explorer
// restarts and power broadcasts).
class App {
public:
    ~App();
    bool Init(HINSTANCE instance);
    int Run();
    void OpenSettings() { m_settingsWnd.Open(m_instance, &m_settings, &m_gpu); }
    int m_langStart = 0;  // language this run started with (a change restarts GlassIsland)

private:
    enum : UINT_PTR { kTimerTrim = 1, kTimerCpu, kTimerCorner, kTimerAppBars, kTimerFullscreen, kTimerClip, kTimerWallpaper,
                      kTimerMaximized, kTimerSnap, kTimerRecover, kTimerAgenda, kTimerTool, kTimerWarm, kTimerFocus, kTimerPaste, kTimerCall };
    std::vector<std::wstring> m_taskList;
    ULONGLONG m_callStart = 0;
    void LoadTasks();
    void SaveTasks();
    void AddTask(const std::wstring& text);
    void ToggleMic();
    void CallTick();
    HWND m_pasteTarget = nullptr;  // a clip chosen in search pastes here (Ctrl+V a moment later)
    int m_focusHeld = 0;      // notifications held back during this Focus session
    bool m_focusShown = false;  // last Focus state the island showed
    void SyncFocus();
    int m_warmStep = 0;  // after startup, panels are prepared one per tick
    static HWND s_fsHost;
    void Dispatch(MSG& msg);

private:
    static LRESULT CALLBACK HostProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleHost(UINT msg, WPARAM wp, LPARAM lp);
    void ShowMenu(POINT pt);
    void OnPowerSetting(const POWERBROADCAST_SETTING* s);
    void ConfigureGlass();  // live capture / snapshot mode / off, per settings
    void Snapshot();
    // Hidden from screenshots / recordings: needed by live captured glass, and kept as the
    // user's privacy choice ("Visible in screenshots" off) with native glass too.
    bool CaptureHidden() const { return !m_eff.visibleInScreenshots && (m_eff.liquid || m_eff.nativeGlass); }
    void FinishSnapshot();
    void SnapshotDone();
    bool m_snapPending = false;        // refresh the glass once (screenshot-visible mode)
    void SetCaptureExcluded(bool excluded);
    void ApplySettings();
    void SetReplaceMode(bool on);  // hide Windows' taskbar and show our top bar, or undo it
    void OnTaskbarCreated();
    void UpdateKeyHook();

    HINSTANCE m_instance = nullptr;
    HWND m_host = nullptr;
    UINT m_taskbarCreated = 0;
    Settings m_settings;
    // Declaration order matters: windows are destroyed before the capture, the capture before the GPU.
    Gpu m_gpu;
    Backdrop m_backdrop;
    UINT m_glassGen = 0xFFFFFFFF;
    Island m_island;
    Dock m_dock;
    TopBar m_bar;
    TrayHost m_trayHost;
    Launcher m_launcher;
    WinKeyHook m_winKey;
    TaskbarClicks m_taskbarClicks;
    ControlCenter m_cc;
    NotificationCenter m_nc;
    PulsePanel m_pulse;
    SysMonitor m_monitor;
    SysMonitor::Sample m_pulseSample;
    bool m_dockStats = false;
    void UpdateMonitor();
    bool m_replacing = false, m_watchdog = false;
    unsigned m_privacyBits = 0;  // last camera / mic state, re-routed when replace mode flips
    HWND m_explorerTray = nullptr;
    Tray m_tray;
    MediaWatcher m_media;
    VolumeWatcher m_volume;
    PrivacyWatcher m_privacy;
    SettingsWindow m_settingsWnd;

    // power: the first notification for each setting is the current value, not a change
    HPOWERNOTIFY m_powerNotify[4]{};
    bool m_hasBattery = false;
    bool m_haveBrightness = false, m_haveAc = false, m_haveBattery = false;
    DWORD m_brightness = 0, m_battery = 0;
    CpuWatch m_cpu;
    HotCorners m_corners;
    // Live Activities (v1.0 Phase 3)
    LiveServer m_liveServer;
    DownloadWatch m_downloads;
    BluetoothWatch m_bluetooth;
    Agenda m_agenda;
    std::vector<AgendaItem> m_agendaItems;
    std::map<std::wstring, ULONGLONG> m_reminded;  // calendar reminders already shown (key -> startUtc)
    void UpdateLiveSources();
    void OnAgenda();                    // reminders + Notification Center "Up Next"
    void RunActivityAction(const IslandActivity& a, const std::wstring& action);
    // v1.0 Phase 4
    DesktopWatch m_desktops;
    WeatherWatch m_weather;
    SnapZone m_snap;
    // v1.0 Phase 5
    ScreenTools m_tools;
    int m_pendingTool = -1;
    void StartTool(int tool);
    DesktopState m_desk;
    WeatherInfo m_wx;
    bool m_hasWx = false, m_focus = false, m_focusTimer = false;
    bool FocusActive() const;
    void SetFocusMode(bool on);
    void ApplyDeskWeather(TopBar& b) const;
    int m_corner = -1;
    double m_startMs = 0;
    bool m_appBarsHeld = false;
    void UpdateHotCorners();
    // Sleep / lock / display resilience (v1.0 Phase 2)
    void ClosePanels();                       // before sleep / lock: nothing left open on return
    void ScheduleRecover(const wchar_t* why);  // debounced: wake, unlock and display changes come in bursts
    void Recover();
    void LeaveSafeMode();
    const wchar_t* m_recoverWhy = L"";
    void ReleaseAppBars();
    // fullscreen apps (Phase 18)
    GameOverlay m_overlay;
    bool m_overlayCreated = false;
    HMONITOR m_fsMon = nullptr;
    HWINEVENTHOOK m_fgHook = nullptr;
    static void CALLBACK OnForeground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    // Phase 20.4: "hide the top bar when a window is maximized"
    HWINEVENTHOOK m_winHook = nullptr, m_moveHook = nullptr;
    static void CALLBACK OnMoveEnd(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    void KeepBelowBar(HWND hwnd);
    static void CALLBACK OnWindowEvent(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);
    void UpdateMaximized();
    bool m_fsHere = false, m_maxHere = false;  // a fullscreen app / maximized window on the primary monitor
    HMONITOR FullscreenMonitor() const;
    void CheckFullscreen(bool force = false);
    void UpdateOverlay();
    // more monitors (Phase 18)
    std::vector<std::unique_ptr<TopBar>> m_extraBars;
    void UpdateExtraBars();
    template <typename F> void ForEachBar(F&& f) {
        if (m_bar.IsCreated()) f(m_bar);
        for (auto& b : m_extraBars) f(*b);
    }
    // lite mode / reduce motion: what the windows get is derived from the user's settings
    Settings m_eff;
    bool m_powerSaver = false;
    Settings Effective() const;
    // bonus: clipboard shelf + wallpaper accent
    ClipboardHistory m_clipHist;
    ExplorerMenus m_menus;
    bool m_sessionEnding = false;  // Explorer exiting then is expected
    int m_clipRetries = 0;
    void UpdateClipboard();
    void UpdateExplorerMenus();
    void TurnOffExplorerMenus(bool tell);
    void ArmExplorerMenus(const std::wstring& explorer);
    void PushClips(bool added);
    void LoadPins();
    void SavePins();
    void ReadClipboard();
    std::wstring m_wallSig;
    float m_wallAccent[3]{};
    bool m_hasWallAccent = false, m_accentBusy = false;
    std::thread m_wallThread;
    void UpdateAccent();
    void SetThemeAccent(const Settings& e);
    void RunCorner(int action);
    void UpdateCpuWatch();
    bool m_onAc = true;
};
