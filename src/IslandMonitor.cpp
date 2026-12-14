#include "IslandMonitor.h"
#include <algorithm>
#include <vector>

HMONITOR IslandMonitor(int choice) {
    const HMONITOR primary = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (choice <= 0) return primary;
    struct Mon {
        HMONITOR h;
        RECT rc;
    };
    std::vector<Mon> mons;
    EnumDisplayMonitors(
        nullptr, nullptr,
        [](HMONITOR m, HDC, LPRECT rc, LPARAM lp) -> BOOL {
            reinterpret_cast<std::vector<Mon>*>(lp)->push_back({m, *rc});
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&mons));
    std::sort(mons.begin(), mons.end(), [](const Mon& a, const Mon& b) {
        return a.rc.left != b.rc.left ? a.rc.left < b.rc.left : a.rc.top < b.rc.top;
    });
    const size_t i = static_cast<size_t>(choice - 1);
    return i < mons.size() ? mons[i].h : primary;
}
