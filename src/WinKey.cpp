#include "WinKey.h"
#include "Log.h"
#include <atomic>

namespace {
constexpr ULONG_PTR kMarker = 0x47495331;  // 'GIS1': our own injected keys
constexpr WORD kMaskKey = 0xE8;            // unassigned virtual key
HWND g_notify = nullptr;
UINT g_msg = 0;
HHOOK g_hook = nullptr;
volatile DWORD g_lastKey = 0;  // "is the user typing?" for quiet mode
DWORD g_winDown = 0;   // VK_LWIN / VK_RWIN while held
bool g_chord = false;  // another key went down while Win was held
bool g_swallowed = false;  // we ate a Win+<key> chord: Win's release must be masked too
DWORD g_eatKey = 0;        // swallow the key-up (A / N) that belongs to our Win+A / Win+N
std::atomic<bool> g_optTap{true}, g_optA{false}, g_optN{false};

bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

void InjectMaskedRelease(WORD winVk) {
    INPUT in[3]{};
    for (INPUT& i : in) {
        i.type = INPUT_KEYBOARD;
        i.ki.dwExtraInfo = kMarker;
    }
    in[0].ki.wVk = kMaskKey;
    in[1].ki.wVk = kMaskKey;
    in[1].ki.dwFlags = KEYEVENTF_KEYUP;
    in[2].ki.wVk = winVk;
    in[2].ki.dwFlags = KEYEVENTF_KEYUP | KEYEVENTF_EXTENDEDKEY;
    SendInput(3, in, sizeof(INPUT));
}

LRESULT CALLBACK HookProc(int code, WPARAM wp, LPARAM lp) {
    if (code != HC_ACTION) return CallNextHookEx(g_hook, code, wp, lp);
    const auto* k = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lp);
    // Only our own synthetic keys pass straight through. Other software's are handled like
    // real ones: a lone Win tap from the touch keyboard, a vendor hotkey tool or a key remapper
    // used to slip past and open the real Start menu.
    if (k->dwExtraInfo == kMarker) return CallNextHookEx(g_hook, code, wp, lp);

    const bool down = wp == WM_KEYDOWN || wp == WM_SYSKEYDOWN;
    const DWORD vk = k->vkCode;
    if (down) g_lastKey = GetTickCount();
    const bool isWin = vk == VK_LWIN || vk == VK_RWIN;

    if (down) {
        if (isWin) {
            if (!g_winDown) {
                g_winDown = vk;
                // Ctrl/Alt/Shift already held: it's a chord (e.g. Ctrl+Win+D), not a tap.
                g_chord = Down(VK_CONTROL) || Down(VK_MENU) || Down(VK_SHIFT);
            }
        } else if (g_winDown) {
            g_chord = true;
            const bool ours = (vk == 'A' && g_optA) || (vk == 'N' && g_optN);
            if (ours && !Down(VK_CONTROL) && !Down(VK_MENU) && !Down(VK_SHIFT)) {
                if (g_eatKey != vk)  // not on auto-repeat
                    PostMessageW(g_notify, g_msg, vk == 'A' ? WinKeyHook::kWinA : WinKeyHook::kWinN, 0);
                g_eatKey = vk;
                g_swallowed = true;
                return 1;  // Win+A / Win+N: our control / notification center instead of Windows'
            }
        } else if (g_optTap && vk == VK_ESCAPE && Down(VK_CONTROL) && !Down(VK_MENU) && !Down(VK_SHIFT)) {
            PostMessageW(g_notify, g_msg, WinKeyHook::kCtrlEsc, 0);
            return 1;  // Ctrl+Esc: our launcher instead of Start
        }
    } else if (g_eatKey && vk == g_eatKey) {
        g_eatKey = 0;
        return 1;
    } else if (isWin && g_winDown) {
        const bool tap = !g_chord && vk == g_winDown && g_optTap;
        const bool swallowed = g_swallowed;
        g_winDown = 0;
        g_chord = false;
        g_swallowed = false;
        if (swallowed) {  // Windows saw Win alone: mask it so Start stays shut
            InjectMaskedRelease(static_cast<WORD>(vk));
            return 1;
        }
        if (tap) {
            InjectMaskedRelease(static_cast<WORD>(vk));
            PostMessageW(g_notify, g_msg, WinKeyHook::kWinTap, 0);
            return 1;  // the injected release replaces this one
        }
    }
    return CallNextHookEx(g_hook, code, wp, lp);
}
}  // namespace

void WinKeyHook::SetOptions(bool winTap, bool winA, bool winN) {
    g_optTap = winTap;
    g_optA = winA;
    g_optN = winN;
}

DWORD WinKeyHook::LastKeyTick() { return g_lastKey; }

bool WinKeyHook::Start(HWND notify, UINT msg) {
    if (IsRunning()) return true;
    g_notify = notify;
    g_msg = msg;
    m_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread([this] { ThreadMain(); });
    WaitForSingleObject(m_ready, 2000);
    CloseHandle(m_ready);
    m_ready = nullptr;
    if (!g_hook) {
        Stop();
        Log(L"Win key hook unavailable");
        return false;
    }
    return true;
}

void WinKeyHook::Stop() {
    if (!m_thread.joinable()) return;
    PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    m_thread.join();
    m_threadId = 0;
}

void WinKeyHook::ThreadMain() {
    m_threadId = GetCurrentThreadId();
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);  // keyboard must never lag
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);  // create the queue before anyone posts to it
    g_hook = SetWindowsHookExW(WH_KEYBOARD_LL, &HookProc, GetModuleHandleW(nullptr), 0);
    SetEvent(m_ready);
    if (!g_hook) return;
    // Windows silently drops a low-level hook that once answered too slowly (a stalled PC,
    // waking from sleep) and never says so; from then on every Win tap opened the real Start.
    // So re-install it now and then while no key is held: cheap, and it heals itself.
    DWORD lastInstall = GetTickCount();
    for (;;) {
        const DWORD r = MsgWaitForMultipleObjects(0, nullptr, FALSE, 15000, QS_ALLINPUT);
        bool quit = false;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) quit = true;
            DispatchMessageW(&msg);
        }
        if (quit) break;
        if ((r == WAIT_TIMEOUT || GetTickCount() - lastInstall > 15000) && !g_winDown && !g_eatKey) {
            if (HHOOK fresh = SetWindowsHookExW(WH_KEYBOARD_LL, &HookProc, GetModuleHandleW(nullptr), 0)) {
                HHOOK old = g_hook;
                g_hook = fresh;  // new hook first, then drop the old: never a moment without one
                UnhookWindowsHookEx(old);
            }
            lastInstall = GetTickCount();
        }
    }
    UnhookWindowsHookEx(g_hook);
    g_hook = nullptr;
    g_winDown = 0;
}
