#pragma once
#include <windows.h>
#include <thread>

// Takes the Start key over: a lone tap of Win (pressed and released with no other key)
// or Ctrl+Esc posts `msg` to `notify` instead of opening Start. Every Win+<key>
// shortcut still reaches Windows untouched.
//
// How: a low-level keyboard hook on its own thread (so a busy UI thread can never make
// Windows drop the hook). On a lone Win release the real key-up is swallowed and
// replaced by an injected "unassigned key, Win up" pair: Windows then sees a Win+key
// chord, which never opens Start.
class WinKeyHook {
public:
    enum : WPARAM { kWinTap = 1, kCtrlEsc = 2, kWinA = 3, kWinN = 4 };
    ~WinKeyHook() { Stop(); }
    bool Start(HWND notify, UINT msg);
    void Stop();
    bool IsRunning() const { return m_thread.joinable(); }
    static void SetOptions(bool winTap, bool winA, bool winN);
    static DWORD LastKeyTick();  // GetTickCount() of the last real key press (0: none yet)  // what to take over (Ctrl+Esc follows winTap)

private:
    void ThreadMain();
    std::thread m_thread;
    DWORD m_threadId = 0;
    HANDLE m_ready = nullptr;
};
