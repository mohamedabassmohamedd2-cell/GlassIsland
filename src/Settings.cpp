#include "Settings.h"
#include "SettingsParse.h"
#include <windows.h>
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <cwchar>
#include <mutex>
#include "Log.h"

namespace {
const char kDefaultIni[] =
    "; GlassIsland settings. Edit, save, then choose \"Reload settings\" from the tray menu.\r\n"
    "[Island]\r\n"
    "; Animation speed: 0.5 = slow and floaty, 1.0 = default, 2.0 = snappy\r\n"
    "AnimationSpeed=1.0\r\n"
    "; Glass body opacity: 0.3 (see-through) .. 1.0 (solid)\r\n"
    "GlassOpacity=0.85\r\n"
    "; Accent colour for the status dot (hex RGB)\r\n"
    "AccentColor=34C759\r\n"
    "\r\n"
    "[Activities]\r\n"
    "; 1 = on, 0 = off\r\n"
    "Media=1\r\n"
    "Volume=1\r\n"
    "Brightness=1\r\n"
    "Battery=1\r\n"
    "; Media equalizer bars follow the actual sound (1) or stay still (0)\r\n"
    "ReactiveBars=1\r\n"
    "\r\n"
    "[Performance]\r\n"
    "; Return unused memory to Windows a few seconds after the island goes idle\r\n"
    "TrimWhenIdle=1\r\n"
    "\r\n"
    "[Glass]\r\n"
    "; 1 = liquid glass (captures the desktop to bend it at the rims), 0 = off\r\n"
    "Liquid=0\r\n"
    "; 1 = Windows' own live blur behind the glass (zero lag), 0 = flat dark glass\r\n"
    "Native=1\r\n"
    "; Edge bending: 0 = none, 1 = default, 2 = strong\r\n"
    "Refraction=1.0\r\n"
    "; Blur: 0 = clear glass, 1 = default, 2 = very frosted\r\n"
    "Frost=1.0\r\n"
    "; How dark the glass is (0..1); bright backgrounds are darkened more automatically\r\n"
    "Darkness=0.55\r\n"
    "; 0 = hidden from screenshots (live glass), 1 = visible in screenshots (glass refreshes when touched)\r\n"
    "VisibleInScreenshots=0\r\n";

bool ReadBool(const wchar_t* section, const wchar_t* key, bool def, const std::wstring& path) {
    return GetPrivateProfileIntW(section, key, def ? 1 : 0, path.c_str()) != 0;
}

float ReadFloat(const wchar_t* key, float def, float lo, float hi, const std::wstring& path,
                const wchar_t* section = L"Island") {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(section, key, L"", buf, 64, path.c_str());
    return SettingsParse::Float(buf, def, lo, hi);
}
}  // namespace

bool IniWrite(const wchar_t* section, const wchar_t* key, const wchar_t* value, const wchar_t* path) {
    static std::mutex lock;
    std::lock_guard<std::mutex> hold(lock);
    const std::wstring tmp = std::wstring(path) + L".tmp";
    if (!CopyFileW(path, tmp.c_str(), FALSE) && GetLastError() != ERROR_FILE_NOT_FOUND)
        return WritePrivateProfileStringW(section, key, value, path) != 0;  // can't stage: write in place
    if (!WritePrivateProfileStringW(section, key, value, tmp.c_str())) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        FlushFileBuffers(h);  // on disk before it replaces the original
        CloseHandle(h);
    }
    if (!MoveFileExW(tmp.c_str(), path, MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());  // e.g. an editor holds settings.ini open: write in place
        return WritePrivateProfileStringW(section, key, value, path) != 0;
    }
    return true;
}

