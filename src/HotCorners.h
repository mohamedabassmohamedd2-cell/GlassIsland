#pragma once
#include <windows.h>
#include <thread>

// Watches the mouse for the four screen corners on a dedicated thread
// (a low-level mouse hook does almost nothing per move: one MonitorFromPoint).
// Posts `msg` (wParam = corner 0 TL, 1 TR, 2 BL, 3 BR) when the cursor arrives in
// a corner; the app confirms after a short dwell so a fast flick across doesn't fire.
class HotCorners {
public:
    ~HotCorners() { Stop(); }
    // edgeMsg != 0: also posts edgeMsg (wParam = HMONITOR) when the cursor arrives at a
    // monitor's bottom edge (the dock follows the mouse between monitors)
    void Start(HWND target, UINT msg, UINT edgeMsg = 0);
    void Stop();
    bool Running() const { return m_thread.joinable(); }
    static int CornerAt(POINT pt);  // -1 when not in a corner
    UINT EdgeMsg() const { return m_edgeMsg; }
private:
    std::thread m_thread;
    DWORD m_threadId = 0;
    UINT m_edgeMsg = 0;
};
