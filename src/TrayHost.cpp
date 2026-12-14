#include "TrayHost.h"
#include <shellapi.h>
#include <algorithm>
#include "Log.h"
#include "Shell.h"

namespace {
constexpr wchar_t kTrayClass[] = L"Shell_TrayWnd";
constexpr UINT_PTR kTimerTopmost = 1;

// Shell_NotifyIcon sends NOTIFYICONDATA in a fixed 32-bit layout (handles as DWORD)
// so 32- and 64-bit apps talk to the same tray.
#pragma pack(push, 4)
struct NotifyIconData32 {
    DWORD cbSize;
    DWORD hWnd;
    DWORD uID;
    DWORD uFlags;
    DWORD uCallbackMessage;
    DWORD hIcon;
    WCHAR szTip[128];
    DWORD dwState;
    DWORD dwStateMask;
    WCHAR szInfo[256];
    DWORD uVersion;  // union with uTimeout
    WCHAR szInfoTitle[64];
    DWORD dwInfoFlags;
    GUID guidItem;
    DWORD hBalloonIcon;
};
struct ShellTrayData {
    DWORD signature;  // 0x34753423
    DWORD message;    // NIM_*
    NotifyIconData32 nid;
};
#pragma pack(pop)

bool SameIcon(const TrayIcon& t, HWND hwnd, UINT id, const GUID& guid, bool useGuid) {
    if (useGuid) return IsEqualGUID(t.guid, guid) != FALSE;
    return t.hwnd == hwnd && t.id == id;
}
}  // namespace

TrayHost::~TrayHost() { Stop(); }

bool TrayHost::Start(HWND notify, UINT changedMsg) {
    if (IsRunning()) return true;
    m_notify = notify;
    m_msg = changedMsg;
    HANDLE ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    m_thread = std::thread([this, ready] { ThreadMain(ready); });
    WaitForSingleObject(ready, 3000);
    CloseHandle(ready);
    if (!m_hwnd) {
        Stop();
        return false;
    }
    // Every app re-adds its icons when it hears this (it's what Explorer broadcasts after a restart).
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
    return true;
}

void TrayHost::Stop() {
    if (!m_thread.joinable()) return;
    PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    m_thread.join();
    m_hwnd = nullptr;
    {
        std::lock_guard g(m_lock);
        for (auto& t : m_icons)
            if (t.icon) DestroyIcon(t.icon);
        m_icons.clear();
    }
    // Hand the icons back to Explorer.
    SendNotifyMessageW(HWND_BROADCAST, RegisterWindowMessageW(L"TaskbarCreated"), 0, 0);
}

void TrayHost::ThreadMain(HANDLE ready) {
    SetThreadDescription(GetCurrentThread(), L"GlassIsland tray host");
    m_threadId = GetCurrentThreadId();
    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &TrayHost::WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = kTrayClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_TOPMOST, kTrayClass, L"", WS_POPUP, 0, 0, 0, 0, nullptr,
                             nullptr, wc.hInstance, this);
    if (m_hwnd) {
        // Let apps of other integrity levels reach us, like they reach Explorer's tray.
        ChangeWindowMessageFilterEx(m_hwnd, WM_COPYDATA, MSGFLT_ALLOW, nullptr);
        SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
        SetTimer(m_hwnd, kTimerTopmost, 3000, nullptr);
    }
    SetEvent(ready);
    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (m_hwnd) DestroyWindow(m_hwnd);
    UnregisterClassW(kTrayClass, wc.hInstance);
}

