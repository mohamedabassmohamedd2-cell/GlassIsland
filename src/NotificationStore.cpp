#include "NotificationStore.h"
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Xml.Dom.h>
#include <map>
#include <type_traits>
#include <utility>
#include "Log.h"

using Microsoft::WRL::ComPtr;
namespace xml = winrt::Windows::Data::Xml::Dom;

namespace {
// The few SQLite calls we need, from Windows' own copy of SQLite.
struct Sqlite {
    using Open = int(__stdcall*)(const char*, void**, int, const char*);
    using Prepare = int(__stdcall*)(void*, const char*, int, void**, const char**);
    using Step = int(__stdcall*)(void*);
    using Int64 = long long(__stdcall*)(void*, int);
    using Blob = const void*(__stdcall*)(void*, int);
    using Bytes = int(__stdcall*)(void*, int);
    using Finalize = int(__stdcall*)(void*);
    using Close = int(__stdcall*)(void*);
    using Busy = int(__stdcall*)(void*, int);
    Open open = nullptr;
    Prepare prepare = nullptr;
    Step step = nullptr;
    Int64 int64 = nullptr;
    Blob blob = nullptr, text16 = nullptr;
    Bytes bytes = nullptr, bytes16 = nullptr;
    Finalize finalize = nullptr;
    Close close = nullptr;
    Busy busy = nullptr;

    bool Load() {
        HMODULE m = LoadLibraryExW(L"winsqlite3.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!m) return false;
        auto get = [m](auto& fn, const char* name) {
            fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(GetProcAddress(m, name));
            return fn != nullptr;
        };
        return get(open, "sqlite3_open_v2") && get(prepare, "sqlite3_prepare_v2") && get(step, "sqlite3_step") &&
               get(int64, "sqlite3_column_int64") && get(blob, "sqlite3_column_blob") &&
               get(text16, "sqlite3_column_text16") && get(bytes, "sqlite3_column_bytes") &&
               get(bytes16, "sqlite3_column_bytes16") && get(finalize, "sqlite3_finalize") &&
               get(close, "sqlite3_close") && get(busy, "sqlite3_busy_timeout");
    }
};
constexpr int kReadOnly = 0x1, kRow = 100;
Sqlite g_sql;

std::wstring Utf8ToWide(const char* s, int n) {
    if (n <= 0) return {};
    const int w = MultiByteToWideChar(CP_UTF8, 0, s, n, nullptr, 0);
    std::wstring out(w, L' ');
    MultiByteToWideChar(CP_UTF8, 0, s, n, out.data(), w);
    return out;
}

std::string WideToUtf8(const std::wstring& s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string out(n, ' ');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), n, nullptr, nullptr);
    return out;
}

std::wstring StoreFolder() {
    PWSTR local = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local)))
        dir = std::wstring(local) + L"\\Microsoft\\Windows\\Notifications";
    CoTaskMemFree(local);
    return dir;
}

// Title = first <text>, body = the rest, from the toast's XML.
bool ParsePayload(const std::wstring& payload, Toast& t) {
    try {
        xml::XmlDocument doc;
        doc.LoadXml(payload);
        const auto texts = doc.GetElementsByTagName(L"text");
        for (uint32_t i = 0; i < texts.Length(); ++i) {
            std::wstring s = texts.Item(i).InnerText().c_str();
            if (s.empty()) continue;
            if (t.title.empty()) t.title = s;
            else t.body += (t.body.empty() ? L"" : L"\n") + s;
        }
        return !t.title.empty();
    } catch (const winrt::hresult_error&) {
        return false;
    }
}

std::wstring AppDisplayName(const std::wstring& aumid) {
    ComPtr<IShellItem> item;
    PWSTR name = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, aumid.c_str(), IID_PPV_ARGS(&item))) &&
        SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &name)))
        out = name;
    CoTaskMemFree(name);
    return out;
}
}  // namespace

NotificationStore::~NotificationStore() { Stop(); }

void NotificationStore::Start(HWND notify, UINT msg) {
    if (m_thread.joinable()) return;
    m_notify = notify;
    m_msg = msg;
    m_quit = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread([this] { ThreadMain(); });
}

void NotificationStore::Stop() {
    if (!m_thread.joinable()) return;
    SetEvent(m_quit);
    m_thread.join();
    CloseHandle(m_quit);
    m_quit = nullptr;
}

std::vector<Toast> NotificationStore::Toasts() {
    std::lock_guard g(m_lock);
    return m_toasts;
}

std::vector<IconPixels> NotificationStore::TakeIcons() {
    std::lock_guard g(m_lock);
    return std::exchange(m_icons, {});
}

