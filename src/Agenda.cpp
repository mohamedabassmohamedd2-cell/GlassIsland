#include "Live.h"
#include "Log.h"
#include <shlobj.h>
#include <algorithm>
#include <cstdio>
#include <set>
#include <sstream>

namespace {
constexpr ULONGLONG kDay = 864000000000ull;  // 100-ns units

ULONGLONG U(const FILETIME& f) { return (static_cast<ULONGLONG>(f.dwHighDateTime) << 32) | f.dwLowDateTime; }
FILETIME F(ULONGLONG v) { return {static_cast<DWORD>(v), static_cast<DWORD>(v >> 32)}; }

std::wstring Wide(const std::string& u) {
    std::wstring w(u.size(), L'\0');
    w.resize(static_cast<size_t>(MultiByteToWideChar(CP_UTF8, 0, u.data(), static_cast<int>(u.size()), w.data(), static_cast<int>(w.size()))));
    return w;
}

std::string Unescape(const std::string& s) {
    std::string o;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '\\' && i + 1 < s.size()) {
            const char c = s[++i];
            o += (c == 'n' || c == 'N') ? ' ' : c;
        } else {
            o += s[i];
        }
    }
    return o;
}

// A date-time value. Local wall-clock fields; utc = it ended in 'Z'.
struct Stamp {
    SYSTEMTIME st{};
    bool utc = false, dateOnly = false, ok = false;
};
Stamp ParseStamp(const std::string& params, const std::string& v) {
    Stamp s;
    int y = 0, mo = 0, d = 0, h = 0, mi = 0, se = 0;
    if (v.size() >= 8 && sscanf_s(v.c_str(), "%4d%2d%2d", &y, &mo, &d) == 3) {
        s.dateOnly = v.size() < 15 || (params.find("VALUE=DATE") != std::string::npos && v.find('T') == std::string::npos);
        if (!s.dateOnly && sscanf_s(v.c_str() + 9, "%2d%2d%2d", &h, &mi, &se) < 2) s.dateOnly = true;
        s.utc = !v.empty() && v.back() == 'Z';
        s.st = {static_cast<WORD>(y), static_cast<WORD>(mo), 0, static_cast<WORD>(d), static_cast<WORD>(h), static_cast<WORD>(mi),
                static_cast<WORD>(se), 0};
        FILETIME tmp;
        s.ok = y > 1900 && mo >= 1 && mo <= 12 && d >= 1 && d <= 31 && SystemTimeToFileTime(&s.st, &tmp);
    }
    return s;
}

// Wall-clock fields -> UTC. TZID times are taken as local time (good for the usual case: your
// own calendar in your own zone).
bool ToUtc(const SYSTEMTIME& st, bool utc, ULONGLONG& out) {
    SYSTEMTIME u = st;
    if (!utc && !TzSpecificLocalTimeToSystemTime(nullptr, &st, &u)) return false;
    FILETIME f;
    if (!SystemTimeToFileTime(&u, &f)) return false;
    out = U(f);
    return true;
}
bool LocalFields(ULONGLONG wall, SYSTEMTIME& st) {
    const FILETIME f = F(wall);
    return FileTimeToSystemTime(&f, &st) != 0;
}
ULONGLONG Wall(const SYSTEMTIME& st) {
    FILETIME f{};
    SystemTimeToFileTime(&st, &f);
    return U(f);
}

struct Rule {
    std::string freq;
    int interval = 1, count = -1;
    ULONGLONG untilUtc = 0;
    std::set<int> byDay;  // 0 = Sunday .. 6
};
Rule ParseRule(const std::string& v) {
    Rule r;
    std::stringstream ss(v);
    std::string part;
    while (std::getline(ss, part, ';')) {
        const size_t eq = part.find('=');
        if (eq == std::string::npos) continue;
        const std::string k = part.substr(0, eq), val = part.substr(eq + 1);
        if (k == "FREQ") r.freq = val;
        else if (k == "INTERVAL") r.interval = std::max(1, atoi(val.c_str()));
        else if (k == "COUNT") r.count = atoi(val.c_str());
        else if (k == "UNTIL") {
            const Stamp s = ParseStamp("", val);
            if (s.ok) {
                SYSTEMTIME e = s.st;
                if (s.dateOnly) e.wHour = 23, e.wMinute = 59, e.wSecond = 59;
                ToUtc(e, s.utc, r.untilUtc);
            }
        } else if (k == "BYDAY") {
            static const char* names[] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
            std::stringstream ds(val);
            std::string d;
            while (std::getline(ds, d, ','))
                for (int i = 0; i < 7; ++i)
                    if (d.size() >= 2 && d.compare(d.size() - 2, 2, names[i]) == 0) r.byDay.insert(i);
        }
    }
    return r;
}

struct Event {
    std::string summary, location, rrule;
    std::string startParams, startValue, endParams, endValue, duration;
    std::vector<std::string> exdates;
};