LRESULT CALLBACK TrayHost::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE)
        SetWindowLongPtrW(hwnd, GWLP_USERDATA,
                          reinterpret_cast<LONG_PTR>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams));
    auto* self = reinterpret_cast<TrayHost*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        if (msg == WM_COPYDATA) return self->OnCopyData(reinterpret_cast<HWND>(wp), reinterpret_cast<COPYDATASTRUCT*>(lp));
        if (msg == WM_TIMER && wp == kTimerTopmost) {
            // Stay the Shell_TrayWnd that FindWindow returns (first in z-order). Cheap check, rare fix.
            if (FindWindowW(kTrayClass, nullptr) != hwnd)
                SetWindowPos(hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
            // Drop icons of apps that died without removing them.
            bool pruned = false;
            {
                std::lock_guard g(self->m_lock);
                for (auto it = self->m_icons.begin(); it != self->m_icons.end();)
                    if (!IsWindow(it->hwnd)) {
                        if (it->icon) DestroyIcon(it->icon);
                        it = self->m_icons.erase(it);
                        pruned = true;
                    } else {
                        ++it;
                    }
            }
            if (pruned) self->Changed();
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT TrayHost::OnCopyData(HWND from, const COPYDATASTRUCT* cds) {
    if (!cds) return FALSE;
    if (cds->dwData != 1 || cds->cbData < sizeof(DWORD) * 2 + offsetof(NotifyIconData32, szTip)) {
        // 0 = SHAppBarMessage, 3 = Shell_NotifyIconGetRect, ...: Explorer handles those.
        if (cds->dwData == 3) return 0;  // "position unknown": apps fall back to the cursor
        HWND explorer = TaskbarShell::ExplorerTray();
        DWORD_PTR result = 0;
        if (explorer)
            SendMessageTimeoutW(explorer, WM_COPYDATA, reinterpret_cast<WPARAM>(from), reinterpret_cast<LPARAM>(cds),
                                SMTO_ABORTIFHUNG, 3000, &result);
        return static_cast<LRESULT>(result);
    }

    ShellTrayData data{};
    memcpy(&data, cds->lpData, std::min<size_t>(cds->cbData, sizeof(data)));
    if (data.signature != 0x34753423) return FALSE;
    const NotifyIconData32& n = data.nid;
    HWND hwnd = reinterpret_cast<HWND>(static_cast<UINT_PTR>(n.hWnd));
    const bool useGuid = (n.uFlags & NIF_GUID) != 0;

    bool changed = false;
    LRESULT result = TRUE;
    {
        std::lock_guard g(m_lock);
        auto it = std::find_if(m_icons.begin(), m_icons.end(),
                               [&](const TrayIcon& t) { return SameIcon(t, hwnd, n.uID, n.guidItem, useGuid); });
        switch (data.message) {
        case NIM_ADD:
        case NIM_MODIFY: {
            if (data.message == NIM_MODIFY && it == m_icons.end()) {
                result = FALSE;  // unknown icon: the app will NIM_ADD it
                break;
            }
            if (it == m_icons.end()) {
                m_icons.push_back({});
                it = m_icons.end() - 1;
                it->hwnd = hwnd;
                it->id = n.uID;
                if (useGuid) it->guid = n.guidItem;
            }
            if (hwnd) it->hwnd = hwnd;
            if (n.uFlags & NIF_MESSAGE) it->callback = n.uCallbackMessage;
            if (n.uFlags & NIF_ICON) {
                if (it->icon) DestroyIcon(it->icon);
                it->icon = n.hIcon ? CopyIcon(reinterpret_cast<HICON>(static_cast<UINT_PTR>(n.hIcon))) : nullptr;
                it->serial = ++m_serial;
            }
            if (n.uFlags & NIF_TIP) it->tip.assign(n.szTip, wcsnlen(n.szTip, 128));
            if (n.uFlags & NIF_STATE)
                it->hidden = ((n.dwState & n.dwStateMask) & NIS_HIDDEN) != 0;
            changed = true;
            break;
        }
        case NIM_DELETE:
            if (it == m_icons.end()) {
                result = FALSE;
                break;
            }
            if (it->icon) DestroyIcon(it->icon);
            m_icons.erase(it);
            changed = true;
            break;
        case NIM_SETVERSION:
            if (it != m_icons.end()) it->version = n.uVersion;
            break;
        default:  // NIM_SETFOCUS
            break;
        }
    }
    if (changed) Changed();
    return result;
}

void TrayHost::Changed() {
    if (!m_posted.exchange(true)) PostMessageW(m_notify, m_msg, 0, 0);  // coalesce bursts
}

std::vector<TrayIcon> TrayHost::Snapshot() {
    m_posted = false;
    std::lock_guard g(m_lock);
    std::vector<TrayIcon> out;
    for (const auto& t : m_icons)
        if (!t.hidden && t.icon && IsWindow(t.hwnd)) {
            out.push_back(t);
            out.back().icon = CopyIcon(t.icon);
        }
    return out;
}

void TrayHost::Click(const TrayIcon& t, bool right, bool dbl, POINT pt) {
    if (!IsWindow(t.hwnd) || !t.callback) return;
    DWORD pid = 0;
    GetWindowThreadProcessId(t.hwnd, &pid);
    AllowSetForegroundWindow(pid);  // so the app can show its window / menu in front
    auto send = [&](UINT m) {
        if (t.version >= NOTIFYICON_VERSION_4)
            SendNotifyMessageW(t.hwnd, t.callback, MAKEWPARAM(pt.x, pt.y), MAKELPARAM(m, t.id));
        else
            SendNotifyMessageW(t.hwnd, t.callback, t.id, m);
    };
    if (right) {
        send(WM_RBUTTONDOWN);
        send(WM_RBUTTONUP);
        if (t.version >= NOTIFYICON_VERSION_4) send(WM_CONTEXTMENU);
    } else if (dbl) {
        send(WM_LBUTTONDBLCLK);
        send(WM_LBUTTONUP);
    } else {
        send(WM_LBUTTONDOWN);
        send(WM_LBUTTONUP);
        if (t.version >= NOTIFYICON_VERSION_4) send(NIN_SELECT);
    }
}
