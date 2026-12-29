#include "LauncherData.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <shlwapi.h>
#include <structuredquery.h>
#include <propkey.h>
#include <sddl.h>
#include <wrl/client.h>
#include <algorithm>
#include "Log.h"

using Microsoft::WRL::ComPtr;

namespace {
// System.ItemNameDisplay / System.DateModified (defined here: no propsys import lib needed)
const PROPERTYKEY kPkeyName = {{0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 10};
const PROPERTYKEY kPkeyModified = {{0xB725F130, 0x47EF, 0x101A, {0xA5, 0xF1, 0x02, 0x60, 0x8C, 0x9E, 0xEB, 0xAC}}, 14};
constexpr size_t kMaxRecent = 12, kMaxFiles = 8;

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

bool EndsWithI(const std::wstring& s, const wchar_t* suffix) {
    const size_t n = wcslen(suffix);
    return s.size() >= n && !_wcsicmp(s.c_str() + s.size() - n, suffix);
}

std::wstring Take(PWSTR p) {
    std::wstring s = p ? p : L"";
    CoTaskMemFree(p);
    return s;
}

std::wstring FolderOf(const std::wstring& path) {
    const size_t i = path.find_last_of(L'\\');
    return i == std::wstring::npos ? L"" : path.substr(0, i);
}

// ---- voidtools Everything (IPC v1): system-wide file names in milliseconds when it is running
constexpr DWORD kEvQueryW = 2;          // EVERYTHING_IPC_COPYDATAQUERYW
constexpr DWORD kEvReply = 0x47495331;  // our reply tag ("GIS1")
#pragma pack(push, 1)
struct EvQuery {
    DWORD replyHwnd, replyMessage, searchFlags, offset, maxResults;
    WCHAR search[1];
};
#pragma pack(pop)
struct EvItem { DWORD flags, nameOffset, pathOffset; };
struct EvList { DWORD totFolders, totFiles, totItems, numFolders, numFiles, numItems, offset; EvItem items[1]; };
struct EvReplyCtx { std::vector<FileEntry>* out; size_t max; bool done; };

LRESULT CALLBACK EvWndProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_COPYDATA) {
        auto* ctx = reinterpret_cast<EvReplyCtx*>(GetWindowLongPtrW(h, GWLP_USERDATA));
        const auto* cds = reinterpret_cast<const COPYDATASTRUCT*>(lp);
        if (ctx && cds && cds->dwData == kEvReply && cds->cbData >= sizeof(EvList) - sizeof(EvItem)) {
            const BYTE* base = static_cast<const BYTE*>(cds->lpData);
            const auto* list = reinterpret_cast<const EvList*>(base);
            for (DWORD i = 0; i < list->numItems && ctx->out->size() < ctx->max; ++i) {
                const EvItem& it = list->items[i];
                if (it.nameOffset >= cds->cbData || it.pathOffset >= cds->cbData || (it.flags & 2)) continue;  // skip drives
                FileEntry e;
                e.name = reinterpret_cast<const wchar_t*>(base + it.nameOffset);
                const std::wstring folder = reinterpret_cast<const wchar_t*>(base + it.pathOffset);
                e.path = folder + L"\\" + e.name;
                e.folder = folder;
                e.isDir = (it.flags & 1) != 0;
                ctx->out->push_back(std::move(e));
            }
            ctx->done = true;
            return TRUE;
        }
    }
    return DefWindowProcW(h, msg, wp, lp);
}

bool EverythingSearch(const std::wstring& query, size_t max, std::vector<FileEntry>& out) {
    HWND ev = FindWindowW(L"EVERYTHING_TASKBAR_NOTIFICATION", nullptr);
    if (!ev) return false;
    static ATOM cls = [] {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = EvWndProc;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = L"GlassIsland.EverythingReply";
        return RegisterClassExW(&wc);
    }();
    if (!cls) return false;
    HWND reply = CreateWindowExW(0, L"GlassIsland.EverythingReply", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr,
                                 GetModuleHandleW(nullptr), nullptr);
    if (!reply) return false;
    EvReplyCtx ctx{&out, max, false};
    SetWindowLongPtrW(reply, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&ctx));
    const size_t bytes = sizeof(EvQuery) + query.size() * sizeof(WCHAR);
    std::vector<BYTE> buf(bytes, 0);
    auto* q = reinterpret_cast<EvQuery*>(buf.data());
    q->replyHwnd = static_cast<DWORD>(reinterpret_cast<UINT_PTR>(reply));
    q->replyMessage = kEvReply;
    q->maxResults = static_cast<DWORD>(max);
    memcpy(q->search, query.c_str(), (query.size() + 1) * sizeof(WCHAR));
    COPYDATASTRUCT cds{kEvQueryW, static_cast<DWORD>(bytes), buf.data()};
    DWORD_PTR sent = 0;
    bool ok = SendMessageTimeoutW(ev, WM_COPYDATA, reinterpret_cast<WPARAM>(reply), reinterpret_cast<LPARAM>(&cds),
                                  SMTO_ABORTIFHUNG | SMTO_BLOCK, 300, &sent) && sent;
    const ULONGLONG until = GetTickCount64() + 400;  // the answer comes back as a WM_COPYDATA
    MSG m;
    while (ok && !ctx.done && GetTickCount64() < until) {
        if (PeekMessageW(&m, reply, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
        else MsgWaitForMultipleObjects(0, nullptr, FALSE, 20, QS_ALLINPUT);
    }
    DestroyWindow(reply);
    return ok && ctx.done;
}
}  // namespace

