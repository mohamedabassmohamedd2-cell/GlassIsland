#include "TaskbarClicks.h"
#include "BackgroundTasks.h"
#include "Log.h"

#include <uiautomation.h>
#include <wrl/client.h>
#include <algorithm>
#include <atomic>

using Microsoft::WRL::ComPtr;

namespace TaskbarButtons {
namespace {
bool Contains(const std::wstring& s, const wchar_t* part) { return s.find(part) != std::wstring::npos; }
bool Empty(const RECT& r) { return r.right <= r.left || r.bottom <= r.top; }
}  // namespace

Found Classify(const std::vector<Element>& elements) {
    Found f;
    std::vector<RECT> omni;  // Windows 11: quick settings and the clock are "OmniButtons"
    RECT group{};            // newer builds: network, volume and battery are a group of separate buttons
    bool haveGroup = false;
    for (const Element& e : elements) {
        if (Empty(e.rect)) continue;
        if (e.automationId == L"StartButton") {
            if (Empty(f.start)) f.start = e.rect;
        } else if (e.className == L"SystemTray.AccentButton" ||
                   (e.className.rfind(L"SystemTray.OmniButton", 0) == 0 && e.className != L"SystemTray.OmniButton")) {
            if (haveGroup) UnionRect(&group, &group, &e.rect);
            else group = e.rect, haveGroup = true;
        } else if (Contains(e.className, L"OmniButton")) {
            omni.push_back(e.rect);
        } else if (Contains(e.automationId, L"ControlCenter") || Contains(e.className, L"ControlCenter")) {
            if (Empty(f.quick)) f.quick = e.rect;
        } else if (Contains(e.automationId, L"NotificationCenter") || Contains(e.className, L"NotificationCenter") ||
                   Contains(e.className, L"ClockButton")) {
            if (Empty(f.notify)) f.notify = e.rect;
        }
    }
    std::sort(omni.begin(), omni.end(), [](const RECT& a, const RECT& b) { return a.left < b.left; });
    if (haveGroup) {
        if (Empty(f.quick)) f.quick = group;
        if (Empty(f.notify) && !omni.empty()) f.notify = omni.back();
    } else if (omni.size() >= 2) {  // left: network / volume / battery; right-most: date, time and notifications
        if (Empty(f.quick)) f.quick = omni[omni.size() - 2];
        if (Empty(f.notify)) f.notify = omni.back();
    } else if (omni.size() == 1 && Empty(f.quick)) {
        f.quick = omni[0];
    }
    return f;
}

Target Hit(const Found& f, POINT pt) {
    if (PtInRect(&f.start, pt)) return kStart;
    if (PtInRect(&f.quick, pt)) return kQuick;
    if (PtInRect(&f.notify, pt)) return kNotify;
    return kNone;
}
}  // namespace TaskbarButtons

