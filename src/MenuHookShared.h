#pragma once
#include <cstdint>
#include <cwchar>
#include <string>

// What GlassIsland and the menu library inside Explorer (hook/MenuTap.cpp) agree on.
namespace MenuHook {
constexpr wchar_t kMapName[] = L"Local\\GlassIsland.Menus";
constexpr wchar_t kAttachMessage[] = L"GlassIsland.Menus.Attach";
constexpr char kHookExport[] = "GlassMenusHook";

enum Status : uint32_t { kNone = 0, kAttached = 1, kFailed = 2 };

struct Shared {
    volatile uint32_t enabled;   // 0: the library restores what it changed and does nothing else
    volatile uint32_t ownerPid;  // GlassIsland; when it is gone the library goes passive
    volatile uint32_t accent;    // 0xRRGGBB
    volatile uint32_t debug;     // log element types to menus-tap.log
    volatile uint32_t build;     // only the library file with this id styles (older ones stay quiet)
    volatile uint32_t status;    // Status, written by the library
};

// FNV-1a over the library's bytes: names the extracted file, so an update never fights a loaded one.
inline uint32_t BuildId(const void* data, size_t size) {
    const auto* p = static_cast<const unsigned char*>(data);
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < size; ++i) h = (h ^ p[i]) * 16777619u;
    return h;
}

// The Explorer process the library was put into, as written to settings.ini while it is in use.
inline std::wstring ExplorerIdentity(uint32_t pid, uint64_t startTime) {
    return std::to_wstring(pid) + L":" + std::to_wstring(startTime);
}

// GlassIsland starting with a leftover "armed" mark for another Explorer process means Explorer
// restarted (or the machine did) without a clean exit: the feature turns itself off.
inline bool ShouldAutoDisable(const std::wstring& armed, const std::wstring& current) {
    return !armed.empty() && armed != current;
}
}  // namespace MenuHook
