#include "FrameClock.h"
#include "GlassMenu.h"
#include "Dock.h"
#include "ShellAsync.h"
#include "TopEdge.h"
#include <cfloat>
#include <climits>
#include "L10n.h"
#include "Theme.h"
#include "AppBarAsync.h"
#include "Log.h"
#include "Extras.h"
#include "AudioMixer.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <propsys.h>
#include <propkey.h>
#include <appmodel.h>
#include <dwmapi.h>
#include <algorithm>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>

namespace {
constexpr wchar_t kDockClass[] = L"GlassIsland.Dock";
constexpr UINT kMsgAppBar = WM_APP + 30;
constexpr UINT kMsgIcon = WM_APP + 31;   // lParam: IconResult* from the icon thread
constexpr UINT kMsgTrash = WM_APP + 34;  // wParam: recycle bin has items
constexpr UINT_PTR kTimerScan = 1, kTimerHide = 2, kTimerCover = 3, kTimerPreview = 4, kTimerPreviewHide = 5, kTimerPins = 6,
                    kTimerVolume = 7, kTimerReveal = 8,
                    kTimerSlide = 9;
constexpr UINT kMsgPins = WM_APP + 33;
const wchar_t kRecycleBin[] = L"::{645FF040-5081-101B-9F08-00AA002F954E}";
constexpr float kPi = 3.14159265f;
constexpr float kMargin = 8.f;   // gap between dock and screen bottom
constexpr float kPadX = 10.f;    // glass padding left/right of the icons
constexpr float kPadY = 9.f;     // glass padding above/below the icons
constexpr float kSepW = 14.f;    // pinned | running separator
constexpr float kTipH = 26.f;    // tooltip pill height
constexpr float kRange = 2.4f;   // magnification reaches this many icons to each side
constexpr double kHop = 0.62;    // one launch bounce (s)
void DiscardIconMessages(HWND hwnd);

const PROPERTYKEY kPkeyAumid = {{0x9F4C2855, 0x9F79, 0x4B39, {0xA8, 0xD0, 0xE1, 0xD4, 0x2D, 0xE1, 0xD5, 0xF3}}, 5};
const PROPERTYKEY kPkeyFileDesc = {{0x0CEF7D53, 0xFA64, 0x11D1, {0xA2, 0x03, 0x00, 0x00, 0xF8, 0x1F, 0xED, 0xEE}}, 3};

D2D1_COLOR_F White(float a) { return Theme::Ink(a); }  // "ink": white on dark glass, black on light

std::wstring Lower(std::wstring s) {
    if (!s.empty()) CharLowerBuffW(s.data(), static_cast<DWORD>(s.size()));
    return s;
}

double Now() {
    static LARGE_INTEGER f{};
    if (!f.QuadPart) QueryPerformanceFrequency(&f);
    LARGE_INTEGER c;
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) / static_cast<double>(f.QuadPart);
}

std::wstring ReadString(IPropertyStore* ps, const PROPERTYKEY& key) {
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring out;
    if (SUCCEEDED(ps->GetValue(key, &pv)) && pv.vt == VT_LPWSTR && pv.pwszVal) out = pv.pwszVal;
    PropVariantClear(&pv);
    return out;
}

bool g_allDesktops = false;  // [Dock] CurrentDesktopOnly=0: windows on every virtual desktop

// Roughly the rules Explorer uses to decide which windows get a taskbar button.
bool IsTaskbarWindow(HWND h) {
    if (!IsWindowVisible(h)) return false;
    const LONG_PTR ex = GetWindowLongPtrW(h, GWL_EXSTYLE);
    if (ex & WS_EX_TOOLWINDOW) return false;
    if (!(ex & WS_EX_APPWINDOW)) {
        if (GetWindow(h, GW_OWNER)) return false;
        if (ex & WS_EX_NOACTIVATE) return false;
    }
    DWORD cloaked = 0;  // hidden UWP frames, windows on other virtual desktops
    if (SUCCEEDED(DwmGetWindowAttribute(h, DWMWA_CLOAKED, &cloaked, sizeof(cloaked))) && cloaked &&
        !(g_allDesktops && cloaked == DWM_CLOAKED_SHELL && !OnCurrentDesktop(h)))
        return false;
    if (GetWindowTextLengthW(h) == 0) return false;
    DWORD pid = 0;
    GetWindowThreadProcessId(h, &pid);
    if (pid == GetCurrentProcessId()) return false;
    wchar_t cls[64]{};
    GetClassNameW(h, cls, 64);
    for (const wchar_t* skip : {L"Progman", L"WorkerW", L"Shell_TrayWnd", L"Shell_SecondaryTrayWnd"})
        if (!wcscmp(cls, skip)) return false;
    return true;
}

struct ProcInfo {
    std::wstring path, aumid;  // original case
};

ProcInfo QueryProcess(DWORD pid) {
    ProcInfo info;
    HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!p) return info;
    wchar_t buf[MAX_PATH * 2]{};
    DWORD n = ARRAYSIZE(buf);
    if (QueryFullProcessImageNameW(p, 0, buf, &n)) info.path.assign(buf, n);
    wchar_t id[APPLICATION_USER_MODEL_ID_MAX_LENGTH]{};
    UINT32 len = ARRAYSIZE(id);
    if (GetApplicationUserModelId(p, &len, id) == ERROR_SUCCESS) info.aumid = id;  // packaged (Store) app
    CloseHandle(p);
    return info;
}

std::wstring WindowAumid(HWND h) {
    Microsoft::WRL::ComPtr<IPropertyStore> ps;
    if (FAILED(SHGetPropertyStoreForWindow(h, IID_PPV_ARGS(&ps)))) return {};
    return ReadString(ps.Get(), kPkeyAumid);
}

std::wstring ShellName(const std::wstring& parsing, bool preferDescription) {
    Microsoft::WRL::ComPtr<IShellItem2> item;
    if (FAILED(SHCreateItemFromParsingName(parsing.c_str(), nullptr, IID_PPV_ARGS(&item)))) return {};
    std::wstring out;
    PWSTR v = nullptr;
    if (preferDescription && SUCCEEDED(item->GetString(kPkeyFileDesc, &v)) && v && *v) out = v;
    CoTaskMemFree(v);
    if (out.empty() && SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &v)) && v) {
        out = v;
        CoTaskMemFree(v);
    }
    return out;
}

std::wstring Stem(const std::wstring& path) {
    size_t a = path.find_last_of(L"\\/");
    a = a == std::wstring::npos ? 0 : a + 1;
    size_t b = path.find_last_of(L'.');
    if (b == std::wstring::npos || b < a) b = path.size();
    return path.substr(a, b - a);
}
}  // namespace

Dock::Dock() = default;

namespace {
Dock* g_dock = nullptr;  // the one dock: told when the bottom status pill moves
}

Dock::~Dock() {
    if (g_dock == this) {
        g_dock = nullptr;
        TopEdge::g_onBottomPillMoved = nullptr;
    }
    if (m_pinStop) SetEvent(m_pinStop);
    if (m_pinThread.joinable()) m_pinThread.join();
    if (m_pinStop) CloseHandle(m_pinStop);
    if (m_trashThread.joinable()) m_trashThread.join();
    StopIconWorker();
    if (m_hwnd) DiscardIconMessages(m_hwnd);
    if (m_hwnd) DestroyWindow(m_hwnd);
}

namespace {
int Group(int kind) { return kind == 2 ? 1 : (kind == 3 || kind == 4) ? 2 : 0; }  // launcher, search, pins | running | stacks
}  // namespace

// Explorer rewrites Taskband\Favorites when something is pinned or unpinned: follow it.
void Dock::WatchPins() {
    m_pinStop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    const HWND hwnd = m_hwnd;
    const HANDLE stop = m_pinStop;
    m_pinThread = std::thread([hwnd, stop] {
        HKEY key = nullptr;
        if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband", 0,
                          KEY_NOTIFY, &key) != ERROR_SUCCESS)
            return;
        HANDLE ev = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        for (;;) {
            if (RegNotifyChangeKeyValue(key, FALSE, REG_NOTIFY_CHANGE_LAST_SET, ev, TRUE) != ERROR_SUCCESS) break;
            const HANDLE hs[2] = {stop, ev};
            if (WaitForMultipleObjects(2, hs, FALSE, INFINITE) != WAIT_OBJECT_0 + 1) break;
            PostMessageW(hwnd, kMsgPins, 0, 0);
        }
        CloseHandle(ev);
        RegCloseKey(key);
    });
}

void Dock::SetProgress(const std::map<std::wstring, std::pair<float, UINT>>& p) {
    if (p == m_progress) return;
    m_progress = p;
    Kick();
}

const std::pair<float, UINT>* Dock::ProgressFor(const Item& it) const {
    if (m_progress.empty()) return nullptr;
    auto find = [&](const std::wstring& k) -> const std::pair<float, UINT>* {
        auto f = m_progress.find(k);
        return f == m_progress.end() ? nullptr : &f->second;
    };
    if (it.kind == Item::kDownloads) return find(L"::downloads");
    if (it.kind != Item::kPinned && it.kind != Item::kRunning) return nullptr;
    if (!it.aumid.empty())
        if (auto v = find(it.aumid)) return v;
    if (it.path.empty()) return nullptr;
    const size_t slash = it.path.find_last_of(L'\\');
    return find(slash == std::wstring::npos ? it.path : it.path.substr(slash + 1));
}

void Dock::SetBadges(const std::map<std::wstring, int>& counts) {
    if (counts == m_badges) return;
    m_badges = counts;
    Kick();
}