// Also used by the notification center for app icons.
bool BitmapToPixels(HBITMAP hbm, IconPixels& out) {
    BITMAP bm{};
    if (!GetObjectW(hbm, sizeof(bm), &bm) || bm.bmWidth <= 0) return false;
    out.w = static_cast<UINT>(bm.bmWidth);
    out.h = static_cast<UINT>(bm.bmHeight < 0 ? -bm.bmHeight : bm.bmHeight);
    out.bgra.resize(static_cast<size_t>(out.w) * out.h * 4);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = static_cast<LONG>(out.w);
    bi.bmiHeader.biHeight = -static_cast<LONG>(out.h);  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;
    HDC dc = GetDC(nullptr);
    const int rows = GetDIBits(dc, hbm, 0, out.h, out.bgra.data(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, dc);
    if (rows <= 0) return false;
    bool anyAlpha = false;
    for (size_t i = 3; i < out.bgra.size() && !anyAlpha; i += 4) anyAlpha = out.bgra[i] != 0;
    if (!anyAlpha)  // old-style icon / photo without alpha: opaque
        for (size_t i = 3; i < out.bgra.size(); i += 4) out.bgra[i] = 255;
    return true;
}

bool LauncherData::Start(HWND notify, UINT msg) {
    if (m_thread.joinable()) return true;
    m_notify = notify;
    m_msg = msg;
    m_quit = false;
    m_thread = std::thread([this] { ThreadMain(); });
    return true;
}

void LauncherData::Stop() {
    if (!m_thread.joinable()) return;
    {
        std::lock_guard g(m_lock);
        m_quit = true;
        m_tasks.clear();
    }
    m_cv.notify_all();
    m_thread.join();
}

void LauncherData::RequestApps() {
    {
        std::lock_guard g(m_lock);
        for (const Task& t : m_tasks)
            if (t.kind == kApps) return;
        m_tasks.push_back({kApps});
    }
    m_cv.notify_one();
}

void LauncherData::RequestRecent() {
    {
        std::lock_guard g(m_lock);
        for (const Task& t : m_tasks)
            if (t.kind == kRecent) return;
        m_tasks.push_back({kRecent});
    }
    m_cv.notify_one();
}

void LauncherData::RequestIcons(std::vector<std::wstring> keys, UINT px) {
    if (keys.empty()) return;
    {
        std::lock_guard g(m_lock);
        Task t{kIcons};
        t.keys = std::move(keys);
        t.px = px;
        m_tasks.push_back(std::move(t));
    }
    m_cv.notify_one();
}

void LauncherData::RequestFiles(const std::wstring& query, UINT gen) {
    m_fileGen = gen;  // any running query for an older generation stops early
    {
        std::lock_guard g(m_lock);
        m_tasks.erase(std::remove_if(m_tasks.begin(), m_tasks.end(), [](const Task& t) { return t.kind == kFiles; }),
                      m_tasks.end());
        Task t{kFiles};
        t.query = query;
        t.gen = gen;
        m_tasks.push_front(std::move(t));  // typing beats icon loading
    }
    m_cv.notify_one();
}

std::vector<AppEntry> LauncherData::TakeApps() {
    std::lock_guard g(m_lock);
    if (!m_haveApps) return {};
    m_haveApps = false;
    return std::move(m_apps);
}

std::vector<FileEntry> LauncherData::TakeRecent() {
    std::lock_guard g(m_lock);
    if (!m_haveRecent) return {};
    m_haveRecent = false;
    return std::move(m_recent);
}

std::vector<IconPixels> LauncherData::TakeIcons() {
    std::lock_guard g(m_lock);
    return std::move(m_icons);
}

std::vector<FileEntry> LauncherData::TakeFiles(UINT& gen) {
    std::lock_guard g(m_lock);
    gen = m_filesGen;
    m_haveFiles = false;
    return std::move(m_files);
}

void LauncherData::Post(WPARAM kind) { PostMessageW(m_notify, m_msg, kind, 0); }

void LauncherData::ThreadMain() {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    for (;;) {
        Task t;
        {
            std::unique_lock g(m_lock);
            m_cv.wait(g, [this] { return m_quit || !m_tasks.empty(); });
            if (m_quit) break;
            t = std::move(m_tasks.front());
            m_tasks.pop_front();
        }
        switch (t.kind) {
        case kApps: DoApps(); break;
        case kRecent: DoRecent(); break;
        case kIcons: DoIcons(t); break;
        case kFiles: DoFiles(t); break;
        }
    }
    CoUninitialize();
}

// Games and tools often put a shortcut on the desktop and nothing in Start: list those too.
static void AddDesktopShortcuts(std::vector<AppEntry>& apps) {
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)))
        return;
    for (const KNOWNFOLDERID& folder : {FOLDERID_Desktop, FOLDERID_PublicDesktop}) {
        PWSTR raw = nullptr;
        if (FAILED(SHGetKnownFolderPath(folder, 0, nullptr, &raw))) continue;
        const std::wstring dir = Take(raw);
        WIN32_FIND_DATAW fd;
        HANDLE find = FindFirstFileW((dir + L"\\*.lnk").c_str(), &fd);
        if (find == INVALID_HANDLE_VALUE) continue;
        do {
            const std::wstring path = dir + L"\\" + fd.cFileName;
            if (FAILED(file->Load(path.c_str(), STGM_READ))) continue;
            wchar_t target[MAX_PATH * 2]{};
            if (FAILED(link->GetPath(target, ARRAYSIZE(target), nullptr, SLGP_RAWPATH)) || !EndsWithI(target, L".exe")) continue;
            std::wstring name = fd.cFileName;
            name.resize(name.size() - 4);
            AppEntry e{name, path};
            e.lower = Lower(name);
            if (e.lower.rfind(L"uninstall", 0) == 0 ||
                std::any_of(apps.begin(), apps.end(), [&](const AppEntry& a) { return a.lower == e.lower; }))
                continue;
            apps.push_back(std::move(e));
        } while (FindNextFileW(find, &fd));
        FindClose(find);
    }
}

