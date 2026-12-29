#include "ExplorerMenus.h"
#include <shlobj.h>
#include <cwchar>
#include "Log.h"

namespace {
bool Identify(HANDLE process, DWORD pid, std::wstring& out) {
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(process, &created, &exited, &kernel, &user)) return false;
    out = MenuHook::ExplorerIdentity(
        pid, (static_cast<uint64_t>(created.dwHighDateTime) << 32) | created.dwLowDateTime);
    return true;
}
}  // namespace

std::wstring ExplorerMenus::CurrentExplorer() {
    DWORD pid = 0;
    std::wstring id;
    if (HWND shell = GetShellWindow()) GetWindowThreadProcessId(shell, &pid);
    if (HANDLE p = pid ? OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid) : nullptr) {
        Identify(p, pid, id);
        CloseHandle(p);
    }
    return id;
}

// The library travels inside GlassIsland.exe and is written out under a name carrying its hash.
bool ExplorerMenus::Extract() {
    HRSRC res = FindResourceW(nullptr, L"MENUTAP", RT_RCDATA);
    HGLOBAL data = res ? LoadResource(nullptr, res) : nullptr;
    const void* bytes = data ? LockResource(data) : nullptr;
    const DWORD size = res ? SizeofResource(nullptr, res) : 0;
    if (!bytes || !size) return false;
    m_build = MenuHook::BuildId(bytes, size);

    PWSTR local = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) return false;
    std::wstring dir = std::wstring(local) + L"\\GlassIsland";
    CoTaskMemFree(local);
    CreateDirectoryW(dir.c_str(), nullptr);
    wchar_t name[48];
    swprintf_s(name, L"\\GlassIslandMenus-%08X.dll", m_build);
    m_path = dir + name;

    WIN32_FILE_ATTRIBUTE_DATA info{};
    if (GetFileAttributesExW(m_path.c_str(), GetFileExInfoStandard, &info) && info.nFileSizeLow == size) return true;
    HANDLE f = CreateFileW(m_path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) return false;
    DWORD written = 0;
    const bool ok = WriteFile(f, bytes, size, &written, nullptr) && written == size;
    CloseHandle(f);
    return ok;
}

bool ExplorerMenus::Start(HWND notify, UINT goneMsg, uint32_t accent, bool debug) {
    if (Running()) {  // already on: only the colour can change
        m_shared->accent = accent;
        return true;
    }
    DWORD pid = 0;
    HWND shell = GetShellWindow();
    const DWORD thread = shell ? GetWindowThreadProcessId(shell, &pid) : 0;
    if (!thread || !Extract()) return false;

    if (!m_map) {
        m_map = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(MenuHook::Shared), MenuHook::kMapName);
        if (m_map) m_shared = static_cast<MenuHook::Shared*>(MapViewOfFile(m_map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(MenuHook::Shared)));
    }
    if (!m_shared) return false;

    m_process = OpenProcess(SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!m_process || !Identify(m_process, pid, m_identity)) {
        Stop();
        return false;
    }
    m_shared->accent = accent;
    m_shared->debug = debug;
    m_shared->build = m_build;
    m_shared->ownerPid = GetCurrentProcessId();
    m_shared->status = MenuHook::kNone;
    m_shared->enabled = 1;

    m_library = LoadLibraryW(m_path.c_str());
    const auto proc = m_library ? reinterpret_cast<HOOKPROC>(GetProcAddress(m_library, MenuHook::kHookExport)) : nullptr;
    if (proc) m_hook = SetWindowsHookExW(WH_GETMESSAGE, proc, m_library, thread);
    if (!m_hook) {
        Log(L"Explorer menus: could not load the library (%lu)", GetLastError());
        Stop();
        return false;
    }
    m_notify = notify;
    m_goneMsg = goneMsg;
    if (!RegisterWaitForSingleObject(&m_wait, m_process, &OnExplorerExit, this, INFINITE, WT_EXECUTEONLYONCE)) {
        Stop();
        return false;
    }
    PostThreadMessageW(thread, RegisterWindowMessageW(MenuHook::kAttachMessage), 0, 0);
    return true;
}

void ExplorerMenus::FinishLoad() {
    if (!m_hook) return;
    UnhookWindowsHookEx(m_hook);
    m_hook = nullptr;
    // status stays 0 when this Explorer already had the library from earlier
    Log(L"Explorer menus: %s", m_shared && m_shared->status == MenuHook::kFailed ? L"the library could not attach" : L"on");
}

void ExplorerMenus::Stop() {
    if (m_shared) m_shared->enabled = 0;
    if (m_wait) UnregisterWaitEx(m_wait, INVALID_HANDLE_VALUE);
    if (m_hook) UnhookWindowsHookEx(m_hook);
    if (m_library) FreeLibrary(m_library);
    if (m_process) CloseHandle(m_process);
    m_wait = nullptr;
    m_hook = nullptr;
    m_library = nullptr;
    m_process = nullptr;
    m_identity.clear();
}

void CALLBACK ExplorerMenus::OnExplorerExit(void* self, BOOLEAN) {
    auto* me = static_cast<ExplorerMenus*>(self);
    PostMessageW(me->m_notify, me->m_goneMsg, 0, 0);
}
