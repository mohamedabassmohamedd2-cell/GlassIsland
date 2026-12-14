#pragma once
#include <windows.h>
#include <functional>

// Owner for short-lived "fire and forget" workers (network fetches, shell queries, file jobs).
//
// Workers started here capture only values (never `this`) and report back with Post(). At exit
// App calls Shutdown(): new work is refused, running tasks get a bounded time to finish while
// the windows they report to still exist, and anything still blocked (a slow network request)
// is abandoned to process exit exactly as before. Post() refuses once shutdown has begun or the
// target window is gone, so callers free their payload when it returns false.
namespace BackgroundTasks {
// Runs fn on a new tracked thread. Returns false, without running fn, after Shutdown() began
// or when the thread cannot be created.
bool Start(const wchar_t* name, std::function<void()> fn);

// PostMessageW that fails once shutdown has begun or when target is not a live window.
bool Post(HWND target, UINT msg, WPARAM wp, LPARAM lp);

bool ShuttingDown();
size_t Running();

// Stop accepting work and wait up to timeoutMs for running tasks. True when none are left.
bool Shutdown(DWORD timeoutMs);

// Tests only: accept work again after Shutdown().
void ResetForTests();
}  // namespace BackgroundTasks