namespace {
using namespace TaskbarButtons;

HWND g_notify = nullptr;
UINT g_msg = 0;
HHOOK g_hook = nullptr;
SRWLOCK g_lock = SRWLOCK_INIT;
Found g_found;           // guarded by g_lock
RECT g_taskbar{};        // guarded by g_lock
std::atomic<DWORD> g_lookedAt{0};
std::atomic<bool> g_looking{false};
std::vector<Element> g_lastElements;  // lookup worker only (one at a time)
int g_pending = kNone;   // hook thread only: the button whose press we swallowed

void SetFound(const Found& f, const RECT& taskbar) {
    AcquireSRWLockExclusive(&g_lock);
    g_found = f;
    g_taskbar = taskbar;
    ReleaseSRWLockExclusive(&g_lock);
}

void Lookup() {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    Found f;
    RECT taskbar{};
    size_t count = 0;
    bool shown = false;
    if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr); tray && IsWindowVisible(tray)) {
        // An auto-hiding taskbar sits off the screen edge until the mouse brings it up: wait for it
        // to finish sliding in, else the buttons would be found where nobody can click them.
        for (int i = 0; i < 10; ++i) {
            GetWindowRect(tray, &taskbar);
            MONITORINFO mi{sizeof(mi)};
            RECT on{};
            shown = GetMonitorInfoW(MonitorFromWindow(tray, MONITOR_DEFAULTTONEAREST), &mi) &&
                    IntersectRect(&on, &taskbar, &mi.rcMonitor) && EqualRect(&on, &taskbar);
            if (shown) break;
            Sleep(120);
        }
    }
    if (HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr); tray && shown) {
        ComPtr<IUIAutomation> uia;
        ComPtr<IUIAutomationElement> root;
        ComPtr<IUIAutomationCacheRequest> cache;
        ComPtr<IUIAutomationCondition> all;
        ComPtr<IUIAutomationElementArray> found;
        if (SUCCEEDED(CoCreateInstance(CLSID_CUIAutomation, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&uia))) &&
            SUCCEEDED(uia->ElementFromHandle(tray, &root)) && SUCCEEDED(uia->CreateCacheRequest(&cache)) &&
            SUCCEEDED(uia->CreateTrueCondition(&all))) {
            cache->AddProperty(UIA_AutomationIdPropertyId);
            cache->AddProperty(UIA_ClassNamePropertyId);
            cache->AddProperty(UIA_BoundingRectanglePropertyId);
            cache->AddProperty(UIA_NamePropertyId);
            int n = 0;
            std::vector<Element> elements;
            if (SUCCEEDED(root->FindAllBuildCache(TreeScope_Descendants, all.Get(), cache.Get(), &found)) && found &&
                SUCCEEDED(found->get_Length(&n))) {
                for (int i = 0; i < n; ++i) {
                    ComPtr<IUIAutomationElement> e;
                    if (FAILED(found->GetElement(i, &e))) continue;
                    Element el;
                    BSTR s = nullptr;
                    if (SUCCEEDED(e->get_CachedAutomationId(&s)) && s) el.automationId = s;
                    SysFreeString(s);
                    s = nullptr;
                    if (SUCCEEDED(e->get_CachedClassName(&s)) && s) el.className = s;
                    SysFreeString(s);
                    s = nullptr;
                    if (SUCCEEDED(e->get_CachedName(&s)) && s) el.name = s;
                    SysFreeString(s);
                    e->get_CachedBoundingRectangle(&el.rect);
                    elements.push_back(std::move(el));
                }
            }
            count = elements.size();
            f = Classify(elements);
            g_lastElements = elements;
        }
    }
    CoUninitialize();
    const Found old = [] {
        AcquireSRWLockShared(&g_lock);
        const Found o = g_found;
        ReleaseSRWLockShared(&g_lock);
        return o;
    }();
    if (!shown) {  // still tucked away: keep the buttons from the last time it was up
        SetFound(old, taskbar);
        g_lookedAt = GetTickCount() - 2500;  // look again soon
        g_looking = false;
        return;
    }
    SetFound(f, taskbar);
    static std::atomic<bool> s_logged{false};
    const bool changed = !EqualRect(&old.start, &f.start) || !EqualRect(&old.quick, &f.quick) || !EqualRect(&old.notify, &f.notify);
    if (!s_logged) {  // once per run: what the taskbar is made of (ids and classes only, no titles)
        std::wstring dump;
        for (const Element& e : g_lastElements)
            if (e.className.find(L"SystemTray.") == 0 || e.automationId == L"StartButton")  // not the app buttons
                dump += L"\n    " + e.automationId + L" [" + e.className + L"] " + std::to_wstring(e.rect.left) + L"-" +
                        std::to_wstring(e.rect.right);
        Log(L"Taskbar elements:%s", dump.c_str());
    }
    if (changed || !s_logged.exchange(true))
        Log(L"Taskbar buttons (%zu elements): start %ld,%ld-%ld,%ld  quick %ld,%ld-%ld,%ld  clock %ld,%ld-%ld,%ld", count,
            f.start.left, f.start.top, f.start.right, f.start.bottom, f.quick.left, f.quick.top, f.quick.right,
            f.quick.bottom, f.notify.left, f.notify.top, f.notify.right, f.notify.bottom);
    g_lookedAt = GetTickCount();
    g_looking = false;
}

