#include "Installer.h"
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <string>
#include <vector>
#include <tlhelp32.h>
#include "Log.h"
#include "Startup.h"

namespace {
constexpr wchar_t kAppName[] = L"GlassIsland";
constexpr wchar_t kVersion[] = L"1.0.0";
constexpr wchar_t kUninstallKey[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\GlassIsland";
constexpr wchar_t kHostClass[] = L"GlassIsland.Host";
constexpr wchar_t kMutex[] = L"Local\\GlassIsland.SingleInstance";

std::wstring KnownFolder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::wstring out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, 0, nullptr, &p))) out = p;
    CoTaskMemFree(p);
    return out;
}

std::wstring InstallDir() { return KnownFolder(FOLDERID_LocalAppData) + L"\\Programs\\GlassIsland"; }
std::wstring InstalledExe() { return InstallDir() + L"\\GlassIsland.exe"; }
std::wstring ShortcutPath() { return KnownFolder(FOLDERID_Programs) + L"\\GlassIsland.lnk"; }

std::wstring SelfPath() {
    wchar_t buf[MAX_PATH * 2]{};
    GetModuleFileNameW(nullptr, buf, ARRAYSIZE(buf));
    return buf;
}

// Ask a running GlassIsland to quit and wait until it has (it holds the single-instance mutex).
// Every process running the installed copy: the app and its taskbar watchdog.
std::vector<HANDLE> InstalledProcesses() {
    std::vector<HANDLE> out;
    const std::wstring target = InstalledExe();
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{sizeof(pe)};
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == GetCurrentProcessId() || _wcsicmp(pe.szExeFile, L"GlassIsland.exe")) continue;
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE, FALSE, pe.th32ProcessID);
        if (!h) continue;
        wchar_t path[MAX_PATH * 2];
        DWORD n = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(h, 0, path, &n) && !_wcsicmp(path, target.c_str())) out.push_back(h);
        else CloseHandle(h);
    }
    CloseHandle(snap);
    return out;
}

void StopRunningInstance() {
    if (HWND host = FindWindowW(kHostClass, nullptr)) PostMessageW(host, Installer::kQuitMsg, 0, 0);
    for (int i = 0; i < 50; ++i) {
        HANDLE m = OpenMutexW(SYNCHRONIZE, FALSE, kMutex);
        if (!m) break;
        CloseHandle(m);
        Sleep(100);
    }
    // The watchdog lives a moment longer (it puts the Windows taskbar back): wait for it, and
    // for anything else still running the old file, so the copy below can replace it.
    for (HANDLE h : InstalledProcesses()) {
        if (WaitForSingleObject(h, 6000) == WAIT_TIMEOUT) {
            TerminateProcess(h, 0);
            WaitForSingleObject(h, 2000);
        }
        CloseHandle(h);
    }
}

bool CopyWithRetry(const std::wstring& from, const std::wstring& to) {
    for (int i = 0; i < 40; ++i) {  // up to ~10 s: antivirus scans or a slow exit can hold the file briefly
        if (CopyFileW(from.c_str(), to.c_str(), FALSE)) return true;
        const DWORD e = GetLastError();
        if (e != ERROR_SHARING_VIOLATION && e != ERROR_ACCESS_DENIED && e != ERROR_LOCK_VIOLATION) return false;
        Sleep(250);
    }
    return false;
}

bool CreateShortcut(const std::wstring& target, const std::wstring& lnk) {
    Microsoft::WRL::ComPtr<IShellLinkW> link;
    Microsoft::WRL::ComPtr<IPersistFile> file;
    if (FAILED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link)))) return false;
    link->SetPath(target.c_str());
    link->SetWorkingDirectory(InstallDir().c_str());
    link->SetDescription(L"Dynamic Island and liquid glass dock for Windows");
    link->SetIconLocation(target.c_str(), 0);
    return SUCCEEDED(link.As(&file)) && SUCCEEDED(file->Save(lnk.c_str(), TRUE));
}

void SetString(HKEY key, const wchar_t* name, const std::wstring& value) {
    RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()),
                   static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t)));
}

void SetDword(HKEY key, const wchar_t* name, DWORD value) {
    RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
}

