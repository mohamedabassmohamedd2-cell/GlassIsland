#include "SysMonitor.h"
#include <winsock2.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <pdh.h>
#include <pdhmsg.h>
#include <psapi.h>
#include <tlhelp32.h>
#include <dxgi.h>
#include <wrl/client.h>
#include <algorithm>
#include <cwctype>

namespace {
ULONGLONG U(const FILETIME& f) { return (static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }
ULONGLONG Wall() {
    FILETIME f;
    GetSystemTimeAsFileTime(&f);
    return U(f);
}

// PROCESS_MEMORY_COUNTERS_EX2 (Windows 10 1809+) carries the private working set,
// the "Memory" column of Task Manager. Declared here so older SDK headers still build.
struct MemCountersEx2 {
    PROCESS_MEMORY_COUNTERS_EX ex;
    SIZE_T PrivateWorkingSetSize;
    ULONG64 SharedCommitUsage;
};

void Push(std::vector<float>& h, float v) {
    if (h.size() < static_cast<size_t>(SysMonitor::kHistory)) h.insert(h.begin(), SysMonitor::kHistory - h.size(), 0.f);
    h.erase(h.begin());
    h.push_back(v);
}

struct Pdh {
    PDH_HQUERY cpu = nullptr, gpu = nullptr, disk = nullptr;
    PDH_HCOUNTER cores = nullptr, engine = nullptr, vramDed = nullptr, vramShared = nullptr, diskR = nullptr,
                 diskW = nullptr;
    std::wstring luid;        // "luid_0x..._0x..." of the main adapter
    bool shared = false;      // integrated GPU: report shared memory instead of dedicated
    uint64_t vramTotal = 0;
    std::wstring gpuName;
    std::vector<BYTE> buf;

    // Reads a wildcard counter into (instance, value) pairs.
    template <typename F> bool Each(PDH_HCOUNTER c, F&& f) {
        if (!c) return false;
        DWORD size = 0, count = 0;
        PDH_STATUS st = PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, nullptr);
        if (st != PDH_MORE_DATA) return false;
        buf.resize(size);
        auto* items = reinterpret_cast<PDH_FMT_COUNTERVALUE_ITEM_W*>(buf.data());
        if (PdhGetFormattedCounterArrayW(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &size, &count, items) != ERROR_SUCCESS)
            return false;
        for (DWORD i = 0; i < count; ++i)
            if (items[i].FmtValue.CStatus == PDH_CSTATUS_VALID_DATA || items[i].FmtValue.CStatus == PDH_CSTATUS_NEW_DATA)
                f(items[i].szName, items[i].FmtValue.doubleValue);
        return true;
    }
    double One(PDH_HCOUNTER c) {
        PDH_FMT_COUNTERVALUE v{};
        if (!c || PdhGetFormattedCounterValue(c, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &v) != ERROR_SUCCESS) return 0;
        return v.CStatus == PDH_CSTATUS_VALID_DATA || v.CStatus == PDH_CSTATUS_NEW_DATA ? v.doubleValue : 0;
    }

    void Open() {
        if (PdhOpenQueryW(nullptr, 0, &cpu) == ERROR_SUCCESS)
            PdhAddEnglishCounterW(cpu, L"\\Processor(*)\\% Processor Time", 0, &cores);
        if (PdhOpenQueryW(nullptr, 0, &disk) == ERROR_SUCCESS) {
            PdhAddEnglishCounterW(disk, L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec", 0, &diskR);
            PdhAddEnglishCounterW(disk, L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec", 0, &diskW);
        }
        if (PdhOpenQueryW(nullptr, 0, &gpu) == ERROR_SUCCESS) {
            PdhAddEnglishCounterW(gpu, L"\\GPU Engine(*)\\Utilization Percentage", 0, &engine);
            PdhAddEnglishCounterW(gpu, L"\\GPU Adapter Memory(*)\\Dedicated Usage", 0, &vramDed);
            PdhAddEnglishCounterW(gpu, L"\\GPU Adapter Memory(*)\\Shared Usage", 0, &vramShared);
        }
        // The adapter with the most dedicated memory is "the" GPU for the memory gauge.
        Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
        if (SUCCEEDED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
            Microsoft::WRL::ComPtr<IDXGIAdapter1> a;
            SIZE_T best = 0;
            for (UINT i = 0; factory->EnumAdapters1(i, &a) != DXGI_ERROR_NOT_FOUND; ++i, a.Reset()) {
                DXGI_ADAPTER_DESC1 d{};
                if (FAILED(a->GetDesc1(&d)) || (d.Flags & DXGI_ADAPTER_FLAG_SOFTWARE)) continue;
                const SIZE_T score = d.DedicatedVideoMemory + 1;
                if (score <= best) continue;
                best = score;
                wchar_t l[64];
                swprintf_s(l, L"luid_0x%08X_0x%08X", static_cast<unsigned>(d.AdapterLuid.HighPart),
                           static_cast<unsigned>(d.AdapterLuid.LowPart));
                luid = l;
                gpuName = d.Description;
                shared = d.DedicatedVideoMemory < (512ull << 20);
                vramTotal = shared ? d.SharedSystemMemory : d.DedicatedVideoMemory;
            }
        }
    }
    void Close() {
        for (PDH_HQUERY q : {cpu, gpu, disk})
            if (q) PdhCloseQuery(q);
        cpu = gpu = disk = nullptr;
    }
};
Pdh g_pdh;  // worker thread only

DWORD ParsePid(const wchar_t* inst) {
    const wchar_t* p = wcsstr(inst, L"pid_");
    return p ? static_cast<DWORD>(wcstoul(p + 4, nullptr, 10)) : 0;
}

std::wstring FriendlyName(const std::wstring& path, const wchar_t* exe) {
    static std::map<std::wstring, std::wstring> cache;  // worker thread only
    auto it = cache.find(path);
    if (it != cache.end()) return it->second;
    std::wstring name;
    DWORD dummy = 0;
    const DWORD size = path.empty() ? 0 : GetFileVersionInfoSizeW(path.c_str(), &dummy);
    if (size) {
        std::vector<BYTE> data(size);
        struct LangCp { WORD lang, cp; }* tr = nullptr;
        UINT len = 0;
        if (GetFileVersionInfoW(path.c_str(), 0, size, data.data()) &&
            VerQueryValueW(data.data(), L"\\VarFileInfo\\Translation", reinterpret_cast<void**>(&tr), &len) && len >= 4) {
            wchar_t key[64];
            swprintf_s(key, L"\\StringFileInfo\\%04x%04x\\FileDescription", tr->lang, tr->cp);
            wchar_t* desc = nullptr;
            if (VerQueryValueW(data.data(), key, reinterpret_cast<void**>(&desc), &len) && desc && len > 1) name = desc;
        }
    }
    while (!name.empty() && iswspace(name.back())) name.pop_back();
    if (name.empty() || name.size() > 40) {
        name = exe;
        if (name.size() > 4 && _wcsicmp(name.c_str() + name.size() - 4, L".exe") == 0) name.resize(name.size() - 4);
        if (!name.empty()) name[0] = towupper(name[0]);
    }
    cache[path] = name;
    return name;
}
}  // namespace

SysMonitor::~SysMonitor() { Stop(); }

void SysMonitor::Start(HWND notify, UINT msg) {
    if (m_thread.joinable()) return;
    m_notify = notify;
    m_msg = msg;
    m_quit = false;
    m_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_thread = std::thread([this] { ThreadMain(); });
}

void SysMonitor::Stop() {
    if (!m_thread.joinable()) return;
    m_quit = true;
    SetEvent(m_wake);
    m_thread.join();
    CloseHandle(m_wake);
    m_wake = nullptr;
}

void SysMonitor::SetDemand(unsigned bits) {
    const unsigned old = m_demand.exchange(bits);
    if (bits & ~old) SetEvent(m_wake);  // something new wants data: sample right away
}

SysMonitor::Sample SysMonitor::Get() {
    std::lock_guard<std::mutex> g(m_lock);
    return m_latest;
}

void SysMonitor::FreeMemory() {
    m_freed = -1;
    m_freeReq = true;
    SetEvent(m_wake);
}

void SysMonitor::ThreadMain() {
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    g_pdh.Open();
    while (!m_quit) {
        if (m_freeReq.exchange(false)) DoFree();
        const unsigned d = m_demand;
        if (!d) {
            WaitForSingleObject(m_wake, INFINITE);
            continue;
        }
        const bool full = (d & kPanel) != 0, apps = (d & kApps) != 0;
        const bool gpu = true;  // bar-only mode already samples every 2 s
        Sample s;
        Collect(s, gpu, full, apps);
        {
            std::lock_guard<std::mutex> g(m_lock);
            m_latest = std::move(s);
        }
        if (m_notify) PostMessageW(m_notify, m_msg, 0, 0);
        // the open panel ticks every second; bar graphs / dock stats every 2 s are plenty
        WaitForSingleObject(m_wake, (d & (kPanel | kApps)) ? 1000 : 2000);
    }
    g_pdh.Close();
}

void SysMonitor::Collect(Sample& s, bool gpu, bool full, bool apps) {
    const ULONGLONG wall = Wall();
    s.uptimeMs = GetTickCount64();

    // CPU: total from GetSystemTimes (cheap, always), cores from PDH in the panel.
    FILETIME fi, fk, fu;
    if (GetSystemTimes(&fi, &fk, &fu)) {
        const ULONGLONG idle = U(fi), total = U(fk) + U(fu);
        if (m_lastTotal && total > m_lastTotal)
            s.cpu = std::clamp(1.f - static_cast<float>(idle - m_lastIdle) / static_cast<float>(total - m_lastTotal), 0.f, 1.f);
        m_lastIdle = idle;
        m_lastTotal = total;
    }
    if (full && g_pdh.cpu && PdhCollectQueryData(g_pdh.cpu) == ERROR_SUCCESS) {
        std::vector<std::pair<int, float>> cores;
        g_pdh.Each(g_pdh.cores, [&](const wchar_t* inst, double v) {
            if (iswdigit(inst[0])) cores.push_back({_wtoi(inst), static_cast<float>(std::clamp(v / 100.0, 0.0, 1.0))});
        });
        std::sort(cores.begin(), cores.end());
        for (auto& c : cores) s.cores.push_back(c.second);
    }

    // Memory
    MEMORYSTATUSEX ms{sizeof(ms)};
    if (GlobalMemoryStatusEx(&ms)) {
        s.ramTotal = ms.ullTotalPhys;
        s.ramUsed = ms.ullTotalPhys - ms.ullAvailPhys;
        s.ram = s.ramTotal ? static_cast<float>(static_cast<double>(s.ramUsed) / s.ramTotal) : 0.f;
    }
    if (full) {
        PERFORMANCE_INFORMATION pi{sizeof(pi)};
        if (GetPerformanceInfo(&pi, sizeof(pi))) {
            s.commit = static_cast<uint64_t>(pi.CommitTotal) * pi.PageSize;
            s.commitLimit = static_cast<uint64_t>(pi.CommitLimit) * pi.PageSize;
            s.cached = static_cast<uint64_t>(pi.SystemCache) * pi.PageSize;
        }
    }

    // GPU: Task Manager style, the busiest engine type decides the headline number.
    std::map<DWORD, float> gpuByPid;
    if (gpu && g_pdh.gpu && PdhCollectQueryData(g_pdh.gpu) == ERROR_SUCCESS) {
        std::map<std::wstring, double> byType;               // luid + engtype -> sum
        std::map<std::pair<DWORD, std::wstring>, double> byPidType;
        double d3 = 0, video = 0, copy = 0;
        const bool ok = g_pdh.Each(g_pdh.engine, [&](const wchar_t* inst, double v) {
            const wchar_t* et = wcsstr(inst, L"engtype_");
            const wchar_t* lu = wcsstr(inst, L"luid_");
            if (!et || !lu || v <= 0) return;
            const std::wstring type = et + 8;
            const std::wstring key = std::wstring(lu, std::min<size_t>(wcslen(lu), 27)) + L"|" + type;
            byType[key] += v;
            if (const DWORD pid = ParsePid(inst)) byPidType[{pid, type}] += v;
        });
        float top = 0;
        for (auto& [k, v] : byType) {
            const float f = static_cast<float>(std::min(v / 100.0, 1.0));
            top = std::max(top, f);
            const std::wstring type = k.substr(k.find(L'|') + 1);
            if (type == L"3D") d3 = std::max(d3, v);
            else if (type.find(L"Video") != std::wstring::npos) video = std::max(video, v);
            else if (type.find(L"Copy") != std::wstring::npos) copy = std::max(copy, v);
        }
        for (auto& [k, v] : byPidType) {
            float& f = gpuByPid[k.first];
            f = std::max(f, static_cast<float>(std::min(v / 100.0, 1.0)));
        }
        uint64_t vram = 0;
        g_pdh.Each(g_pdh.shared ? g_pdh.vramShared : g_pdh.vramDed, [&](const wchar_t* inst, double v) {
            if (!g_pdh.luid.empty() && _wcsnicmp(inst, g_pdh.luid.c_str(), g_pdh.luid.size()) == 0)
                vram += static_cast<uint64_t>(v);
        });
        if (ok) {
            m_lastGpu = top;
            m_last3d = static_cast<float>(std::min(d3 / 100.0, 1.0));
            m_lastVideo = static_cast<float>(std::min(video / 100.0, 1.0));
            m_lastCopy = static_cast<float>(std::min(copy / 100.0, 1.0));
            m_lastVram = vram;
            m_lastGpuByPid = gpuByPid;
        }
        Push(m_hGpu, m_lastGpu);
    } else if (m_hGpu.empty()) {
        Push(m_hGpu, 0.f);
    }
    s.hasGpu = g_pdh.engine != nullptr;
    s.gpu = m_lastGpu;
    s.gpu3d = m_last3d;
    s.gpuVideo = m_lastVideo;
    s.gpuCopy = m_lastCopy;
    s.vramUsed = m_lastVram;
    s.vramTotal = g_pdh.vramTotal;
    s.gpuName = g_pdh.gpuName;

    // Network and disk (panel only)
    if (full) {
        MIB_IF_TABLE2* table = nullptr;
        if (GetIfTable2(&table) == NO_ERROR && table) {
            ULONG64 in = 0, out = 0;
            for (ULONG i = 0; i < table->NumEntries; ++i) {
                const MIB_IF_ROW2& r = table->Table[i];
                if (!r.InterfaceAndOperStatusFlags.HardwareInterface || r.InterfaceAndOperStatusFlags.FilterInterface ||
                    r.OperStatus != IfOperStatusUp || r.Type == IF_TYPE_SOFTWARE_LOOPBACK)
                    continue;
                in += r.InOctets;
                out += r.OutOctets;
            }
            FreeMibTable(table);
            if (m_netWall && wall > m_netWall && in >= m_netIn && out >= m_netOut) {
                const double sec = (wall - m_netWall) / 1e7;
                s.netDown = (in - m_netIn) / sec;
                s.netUp = (out - m_netOut) / sec;
            }
            m_netIn = in;
            m_netOut = out;
            m_netWall = wall;
        }
        if (g_pdh.disk && PdhCollectQueryData(g_pdh.disk) == ERROR_SUCCESS) {
            s.diskRead = g_pdh.One(g_pdh.diskR);
            s.diskWrite = g_pdh.One(g_pdh.diskW);
        }
        Push(m_hNetDown, static_cast<float>(s.netDown));
        Push(m_hNetUp, static_cast<float>(s.netUp));
        Push(m_hDisk, static_cast<float>(s.diskRead + s.diskWrite));
    } else {
        m_netWall = 0;  // a stale baseline would show one huge spike when the panel reopens
    }

    if (apps) CollectApps(s, m_lastWall ? static_cast<double>(wall - m_lastWall) : 0.0, gpu ? gpuByPid : m_lastGpuByPid);
    else m_procs.clear();
    m_lastWall = wall;

    Push(m_hCpu, s.cpu);
    Push(m_hRam, s.ram);
    if (m_hNetDown.empty()) {
        Push(m_hNetDown, 0.f);
        Push(m_hNetUp, 0.f);
        Push(m_hDisk, 0.f);
    }
    s.hCpu = m_hCpu;
    s.hGpu = m_hGpu;
    s.hRam = m_hRam;
    s.hNetDown = m_hNetDown;
    s.hNetUp = m_hNetUp;
    s.hDisk = m_hDisk;
}

void SysMonitor::CollectApps(Sample& s, double elapsed, const std::map<DWORD, float>& gpuByPid) {
    SYSTEM_INFO si;
    GetSystemInfo(&si);
    const double capacity = elapsed * si.dwNumberOfProcessors;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return;

    std::map<DWORD, ProcInfo> next;
    std::map<std::wstring, size_t> byPath;  // lower-case path -> index in s.apps
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        const DWORD pid = pe.th32ProcessID;
        if (pid == 0) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
        if (!h) continue;
        FILETIME c, e, k, u;
        if (!GetProcessTimes(h, &c, &e, &k, &u)) {
            CloseHandle(h);
            continue;
        }
        ProcInfo info;
        info.cpu = U(k) + U(u);
        info.created = U(c);
        auto prev = m_procs.find(pid);
        const bool same = prev != m_procs.end() && prev->second.created == info.created;
        if (same) {
            info.path = prev->second.path;
            info.name = prev->second.name;
        } else {
            wchar_t path[MAX_PATH];
            DWORD n = MAX_PATH;
            info.path = QueryFullProcessImageNameW(h, 0, path, &n) ? path : L"";
            info.name = FriendlyName(info.path, pe.szExeFile);
        }
        MemCountersEx2 mc{};
        uint64_t mem = 0;
        if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mc), sizeof(mc)))
            mem = mc.PrivateWorkingSetSize;
        else if (GetProcessMemoryInfo(h, reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&mc.ex), sizeof(mc.ex)))
            mem = mc.ex.WorkingSetSize;
        CloseHandle(h);

        const float cpu = same && capacity > 0 && info.cpu >= prev->second.cpu
                              ? static_cast<float>((info.cpu - prev->second.cpu) / capacity)
                              : 0.f;
        std::wstring key = info.path.empty() ? std::wstring(pe.szExeFile) : info.path;
        for (auto& ch : key) ch = towlower(ch);
        auto slot = byPath.find(key);
        if (slot == byPath.end()) {
            slot = byPath.emplace(key, s.apps.size()).first;
            App a;
            a.name = info.name;
            a.path = info.path;
            s.apps.push_back(std::move(a));
        }
        App& a = s.apps[slot->second];
        a.pids.push_back(pid);
        a.cpu += cpu;
        a.mem += mem;
        auto g = gpuByPid.find(pid);
        if (g != gpuByPid.end()) a.gpu = std::max(a.gpu, g->second);
        next.emplace(pid, std::move(info));
    }
    CloseHandle(snap);
    m_procs = std::move(next);
    for (App& a : s.apps) a.cpu = std::min(a.cpu, 1.f);
    std::sort(s.apps.begin(), s.apps.end(), [](const App& x, const App& y) {
        return x.cpu != y.cpu ? x.cpu > y.cpu : x.mem > y.mem;
    });
}

void SysMonitor::DoFree() {
    MEMORYSTATUSEX before{sizeof(before)};
    GlobalMemoryStatusEx(&before);
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap != INVALID_HANDLE_VALUE) {
        PROCESSENTRY32W pe{sizeof(pe)};
        for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
            // Same as EmptyWorkingSet: pages move to the standby list. Nothing is closed;
            // apps fault back in only what they really use.
            HANDLE h = OpenProcess(PROCESS_SET_QUOTA | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
            if (!h) continue;
            SetProcessWorkingSetSizeEx(h, static_cast<SIZE_T>(-1), static_cast<SIZE_T>(-1), 0);
            CloseHandle(h);
        }
        CloseHandle(snap);
    }
    Sleep(700);
    MEMORYSTATUSEX after{sizeof(after)};
    GlobalMemoryStatusEx(&after);
    m_freed = std::max<int64_t>(0, static_cast<int64_t>(after.ullAvailPhys) - static_cast<int64_t>(before.ullAvailPhys));
    if (m_notify) PostMessageW(m_notify, m_msg, 1, 0);
}