POINT Dock::PopupAnchor(const Item* it) const {
    RECT wr;
    GetWindowRect(m_hwnd, &wr);
    const float s = m_dpi / 96.f;
    const float top = m_bodyB - BodyH() - IconSize() * std::max(m_settings.dockMagnify - 1.f, 0.f) - kTipH - 12.f;
    return {wr.left + static_cast<LONG>(std::lround(it->x * s)), wr.top + static_cast<LONG>(std::lround(top * s))};
}

void Dock::UpdateShown() {
    const int mode = m_settings.dockHide;
    const bool want = mode == 0 || m_peek || m_hovered || m_menuOpen || m_startOpen || m_popup.IsShown() || (mode == 2 && !m_covered) ||
                      (mode == 3 && !m_filled);
    const float t = want ? 1.f : 0.f;
    if (m_showA.target != t) {
        m_showA.target = t;
        m_lastRgn = {};
        if (want && onWake) onWake();
        Slide(want);
    }
}

void Dock::Slide(bool in) {
    KillTimer(m_hwnd, kTimerSlide);
    m_slidingOut = false;
    const float dist = (BodyH() + kMargin + 16.f) * m_dpi / 96.f;
    const float speed = std::max(0.25f, m_settings.animationSpeed);
    if (!IsWindowVisible(m_hwnd)) {  // nothing to animate: just be where it should be
        m_showA.SetImmediate(m_showA.target);
        m_renderer.ResetMotion();
        Kick();
        return;
    }
    if (in) {
        m_showA.SetImmediate(1.f);
        Kick();
        Tick();  // the frame the compositor slides in
        m_renderer.Animate(true, 0.f, dist, 0.2f / speed);
    } else {
        m_slidingOut = true;
        const float seconds = 0.16f / speed;
        m_renderer.Animate(false, 0.f, dist, seconds);
        SetTimer(m_hwnd, kTimerSlide, static_cast<UINT>(seconds * 1000.f) + 10, nullptr);
        Kick();
    }
}

void Dock::SlideDone() {
    KillTimer(m_hwnd, kTimerSlide);
    if (!m_slidingOut) return;
    m_slidingOut = false;
    m_showA.SetImmediate(0.f);  // drawn below the edge; the surface stays faded out until it slides back
    m_lastRgn = {};
    Kick();
}

void Dock::CheckCovered() {
    bool covered = false;
    HWND fg = GetForegroundWindow();
    RECT fr{};
    if (fg && IsTaskbarWindow(fg) && !IsIconic(fg) && !(GetWindowLongPtrW(fg, GWL_EXSTYLE) & WS_EX_TRANSPARENT) &&
        SUCCEEDED(DwmGetWindowAttribute(fg, DWMWA_EXTENDED_FRAME_BOUNDS, &fr, sizeof(fr)))) {
        RECT wr;
        GetWindowRect(m_hwnd, &wr);
        const float s = m_dpi / 96.f;
        const float bodyB = m_canvasH - kMargin;
        const RECT body{wr.left + static_cast<LONG>(m_bodyL * s), wr.top + static_cast<LONG>((bodyB - BodyH()) * s),
                        wr.left + static_cast<LONG>(m_bodyR * s), wr.top + static_cast<LONG>(bodyB * s)};
        RECT x;
        covered = IntersectRect(&x, &fr, &body) != FALSE;
    }
    if (covered != m_covered) {
        m_covered = covered;
        UpdateShown();
    }
}

void Dock::AddStacks() {
    PWSTR dl = nullptr;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Downloads, 0, nullptr, &dl)) && dl) {
        m_downloads = dl;
        auto it = std::make_unique<Item>();
        it->kind = Item::kDownloads;
        it->name = L"Downloads";
        it->launch = it->iconSource = m_downloads;
        m_items.push_back(std::move(it));
    }
    CoTaskMemFree(dl);
    auto bin = std::make_unique<Item>();
    bin->kind = Item::kTrash;
    bin->name = L"Recycle Bin";
    bin->iconSource = kRecycleBin;
    bin->launch = L"shell:RecycleBinFolder";
    m_items.push_back(std::move(bin));
    SHQUERYRBINFO q{sizeof(q)};
    m_trashFull = SUCCEEDED(SHQueryRecycleBinW(nullptr, &q)) && q.i64NumItems > 0;
}

void Dock::RefreshTrash() {
    // SHQueryRecycleBin walks every drive's bin (tens of ms): ask on a worker thread.
    if (m_trashQuery || !m_hwnd) return;
    if (m_trashThread.joinable()) m_trashThread.join();
    m_trashQuery = true;
    m_trashThread = std::thread([hwnd = m_hwnd] {
        SHQUERYRBINFO q{sizeof(q)};
        const bool full = SUCCEEDED(SHQueryRecycleBinW(nullptr, &q)) && q.i64NumItems > 0;
        PostMessageW(hwnd, kMsgTrash, full ? 1 : 0, 0);
    });
}

struct Dock::IconQueue {
    std::mutex lock;
    std::condition_variable wake;
    std::deque<std::pair<std::wstring, UINT>> jobs;
    HWND reply = nullptr;
    bool stopping = false;
    std::thread worker;
};

void Dock::StopIconWorker() {
    if (!m_iconQ) return;
    {
        std::lock_guard g(m_iconQ->lock);
        m_iconQ->stopping = true;
        m_iconQ->reply = nullptr;
        m_iconQ->jobs.clear();
    }
    m_iconQ->wake.notify_all();
    if (m_iconQ->worker.joinable()) m_iconQ->worker.join();
}

namespace {
struct IconResult {
    std::wstring source;
    UINT px;
    HBITMAP hbm;
};
void DiscardIconMessages(HWND hwnd) {
    MSG msg{};
    while (PeekMessageW(&msg, hwnd, kMsgIcon, kMsgIcon, PM_REMOVE)) {
        auto* result = reinterpret_cast<IconResult*>(msg.lParam);
        if (result) {
            if (result->hbm) DeleteObject(result->hbm);
            delete result;
        }
    }
}
}  // namespace

void Dock::RequestIcon(const std::wstring& source) {
    if (m_iconInFlight.count(source)) return;
    m_iconInFlight[source] = true;
    if (!m_iconQ) {
        m_iconQ = std::make_shared<IconQueue>();
        m_iconQ->reply = m_hwnd;
        m_iconQ->worker = std::thread([q = m_iconQ] {
            SetThreadDescription(GetCurrentThread(), L"GlassIsland dock icons");
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
            CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
            for (;;) {
                std::pair<std::wstring, UINT> job;
                {
                    std::unique_lock g(q->lock);
                    q->wake.wait(g, [&] { return q->stopping || !q->jobs.empty(); });
                    if (q->stopping) break;
                    job = std::move(q->jobs.front());
                    q->jobs.pop_front();
                }
                HBITMAP hbm = nullptr;
                ComPtr<IShellItemImageFactory> factory;
                if (SUCCEEDED(SHCreateItemFromParsingName(job.first.c_str(), nullptr, IID_PPV_ARGS(&factory))))
                    factory->GetImage({static_cast<LONG>(job.second), static_cast<LONG>(job.second)},
                                      SIIGBF_ICONONLY | SIIGBF_BIGGERSIZEOK, &hbm);
                auto* r = new IconResult{std::move(job.first), job.second, hbm};
                HWND reply = nullptr;
                bool stopping = false;
                {
                    std::lock_guard g(q->lock);
                    reply = q->reply;
                    stopping = q->stopping;
                }
                if (stopping || !reply || !PostMessageW(reply, kMsgIcon, 0, reinterpret_cast<LPARAM>(r))) {
                    if (r->hbm) DeleteObject(r->hbm);
                    delete r;
                }
            }
            CoUninitialize();
        });
    }
    {
        std::lock_guard g(m_iconQ->lock);
        m_iconQ->jobs.emplace_back(source, m_iconPx);
    }
    m_iconQ->wake.notify_one();
}

void Dock::OnIconLoaded(LPARAM lp) {
    std::unique_ptr<IconResult> r(reinterpret_cast<IconResult*>(lp));
    m_iconInFlight.erase(r->source);
    ComPtr<IWICBitmap> wic;
    if (r->hbm) {
        if (m_wic && r->px == m_iconPx) m_wic->CreateBitmapFromHBITMAP(r->hbm, nullptr, WICBitmapUsePremultipliedAlpha, &wic);
        DeleteObject(r->hbm);
    }
    if (r->px != m_iconPx) {  // the size changed meanwhile: ask again at the new size
        for (auto& it : m_items)
            if (it->iconSource == r->source) it->iconTried = false;
        Kick();
        return;
    }
    if (m_iconCache.size() > 64) m_iconCache.clear();
    m_iconCache[r->source] = wic;
    for (auto& it : m_items)
        if (it->iconSource == r->source && !it->iconWic) {
            it->iconWic = wic;
            it->icon.Reset();
            it->tile = -1;
        }
    Kick();
}

void Dock::ApplyTrash(bool full) {
    m_trashQuery = false;
    if (full == m_trashFull) return;
    m_trashFull = full;
    m_iconCache.erase(kRecycleBin);
    for (auto& it : m_items)
        if (it->kind == Item::kTrash) {  // full / empty bin icon
            it->iconWic.Reset();
            it->icon.Reset();
            it->iconTried = false;
            it->tile = -1;
        }
    Kick();
}

