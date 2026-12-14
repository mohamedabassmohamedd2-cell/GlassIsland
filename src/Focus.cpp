#include "Extras.h"

// Windows' Do Not Disturb / Focus assist is the shell's "quiet hours" profile, published as the
// WNF state WNF_SHEL_QUIETHOURS_ACTIVE_PROFILE_CHANGED (0 = off, 1 = priority only, 2 = alarms
// only). ntdll's WNF calls are not in the SDK, so they are looked up at run time; if anything is
// missing, Focus is simply GlassIsland's own (it still silences the island).
namespace {
struct WnfName {
    ULONG data[2];
};
constexpr WnfName kQuietHours{{0xA3BF1C75, 0x0D83063E}};
using QueryFn = LONG(NTAPI*)(const WnfName*, const void*, const void*, ULONG*, void*, ULONG*);
using UpdateFn = LONG(NTAPI*)(const WnfName*, const void*, ULONG, const void*, const void*, ULONG, ULONG);
QueryFn g_query = nullptr;
UpdateFn g_update = nullptr;
bool g_init = false;

void Init() {
    if (g_init) return;
    g_init = true;
    if (HMODULE nt = GetModuleHandleW(L"ntdll.dll")) {
        g_query = reinterpret_cast<QueryFn>(GetProcAddress(nt, "NtQueryWnfStateData"));
        g_update = reinterpret_cast<UpdateFn>(GetProcAddress(nt, "NtUpdateWnfStateData"));
    }
}

bool Read(DWORD& profile) {
    Init();
    if (!g_query) return false;
    ULONG stamp = 0, size = sizeof(profile);
    profile = 0;
    return g_query(&kQuietHours, nullptr, nullptr, &stamp, &profile, &size) >= 0;
}
}  // namespace

bool Focus::Available() {
    DWORD p;
    return Read(p);
}

bool Focus::IsOn() {
    DWORD p = 0;
    return Read(p) && p != 0;
}

bool Focus::Set(bool on) {
    Init();
    if (!g_update) return false;
    const DWORD v = on ? 1 : 0;  // "priority only": important people and alarms still get through
    if (g_update(&kQuietHours, &v, sizeof(v), nullptr, nullptr, 0, 0) < 0) return false;
    return IsOn() == on;
}
