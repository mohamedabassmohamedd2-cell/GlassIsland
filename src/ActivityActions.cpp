#include "ActivityActions.h"
#include <shellapi.h>
#include <shlobj.h>
#include <cwctype>
#include <cstring>

namespace {
bool HasUnsafePathSyntax(const std::wstring& p) {
    if (p.empty()) return true;
    for (wchar_t c : p) {
        if (c < 0x20 || c == L'"' || c == L'|' || c == L'<' || c == L'>' || c == L'*' || c == L'?') return true;
    }
    // Reject Win32 device / verbatim namespaces (\\.\, \\?\)
    if (p.size() >= 4 && (p[0] == L'\\' || p[0] == L'/') && (p[1] == L'\\' || p[1] == L'/') &&
        (p[2] == L'.' || p[2] == L'?') && (p[3] == L'\\' || p[3] == L'/'))
        return true;
    // Reject NTFS Alternate Data Streams: ':' is only valid as drive letter prefix "X:"
    for (size_t i = 0; i < p.size(); ++i) {
        if (p[i] == L':') {
            const bool driveColon = (i == 1) && ((p[0] >= L'A' && p[0] <= L'Z') || (p[0] >= L'a' && p[0] <= L'z'));
            if (!driveColon) return true;
        }
    }
    // Win32 canonicalization silently strips trailing spaces and dots, which can spoof extensions ("evil.exe.")
    const wchar_t back = p.back();
    if (back == L' ' || back == L'.' || back == L'\\' || back == L'/') return true;
    return false;
}

bool CanonicalPath(const std::wstring& raw, std::wstring& out) {
    if (raw.empty()) return false;
    for (wchar_t c : raw)
        if (c < 0x20 || c == L'"') return false;
    // Block NTFS Alternate Data Streams before querying Win32
    for (size_t i = 0; i < raw.size(); ++i) {
        if (raw[i] == L':') {
            const bool driveColon = (i == 1) && ((raw[0] >= L'A' && raw[0] <= L'Z') || (raw[0] >= L'a' && raw[0] <= L'z'));
            if (!driveColon) return false;
        }
    }
    const DWORD need = GetFullPathNameW(raw.c_str(), 0, nullptr, nullptr);
    if (!need || need > 32768) return false;
    std::wstring buf(need, L'\0');
    const DWORD len = GetFullPathNameW(raw.c_str(), need, buf.data(), nullptr);
    if (!len || len >= need) return false;
    buf.resize(len);
    out = std::move(buf);
    return true;
}
}  // namespace

namespace ActivityActions {

bool IsSafeDocumentPath(const std::wstring& path) {
    if (HasUnsafePathSyntax(path)) return false;
    const size_t slash = path.find_last_of(L"\\/");
    const size_t nameStart = slash == std::wstring::npos ? 0 : slash + 1;
    const size_t dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos || dot <= nameStart) return false;
    std::wstring ext = path.substr(dot);
    for (wchar_t& c : ext) c = static_cast<wchar_t>(towlower(c));

    static constexpr const wchar_t* kSafeExts[] = {
        L".txt",  L".log",  L".md",   L".json", L".csv",  L".tsv",  L".ini",  L".cfg",  L".toml", L".yaml", L".yml",
        L".pdf",  L".rtf",  L".ics",  L".docx", L".xlsx", L".pptx", L".odt",  L".ods",  L".odp",
        L".png",  L".jpg",  L".jpeg", L".gif",  L".bmp",  L".webp", L".ico",  L".tif",  L".tiff", L".avif", L".heic",
        L".mp3",  L".wav",  L".flac", L".ogg",  L".m4a",  L".aac",  L".mp4",  L".mkv",  L".webm", L".mov",  L".avi"
    };
    for (const wchar_t* safe : kSafeExts) {
        if (ext == safe) return true;
    }
    return false;
}

