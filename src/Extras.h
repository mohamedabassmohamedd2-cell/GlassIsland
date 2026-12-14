#pragma once
#include <windows.h>
#include <memory>
#include <string>
#include <thread>
#include <vector>

// v1.0 Phase 4 helpers. Each watcher runs on its own thread and posts a heap object to the UI.
constexpr UINT WM_APP_DESKTOP = WM_APP + 52;  // lParam DesktopState*
constexpr UINT WM_APP_WEATHER = WM_APP + 53;  // lParam WeatherInfo* (nullptr: unavailable)

// Virtual desktops, from Explorer's own registry state (watched with RegNotifyChangeKeyValue).
struct DesktopState {
    int index = 0, count = 1;
    std::wstring name;  // user-given name, else "Desktop N"
};
class DesktopWatch {
public:
    ~DesktopWatch() { Stop(); }
    void Start(HWND target);
    void Stop();
    static void Switch(int delta);  // Ctrl+Win+Left/Right, the way Windows does it
private:
    void Run();
    HWND m_target = nullptr;
    HANDLE m_stop = nullptr;
    std::thread m_thread;
};
// Is the window on the desktop being shown (documented IVirtualDesktopManager)?
bool OnCurrentDesktop(HWND hwnd);

// Weather from Open-Meteo for Windows' location (rounded to ~1 km), every 30 minutes.
struct WeatherInfo {
    struct Hour { std::wstring label, icon; int temp = 0; };
    struct Day { std::wstring label, icon; int hi = 0, lo = 0; };
    int temp = 0, code = 0;
    bool day = true, fahrenheit = false;
    std::wstring icon, text, place;
    std::vector<Hour> hours;  // next 6
    std::vector<Day> days;    // 5
};
class WeatherWatch {
public:
    struct State;
    ~WeatherWatch() { Stop(); }
    void Start(HWND target, int units);  // units: 0 auto, 1 C, 2 F
    void Stop();
    void Refresh();
private:
    static void Run(HWND target, std::shared_ptr<State> state, bool fahrenheit);
    std::shared_ptr<State> m_state;
    std::thread m_thread;
};
std::wstring WeatherIcon(int code, bool day);  // colour emoji
const wchar_t* WeatherText(int code);

// Windows' Do Not Disturb (Quiet Hours profile, WNF state shared with the shell).
namespace Focus {
bool Available();
bool IsOn();            // any profile other than "off"
bool Set(bool on);      // true if Windows took it
bool Allows(const std::wstring& allowList, const std::wstring& app, const std::wstring& aumid);
}