bool Settings::Load() {
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) return false;
    std::wstring dir = std::wstring(appData) + L"\\GlassIsland";
    CoTaskMemFree(appData);
    CreateDirectoryW(dir.c_str(), nullptr);
    path = dir + L"\\settings.ini";

    const std::wstring bak = path + L".bak";
    DeleteFileW((path + L".tmp").c_str());  // left over from a write cut short
    auto valid = [](const std::wstring& p) {
        wchar_t names[64]{};
        return GetPrivateProfileSectionNamesW(names, 64, p.c_str()) > 0;
    };
    static bool s_loaded = false;
    const bool firstLoad = !s_loaded;
    s_loaded = true;
    if (GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES && !valid(path) && valid(bak)) {
        CopyFileW(bak.c_str(), path.c_str(), FALSE);  // emptied or damaged: last good copy
        Log(L"settings.ini was damaged: restored the last good copy");
    }
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        if (firstLoad) firstRun = true;  // no settings yet: the setup wizard runs
        const std::wstring tmp = path + L".tmp";
        FILE* f = nullptr;
        if (_wfopen_s(&f, tmp.c_str(), L"wb") == 0 && f) {
            fwrite(kDefaultIni, 1, sizeof(kDefaultIni) - 1, f);
            fflush(f);
            fclose(f);
            MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH);
        }
    } else {
        static bool backedUp = false;  // once per run: the file this run started from was good
        if (!backedUp && valid(path)) backedUp = CopyFileW(path.c_str(), bak.c_str(), FALSE) != 0;
    }

    return LoadValues();
}

