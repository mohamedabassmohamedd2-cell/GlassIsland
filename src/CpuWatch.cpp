#include "CpuWatch.h"
#include <tlhelp32.h>
#include <algorithm>

namespace {
ULONGLONG U(const FILETIME& f) { return (static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }
}  // namespace

void CpuWatch::Sample() {
    FILETIME idle, kernel, user;
    if (!GetSystemTimes(&idle, &kernel, &user)) return;
    const ULONGLONG i = U(idle), t = U(kernel) + U(user);  // kernel time includes idle
    FILETIME now;
    GetSystemTimeAsFileTime(&now);
    const ULONGLONG wall = U(now);
    if (m_total && t > m_total) {
        const double busy = 1.0 - static_cast<double>(i - m_idle) / static_cast<double>(t - m_total);
        m_load = static_cast<float>(std::clamp(busy, 0.0, 1.0));
        if (onHog && m_load > 0.6f)
            ScanProcesses(wall - m_wall);
        else {
            m_procTimes.clear();  // stale baselines would give a bogus first reading
            m_hogStreak = 0;
        }
    }
    m_idle = i;
    m_total = t;
    m_wall = wall;
}

void CpuWatch::ScanProcesses(ULONGLONG elapsed) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const double capacity = static_cast<double>(elapsed) * si.dwNumberOfProcessors;
    if (capacity <= 0) return;

    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;
    std::map<DWORD, ULONGLONG> times;
    Hog best;
    const DWORD self = GetCurrentProcessId();
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID <= 4 || pe.th32ProcessID == self) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        FILETIME c, e, k, u;
        if (GetProcessTimes(h, &c, &e, &k, &u)) {
            const ULONGLONG cpu = U(k) + U(u);
            times[pe.th32ProcessID] = cpu;
            auto prev = m_procTimes.find(pe.th32ProcessID);
            if (prev != m_procTimes.end() && cpu >= prev->second) {
                const float share = static_cast<float>((cpu - prev->second) / capacity);
                if (share > best.share) {
                    best.pid = pe.th32ProcessID;
                    best.share = share;
                    best.name = pe.szExeFile;
                    wchar_t path[MAX_PATH];
                    DWORD n = MAX_PATH;
                    best.path = QueryFullProcessImageNameW(h, 0, path, &n) ? path : L"";
                }
            }
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    const bool primed = !m_procTimes.empty();
    m_procTimes = std::move(times);
    if (!primed) return;

    // One app using at least half the machine for ~10 s (3-4 samples) is worth a word.
    if (best.pid && best.share >= 0.5f) {
        m_hogStreak = best.pid == m_hogPid ? m_hogStreak + 1 : 1;
        m_hogPid = best.pid;
    } else {
        m_hogStreak = 0;
        m_hogPid = 0;
    }
    const ULONGLONG tick = GetTickCount64();
    if (m_hogStreak >= 3) {
        auto w = m_warned.find(best.pid);
        if (w == m_warned.end() || tick - w->second > 10 * 60 * 1000) {  // at most every 10 min per app
            m_warned[best.pid] = tick;
            if (best.name.size() > 4 && _wcsicmp(best.name.c_str() + best.name.size() - 4, L".exe") == 0)
                best.name.resize(best.name.size() - 4);
            if (!best.name.empty()) best.name[0] = towupper(best.name[0]);
            onHog(best);
        }
        m_hogStreak = 0;
    }
}
