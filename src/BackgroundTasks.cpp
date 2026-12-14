#include "BackgroundTasks.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <string>
#include <system_error>
#include <thread>

namespace {
std::mutex g_lock;
std::condition_variable g_idle;
size_t g_running = 0;
std::atomic<bool> g_stopping{false};

void Finished() {
    std::lock_guard g(g_lock);
    if (--g_running == 0) g_idle.notify_all();
}
}  // namespace

namespace BackgroundTasks {
bool Start(const wchar_t* name, std::function<void()> fn) {
    {
        std::lock_guard g(g_lock);
        if (g_stopping) return false;
        ++g_running;
    }
    try {
        std::thread([label = std::wstring(name ? name : L""), fn = std::move(fn)]() mutable {
            if (!label.empty()) SetThreadDescription(GetCurrentThread(), (L"GlassIsland " + label).c_str());
            try {
                fn();
            } catch (...) {
                // a worker must never take the shell down; it simply reports nothing
            }
            fn = nullptr;  // release captures before the count drops
            Finished();
        }).detach();
    } catch (const std::system_error&) {
        Finished();
        return false;
    }
    return true;
}

bool Post(HWND target, UINT msg, WPARAM wp, LPARAM lp) {
    if (g_stopping || !target || !IsWindow(target)) return false;
    return PostMessageW(target, msg, wp, lp) != FALSE;
}

bool ShuttingDown() { return g_stopping; }

size_t Running() {
    std::lock_guard g(g_lock);
    return g_running;
}

bool Shutdown(DWORD timeoutMs) {
    std::unique_lock g(g_lock);
    g_stopping = true;
    return g_idle.wait_for(g, std::chrono::milliseconds(timeoutMs), [] { return g_running == 0; });
}

void ResetForTests() {
    std::lock_guard g(g_lock);
    g_stopping = false;
}
}  // namespace BackgroundTasks