// ISO duration "PT1H30M", "P1D"
ULONGLONG Duration(const std::string& d) {
    ULONGLONG t = 0, n = 0;
    bool time = false;
    for (char c : d) {
        if (c >= '0' && c <= '9') n = n * 10 + (c - '0');
        else if (c == 'T') time = true;
        else if (c == 'W') t += n * 7 * kDay, n = 0;
        else if (c == 'D') t += n * kDay, n = 0;
        else if (c == 'H' && time) t += n * 36000000000ull, n = 0;
        else if (c == 'M' && time) t += n * 600000000ull, n = 0;
        else if (c == 'S' && time) t += n * 10000000ull, n = 0;
    }
    return t;
}

void Expand(const Event& e, ULONGLONG from, ULONGLONG to, std::vector<AgendaItem>& out) {
    const Stamp s = ParseStamp(e.startParams, e.startValue);
    if (!s.ok || e.summary.empty()) return;
    ULONGLONG len = 0;
    if (!e.endValue.empty()) {
        const Stamp en = ParseStamp(e.endParams, e.endValue);
        ULONGLONG a = 0, b = 0;
        if (en.ok && ToUtc(s.st, s.utc, a) && ToUtc(en.st, en.utc, b) && b > a) len = b - a;
    } else if (!e.duration.empty()) {
        len = Duration(e.duration);
    } else if (s.dateOnly) {
        len = kDay;
    }
    std::set<ULONGLONG> ex;
    for (const std::string& x : e.exdates) {
        std::stringstream xs(x);
        std::string one;
        while (std::getline(xs, one, ',')) {
            const Stamp st = ParseStamp("", one);
            ULONGLONG u;
            if (st.ok && ToUtc(st.st, st.utc, u)) ex.insert(u);
        }
    }
    auto emit = [&](const SYSTEMTIME& wall) {
        ULONGLONG start;
        if (!ToUtc(wall, s.utc, start) || ex.count(start)) return;
        if (start + std::max<ULONGLONG>(len, 1) <= from || start >= to) return;
        AgendaItem it;
        it.title = Wide(e.summary);
        it.where = Wide(e.location);
        it.start = F(start);
        it.end = F(start + len);
        it.allDay = s.dateOnly;
        out.push_back(std::move(it));
    };
    if (e.rrule.empty()) {
        emit(s.st);
        return;
    }
    const Rule r = ParseRule(e.rrule);
    int produced = 0;
    SYSTEMTIME cur = s.st;
    if (r.count < 0 && (r.freq == "DAILY" || r.freq == "WEEKLY")) {  // jump close to the window
        const ULONGLONG period = static_cast<ULONGLONG>(r.interval) * (r.freq == "DAILY" ? 1 : 7) * kDay;
        if (Wall(cur) + 2 * period < from) LocalFields(Wall(cur) + ((from - Wall(cur)) / period - 1) * period, cur);
    }
    for (int step = 0; step < 3000; ++step) {
        ULONGLONG cu;
        if (!ToUtc(cur, s.utc, cu)) break;
        if (r.untilUtc && cu > r.untilUtc) break;
        if (cu >= to) break;
        if (r.freq == "WEEKLY" && !r.byDay.empty()) {
            // every listed weekday of this week (week starting at the DTSTART week's Sunday)
            SYSTEMTIME probe;
            LocalFields(Wall(cur), probe);
            const ULONGLONG weekStart = Wall(cur) - probe.wDayOfWeek * kDay;
            for (int wd : r.byDay) {
                SYSTEMTIME d;
                LocalFields(weekStart + wd * kDay, d);
                ULONGLONG du;
                if (Wall(d) < Wall(s.st) || !ToUtc(d, s.utc, du)) continue;
                if ((r.untilUtc && du > r.untilUtc) || (r.count >= 0 && produced >= r.count)) break;
                ++produced;
                emit(d);
            }
            LocalFields(Wall(cur) + 7ull * r.interval * kDay, cur);
        } else {
            if (r.count >= 0 && produced >= r.count) break;
            ++produced;
            emit(cur);
            if (r.freq == "DAILY") LocalFields(Wall(cur) + static_cast<ULONGLONG>(r.interval) * kDay, cur);
            else if (r.freq == "WEEKLY") LocalFields(Wall(cur) + 7ull * r.interval * kDay, cur);
            else if (r.freq == "MONTHLY" || r.freq == "YEARLY") {
                SYSTEMTIME n = cur;
                for (int tries = 0; tries < 48; ++tries) {  // skip months without that day (31st...)
                    int m = n.wMonth + (r.freq == "MONTHLY" ? r.interval : 12 * r.interval);
                    n.wYear = static_cast<WORD>(n.wYear + (m - 1) / 12);
                    n.wMonth = static_cast<WORD>((m - 1) % 12 + 1);
                    n.wDay = s.st.wDay;
                    FILETIME t;
                    if (SystemTimeToFileTime(&n, &t)) break;
                }
                cur = n;
            } else {
                break;  // unsupported frequency: first occurrence only
            }
        }
    }
}
}  // namespace

