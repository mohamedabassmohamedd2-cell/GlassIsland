#pragma once
#include <windows.h>
#include <functional>
#include <map>
#include <string>

// Cheap system-load sampler for the island. Total load comes from GetSystemTimes
// (one call); the per-process scan that finds a CPU hog only runs while the whole
// machine is busy, so a calm PC pays a few microseconds every 3 seconds.
class CpuWatch {
public:
    struct Hog {
        DWORD pid = 0;
        std::wstring name, path;
        float share = 0;  // of the whole machine, 0..1 (Task Manager style)
    };
    void Sample();  // call every ~3 s
    float Load() const { return m_load; }
    std::function<void(const Hog&)> onHog;  // one app kept the CPU busy for ~10 s

private:
    void ScanProcesses(ULONGLONG elapsed100ns);
    ULONGLONG m_idle = 0, m_total = 0, m_wall = 0;
    float m_load = 0;
    std::map<DWORD, ULONGLONG> m_procTimes;  // pid -> kernel+user from the last scan
    DWORD m_hogPid = 0;
    int m_hogStreak = 0;
    std::map<DWORD, ULONGLONG> m_warned;     // pid -> tick of the last warning (cooldown)
};