bool Dock::Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop, HWND menuOwner) {
    g_dock = this;
    TopEdge::g_onBottomPillMoved = [] {
        if (g_dock) g_dock->Kick();
    };
    m_settings = settings;
    g_allDesktops = !settings.dockCurrentDesktop;
    m_backdrop = backdrop;
    m_menuOwner = menuOwner;
    QueryPerformanceFrequency(&m_freq);
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&m_wic));

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &Dock::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kDockClass;
    RegisterClassExW(&wc);

    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(Mon(), &mi);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_NOREDIRECTIONBITMAP,
                             kDockClass, L"GlassIsland Dock", WS_POPUP, mi.rcMonitor.left, mi.rcMonitor.bottom - 1, 1,
                             1, nullptr, nullptr, instance, this);
    if (!m_hwnd) {
        Log(L"Dock window creation failed: %lu", GetLastError());
        return false;
    }
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    UINT pw = 0, ph = 0;
    Metrics(pw, ph);
    if (!m_renderer.Init(gpu, m_hwnd, pw, ph)) return false;
    m_renderer.SetNonBlocking(true);

    if (IDWriteFactory* dw = m_renderer.DWrite();
        SUCCEEDED(dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_SEMI_BOLD,
                                       DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, 12.5f, L"en-us",
                                       &m_fmtTip))) {
        m_fmtTip->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_fmtTip->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        m_fmtTip->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    }

    if (IDWriteFactory* dw = m_renderer.DWrite();
        SUCCEEDED(dw->CreateTextFormat(L"Segoe UI Variable Text", nullptr, DWRITE_FONT_WEIGHT_BOLD, DWRITE_FONT_STYLE_NORMAL,
                                       DWRITE_FONT_STRETCH_NORMAL, 10.5f, L"en-us", &m_fmtBadge))) {
        m_fmtBadge->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        m_fmtBadge->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    }
    if (m_popup.Create(instance, gpu, settings)) {
        m_popup.onHover = [this](bool in) {
            if (in) {
                KillTimer(m_hwnd, kTimerPreviewHide);
                KillTimer(m_hwnd, kTimerHide);
            } else {
                SetTimer(m_hwnd, kTimerPreviewHide, 300, nullptr);
            }
        };
        m_popup.onHidden = [this] {
            SetTimer(m_hwnd, kTimerHide, 450, nullptr);
        };
    }

    m_shellMsg = RegisterWindowMessageW(L"SHELLHOOK");
    RegisterShellHookWindow(m_hwnd);

    ConfigureSprings();
    m_showA.SetImmediate(1.f);  // visible for the boot animation, then auto-hide takes over
    if (m_settings.dockHide == 1) SetTimer(m_hwnd, kTimerHide, 2500, nullptr);
    if (m_settings.dockHide == 2) SetTimer(m_hwnd, kTimerCover, 700, nullptr);
    m_userShown = true;
    RegisterAppBar(true);
    Layout();
    ReloadItems();  // icons pop in from the centre: the boot animation
    WatchPins();
    return true;
}

void Dock::ConfigureSprings(Item& it) const {
    const float sp = std::clamp(m_settings.animationSpeed, 0.25f, 3.f);
    const float ks = 520.f * sp * sp, ka = 240.f * sp * sp, kr = 300.f * sp * sp, kp = 900.f * sp * sp;
    it.scale.Configure(ks, 2.f * std::sqrt(ks) * 0.78f, 0.001f);   // slight, liquid overshoot
    it.appear.Configure(ka, 2.f * std::sqrt(ka) * 0.82f, 0.002f);
    it.run.Configure(kr, 2.f * std::sqrt(kr), 0.003f);
    it.act.Configure(kr, 2.f * std::sqrt(kr), 0.003f);
    it.press.Configure(kp, 2.f * std::sqrt(kp) * (Fluent() ? 0.9f : 0.45f), 0.002f);  // springy click (Fluent: a firm one)
    const float kh = 784.f * sp * sp;  // Micro-Snap: omega 28 rad/s, zeta 0.88
    it.hov.Configure(kh, 2.f * 0.88f * std::sqrt(kh), 0.002f);
}

void Dock::ConfigureSprings() {
    const float sp = std::clamp(m_settings.animationSpeed, 0.25f, 3.f);
    const float ka = 240.f * sp * sp, kt = 400.f * sp * sp, kx = 500.f * sp * sp;
    m_sepA.Configure(ka, 2.f * std::sqrt(ka), 0.003f);
    m_tipA.Configure(kt, 2.f * std::sqrt(kt), 0.003f);
    m_tipX.Configure(kx, 2.f * std::sqrt(kx) * 0.9f, 0.3f);
    const float kh = 260.f * sp * sp;
    m_showA.Configure(kh, 2.f * std::sqrt(kh) * 0.86f, 0.002f);  // slides with a hint of bounce
    for (auto& it : m_items) ConfigureSprings(*it);
}

void Dock::Kick() {
    if (!m_hwnd || m_animating) return;
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

void Dock::OnBackdropUpdated() { Kick(); }

void Dock::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
    m_popup.SetCaptureExcluded(excluded);
}

void Dock::ApplySettings(const Settings& settings) {
    // Cheap: no item reload (that would replay the boot animation on every slider move).
    // Layout re-rasterises icons only if their pixel size changed.
    const bool stacksChanged = settings.dockStacks != m_settings.dockStacks || settings.dockSearch != m_settings.dockSearch;
    const bool desktopsChanged = settings.dockCurrentDesktop != m_settings.dockCurrentDesktop;
    m_settings = settings;
    g_allDesktops = !settings.dockCurrentDesktop;
    if (desktopsChanged) Rescan();
    m_popup.ApplySettings(settings);
    ConfigureSprings();
    m_res.generation = 0xFFFFFFFF;
    if (m_settings.dockHide == 2) SetTimer(m_hwnd, kTimerCover, 700, nullptr);
    else KillTimer(m_hwnd, kTimerCover);
    Layout();
    if (stacksChanged) ReloadItems();
    UpdateMagnify();
    UpdateShown();
}

void Dock::Show(bool show) {
    if (!m_hwnd) return;
    m_userShown = show;
    RegisterAppBar(show);  // a hidden dock must not keep reserving screen space
    if (show) Layout();
    ApplyVisibility();
}

void Dock::ApplyVisibility() {
    const bool visible = m_userShown && !m_fullscreen && !m_fsApp;
    if (m_backdrop && m_bdTarget >= 0) m_backdrop->SetActive(m_bdTarget, visible);
    if (visible == (IsWindowVisible(m_hwnd) != FALSE)) return;
    if (visible) {
        if (onWake) onWake();
        TickDock();
        ShowWindow(m_hwnd, SW_SHOWNOACTIVATE);
    } else {
        ShowWindow(m_hwnd, SW_HIDE);
    }
}

// ---------------------------------------------------------------- geometry

void Dock::Metrics(UINT& pw, UINT& ph) {
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(Mon(), &mi);
    const float s = m_dpi / 96.f;
    const float icon = IconSize();
    const float headroom = std::max(icon * (m_settings.dockMagnify - 1.f), icon * 0.5f) + kTipH + 18.f;
    m_canvasH = kMargin + BodyH() + headroom;
    pw = static_cast<UINT>(mi.rcMonitor.right - mi.rcMonitor.left);
    ph = static_cast<UINT>(std::ceil(m_canvasH * s));
    m_canvasW = pw / s;
}

HMONITOR Dock::Mon() {
    MONITORINFO mi{sizeof(mi)};
    if (!m_monitor || !GetMonitorInfoW(m_monitor, &mi)) m_monitor = MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY);
    return m_monitor;
}

bool Dock::OnPrimary() { return Mon() == MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY); }

// "Dock follows the mouse": touching another monitor's bottom edge brings the dock there.
void Dock::MoveToMonitor(HMONITOR monitor) {
    if (!m_hwnd || monitor == Mon()) return;
    MONITORINFO mi{sizeof(mi)};
    if (!GetMonitorInfoW(monitor, &mi)) return;
    m_popup.Hide();
    const bool reg = m_appBar;
    RegisterAppBar(false);  // the reservation moves with it
    m_monitor = monitor;
    m_lastRgn = {};
    if (reg) RegisterAppBar(true);
    Layout();
    m_res.generation = 0xFFFFFFFF;
    Kick();
}

void Dock::RegisterAppBar(bool on) {
    APPBARDATA abd{sizeof(abd)};
    abd.hWnd = m_hwnd;
    if (on && !m_appBar) {
        abd.uCallbackMessage = kMsgAppBar;  // also tells us when a full-screen app starts
        m_appBar = SHAppBarMessage(ABM_NEW, &abd) != 0;
    } else if (!on && m_appBar) {
        SHAppBarMessage(ABM_REMOVE, &abd);
        m_appBar = false;
        m_reserved = {};
    }
}

void Dock::Layout() {
    if (!m_hwnd) return;
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    const float s = m_dpi / 96.f;
    UINT pw = 0, ph = 0;
    Metrics(pw, ph);

    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(Mon(), &mi);
    LONG bottom = mi.rcMonitor.bottom;
    if (m_appBar && m_settings.dockReserveSpace && m_settings.dockHide == 0) {
        // Reserve a strip so maximized windows stop above the dock.
        const LONG strip = static_cast<LONG>(std::ceil((kMargin + BodyH() + 4.f) * s));
        APPBARDATA abd{sizeof(abd)};
        abd.hWnd = m_hwnd;
        abd.uEdge = ABE_BOTTOM;
        abd.rc = mi.rcMonitor;
        abd.rc.top = abd.rc.bottom - strip;
        SHAppBarMessage(ABM_QUERYPOS, &abd);
        abd.rc.top = abd.rc.bottom - strip;
        if (!EqualRect(&abd.rc, &m_reserved)) {
            AppBarAsync::SetPos(abd);
            m_reserved = abd.rc;
        }
        bottom = abd.rc.bottom;
    } else {
        if (!IsRectEmpty(&m_reserved)) {  // reservation switched off: give the space back
            RegisterAppBar(false);
            RegisterAppBar(m_userShown);
        }
        bottom = mi.rcWork.bottom;
    }

    // Windows sends ABN_POSCHANGED for every appbar / work-area change anywhere; most leave the
    // dock exactly where it is. Re-placing it then cost ~30 ms (z-order, resize, capture region).
    const RECT place{mi.rcMonitor.left, bottom - static_cast<LONG>(ph), mi.rcMonitor.left + static_cast<LONG>(pw), bottom};
    if (!EqualRect(&place, &m_placed) || m_dpi != m_placedDpi) {
        m_placed = place;
        m_placedDpi = m_dpi;
        SetWindowPos(m_hwnd, HWND_TOPMOST, place.left, place.top, static_cast<int>(pw), static_cast<int>(ph), SWP_NOACTIVATE);
        m_renderer.Resize(pw, ph);
        m_lastRgn = {};
    }

    RECT wr;
    GetWindowRect(m_hwnd, &wr);
    if (m_bdTarget < 0)
        m_bdTarget = m_backdrop->AddTarget(wr);
    else
        m_backdrop->SetRegion(m_bdTarget, wr);
    m_backdrop->SetActive(m_bdTarget, m_userShown && !m_fullscreen && !m_fsApp);

    // Icons are rasterised once at their largest (magnified) size; Fluent never magnifies, so
    // twice the resting size: plenty for a clean high-quality downscale to the exact resting pixels.
    UINT px = static_cast<UINT>(std::ceil(IconSize() * (Fluent() ? 2.f : m_settings.dockMagnify) * s / 16.f)) * 16u;
    px = std::clamp(px, 32u, 256u);
    if (px != m_iconPx) {
        m_iconPx = px;
        m_iconCache.clear();
        for (auto& it : m_items) {
            it->iconWic.Reset();
            it->icon.Reset();
            it->iconTried = false;
            it->tile = -1;
        }
    }
    ComputeBase();
    Kick();
    if (onWake) onWake();
}