bool Settings::LoadFromFile(const std::wstring& iniPath) {
    if (iniPath.empty() || GetFileAttributesW(iniPath.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    path = iniPath;
    return LoadValues();
}

bool Settings::LoadValues() {
    animationSpeed = ReadFloat(L"AnimationSpeed", 1.0f, 0.25f, 3.0f, path);
    glassOpacity = ReadFloat(L"GlassOpacity", 0.85f, 0.3f, 1.0f, path);

    wchar_t hex[16]{};
    GetPrivateProfileStringW(L"Island", L"AccentColor", L"34C759", hex, 16, path.c_str());
    const wchar_t* p = hex[0] == L'#' ? hex + 1 : hex;
    wchar_t* end = nullptr;
    const unsigned long rgb = wcstoul(p, &end, 16);
    if (end != p) {
        accent[0] = ((rgb >> 16) & 0xFF) / 255.f;
        accent[1] = ((rgb >> 8) & 0xFF) / 255.f;
        accent[2] = (rgb & 0xFF) / 255.f;
    }

    wchar_t probe[8]{};  // detects keys missing from older settings files
    showMedia = ReadBool(L"Activities", L"Media", true, path);
    showVolume = ReadBool(L"Activities", L"Volume", true, path);
    showBrightness = ReadBool(L"Activities", L"Brightness", true, path);
    showBattery = ReadBool(L"Activities", L"Battery", true, path);
    if (!GetPrivateProfileStringW(L"Activities", L"ReactiveBars", L"", probe, 8, path.c_str()))
        IniWrite(L"Activities", L"ReactiveBars", L"1", path.c_str());
    reactiveBars = ReadBool(L"Activities", L"ReactiveBars", true, path);
    // Island 2.0 (older files get the keys written with their defaults)
    const struct { const wchar_t* key; const wchar_t* def; } islandKeys[] = {
        {L"Size", L"0"}, {L"IdleContent", L"0"}, {L"HideWhenIdle", L"0"}, {L"Notifications", L"1"}, {L"HeatAlert", L"1"}};
    for (const auto& k : islandKeys)
        if (!GetPrivateProfileStringW(L"Island", k.key, L"", probe, 8, path.c_str()))
            IniWrite(L"Island", k.key, k.def, path.c_str());
    islandSize = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Island", L"Size", 0, path.c_str())), 0, 2);
    islandMonitor = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Island", L"Monitor", 0, path.c_str())), 0, 3);
    islandStyle = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Island", L"Style", 0, path.c_str())), 0, 1);
    corners = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"Corners", 2, path.c_str())), 0, 3);
    islandLook = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Island", L"NotchLook", 0, path.c_str())), 0, 1);
    islandHoverOpen = ReadBool(L"Island", L"HoverOpens", false, path);
    islandLyrics = ReadBool(L"Island", L"Lyrics", true, path);
    islandClickOnly = ReadBool(L"Island", L"ClickOnly", true, path);
    quietWhileBusy = ReadBool(L"Island", L"QuietWhileBusy", true, path);
    islandRememberTab = ReadBool(L"Island", L"RememberTab", false, path);
    islandGlow = ReadBool(L"Island", L"MusicGlow", true, path);
    barHideMaximized = ReadBool(L"TopBar", L"HideMaximized", true, path);
    barStyle = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"TopBar", L"Style", 0, path.c_str())), 0, 1);
    barPosition = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"TopBar", L"Position", 0, path.c_str())), 0, 1);
    islandIdle = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Island", L"IdleContent", 0, path.c_str())), 0, 4);
    islandHide = ReadBool(L"Island", L"HideWhenIdle", false, path);
    islandNotifications = ReadBool(L"Island", L"Notifications", true, path);
    islandHeat = ReadBool(L"Island", L"HeatAlert", true, path);
    for (const wchar_t* k : {L"Bar", L"DockStats"})
        if (!GetPrivateProfileStringW(L"Pulse", k, L"", probe, 8, path.c_str()))
            IniWrite(L"Pulse", k, L"1", path.c_str());
    pulseBar = ReadBool(L"Pulse", L"Bar", true, path);
    pulseDock = ReadBool(L"Pulse", L"DockStats", true, path);
    trimWhenIdle = ReadBool(L"Performance", L"TrimWhenIdle", true, path);

    liquid = ReadBool(L"Glass", L"Liquid", false, path);
    nativeGlass = ReadBool(L"Glass", L"Native", true, path);
    liveApi = ReadBool(L"Activities", L"Api", true, path);
    liveBluetooth = ReadBool(L"Activities", L"Bluetooth", true, path);
    liveDownloads = ReadBool(L"Activities", L"Downloads", true, path);
    liveUsb = ReadBool(L"Activities", L"Usb", true, path);
    liveCalendar = ReadBool(L"Activities", L"Calendar", true, path);
    focusPomodoro = ReadBool(L"Focus", L"Pomodoro", false, path);
    {
        wchar_t allow[1024] = L"";
        GetPrivateProfileStringW(L"Focus", L"Allow", L"", allow, 1024, path.c_str());
        focusAllow = allow;
    }
    barDesktops = ReadBool(L"TopBar", L"Desktops", true, path);
    dockCurrentDesktop = ReadBool(L"Dock", L"CurrentDesktopOnly", true, path);
    weather = ReadBool(L"Weather", L"Enabled", true, path);
    weatherUnits = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Weather", L"Units", 0, path.c_str())), 0, 2);
    snapToNotch = ReadBool(L"Window", L"SnapToNotch", true, path);
    {
        wchar_t ics[1024]{};
        GetPrivateProfileStringW(L"Calendar", L"Ics", L"%APPDATA%\\GlassIsland\\calendars\\*.ics", ics, 1024, path.c_str());
        calendarIcs = ics;
    }
    refraction = ReadFloat(L"Refraction", 1.0f, 0.f, 2.f, path, L"Glass");
    frost = ReadFloat(L"Frost", 1.0f, 0.f, 2.f, path, L"Glass");
    darkness = ReadFloat(L"Darkness", 0.55f, 0.f, 1.f, path, L"Glass");
    visibleInScreenshots = ReadBool(L"Glass", L"VisibleInScreenshots", false, path);

    // Files from older versions have no [Dock] section: add it so it can be edited.
    if (!GetPrivateProfileStringW(L"Dock", L"Enabled", L"", probe, 8, path.c_str())) {
        IniWrite(L"Dock", L"Enabled", L"1", path.c_str());
        IniWrite(L"Dock", L"IconSize", L"44", path.c_str());
        IniWrite(L"Dock", L"Magnify", L"1.6", path.c_str());
        IniWrite(L"Dock", L"ReserveSpace", L"1", path.c_str());
    }
    dockEnabled = ReadBool(L"Dock", L"Enabled", true, path);
    dockIconSize = ReadFloat(L"IconSize", 44.f, 28.f, 72.f, path, L"Dock");
    dockMagnify = ReadFloat(L"Magnify", 1.6f, 1.f, 2.2f, path, L"Dock");
    dockStyle = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Dock", L"Style", 0, path.c_str())), 0, 1);
    dockReserveSpace = ReadBool(L"Dock", L"ReserveSpace", true, path);
    {
        const struct { const wchar_t* key; const wchar_t* def; } dockKeys[] = {
            {L"Hide", L"3"}, {L"Previews", L"1"}, {L"Stacks", L"1"}, {L"Badges", L"1"}, {L"IconTiles", L"1"}};
        wchar_t probe2[8]{};
        for (const auto& k : dockKeys)
            if (!GetPrivateProfileStringW(L"Dock", k.key, L"", probe2, 8, path.c_str()))
                IniWrite(L"Dock", k.key, k.def, path.c_str());
    }
    dockHide = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Dock", L"Hide", 3, path.c_str())), 0, 3);
    dockPreviews = ReadBool(L"Dock", L"Previews", true, path);
    dockStacks = ReadBool(L"Dock", L"Stacks", true, path);
    dockSearch = ReadBool(L"Dock", L"Search", true, path);
    dockBadges = ReadBool(L"Dock", L"Badges", true, path);
    dockTiles = ReadBool(L"Dock", L"IconTiles", true, path);
    {
        const struct { const wchar_t* sec; const wchar_t* key; const wchar_t* def; } keys17[] = {
            {L"TopBar", L"AppName", L"0"},      {L"HotCorners", L"TopLeft", L"0"},
            {L"HotCorners", L"TopRight", L"3"}, {L"HotCorners", L"BottomLeft", L"0"},
            {L"HotCorners", L"BottomRight", L"6"}};
        wchar_t p3[8]{};
        for (const auto& k : keys17)
            if (!GetPrivateProfileStringW(k.sec, k.key, L"", p3, 8, path.c_str()))
                IniWrite(k.sec, k.key, k.def, path.c_str());
    }
    barAppName = ReadBool(L"TopBar", L"AppName", false, path);
    {
        const struct { const wchar_t* sec; const wchar_t* key; const wchar_t* def; } keys18[] = {
            {L"Fullscreen", L"HideAll", L"1"}, {L"Fullscreen", L"Overlay", L"0"}, {L"TopBar", L"AllMonitors", L"1"},
            {L"Appearance", L"WallpaperAccent", L"1"}, {L"Island", L"Style", L"0"}, {L"TopBar", L"Style", L"0"}, {L"Island", L"NotchLook", L"0"}, {L"Island", L"HoverOpens", L"0"}, {L"Island", L"RememberTab", L"0"}, {L"Island", L"MusicGlow", L"1"}, {L"TopBar", L"HideMaximized", L"1"}, {L"Clipboard", L"History", L"1"},
            {L"Dock", L"FollowMouse", L"1"},   {L"Performance", L"LiteMode", L"1"}, {L"Performance", L"ReduceMotion", L"0"},
            {L"Appearance", L"Theme", L"0"}, {L"Appearance", L"Hairlines", L"0"}, {L"Appearance", L"Look", L"0"}, {L"Island", L"Effects", L"1"}, {L"TopBar", L"Position", L"0"}, {L"Dock", L"Style", L"0"}, {L"Dock", L"Search", L"1"}};
        wchar_t p4[8]{};
        for (const auto& k : keys18)
            if (!GetPrivateProfileStringW(k.sec, k.key, L"", p4, 8, path.c_str()))
                IniWrite(k.sec, k.key, k.def, path.c_str());
    }
    fsHide = ReadBool(L"Fullscreen", L"HideAll", true, path);
    fsOverlay = ReadBool(L"Fullscreen", L"Overlay", false, path);
    barAllMonitors = ReadBool(L"TopBar", L"AllMonitors", true, path);
    wallpaperAccent = ReadBool(L"Appearance", L"WallpaperAccent", true, path);
    hairlines = ReadBool(L"Appearance", L"Hairlines", false, path);
    islandEffects = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Island", L"Effects", 1, path.c_str())), 0, 1);
    look = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"Look", 0, path.c_str())), 0, 1);
    clipHistory = ReadBool(L"Clipboard", L"History", true, path);
    restyleMenus = ReadBool(L"Explorer", L"RestyleMenus", false, path);
    debugMenus = ReadBool(L"Debug", L"Menus", false, path);
    dockFollowMouse = ReadBool(L"Dock", L"FollowMouse", true, path);
    liteMode = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Performance", L"LiteMode", 1, path.c_str())), 0, 2);
    theme = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Appearance", L"Theme", 0, path.c_str())), 0, 2);
    reduceMotion = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Performance", L"ReduceMotion", 0, path.c_str())), 0, 2);
    auto corner = [&](const wchar_t* key, int def) {
        return std::clamp(static_cast<int>(GetPrivateProfileIntW(L"HotCorners", key, def, path.c_str())), 0, 7);
    };
    hotTL = corner(L"TopLeft", 0);
    hotTR = corner(L"TopRight", 3);
    hotBL = corner(L"BottomLeft", 0);
    hotBR = corner(L"BottomRight", 6);
    if (!GetPrivateProfileStringW(L"Shell", L"ReplaceTaskbar", L"", probe, 8, path.c_str()))
        IniWrite(L"Shell", L"ReplaceTaskbar", L"0", path.c_str());
    replaceTaskbar = ReadBool(L"Shell", L"ReplaceTaskbar", false, path);
    if (!GetPrivateProfileStringW(L"Launcher", L"WinKey", L"", probe, 8, path.c_str())) {
        IniWrite(L"Launcher", L"WinKey", L"1", path.c_str());
        IniWrite(L"Launcher", L"WebSearch", L"https://www.google.com/search?q=", path.c_str());
    }
    launcherWinKey = ReadBool(L"Launcher", L"WinKey", true, path);
    debugFrameLog = GetPrivateProfileIntW(L"Debug", L"FrameLog", 0, path.c_str()) != 0;
    launcherStyle = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Launcher", L"Style", 2, path.c_str())), 0, 3);  // v1.0: Spotlight by default
    launcherGridDensity = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"Launcher", L"GridDensity", 1, path.c_str())), 0, 2);
    launcherIconScale = ReadFloat(L"IconScale", 1.f, 0.7f, 1.5f, path, L"Launcher");
    launcherBackdropDim = ReadFloat(L"BackdropDim", 0.3f, 0.f, 0.7f, path, L"Launcher");
    launcherBackdropBlur = ReadFloat(L"BackdropBlur", 1.f, 0.5f, 2.f, path, L"Launcher");
    if (!GetPrivateProfileStringW(L"ControlCenter", L"WinA", L"", probe, 8, path.c_str()))
        IniWrite(L"ControlCenter", L"WinA", L"1", path.c_str());
    ccWinA = ReadBool(L"ControlCenter", L"WinA", true, path);
    if (!GetPrivateProfileStringW(L"Notifications", L"WinN", L"", probe, 8, path.c_str()))
        IniWrite(L"Notifications", L"WinN", L"1", path.c_str());
    ncWinN = ReadBool(L"Notifications", L"WinN", true, path);
    taskbarButtons = ReadBool(L"Shell", L"TaskbarButtons", false, path);
    if (!GetPrivateProfileStringW(L"Bar", L"BatteryPercent", L"", probe, 8, path.c_str()))
        IniWrite(L"Bar", L"BatteryPercent", L"1", path.c_str());
    barBatteryPercent = ReadBool(L"Bar", L"BatteryPercent", true, path);
    {
        wchar_t url[512]{};
        GetPrivateProfileStringW(L"Launcher", L"WebSearch", L"https://www.google.com/search?q=", url, 512, path.c_str());
        webSearch = url[0] ? url : L"https://www.google.com/search?q=";
    }
    language = std::clamp(static_cast<int>(GetPrivateProfileIntW(L"General", L"Language", 0, path.c_str())), 0, 2);
    {
        wchar_t code[32]{};
        GetPrivateProfileStringW(L"General", L"LanguageCode", L"", code, 32, path.c_str());
        languageCode = code;
    }
    // One design. Older files, and the presets and style pickers that used to be here, could put
    // any of these back to another look, or bring Windows' taskbar back beside ours.
    look = 0;
    corners = 3;  // phone-like: the roundest corners
    hairlines = true;
    islandStyle = 1;
    islandLook = 0;  // black, like the Dynamic Island
    islandEffects = 0;
    barStyle = 0;
    barPosition = 1;
    dockEnabled = true;
    dockStyle = 1;
    dockHide = 3;  // with the status pill: shown until a window fills the screen
    barHideMaximized = true;
    launcherStyle = 3;
    liquid = false;
    nativeGlass = true;
    replaceTaskbar = true;
    taskbarButtons = true;
    if (s_safeMode) {  // after a crash loop: nothing that hooks, replaces or shades
        replaceTaskbar = restyleMenus = false;
        launcherWinKey = ccWinA = ncWinN = taskbarButtons = false;
        hotTL = hotTR = hotBL = hotBR = 0;
        dockFollowMouse = false;
        liquid = nativeGlass = false;
    }
    return true;
}

