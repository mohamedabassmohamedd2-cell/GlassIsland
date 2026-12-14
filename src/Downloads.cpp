#include "Live.h"
#include "Log.h"
#include <shlobj.h>
#include <map>

namespace {
bool EndsWith(const std::wstring& s, const wchar_t* suf) {
    const size_t n = wcslen(suf);
    return s.size() > n && _wcsicmp(s.c_str() + s.size() - n, suf) == 0;
}
bool IsPartial(const std::wstring& name) {
    return EndsWith(name, L".crdownload") || EndsWith(name, L".part") || EndsWith(name, L".tmp") ||
           EndsWith(name, L".download") || EndsWith(name, L".opdownload");
}
std::wstring StripPartial(const std::wstring& name) {
    for (const wchar_t* s : {L".crdownload", L".part", L".tmp", L".download", L".opdownload"})
        if (EndsWith(name, s)) return name.substr(0, name.size() - wcslen(s));
    return name;
}
ULONGLONG FileSize(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) return ~0ull;
    return (static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
}
std::wstring Bytes(double b) {
    wchar_t t[32];
    if (b >= 1e9) swprintf_s(t, L"%.1f GB", b / 1e9);
    else if (b >= 1e6) swprintf_s(t, L"%.1f MB", b / 1e6);
    else swprintf_s(t, L"%.0f KB", b / 1e3);
    return t;
}
bool Unconfirmed(const std::wstring& n) { return n.rfind(L"Unconfirmed ", 0) == 0; }

struct Partial {
    ULONGLONG size = 0, lastTick = 0;
    ULONGLONG seen = 0;   // tick when first seen
    bool shown = false;
    double speed = 0;     // bytes / s, smoothed
};
}  // namespace

void DownloadWatch::Start(HWND target) {
    if (m_thread.joinable()) return;
    m_target = target;
    m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread([this] { Run(); });
}

void DownloadWatch::Stop() {
    if (!m_thread.joinable()) return;
    SetEvent(m_stop);
    m_thread.join();
    CloseHandle(m_stop);
    m_stop = nullptr;
}