void Dock::ComputeBase() {
    const float icon = IconSize(), gap = Gap();
    float total = 0;
    bool sep = false;
    int prev = -1;
    for (auto& it : m_items) {
        if (it->removing) continue;
        const int g = Group(it->kind);
        if (prev >= 0 && g != prev) {
            total += kSepW;
            sep = true;
        }
        prev = g;
        total += icon + gap;
    }
    total = std::max(total - gap, 0.f);
    float cur = m_canvasW / 2 - total / 2;
    prev = -1;
    for (auto& it : m_items) {
        if (it->removing) continue;
        const int g = Group(it->kind);
        if (prev >= 0 && g != prev) cur += kSepW;
        prev = g;
        it->baseX = cur + icon / 2;
        cur += icon + gap;
    }
    m_sepA.target = sep ? 1.f : 0.f;
}

void Dock::ComputeRendered(double now) {
    float icon = IconSize(), gap = Gap();
    // The status pill at the bottom-right: the dock has the room to its left. With more apps than
    // fit there, the icons shrink (like a taskbar) instead of running under the pill.
    float room = FLT_MAX;
    if (TopEdge::g_bottomPillL != INT_MAX && OnPrimary())
        room = (TopEdge::g_bottomPillL - m_placed.left) / (m_dpi / 96.f) - 12.f - 8.f - 2.f * kPadX;
    if (room < FLT_MAX) {
        float need = 0;
        int prevG = -1;
        for (auto& it : m_items) {
            need += (icon * it->scale.value + gap) * std::max(it->appear.value, 0.f);
            const int g = Group(it->kind);
            if (prevG >= 0 && g != prevG) need += kSepW;
            prevG = g;
        }
        need -= gap;
        if (need > room && need > 0.f) {
            const float f = std::max(0.45f, (room - kSepW * 2.f) / (need - kSepW * 2.f));
            icon *= f;
            gap *= f;
            m_fit = f;
        } else {
            m_fit = 1.f;
        }
    } else {
        m_fit = 1.f;
    }
    // auto-hide: the whole dock slides below the screen edge
    const float hide = (1.f - std::clamp(m_showA.value, 0.f, 1.f)) * (BodyH() + kMargin + 16.f);
    const float bodyB = m_canvasH - kMargin + hide;
    m_bodyB = bodyB;
    const float sepW = kSepW * std::clamp(m_sepA.value, 0.f, 1.f);
    float total = 0;
    int prev = -1;
    for (auto& it : m_items) {
        const float a = std::max(it->appear.value, 0.f);
        it->slot = (icon * it->scale.value + gap) * a;
        total += it->slot;
        const int g = Group(it->kind);
        if (prev >= 0 && g != prev) total += sepW;
        prev = g;
    }
    total = std::max(total - gap, 0.f);

    float cx = m_canvasW / 2;
    if (TopEdge::g_bottomPillL != INT_MAX && OnPrimary()) {  // the status pill sits at the bottom-right: stay left of it
        const float limit = (TopEdge::g_bottomPillL - m_placed.left) / (m_dpi / 96.f) - 12.f;
        if (cx + total / 2 + kPadX > limit) cx = std::max(limit - total / 2 - kPadX, total / 2 + kPadX + 8.f);
    }
    float cur = cx - total / 2;
    m_seps.clear();
    prev = -1;
    for (auto& it : m_items) {
        const int g = Group(it->kind);
        if (prev >= 0 && g != prev) {
            m_seps.push_back(cur - gap / 2 + sepW / 2);
            cur += sepW;
        }
        prev = g;
        const float a = std::max(it->appear.value, 0.f);
        const float base = icon * it->scale.value * a;
        it->size = base * std::max(it->press.value, 0.5f);
        it->x = cur + base / 2;
        float hop = 2.f * std::clamp(it->hov.value, 0.f, 1.f);  // Fluent: the hovered icon lifts a touch
        if (now < it->bounceEnd && !Fluent()) {  // ballistic hop, like a ball on glass
            const double t = std::fmod(now - it->bounceStart, kHop) / kHop;
            hop = static_cast<float>(4.0 * t * (1.0 - t)) * icon * 0.5f;
        }
        it->top = bodyB - kPadY - it->size - hop;
        cur += it->slot;
    }
    m_bodyL = cx - total / 2 - kPadX;
    m_bodyR = cx + total / 2 + kPadX;
}

void Dock::UpdateMagnify() {
    const float mag = m_settings.dockMagnify, step = IconSize() + Gap();
    for (auto& it : m_items) {
        float t = 1.f;
        if (m_hovered && mag > 1.01f && !Fluent()) {  // Fluent: icons never grow
            const float d = std::fabs(m_mouseX - it->baseX) / step;
            if (d < kRange) t = 1.f + (mag - 1.f) * 0.5f * (1.f + std::cos(kPi * d / kRange));
        }
        it->scale.target = t;
    }
    Kick();
}

Dock::Item* Dock::HitItem() const {
    if (!m_hovered) return nullptr;
    for (auto& it : m_items)
        if (!it->removing && it->appear.value > 0.5f && std::fabs(m_mouseX - it->x) <= it->slot / 2)
            return it.get();
    return nullptr;
}

bool Dock::Alive(const Item* it) const {
    for (auto& p : m_items)
        if (p.get() == it) return true;
    return false;
}

void Dock::UpdateHover() {
    Item* hit = HitItem();
    if (hit != m_hover) {
        m_hover = hit;
        for (auto& it : m_items) it->hov.target = (Fluent() && it.get() == hit) ? 1.f : 0.f;
        if (hit) {
            if (m_tipA.value < 0.05f) m_tipX.SetImmediate(hit->x);
        }
        if (m_settings.dockPreviews) {
            if (hit && !hit->windows.empty()) {
                SetTimer(m_hwnd, kTimerPreview, m_popup.IsShown() && !m_popup.IsFiles() ? 80 : 550, nullptr);
            } else {
                KillTimer(m_hwnd, kTimerPreview);
                if (m_popup.IsShown() && !m_popup.IsFiles()) SetTimer(m_hwnd, kTimerPreviewHide, 300, nullptr);
            }
        }
        const bool stats = hit && !hit->windows.empty() && statsFor;
        if (stats != m_statsHover) {
            m_statsHover = stats;
            if (onStatsHover) onStatsHover(stats);
        }
        RefreshTip();
        m_tipA.target = hit && m_tipLayout ? 1.f : 0.f;
    }
    Kick();
}

void Dock::NudgeVolume(Item* item, int notches) {
    if (!item || item->windows.empty() || notches == 0) return;
    // the window's own process path: a pinned shortcut may point at a launcher stub
    std::wstring exe;
    DWORD pid = 0;
    GetWindowThreadProcessId(item->windows.front(), &pid);
    if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid)) {
        wchar_t path[MAX_PATH * 2]{};
        DWORD len = ARRAYSIZE(path);
        if (QueryFullProcessImageNameW(p, 0, path, &len)) exe = path;
        CloseHandle(p);
    }
    float level = 0.f;
    if (exe.empty() || !AudioMixer::NudgeApp(exe, 0.05f * static_cast<float>(notches), level)) {
        m_volItem = item;
        m_volPct = -1;
        SetTipText(item->name + L"  \u00B7  No sound playing");
        m_tipA.target = 1.f;
    } else {
        m_volItem = item;
        m_volPct = static_cast<int>(std::lround(level * 100.f));
        m_tipText.clear();
        RefreshTip();
    }
    SetTimer(m_hwnd, kTimerVolume, 1600, nullptr);
    Kick();
}

void Dock::RefreshTip() {
    if (!m_hover) return;
    std::wstring text = m_hover->name;
    if (m_volItem == m_hover && m_volPct >= 0) {
        text += L"  \u00B7  Volume " + std::to_wstring(m_volPct) + L"%";
    } else if (statsFor && !m_hover->windows.empty()) {
        const std::wstring extra = statsFor(m_hover->windows);
        if (!extra.empty()) text += L"  ·  " + extra;
    }
    if (text != m_tipText) {
        SetTipText(text);
        Kick();
    }
}

