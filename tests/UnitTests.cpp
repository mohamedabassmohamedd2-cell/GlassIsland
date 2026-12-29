#include "../src/Secret.h"
#include "MenuHookShared.h"
#include "Convert.h"
#include "LiveJson.h"
#include "LauncherSearch.h"
#include "LauncherCalc.h"
#include "SettingsParse.h"
#include "Settings.h"
#include "BackgroundTasks.h"
#include "Animation.h"
#include "ClipKind.h"
#include "TaskbarClicks.h"
#include "AudioMixer.h"
#include "ActivityActions.h"
#include "ClipboardHistory.h"
#include "Extras.h"
#include "L10n.h"
#include "Lyrics.h"
#include "SettingsFields.h"

#include <atomic>
#include <chrono>
#include <fstream>
#include <sstream>
#include <thread>

#include <iostream>
#include <string>

namespace {
int failures = 0;
void Check(bool condition, const char* name) {
    if (!condition) {
        std::cerr << "FAIL: " << name << '\n';
        ++failures;
    }
}

void TestMenuHook() {
    const std::wstring now = MenuHook::ExplorerIdentity(100, 5000);
    Check(!MenuHook::ShouldAutoDisable(L"", now), "menus: clean start stays on");
    Check(!MenuHook::ShouldAutoDisable(now, now), "menus: same Explorer stays on");
    Check(MenuHook::ShouldAutoDisable(MenuHook::ExplorerIdentity(99, 1000), now), "menus: Explorer restarted turns off");
    Check(MenuHook::ShouldAutoDisable(MenuHook::ExplorerIdentity(100, 1000), now), "menus: reused pid turns off");
    Check(MenuHook::BuildId("a", 1) != MenuHook::BuildId("b", 1), "menus: build id follows the bytes");
}

void TestConvert() {
    std::wstring value, detail;
    Check(SmartConvert(L"15 kg to lbs", value, detail) && value == L"33.069339", "unit conversion");
    Check(SmartConvert(L"0xff to dec", value, detail) && value == L"255", "hex conversion");
    Check(!SmartConvert(L"5 kg to seconds", value, detail), "reject incompatible units");
    Check(SmartExtraConvert(L"20% of 450", value, detail) && value == L"90", "percentage conversion");
    Check(SmartExtraConvert(L"1080 px to rem", value, detail) && value == L"67.5 rem", "CSS unit conversion");
}

void TestSettingsValues() {
    Check(SettingsParse::Float(L"1.5", 1.0f, 0.25f, 3.0f) == 1.5f, "parse setting float");
    Check(SettingsParse::Float(L"", 1.0f, 0.25f, 3.0f) == 1.0f, "empty setting uses default");
    Check(SettingsParse::Float(L"invalid", 1.0f, 0.25f, 3.0f) == 1.0f, "invalid setting uses default");
    Check(SettingsParse::Float(L"99", 1.0f, 0.25f, 3.0f) == 3.0f, "setting clamps high value");
    Check(SettingsParse::Float(L"-99", 1.0f, 0.25f, 3.0f) == 0.25f, "setting clamps low value");
}

void TestSettingsIni() {
    wchar_t tempDir[MAX_PATH]{}, file[MAX_PATH]{};
    Check(GetTempPathW(MAX_PATH, tempDir) != 0 && GetTempFileNameW(tempDir, L"gis", 0, file) != 0,
          "create temporary settings file");
    if (!file[0]) return;
    WritePrivateProfileStringW(L"Island", L"AnimationSpeed", L"99", file);
    WritePrivateProfileStringW(L"Island", L"GlassOpacity", L"0.1", file);
    WritePrivateProfileStringW(L"Island", L"AccentColor", L"#FF0080", file);
    WritePrivateProfileStringW(L"Island", L"Size", L"9", file);
    WritePrivateProfileStringW(L"Activities", L"Media", L"0", file);
    WritePrivateProfileStringW(L"Dock", L"Enabled", L"0", file);
    WritePrivateProfileStringW(L"Dock", L"IconSize", L"200", file);
    WritePrivateProfileStringW(L"Dock", L"Magnify", L"0", file);
    WritePrivateProfileStringW(L"Appearance", L"Theme", L"9", file);
    WritePrivateProfileStringW(L"Weather", L"Units", L"8", file);
    WritePrivateProfileStringW(L"Shell", L"ReplaceTaskbar", L"1", file);

    Settings settings;
    Check(settings.LoadFromFile(file), "load settings INI from path");
    Check(settings.animationSpeed == 3.f && settings.glassOpacity == 0.3f, "clamp settings float ranges");
    Check(settings.accent[0] == 1.f && settings.accent[1] == 0.f && settings.accent[2] > 0.49f,
          "parse accent color");
    Check(settings.islandSize == 2 && settings.theme == 2 && settings.weatherUnits == 2, "clamp settings choices");
    Check(!settings.showMedia && settings.dockEnabled && settings.replaceTaskbar, "parse settings booleans; the dock is always on");
    Check(settings.dockIconSize == 72.f && settings.dockMagnify == 1.f, "clamp dock settings");
    Check(settings.reactiveBars, "missing setting uses default");
    Check(settings.hairlines && settings.corners == 3 && settings.look == 0 && settings.islandEffects == 0,
          "one design: hairlines, soft corners, calm");
    WritePrivateProfileStringW(L"Appearance", L"Corners", L"0", file);
    WritePrivateProfileStringW(L"Appearance", L"Look", L"7", file);
    Settings fluent;
    Check(fluent.LoadFromFile(file) && fluent.corners == 3 && fluent.look == 0, "an older look setting cannot change it");
    wchar_t effects[8]{};
    GetPrivateProfileStringW(L"Island", L"Effects", L"", effects, ARRAYSIZE(effects), file);
    Check(std::wstring(effects) == L"1", "island effects default written for older files");
    WritePrivateProfileStringW(L"Island", L"Effects", L"0", file);
    WritePrivateProfileStringW(L"Launcher", L"Style", L"3", file);
    Settings calm;
    Check(calm.LoadFromFile(file) && calm.islandEffects == 0 && calm.launcherStyle == 3, "calm island and Orbit launcher load");
    WritePrivateProfileStringW(L"Launcher", L"Style", L"9", file);
    Settings orbit;
    Check(orbit.LoadFromFile(file) && orbit.launcherStyle == 3, "launcher style is clamped to Orbit");
    Check(orbit.barPosition == 1 && BarAtBottom(orbit), "status pill is at the bottom right");
    WritePrivateProfileStringW(L"TopBar", L"Position", L"1", file);
    WritePrivateProfileStringW(L"TopBar", L"Style", L"0", file);
    Settings split;
    Check(split.LoadFromFile(file) && BarAtBottom(split), "bottom-right pill loads");
    split.barStyle = 1;
    Check(!BarAtBottom(split), "a full-width bar never goes to the bottom");
    split.dockIconSize = 32.f;
    Check(BottomRowDip(split) == 66.f, "bottom row = dock height plus gaps");
    Check(split.dockStyle == 1 && split.dockEnabled && split.replaceTaskbar, "Fluent dock replaces the taskbar");
    Check(split.dockSearch, "dock Search button on by default");
    Check(split.islandMonitor == 0 && split.focusAllow.empty(), "island on the main display, no Focus allow-list by default");
    Check(split.islandIdle == 0, "island rests empty by default (Smart is opt-in)");
    {  // the design is fixed: nothing in Settings switches to another one
        auto field = [](const wchar_t* label, int tab) -> const SettingsCatalog::Field* {
            for (int i = 0; i < SettingsCatalog::kFieldCount; ++i)
                if (SettingsCatalog::kFields[i].tab == tab && SettingsCatalog::kFields[i].label &&
                    std::wstring(SettingsCatalog::kFields[i].label) == label)
                    return &SettingsCatalog::kFields[i];
            return nullptr;
        };
        Check(!field(L"Launcher style", 4) && !field(L"Look", 3) && !field(L"Quick looks", 1) && !field(L"Presets", 6),
              "no option offers another design");
        int pictures = 0;
        for (int i = 0; i < SettingsCatalog::kFieldCount; ++i) pictures += SettingsCatalog::kFields[i].picture > 0;
        Check(pictures == 0, "no style pickers left");
    }
    WritePrivateProfileStringW(L"Dock", L"Style", L"5", file);
    Settings fluentDock;
    Check(fluentDock.LoadFromFile(file) && fluentDock.dockStyle == 1, "dock style loads and clamps to Fluent");
    wchar_t migrated[8]{};
    GetPrivateProfileStringW(L"Activities", L"ReactiveBars", L"", migrated, ARRAYSIZE(migrated), file);
    Check(std::wstring(migrated) == L"1", "write missing setting migration default");
    DeleteFileW(file);
}

void TestSecret() {
    const std::wstring text = L"token \u0645\u062B\u0628\u062A\nsecond line";
    const std::wstring sealed = Secret::Seal(text);
    Check(Secret::IsSealed(sealed) && sealed.find(L"token") == std::wstring::npos, "sealed text is not readable");
    Check(Secret::Open(sealed) == text, "sealed text opens again");
    Check(Secret::Open(L"plain old pin") == L"plain old pin", "plain values pass through");
    Check(Secret::Open(L"enc:not-base64!!").empty(), "damaged sealed value opens empty");
}

void TestLauncherSearch() {
    Check(LauncherSearch::Score(L"visual studio code", L"vsc") > 0.f, "launcher initials search");
    Check(LauncherSearch::Score(L"visual studio code", L"studio") > 0.f, "launcher word search");
    Check(LauncherSearch::Score(L"visual studio code", L"notepad") == 0.f, "launcher no-match search");
    Check(LauncherSearch::ParseColour(L"#3b82f6") == 0x3B82F6, "parse hex color");
    Check(LauncherSearch::ParseColour(L"rgb(59, 130, 246)") == 0x3B82F6, "parse rgb color");
    Check(LauncherSearch::AppCategory(L"visual studio code") == 3, "categorize developer app");
    Check(LauncherSearch::InTab(2, 4), "media apps appear in creative tab");
}

void TestLauncherCalculator() {
    std::wstring result;
    Check(LauncherCalc::Evaluate(L"12*(3+4)/2", result) && result == L"42", "launcher calculator precedence");
    Check(LauncherCalc::Evaluate(L"sqrt(2)", result) && result == L"1.414213562", "launcher calculator function");
    Check(!LauncherCalc::Evaluate(L"1+", result), "reject incomplete calculator expression");
}

void TestLiveJson() {
    LiveJson::Object object;
    Check(LiveJson::ParseObject(R"({"id":"job-1","title":"Build","progress":0.25,"dismiss":false,"extra":{"a":[1,true]}})", object),
          "parse activity object and skip nested values");
    Check(object.strings["id"] == "job-1" && object.strings["title"] == "Build", "read string fields");
    Check(object.numbers["progress"] == 0.25 && !object.booleans["dismiss"], "read number and boolean fields");

    Check(LiveJson::ParseObject(R"({"text":"line\n\uD83D\uDE00"})", object), "decode escapes and surrogate pair");
    Check(object.strings["text"] == std::string("line\n\xF0\x9F\x98\x80"), "unicode is UTF-8");

    Check(!LiveJson::ParseObject(R"({"id":"bad\q"})", object), "reject invalid escape");
    Check(!LiveJson::ParseObject(R"({"id":"unfinished})", object), "reject unterminated string");
    Check(!LiveJson::ParseObject(R"({"n":01})", object), "reject invalid number");
    Check(!LiveJson::ParseObject(R"({"n":1} trailing)", object), "reject trailing data");
    Check(!LiveJson::ParseObject(R"({"n":1,})", object), "reject trailing comma");
    Check(!LiveJson::ParseObject(R"({"n":1e999})", object), "reject non-finite number");
    Check(!LiveJson::ParseObject(R"({"b":trueish})", object), "reject invalid keyword suffix");

    // Nested objects and homogeneous arrays (Open-Meteo weather payload format)
    LiveJson::Object wx;
    Check(LiveJson::ParseObject(
              R"({"current":{"temperature_2m":22.4,"weather_code":1,"is_day":1},"hourly":{"time":["2026-12-14T20:00","2026-12-14T21:00"],"temperature_2m":[22.4,20.8]}})",
              wx),
          "parse nested objects and arrays");
    Check(wx.objects.count("current") && wx.objects["current"].numbers["temperature_2m"] == 22.4, "read nested object number");
    Check(wx.objects["hourly"].stringArrays["time"].size() == 2 &&
              wx.objects["hourly"].numberArrays["temperature_2m"][1] == 20.8,
          "read nested string and number arrays");

    // Root array of objects (LRCLIB search payload format)
    std::vector<LiveJson::Object> items;
    Check(LiveJson::ParseArray(R"([{"trackName":"A","syncedLyrics":null},{"trackName":"B","syncedLyrics":"[00:05.00] Hello","duration":195.5}])",
                               items) &&
              items.size() == 2,
          "parse root array of objects");
    Check(!items[0].strings.count("syncedLyrics") && items[1].strings["syncedLyrics"] == "[00:05.00] Hello" &&
              items[1].numbers["duration"] == 195.5,
          "read fields from parsed object array");
}

void TestBackgroundTasks() {
    BackgroundTasks::ResetForTests();
    std::atomic<int> ran{0};
    std::atomic<bool> release{false};
    for (int i = 0; i < 4; ++i)
        Check(BackgroundTasks::Start(L"test", [&] {
                  while (!release) std::this_thread::sleep_for(std::chrono::milliseconds(1));
                  ++ran;
              }),
              "start background task");
    Check(BackgroundTasks::Running() == 4, "running tasks are counted");
    Check(!BackgroundTasks::Shutdown(20), "shutdown times out while tasks are busy");
    Check(BackgroundTasks::ShuttingDown(), "shutdown flag is set");
    Check(!BackgroundTasks::Start(L"late", [&] { ran += 100; }), "no new work after shutdown");
    Check(!BackgroundTasks::Post(nullptr, WM_NULL, 0, 0), "post refused after shutdown");
    release = true;
    Check(BackgroundTasks::Shutdown(5000), "shutdown waits for running tasks");
    Check(ran == 4 && BackgroundTasks::Running() == 0, "every accepted task ran once");

    BackgroundTasks::ResetForTests();
    Check(BackgroundTasks::Start(L"throws", [] { throw 1; }), "start throwing task");
    Check(BackgroundTasks::Shutdown(5000), "a throwing task still finishes");
    BackgroundTasks::ResetForTests();
    Check(!BackgroundTasks::Post(nullptr, WM_NULL, 0, 0), "post refuses a missing window");
}

void TestAnimation() {
    struct Case { Anim::SpringParams p; float maxOvershoot; float maxSettle; const char* name; };
    const Case cases[] = {{Anim::kMicroSnap, 0.005f, 0.40f, "micro-snap"},
                          {Anim::kSurfaceMorph, 0.03f, 0.50f, "surface morph"},
                          {Anim::kShelfCatch, 0.005f, 0.55f, "shelf catch"}};
    for (const Case& c : cases) {
        Spring s;
        Anim::Configure(s, c.p);
        s.SetImmediate(0.f);
        s.target = 1.f;
        float peak = 0.f, t = 0.f, settledAt = -1.f;
        for (int frame = 0; frame < 240; ++frame) {  // 2 s at 120 Hz
            s.Step(1.f / 120.f);
            t += 1.f / 120.f;
            peak = std::max(peak, s.value);
            if (settledAt < 0.f && std::fabs(s.value - 1.f) < 0.02f && std::fabs(s.velocity) < 0.2f) settledAt = t;
        }
        Check(Anim::AtRest(s), c.name);
        Check(peak - 1.f <= c.maxOvershoot, "spring overshoot within preset bound");
        Check(settledAt > 0.f && settledAt <= c.maxSettle, "spring settles within preset time");
    }

    // a huge frame (debugger pause) is clamped instead of exploding
    Spring big;
    Anim::Configure(big, Anim::kMicroSnap);
    big.SetImmediate(0.f);
    big.target = 100.f;
    big.Step(5.f);
    Check(std::isfinite(big.value) && big.value < 100.f, "large dt is clamped");

    // retargeting mid-flight keeps position and velocity
    Spring s;
    Anim::Configure(s, Anim::kSurfaceMorph);
    s.SetImmediate(0.f);
    s.target = 1.f;
    for (int i = 0; i < 6; ++i) s.Step(1.f / 120.f);
    const float x = s.value, v = s.velocity;
    s.target = 0.f;
    Check(s.value == x && s.velocity == v && v > 0.f, "retarget preserves state");
    s.Step(1.f / 120.f);
    Check(std::fabs(s.value - x) <= std::fabs(v) / 120.f + 0.001f, "no jump after retarget");

    Anim::Spring2D p;
    p.Configure(Anim::kShelfCatch);
    p.SetImmediate(0.f, 0.f);
    p.SetTarget(10.f, -4.f);
    for (int i = 0; i < 480; ++i) p.Step(1.f / 240.f);
    Check(p.AtRest() && std::fabs(p.x.value - 10.f) < 0.001f && std::fabs(p.y.value + 4.f) < 0.001f, "2D spring converges");

    const Anim::Reveal first = Anim::ChildReveal(0.f, 0), later = Anim::ChildReveal(0.f, 2);
    Check(first.opacity == 0.f && first.offsetY == 6.f, "reveal starts hidden 6 px low");
    Check(Anim::ChildReveal(0.05f, 0).opacity > Anim::ChildReveal(0.05f, 1).opacity, "children are staggered");
    Check(later.opacity == 0.f, "later child waits for its turn");
    Check(Anim::ChildReveal(1.f, 3).opacity == 1.f && Anim::ChildReveal(1.f, 3).offsetY == 0.f, "reveal finishes in place");
    Check(!Anim::RevealDone(0.1f, 4) && Anim::RevealDone(0.3f, 4), "reveal completion time");
}

void TestFrecencyAndContext() {
    Check(LauncherSearch::FrecencyScore(0, 0.0) == 0.f, "never launched scores zero");
    Check(LauncherSearch::FrecencyScore(8, 0.0) > LauncherSearch::FrecencyScore(2, 0.0), "more launches rank higher");
    Check(LauncherSearch::FrecencyScore(8, 0.0) > LauncherSearch::FrecencyScore(8, 24.0 * 14), "older launches decay");
    Check(std::fabs(LauncherSearch::FrecencyScore(3, 168.0) * 2.f - LauncherSearch::FrecencyScore(3, 0.0)) < 0.001f,
          "frecency halves every week");
    Check(LauncherSearch::FrecencyScore(100000, 0.0) == 22.f, "frecency is capped");
    Check(LauncherSearch::FrecencyScore(5, -10.0) == LauncherSearch::FrecencyScore(5, 0.0), "future timestamps are not boosted");
    const int dev = LauncherSearch::AppCategory(L"code");
    Check(dev == 3 && LauncherSearch::AppCategory(L"devenv") == 3, "IDE processes are dev tools");
    Check(LauncherSearch::ContextBoost(3, 3) > 0.f, "same-category apps are boosted");
    Check(LauncherSearch::ContextBoost(2, 3) == 0.f && LauncherSearch::ContextBoost(0, 0) == 0.f, "no boost otherwise");
    Check(LauncherSearch::ParseColour(L"hsl(217, 91%, 60%)") == 0x3C83F6, "parse hsl color");
    Check(LauncherSearch::ParseColour(L"hsl(0,0%,100%)") == 0xFFFFFF, "parse hsl white");
    Check(LauncherSearch::ParseColour(L"hsl(0,120%,50%)") == -1, "reject out-of-range hsl");
}

void TestClipClassification() {
    Check(ClipClassify::Text(L"https://example.com/a?b=1") == ClipKind::Link, "classify link");
    Check(ClipClassify::Text(L"  www.example.com \n") == ClipKind::Link, "classify www link");
    Check(ClipClassify::Text(L"see https://example.com") == ClipKind::Text, "sentence with link is text");
    Check(ClipClassify::Text(L"#3b82f6") == ClipKind::Color, "classify hex color");
    Check(ClipClassify::Text(L"rgb(1, 2, 3)") == ClipKind::Color, "classify rgb color");
    Check(ClipClassify::Text(L"int main() {\n    return 0;\n}") == ClipKind::Code, "classify C code");
    Check(ClipClassify::Text(L"def f(x):\n    return x * 2") == ClipKind::Code, "classify Python code");
    Check(ClipClassify::Text(L"Meet at 5 (near the station); bring snacks.") == ClipKind::Text, "prose is text");
    Check(ClipClassify::Text(L"") == ClipKind::Text, "empty is text");
    Check(std::wstring(ClipClassify::Label(ClipKind::Code)) == L"Code", "clip label");
}

void TestTaskbarButtons() {
    using namespace TaskbarButtons;
    const std::vector<Element> win11 = {
        {L"StartButton", L"ToggleButton", L"Start", {900, 1032, 948, 1080}},
        {L"", L"SystemTray.OmniButton", L"Network Volume Battery", {1700, 1032, 1790, 1080}},
        {L"", L"SystemTray.OmniButton", L"Clock 1:41 PM", {1792, 1032, 1910, 1080}},
        {L"", L"Taskbar.TaskListButtonAutomationPeer", L"Edge", {960, 1032, 1008, 1080}},
        {L"", L"SystemTray.OmniButton", L"hidden", {0, 0, 0, 0}},
    };
    const Found f = Classify(win11);
    Check(Hit(f, {920, 1050}) == kStart, "Start button found");
    Check(Hit(f, {1750, 1050}) == kQuick, "quick settings button found");
    Check(Hit(f, {1850, 1050}) == kNotify, "clock button found");
    Check(Hit(f, {980, 1050}) == kNone, "app buttons are left alone");
    Check(Hit(f, {5, 5}) == kNone, "empty rects never match");

    const Found named = Classify({{L"ControlCenterButton", L"", L"", {10, 10, 20, 20}},
                                  {L"NotificationCenterButton", L"", L"", {30, 10, 40, 20}}});
    Check(Hit(named, {15, 15}) == kQuick && Hit(named, {35, 15}) == kNotify, "named buttons found");
    Check(Hit(Classify({}), {1, 1}) == kNone, "nothing found, nothing taken");

    // Windows 11 26xxx: network, volume and battery are separate buttons; the clock is the OmniButton
    const Found split = Classify({{L"StartButton", L"ToggleButton", L"", {358, 1013, 414, 1074}},
                                  {L"SystemTrayIcon", L"SystemTray.NormalButton", L"", {1216, 1013, 1251, 1074}},
                                  {L"SystemTrayIcon", L"SystemTray.AccentButton", L"", {1324, 1013, 1354, 1074}},
                                  {L"SystemTrayIcon", L"SystemTray.OmniButtonCenter", L"", {1364, 1013, 1394, 1074}},
                                  {L"SystemTrayIcon", L"SystemTray.AccentButton", L"", {1404, 1013, 1472, 1074}},
                                  {L"SystemTrayIcon", L"SystemTray.OmniButton", L"", {1492, 1013, 1579, 1074}},
                                  {L"SystemTrayIcon", L"SystemTray.ShowDesktopButton", L"", {1591, 1013, 1606, 1074}}});
    Check(Hit(split, {1340, 1040}) == kQuick && Hit(split, {1380, 1040}) == kQuick && Hit(split, {1450, 1040}) == kQuick,
          "network, volume and battery open quick settings");
    Check(Hit(split, {1530, 1040}) == kNotify, "clock opens notifications");
    Check(Hit(split, {1230, 1040}) == kNone && Hit(split, {1600, 1040}) == kNone, "hidden icons and show desktop untouched");
}

void TestHsl() {
    Check(LauncherSearch::FormatHsl(0x3B82F6) == L"hsl(217, 91%, 60%)", "blue to hsl");
    Check(LauncherSearch::FormatHsl(0xFFFFFF) == L"hsl(0, 0%, 100%)" && LauncherSearch::FormatHsl(0) == L"hsl(0, 0%, 0%)",
          "white and black to hsl");
    Check(LauncherSearch::FormatHsl(0xFF0000) == L"hsl(0, 100%, 50%)" && LauncherSearch::FormatHsl(0x00FF00) == L"hsl(120, 100%, 50%)",
          "primaries to hsl");
    Check(LauncherSearch::ParseColour(L"hsl(217, 91%, 60%)") >= 0, "hsl parses back");
}

void TestMediaSourceMatch() {
    using M = AudioMixer;
    Check(M::SourceMatches(L"Spotify.exe", L"C:\\Users\\x\\AppData\\Roaming\\Spotify\\Spotify.exe"), "desktop exe id");
    Check(M::SourceMatches(L"Chrome", L"C:\\Program Files\\Google\\Chrome\\Application\\chrome.exe"), "bare name, any case");
    Check(M::SourceMatches(L"MSEdge", L"C:\\Program Files (x86)\\Microsoft\\Edge\\Application\\msedge.exe"), "edge");
    Check(M::SourceMatches(L"SpotifyAB.SpotifyMusic_zpdnekdrzrea0!Spotify",
                           L"C:\\Program Files\\WindowsApps\\SpotifyAB.SpotifyMusic_1.2.3.0_x64__zpdnekdrzrea0\\Spotify.exe"),
          "packaged app by its entry name");
    Check(M::SourceMatches(L"Microsoft.ZuneMusic_8wekyb3d8bbwe!Microsoft.ZuneMusic",
                           L"C:\\Program Files\\WindowsApps\\Microsoft.ZuneMusic_11.2.0.0_x64__8wekyb3d8bbwe\\Microsoft.Media.Player.exe"),
          "packaged app by its install folder");
    Check(!M::SourceMatches(L"Chrome", L"C:\\Program Files\\Mozilla Firefox\\firefox.exe"), "other app does not match");
    Check(!M::SourceMatches(L"Microsoft.ZuneMusic_8wekyb3d8bbwe!App",
                            L"C:\\Program Files\\WindowsApps\\Microsoft.ZuneVideo_1.0_x64__8wekyb3d8bbwe\\Video.UI.exe"),
          "a similar package does not match");
    Check(!M::SourceMatches(L"", L"C:\\a.exe") && !M::SourceMatches(L"a", L""), "empty never matches");
}

void TestActivityActionsSafety() {
    using ActivityActions::IsSafeDocumentPath;
    Check(IsSafeDocumentPath(L"C:\\Users\\user\\Documents\\report.pdf"), "allow standard pdf path");
    Check(IsSafeDocumentPath(L"D:\\Screenshots\\capture.PNG"), "allow uppercase image extension");
    Check(IsSafeDocumentPath(L"notes.md"), "allow relative markdown file");

    Check(!IsSafeDocumentPath(L"C:\\Tools\\payload.exe"), "reject exe");
    Check(!IsSafeDocumentPath(L"C:\\Tools\\script.ps1"), "reject powershell script");
    Check(!IsSafeDocumentPath(L"C:\\Tools\\console.msc"), "reject mmc snap-in");
    Check(!IsSafeDocumentPath(L"C:\\Tools\\help.chm"), "reject compiled html help");
    Check(!IsSafeDocumentPath(L"C:\\Tools\\shortcut.lnk"), "reject shortcut");
    Check(!IsSafeDocumentPath(L"C:\\Users\\user\\report.pdf."), "reject trailing dot spoofing");
    Check(!IsSafeDocumentPath(L"C:\\Users\\user\\report.pdf "), "reject trailing space spoofing");
    Check(!IsSafeDocumentPath(L"C:\\Users\\user\\report.pdf::$DATA"), "reject NTFS alternate data stream");
    Check(!IsSafeDocumentPath(L"C:\\Users\\user\\evil.exe:note.txt"), "reject named ADS extension spoofing");
    Check(!IsSafeDocumentPath(L"\\\\?\\C:\\Users\\user\\report.pdf"), "reject verbatim device prefix");
    Check(!IsSafeDocumentPath(L"\\\\.\\pipe\\GlassIsland"), "reject device pipe path");
    Check(!IsSafeDocumentPath(L"C:\\Users\\user\\\"report\".pdf"), "reject embedded quotes");
}

void TestLyricsParser() {
    const auto lines = Lyrics::ParseLrc(
        L"[ti:Song]\r\n"
        L"[ar:Artist]\r\n"
        L"[00:24.50] Second line  \r\n"
        L"[00:10.00][00:35.25]   Chorus line \n"
        L"[invalid] ignored\n");
    Check(lines.size() == 3, "parse multi-tag LRC and ignore metadata");
    if (lines.size() == 3) {
        Check(lines[0].t == 10.0 && lines[0].text == L"Chorus line", "first sorted lyric line");
        Check(lines[1].t == 24.5 && lines[1].text == L"Second line", "second sorted lyric line");
        Check(lines[2].t == 35.25 && lines[2].text == L"Chorus line", "repeated timestamp expanded and sorted");
    }
}

void TestL10nCatalog() {
    L10n::LoadCatalogFromUtf8(
        "# comment\n"
        "#rtl=1\n"
        "Clear = \xD8\xB5\xD8\xA7\xD9\x81\xD9\x8A\n"
        "Line\\nbreak = A\\nB\n"
        "A \\= B = X \\= Y\n"
        "Same = Same\n",
        L"ar-EG");
    Check(L10n::Active() && L10n::Rtl() && L10n::Code() == L"ar-EG", "Arabic catalog enables RTL");
    Check(std::wstring(L10n::Tr(L"Clear")) == L"\u0635\u0627\u0641\u064A", "translate UTF-8 Arabic entry");
    Check(std::wstring(L10n::Tr(L"Line\nbreak")) == L"A\nB", "unescape newline in key and value");
    Check(std::wstring(L10n::Tr(L"A = B")) == L"X = Y", "unescape literal equals");
    Check(std::wstring(L10n::Tr(L"Untranslated")) == L"Untranslated", "fallback to English when missing");

#ifdef GLASSISLAND_SOURCE_DIR
    std::ifstream arFile(std::string(GLASSISLAND_SOURCE_DIR) + "/lang/ar-EG.lang", std::ios::binary);
    std::stringstream buf;
    buf << arFile.rdbuf();
    L10n::LoadCatalogFromUtf8(buf.str(), L"ar-EG");
    Check(L10n::Active() && L10n::Rtl(), "load shipped ar-EG.lang");
    Check(std::wstring(L10n::Tr(L"Thunderstorm")) != L"Thunderstorm", "shipped ar-EG translates weather");
    Check(L10n::Fmt(L"App volume  %d%%", 75) != L"App volume  75%", "shipped ar-EG formats app volume");
#endif

    L10n::LoadCatalogFromUtf8("", L"en-US");
    Check(!L10n::Active() && !L10n::Rtl(), "reset L10n back to English");
}

void TestClipboardHistoryModel() {
    ClipboardHistory hist;
    hist.AddPinned(L"pin-1");
    hist.AddPinned(L"pin-2");
    Check(hist.PinnedTexts().size() == 2, "add pinned snippets");

    for (int i = 0; i < 12; ++i) hist.RecordText(L"item-" + std::to_wstring(i));
    // 2 pins + kMax (10) unpinned = 12 total; oldest unpinned (item-0, item-1) evicted
    Check(hist.Entries().size() == 2 + ClipboardHistory::kMax, "cap unpinned history at kMax while keeping pins");
    Check(hist.Entries()[0].pinned && hist.Entries()[1].pinned, "pins stay at front");
    Check(hist.Entries()[2].text == L"item-11", "newest unpinned sits right after pins");

    // Re-copying an existing unpinned entry deduplicates and moves it right after pins
    hist.RecordText(L"item-5");
    Check(hist.Entries().size() == 2 + ClipboardHistory::kMax && hist.Entries()[2].text == L"item-5",
          "re-copied entry moves to front without duplicating");

    // Re-copying an already-pinned text does not duplicate or unpin it
    hist.RecordText(L"pin-1");
    Check(hist.Entries()[0].text == L"pin-1" && hist.Entries()[0].pinned && hist.Entries()[2].text == L"item-5",
          "re-copied pinned text stays in pin slot");

    hist.Clear();
    Check(hist.Entries().size() == 2 && hist.PinnedTexts().size() == 2, "clear removes unpinned only");
    hist.TogglePin(0);
    Check(hist.PinnedTexts().size() == 1 && !hist.Entries()[1].pinned, "toggle pin unpins entry");
}

void TestFocusAllowList() {
    Check(Focus::Allows(L"Teams; Slack ; Calendar", L"Microsoft Teams", L"MSTeams_8wekyb3d8bbwe!MSTeams"),
          "focus allow-list matches app display name");
    Check(Focus::Allows(L"Teams; zune", L"Media Player", L"Microsoft.ZuneMusic_8wekyb3d8bbwe!App"),
          "focus allow-list matches AUMID case-insensitively");
    Check(!Focus::Allows(L"Teams; ; Slack", L"Discord", L"com.squirrel.Discord.Discord"),
          "focus allow-list blocks unlisted apps and ignores empty tokens");
    Check(!Focus::Allows(L"", L"Teams", L"MSTeams"), "empty focus allow-list allows nothing");
}
}

int main() {
    TestMenuHook();
    TestConvert();
    TestSettingsValues();
    TestSettingsIni();
    TestSecret();
    TestLauncherSearch();
    TestLauncherCalculator();
    TestLiveJson();
    TestBackgroundTasks();
    TestAnimation();
    TestFrecencyAndContext();
    TestClipClassification();
    TestTaskbarButtons();
    TestMediaSourceMatch();
    TestHsl();
    TestActivityActionsSafety();
    TestLyricsParser();
    TestL10nCatalog();
    TestClipboardHistoryModel();
    TestFocusAllowList();
    if (failures) return 1;
    std::cout << "All GlassIsland unit tests passed.\n";
    return 0;
}