void LauncherData::DoApps() {
    std::vector<AppEntry> apps;
    ComPtr<IShellItem> folder;
    ComPtr<IEnumShellItems> en;
    if (FAILED(SHGetKnownFolderItem(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&folder))) ||
        FAILED(folder->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&en)))) {
        Log(L"Launcher: cannot list apps");
        return;
    }
    ComPtr<IShellItem> item;
    while (en->Next(1, &item, nullptr) == S_OK) {
        PWSTR name = nullptr, id = nullptr;
        item->GetDisplayName(SIGDN_NORMALDISPLAY, &name);
        item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &id);
        AppEntry e{Take(name), Take(id)};
        item.Reset();
        if (e.name.empty() || e.id.empty()) continue;
        // Start's list also holds documents, web links and uninstallers: a launcher shows apps.
        if (EndsWithI(e.id, L".url") || EndsWithI(e.id, L".chm") || EndsWithI(e.id, L".txt") ||
            EndsWithI(e.id, L".pdf") || EndsWithI(e.id, L".htm") || EndsWithI(e.id, L".html") ||
            EndsWithI(e.id, L".rtf") || EndsWithI(e.id, L".log") || EndsWithI(e.id, L".ini") ||
            !_wcsnicmp(e.name.c_str(), L"Uninstall", 9))
            continue;
        e.lower = Lower(e.name);
        apps.push_back(std::move(e));
    }
    AddDesktopShortcuts(apps);
    std::sort(apps.begin(), apps.end(), [](const AppEntry& a, const AppEntry& b) {
        return CompareStringEx(LOCALE_NAME_USER_DEFAULT, LINGUISTIC_IGNORECASE, a.name.c_str(), -1, b.name.c_str(), -1,
                               nullptr, nullptr, 0) == CSTR_LESS_THAN;
    });
    apps.erase(std::unique(apps.begin(), apps.end(),
                           [](const AppEntry& a, const AppEntry& b) { return a.lower == b.lower && a.id == b.id; }),
               apps.end());
    {
        std::lock_guard g(m_lock);
        m_apps = std::move(apps);
        m_haveApps = true;
    }
    Post(kApps);
}