void Dock::SetTipText(const std::wstring& text) {
    m_tipText = text;
    m_tipLayout.Reset();
    if (m_fmtTip && !m_tipText.empty() &&
        SUCCEEDED(m_renderer.DWrite()->CreateTextLayout(m_tipText.c_str(), static_cast<UINT32>(m_tipText.size()),
                                                        m_fmtTip.Get(), 600.f, kTipH, &m_tipLayout))) {
        DWRITE_TEXT_METRICS tm{};
        m_tipLayout->GetMetrics(&tm);
        m_tipW = std::ceil(tm.widthIncludingTrailingWhitespace) + 1.f;
        m_tipLayout->SetMaxWidth(m_tipW);
        // the app name stays bright, the numbers are quieter
        const size_t dot = m_tipText.find(L"  ·  ");
        if (dot != std::wstring::npos) {
            m_tipLayout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL,
                                       {static_cast<UINT32>(dot), static_cast<UINT32>(m_tipText.size() - dot)});
        }
    }
}

// ---------------------------------------------------------------- items & windows

void Dock::ReloadItems() {
    m_items.clear();
    m_hover = m_pressed = m_volItem = m_openFolder = nullptr;
    auto start = std::make_unique<Item>();
    start->kind = Item::kStart;
    start->name = L"Start";
    m_items.push_back(std::move(start));
    if (m_settings.dockSearch) {
        auto search = std::make_unique<Item>();
        search->kind = Item::kSearch;
        search->name = L"Search";
        m_items.push_back(std::move(search));
    }
    LoadPins();
    ApplyDockEdits();
    ApplyFolders();
    if (m_settings.dockStacks) AddStacks();
    for (auto& it : m_items) {
        ConfigureSprings(*it);
        it->scale.SetImmediate(1.f);
        it->press.SetImmediate(1.f);
        it->appear.SetImmediate(0.f);
        it->appear.target = it->folded ? 0.f : 1.f;
    }
    Rescan();
}

// Explorer keeps the real taskbar (order, Store apps, system pins) in
// HKCU\...\Explorer\Taskband\Favorites: a list of [0x00][DWORD size][ITEMIDLIST + extra],
// ended by 0xFF. Each ITEMIDLIST is either a .lnk in the User Pinned folder or an
// AppsFolder item (a packaged app, by its AUMID).
bool Dock::LoadTaskbandPins() {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Explorer\\Taskband", 0,
                      KEY_READ, &key) != ERROR_SUCCESS)
        return false;
    DWORD size = 0, type = 0;
    std::vector<BYTE> blob;
    if (RegQueryValueExW(key, L"Favorites", nullptr, &type, nullptr, &size) == ERROR_SUCCESS && type == REG_BINARY &&
        size > 5) {
        blob.resize(size);
        if (RegQueryValueExW(key, L"Favorites", nullptr, nullptr, blob.data(), &size) != ERROR_SUCCESS) blob.clear();
    }
    RegCloseKey(key);
    size_t added = 0;
    for (size_t p = 0; p + 5 <= blob.size() && blob[p] == 0x00;) {
        DWORD len = 0;
        memcpy(&len, &blob[p + 1], 4);
        if (len < 2 || p + 5 + len > blob.size()) break;
        auto pidl = reinterpret_cast<PCIDLIST_ABSOLUTE>(&blob[p + 5]);
        p += 5 + len;
        if (ILGetSize(pidl) > len) continue;  // malformed
        ComPtr<IShellItem2> item;
        if (FAILED(SHCreateItemFromIDList(pidl, IID_PPV_ARGS(&item)))) continue;
        PWSTR fs = nullptr;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &fs)) && fs) {  // a shortcut
            const std::wstring lnk = fs;
            CoTaskMemFree(fs);
            if (GetFileAttributesW(lnk.c_str()) != INVALID_FILE_ATTRIBUTES) {
                AddLinkPin(lnk);
                ++added;
            }
            continue;
        }
        std::wstring aumid;  // a packaged app: its AUMID is the AppsFolder parsing name
        PWSTR v = nullptr;
        if (SUCCEEDED(item->GetString(kPkeyAumid, &v)) && v) aumid = v;
        CoTaskMemFree(v);
        v = nullptr;
        if (aumid.empty() && SUCCEEDED(item->GetDisplayName(SIGDN_PARENTRELATIVEPARSING, &v)) && v) aumid = v;
        CoTaskMemFree(v);
        v = nullptr;
        if (aumid.empty() || aumid.find(L'!') == std::wstring::npos) continue;
        auto it = std::make_unique<Item>();
        it->kind = Item::kPinned;
        it->aumid = Lower(aumid);
        it->launch = it->iconSource = L"shell:AppsFolder\\" + aumid;
        if (SUCCEEDED(item->GetDisplayName(SIGDN_NORMALDISPLAY, &v)) && v) it->name = v;
        CoTaskMemFree(v);
        if (it->name.empty()) it->name = aumid;
        m_items.push_back(std::move(it));
        ++added;
    }
    return added > 0;
}

void Dock::AddLinkPin(const std::wstring& lnk) {
    auto it = std::make_unique<Item>();
    it->kind = Item::kPinned;
    it->name = Stem(lnk);
    if (const size_t p = it->name.rfind(L" ("); p != std::wstring::npos && it->name.back() == L')' &&
                                                p + 2 < it->name.size() && iswdigit(it->name[p + 2]))
        it->name.resize(p);  // "Claude (2)" -> "Claude"
    it->launch = it->iconSource = lnk;
    ComPtr<IShellLinkW> link;
    ComPtr<IPersistFile> pf;
    if (SUCCEEDED(CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link))) &&
        SUCCEEDED(link.As(&pf)) && SUCCEEDED(pf->Load(lnk.c_str(), STGM_READ))) {
        wchar_t target[MAX_PATH]{};
        if (link->GetPath(target, MAX_PATH, nullptr, 0) == S_OK) it->path = Lower(target);
        ComPtr<IPropertyStore> ps;
        if (SUCCEEDED(link.As(&ps))) it->aumid = Lower(ReadString(ps.Get(), kPkeyAumid));
    }
    m_items.push_back(std::move(it));
}

void Dock::LoadPins() {
    if (LoadTaskbandPins()) return;
    PWSTR appData = nullptr;
    if (FAILED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &appData))) return;
    const std::wstring dir =
        std::wstring(appData) + L"\\Microsoft\\Internet Explorer\\Quick Launch\\User Pinned\\TaskBar\\";
    CoTaskMemFree(appData);

    std::vector<std::pair<ULONGLONG, std::wstring>> files;
    WIN32_FIND_DATAW fd{};
    HANDLE find = FindFirstFileW((dir + L"*.lnk").c_str(), &fd);
    if (find == INVALID_HANDLE_VALUE) return;
    do {
        const ULONGLONG t = (static_cast<ULONGLONG>(fd.ftCreationTime.dwHighDateTime) << 32) |
                            fd.ftCreationTime.dwLowDateTime;
        files.emplace_back(t, dir + fd.cFileName);
    } while (FindNextFileW(find, &fd));
    FindClose(find);
    std::sort(files.begin(), files.end());  // pin order ~ creation order

    for (auto& [t, lnk] : files) AddLinkPin(lnk);
}

// ---------------------------------------------------------------- your own pins
namespace {
std::vector<std::wstring> ReadList(const wchar_t* key, const std::wstring& ini) {
    std::wstring buf(32768, L'\0');
    buf.resize(GetPrivateProfileStringW(L"Dock", key, L"", buf.data(), static_cast<DWORD>(buf.size()), ini.c_str()));
    std::vector<std::wstring> out;
    for (size_t a = 0; a <= buf.size();) {
        size_t b = buf.find(L'|', a);
        if (b == std::wstring::npos) b = buf.size();
        if (b > a) out.push_back(buf.substr(a, b - a));
        a = b + 1;
    }
    return out;
}
void WriteList(const wchar_t* key, const std::vector<std::wstring>& v, const std::wstring& ini) {
    std::wstring s;
    for (const auto& x : v) s += (s.empty() ? L"" : L"|") + x;
    IniWrite(L"Dock", key, s.c_str(), ini.c_str());
}
}  // namespace

// The key that names a pin: its launch target (shortcut, exe or shell:AppsFolder\id), lower case.
static std::wstring PinKey(const std::wstring& launch) { return Lower(launch); }

// ---------------------------------------------------------------- folder stacks
void Dock::ApplyFolders() {
    m_folders.clear();
    for (const std::wstring& entry : ReadList(L"Folders", m_settings.path)) {
        std::vector<std::wstring> parts;
        for (size_t a = 0; a <= entry.size();) {
            size_t b = entry.find(L'>', a);
            if (b == std::wstring::npos) b = entry.size();
            parts.push_back(entry.substr(a, b - a));
            a = b + 1;
        }
        if (parts.size() < 2 || parts[0].empty()) continue;
        m_folders.emplace_back(parts[0], std::vector<std::wstring>(parts.begin() + 1, parts.end()));
    }
    for (const auto& [name, keys] : m_folders) {
        auto first = m_items.end();
        std::vector<std::wstring> present;
        for (const std::wstring& k : keys) {
            auto it = std::find_if(m_items.begin(), m_items.end(), [&](const std::unique_ptr<Item>& p) {
                return p->kind == Item::kPinned && !p->folded && PinKey(p->launch) == k;
            });
            if (it == m_items.end()) continue;
            (*it)->folded = true;
            present.push_back(k);
            if (first == m_items.end() || it < first) first = it;
        }
        if (present.empty()) continue;
        auto f = std::make_unique<Item>();
        f->kind = Item::kFolder;
        f->name = name;
        f->members = std::move(present);
        m_items.insert(first, std::move(f));
    }
}

std::vector<Dock::Item*> Dock::FolderMembers(const Item& folder) const {
    std::vector<Item*> out;
    for (const std::wstring& k : folder.members)
        for (auto& p : m_items)
            if (p->kind == Item::kPinned && p->folded && PinKey(p->launch) == k) {
                out.push_back(p.get());
                break;
            }
    return out;
}

