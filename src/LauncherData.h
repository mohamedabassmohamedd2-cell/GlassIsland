#pragma once
#include <windows.h>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Everything slow the launcher needs, done on one background (STA) thread:
// listing installed apps (shell:AppsFolder), recent files, Windows Search file
// queries and icon extraction. Results are posted to the launcher window.
struct AppEntry {
    std::wstring name, id, lower;  // id = parsing name inside shell:AppsFolder
};
struct FileEntry {
    std::wstring name, path, folder;
    bool isDir = false;
    FILETIME time{};
};
struct IconPixels {
    std::wstring key;  // "app:<id>" or a file system path
    UINT w = 0, h = 0;
    std::vector<BYTE> bgra;  // premultiplied, top-down
};
bool BitmapToPixels(HBITMAP hbm, IconPixels& out);

// A desktop shortcut listed as an app: its id is the .lnk itself, not a Start-menu id.
inline bool IsShortcutApp(const std::wstring& id) { return id.size() > 4 && !_wcsicmp(id.c_str() + id.size() - 4, L".lnk"); }
inline std::wstring AppTarget(const std::wstring& id) { return IsShortcutApp(id) ? id : L"shell:AppsFolder\\" + id; }

class LauncherData {
public:
    enum : WPARAM { kApps = 1, kIcons, kFiles, kRecent };
    ~LauncherData() { Stop(); }
    bool Start(HWND notify, UINT msg);
    void Stop();

    void RequestApps();
    void RequestRecent();
    void RequestIcons(std::vector<std::wstring> keys, UINT px);
    void RequestFiles(const std::wstring& query, UINT gen);  // replaces an older pending query

    // UI thread, after the notification
    std::vector<AppEntry> TakeApps();
    std::vector<FileEntry> TakeRecent();
    std::vector<IconPixels> TakeIcons();
    std::vector<FileEntry> TakeFiles(UINT& gen);

    static std::wstring UserPicturePath();  // account picture, if the user set one

private:
    struct Task {
        WPARAM kind;
        std::vector<std::wstring> keys;
        std::wstring query;
        UINT gen = 0, px = 0;
    };
    void ThreadMain();
    void DoApps();
    void DoRecent();
    void DoIcons(const Task& t);
    void DoFiles(const Task& t);
    void Post(WPARAM kind);

    std::thread m_thread;
    std::mutex m_lock;
    std::condition_variable m_cv;
    std::deque<Task> m_tasks;
    bool m_quit = false;
    std::atomic<UINT> m_fileGen{0};
    HWND m_notify = nullptr;
    UINT m_msg = 0;

    std::vector<AppEntry> m_apps;
    std::vector<FileEntry> m_recent, m_files;
    UINT m_filesGen = 0;
    std::vector<IconPixels> m_icons;
    bool m_haveApps = false, m_haveRecent = false, m_haveFiles = false;
};