void LookupSoon() {
    if (g_looking.exchange(true)) return;
    if (!BackgroundTasks::Start(L"taskbar buttons", &Lookup)) g_looking = false;
}

// The click really lands on the taskbar (not on a window where an auto-hidden taskbar's button was).
bool OnTaskbar(POINT pt) {
    const HWND hit = WindowFromPoint(pt);
    if (!hit) return false;
    wchar_t cls[32]{};
    GetClassNameW(GetAncestor(hit, GA_ROOT), cls, ARRAYSIZE(cls));
    return !wcscmp(cls, L"Shell_TrayWnd");
}

LRESULT CALLBACK MouseProc(int code, WPARAM wp, LPARAM lp) {
    if (code != HC_ACTION) return CallNextHookEx(nullptr, code, wp, lp);
    const auto* m = reinterpret_cast<const MSLLHOOKSTRUCT*>(lp);
    if (m->flags & LLMHF_INJECTED) return CallNextHookEx(nullptr, code, wp, lp);  // automation, on-screen keyboards
    if (wp == WM_LBUTTONUP && g_pending != kNone) {  // the release of a press we took
        const int target = g_pending;
        g_pending = kNone;
        Found f;
        AcquireSRWLockShared(&g_lock);
        f = g_found;
        ReleaseSRWLockShared(&g_lock);
        if (Hit(f, m->pt) == target) PostMessageW(g_notify, g_msg, static_cast<WPARAM>(target), 0);
        return 1;
    }
    if (wp == WM_MOUSEMOVE || wp == WM_LBUTTONDOWN) {
        Found f;
        RECT bar;
        AcquireSRWLockShared(&g_lock);
        f = g_found;
        bar = g_taskbar;
        ReleaseSRWLockShared(&g_lock);
        const DWORD age = GetTickCount() - g_lookedAt;
        if (wp == WM_MOUSEMOVE) {
            if ((PtInRect(&bar, m->pt) || IsRectEmpty(&bar)) && age > 3000) LookupSoon();
        } else if (const Target t = Hit(f, m->pt); t != kNone && OnTaskbar(m->pt)) {
            g_pending = t;  // Windows never sees this click
            return 1;
        }
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}
}  // namespace

bool TaskbarClicks::Start(HWND notify, UINT msg) {
    if (Running()) return true;
    g_notify = notify;
    g_msg = msg;
    g_pending = kNone;
    g_lookedAt = 0;
    LookupSoon();
    std::atomic<DWORD> id{0};
    m_thread = std::thread([&id] {
        SetThreadDescription(GetCurrentThread(), L"GlassIsland taskbar clicks");
        MSG m;
        PeekMessageW(&m, nullptr, 0, 0, PM_NOREMOVE);  // create the queue before announcing the id
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);  // a slow LL hook lags the mouse
        g_hook = SetWindowsHookExW(WH_MOUSE_LL, MouseProc, GetModuleHandleW(nullptr), 0);
        id = GetCurrentThreadId();
        while (GetMessageW(&m, nullptr, 0, 0) > 0) DispatchMessageW(&m);
        if (g_hook) UnhookWindowsHookEx(g_hook);
        g_hook = nullptr;
    });
    while (!id) Sleep(1);
    m_threadId = id;
    return true;
}

void TaskbarClicks::Stop() {
    if (!Running()) return;
    PostThreadMessageW(m_threadId, WM_QUIT, 0, 0);
    m_thread.join();
    m_threadId = 0;
    SetFound({}, {});
}

void TaskbarClicks::Invalidate() {
    if (Running()) {
        g_lookedAt = 0;
        LookupSoon();
    }
}
