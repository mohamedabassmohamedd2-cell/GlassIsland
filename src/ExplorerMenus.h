#pragma once
#include <windows.h>
#include <cstdint>
#include <string>
#include "MenuHookShared.h"

// GlassIsland's side of the restyled Explorer menus: puts the library (hook/MenuTap.cpp) into
// Explorer, switches it on and off, and notices when that Explorer process goes away.
class ExplorerMenus {
public:
    ~ExplorerMenus() { Stop(); }

    // Explorer as it is now; empty when there is no desktop yet.
    static std::wstring CurrentExplorer();

    // Turns the look on, loading the library first if this Explorer doesn't have it.
    // goneMsg is posted to notify when that Explorer process ends.
    bool Start(HWND notify, UINT goneMsg, uint32_t accent, bool debug);
    void Stop();       // back to stock; the library stays loaded but idle
    void FinishLoad(); // call a few seconds after Start: removes the loading hook
    bool Running() const { return m_wait != nullptr; }
    const std::wstring& Explorer() const { return m_identity; }

private:
    static void CALLBACK OnExplorerExit(void* self, BOOLEAN);
    bool Extract();

    HANDLE m_map = nullptr, m_process = nullptr, m_wait = nullptr;
    MenuHook::Shared* m_shared = nullptr;
    HHOOK m_hook = nullptr;
    HMODULE m_library = nullptr;
    std::wstring m_path, m_identity;
    uint32_t m_build = 0;
    HWND m_notify = nullptr;
    UINT m_goneMsg = 0;
};
