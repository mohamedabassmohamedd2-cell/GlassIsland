#pragma once
#include <windows.h>

// One screen-locked clock for every animation. A small thread waits on the compositor's clock
// while something is animating and signals the UI thread once per frame; springs are stepped to
// the time the frame will be on screen, not to whenever the UI thread happened to wake.
namespace FrameClock {
void Start();
void Stop();
void Arm(bool on);      // tick only while something animates
HANDLE TickEvent();     // auto-reset: one signal per compositor frame while armed
void Advance();         // a frame begins: fix the time it will be shown
void Done();            // the frame is drawn: Time() reads "now" again
LARGE_INTEGER Time();   // QPC time springs step to
double PeriodMs();      // one refresh of the screen
}  // namespace FrameClock