void DownloadWatch::Run() {
    PWSTR p = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &p))) return;
    const std::wstring dir = p;
    CoTaskMemFree(p);
    HANDLE h = CreateFileW(dir.c_str(), FILE_LIST_DIRECTORY, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OVERLAPPED, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;
    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    alignas(DWORD) BYTE buf[32 * 1024];
    std::map<std::wstring, Partial> parts;  // by file name
    std::wstring renamedFrom;
    bool pending = false;

    auto id = [](const std::wstring& name) { return L"dl:" + StripPartial(name); };
    auto show = [&](const std::wstring& name, Partial& pt, bool announce) {
        IslandActivity a;
        a.id = id(name);
        a.trusted = true;
        a.progress = IslandActivity::kIndeterminate;  // browsers don't say the total size
        a.accent = 0x0A84FF;
        a.hasAccent = true;
        a.title = L"Downloading";
        const std::wstring shown = StripPartial(name);
        a.sub = (Unconfirmed(shown) ? std::wstring(L"File") : shown) + L"  \u00b7  " + Bytes(static_cast<double>(pt.size));
        if (pt.speed > 1000) a.sub += L"  \u00b7  " + Bytes(pt.speed) + L"/s";
        a.compact = pt.speed > 1000 ? Bytes(pt.speed) + L"/s" : Bytes(static_cast<double>(pt.size));
        PostLive(m_target, announce ? LiveEvent::Announce : LiveEvent::Update, std::move(a));
        pt.shown = true;
    };
    auto finish = [&](const std::wstring& partialName, const std::wstring& finalName) {
        auto it = parts.find(partialName);
        const bool wasShown = it != parts.end() && it->second.shown;
        if (it != parts.end()) parts.erase(it);
        if (!wasShown) return;
        IslandActivity a;
        a.id = id(partialName);
        a.trusted = true;
        if (finalName.empty() || IsPartial(finalName) || FileSize(dir + L"\\" + finalName) == ~0ull) {
            PostLive(m_target, LiveEvent::Dismiss, std::move(a));  // cancelled
            return;
        }
        a.progress = 1.f;
        a.accent = 0x30D158;
        a.hasAccent = true;
        a.title = L"Downloaded";
        a.sub = finalName + L"  \u00b7  " + Bytes(static_cast<double>(FileSize(dir + L"\\" + finalName)));
        a.action = L"reveal:" + dir + L"\\" + finalName;  // click: show it in File Explorer
        a.durationMs = 6000;
        PostLive(m_target, LiveEvent::Announce, std::move(a));
    };

    while (WaitForSingleObject(m_stop, 0) != WAIT_OBJECT_0) {
        if (!pending) {
            ResetEvent(ov.hEvent);
            if (!ReadDirectoryChangesW(h, buf, sizeof(buf), FALSE,
                                       FILE_NOTIFY_CHANGE_FILE_NAME | FILE_NOTIFY_CHANGE_SIZE, nullptr, &ov, nullptr))
                break;
            pending = true;
        }
        HANDLE hs[2] = {m_stop, ov.hEvent};
        // Poll sizes once a second only while something downloads; otherwise sleep until a change.
        const DWORD w = WaitForMultipleObjects(2, hs, FALSE, parts.empty() ? INFINITE : 1000);
        if (w == WAIT_OBJECT_0) break;
        if (w == WAIT_OBJECT_0 + 1) {
            pending = false;
            DWORD n = 0;
            if (GetOverlappedResult(h, &ov, &n, FALSE) && n) {
                for (auto* fi = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(buf);;
                     fi = reinterpret_cast<FILE_NOTIFY_INFORMATION*>(reinterpret_cast<BYTE*>(fi) + fi->NextEntryOffset)) {
                    const std::wstring name(fi->FileName, fi->FileNameLength / sizeof(wchar_t));
                    switch (fi->Action) {
                    case FILE_ACTION_ADDED:
                        if (IsPartial(name) && !parts.count(name)) parts[name].seen = GetTickCount64();
                        break;
                    case FILE_ACTION_RENAMED_OLD_NAME:
                        renamedFrom = name;
                        break;
                    case FILE_ACTION_RENAMED_NEW_NAME:
                        if (parts.count(renamedFrom)) {
                            if (IsPartial(name)) {  // "Unconfirmed 123.crdownload" -> "file.zip.crdownload"
                                Partial pt = parts[renamedFrom];
                                const bool wasShown = pt.shown;
                                parts.erase(renamedFrom);
                                if (wasShown) {  // same card, new name
                                    IslandActivity a;
                                    a.id = id(renamedFrom);
                                    PostLive(m_target, LiveEvent::Dismiss, std::move(a));
                                    pt.shown = false;
                                }
                                parts[name] = pt;
                            } else {
                                finish(renamedFrom, name);
                            }
                        } else if (IsPartial(name) && !parts.count(name)) {
                            parts[name].seen = GetTickCount64();
                        }
                        renamedFrom.clear();
                        break;
                    case FILE_ACTION_REMOVED:
                        if (parts.count(name)) {
                            const std::wstring fin = StripPartial(name);  // Firefox: deletes .part, keeps the file
                            finish(name, FileSize(dir + L"\\" + fin) != ~0ull ? fin : L"");
                        }
                        break;
                    }
                    if (!fi->NextEntryOffset) break;
                }
            }
        }
        // sizes, speed, show / update
        for (auto it = parts.begin(); it != parts.end();) {
            const ULONGLONG sz = FileSize(dir + L"\\" + it->first);
            if (sz == ~0ull) {
                const std::wstring name = it->first;
                ++it;
                finish(name, L"");
                continue;
            }
            Partial& pt = it->second;
            const ULONGLONG now = GetTickCount64();
            if (pt.lastTick && now - pt.lastTick < 900) {  // at most one update a second
                ++it;
                continue;
            }
            const double dt = pt.lastTick ? (now - pt.lastTick) / 1000.0 : 0.0;
            const double inst = dt > 0 && sz > pt.size ? static_cast<double>(sz - pt.size) / dt : 0.0;
            pt.speed = pt.speed ? pt.speed * 0.6 + inst * 0.4 : inst;
            const bool changed = sz != pt.size;
            pt.size = sz;
            pt.lastTick = now;
            // .tmp is used by many programs: only once it is clearly a download (>= 1 MB)
            const bool real = !EndsWith(it->first, L".tmp") || sz >= 1024 * 1024;
            if (real && !pt.shown && now - pt.seen >= 800) show(it->first, pt, true);
            else if (pt.shown && changed) show(it->first, pt, false);
            ++it;
        }
    }
    CancelIo(h);
    CloseHandle(ov.hEvent);
    CloseHandle(h);
}
