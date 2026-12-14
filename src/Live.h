#pragma once
#include <windows.h>
#include <atomic>
#include <string>
#include <thread>
#include <vector>
#include "Island.h"

// Live Activities (v1.0 Phase 3). Every source (named pipe, downloads, Bluetooth, USB) runs on
// its own thread and hands the UI thread a LiveEvent* through WM_APP_LIVE (lParam, owned by the
// receiver). The UI thread only updates the island: no waiting, no I/O.
constexpr UINT WM_APP_LIVE = WM_APP + 50;
constexpr UINT WM_APP_AGENDA = WM_APP + 51;  // Agenda: new list (lParam std::vector<AgendaItem>*)

struct LiveEvent {
    enum Op { Update, Announce, Dismiss } op = Update;
    IslandActivity act;
};
void PostLive(HWND target, LiveEvent::Op op, IslandActivity act);

// Loads a PNG/JPG/ICO/BMP file into premultiplied BGRA (fits in px x px). Any thread with COM.
bool LoadIconFile(const std::wstring& path, UINT px, IslandActivity& out);

// \\.\pipe\GlassIsland: newline-separated JSON objects, one reply line each.
//   {"id":"build","title":"Building","subtitle":"step 2 of 5","progress":0.4,
//    "accentColor":"#30D158","icon":"C:\\path\\icon.png","durationMs":4000,"action":"https://..."}
//   {"id":"build","dismiss":true}
// Local clients of this user only (PIPE_REJECT_REMOTE_CLIENTS + owner-only DACL).
class LiveServer {
public:
    ~LiveServer() { Stop(); }
    void Start(HWND target);
    void Stop();
private:
    void Run();
    std::string Handle(const std::string& line);
    HWND m_target = nullptr;
    HANDLE m_stop = nullptr;
    std::thread m_thread;
};

// Downloads folder: partial files (.crdownload, .part, .tmp) show a ring in the notch; when the
// browser renames one to its final name the card turns into a "Downloaded" file card.
class DownloadWatch {
public:
    ~DownloadWatch() { Stop(); }
    void Start(HWND target);
    void Stop();
private:
    void Run();
    HWND m_target = nullptr;
    HANDLE m_stop = nullptr;
    std::thread m_thread;
};

// Paired Bluetooth devices: a card when one connects (name, icon, battery when Windows knows
// it), and a warning when a connected device's battery gets low.
class BluetoothWatch {
public:
    ~BluetoothWatch() { Stop(); }
    void Start(HWND target);
    void Stop();
private:
    void Run();
    HWND m_target = nullptr;
    HANDLE m_stop = nullptr;
    std::thread m_thread;
};

// Removable drives: card on arrival with label / size and a Safely Eject button.
namespace Drives {
void OnArrival(HWND target, DWORD unitMask);  // from WM_DEVICECHANGE (DBT_DEVICEARRIVAL, volume)
void OnRemoved(HWND target, DWORD unitMask);
void Eject(HWND target, wchar_t letter);      // runs on a worker; reports through WM_APP_LIVE
}

// Calendar: events from local .ics files ([Calendar] Ics = paths, ';'-separated, wildcards and
// %VARS% allowed; default %APPDATA%\GlassIsland\calendars\*.ics).
struct AgendaItem {
    std::wstring title, where;
    FILETIME start{}, end{};  // UTC
    bool allDay = false;
};
class Agenda {
public:
    ~Agenda() { Stop(); }
    void Start(HWND target, const std::wstring& paths);  // re-reads every 10 minutes
    void Stop();
    void Refresh();
private:
    void Run();
    HWND m_target = nullptr;
    std::wstring m_paths;
    HANDLE m_stop = nullptr, m_kick = nullptr;
    std::thread m_thread;
};
std::vector<AgendaItem> ParseIcs(const std::string& text, FILETIME fromUtc, FILETIME toUtc);