void LauncherData::DoRecent() {
    PWSTR dirRaw = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_Recent, 0, nullptr, &dirRaw))) return;
    const std::wstring dir = Take(dirRaw);
    struct Lnk {
        FILETIME t;
        std::wstring file;
    };
    std::vector<Lnk> links;
    WIN32_FIND_DATAW fd;
    HANDLE f = FindFirstFileW((dir + L"\\*.lnk").c_str(), &fd);
    if (f != INVALID_HANDLE_VALUE) {
        do links.push_back({fd.ftLastWriteTime, fd.cFileName});
        while (FindNextFileW(f, &fd));
        FindClose(f);
    }
    std::sort(links.begin(), links.end(), [](const Lnk& a, const Lnk& b) { return CompareFileTime(&a.t, &b.t) > 0; });

    std::vector<FileEntry> out;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) ||
        FAILED(link.As(&file)))
        return;
    for (size_t i = 0; i < links.size() && i < 60 && out.size() < kMaxRecent; ++i) {
        if (FAILED(file->Load((dir + L"\\" + links[i].file).c_str(), STGM_READ))) continue;
        wchar_t target[MAX_PATH * 2]{};
        if (FAILED(link->GetPath(target, ARRAYSIZE(target), nullptr, SLGP_RAWPATH)) || !target[0]) continue;
        wchar_t expanded[MAX_PATH * 2]{};
        ExpandEnvironmentStringsW(target, expanded, ARRAYSIZE(expanded));
        const DWORD attr = GetFileAttributesW(expanded);
        if (attr == INVALID_FILE_ATTRIBUTES || (attr & FILE_ATTRIBUTE_DIRECTORY)) continue;  // files only
        FileEntry e;
        e.path = expanded;
        e.name = PathFindFileNameW(expanded);
        e.folder = FolderOf(e.path);
        e.time = links[i].t;
        out.push_back(std::move(e));
    }
    {
        std::lock_guard g(m_lock);
        m_recent = std::move(out);
        m_haveRecent = true;
    }
    Post(kRecent);
}

void LauncherData::DoIcons(const Task& t) {
    std::vector<IconPixels> batch;
    auto flush = [&] {
        if (batch.empty()) return;
        {
            std::lock_guard g(m_lock);
            for (IconPixels& p : batch) m_icons.push_back(std::move(p));
        }
        batch.clear();
        Post(kIcons);
    };
    for (const std::wstring& key : t.keys) {
        {
            std::lock_guard g(m_lock);
            if (m_quit) return;
        }
        ComPtr<IShellItem> item;
        HRESULT hr;
        SIIGBF flags = SIIGBF_ICONONLY;
        if (!key.compare(0, 4, L"app:") && IsShortcutApp(key))
            hr = SHCreateItemFromParsingName(key.c_str() + 4, nullptr, IID_PPV_ARGS(&item));
        else if (!key.compare(0, 4, L"app:"))
            hr = SHCreateItemInKnownFolder(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, key.c_str() + 4, IID_PPV_ARGS(&item));
        else if (!key.compare(0, 4, L"pic:")) {
            hr = SHCreateItemFromParsingName(key.c_str() + 4, nullptr, IID_PPV_ARGS(&item));
            flags = SIIGBF_RESIZETOFIT;  // the photo itself
        } else
            hr = SHCreateItemFromParsingName(key.c_str(), nullptr, IID_PPV_ARGS(&item));
        IconPixels px;
        px.key = key;
        ComPtr<IShellItemImageFactory> factory;
        HBITMAP hbm = nullptr;
        if (SUCCEEDED(hr) && SUCCEEDED(item.As(&factory)) &&
            SUCCEEDED(factory->GetImage({static_cast<LONG>(t.px), static_cast<LONG>(t.px)}, flags, &hbm))) {
            BitmapToPixels(hbm, px);
            DeleteObject(hbm);
        }
        batch.push_back(std::move(px));  // empty pixels = "no icon", so it isn't asked for again
        if (batch.size() >= 12) flush();
    }
    flush();
}

