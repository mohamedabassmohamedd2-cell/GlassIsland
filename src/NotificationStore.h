#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>
#include "LauncherData.h"

struct Toast {
    int64_t id = 0;
    uint64_t arrival = 0;  // FILETIME
    std::wstring aumid, app, title, body;
};

// Reads the toasts Windows keeps for its own notification center (the per-user
// wpndatabase.db, opened read-only through the system's winsqlite3.dll), so no package
// identity is needed. A worker thread sleeps on folder change notifications and re-reads
// when Windows writes; it also renders app icons. Posts `msg` when something changed.
class NotificationStore {
public:
    ~NotificationStore();
    void Start(HWND notify, UINT msg);
    void Stop();
    bool IsRunning() const { return m_thread.joinable(); }
    std::vector<Toast> Toasts();           // newest first
    std::vector<IconPixels> TakeIcons();   // key = app id
    bool Available() const { return m_available; }

private:
    void ThreadMain();
    bool Read(std::vector<Toast>& out);

    std::thread m_thread;
    HANDLE m_quit = nullptr;
    HWND m_notify = nullptr;
    UINT m_msg = 0;
    std::mutex m_lock;
    std::vector<Toast> m_toasts;
    std::vector<IconPixels> m_icons;
    std::set<std::wstring> m_iconDone;  // worker only
    std::atomic<bool> m_available{true};
};
