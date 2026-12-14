#include "QuickLook.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <algorithm>
#include <thread>
#include "BackgroundTasks.h"

namespace {
bool IsText(const std::wstring& path) {
    static const wchar_t* kExt[] = {L".txt", L".md", L".log", L".json", L".xml", L".csv", L".ini", L".cfg", L".yaml",
                                    L".yml", L".toml", L".c", L".cpp", L".h", L".hpp", L".cs", L".java", L".py",
                                    L".js", L".ts", L".tsx", L".jsx", L".css", L".html", L".htm", L".ps1", L".bat",
                                    L".cmd", L".sh", L".go", L".rs", L".kt", L".swift", L".sql", L".hlsl", L".cmake"};
    const wchar_t* ext = PathFindExtensionW(path.c_str());
    for (const wchar_t* e : kExt)
        if (!_wcsicmp(ext, e)) return true;
    return false;
}

std::wstring Size(ULONGLONG b) {
    wchar_t s[32];
    StrFormatByteSizeW(static_cast<LONGLONG>(b), s, 32);
    return s;
}

void ReadText(QuickLookContent& q) {
    HANDLE f = CreateFileW(q.path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return;
    std::vector<char> buf(64 * 1024);
    DWORD got = 0;
    ReadFile(f, buf.data(), static_cast<DWORD>(buf.size()), &got, nullptr);
    CloseHandle(f);
    buf.resize(got);
    std::wstring text;
    if (got >= 2 && static_cast<BYTE>(buf[0]) == 0xFF && static_cast<BYTE>(buf[1]) == 0xFE) {  // UTF-16 LE
        text.assign(reinterpret_cast<const wchar_t*>(buf.data() + 2), (got - 2) / 2);
    } else {
        size_t skip = got >= 3 && static_cast<BYTE>(buf[0]) == 0xEF && static_cast<BYTE>(buf[1]) == 0xBB ? 3 : 0;
        const int n = MultiByteToWideChar(CP_UTF8, 0, buf.data() + skip, static_cast<int>(got - skip), nullptr, 0);
        text.resize(n);
        MultiByteToWideChar(CP_UTF8, 0, buf.data() + skip, static_cast<int>(got - skip), text.data(), n);
    }
    std::wstring line;
    for (wchar_t c : text) {
        if (q.lines.size() >= 24) break;
        if (c == L'\n') {
            q.lines.push_back(line);
            line.clear();
        } else if (c == L'\t') {
            line += L"    ";
        } else if (c != L'\r' && line.size() < 160) {
            line += c < 32 ? L' ' : c;  // no control characters
        }
    }
    if (q.lines.size() < 24 && !line.empty()) q.lines.push_back(line);
}

void ReadThumbnail(QuickLookContent& q) {
    IShellItemImageFactory* factory = nullptr;
    if (FAILED(SHCreateItemFromParsingName(q.path.c_str(), nullptr, IID_PPV_ARGS(&factory)))) return;
    HBITMAP hbm = nullptr;
    // a real thumbnail (photo, video frame, PDF page) when a handler exists, else the big icon
    if (FAILED(factory->GetImage({512, 512}, SIIGBF_BIGGERSIZEOK, &hbm)) || !hbm) {
        factory->Release();
        return;
    }
    factory->Release();
    BITMAP bm{};
    GetObjectW(hbm, sizeof(bm), &bm);
    if (bm.bmWidth > 0 && bm.bmHeight > 0) {
        BITMAPINFO bi{};
        bi.bmiHeader = {sizeof(BITMAPINFOHEADER), bm.bmWidth, -bm.bmHeight, 1, 32, BI_RGB};
        q.w = static_cast<UINT>(bm.bmWidth);
        q.h = static_cast<UINT>(bm.bmHeight);
        q.px.resize(static_cast<size_t>(q.w) * q.h * 4);
        HDC dc = GetDC(nullptr);
        const int rows = GetDIBits(dc, hbm, 0, q.h, q.px.data(), &bi, DIB_RGB_COLORS);
        ReleaseDC(nullptr, dc);
        if (rows <= 0) {
            q.px.clear();
            q.w = q.h = 0;
        } else {
            bool anyAlpha = false;
            for (size_t i = 3; i < q.px.size() && !anyAlpha; i += 4) anyAlpha = q.px[i] != 0;
            if (!anyAlpha)  // photo thumbnails come back with alpha = 0: they're opaque
                for (size_t i = 3; i < q.px.size(); i += 4) q.px[i] = 255;
        }
    }
    DeleteObject(hbm);
}
}  // namespace

void QuickLook::LoadAsync(HWND hwnd, UINT msg, const std::wstring& path, UINT gen) {
    BackgroundTasks::Start(L"quick look", [hwnd, msg, path, gen] {
        CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);  // shell thumbnail handlers want an STA
        auto* q = new QuickLookContent;
        q->path = path;
        q->gen = gen;
        const size_t slash = path.find_last_of(L"\\/");
        q->name = slash == std::wstring::npos ? path : path.substr(slash + 1);
        if (q->name.empty()) q->name = path;  // a drive root

        SHFILEINFOW sfi{};
        SHGetFileInfoW(path.c_str(), 0, &sfi, sizeof(sfi), SHGFI_TYPENAME);
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        std::wstring info = sfi.szTypeName;
        if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) {
            const bool dir = (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
            if (!dir) info += L"  \u00B7  " + Size((static_cast<ULONGLONG>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow);
            SYSTEMTIME utc, local;
            FileTimeToSystemTime(&fa.ftLastWriteTime, &utc);
            SystemTimeToTzSpecificLocalTime(nullptr, &utc, &local);
            wchar_t d[64]{}, t[32]{};
            GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, DATE_LONGDATE, &local, nullptr, d, 64, nullptr);
            GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &local, nullptr, t, 32);
            info += std::wstring(L"  \u00B7  Modified ") + d + L", " + t;
            if (!dir && IsText(path)) ReadText(*q);
        }
        q->info = info;
        if (q->lines.empty()) ReadThumbnail(*q);
        CoUninitialize();
        if (!BackgroundTasks::Post(hwnd, msg, gen, reinterpret_cast<LPARAM>(q))) delete q;  // window gone
    });
}
