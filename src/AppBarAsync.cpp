#include "AppBarAsync.h"
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>

namespace {
struct Job {
    APPBARDATA abd{};  // ABM_SETPOS when fn is empty
    std::function<void()> fn;
};

struct Worker {
    std::mutex m;
    std::condition_variable cv;
    std::deque<Job> queue;
    std::thread thread;
    bool stop = false, held = false;

    void Run() {
        std::unique_lock<std::mutex> lock(m);
        for (;;) {
            cv.wait(lock, [this] { return stop || (!held && !queue.empty()); });
            if (queue.empty()) return;  // stop requested and drained
            Job job = std::move(queue.front());
            queue.pop_front();
            lock.unlock();
            if (job.fn) job.fn();
            else SHAppBarMessage(ABM_SETPOS, &job.abd);
            lock.lock();
        }
    }
    void Push(Job job) {  // caller holds the lock
        queue.push_back(std::move(job));
        if (!thread.joinable()) thread = std::thread([this] { Run(); });
        cv.notify_all();
    }
    ~Worker() { Join(); }
    void Join() {
        {
            std::lock_guard<std::mutex> lock(m);
            stop = true;
            held = false;
        }
        cv.notify_all();
        if (thread.joinable()) thread.join();
    }
};
Worker g_worker;
}  // namespace

namespace AppBarAsync {
void SetPos(const APPBARDATA& abd) {
    std::lock_guard<std::mutex> lock(g_worker.m);
    if (g_worker.stop) return;
    for (Job& q : g_worker.queue)
        if (!q.fn && q.abd.hWnd == abd.hWnd) {
            q.abd = abd;  // a newer position for the same bar replaces the queued one
            return;
        }
    g_worker.Push({abd, {}});
}

void Post(std::function<void()> fn) {
    std::lock_guard<std::mutex> lock(g_worker.m);
    if (g_worker.stop) {
        fn();  // shutting down: run it here, in order
        return;
    }
    g_worker.Push({{}, std::move(fn)});
}

void Shutdown() { g_worker.Join(); }

void Hold() {
    std::lock_guard<std::mutex> lock(g_worker.m);
    g_worker.held = true;
}

void Release() {
    {
        std::lock_guard<std::mutex> lock(g_worker.m);
        g_worker.held = false;
    }
    g_worker.cv.notify_all();
}

}  // namespace AppBarAsync
