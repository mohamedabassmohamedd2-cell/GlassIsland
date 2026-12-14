#pragma once
#include <windows.h>
#include <atomic>
#include <cstdint>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Pulse: the system monitor behind the top-bar sparklines, the Activity panel and
// the dock's hover stats. Everything is read on a worker thread, and only while
// something on screen wants it:
//   Bar   - CPU, GPU and RAM every 2 s (PDH, the same counters Task Manager uses)
//   Panel - all of the above every second, plus per-core CPU, VRAM, network, disk
//   Apps  - per-app CPU / memory / GPU (process scan), for the panel list or a dock hover
// With no demand the thread sleeps on an event and costs nothing.
class SysMonitor {
public:
    enum Demand : unsigned { kBar = 1, kPanel = 2, kApps = 4 };
    static constexpr int kHistory = 60;

    struct App {
        std::wstring name, path;  // display name, full image path (groups processes)
        std::vector<DWORD> pids;
        float cpu = 0, gpu = 0;   // 0..1 of the whole machine / busiest GPU engine
        uint64_t mem = 0;         // private working set, bytes
    };
    struct Sample {
        float cpu = 0, gpu = 0, ram = 0;  // 0..1
        std::vector<float> cores;
        float gpu3d = 0, gpuVideo = 0, gpuCopy = 0;
        uint64_t vramUsed = 0, vramTotal = 0;
        uint64_t ramUsed = 0, ramTotal = 0, commit = 0, commitLimit = 0, cached = 0;
        double netDown = 0, netUp = 0, diskRead = 0, diskWrite = 0;  // bytes/s
        std::vector<App> apps;            // sorted by CPU, only with kApps
        // history, oldest first, kHistory long
        std::vector<float> hCpu, hGpu, hRam, hNetDown, hNetUp, hDisk;
        ULONGLONG uptimeMs = 0;
        std::wstring gpuName;
        bool hasGpu = false;
    };

    ~SysMonitor();
    void Start(HWND notify, UINT msg);  // posts msg after each sample
    void Stop();
    void SetDemand(unsigned bits);
    unsigned Demand() const { return m_demand; }
    Sample Get();                       // latest sample (copy)
    void FreeMemory();                  // trims every process's working set; result via LastFreed()
    int64_t LastFreed() const { return m_freed; }  // bytes made available by the last FreeMemory, -1 running

private:
    void ThreadMain();
    void Collect(Sample& s, bool gpu, bool full, bool apps);
    void CollectApps(Sample& s, double elapsed100ns, const std::map<DWORD, float>& gpuByPid);
    void DoFree();

    HWND m_notify = nullptr;
    UINT m_msg = 0;
    std::thread m_thread;
    HANDLE m_wake = nullptr;
    std::atomic<bool> m_quit{false}, m_freeReq{false};
    std::atomic<unsigned> m_demand{0};
    std::atomic<int64_t> m_freed{0};
    std::mutex m_lock;
    Sample m_latest;

    // worker-only state
    struct ProcInfo {
        ULONGLONG cpu = 0, created = 0;
        std::wstring path, name;
    };
    std::map<DWORD, ProcInfo> m_procs;
    ULONGLONG m_lastWall = 0, m_lastIdle = 0, m_lastTotal = 0;
    ULONG64 m_netIn = 0, m_netOut = 0;
    ULONGLONG m_netWall = 0;
    std::vector<float> m_hCpu, m_hGpu, m_hRam, m_hNetDown, m_hNetUp, m_hDisk;
    float m_lastGpu = 0, m_last3d = 0, m_lastVideo = 0, m_lastCopy = 0;
    uint64_t m_lastVram = 0;
    std::map<DWORD, float> m_lastGpuByPid;
};
