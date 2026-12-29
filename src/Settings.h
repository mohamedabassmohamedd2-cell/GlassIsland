#pragma once
#include <string>

// Plain INI file in %APPDATA%\GlassIsland\settings.ini (no JSON library needed).
// Crash-safe INI write: the change is made on settings.ini.tmp, flushed to disk, then swapped
// in with MoveFileEx(REPLACE_EXISTING | WRITE_THROUGH). A crash or power cut leaves either the
// old or the new file, never a half-written one. Same arguments as WritePrivateProfileStringW.
bool IniWrite(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* path);

struct Settings {
    static inline bool s_safeMode = false;  // --safe-mode: Load() switches the risky parts off
    float animationSpeed = 1.0f;   // 0.25 .. 3.0
    float glassOpacity = 0.85f;    // 0.3 .. 1.0
    float accent[3] = {0.204f, 0.780f, 0.349f};  // status dot colour

    bool showMedia = true;
    bool showVolume = true;
    bool showBrightness = true;
    bool showBattery = true;
    bool reactiveBars = true;      // media equalizer follows the actual sound
    int islandMonitor = 0;         // 0 main display, 1..3 the 1st..3rd display from the left
    int islandSize = 0;            // resting pill: 0 small, 1 medium, 2 large
    int islandStyle = 0;           // 0 notch (grows out of the top edge), 1 floating glass pill
    int islandEffects = 1;         // 0 calm (no bounce, squash, gloss or glow), 1 full
    int look = 0;                  // 0 classic, 1 Fluent glass (accent edge + indicator bar; opt-in)
    bool hairlines = false;        // opt-in "Sharp" look: crisp 1 px outlines instead of soft shadows
    int corners = 2;               // 0 sharp, 1 crisp (2 DIP), 2 soft (6 DIP, default), 3 rounded (original)
    int islandLook = 0;            // notch: 0 black, 1 frosted glass (blurs what's behind it)
    bool islandLyrics = true;      // synced lyrics from lrclib.net in the notch
    bool islandClickOnly = true;
    bool quietWhileBusy = true;    // hold notch cards while typing; skip them over fullscreen apps   // opens only when clicked; hovering just lights it up
    bool islandHoverOpen = false;  // resting the mouse on it opens it fully (else a small peek first)
    bool islandRememberTab = false;  // open on the tab used last (else Now)
    bool islandGlow = true;        // notch rim glows in the album art's colour while music plays
    bool barHideMaximized = true;  // a maximized window hides the top bar (touch the top edge to show it)
    int barStyle = 0;              // 0 status pill in the top-right corner, 1 full-width bar
    int barPosition = 0;           // corner pill: 0 top-right, 1 bottom-right (beside the dock, a split taskbar)
    int islandIdle = 0;            // resting content: 0 nothing, 1 clock, 2 battery, 3 CPU pulse dot, 4 smart (next meeting, else clock)
    bool islandHide = false;       // vanish completely while nothing is happening
    bool islandNotifications = true;  // new notifications drop out of the island
    bool islandHeat = true;        // warn when one app keeps the CPU busy
    bool pulseBar = true;          // CPU / GPU / RAM sparklines in the top bar
    bool pulseDock = true;         // CPU / memory of an app when hovering its dock icon
    bool trimWhenIdle = true;      // give memory back to Windows while the island rests

    // Liquid glass
    // Live Activities (v1.0 Phase 3)
    bool liveApi = true, liveBluetooth = true, liveDownloads = true, liveUsb = true, liveCalendar = true;
    std::wstring focusAllow;   // [Focus] Allow: ';'-separated app names whose notifications still show during Focus
    std::wstring calendarIcs;  // ';'-separated .ics paths (wildcards, %VARS%)
    // v1.0 Phase 4
    bool focusPomodoro = false;      // turning Focus on starts a 25-minute timer in the notch
    bool barDesktops = true;         // top bar: which virtual desktop (when there are several); wheel switches
    bool dockCurrentDesktop = true;  // dock: only windows on the current virtual desktop (Windows' default)
    bool weather = true;             // weather in the top bar (Windows location -> open-meteo.com)
    int weatherUnits = 0;            // 0 auto (home region), 1 Celsius, 2 Fahrenheit
    bool snapToNotch = true;         // drag a window to the top centre: snap targets
    bool liquid = false;                // true = captured-desktop liquid glass (opt-in since v1.0)
    bool nativeGlass = true;            // liquid off: the compositor's live blur (false = flat dark glass)
    float refraction = 1.0f;            // 0 .. 2
    float frost = 1.0f;                 // 0 .. 2 (blur)
    float darkness = 0.55f;             // 0 .. 1
    bool visibleInScreenshots = false;  // true = island shows in screenshots; glass refreshes on interaction

