#include "HotCorners.h"
#include <atomic>

namespace {
HWND g_target = nullptr;
UINT g_msg = 0, g_edgeMsg = 0;
int g_corner = -1;
bool g_atBottom = false;
HHOOK g_hook = nullptr;

LRESULT CALLBACK MouseProc(int code, WPARAM wp, LPARAM lp) {
    if (code == HC_ACTION && wp == WM_MOUSEMOVE) {
        const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
        const int c = HotCorners::CornerAt(m->pt);
        if (g_edgeMsg) {
            const HMONITOR mon = MonitorFromPoint(m->pt, MONITOR_DEFAULTTONEAREST);
            MONITORINFO mi{sizeof(mi)};
            const bool bottom = GetMonitorInfoW(mon, &mi) && m->pt.y >= mi.rcMonitor.bottom - 2;
            if (bottom && !g_atBottom) PostMessageW(g_target, g_edgeMsg, reinterpret_cast<WPARAM>(mon), 0);
            g_atBottom = bottom;
        }
        if (c != g_corner) {
            g_corner = c;
            // not while dragging (window moves, selections)
            if (c >= 0 && g_msg && !(GetAsyncKeyState(VK_LBUTTON) & 0x8000) && !(GetAsyncKeyState(VK_RBUTTON) & 0x8000))
                PostMessageW(g_target, g_msg, static_cast<WPARAM>(c), 0);
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
}  // namespace

int HotCorners::CornerAt(POINT pt) {
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(MonitorFromPoint(pt, MONITOR_DEFAULTTONEAREST), &mi)) return -1;
    const RECT& r = mi.rcMonitor;
    constexpr int kSlop = 2;
    const bool left = pt.x <= r.left + kSlop - 1, right = pt.x >= r.right - kSlop;
    const bool top = pt.y <= r.top + kSlop - 1, bottom = pt.y >= r.bottom - kSlop;
    if (top && left) return 0;
    if (top && right) return 1;
    if (bottom && left) return 2;
    if (bottom && right) return 3;
    return -1;
}

void HotCorners::Start(HWND target, UINT msg, UINT edgeMsg) {
    if (Running()) return;
    g_target = target;
    g_msg = msg;
    g_edgeMsg = edgeMsg;
    m_edgeMsg = edgeMsg;
    g_atBottom = false;
    g_corner = -1;
    std::atomic<DWORD> id{0};
    m_thread = std::thread([&id] {
        MSG m;
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);  // create the queue before announcing the id
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);  // a slow LL hook lags the mouse system-wide
        g_hook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, GetModuleHandleW(nullptr), 0);
        id = GetCurrentThreadId();
        while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
        if (g_hook) UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    });
    while (!id) Sleep(1);
    m_threadId = id;
}

void HotCorners::Stop() {
    if (!Running()) return;
    PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    m_thread.join();
    m_threadId = 0;
}