std::vector<AgendaItem> ParseIcs(const std::string& text, FILETIME fromUtc, FILETIME toUtc) {
    // unfold continuation lines
    std::vector<std::string> lines;
    std::stringstream ss(text);
    std::string l;
    while (std::getline(ss, l)) {
        if (!l.empty() && l.back() == '\r') l.pop_back();
        if (!l.empty() && (l[0] == ' ' || l[0] == '\t') && !lines.empty()) lines.back() += l.substr(1);
        else lines.push_back(l);
    }
    std::vector<AgendaItem> out;
    Event e;
    bool in = false;
    int depth = 0;  // ignore VALARM etc. inside an event
    for (const std::string& line : lines) {
        if (line == "BEGIN:VEVENT") {
            e = {};
            in = true;
            depth = 0;
            continue;
        }
        if (!in) continue;
        if (line.rfind("BEGIN:", 0) == 0) { ++depth; continue; }
        if (line.rfind("END:", 0) == 0 && line != "END:VEVENT") { --depth; continue; }
        if (line == "END:VEVENT") {
            in = false;
            Expand(e, U(fromUtc), U(toUtc), out);
            continue;
        }
        if (depth > 0) continue;
        const size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        const std::string head = line.substr(0, colon), value = line.substr(colon + 1);
        const size_t semi = head.find(';');
        const std::string name = head.substr(0, semi), params = semi == std::string::npos ? "" : head.substr(semi + 1);
        if (name == "SUMMARY") e.summary = Unescape(value);
        else if (name == "LOCATION") e.location = Unescape(value);
        else if (name == "DTSTART") e.startParams = params, e.startValue = value;
        else if (name == "DTEND") e.endParams = params, e.endValue = value;
        else if (name == "DURATION") e.duration = value;
        else if (name == "RRULE") e.rrule = value;
        else if (name == "EXDATE") e.exdates.push_back(value);
        else if (name == "STATUS" && value == "CANCELLED") e.summary.clear();
    }
    std::sort(out.begin(), out.end(), [](const AgendaItem& a, const AgendaItem& b) { return U(a.start) < U(b.start); });
    return out;
}

void Agenda::Start(HWND target, const std::wstring& paths) {
    if (m_thread.joinable()) {
        if (paths == m_paths) return;
        Stop();
    }
    m_target = target;
    m_paths = paths;
    m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_kick = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    m_thread = std::thread([this] { Run(); });
}

void Agenda::Stop() {
    if (!m_thread.joinable()) return;
    SetEvent(m_stop);
    m_thread.join();
    CloseHandle(m_stop);
    CloseHandle(m_kick);
    m_stop = m_kick = nullptr;
}

void Agenda::Refresh() {
    if (m_kick) SetEvent(m_kick);
}

void Agenda::Run() {
    HANDLE hs[2] = {m_stop, m_kick};
    do {
        std::vector<std::wstring> files;
        std::wstring list = m_paths;
        size_t pos = 0;
        while (pos <= list.size()) {
            size_t end = list.find(L';', pos);
            if (end == std::wstring::npos) end = list.size();
            std::wstring pat = list.substr(pos, end - pos);
            pos = end + 1;
            while (!pat.empty() && pat.front() == L' ') pat.erase(0, 1);
            if (pat.empty()) continue;
            wchar_t expanded[MAX_PATH * 2]{};
            ExpandEnvironmentStringsW(pat.c_str(), expanded, ARRAYSIZE(expanded));
            const std::wstring full = expanded;
            const size_t slash = full.find_last_of(L"\\/");
            const std::wstring dir = slash == std::wstring::npos ? L"" : full.substr(0, slash + 1);
            WIN32_FIND_DATAW fd;
            HANDLE f = FindFirstFileW(full.c_str(), &fd);
            if (f == INVALID_HANDLE_VALUE) continue;
            do
                if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) files.push_back(dir + fd.cFileName);
            while (FindNextFileW(f, &fd));
            FindClose(f);
        }
        FILETIME now;
        GetSystemTimeAsFileTime(&now);
        const FILETIME from = F(U(now) - kDay), to = F(U(now) + 8 * kDay);
        auto* items = new std::vector<AgendaItem>();
        for (const std::wstring& path : files) {
            HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;
            LARGE_INTEGER size{};
            GetFileSizeEx(h, &size);
            std::string text;
            if (size.QuadPart > 0 && size.QuadPart < 32 * 1024 * 1024) {
                text.resize(static_cast<size_t>(size.QuadPart));
                DWORD n = 0;
                if (!ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &n, nullptr)) text.clear();
                text.resize(n);
            }
            CloseHandle(h);
            auto got = ParseIcs(text, from, to);
            items->insert(items->end(), got.begin(), got.end());
        }
        std::sort(items->begin(), items->end(), [](const AgendaItem& a, const AgendaItem& b) { return U(a.start) < U(b.start); });
        if (!PostMessageW(m_target, WM_APP_AGENDA, 0, reinterpret_cast<LPARAM>(items))) delete items;
    } while (WaitForMultipleObjects(2, hs, FALSE, 10 * 60000) != WAIT_OBJECT_0);
}