    // Floating glass dock
    bool dockEnabled = true;
    float dockIconSize = 44.f;   // 28 .. 72 DIP
    int dockStyle = 0;           // 0 Classic (magnify, bouncing icons), 1 Fluent (hover tiles, accent bars, no magnify)
    float dockMagnify = 1.6f;    // 1.0 (off) .. 2.2
    bool dockReserveSpace = true;  // maximized windows stop above the dock (only when always shown)
    int dockHide = 3;  // 0 always show, 1 auto-hide, 2 hide when a window covers it, 3 hide when a window fills the screen
    bool dockPreviews = true;      // live window thumbnails on hover
    bool dockStacks = true;        // Downloads stack + Recycle Bin at the right end
    bool dockSearch = true;        // the Search button next to Start
    bool dockBadges = true;        // unread notification counts on icons
    bool dockTiles = true;         // odd-shaped icons sit on a uniform rounded tile
    bool barAppName = false;       // active app's name next to the launcher button
    // hot corners: 0 nothing, 1 launcher, 2 control center, 3 notification center,
    // 4 activity, 5 task view, 6 show desktop, 7 lock
    int hotTL = 0, hotTR = 3, hotBL = 0, hotBR = 6;
    // Phase 18
    bool fsHide = true;            // everything hides while an app is fullscreen (games, video, F11)
    bool fsOverlay = false;        // small CPU / GPU / RAM pill over fullscreen apps
    bool barAllMonitors = true;    // a top bar on every monitor
    bool wallpaperAccent = true;   // accent colour taken from the wallpaper
    bool clipHistory = true;       // clipboard shelf in the island (memory only)
    bool restyleMenus = false;     // our look on Explorer's right-click menus (loads a library into Explorer)
    bool debugMenus = false;       // [Debug] Menus=1: the library logs the elements it sees
    bool dockFollowMouse = true;   // the dock moves to the monitor whose bottom edge you touch
    int liteMode = 1;              // 0 off, 1 when battery saver is on, 2 always
    int theme = 0;                 // 0 follow Windows, 1 dark, 2 light
    bool light = false;            // derived: the appearance in use (not saved)
    int reduceMotion = 0;          // 0 follow Windows ("Animation effects"), 1 always, 2 never

    // Replace mode: hide the Windows taskbar, show the glass top bar
    bool replaceTaskbar = false;

    // Launcher (Start replacement)
    int launcherStyle = 0;  // 0 Launchpad (full screen app grid), 1 panel, 2 Spotlight, 3 Orbit (small, above Start)
    int launcherGridDensity = 1;  // 0: 6x4, 1: 7x5, 2: 8x6
    float launcherIconScale = 1.f;
    float launcherBackdropDim = 0.3f;
    float launcherBackdropBlur = 1.f;
    bool launcherWinKey = true;  // a lone Win key / Ctrl+Esc opens our launcher
    bool ccWinA = true;          // Win+A opens our control center
    bool ncWinN = true;          // Win+N opens our notification center
    bool taskbarButtons = false; // Windows taskbar: Start / quick settings / clock clicks open our panels
    bool barBatteryPercent = true;  // top bar: "54%" next to the battery
    std::wstring webSearch = L"https://www.google.com/search?q=";
    // v1.0 Phase 6
    int language = 0;              // 0 Windows' language, 1 English, 2 Arabic (applies after a restart)
    std::wstring languageCode;     // [General] LanguageCode=xx-YY: a custom lang\xx-YY.lang file instead
    bool firstRun = false;         // derived: settings.ini didn't exist when GlassIsland started

    std::wstring path;
    bool debugFrameLog = false;  // [Debug] FrameLog=1: log every UI-thread stall over 12 ms

    bool Load();  // creates the file with defaults on first run
    bool LoadFromFile(const std::wstring& iniPath);  // parses an existing INI file (also used by tests)

private:
    bool LoadValues();
};

// The corner pill sits at the bottom-right, level with the dock: Wi-Fi / sound / battery / clock
// apart from the apps. Panels it opens then rise from the bottom instead of dropping from the top.
inline bool BarAtBottom(const Settings& s) { return s.barPosition == 1 && s.barStyle == 0; }
// How much of the screen's bottom the dock row (and the pill beside it) takes, in DIP.
inline float BottomRowDip(const Settings& s) { return s.dockIconSize + 18.f + 16.f; }