bool NotificationStore::Read(std::vector<Toast>& out) {
    static std::map<std::wstring, std::wstring> names;  // worker only: app id -> display name
    const std::string path = WideToUtf8(StoreFolder() + L"\\wpndatabase.db");
    void* db = nullptr;
    if (g_sql.open(path.c_str(), &db, kReadOnly, nullptr) != 0) {
        if (db) g_sql.close(db);
        return false;
    }
    g_sql.busy(db, 500);  // Windows may be mid-write
    const char* q =
        "SELECT n.Id, n.ArrivalTime, n.Payload, h.PrimaryId,"
        " (SELECT a.AssetValue FROM HandlerAssets a WHERE a.HandlerId = h.RecordId AND a.AssetKey = 'DisplayName')"
        " FROM Notification n JOIN NotificationHandler h ON h.RecordId = n.HandlerId"
        " WHERE n.Type = 'toast' ORDER BY n.ArrivalTime DESC LIMIT 60";
    void* st = nullptr;
    bool ok = g_sql.prepare(db, q, -1, &st, nullptr) == 0;
    while (ok && g_sql.step(st) == kRow) {
        Toast t;
        t.id = g_sql.int64(st, 0);
        t.arrival = static_cast<uint64_t>(g_sql.int64(st, 1));
        const std::wstring payload =
            Utf8ToWide(static_cast<const char*>(g_sql.blob(st, 2)), g_sql.bytes(st, 2));
        if (auto s = static_cast<const wchar_t*>(g_sql.text16(st, 3))) t.aumid.assign(s, g_sql.bytes16(st, 3) / 2);
        if (auto s = static_cast<const wchar_t*>(g_sql.text16(st, 4))) t.app.assign(s, g_sql.bytes16(st, 4) / 2);
        if (!ParsePayload(payload, t)) continue;
        if (t.aumid.rfind(L"Windows.SystemToast.", 0) == 0) t.app = L"Windows";  // energy saver, devices, ...
        if (t.app.empty() || t.app.find(L"ms-resource:") == 0) {
            auto it = names.find(t.aumid);
            if (it == names.end()) it = names.emplace(t.aumid, AppDisplayName(t.aumid)).first;
            t.app = it->second.empty() ? t.aumid : it->second;
        }
        out.push_back(std::move(t));
    }
    if (st) g_sql.finalize(st);
    g_sql.close(db);
    return ok;
}

void NotificationStore::ThreadMain() {
    winrt::init_apartment(winrt::apartment_type::single_threaded);
    if (!g_sql.open && !g_sql.Load()) {
        Log(L"Notifications: winsqlite3 unavailable");
        m_available = false;
        PostMessageW(m_notify, m_msg, 0, 0);
        winrt::uninit_apartment();
        return;
    }
    HANDLE change = FindFirstChangeNotificationW(StoreFolder().c_str(), FALSE,
                                                 FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_SIZE);
    for (;;) {
        std::vector<Toast> toasts;
        if (!Read(toasts)) {
            Log(L"Notifications: store not readable");
            m_available = false;
        } else {
            m_available = true;
        }
        // icons for apps we have not rendered yet
        std::vector<IconPixels> icons;
        for (const Toast& t : toasts) {
            if (!m_iconDone.insert(t.aumid).second) continue;
            IconPixels px;
            px.key = t.aumid;
            ComPtr<IShellItem> item;
            ComPtr<IShellItemImageFactory> factory;
            HBITMAP hbm = nullptr;
            if (SUCCEEDED(SHCreateItemInKnownFolder(FOLDERID_AppsFolder, KF_FLAG_DEFAULT, t.aumid.c_str(), IID_PPV_ARGS(&item))) &&
                SUCCEEDED(item.As(&factory)) && SUCCEEDED(factory->GetImage({48, 48}, SIIGBF_ICONONLY, &hbm))) {
                BitmapToPixels(hbm, px);
                DeleteObject(hbm);
            }
            icons.push_back(std::move(px));
        }
        {
            std::lock_guard g(m_lock);
            m_toasts = std::move(toasts);
            for (IconPixels& p : icons) m_icons.push_back(std::move(p));
        }
        PostMessageW(m_notify, m_msg, 0, 0);

        HANDLE wait[2] = {m_quit, change};
        const DWORD n = change != INVALID_HANDLE_VALUE ? 2 : 1;
        const DWORD w = WaitForMultipleObjects(n, wait, FALSE, INFINITE);
        if (w != WAIT_OBJECT_0 + 1) break;
        // writes come in bursts (db, wal, shm): settle, then read once
        while (WaitForSingleObject(m_quit, 300) == WAIT_TIMEOUT) {
            FindNextChangeNotification(change);
            if (WaitForSingleObject(change, 0) != WAIT_OBJECT_0) break;
        }
        if (WaitForSingleObject(m_quit, 0) == WAIT_OBJECT_0) break;
        FindNextChangeNotification(change);
    }
    if (change != INVALID_HANDLE_VALUE) FindCloseChangeNotification(change);
    winrt::uninit_apartment();
}