bool RevealInExplorer(const std::wstring& rawPath) {
    std::wstring full;
    if (!CanonicalPath(rawPath, full)) return false;
    if (GetFileAttributesW(full.c_str()) == INVALID_FILE_ATTRIBUTES) return false;
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(full.c_str());
    if (!pidl) return false;
    const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
    ILFree(pidl);
    return SUCCEEDED(hr);
}

void Execute(HWND clipboardOwner, bool trusted, const std::wstring& act) {
    if (act.empty()) return;
    if (act.rfind(L"copy:", 0) == 0) {
        const std::wstring t = act.substr(5);
        if (OpenClipboard(clipboardOwner)) {
            EmptyClipboard();
            if (HGLOBAL g = GlobalAlloc(GMEM_MOVEABLE, (t.size() + 1) * sizeof(wchar_t))) {
                if (void* p = GlobalLock(g)) {
                    memcpy(p, t.c_str(), (t.size() + 1) * sizeof(wchar_t));
                    GlobalUnlock(g);
                    if (!SetClipboardData(CF_UNICODETEXT, g)) GlobalFree(g);
                } else {
                    GlobalFree(g);
                }
            }
            CloseClipboard();
        }
        return;
    }
    if (act.rfind(L"focus:", 0) == 0) {
        struct Find {
            DWORD pid = 0;
            std::wstring title;
            HWND found = nullptr;
        } f;
        const std::wstring what = act.substr(6);
        if (what.rfind(L"pid:", 0) == 0) f.pid = static_cast<DWORD>(_wtoi(what.c_str() + 4));
        else if (what.rfind(L"title:", 0) == 0) f.title = what.substr(6);
        else return;
        for (wchar_t& c : f.title) c = static_cast<wchar_t>(towlower(c));
        if (!f.pid && f.title.empty()) return;
        EnumWindows([](HWND w, LPARAM lp) -> BOOL {
            auto* f = reinterpret_cast<Find*>(lp);
            if (!IsWindowVisible(w) || GetWindow(w, GW_OWNER)) return TRUE;
            if (f->pid) {
                DWORD p = 0;
                GetWindowThreadProcessId(w, &p);
                if (p != f->pid) return TRUE;
            } else {
                wchar_t t[512];
                GetWindowTextW(w, t, 512);
                std::wstring s = t;
                for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
                if (s.find(f->title) == std::wstring::npos) return TRUE;
            }
            f->found = w;
            return FALSE;
        }, reinterpret_cast<LPARAM>(&f));
        if (f.found) {
            if (IsIconic(f.found)) ShowWindowAsync(f.found, SW_RESTORE);
            if (!SetForegroundWindow(f.found)) SwitchToThisWindow(f.found, TRUE);
        }
        return;
    }
    if (act.rfind(L"reveal:", 0) == 0) {
        RevealInExplorer(act.substr(7));
        return;
    }
    if (act.rfind(L"open:", 0) == 0) {
        std::wstring full;
        if (trusted && CanonicalPath(act.substr(5), full) && GetFileAttributesW(full.c_str()) != INVALID_FILE_ATTRIBUTES)
            ShellExecuteW(nullptr, L"open", full.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (_wcsnicmp(act.c_str(), L"https://", 8) == 0 || _wcsnicmp(act.c_str(), L"http://", 7) == 0) {
        for (wchar_t c : act)
            if (c <= 0x20 || c == L'"') return;  // reject whitespace / quote injection in URLs
        ShellExecuteW(nullptr, L"open", act.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    std::wstring full;
    if (!CanonicalPath(act, full)) return;
    const DWORD attrs = GetFileAttributesW(full.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) return;
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
        ShellExecuteW(nullptr, L"open", full.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    // Untrusted files: only allowlisted passive document/media extensions open directly;
    // everything else (scripts, binaries, archives, shortcuts, unknown types) is safely revealed.
    if (!IsSafeDocumentPath(act) || !IsSafeDocumentPath(full)) {
        RevealInExplorer(full);
        return;
    }
    ShellExecuteW(nullptr, L"open", full.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
}

}  // namespace ActivityActions