void Dock::SaveFolders() {
    std::vector<std::wstring> v;
    for (const auto& [name, keys] : m_folders) {
        if (keys.empty()) continue;
        std::wstring e = name;
        for (const auto& k : keys) e += L">" + k;
        v.push_back(e);
    }
    WriteList(L"Folders", v, m_settings.path);
}

void Dock::AddToFolder(Item* pin, const std::wstring& folderName) {
    const std::wstring key = PinKey(pin->launch);
    for (auto& f : m_folders) f.second.erase(std::remove(f.second.begin(), f.second.end(), key), f.second.end());
    std::wstring name = folderName;
    if (name.empty()) {  // "Folder", "Folder 2", ...
        for (int n = 1;; ++n) {
            name = n == 1 ? std::wstring(L"Folder") : L"Folder " + std::to_wstring(n);
            if (std::none_of(m_folders.begin(), m_folders.end(), [&](const auto& f) { return f.first == name; })) break;
        }
        m_folders.emplace_back(name, std::vector<std::wstring>{});
    }
    for (auto& f : m_folders)
        if (f.first == name) f.second.push_back(key);
    SaveFolders();
    ReloadItems();
}

void Dock::TakeOutOfFolder(Item* folder, const std::wstring& key) {
    for (auto& f : m_folders)
        if (f.first == folder->name) f.second.erase(std::remove(f.second.begin(), f.second.end(), key), f.second.end());
    SaveFolders();
    ReloadItems();
}

void Dock::Ungroup(Item* folder) {
    const std::wstring name = folder->name;
    m_folders.erase(std::remove_if(m_folders.begin(), m_folders.end(), [&](const auto& f) { return f.first == name; }),
                    m_folders.end());
    SaveFolders();
    ReloadItems();
}

void Dock::ApplyDockEdits() {
    const std::vector<std::wstring> hidden = ReadList(L"Hidden", m_settings.path), added = ReadList(L"Added", m_settings.path);
    for (auto& it : m_items) {
        if (it->kind != Item::kPinned) continue;
        if (std::find(hidden.begin(), hidden.end(), PinKey(it->launch)) != hidden.end()) it->removing = true;
    }
    m_volItem = nullptr;
    m_items.erase(std::remove_if(m_items.begin(), m_items.end(), [](const std::unique_ptr<Item>& it) {
                      return it->kind == Item::kPinned && it->removing;
                  }),
                  m_items.end());
    for (const std::wstring& launch : added) {
        const std::wstring key = PinKey(launch);
        if (std::any_of(m_items.begin(), m_items.end(), [&](const auto& it) { return PinKey(it->launch) == key; })) continue;
        if (key.size() > 4 && key.compare(key.size() - 4, 4, L".lnk") == 0) {
            if (GetFileAttributesW(launch.c_str()) != INVALID_FILE_ATTRIBUTES) AddLinkPin(launch);
            continue;
        }
        auto it = std::make_unique<Item>();
        it->kind = Item::kPinned;
        it->launch = it->iconSource = launch;
        constexpr wchar_t kApps[] = L"shell:appsfolder\\";
        if (key.rfind(kApps, 0) == 0) {  // an app from the launcher: a packaged app or a desktop app's id
            const std::wstring id = launch.substr(wcslen(kApps));
            ComPtr<IShellItem2> si;
            if (SUCCEEDED(SHCreateItemFromParsingName(launch.c_str(), nullptr, IID_PPV_ARGS(&si)))) {
                PWSTR v = nullptr;
                if (SUCCEEDED(si->GetDisplayName(SIGDN_NORMALDISPLAY, &v)) && v) it->name = v;
                CoTaskMemFree(v);
                v = nullptr;
                if (SUCCEEDED(si->GetString(kPkeyAumid, &v)) && v) it->aumid = Lower(v);
                CoTaskMemFree(v);
                v = nullptr;
                // desktop apps: their id is a path (often under a known folder); match windows by it
                if (SUCCEEDED(si->GetString(PKEY_Link_TargetParsingPath, &v)) && v) it->path = Lower(v);
                CoTaskMemFree(v);
            }
            if (it->aumid.empty() && id.find(L'!') != std::wstring::npos) it->aumid = Lower(id);
            if (it->name.empty()) it->name = Stem(id);
        } else {  // a program file
            it->path = key;
            it->name = Stem(launch);
        }
        m_items.push_back(std::move(it));
    }
}

void Dock::RemoveFromDock(Item* it) {
    const std::wstring key = PinKey(it->launch);
    std::vector<std::wstring> hidden = ReadList(L"Hidden", m_settings.path), added = ReadList(L"Added", m_settings.path);
    const size_t before = added.size();
    added.erase(std::remove_if(added.begin(), added.end(), [&](const std::wstring& a) { return PinKey(a) == key; }), added.end());
    if (added.size() != before) WriteList(L"Added", added, m_settings.path);
    else if (std::find(hidden.begin(), hidden.end(), key) == hidden.end()) {  // a taskbar pin: hide it here only
        hidden.push_back(key);
        WriteList(L"Hidden", hidden, m_settings.path);
    }
    ReloadItems();
}

void Dock::KeepInDock(Item* it) {
    std::wstring launch = it->launch;
    if (launch.empty()) launch = !it->aumid.empty() ? L"shell:AppsFolder\\" + it->aumid : it->path;
    if (!launch.empty()) AddApp(launch);
}

void Dock::AddApp(const std::wstring& launch) {
    const std::wstring key = PinKey(launch);
    std::vector<std::wstring> hidden = ReadList(L"Hidden", m_settings.path), added = ReadList(L"Added", m_settings.path);
    const size_t h = hidden.size();
    hidden.erase(std::remove(hidden.begin(), hidden.end(), key), hidden.end());
    if (hidden.size() != h) WriteList(L"Hidden", hidden, m_settings.path);  // a hidden taskbar pin comes back
    else if (std::none_of(added.begin(), added.end(), [&](const std::wstring& a) { return PinKey(a) == key; })) {
        added.push_back(launch);
        WriteList(L"Added", added, m_settings.path);
    }
    if (m_hwnd) ReloadItems();
}

void Dock::ScheduleScan(UINT ms) { SetTimer(m_hwnd, kTimerScan, ms, nullptr); }

void Dock::Rescan() {
    KillTimer(m_hwnd, kTimerScan);
    std::vector<HWND> hwnds;
    EnumWindows(
        [](HWND h, LPARAM lp) -> BOOL {
            if (IsTaskbarWindow(h)) reinterpret_cast<std::vector<HWND>*>(lp)->push_back(h);
            return TRUE;
        },
        reinterpret_cast<LPARAM>(&hwnds));

    std::map<DWORD, ProcInfo> procs;
    for (auto& it : m_items) it->windows.clear();
    for (HWND h : hwnds) {
        DWORD pid = 0;
        wchar_t cls[64]{};
        GetClassNameW(h, cls, 64);
        if (!wcscmp(cls, L"ApplicationFrameWindow")) {  // UWP host: the app runs in a child CoreWindow
            HWND core = FindWindowExW(h, nullptr, L"Windows.UI.Core.CoreWindow", nullptr);
            if (core) GetWindowThreadProcessId(core, &pid);
        } else {
            GetWindowThreadProcessId(h, &pid);
        }
        ProcInfo pi;
        if (pid) {
            auto found = procs.find(pid);
            if (found == procs.end()) found = procs.emplace(pid, QueryProcess(pid)).first;
            pi = found->second;
        }
        std::wstring aumidRaw = WindowAumid(h);
        const bool packaged = !pi.aumid.empty();
        if (aumidRaw.empty()) aumidRaw = pi.aumid;
        if (aumidRaw.empty() && pi.path.empty()) continue;  // can't identify it
        const std::wstring path = Lower(pi.path), aumid = Lower(aumidRaw);

        Item* match = nullptr;
        for (auto& it : m_items)
            if (it->Matches(path, aumid)) {
                match = it.get();
                break;
            }
        if (!match) {
            auto it = std::make_unique<Item>();
            it->kind = Item::kRunning;
            it->path = path;
            it->aumid = aumid;
            if (packaged || pi.path.empty()) {
                it->launch = it->iconSource = L"shell:AppsFolder\\" + aumidRaw;
                it->name = ShellName(it->iconSource, false);
            } else {
                it->launch = it->iconSource = pi.path;
                it->name = ShellName(pi.path, true);
            }
            if (it->name.empty()) it->name = pi.path.empty() ? aumidRaw : Stem(pi.path);
            ConfigureSprings(*it);
            it->scale.SetImmediate(1.f);
            it->press.SetImmediate(1.f);
            it->appear.SetImmediate(0.f);
            match = it.get();
            // running apps go before the Downloads / Recycle Bin stacks
            auto pos = std::find_if(m_items.begin(), m_items.end(), [](const std::unique_ptr<Item>& p) {
                return p->kind == Item::kDownloads || p->kind == Item::kTrash;
            });
            m_items.insert(pos, std::move(it));
        }
        match->windows.push_back(h);
    }

    const double now = Now();
    bool waitingForLaunch = false;
    for (auto& it : m_items) {
        const bool running = !it->windows.empty();
        it->run.target = running ? 1.f : 0.f;
        if (it->kind == Item::kRunning) {
            it->removing = !running;
            it->appear.target = running ? 1.f : 0.f;
        }
        if (it->folded) it->appear.target = running ? 1.f : 0.f;  // a running app from a folder shows itself
        if (now < it->bounceEnd) {
            if (running)  // the app is up: finish the current hop and land
                it->bounceEnd = it->bounceStart + std::ceil((now - it->bounceStart) / kHop) * kHop;
            else
                waitingForLaunch = true;
        }
    }
    if (waitingForLaunch) ScheduleScan(400);  // Store apps appear cloaked first; look again
    UpdateActive(GetForegroundWindow());
    ComputeBase();
    UpdateMagnify();
    if (m_hover && !Alive(m_hover)) m_hover = nullptr;
    Kick();
}