void LauncherData::DoFiles(const Task& t) {
    std::vector<FileEntry> out;
    auto stale = [&] { return m_fileGen.load() != t.gen; };
    if (EverythingSearch(t.query, kMaxFiles, out)) {  // Everything running: whole-PC results in a few ms
        if (stale()) return;
        {
            std::lock_guard g(m_lock);
            m_files = std::move(out);
            m_filesGen = t.gen;
            m_haveFiles = true;
        }
        Post(kFiles);
        return;
    }
    out.clear();
    ComPtr<ISearchFolderItemFactory> sf;
    ComPtr<IConditionFactory2> cf;
    ComPtr<IShellItem> profile, results;
    ComPtr<IShellItemArray> scope;
    if (FAILED(CoCreateInstance(CLSID_SearchFolderItemFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&sf))) ||
        FAILED(CoCreateInstance(__uuidof(ConditionFactory), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&cf))) ||
        FAILED(SHGetKnownFolderItem(FOLDERID_Profile, KF_FLAG_DEFAULT, nullptr, IID_PPV_ARGS(&profile))) ||
        FAILED(SHCreateShellItemArrayFromShellItem(profile.Get(), IID_PPV_ARGS(&scope))))
        return;
    // Every word must start a word of the file name ("bud rep" finds "Budget report.xlsx").
    std::vector<ComPtr<ICondition>> leaves;
    size_t i = 0;
    while (i < t.query.size()) {
        while (i < t.query.size() && iswspace(t.query[i])) ++i;
        size_t j = i;
        while (j < t.query.size() && !iswspace(t.query[j])) ++j;
        if (j > i) {
            ComPtr<ICondition> c;
            if (SUCCEEDED(cf->CreateStringLeaf(kPkeyName, COP_WORD_STARTSWITH, t.query.substr(i, j - i).c_str(), nullptr,
                                               CONDITION_CREATION_DEFAULT, IID_PPV_ARGS(&c))))
                leaves.push_back(c);
        }
        i = j;
    }
    if (leaves.empty()) return;
    ComPtr<ICondition> cond = leaves[0];
    if (leaves.size() > 1) {
        std::vector<ICondition*> raw;
        for (auto& c : leaves) raw.push_back(c.Get());
        cond.Reset();
        if (FAILED(cf->CreateCompoundFromArray(CT_AND_CONDITION, raw.data(), static_cast<ULONG>(raw.size()),
                                               CONDITION_CREATION_DEFAULT, IID_PPV_ARGS(&cond))))
            return;
    }
    sf->SetDisplayName(L"GlassIsland");
    sf->SetScope(scope.Get());
    sf->SetCondition(cond.Get());
    SORTCOLUMN sort{kPkeyModified, SORT_DESCENDING};
    sf->SetSortColumns(1, &sort);
    ComPtr<IEnumShellItems> en;
    if (stale() || FAILED(sf->GetShellItem(IID_PPV_ARGS(&results))) ||
        FAILED(results->BindToHandler(nullptr, BHID_EnumItems, IID_PPV_ARGS(&en))))
        return;
    ComPtr<IShellItem> item;
    while (!stale() && out.size() < kMaxFiles && en->Next(1, &item, nullptr) == S_OK) {
        PWSTR path = nullptr, name = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            item->GetDisplayName(SIGDN_NORMALDISPLAY, &name);
            SFGAOF attr = 0;
            item->GetAttributes(SFGAO_FOLDER | SFGAO_STREAM, &attr);
            FileEntry e;
            e.path = Take(path);
            e.name = Take(name);
            e.folder = FolderOf(e.path);
            e.isDir = (attr & SFGAO_FOLDER) && !(attr & SFGAO_STREAM);
            if (!e.name.empty()) out.push_back(std::move(e));
        } else {
            CoTaskMemFree(path);
        }
        item.Reset();
    }
    if (stale()) return;
    {
        std::lock_guard g(m_lock);
        m_files = std::move(out);
        m_filesGen = t.gen;
        m_haveFiles = true;
    }
    Post(kFiles);
}

std::wstring LauncherData::UserPicturePath() {
    std::wstring path;
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return path;
    BYTE buf[256];
    DWORD len = 0;
    LPWSTR sid = nullptr;
    if (GetTokenInformation(token, TokenUser, buf, sizeof(buf), &len) &&
        ConvertSidToStringSidW(reinterpret_cast<TOKEN_USER*>(buf)->User.Sid, &sid)) {
        const std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\AccountPicture\\Users\\" + std::wstring(sid);
        wchar_t value[MAX_PATH * 2]{};
        DWORD cb = sizeof(value);
        if (RegGetValueW(HKEY_LOCAL_MACHINE, key.c_str(), L"Image192", RRF_RT_REG_SZ, nullptr, value, &cb) ==
                ERROR_SUCCESS &&
            GetFileAttributesW(value) != INVALID_FILE_ATTRIBUTES)
            path = value;
        LocalFree(sid);
    }
    CloseHandle(token);
    return path;
}
