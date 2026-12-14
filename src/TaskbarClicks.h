#pragma once
#include <windows.h>
#include <string>
#include <thread>
#include <vector>

// Windows' own taskbar, GlassIsland's panels: a left click on the taskbar's Start button opens
// the launcher, on the Wi-Fi / volume / battery button the control center, and on the clock the
// notification center, instead of Windows' menus. Right clicks (the Win+X menu, taskbar
// settings) and every other part of the taskbar still go to Windows.
//
// The buttons are found with UI Automation on a worker (never in the hook) and cached; the
// low-level mouse hook runs on its own thread and only compares the click with those rects.
// The rects are looked up again when the mouse comes onto the taskbar and they are a few
// seconds old, so moved, resized or restarted taskbars are followed.
namespace TaskbarButtons {
enum Target : int { kNone = 0, kStart = 1, kQuick = 2, kNotify = 3 };

struct Element {
    std::wstring automationId, className, name;
    RECT rect{};
};
struct Found {
    RECT start{}, quick{}, notify{};
};

// Picks the Start, quick settings and clock buttons out of the taskbar's UI elements.
Found Classify(const std::vector<Element>& elements);
// Which button (if any) a screen point is on.
Target Hit(const Found& found, POINT pt);
}  // namespace TaskbarButtons

class TaskbarClicks {
public:
    ~TaskbarClicks() { Stop(); }
    // msg is posted to notify with wParam = TaskbarButtons::Target.
    bool Start(HWND notify, UINT msg);
    void Stop();
    bool Running() const { return m_thread.joinable(); }
    void Invalidate();  // look the buttons up again (Explorer restarted, display or DPI changed)

private:
    std::thread m_thread;
    DWORD m_threadId = 0;
};
