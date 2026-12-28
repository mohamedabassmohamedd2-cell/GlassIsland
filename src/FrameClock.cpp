#include "FrameClock.h"

#include <dwmapi.h>

#include <atomic>
#include <thread>

namespace {
HANDLE g_tick = nullptr, g_armed = nullptr, g_stop = nullptr;
std::thread g_thread;
LONGLONG g_frame = 0;  // UI thread only

using WaitClockFn = DWORD(WINAPI*)(UINT, const HANDLE*, DWORD);

void Run() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    // Windows 11 only: looked up so the exe still loads (and falls back to DwmFlush) without it
    const auto wait = reinterpret_cast<WaitClockFn>(
        GetProcAddress(GetModuleHandleW(L"dcomp.dll"), "DCompositionWaitForCompositorClock"));
    const HANDLE idle[] = {g_stop, g_armed};
    while (WaitForMultipleObjects(2, idle, FALSE, INFINITE) != WAIT_OBJECT_0) {
        const ULONGLONG before = GetTickCount64();
        bool ok = false;
        if (wait) {
            const DWORD r = wait(1, &g_stop, 100);
            if (r == WAIT_OBJECT_0) return;
            ok = r == WAIT_OBJECT_0 + 1;  // the compositor ticked
        }
        if (!ok && FAILED(DwmFlush())) Sleep(7);
        // no compositor (remote session, display off): never spin
        else if (!ok && GetTickCount64() == before) Sleep(1);
        SetEvent(g_tick);
    }
}
}  // namespace

namespace FrameClock {
void Start() {
    if (g_thread.joinable()) return;
    g_tick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    g_armed = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    g_thread = std::thread(Run);
}

void Stop() {
    if (!g_thread.joinable()) return;
    SetEvent(g_stop);
    g_thread.join();
    CloseHandle(g_tick);
    CloseHandle(g_armed);
    CloseHandle(g_stop);
    g_tick = g_armed = g_stop = nullptr;
}

void Arm(bool on) {
    if (on) SetEvent(g_armed);
    else ResetEvent(g_armed);
}

HANDLE TickEvent() { return g_tick; }

void Advance() {
    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    g_frame = now.QuadPart;
    DWM_TIMING_INFO t{};
    t.cbSize = sizeof(t);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &t)) && t.qpcRefreshPeriod) {
        const LONGLONG period = static_cast<LONGLONG>(t.qpcRefreshPeriod), vblank = static_cast<LONGLONG>(t.qpcVBlank);
        // the first vblank after now: consecutive frames are then whole refreshes apart
        LONGLONG n = (now.QuadPart - vblank) / period + 1;
        g_frame = vblank + n * period;
    }
}

void Done() { g_frame = 0; }

LARGE_INTEGER Time() {
    LARGE_INTEGER t;
    if (g_frame) t.QuadPart = g_frame;
    else QueryPerformanceCounter(&t);
    return t;
}

double PeriodMs() {
    DWM_TIMING_INFO t{};
    t.cbSize = sizeof(t);
    LARGE_INTEGER f;
    QueryPerformanceFrequency(&f);
    if (SUCCEEDED(DwmGetCompositionTimingInfo(nullptr, &t)) && t.qpcRefreshPeriod)
        return static_cast<double>(t.qpcRefreshPeriod) * 1000.0 / static_cast<double>(f.QuadPart);
    return 1000.0 / 60.0;
}
}  // namespace FrameClock