void Dock::UpdateActive(HWND fg) {
    for (auto& it : m_items) it->act.target = it->Owns(fg) ? 1.f : 0.f;
    Kick();
}

void Dock::Bounce(Item* it, int hops) {
    const double now = Now();
    if (now >= it->bounceEnd) it->bounceStart = now;
    it->bounceEnd = it->bounceStart + std::ceil((now - it->bounceStart) / kHop + hops) * kHop;
    Kick();
}

void Dock::Launch(Item* it) {
    if (it->launch.empty()) return;
    ShellAsync::Open(nullptr, it->launch.c_str(), nullptr, nullptr, SW_SHOWNORMAL);  // off the UI thread
    Bounce(it, 6);  // until its window shows up (or ~4 s)
    ScheduleScan(500);
}

void Dock::Activate(Item* it) {
    if (it->kind == Item::kFolder) {
        if (m_popup.IsShown() && m_popup.IsFiles() && m_openFolder == it) {
            m_popup.Hide();
            m_openFolder = nullptr;
        } else {
            std::vector<std::pair<std::wstring, std::wstring>> apps;
            for (Item* p : FolderMembers(*it)) apps.emplace_back(p->name, p->launch);
            const POINT a = PopupAnchor(it);
            m_popup.ShowApps(it->name, apps, a.x, a.y);
            m_openFolder = it;
        }
        return;
    }
    if (it->kind == Item::kDownloads) {
        if (m_popup.IsShown() && m_popup.IsFiles()) {
            m_popup.Hide();
        } else {
            const POINT a = PopupAnchor(it);
            m_popup.ShowFiles(it->name, m_downloads, a.x, a.y);
        }
        return;
    }
    if (it->kind == Item::kTrash) {
        ShellAsync::Open(L"open", it->launch.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    if (it->kind == Item::kSearch) {
        if (onSearch) onSearch();
        return;
    }
    if (it->kind == Item::kStart && onStart) {  // straight to our launcher: a faked Win key could reach Windows' Start
        onStart();
        return;
    }
    if (it->kind == Item::kStart) {
        INPUT in[2]{};
        in[0].type = in[1].type = INPUT_KEYBOARD;
        in[0].ki.wVk = in[1].ki.wVk = VK_LWIN;
        in[1].ki.dwFlags = KEYEVENTF_KEYUP;
        SendInput(2, in, sizeof(INPUT));
        return;
    }
    if (it->windows.empty()) {
        Launch(it);
        return;
    }
    auto focus = [](HWND h) {
        if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
        if (!SetForegroundWindow(h)) SwitchToThisWindow(h, TRUE);
    };
    if (it->windows.size() > 1) {  // several windows: show them all and let the click on one decide
        const POINT a = PopupAnchor(it);
        m_popup.ShowWindows(it->windows, a.x, a.y, it->launch);
    } else if (it->Owns(m_fgAtPress)) {
        ShowWindowAsync(m_fgAtPress, SW_MINIMIZE);  // click the focused app again: minimize
    } else {
        focus(it->windows.front());
    }
}

void Dock::ItemMenu(Item* it, POINT pt) {
    if (it->kind == Item::kDownloads || it->kind == Item::kTrash) {
        const bool trash = it->kind == Item::kTrash;
        const std::wstring launch = it->launch;
        HMENU menu = CreatePopupMenu();
        AppendMenuW(menu, MF_STRING, 1, trash ? L"Open Recycle Bin" : L"Open Downloads folder");
        if (trash) {
            RefreshTrash();
            AppendMenuW(menu, MF_STRING | (m_trashFull ? 0u : MF_GRAYED), 2, L"Empty Recycle Bin...");
        }
        m_menuOpen = true;
        SetForegroundWindow(m_menuOwner);
        const UINT cmd = GlassMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_BOTTOMALIGN | TPM_CENTERALIGN, pt.x, pt.y, m_menuOwner);
        PostMessageW(m_menuOwner, WM_NULL, 0, 0);
        DestroyMenu(menu);
        m_menuOpen = false;
        if (cmd == 1) ShellAsync::Open(L"open", launch.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        if (cmd == 2) {
            SHEmptyRecycleBinW(m_menuOwner, nullptr, 0);  // Windows asks for confirmation itself
            RefreshTrash();
        }
        SetTimer(m_hwnd, kTimerHide, 450, nullptr);
        return;
    }
    if (it->kind == Item::kFolder) {
        enum : UINT { kOut = 1, kUngroup = 100 };
        const std::vector<Item*> members = FolderMembers(*it);
        std::vector<std::wstring> keys;
        HMENU menu = CreatePopupMenu();
        for (size_t i = 0; i < members.size() && i < 20; ++i) {
            keys.push_back(PinKey(members[i]->launch));
            AppendMenuW(menu, MF_STRING, kOut + static_cast<UINT>(i), (L"Take out " + members[i]->name).c_str());
        }
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING, kUngroup, L"Ungroup folder");
        m_menuOpen = true;
        m_popup.Hide();
        SetForegroundWindow(m_menuOwner);
        const UINT cmd = GlassMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_BOTTOMALIGN |
                                                    TPM_CENTERALIGN, pt.x, pt.y, m_menuOwner);
        PostMessageW(m_menuOwner, WM_NULL, 0, 0);
        DestroyMenu(menu);
        m_menuOpen = false;
        SetTimer(m_hwnd, kTimerHide, 450, nullptr);
        if (!Alive(it)) return;
        if (cmd >= kOut && cmd < kOut + keys.size()) TakeOutOfFolder(it, keys[cmd - kOut]);
        else if (cmd == kUngroup) Ungroup(it);
        return;
    }
    enum : UINT { kWin = 1, kOpen = 100, kClose = 101 };
    const std::vector<HWND> windows = it->windows;  // the item may change while the menu is open
    Item* target = it;
    HMENU menu = CreatePopupMenu();
    for (size_t i = 0; i < windows.size() && i < 12; ++i) {
        wchar_t title[96]{};
        GetWindowTextW(windows[i], title, 96);
        AppendMenuW(menu, MF_STRING, kWin + i, title[0] ? title : it->name.c_str());
    }
    if (!windows.empty()) AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    if (!it->launch.empty())
        AppendMenuW(menu, MF_STRING, kOpen, windows.empty() ? (L"Open " + it->name).c_str() : L"New window");
    enum : UINT { kRemove = 102, kKeep = 103 };
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    enum : UINT { kNewFolder = 104, kToFolder = 110, kOutOfFolder = 105 };
    std::vector<std::wstring> folderNames;
    if (it->kind == Item::kPinned) {
        if (it->folded) {
            AppendMenuW(menu, MF_STRING, kOutOfFolder, L"Take out of folder");
        } else {
            for (const auto& f : m_folders)
                if (!f.second.empty() && folderNames.size() < 6) folderNames.push_back(f.first);
            for (size_t i = 0; i < folderNames.size(); ++i)
                AppendMenuW(menu, MF_STRING, kToFolder + static_cast<UINT>(i), (L"Add to " + folderNames[i]).c_str());
            AppendMenuW(menu, MF_STRING, kNewFolder, L"Add to new folder");
        }
    }
    if (it->kind == Item::kPinned) AppendMenuW(menu, MF_STRING, kRemove, L"Remove from Dock");
    else if (it->kind == Item::kRunning && (!it->path.empty() || !it->aumid.empty())) AppendMenuW(menu, MF_STRING, kKeep, L"Keep in Dock");
    if (!windows.empty())
        AppendMenuW(menu, MF_STRING, kClose, windows.size() == 1 ? L"Close window" : L"Close all windows");

    m_menuOpen = true;
    m_popup.Hide();
    SetForegroundWindow(m_menuOwner);
    const UINT cmd = GlassMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY | TPM_BOTTOMALIGN |
                                                TPM_CENTERALIGN, pt.x, pt.y, m_menuOwner);
    PostMessageW(m_menuOwner, WM_NULL, 0, 0);
    DestroyMenu(menu);
    m_menuOpen = false;
    SetTimer(m_hwnd, kTimerHide, 450, nullptr);

    if (cmd >= kWin && cmd < kWin + windows.size()) {
        HWND h = windows[cmd - kWin];
        if (IsIconic(h)) ShowWindowAsync(h, SW_RESTORE);
        if (!SetForegroundWindow(h)) SwitchToThisWindow(h, TRUE);
    } else if (cmd == kOpen && Alive(target)) {
        Launch(target);
    } else if (cmd == kClose) {
        for (HWND h : windows) PostMessageW(h, WM_CLOSE, 0, 0);
    } else if (cmd == kRemove && Alive(target)) {
        RemoveFromDock(target);
    } else if (cmd == kKeep && Alive(target)) {
        KeepInDock(target);
    } else if (cmd == kNewFolder && Alive(target)) {
        AddToFolder(target, L"");
    } else if (cmd >= kToFolder && cmd < kToFolder + folderNames.size() && Alive(target)) {
        AddToFolder(target, folderNames[cmd - kToFolder]);
    } else if (cmd == kOutOfFolder && Alive(target)) {
        const std::wstring key = PinKey(target->launch);
        for (auto& p : m_items)
            if (p->kind == Item::kFolder &&
                std::find(p->members.begin(), p->members.end(), key) != p->members.end()) {
                TakeOutOfFolder(p.get(), key);
                break;
            }
    }
}

// ---------------------------------------------------------------- frame

void Dock::Tick() {
    if (m_popup.IsAnimating()) m_popup.Tick();
    if (m_animating) TickDock();
}