int Install() {
    const std::wstring dir = InstallDir(), exe = InstalledExe();
    StopRunningInstance();
    SHCreateDirectoryExW(nullptr, dir.c_str(), nullptr);
    if (!CopyWithRetry(SelfPath(), exe)) {
        const std::wstring msg = L"Could not copy GlassIsland to\n" + dir + L"\n\nError " + std::to_wstring(GetLastError());
        MessageBoxW(nullptr, msg.c_str(), L"GlassIsland Setup", MB_ICONERROR);
        return 1;
    }
    CreateShortcut(exe, ShortcutPath());

    HKEY key = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kUninstallKey, 0, nullptr, 0, KEY_WRITE, nullptr, &key, nullptr) ==
        ERROR_SUCCESS) {
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        GetFileAttributesExW(exe.c_str(), GetFileExInfoStandard, &fa);
        SetString(key, L"DisplayName", kAppName);
        SetString(key, L"DisplayVersion", kVersion);
        SetString(key, L"Publisher", kAppName);
        SetString(key, L"DisplayIcon", exe);
        SetString(key, L"InstallLocation", dir);
        SetString(key, L"UninstallString", L"\"" + exe + L"\" --uninstall");
        SetDword(key, L"NoModify", 1);
        SetDword(key, L"NoRepair", 1);
        SetDword(key, L"EstimatedSize", fa.nFileSizeLow / 1024 + 1);
        RegCloseKey(key);
    }

    const bool wasEnabled = Startup::IsEnabled();
    if (wasEnabled ||
        MessageBoxW(nullptr, L"GlassIsland is installed.\n\nStart it automatically when you sign in to Windows?",
                    L"GlassIsland Setup", MB_YESNO | MB_ICONQUESTION) == IDYES)
        Startup::SetEnabled(true, exe.c_str());  // also repoints an old entry at the installed copy

    ShellExecuteW(nullptr, L"open", exe.c_str(), nullptr, dir.c_str(), SW_SHOWNORMAL);
    return 0;
}

int Uninstall() {
    if (MessageBoxW(nullptr, L"Remove GlassIsland from this PC?", L"Uninstall GlassIsland",
                    MB_YESNO | MB_ICONQUESTION) != IDYES)
        return 1;
    StopRunningInstance();
    Startup::SetEnabled(false);
    DeleteFileW(ShortcutPath().c_str());
    RegDeleteTreeW(HKEY_CURRENT_USER, kUninstallKey);

    const std::wstring data = KnownFolder(FOLDERID_RoamingAppData) + L"\\GlassIsland";
    if (MessageBoxW(nullptr, L"Also delete your GlassIsland settings?", L"Uninstall GlassIsland",
                    MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2) == IDYES) {
        DeleteFileW((data + L"\\settings.ini").c_str());
        DeleteFileW((data + L"\\log.txt").c_str());
        RemoveDirectoryW(data.c_str());
    }

    // A running exe can't delete itself: let a hidden cmd remove the folder once we have exited.
    const std::wstring dir = InstallDir();
    std::wstring self = SelfPath();
    if (_wcsnicmp(self.c_str(), dir.c_str(), dir.size()) == 0) {
        wchar_t sys[MAX_PATH]{};
        GetSystemDirectoryW(sys, MAX_PATH);
        std::wstring cmd = L"\"" + std::wstring(sys) + L"\\cmd.exe\" /c ping 127.0.0.1 -n 3 > nul & rmdir /s /q \"" +
                           dir + L"\"";
        STARTUPINFOW si{sizeof(si)};
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, sys, &si, &pi)) {
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }
    MessageBoxW(nullptr, L"GlassIsland was removed.", L"Uninstall GlassIsland", MB_ICONINFORMATION);
    return 0;
}
}  // namespace

bool Installer::HandleCommandLine(int& exitCode) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool uninstall = false;
    for (int i = 1; argv && i < argc; ++i) uninstall = uninstall || !_wcsicmp(argv[i], L"--uninstall");
    LocalFree(argv);

    std::wstring name = SelfPath();
    name = name.substr(name.find_last_of(L'\\') + 1);
    CharLowerBuffW(name.data(), static_cast<DWORD>(name.size()));
    const bool setup = name.find(L"setup") != std::wstring::npos;
    if (!uninstall && !setup) return false;

    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    exitCode = uninstall ? Uninstall() : Install();
    CoUninitialize();
    return true;
}
