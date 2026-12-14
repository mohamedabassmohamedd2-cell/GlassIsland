#pragma once
#include <windows.h>
#include <shellapi.h>
#include <functional>

// ABM_SETPOS is synchronous with Explorer, which first moves every maximized
// window out of the way: 0.4-1.7 s on a busy desktop. Our bars draw at their
// final place immediately and the reservation is applied on a worker thread
// (in order; a newer request for the same window replaces a queued one).
namespace AppBarAsync {
void SetPos(const APPBARDATA& abd);
// any other shell call that must stay in order with the reservations (taskbar auto-hide)
void Post(std::function<void()> fn);
void Shutdown();
// While Explorer reserves space it moves every maximized window, and DWM-bound calls in
// our process (first frames, DwmFlush) stall until it is done (~0.4-2 s). Hold() queues
// the work during startup; Release() lets it run once our windows are on screen and idle.
void Hold();
void Release();  // waits for pending calls (before ABM_REMOVE at exit)

}  // namespace AppBarAsync