void Dock::TickDock() {
    if (!m_hwnd) {
        m_animating = false;
        return;
    }
    LARGE_INTEGER now;
    now = FrameClock::Time();
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f);
    const double t = Now();

    if (m_hover) {
        m_tipX.target = m_hover->x;
        m_tipBottom = m_hover->top - 8.f;
    }

    bool settled = true;
    auto step = [&](Spring& s) {
        s.Step(dt);
        settled = settled && s.Settled();
    };
    for (auto& it : m_items) {
        step(it->scale);
        step(it->appear);
        step(it->run);
        step(it->act);
        step(it->press);
        step(it->hov);
    }
    step(m_sepA);
    step(m_tipA);
    step(m_tipX);
    if (!m_slidingOut) step(m_showA);

    // drop running apps that finished fading out
    const auto gone = std::remove_if(m_items.begin(), m_items.end(), [this](const std::unique_ptr<Item>& it) {
        return it->removing && it->appear.target == 0.f && it->appear.value < 0.02f && it.get() != m_pressed &&
               it.get() != m_hover && it.get() != m_volItem;
    });
    if (gone != m_items.end()) {
        m_items.erase(gone, m_items.end());
        ComputeBase();
    }

    bool bouncing = false;
    for (auto& it : m_items) bouncing = bouncing || t < it->bounceEnd;
    if (settled && !bouncing) {
        for (auto& it : m_items) {
            it->scale.Snap();
            it->appear.Snap();
            it->run.Snap();
            it->act.Snap();
            it->press.Snap();
            it->hov.Snap();
        }
        // at rest: make the sharp copies at exactly the size the icons are drawn (after any fitting)
        const UINT want = std::max(16u, static_cast<UINT>(std::lround(IconSize() * m_fit * m_dpi / 96.f)));
        if (want != m_restPx) {
            m_restPx = want;
            settled = false;  // one more frame with the new copies
        }
        m_sepA.Snap();
        m_tipA.Snap();
        m_tipX.Snap();
        if (!m_slidingOut) m_showA.Snap();
    }

    ComputeRendered(t);
    Render(t);
    UpdateRegion();
    const bool was = m_animating;
    m_animating = !(settled && !bouncing) || m_iconsPending || m_renderer.Dropped();
    if (was && !m_animating && onIdle) onIdle();
}

// ---------------------------------------------------------------- messages

LRESULT CALLBACK Dock::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = reinterpret_cast<Dock*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<Dock*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Dock::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == m_shellMsg && m_shellMsg) {
        if (wp == HSHELL_FLASH) {  // an app wants attention: hop its icon
            for (auto& it : m_items)
                if (it->Owns(reinterpret_cast<HWND>(lp))) Bounce(it.get(), 2);
            return 0;
        }
        switch (wp & 0x7FFF) {
        case HSHELL_WINDOWCREATED:
        case HSHELL_WINDOWDESTROYED:
        case HSHELL_WINDOWREPLACED:
            ScheduleScan(120);
            break;
        case HSHELL_WINDOWACTIVATED: {  // also HSHELL_RUDEAPPACTIVATED
            HWND h = reinterpret_cast<HWND>(lp);
            bool known = false;
            for (auto& it : m_items) known = known || it->Owns(h);
            if (!known && h && IsTaskbarWindow(h)) ScheduleScan(60);
            UpdateActive(h);
            break;
        }
        }
        return 0;
    }

    const float s = m_dpi / 96.f;
    switch (msg) {
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        m_mouseX = GET_X_LPARAM(lp) / s;
        m_mouseY = GET_Y_LPARAM(lp) / s;
        // hidden: brushing the bottom edge on the way to a scrollbar shouldn't pop the dock up;
        // it comes back once the pointer rests there for a moment
        if (!m_hovered && m_settings.dockHide != 0 && m_showA.target < 0.5f) {
            if (!m_revealPending) {
                m_revealPending = true;
                SetTimer(m_hwnd, kTimerReveal, 180, nullptr);
            }
            return 0;
        }
        if (!m_hovered) {
            m_hovered = true;
            m_backdrop->SetFast(m_bdTarget, true);
            KillTimer(m_hwnd, kTimerHide);
            KillTimer(m_hwnd, kTimerPreviewHide);
            UpdateShown();
            RefreshTrash();
            if (onWake) onWake();
        }
        UpdateMagnify();
        UpdateHover();
        return 0;
    }
    case WM_MOUSELEAVE:
        if (m_revealPending) {
            m_revealPending = false;
            KillTimer(m_hwnd, kTimerReveal);
        }
        m_tracking = m_hovered = false;
        m_backdrop->SetFast(m_bdTarget, false);
        if (m_pressed && Alive(m_pressed)) m_pressed->press.target = 1.f;
        m_pressed = nullptr;
        UpdateMagnify();
        UpdateHover();
        SetTimer(m_hwnd, kTimerHide, 450, nullptr);
        if (m_popup.IsShown()) SetTimer(m_hwnd, kTimerPreviewHide, 300, nullptr);
        return 0;
    case WM_LBUTTONDOWN:
        m_fgAtPress = GetForegroundWindow();
        m_pressed = HitItem();
        if (m_pressed) m_pressed->press.target = 0.84f;
        Kick();
        return 0;
    case WM_LBUTTONUP: {
        Item* hit = HitItem();
        Item* pressed = m_pressed && Alive(m_pressed) ? m_pressed : nullptr;
        m_pressed = nullptr;
        if (pressed) {
            pressed->press.target = 1.f;
            pressed->press.velocity += 2.5f;  // springs back past full size: a soft "boing"
            if (pressed == hit) {
                KillTimer(m_hwnd, kTimerPreview);
                if (pressed->kind != Item::kDownloads && pressed->kind != Item::kFolder) m_popup.Hide();
                Activate(pressed);
            }
        }
        Kick();
        return 0;
    }
    case WM_MOUSEWHEEL: {
        // wheel over a running app: that app's volume (5% a notch), not the whole system's
        static int acc = 0;
        acc += GET_WHEEL_DELTA_WPARAM(wp);
        const int notches = acc / WHEEL_DELTA;
        acc -= notches * WHEEL_DELTA;
        if (notches) NudgeVolume(m_hover && Alive(m_hover) ? m_hover : nullptr, notches);
        return 0;
    }
    case WM_RBUTTONUP: {
        POINT pt{GET_X_LPARAM(lp), GET_Y_LPARAM(lp)};
        ClientToScreen(m_hwnd, &pt);
        Item* hit = HitItem();
        if (hit && hit->kind != Item::kStart && hit->kind != Item::kSearch) {
            const POINT anchor{static_cast<LONG>(pt.x), static_cast<LONG>(pt.y - 12 * s)};
            ItemMenu(hit, anchor);
        } else if (onContextMenu) {
            onContextMenu(pt);
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerSlide) {
            SlideDone();
            return 0;
        }
        switch (wp) {
        case kTimerScan:
            Rescan();
            break;
        case kTimerReveal: {
            KillTimer(m_hwnd, kTimerReveal);
            m_revealPending = false;
            POINT pt;
            RECT wr;
            if (GetCursorPos(&pt) && GetWindowRect(m_hwnd, &wr) && PtInRect(&wr, pt) && WindowFromPoint(pt) == m_hwnd &&
                !m_hovered) {
                m_hovered = true;
                m_backdrop->SetFast(m_bdTarget, true);
                KillTimer(m_hwnd, kTimerHide);
                UpdateShown();
                RefreshTrash();
                if (onWake) onWake();
            }
            break;
        }
        case kTimerVolume:
            KillTimer(m_hwnd, kTimerVolume);
            m_volItem = nullptr;
            m_volPct = -1;
            m_tipText.clear();
            RefreshTip();
            Kick();
            break;
        case kTimerHide:
            KillTimer(m_hwnd, kTimerHide);
            UpdateShown();
            break;
        case kTimerCover:
            CheckCovered();
            break;
        case kTimerPreview:
            KillTimer(m_hwnd, kTimerPreview);
            if (m_hovered && m_hover && Alive(m_hover) && !m_hover->windows.empty()) {
                const POINT a = PopupAnchor(m_hover);
                m_popup.ShowWindows(m_hover->windows, a.x, a.y, m_hover->launch);
            }
            break;
        case kTimerPreviewHide:
            KillTimer(m_hwnd, kTimerPreviewHide);
            if (!m_popup.IsHovered() &&
                (!m_hovered || (!m_popup.IsFiles() && (!m_hover || m_hover->windows.empty()))))
                m_popup.Hide();
            break;
        case kTimerPins:
            KillTimer(m_hwnd, kTimerPins);
            ReloadItems();
            break;
        }
        return 0;
    case kMsgPins:
        SetTimer(m_hwnd, kTimerPins, 600, nullptr);  // Explorer writes the value a few times in a row
        return 0;
    case kMsgIcon:
        OnIconLoaded(lp);
        return 0;
    case kMsgTrash:
        ApplyTrash(wp != 0);
        return 0;
    case kMsgAppBar:
        if (wp == ABN_FULLSCREENAPP) {  // hide for full-screen video, games, presentations
            // Our own full-screen surfaces (the start menu's click-catcher) are not a full-screen app.
            DWORD pid = 0;
            GetWindowThreadProcessId(GetForegroundWindow(), &pid);
            if (lp != 0 && pid == GetCurrentProcessId()) return 0;
            m_fullscreen = lp != 0;
            ApplyVisibility();
            if (onFullscreenHint) onFullscreenHint();
        } else if (wp == ABN_POSCHANGED) {
            Layout();
        }
        return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        Layout();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        Kick();
        return 0;
    case WM_DESTROY:
        DeregisterShellHookWindow(m_hwnd);
        RegisterAppBar(false);
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}


