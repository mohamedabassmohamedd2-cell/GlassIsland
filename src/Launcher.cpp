#include "FrameClock.h"
#include "GlassMenu.h"
#include "Launcher.h"
#include "ShellAsync.h"
#include "LauncherCalc.h"
#include "LauncherSearch.h"
#include "L10n.h"
#include "Convert.h"
#include "Theme.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlobj.h>
#include <powrprof.h>
#define SECURITY_WIN32
#include <security.h>
#include <secext.h>
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <ctime>
#include <cwctype>
#include "Log.h"
#include <tlhelp32.h>
#include <psapi.h>
#include <mutex>
#include <thread>
#include <atomic>
#include "LauncherInternal.h"

using namespace LauncherDetail;

namespace {

// --------------------------------------------------------------- settings index
struct SettingPage {
    const wchar_t *name, *keywords, *uri;
};
constexpr SettingPage kSettings[] = {
    {L"Wi-Fi", L"wifi wireless network internet", L"ms-settings:network-wifi"},
    {L"Bluetooth & devices", L"bluetooth devices pair headphones mouse keyboard", L"ms-settings:bluetooth"},
    {L"Network & internet", L"network internet ethernet ip proxy", L"ms-settings:network"},
    {L"Mobile hotspot", L"hotspot tethering share internet", L"ms-settings:network-mobilehotspot"},
    {L"Airplane mode", L"airplane flight mode", L"ms-settings:network-airplanemode"},
    {L"VPN", L"vpn", L"ms-settings:network-vpn"},
    {L"Display", L"display screen resolution scale brightness monitor hdr", L"ms-settings:display"},
    {L"Night light", L"night light blue light warm", L"ms-settings:nightlight"},
    {L"Sound", L"sound audio volume speaker microphone output input", L"ms-settings:sound"},
    {L"Notifications", L"notifications alerts banners", L"ms-settings:notifications"},
    {L"Focus", L"focus do not disturb quiet", L"ms-settings:quiethours"},
    {L"Power & battery", L"power battery sleep screen off energy", L"ms-settings:powersleep"},
    {L"Energy saver", L"battery saver energy saver", L"ms-settings:batterysaver"},
    {L"Storage", L"storage disk space cleanup drive", L"ms-settings:storagesense"},
    {L"Multitasking", L"snap windows virtual desktops alt tab", L"ms-settings:multitasking"},
    {L"Clipboard", L"clipboard history copy paste", L"ms-settings:clipboard"},
    {L"About this PC", L"about pc name specs windows version rename", L"ms-settings:about"},
    {L"Personalization", L"personalize look", L"ms-settings:personalization"},
    {L"Background", L"wallpaper background desktop picture", L"ms-settings:personalization-background"},
    {L"Colors", L"colors accent dark mode light mode transparency", L"ms-settings:colors"},
    {L"Themes", L"themes cursor icons", L"ms-settings:themes"},
    {L"Lock screen", L"lock screen", L"ms-settings:lockscreen"},
    {L"Taskbar", L"taskbar", L"ms-settings:taskbar"},
    {L"Fonts", L"fonts typeface", L"ms-settings:fonts"},
    {L"Installed apps", L"apps uninstall programs remove", L"ms-settings:appsfeatures"},
    {L"Default apps", L"default apps browser open with file type", L"ms-settings:defaultapps"},
    {L"Startup apps", L"startup apps boot login", L"ms-settings:startupapps"},
    {L"Your info", L"account user profile email", L"ms-settings:yourinfo"},
    {L"Sign-in options", L"sign in password pin windows hello fingerprint face", L"ms-settings:signinoptions"},
    {L"Date & time", L"date time clock timezone", L"ms-settings:dateandtime"},
    {L"Language & region", L"language region format keyboard input", L"ms-settings:regionlanguage"},
    {L"Typing", L"typing autocorrect touch keyboard", L"ms-settings:typing"},
    {L"Mouse", L"mouse pointer cursor scroll speed", L"ms-settings:mousetouchpad"},
    {L"Touchpad", L"touchpad gestures trackpad", L"ms-settings:devices-touchpad"},
    {L"Printers & scanners", L"printer scanner print", L"ms-settings:printers"},
    {L"Game mode", L"gaming game mode xbox", L"ms-settings:gaming-gamemode"},
    {L"Accessibility", L"accessibility narrator magnifier contrast", L"ms-settings:easeofaccess"},
    {L"Privacy & security", L"privacy security permissions", L"ms-settings:privacy"},
    {L"Camera permissions", L"camera webcam privacy", L"ms-settings:privacy-webcam"},
    {L"Microphone permissions", L"microphone mic privacy", L"ms-settings:privacy-microphone"},
    {L"Location", L"location gps", L"ms-settings:privacy-location"},
    {L"Windows Security", L"antivirus defender virus firewall", L"windowsdefender:"},
    {L"Windows Update", L"update upgrade patch", L"ms-settings:windowsupdate"},
    {L"Recovery", L"reset recovery restore", L"ms-settings:recovery"},
    {L"For developers", L"developer mode", L"ms-settings:developers"},
    {L"Control Panel", L"control panel classic", L"control"},
    {L"Settings", L"settings preferences options", L"ms-settings:"},
};

// Chrome / Edge bookmarks, read once in the background; local files only, nothing leaves the PC.
struct Bookmark { std::wstring name, url, lower; };
std::mutex g_bmLock;
std::vector<Bookmark> g_bookmarks;
std::atomic<bool> g_bmLoading{false};
std::thread g_bmThread;

std::wstring JsonString(const std::string& line, size_t from) {  // the "..." starting at line[from]
    std::string out;
    for (size_t i = from; i < line.size(); ++i) {
        const char c = line[i];
        if (c == '"') break;
        if (c == '\\' && i + 1 < line.size()) {
            const char e = line[++i];
            if (e == 'u' && i + 4 < line.size()) {
                const unsigned cp = static_cast<unsigned>(strtoul(line.substr(i + 1, 4).c_str(), nullptr, 16));
                i += 4;
                if (cp < 0x80) out += static_cast<char>(cp);
                else if (cp < 0x800) { out += static_cast<char>(0xC0 | cp >> 6); out += static_cast<char>(0x80 | (cp & 63)); }
                else { out += static_cast<char>(0xE0 | cp >> 12); out += static_cast<char>(0x80 | (cp >> 6 & 63)); out += static_cast<char>(0x80 | (cp & 63)); }
            } else {
                out += e == 'n' ? '\n' : e == 't' ? '\t' : e;
            }
        } else {
            out += c;
        }
    }
    const int n = MultiByteToWideChar(CP_UTF8, 0, out.data(), static_cast<int>(out.size()), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, out.data(), static_cast<int>(out.size()), w.data(), n);
    return w;
}

void LoadBookmarks() {
    if (g_bmLoading.exchange(true)) return;
    g_bmThread = std::thread([] {
        wchar_t local[MAX_PATH]{};
        if (!GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH)) return;
        const wchar_t* files[] = {L"\\Google\\Chrome\\User Data\\Default\\Bookmarks",
                                  L"\\Microsoft\\Edge\\User Data\\Default\\Bookmarks",
                                  L"\\BraveSoftware\\Brave-Browser\\User Data\\Default\\Bookmarks"};
        std::vector<Bookmark> all;
        for (const wchar_t* f : files) {
            HANDLE h = CreateFileW((std::wstring(local) + f).c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                                   OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;
            LARGE_INTEGER size{};
            std::string text;
            if (GetFileSizeEx(h, &size) && size.QuadPart > 0 && size.QuadPart < 32 * 1024 * 1024) {
                text.resize(static_cast<size_t>(size.QuadPart));
                DWORD got = 0;
                if (!ReadFile(h, text.data(), static_cast<DWORD>(text.size()), &got, nullptr)) got = 0;
                text.resize(got);
            }
            CloseHandle(h);
            std::wstring name;
            bool isUrl = false;
            for (size_t p = 0; p < text.size();) {  // pretty-printed JSON: one key per line
                size_t e = text.find('\n', p);
                if (e == std::string::npos) e = text.size();
                const std::string line = text.substr(p, e - p);
                p = e + 1;
                const size_t k = line.find_first_not_of(" \t");
                if (k == std::string::npos) continue;
                if (!line.compare(k, 9, "\"name\": \"")) name = JsonString(line, k + 9), isUrl = false;
                else if (!line.compare(k, 13, "\"type\": \"url\"")) isUrl = true;
                else if (isUrl && !line.compare(k, 8, "\"url\": \"")) {
                    Bookmark b{name, JsonString(line, k + 8), L""};
                    b.lower = Lower(b.name + L" " + b.url);
                    if (!b.url.empty() && all.size() < 5000) all.push_back(std::move(b));
                    isUrl = false;
                }
            }
        }
        std::lock_guard<std::mutex> lock(g_bmLock);
        g_bookmarks = std::move(all);
    });
}

// "kill notepad": the running apps with windows whose exe matches
std::vector<std::pair<DWORD, std::wstring>> MatchingProcesses(const std::wstring& name) {
    std::vector<std::pair<DWORD, std::wstring>> out;
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{sizeof(pe)};
    const DWORD self = GetCurrentProcessId();
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        if (pe.th32ProcessID == self || pe.th32ProcessID == 0) continue;
        const std::wstring exe = Lower(pe.szExeFile);
        if (exe.find(name) == std::wstring::npos) continue;
        bool hasWindow = false;
        struct Ctx { DWORD pid; bool* found; } c{pe.th32ProcessID, &hasWindow};
        EnumWindows([](HWND w, LPARAM lp) -> BOOL {
            auto* c = reinterpret_cast<Ctx*>(lp);
            DWORD pid = 0;
            GetWindowThreadProcessId(w, &pid);
            if (pid == c->pid && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) { *c->found = true; return FALSE; }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&c));
        if (hasWindow) {
            std::wstring label = pe.szExeFile;
            if (HANDLE p = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID)) {
                PROCESS_MEMORY_COUNTERS pmc{sizeof(pmc)};
                if (GetProcessMemoryInfo(p, &pmc, sizeof(pmc))) {
                    wchar_t mb[32];
                    swprintf_s(mb, L"  \u00B7  %.0f MB", pmc.WorkingSetSize / 1048576.0);
                    label += mb;
                }
                CloseHandle(p);
            }
            out.push_back({pe.th32ProcessID, label});
        }
        if (out.size() >= 4) break;
    }
    CloseHandle(snap);
    return out;
}

std::wstring UrlEncode(const std::wstring& s) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
    std::string u(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), u.data(), n, nullptr, nullptr);
    std::wstring out;
    for (unsigned char c : u) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += static_cast<wchar_t>(c);
        else if (c == ' ') out += L'+';
        else {
            wchar_t b[4];
            swprintf_s(b, L"%%%02X", c);
            out += b;
        }
    }
    return out;
}

std::wstring ShortFolder(const std::wstring& folder) {
    wchar_t profile[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH);
    if (n && n < MAX_PATH && folder.size() >= n && !_wcsnicmp(folder.c_str(), profile, n))
        return folder.size() == n ? L"Home" : folder.substr(n + 1);
    return folder;
}

void CopyText(HWND owner, const std::wstring& s) {
    if (!OpenClipboard(owner)) return;
    EmptyClipboard();
    const size_t bytes = (s.size() + 1) * sizeof(wchar_t);
    if (HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes)) {
        memcpy(GlobalLock(h), s.c_str(), bytes);
        GlobalUnlock(h);
        if (!SetClipboardData(CF_UNICODETEXT, h)) GlobalFree(h);
    }
    CloseClipboard();
}

std::wstring PasteText(HWND owner) {
    std::wstring s;
    if (!OpenClipboard(owner)) return s;
    if (HANDLE h = GetClipboardData(CF_UNICODETEXT)) {
        if (auto* p = static_cast<const wchar_t*>(GlobalLock(h))) {
            s = p;
            GlobalUnlock(h);
        }
    }
    CloseClipboard();
    const size_t nl = s.find_first_of(L"\r\n");
    if (nl != std::wstring::npos) s.resize(nl);
    return s;
}

bool EnableShutdownPrivilege() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) return false;
    TOKEN_PRIVILEGES tp{1};
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    const bool ok = AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr) && GetLastError() == ERROR_SUCCESS;
    CloseHandle(token);
    return ok;
}

}  // namespace

// =============================================================== lifecycle

Launcher::~Launcher() {
    if (g_bmThread.joinable()) g_bmThread.join();
    m_data.Stop();
    if (m_hwnd) DestroyWindow(m_hwnd);
}

bool Launcher::Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop) {
    m_settings = settings;
    m_backdrop = backdrop;
    QueryPerformanceFrequency(&m_freq);

    WNDCLASSEXW wc{sizeof(wc)};
    wc.lpfnWndProc = &Launcher::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClass;
    RegisterClassExW(&wc);
    m_hwnd = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOREDIRECTIONBITMAP, kClass, L"GlassIsland Launcher",
                             WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, this);
    if (!m_hwnd) return false;
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    if (!m_renderer.Init(gpu, m_hwnd, 1, 1)) return false;
    m_renderer.SetNonBlocking(true);
    m_renderer.SetNoShadow(true);  // Spotlight and the app grid float without a shadow around them

    IDWriteFactory* dw = m_renderer.DWrite();
    auto fmt = [dw](const wchar_t* family, float size, DWRITE_FONT_WEIGHT w, DWRITE_TEXT_ALIGNMENT align, bool trim,
                    ComPtr<IDWriteTextFormat>& out) {
        if (FAILED(dw->CreateTextFormat(family, nullptr, w, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                        L"en-us", &out)))
            return;
        out->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        out->SetTextAlignment(align);
        out->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (trim) {
            DWRITE_TRIMMING t{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0, 0};
            ComPtr<IDWriteInlineObject> sign;
            dw->CreateEllipsisTrimmingSign(out.Get(), &sign);
            out->SetTrimming(&t, sign.Get());
        }
    };
    const auto L = DWRITE_TEXT_ALIGNMENT_LEADING, C = DWRITE_TEXT_ALIGNMENT_CENTER;
    fmt(L"Segoe UI Variable Text", 17.f, DWRITE_FONT_WEIGHT_NORMAL, L, false, m_fmtSearch);
    fmt(L"Segoe UI Variable Display", 13.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, true, m_fmtHeader);
    fmt(L"Segoe UI Variable Display", 34.f, DWRITE_FONT_WEIGHT_LIGHT, L, true, m_fmtWidget);  // the widgets' big numbers
    fmt(L"Segoe UI Variable Text", 12.f, DWRITE_FONT_WEIGHT_NORMAL, C, true, m_fmtLabel);
    fmt(L"Segoe UI Variable Text", 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, true, m_fmtTitle);
    fmt(L"Segoe UI Variable Text", 12.f, DWRITE_FONT_WEIGHT_NORMAL, L, true, m_fmtSub);
    fmt(L"Segoe UI Variable Display", 20.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, false, m_fmtOrbitTime);
    fmt(L"Segoe UI Variable Text", 14.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, C, true, m_fmtOrbitName);
    fmt(L"Segoe UI Variable Text", 9.5f, DWRITE_FONT_WEIGHT_SEMI_BOLD, C, false, m_fmtRail);
    fmt(L"Segoe Fluent Icons", 16.f, DWRITE_FONT_WEIGHT_NORMAL, C, false, m_fmtGlyph);
    fmt(L"Segoe Fluent Icons", 18.f, DWRITE_FONT_WEIGHT_NORMAL, C, false, m_fmtGlyphBig);
    fmt(L"Segoe UI Variable Display", 15.f, DWRITE_FONT_WEIGHT_SEMI_BOLD, L, false, m_fmtLetter);
    fmt(L"Cascadia Mono", 12.f, DWRITE_FONT_WEIGHT_NORMAL, L, true, m_fmtMono);
    if (!m_fmtMono) fmt(L"Consolas", 12.f, DWRITE_FONT_WEIGHT_NORMAL, L, true, m_fmtMono);

    m_open.ConfigurePreset(Spring::Preset::Fluid, 0.002f);
    m_page.ConfigurePreset(Spring::Preset::Fluid, 0.001f);
    m_scroll.Configure(200.f, 2.f * std::sqrt(200.f), 0.3f);  // a longer glide
    m_search.ConfigurePreset(Spring::Preset::Fluid, 0.003f);
    m_spotH.ConfigurePreset(Spring::Preset::Fluid, 0.2f);
    m_swap.Configure(380.f, 2.f * std::sqrt(380.f) * 0.86f, 0.001f);
    m_chip.Configure(420.f, 2.f * std::sqrt(420.f) * 0.8f, 0.002f);
    m_swap.SetImmediate(1.f);
    m_tap.Configure(1400.f, 2.f * std::sqrt(1400.f) * 0.38f, 0.002f);  // fast in, a lively rebound out
    m_tabUX.ConfigurePreset(Spring::Preset::Snappy, 0.2f);
    m_tabUW.ConfigurePreset(Spring::Preset::Snappy, 0.2f);
    m_qlA.ConfigurePreset(Spring::Preset::Bouncy, 0.003f);
    m_selY.ConfigurePreset(Spring::Preset::Snappy, 0.2f);
    m_hlA.ConfigurePreset(Spring::Preset::Snappy, 0.003f);
    for (Spring* sp : {&m_hlX, &m_hlY, &m_hlW, &m_hlH}) sp->ConfigurePreset(Spring::Preset::Snappy, 0.2f);

    wchar_t name[256]{};
    ULONG n = ARRAYSIZE(name);
    if (GetUserNameExW(NameDisplay, name, &n) && name[0]) {
        m_user = name;
    } else {
        DWORD m = ARRAYSIZE(name);
        if (GetUserNameW(name, &m)) m_user = name;
    }
    const std::wstring pic = LauncherData::UserPicturePath();
    if (!pic.empty()) m_userPic = L"pic:" + pic;

    m_data.Start(m_hwnd, kMsgData);
    m_data.RequestApps();  // ready before the first open
    m_data.RequestRecent();
    m_appsAt = GetTickCount();
    Layout();
    return true;
}

void Launcher::ApplySettings(const Settings& settings) {
    const bool restyle = settings.launcherStyle != m_settings.launcherStyle;
    m_settings = settings;
    if (restyle && m_hwnd) {
        if (IsShown()) Close();
        m_icons.clear();  // icons are fetched at a different size
    }
    Kick();
}

void Launcher::SetCaptureExcluded(bool excluded) {
    if (m_hwnd) SetWindowDisplayAffinity(m_hwnd, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
}

void Launcher::OnBackdropUpdated() {
    if (IsShown()) Kick();
}

bool Launcher::MotionReduced() const {
    if (m_settings.reduceMotion == 1 || m_settings.liteMode == 2) return true;
    BOOL animations = TRUE;
    SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
    if (m_settings.reduceMotion == 0 && !animations) return true;
    if (m_settings.liteMode == 1) {
        SYSTEM_POWER_STATUS power{};
        if (GetSystemPowerStatus(&power) && power.SystemStatusFlag) return true;
    }
    return false;
}

void Launcher::Kick() {
    if (!m_hwnd || m_animating || !IsWindowVisible(m_hwnd)) return;
    m_animating = true;
    QueryPerformanceCounter(&m_last);
}

// The app grid floats as a rounded glass card in the middle of the screen; Spotlight lays out
// on the whole screen. Everything in grid mode is drawn and hit-tested in card coordinates.
void Launcher::ApplyLpFrame() {
    if (SpotMode()) {
        m_lpW = m_winW, m_lpH = m_winH;
        m_cardX = m_cardY = 0.f;
        return;
    }
    m_lpW = std::min(m_winW - 80.f, std::max(720.f, std::min(m_winW * 0.72f, 1180.f)));
    m_lpH = std::min(m_winH - 80.f, std::max(520.f, std::min(m_winH * 0.80f, 820.f)));
    m_cardX = std::round((m_winW - m_lpW) / 2.f);
    m_cardY = std::round(std::max(40.f, (m_winH - m_lpH) / 2.f - 16.f));  // a touch high: clear of the dock
}

void Launcher::Layout() {
    m_dpi = static_cast<float>(GetDpiForWindow(m_hwnd));
    const float s = m_dpi / 96.f;
    const UINT iconPx = static_cast<UINT>(std::lround((Lp() ? 72.f * m_settings.launcherIconScale : 48.f) * s));
    if (iconPx != m_iconPx) m_icons.clear();
    m_iconPx = iconPx;
    MONITORINFO mi{sizeof(mi)};
    GetMonitorInfoW(MonitorFromPoint({0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi);
    if (Orbit()) {
        if (m_orbitPlaced) FitOrbit();
        else PlaceOrbit();
        return;
    }
    if (Lp()) {  // Launchpad and Spotlight use a full-screen transparent input surface
        const int w = mi.rcMonitor.right - mi.rcMonitor.left, h = mi.rcMonitor.bottom - mi.rcMonitor.top;
        m_winW = w / s;
        m_winH = h / s;
        ApplyLpFrame();
        SetWindowPos(m_hwnd, HWND_TOPMOST, mi.rcMonitor.left, mi.rcMonitor.top, w, h, SWP_NOACTIVATE);
        m_renderer.Resize(static_cast<UINT>(w), static_cast<UINT>(h));
        if (m_bdTarget < 0) {
            m_bdTarget = m_backdrop->AddTarget(mi.rcMonitor);
            m_backdrop->SetActive(m_bdTarget, IsWindowVisible(m_hwnd) != FALSE && !Spotish());
        } else {
            m_backdrop->SetRegion(m_bdTarget, mi.rcMonitor);
        }
        return;
    }
    const int w = static_cast<int>(std::ceil((kW + 2 * kM) * s)), h = static_cast<int>(std::ceil((kH + 2 * kM) * s));
    const int x = mi.rcWork.left + (mi.rcWork.right - mi.rcWork.left - w) / 2;
    const int y = mi.rcWork.top + static_cast<int>(std::lround((10.f - kM) * s));  // panel 10 DIP below the bar
    SetWindowPos(m_hwnd, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
    m_renderer.Resize(static_cast<UINT>(w), static_cast<UINT>(h));
    RECT wr;
    GetWindowRect(m_hwnd, &wr);
    if (m_bdTarget < 0) {
        m_bdTarget = m_backdrop->AddTarget(wr);
        m_backdrop->SetActive(m_bdTarget, IsWindowVisible(m_hwnd) != FALSE && !Spotish());
    } else {
        m_backdrop->SetRegion(m_bdTarget, wr);
    }
}

void Launcher::ForceForeground() {
    // Opened from a hotkey: Windows only lets the foreground owner hand focus over, so
    // briefly share its input queue.
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg) GetWindowThreadProcessId(fg, &fgPid);
    if (fg && fgPid != GetCurrentProcessId()) m_prevFg = fg;  // clips from search paste back into it
    const DWORD me = GetCurrentThreadId(), other = fg ? GetWindowThreadProcessId(fg, nullptr) : 0;
    const bool attached = other && other != me && AttachThreadInput(me, other, TRUE);
    SetForegroundWindow(m_hwnd);
    BringWindowToTop(m_hwnd);
    SetFocus(m_hwnd);
    if (attached) AttachThreadInput(me, other, FALSE);
}

void Launcher::Toggle() {
    if (IsOpen()) Close();
    else Open();
}

void Launcher::OpenGrid() {
    if (Orbit()) {  // Orbit is the start menu itself: its All apps lives inside the hub, no full-screen grid
        if (IsOpen()) Close();
        else Open();
        return;
    }
    if (IsOpen() && m_spotGrid) {
        Close();
        return;
    }
    const bool shown = m_hwnd && IsWindowVisible(m_hwnd);
    if (shown) {
        SetQuery(L"");
        m_spotGrid = true;
        ApplyLpFrame();
        m_hlA.SetImmediate(0.f);
        BuildHits();
        Kick();
        return;
    }
    Open();
    m_spotGrid = true;
    ApplyLpFrame();
    m_hlA.SetImmediate(0.f);
    Kick();
}

void Launcher::Open() {
    if (!m_hwnd) return;
    const bool wasShown = IsWindowVisible(m_hwnd) != FALSE;
    if (!wasShown) {
        m_query.clear();
        m_results.clear();
        m_selectAll = false;
        m_search.SetImmediate(0.f);
        m_page.SetImmediate(0.f);
        m_scroll.SetImmediate(0.f);
        m_hlA.SetImmediate(0.f);
        m_open.SetImmediate(0.f);
        Layout();
        m_backdrop->SetActive(m_bdTarget, true);
        m_spotGrid = false;
        m_orbitAll = false;
        m_orbitTab = 0;
        m_swap.SetImmediate(1.f);
        m_chip.SetImmediate(0.f);
        m_qlLive = false;
        ApplyLpFrame();
        if (Orbit()) PlaceOrbit();
        m_spotH.SetImmediate(SpotTargetH());
        m_fgCategory = ForegroundCategory();
        if (onWake) onWake();  // snapshot mode: grab the desktop before we cover it
        if (MotionReduced()) m_lpOpenAt.QuadPart = 0;  // no entrance wave
        else QueryPerformanceCounter(&m_lpOpenAt);
    }
    m_data.RequestRecent();
    if (GetTickCount() - m_appsAt > 30000) {  // pick up newly installed apps now and then
        m_data.RequestApps();
        m_appsAt = GetTickCount();
    }
    // Orbit: drawn once fully open, then the compositor runs the entrance
    KillTimer(m_hwnd, kTimerHide);
    m_closingOut = false;
    const bool compositor = Orbit() && !MotionReduced();
    const bool rising = m_open.target != 1.f;
    if (!compositor) m_renderer.ResetMotion();
    if (MotionReduced() || compositor) m_open.SetImmediate(1.f);
    else m_open.target = 1.f;
    m_caretOn = true;
    m_blinks = 0, SetTimer(m_hwnd, kTimerCaret, 530, nullptr);
    if (onShownChanged) onShownChanged(true);
    ShowWindow(m_hwnd, SW_SHOW);
    ForceForeground();
    if (!wasShown) Tick();  // first frame before DWM shows the window
    if (compositor && rising) {
        m_lpOpenAt.QuadPart = 0;
        Tick();  // a reopen during the fade-out has not drawn since it closed
        m_renderer.Animate(true, 0.f, 14.f * m_dpi / 96.f, 0.38f / std::max(0.25f, m_settings.animationSpeed), 0.82f,
                           m_orbitX * m_dpi / 96.f, m_orbitBottom * m_dpi / 96.f);
    }
    Kick();
}

void Launcher::Warm() {
    if (!m_hwnd || IsWindowVisible(m_hwnd)) return;
    m_open.SetImmediate(0.f);
    Layout();
    ApplyLpFrame();
    if (Orbit()) PlaceOrbit();
    m_spotH.SetImmediate(SpotTargetH());
    BuildHits();
    Render();
}

void Launcher::Close() {
    if (!m_hwnd || m_open.target == 0.f) return;
    if (onShownChanged) onShownChanged(false);
    if (Orbit() && !MotionReduced() && IsWindowVisible(m_hwnd)) {
        m_open.SetImmediate(0.f);
        m_closingOut = true;
        m_tapDown = false;
        m_renderer.Animate(false, 0.f, 14.f * m_dpi / 96.f, 0.15f / std::max(0.25f, m_settings.animationSpeed), 0.92f,
                           m_orbitX * m_dpi / 96.f, m_orbitBottom * m_dpi / 96.f);
        SetTimer(m_hwnd, kTimerHide, static_cast<UINT>(150.f / std::max(0.25f, m_settings.animationSpeed)) + 10, nullptr);
    } else if (MotionReduced()) {
        m_open.SetImmediate(0.f);
    } else {
        m_open.target = 0.f;
    }
    CloseQuickLook();
    KillTimer(m_hwnd, kTimerCaret);
    KillTimer(m_hwnd, kTimerFiles);
    Kick();
}

// =============================================================== data

void Launcher::OnData(WPARAM kind) {
    switch (kind) {
    case LauncherData::kApps: {
        std::vector<AppEntry> apps = m_data.TakeApps();
        if (apps.empty()) return;
        m_apps = std::move(apps);
        if (!m_frecencyLoaded) LoadFrecency();
        if (!m_pinsLoaded) {
            LoadPins();
            std::vector<std::wstring> keys;  // warm the home screen's icons before the first open
            for (const std::wstring& id : m_pins) keys.push_back(L"app:" + id);
            if (!m_userPic.empty()) keys.push_back(m_userPic);
            Prefetch(std::move(keys));
        }
        BuildRows();
        if (!m_query.empty()) RebuildResults();
        break;
    }
    case LauncherData::kRecent: {
        m_recent = m_data.TakeRecent();
        std::vector<std::wstring> keys;
        for (size_t i = 0; i < m_recent.size() && i < static_cast<size_t>(kMaxRecentShown); ++i) keys.push_back(m_recent[i].path);
        Prefetch(std::move(keys));
        break;
    }
    case LauncherData::kIcons:
        for (IconPixels& p : m_data.TakeIcons()) {
            Icon& ic = m_icons[p.key];
            ic.requested = true;
            ic.none = p.bgra.empty();
            ic.w = p.w;
            ic.h = p.h;
            ic.px = std::move(p.bgra);
            ic.bmp.Reset();
        }
        break;
    case LauncherData::kFiles: {
        UINT gen = 0;
        std::vector<FileEntry> files = m_data.TakeFiles(gen);
        if (gen != m_queryGen) return;
        m_files = std::move(files);
        m_filesGen = gen;
        RebuildResults();
        break;
    }
    }
    Kick();
}

void Launcher::Prefetch(std::vector<std::wstring> keys) {
    std::vector<std::wstring> missing;
    for (std::wstring& k : keys)
        if (!m_icons.count(k)) {
            m_icons[k].requested = true;
            missing.push_back(std::move(k));
        }
    m_data.RequestIcons(std::move(missing), m_iconPx);
}


void Launcher::BuildRows() {
    m_rows.clear();
    float y = 0.f;
    wchar_t letter = 0;
    int run = 0;
    for (int i = 0; i < static_cast<int>(m_apps.size()); ++i) {
        wchar_t c = m_apps[i].name.empty() ? L'#' : static_cast<wchar_t>(towupper(m_apps[i].name[0]));
        if (c < L'A' || c > L'Z') c = L'#';  // digits, symbols, other scripts
        if (c != letter || run == kCols) {
            if (c != letter) {
                letter = c;
                m_rows.push_back({c, 0, 0, y, kLetterH});
                y += kLetterH;
            }
            m_rows.push_back({0, i, 0, y, kCellH});
            y += kCellH;
            run = 0;
        }
        ++m_rows.back().count;
        ++run;
    }
    m_rowsHeight = y + 8.f;
}

// =============================================================== search

void Launcher::SetQuery(std::wstring q) {
    const bool wasEmpty = m_query.empty();
    m_query = std::move(q);
    m_selectAll = false;
    m_caretOn = true;
    ++m_queryGen;
    m_search.target = m_query.empty() ? 0.f : 1.f;
    m_sel = 0;
    RebuildResults();
    if (wasEmpty) m_selY.SetImmediate(kTop);
    m_selY.target = kTop;
    if (!m_query.empty()) {
        SetTimer(m_hwnd, kTimerFiles, 150, nullptr);  // file search after a short pause in typing
    } else {
        KillTimer(m_hwnd, kTimerFiles);
        m_files.clear();
    }
    m_blinks = 0, SetTimer(m_hwnd, kTimerCaret, 530, nullptr);
    Kick();
}

void Launcher::RebuildResults() {
    m_results.clear();
    m_inActions = false;
    m_baseResults.clear();
    m_resultTop = 0;
    if (m_query.empty()) {
        if (m_qlA.target > 0.f) CloseQuickLook();
        return;
    }
    m_orbitAll = false;  // typing leaves the All apps list
    std::wstring q = Lower(m_query);
    while (!q.empty() && q.back() == L' ') q.pop_back();
    while (!q.empty() && q.front() == L' ') q.erase(0, 1);
    m_matchQ.clear();
    // power commands: "> ipconfig" runs in a new console window, "kill notepad" closes an app's windows
    if (!q.empty() && q[0] == L'>') {
        std::wstring cmd = m_query.substr(m_query.find(L'>') + 1);
        while (!cmd.empty() && cmd.front() == L' ') cmd.erase(0, 1);
        if (!cmd.empty())
            m_results.push_back({Kind::Command, cmd, L"Run in a Command Prompt window   ·   Enter runs it", L"", L"run:" + cmd,
                                 static_cast<wchar_t>(0xE756)});
        m_sel = 0;
        m_selY.target = kTop;
        return;
    }
    // "clip" / "clip <words>": the clipboard history
    if (q == L"clip" || q == L"clips" || q.rfind(L"clip ", 0) == 0 || q.rfind(L"clip:", 0) == 0) {
        std::wstring f = q.size() > 5 ? q.substr(5) : L"";
        while (!f.empty() && f.front() == L' ') f.erase(0, 1);
        ClipResults(f, 7, true);
        if (m_results.empty())
            m_results.push_back({Kind::Command, f.empty() ? L"Nothing copied yet" : L"No copied text matches \u201C" + f + L"\u201D",
                                 L"", L"", L"", static_cast<wchar_t>(0xE77F)});
        m_sel = 0;
        m_selY.target = kTop;
        return;
    }
    if (q.rfind(L"kill ", 0) == 0 && q.size() > 5) {
        for (const auto& [pid, exe] : MatchingProcesses(q.substr(5)))
            m_results.push_back({Kind::Command, L"Close " + exe, L"Asks its windows to close   ·   Tab: end it now   ·   process " + std::to_wstring(pid),
                                 L"", L"kill:" + std::to_wstring(pid), static_cast<wchar_t>(0xE711)});
        if (m_results.empty())
            m_results.push_back({Kind::Command, L"No running app matches \u201C" + q.substr(5) + L"\u201D", L"", L"", L"",
                                 static_cast<wchar_t>(0xE711)});
        m_sel = 0;
        m_selY.target = kTop;
        return;
    }
    if (q.rfind(L"todo ", 0) == 0 && q.size() > 5) {
        std::wstring text = m_query.substr(m_query.find(L' ') + 1);
        m_results.push_back({Kind::Command, L"Add task: " + text, L"It goes to the island\u2019s Tasks tab   \u00B7   Enter adds it", L"",
                             L"todo:" + text, static_cast<wchar_t>(0xE73E)});
        m_sel = 0;
        ShowSelected();
        return;
    }
    enum class Scope { All, Apps, Files, Settings, Web };
    Scope scope = Scope::All;
    std::wstring webPrefix;
    const std::pair<const wchar_t*, const wchar_t*> bangs[] = {
        {L"!g ", L"https://www.google.com/search?q="},
        {L"!yt ", L"https://www.youtube.com/results?search_query="},
        {L"!gh ", L"https://github.com/search?q="},
        {L"!wiki ", L"https://en.wikipedia.org/w/index.php?search="}};
    for (const auto& [bang, prefix] : bangs) {
        if (q.rfind(bang, 0) == 0) {
            scope = Scope::Web;
            webPrefix = prefix;
            q.erase(0, wcslen(bang));
            break;
        }
    }
    const std::pair<const wchar_t*, Scope> prefixes[] = {
        {L"app:", Scope::Apps}, {L"file:", Scope::Files}, {L"set:", Scope::Settings}, {L"web:", Scope::Web}};
    for (const auto& [prefix, next] : prefixes) {
        const size_t n = wcslen(prefix);
        if (q.rfind(prefix, 0) == 0) {
            scope = next;
            q.erase(0, n);
            while (!q.empty() && q.front() == L' ') q.erase(0, 1);
            break;
        }
    }
    if (q.empty()) return;
    m_matchQ = q;

    std::wstring value, detail;
    if (const int colour = scope == Scope::All ? LauncherSearch::ParseColour(q) : -1; colour >= 0) {  // "#3b82f6" / "rgb(...)"
        wchar_t hex[16], rgb[40];
        swprintf_s(hex, L"#%06X", colour);
        swprintf_s(rgb, L"rgb(%d, %d, %d)", colour >> 16, colour >> 8 & 255, colour & 255);
        const bool isHex = q[0] == L'#';
        Result r{Kind::Calc, isHex ? rgb : hex, (isHex ? std::wstring(hex) : std::wstring(rgb)) + L"   ·   Enter copies it", L"",
                 isHex ? rgb : hex, kGlyphCalc};
        r.swatch = colour;
        m_results.push_back(r);
    } else if (scope == Scope::All && SmartExtraConvert(q, value, detail)) {
        m_results.push_back({Kind::Calc, value, detail, L"", value, kGlyphCalc});
    } else
    if (scope == Scope::All && SmartConvert(m_query, value, detail))  // "15 kg to lbs", "0xff to dec", "time in Tokyo"
        m_results.push_back({Kind::Calc, value, detail, L"", value, q.rfind(L"time", 0) == 0 ? static_cast<wchar_t>(0xE823) : kGlyphCalc});
    else if (scope == Scope::All && LauncherCalc::Evaluate(m_query, value))
        m_results.push_back({Kind::Calc, value, L"= " + m_query + L"   ·   Enter copies the result", L"", value, kGlyphCalc});

    // built-in tools (v1.0 Phase 5)
    struct ToolEntry { const wchar_t* name; const wchar_t* keys; const wchar_t* sub; wchar_t glyph; int id; };
    static const ToolEntry kTools[] = {
        {L"Text Extractor", L"tools text extractor ocr extract text copy text from screen grab text", L"Copy text from anywhere on screen",
         0xE8E9, 0},
        {L"Color Picker", L"tools color picker colour picker eyedropper pick color hex", L"Copy a colour from the screen", 0xE790, 1},
        {L"Teleprompter", L"tools teleprompter script prompter read", L"Scrolls the copied text under your camera", 0xE8BD, 2},
        {L"Camera Mirror", L"tools camera mirror webcam preview look", L"See yourself before a call", 0xE722, 3},
        {L"Listening Room", L"tools listening room music lyrics fullscreen visualizer karaoke", L"The song, its cover and lyrics, full screen", 0xE8D6, 4},
        {L"Record Screen", L"tools record screen video capture recording", L"Windows' screen recorder, with sound", 0xE714, 5},
    };
    std::vector<Result> tools;
    if (scope == Scope::All) for (const ToolEntry& t : kTools) {
        const float sc = std::max(LauncherSearch::Score(Lower(t.name), q), LauncherSearch::Score(t.keys, q) * 0.95f);
        if (sc >= 50.f) tools.push_back({Kind::Tool, t.name, t.sub, L"", std::to_wstring(t.id), t.glyph, sc});
    }

    std::vector<Result> apps, settings, files;
    if (scope == Scope::All || scope == Scope::Apps) for (const AppEntry& a : m_apps)
        if (const float base = LauncherSearch::Score(a.lower, q); base > 0.f)
            if (const float sc = base + FrecencyScore(a.id) +
                                 LauncherSearch::ContextBoost(LauncherSearch::AppCategory(a.lower + L" " + Lower(a.id)), m_fgCategory);
                sc > 0.f)
            apps.push_back({Kind::App, a.name, L"App", L"app:" + a.id, a.id, 0, sc});
    std::stable_sort(apps.begin(), apps.end(), [](const Result& a, const Result& b) { return a.score > b.score; });
    // Orbit keeps apps and settings apart: settings only through its Settings chip ("set:")
    if ((scope == Scope::All && !Orbit()) || scope == Scope::Settings) for (const SettingPage& p : kSettings) {
        const float sc = std::max(LauncherSearch::Score(Lower(p.name), q), LauncherSearch::Score(p.keywords, q) * 0.9f);
        if (sc > 0.f) settings.push_back({Kind::Setting, p.name, L"Settings", L"", p.uri, kGlyphSettings, sc});
    }
    std::stable_sort(settings.begin(), settings.end(), [](const Result& a, const Result& b) { return a.score > b.score; });
    // With real matches around, drop the loose ones (letters merely in order).
    const float best = std::max(apps.empty() ? 0.f : apps[0].score, settings.empty() ? 0.f : settings[0].score);
    if (best >= 50.f) {
        auto weak = [](const Result& x) { return x.score < 50.f; };
        apps.erase(std::remove_if(apps.begin(), apps.end(), weak), apps.end());
        settings.erase(std::remove_if(settings.begin(), settings.end(), weak), settings.end());
    }
    if ((scope == Scope::All || scope == Scope::Files) && m_filesGen == m_queryGen)
        for (const FileEntry& f : m_files)
            files.push_back({f.isDir ? Kind::Folder : Kind::File, f.name,
                             (f.isDir ? L"Folder  ·  " : L"") + ShortFolder(f.folder), f.path, f.path, 0, 0});

    // Room for kMaxRows rows; the web row is always last.
    // Orbit scrolls, so it lists every match; the other styles have room for kMaxRows rows.
    const int maxRows = Orbit() ? 200 : kMaxRows;
    const int room = maxRows - 1 - static_cast<int>(m_results.size());
    int nFiles = std::min<int>(static_cast<int>(files.size()), 3);
    int nSettings = std::min<int>(static_cast<int>(settings.size()), 2);
    int nApps = std::min<int>(static_cast<int>(apps.size()), room - nFiles - nSettings);
    if (nApps < 0) nApps = 0;
    // leftover room goes to whichever list has more
    int spare = room - nApps - nFiles - nSettings;
    while (spare > 0) {
        if (nApps < static_cast<int>(apps.size())) ++nApps;
        else if (nFiles < static_cast<int>(files.size())) ++nFiles;
        else if (nSettings < static_cast<int>(settings.size())) ++nSettings;
        else break;
        --spare;
    }
    const bool settingsFirst = !settings.empty() && (apps.empty() || settings[0].score > apps[0].score);
    auto add = [this](const std::vector<Result>& v, int n) { m_results.insert(m_results.end(), v.begin(), v.begin() + n); };
    const size_t listStart = m_results.size();
    if (settingsFirst) {
        add(settings, nSettings);
        add(apps, nApps);
    } else {
        add(apps, nApps);
        add(settings, nSettings);
    }
    add(files, nFiles);
    if (!tools.empty()) {  // "color" puts the Color Picker first; a stray letter does not put it above apps
        const bool first = apps.empty() || tools[0].score > apps[0].score;
        m_results.insert(first ? m_results.begin() + static_cast<std::ptrdiff_t>(listStart) : m_results.end(), tools.begin(),
                         tools.end());
    }
    if (scope == Scope::All || scope == Scope::Web) {  // browser bookmarks
        LoadBookmarks();
        std::vector<Result> marks;
        {
            std::lock_guard<std::mutex> lock(g_bmLock);
            for (const Bookmark& b : g_bookmarks)
                if (const float sc = LauncherSearch::Score(b.lower, q); sc >= 50.f)
                    marks.push_back({Kind::Web, b.name.empty() ? b.url : b.name, b.url, L"", b.url, static_cast<wchar_t>(0xE728), sc});
        }
        std::stable_sort(marks.begin(), marks.end(), [](const Result& a, const Result& b) { return a.score > b.score; });
        const int nMarks = std::min<int>(static_cast<int>(marks.size()),
                                         std::max(0, maxRows - 1 - static_cast<int>(m_results.size())));
        m_results.insert(m_results.end(), marks.begin(), marks.begin() + std::min(nMarks, 2));
    }

    if (scope == Scope::All || scope == Scope::Web) {
    const std::wstring searchPrefix = webPrefix.empty() ? m_settings.webSearch : webPrefix;
    std::wstring host = searchPrefix;
    if (size_t p = host.find(L"://"); p != std::wstring::npos) host = host.substr(p + 3);
    if (size_t p = host.find(L'/'); p != std::wstring::npos) host.resize(p);
    m_results.push_back({Kind::Web, L"Search the web for “" + q + L"”", host, L"",
                         searchPrefix + UrlEncode(q), kGlyphGlobe});
    }
    if (scope == Scope::All && q.size() >= 3) {  // copied text that matches, just above the web search
        const size_t before = m_results.size();
        ClipResults(q, 2, false);
        if (m_results.size() > before && before > 0 && m_results[before - 1].kind == Kind::Web) {
            std::rotate(m_results.begin() + static_cast<std::ptrdiff_t>(before - 1),
                        m_results.begin() + static_cast<std::ptrdiff_t>(before), m_results.end());
        }
    }
    m_sel = m_results.empty() ? 0 : std::clamp(m_sel, 0, static_cast<int>(m_results.size()) - 1);
    ShowSelected();
    UpdateLivePreview();
}

void Launcher::UpdateLivePreview() {
    if (m_results.empty() || m_sel < 0 || m_sel >= static_cast<int>(m_results.size())) {
        if (m_qlA.target > 0.f) CloseQuickLook();
        return;
    }
    const Result& selected = m_results[m_sel];
    if (selected.kind == Kind::File) {
        if (selected.target != m_qlPath || m_qlA.target == 0.f) {
            m_qlLive = true;  // shown beside the results; typing and arrows keep working
            OpenQuickLook(selected.target);
        }
    } else if (m_qlA.target > 0.f) {
        CloseQuickLook();
    }
}
void Launcher::ClipResults(const std::wstring& filter, size_t max, bool all) {
    if (!clipsFor) return;
    for (const ClipItem& c : clipsFor()) {
        if (m_results.size() >= static_cast<size_t>(kMaxRows)) break;
        if (!all && (c.picture || c.files)) continue;
        if (!filter.empty() && Lower(c.text).find(filter) == std::wstring::npos) continue;
        std::wstring line;  // one line, at most ~90 characters
        bool space = false;
        for (wchar_t ch : c.text) {
            if (line.size() >= 90) {
                line += L"…";
                break;
            }
            const bool ws = ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
            if (ws && !space && !line.empty()) line += L' ';
            if (!ws) line += ch;
            space = ws;
        }
        Result r{Kind::Clip, line, std::wstring(c.picture ? L"Copied picture" : c.files ? L"Copied files" : L"Copied text") +
                                       (c.pinned ? L"  ·  pinned" : L"") + L"   ·   Enter pastes  ·  Shift+Enter plain  ·  Tab more",
                 L"", std::to_wstring(c.index), static_cast<wchar_t>(0xE77F)};
        if (!c.picture && !c.files) r.swatch = LauncherSearch::ParseColour(Lower(line));
        m_results.push_back(r);
        if (--max == 0) break;
    }
}

bool Launcher::OpenActions() {
    if (m_inActions || m_sel < 0 || m_sel >= static_cast<int>(m_results.size())) return false;
    const Result r = m_results[m_sel];
    std::vector<Result> a;
    auto add = [&](const std::wstring& title, const std::wstring& sub, const std::wstring& target, wchar_t glyph, int swatch = -1) {
        Result x{Kind::Command, title, sub, L"", target, glyph};
        x.swatch = swatch;
        a.push_back(x);
    };
    const wchar_t kCopy = 0xE8C8, kOpen = 0xE8A7, kFolder = 0xE838, kPin = 0xE718;
    switch (r.kind) {
    case Kind::Calc:
        if (r.swatch >= 0) {
            wchar_t hex[16], rgb[40];
            swprintf_s(hex, L"#%06X", r.swatch);
            swprintf_s(rgb, L"rgb(%d, %d, %d)", r.swatch >> 16, r.swatch >> 8 & 255, r.swatch & 255);
            const std::wstring hsl = LauncherSearch::FormatHsl(r.swatch);
            add(hex, L"Copy as HEX", L"copy:" + std::wstring(hex), kCopy, r.swatch);
            add(rgb, L"Copy as RGB", L"copy:" + std::wstring(rgb), kCopy, r.swatch);
            add(hsl, L"Copy as HSL", L"copy:" + hsl, kCopy, r.swatch);
        } else {
            add(r.target, L"Copy the result", L"copy:" + r.target, kCopy);
            add(m_query + L" = " + r.target, L"Copy the sum and its result", L"copy:" + m_query + L" = " + r.target, kCopy);
        }
        break;
    case Kind::App:
        add(L"Open", r.title, L"app:1:" + r.target, kOpen);
        add(L"Run as administrator", r.title, L"app:2:" + r.target, static_cast<wchar_t>(0xE7EF));
        add(IsPinned(r.target) ? L"Unpin from Start" : L"Pin to Start", r.title, L"app:3:" + r.target, kPin);
        add(L"Add to Dock", r.title, L"app:4:" + r.target, kPin);
        break;
    case Kind::File:
    case Kind::Folder:
        add(L"Open", r.target, L"open:" + r.target, kOpen);
        add(L"Show in folder", r.target, L"reveal:" + r.target, kFolder);
        add(L"Copy path", r.target, L"copy:" + r.target, kCopy);
        break;
    case Kind::Web:
        add(L"Open", r.target, L"open:" + r.target, kOpen);
        add(L"Copy link", r.target, L"copy:" + r.target, kCopy);
        break;
    case Kind::Clip:
        add(L"Paste", r.title, L"clipact:0:" + r.target, static_cast<wchar_t>(0xE77F));
        add(L"Paste as plain text", L"Trimmed, without formatting", L"clipact:1:" + r.target, static_cast<wchar_t>(0xE77F));
        add(L"Copy only", L"Put it on the clipboard without pasting", L"clipact:2:" + r.target, kCopy);
        add(L"Pin or unpin", L"Pinned clips stay at the top and survive restarts", L"clipact:3:" + r.target, kPin);
        break;
    case Kind::Command:
        if (r.target.rfind(L"kill:", 0) == 0) {
            add(r.title, L"Asks its windows to close; the app may ask to save", r.target, static_cast<wchar_t>(0xE711));
            add(L"End task now", L"Stops the process at once: unsaved work is lost", L"term:" + r.target.substr(5),
                static_cast<wchar_t>(0xE711));
        }
        break;
    default:
        break;
    }
    if (a.empty()) return false;
    m_baseResults = m_results;
    m_baseSel = m_sel;
    m_results = std::move(a);
    m_inActions = true;
    m_sel = 0;
    m_selY.target = kTop;
    UpdateLivePreview();
    Kick();
    return true;
}

void Launcher::CloseActions() {
    if (!m_inActions) return;
    m_results = std::move(m_baseResults);
    m_baseResults.clear();
    m_inActions = false;
    m_sel = std::clamp(m_baseSel, 0, std::max(0, static_cast<int>(m_results.size()) - 1));
    ShowSelected();
    UpdateLivePreview();
    Kick();
}

void Launcher::SwapPage(int direction) {
    m_swapDir = static_cast<float>(direction);
    if (!MotionReduced()) m_swap.SetImmediate(0.f);
    m_swap.target = 1.f;
    Kick();
}

void Launcher::ShowSelected() {
    const int count = static_cast<int>(m_results.size());
    if (Orbit()) {
        m_resultTop = std::clamp(m_resultTop, std::max(0, m_sel - kOrbitRows + 1), std::max(0, m_sel));
        m_resultTop = std::clamp(m_resultTop, 0, std::max(0, count - kOrbitRows));
        BuildHits();
    } else {
        m_resultTop = 0;
    }
    m_selY.target = kTop + (m_sel - m_resultTop) * kRowH;
}

void Launcher::MoveSelection(int delta) {
    if (m_results.empty()) return;
    const int n = static_cast<int>(m_results.size());
    m_sel = (m_sel + delta + n) % n;
    ShowSelected();
    UpdateLivePreview();
    Kick();
}

void Launcher::LaunchApp(const std::wstring& id, bool admin) {
    RecordLaunch(id);
    ShellAsync::LaunchApp(id, admin);  // off the UI thread: the card keeps animating closed
}

void Launcher::Activate(const Result& r) {
    switch (r.kind) {
    case Kind::App:
        LaunchApp(r.target);
        break;
    case Kind::Setting:
    case Kind::Web:
    case Kind::File:
    case Kind::Folder:
        ShellAsync::Open(L"open", r.target.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case Kind::Calc:
        CopyText(m_hwnd, r.target);
        break;
    case Kind::Clip: {
        const int index = _wtoi(r.target.c_str());
        const HWND target = m_prevFg;
        Close();
        if (onClipPaste) onClipPaste(index, (GetKeyState(VK_SHIFT) & 0x8000) ? 1 : 0, target);
        return;
    }
    case Kind::Command:
        if (r.target.rfind(L"copy:", 0) == 0) {
            CopyText(m_hwnd, r.target.substr(5));
        } else if (r.target.rfind(L"open:", 0) == 0) {
            ShellAsync::Open(L"open", r.target.c_str() + 5, nullptr, nullptr, SW_SHOWNORMAL);
        } else if (r.target.rfind(L"reveal:", 0) == 0) {
            const std::wstring args = L"/select,\"" + r.target.substr(7) + L"\"";
            ShellAsync::Open(L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        } else if (r.target.rfind(L"app:", 0) == 0 && r.target.size() > 6) {
            const int what = r.target[4] - L'0';
            const std::wstring id = r.target.substr(6);
            if (what == 1 || what == 2) LaunchApp(id, what == 2);
            else if (what == 3) TogglePin(id);
            else if (what == 4 && onAddToDock) onAddToDock(AppTarget(id));
        } else if (r.target.rfind(L"clipact:", 0) == 0 && r.target.size() > 10) {
            const int what = r.target[8] - L'0', index = _wtoi(r.target.c_str() + 10);
            const HWND target = m_prevFg;
            Close();
            if (what == 3) {
                if (onClipPin) onClipPin(index);
            } else if (onClipPaste) {
                onClipPaste(index, what, target);
            }
            return;
        } else if (r.target.rfind(L"term:", 0) == 0) {  // "End task": no chance to save
            const DWORD pid = static_cast<DWORD>(_wtoi(r.target.c_str() + 5));
            if (HANDLE p = OpenProcess(PROCESS_TERMINATE, FALSE, pid)) {
                TerminateProcess(p, 1);
                CloseHandle(p);
            }
        } else if (r.target.rfind(L"todo:", 0) == 0) {
            if (onAddTask) onAddTask(r.target.substr(5));
        } else if (r.target.rfind(L"run:", 0) == 0) {
            const std::wstring args = L"/k " + r.target.substr(4);
            ShellAsync::Open(L"open", L"cmd.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        } else if (r.target.rfind(L"kill:", 0) == 0) {  // a polite close: the app may ask to save
            const DWORD pid = static_cast<DWORD>(_wtoi(r.target.c_str() + 5));
            EnumWindows([](HWND w, LPARAM lp) -> BOOL {
                DWORD p = 0;
                GetWindowThreadProcessId(w, &p);
                if (p == static_cast<DWORD>(lp) && IsWindowVisible(w) && !GetWindow(w, GW_OWNER)) PostMessageW(w, WM_CLOSE, 0, 0);
                return TRUE;
            }, static_cast<LPARAM>(pid));
        } else {
            return;
        }
        break;
    case Kind::Tool: {
        const int id = _wtoi(r.target.c_str());
        Close();
        if (onTool) onTool(id);
        return;
    }
    }
    Close();
}

void Launcher::ShowAppMenu(const std::wstring& id, POINT pt) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"Open");
    AppendMenuW(menu, MF_STRING, 2, L"Run as administrator");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 3, IsPinned(id) ? L"Unpin from launcher" : L"Pin to launcher");
    AppendMenuW(menu, MF_STRING, 7, L"Add to Dock");
    AppendMenuW(menu, MF_STRING, 4, L"Open file location");
    AppendMenuW(menu, MF_STRING, 5, L"App settings");
    AppendMenuW(menu, MF_STRING, 6, L"Uninstall…");
    m_menuOpen = true;
    const UINT cmd = GlassMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, m_hwnd);
    m_menuOpen = false;
    DestroyMenu(menu);
    if (cmd == 1 || cmd == 2) {
        LaunchApp(id, cmd == 2);
        Close();
    } else if (cmd == 3) {
        TogglePin(id);
    } else if (cmd == 7) {
        if (onAddToDock) onAddToDock(AppTarget(id));
    } else if (cmd == 4) {
        ShellAsync::Open(L"open", L"shell:AppsFolder", nullptr, nullptr, SW_SHOWNORMAL);
    } else if (cmd == 5 || cmd == 6) {
        ShellAsync::Open(L"open", L"ms-settings:appsfeatures", nullptr, nullptr, SW_SHOWNORMAL);
        Close();
    }
}

void Launcher::ShowFileMenu(const std::wstring& path, POINT pt) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 4, L"Quick Look\tSpace");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 1, L"Open");
    AppendMenuW(menu, MF_STRING, 2, L"Show in folder");
    AppendMenuW(menu, MF_STRING, 3, L"Copy path");
    m_menuOpen = true;
    const UINT cmd = GlassMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON, pt.x, pt.y, m_hwnd);
    m_menuOpen = false;
    DestroyMenu(menu);
    if (cmd == 1) {
        ShellAsync::Open(L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        Close();
    } else if (cmd == 2) {
        const std::wstring args = L"/select,\"" + path + L"\"";
        ShellAsync::Open(L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
        Close();
    } else if (cmd == 3) {
        CopyText(m_hwnd, path);
    } else if (cmd == 4) {
        m_qlLive = false;
        OpenQuickLook(path);
    }
}

void Launcher::ShowPowerMenu(POINT pt) {
    HMENU menu = CreatePopupMenu();
    AppendMenuW(menu, MF_STRING, 1, L"Lock");
    AppendMenuW(menu, MF_STRING, 2, L"Sleep");
    AppendMenuW(menu, MF_STRING, 3, L"Hibernate");
    AppendMenuW(menu, MF_STRING, 4, L"Sign out");
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, 5, L"Restart");
    AppendMenuW(menu, MF_STRING, 6, L"Restart to UEFI");
    AppendMenuW(menu, MF_STRING, 7, L"Restart Explorer");
    AppendMenuW(menu, MF_STRING, 8, L"Shut down");
    m_menuOpen = true;
    const UINT cmd =
        GlassMenu::Track(menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_RIGHTALIGN, pt.x, pt.y, m_hwnd);
    m_menuOpen = false;
    DestroyMenu(menu);
    if (cmd) RunPower(static_cast<int>(cmd));
}

void Launcher::RunPower(int cmd) {
    Close();
    const DWORD reason = SHTDN_REASON_MAJOR_OTHER | SHTDN_REASON_FLAG_PLANNED;
    switch (cmd) {
    case 1: LockWorkStation(); break;
    case 2: SetSuspendState(FALSE, FALSE, FALSE); break;
    case 3: SetSuspendState(TRUE, FALSE, FALSE); break;
    case 4: ExitWindowsEx(EWX_LOGOFF, reason); break;
    case 5: EnableShutdownPrivilege(); ExitWindowsEx(EWX_REBOOT, reason); break;
    case 6: ShellAsync::Open(L"open", L"shutdown.exe", L"/r /fw /t 0", nullptr, SW_SHOWNORMAL); break;
    case 7:
        ShellExecuteW(nullptr, L"open", L"taskkill.exe", L"/f /im explorer.exe", nullptr, SW_HIDE);
        ShellExecuteW(nullptr, L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
        break;
    case 8:
        EnableShutdownPrivilege();
        ExitWindowsEx(EWX_SHUTDOWN | EWX_POWEROFF | EWX_HYBRID_SHUTDOWN, reason);
        break;
    }
}

// =============================================================== frame

void Launcher::FinishClose() {
    KillTimer(m_hwnd, kTimerHide);
    m_closingOut = false;
    m_open.Snap();
    m_animating = false;
    ShowWindow(m_hwnd, SW_HIDE);
    m_backdrop->SetActive(m_bdTarget, false);
    m_hoverPart = Part::None;
    m_hlA.SetImmediate(0.f);
    if (onIdle) onIdle();
}

void Launcher::Tick() {
    if (!m_hwnd) {
        m_animating = false;
        return;
    }
    if (m_closingOut) {
        m_animating = false;
        return;
    }
    LARGE_INTEGER now;
    now = FrameClock::Time();
    float dt = static_cast<float>(now.QuadPart - m_last.QuadPart) / static_cast<float>(m_freq.QuadPart);
    m_last = now;
    dt = std::clamp(dt, 0.f, 1.f / 30.f) * m_settings.animationSpeed;
    if (Orbit()) m_chip.target = static_cast<float>(ChipIndex());
    if (m_lpWheelPending && GetTickCount() - m_lpWheelAt >= 90) {
        const float lastPage = static_cast<float>(LpPages() - 1);
        const int destination = std::clamp(static_cast<int>(std::lround(m_page.value + m_lpWheelVelocity * 0.12f)),
                                           0, static_cast<int>(lastPage));
        m_page.velocity = m_lpWheelVelocity;
        m_page.target = static_cast<float>(destination);
        m_lpWheelPending = false;
    }
    bool settled = true;
    for (Spring* sp : {&m_open, &m_page, &m_scroll, &m_search, &m_selY, &m_hlX, &m_hlY, &m_hlW, &m_hlH, &m_hlA, &m_qlA, &m_spotH, &m_tabUX, &m_tabUW, &m_tap, &m_swap, &m_chip}) {
        sp->Step(dt);
        settled = settled && sp->Settled();
    }
    if (m_lpOpenAt.QuadPart) {  // the Launchpad entrance wave keeps frames coming until it has rippled out
        if (static_cast<float>(now.QuadPart - m_lpOpenAt.QuadPart) / static_cast<float>(m_freq.QuadPart) < 0.5f) settled = false;
        else m_lpOpenAt.QuadPart = 0;
    }
    if (m_open.target == 0.f && m_open.value < 0.02f) {  // closed: hide and stop paying for it
        FinishClose();
        return;
    }
    if (settled) {
        for (Spring* sp : {&m_open, &m_page, &m_scroll, &m_search, &m_selY, &m_hlX, &m_hlY, &m_hlW, &m_hlH, &m_hlA, &m_qlA, &m_spotH, &m_tabUX, &m_tabUW, &m_tap, &m_swap, &m_chip})
            sp->Snap();
        if (!m_tapDown) m_tapPart = Part::None;
        const float dpiScale = m_dpi / 96.f;
        for (Spring* sp : {&m_selY, &m_hlX, &m_hlY, &m_hlW, &m_hlH}) sp->SnapToPixels(dpiScale);
    }
    if (m_qlA.target == 0.f && m_qlA.value < 0.01f && m_ql) {  // closed: drop the preview's memory
        m_ql.reset();
        m_qlBmp.Reset();
    }
    Render();
    m_animating = !settled || m_renderer.Dropped();
}


// =============================================================== input

D2D1_POINT_2F Launcher::ToPanel(LPARAM lp) const {
    const float s = m_dpi / 96.f;
    if (Lp()) return {L10n::MirrorX(GET_X_LPARAM(lp) / s - m_cardX, m_lpW), GET_Y_LPARAM(lp) / s - m_cardY};
    return {L10n::MirrorX(GET_X_LPARAM(lp) / s - kM, kW), GET_Y_LPARAM(lp) / s - kM};
}

void Launcher::ActivateHit(const Hit& h) {
    if (Orbit() && m_orbitAll && h.part == Part::PageDot) {  // the A-Z rail: jump to that letter
        m_scroll.target = std::clamp(OrbitAllLetterY(h.index), 0.f, OrbitAllMaxScroll());
        Kick();
        return;
    }
    if (Orbit() && ((h.part == Part::Chip && h.index == 0) || h.part == Part::BackBtn)) {  // All apps, in place
        if (h.part == Part::Chip && !m_query.empty()) SetQuery(L"");  // from a search: clear it first
        m_orbitAll = h.part == Part::Chip;
        SwapPage(m_orbitAll ? 1 : -1);
        m_scroll.SetImmediate(0.f);
        m_hoverPart = Part::None;
        BuildHits();
        Kick();
        return;
    }
    if (Orbit() && h.part == Part::Category && h.index >= 0 && h.index < 4) {
        if (h.index != ChipIndex()) SwapPage(h.index > ChipIndex() ? 1 : -1);
        if (m_query.empty()) {  // a home view
            m_orbitTab = h.index;
            m_hoverPart = Part::None;
            BuildHits();
            Kick();
        } else {  // a search scope: keep the words, swap the prefix
            static const wchar_t* const kPre[] = {L"", L"file: ", L"set: ", L"web: "};
            std::wstring rest = m_query;
            for (const wchar_t* pre : {L"file:", L"set:", L"web:"})
                if (rest.rfind(pre, 0) == 0) rest.erase(0, wcslen(pre));
            while (!rest.empty() && rest[0] == L' ') rest.erase(0, 1);
            const std::wstring q = kPre[h.index] + rest;
            SetQuery(q);
        }
        return;
    }
    switch (h.part) {
    case Part::Pin:
        if (h.index < static_cast<int>(m_pins.size())) {
            LaunchApp(m_pins[h.index]);
            Close();
        }
        break;
    case Part::AllApp:
        if (h.index < 0) {
            m_openFolder = -h.index - 1;
        } else if (h.index < static_cast<int>(m_apps.size())) {
            LaunchApp(m_apps[h.index].id);
            Close();
        }
        break;
    case Part::FolderApp:
        if (h.index >= 0 && h.index < static_cast<int>(m_apps.size())) {
            m_openFolder = -1;
            LaunchApp(m_apps[h.index].id);
            Close();
        }
        break;
    case Part::Recent:
        if (h.index < static_cast<int>(m_recent.size())) {
            ShellAsync::Open(L"open", m_recent[h.index].path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
            Close();
        }
        break;
    case Part::Result:
        if (h.index < static_cast<int>(m_results.size())) Activate(m_results[h.index]);
        break;
    case Part::PageDot:
        LpGoPage(h.index);
        break;
    case Part::Tool:
        if (h.index >= 4) {  // teleprompter, mirror, listening room, record
            Close();
            if (onTool) onTool(h.index - 2);
        } else if (h.index <= 1) {
            if (onTool) onTool(h.index);  // Text Extractor, Color Picker
        } else if (h.index == 2) {
            Close();
            if (onClipboard) onClipboard();
        } else {
            ShellAsync::Open(L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
            Close();
        }
        break;
    case Part::PowerAct: {
        static const int kCmd[] = {1, 2, 3, 5, 8};  // Lock, Sleep, Hibernate, Restart, Shut down
        RunPower(kCmd[std::clamp(h.index, 0, 4)]);
        break;
    }
    case Part::Chip:
        if (h.index == 0) {  // Apps: the Launchpad grid
            m_spotGrid = true;
            ApplyLpFrame();
            m_hlA.SetImmediate(0.f);
            if (!MotionReduced()) QueryPerformanceCounter(&m_lpOpenAt);
            BuildHits();
            Kick();
        } else {
            static const wchar_t* const kChipQuery[] = {L"", L"file: ", L"set: ", L"tools", L"web: "};
            if (h.index < 5) SetQuery(kChipQuery[h.index]);
        }
        break;
    case Part::Category:
        if (h.index != m_lpCat) {
            m_lpCat = h.index;
            m_page.SetImmediate(0.f);
            m_page.target = 0.f;
            if (!MotionReduced()) QueryPerformanceCounter(&m_lpOpenAt);  // the new group ripples in
            BuildHitsLp();
            Kick();
        }
        break;
    case Part::AllAppsBtn:
        m_scroll.SetImmediate(0.f);
        m_page.target = 1.f;
        m_hlA.target = 0.f;
        break;
    case Part::BackBtn:
        if (m_openFolder >= 0) m_openFolder = -1;
        else m_page.target = 0.f;
        m_hlA.target = 0.f;
        break;
    case Part::User:
        ShellAsync::Open(L"open", L"ms-settings:yourinfo", nullptr, nullptr, SW_SHOWNORMAL);
        Close();
        break;
    case Part::SettingsBtn:
        ShellAsync::Open(L"open", L"ms-settings:", nullptr, nullptr, SW_SHOWNORMAL);
        Close();
        break;
    case Part::Player:
        if (onMedia) onMedia(h.index);
        break;
    case Part::FilesBtn:
        ShellAsync::Open(L"open", L"explorer.exe", nullptr, nullptr, SW_SHOWNORMAL);
        Close();
        break;
    case Part::Power: {
        const float s = m_dpi / 96.f;
        RECT wr;
        GetWindowRect(m_hwnd, &wr);
        const float off = Lp() ? 0.f : kM;  // the panel sits kM inside its window
        ShowPowerMenu({wr.left + static_cast<LONG>((off + h.rc.right) * s), wr.top + static_cast<LONG>((off + h.rc.top) * s)});
        break;
    }
    default:
        break;
    }
    Kick();
}

LRESULT CALLBACK Launcher::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = static_cast<Launcher*>(reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        self->m_hwnd = hwnd;
    }
    auto* self = reinterpret_cast<Launcher*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    return self ? self->HandleMessage(msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT Launcher::HandleMessage(UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case kMsgQuickLook: {
        std::unique_ptr<QuickLookContent> q(reinterpret_cast<QuickLookContent*>(lp));
        if (static_cast<UINT>(wp) == m_qlGen && m_qlA.target > 0.f) {
            m_ql = std::move(q);
            m_qlBmp.Reset();
            Kick();
        }
        return 0;
    }
    case kMsgData:
        OnData(wp);
        return 0;
    case WM_ACTIVATE:
        if (LOWORD(wp) == WA_INACTIVE && !m_menuOpen) Close();  // clicked somewhere else
        else Kick();
        return DefWindowProcW(m_hwnd, msg, wp, lp);  // gives us keyboard focus when activated
    case WM_MOUSEMOVE: {
        if (!m_tracking) {
            TRACKMOUSEEVENT tme{sizeof(tme), TME_LEAVE, m_hwnd, 0};
            m_tracking = TrackMouseEvent(&tme) != FALSE;
        }
        const D2D1_POINT_2F p = ToPanel(lp);
        if (m_pinDragCandidate) {
            const float dx = p.x - m_dragOrigin.x, dy = p.y - m_dragOrigin.y;
            if (!m_pinDragging && dx * dx + dy * dy >= 49.f) m_pinDragging = true;
            if (m_pinDragging) {
                if (const Hit* target = HitAt(p.x, p.y); target &&
                    (target->part == Part::AllApp || target->part == Part::FolderApp)) {
                    m_hoverPart = target->part;
                    m_hoverIndex = target->index;
                    m_hlX.target = Cx(target->rc);
                    m_hlY.target = Cy(target->rc);
                    m_hlW.target = target->rc.right - target->rc.left;
                    m_hlH.target = target->rc.bottom - target->rc.top;
                    m_hlA.target = 1.f;
                } else {
                    m_hlA.target = 0.f;
                }
                Kick();
                return 0;
            }
        }
        const Hit* h = HitAt(p.x, p.y);
        const Part part = h ? h->part : Part::None;
        const int index = h ? h->index : -1;
        if (part == m_hoverPart && index == m_hoverIndex) return 0;
        m_hoverPart = part;
        m_hoverIndex = index;
        if (part == Part::Result) {
            m_sel = index;
            m_selY.target = kTop + (index - m_resultTop) * kRowH;
            UpdateLivePreview();
            m_hlA.target = 0.f;
        } else if (h && part != Part::Search) {
            const float cx = Cx(h->rc), cy = Cy(h->rc), w = h->rc.right - h->rc.left, hh = h->rc.bottom - h->rc.top;
            if (m_hlA.value < 0.05f) {
                m_hlX.SetImmediate(cx);
                m_hlY.SetImmediate(cy);
                m_hlW.SetImmediate(w);
                m_hlH.SetImmediate(hh);
            }
            m_hlX.target = cx;
            m_hlY.target = cy;
            m_hlW.target = w;
            m_hlH.target = hh;
            m_hlA.target = 1.f;
        } else {
            m_hlA.target = 0.f;
        }
        Kick();
        return 0;
    }
    case WM_MOUSELEAVE:
        m_tracking = false;
        m_hoverPart = Part::None;
        m_hoverIndex = -1;
        m_hlA.target = 0.f;
        Kick();
        return 0;
    case WM_LBUTTONDOWN: {
        if (Orbit() && SpotMode()) {  // press: the tile under the pointer squashes until release
            const D2D1_POINT_2F p = ToPanel(lp);
            if (const Hit* h = HitAt(p.x, p.y); h && h->part != Part::Search) {
                m_tapPart = h->part;
                m_tapIndex = h->index;
                m_tapDown = true;
                m_tap.target = 1.f;
                Kick();
            }
        }
        if (Lp() && m_query.empty() && !Orbit()) {  // drag-to-pin belongs to the full app grid
            const D2D1_POINT_2F p = ToPanel(lp);
            if (const Hit* h = HitAt(p.x, p.y); h && h->index >= 0 && h->index < static_cast<int>(m_apps.size()) &&
                (h->part == Part::AllApp || h->part == Part::FolderApp)) {
                m_pinDragCandidate = true;
                m_pinDragging = false;
                m_dragFolderIndex = h->part == Part::FolderApp ? m_openFolder : -1;
                m_dragPinId = m_apps[h->index].id;
                m_dragOrigin = p;
                SetCapture(m_hwnd);
                return 0;
            }
        }
        return 0;
    }
    case WM_LBUTTONUP: {
        const D2D1_POINT_2F p = ToPanel(lp);
        if (m_tapDown) {  // release: spring back, overshooting a little
            m_tapDown = false;
            m_tap.target = 0.f;
            Kick();
        }
        if (m_pinDragCandidate) {
            const bool dragged = m_pinDragging;
            const std::wstring source = m_dragPinId;
            const int sourceFolder = m_dragFolderIndex;
            m_pinDragCandidate = m_pinDragging = false;
            m_dragFolderIndex = -1;
            m_dragPinId.clear();
            if (GetCapture() == m_hwnd) ReleaseCapture();
            if (dragged) {
                if (sourceFolder >= 0 && sourceFolder < static_cast<int>(m_folders.size())) {
                    const float cardX = (m_lpW - 620.f) / 2.f, cardY = (m_lpH - 420.f) / 2.f;
                    const bool outside = p.x < cardX || p.x > cardX + 620.f || p.y < cardY || p.y > cardY + 420.f;
                    if (outside) {
                        auto& folderApps = m_folders[sourceFolder].apps;
                        folderApps.erase(std::remove(folderApps.begin(), folderApps.end(), source), folderApps.end());
                        if (m_pins.size() < static_cast<size_t>(kMaxPins)) m_pins.push_back(source);
                        if (folderApps.size() < 2) {
                            for (const auto& remaining : folderApps)
                                if (m_pins.size() < static_cast<size_t>(kMaxPins)) m_pins.push_back(remaining);
                            m_folders.erase(m_folders.begin() + sourceFolder);
                            m_openFolder = -1;
                        }
                        SaveFolders();
                        SavePins();
                        Kick();
                    }
                    return 0;
                }
                if (const Hit* target = HitAt(p.x, p.y); target && target->part == Part::AllApp) {
                    if (target->index < 0) {
                        const int folderIndex = -target->index - 1;
                        if (folderIndex >= 0 && folderIndex < static_cast<int>(m_folders.size())) {
                            auto& ids = m_folders[folderIndex].apps;
                            if (std::find(ids.begin(), ids.end(), source) == ids.end()) {
                                ids.push_back(source);
                                m_pins.erase(std::remove(m_pins.begin(), m_pins.end(), source), m_pins.end());
                                SaveFolders();
                                SavePins();
                                Kick();
                            }
                        }
                    } else if (target->index >= 0 && target->index < static_cast<int>(m_apps.size())) {
                        const std::wstring targetId = m_apps[target->index].id;
                        if (targetId != source) {
                            const float rx = (p.x - target->rc.left) / std::max(1.f, target->rc.right - target->rc.left);
                            const float ry = (p.y - target->rc.top) / std::max(1.f, target->rc.bottom - target->rc.top);
                            const bool edge = rx < 0.16f || rx > 0.84f || ry < 0.16f || ry > 0.84f;
                            auto from = std::find(m_pins.begin(), m_pins.end(), source);
                            auto to = std::find(m_pins.begin(), m_pins.end(), targetId);
                            if (edge && from != m_pins.end() && to != m_pins.end()) {
                                const size_t at = static_cast<size_t>(to - m_pins.begin());
                                m_pins.erase(from);
                                m_pins.insert(m_pins.begin() + static_cast<std::ptrdiff_t>(at), source);
                                SavePins();
                                Kick();
                            } else {
                                CreateFolder(source, targetId);
                            }
                        }
                    }
                }
                return 0;
            }
        }
        if (QlOwnsInput()) {
            const D2D1_POINT_2F o = Lp() ? LpColumn() : D2D1_POINT_2F{0, 0};
            const D2D1_RECT_F q = QuickLookRect();
            if (p.x - o.x < q.left || p.x - o.x > q.right || p.y - o.y < q.top || p.y - o.y > q.bottom)
                CloseQuickLook();
            return 0;
        }
        if (!Lp() && (p.x < 0 || p.y < 0 || p.x > kW || p.y > kH)) {
            Close();
            return 0;
        }
        if (const Hit* h = HitAt(p.x, p.y)) {
            const Hit copy = *h;
            ActivateHit(copy);
        } else if (Lp()) {
            const D2D1_RECT_F card = SpotPanel();  // Orbit: a click on the card's own padding is not "outside"
            const bool onCard = Orbit() && p.x >= card.left && p.x <= card.right && p.y >= card.top && p.y <= card.bottom;
            if (m_openFolder >= 0) { m_openFolder = -1; Kick(); }
            else if (!onCard) Close();
        }
        return 0;
    }
    case WM_RBUTTONUP: {
        if (QlOwnsInput()) return 0;
        const D2D1_POINT_2F p = ToPanel(lp);
        const Hit* h = HitAt(p.x, p.y);
        if (!h) return 0;
        POINT pt;
        GetCursorPos(&pt);
        const Hit copy = *h;
        if (copy.part == Part::Pin && copy.index >= 0 && copy.index < static_cast<int>(m_pins.size()))
            ShowAppMenu(m_pins[copy.index], pt);
        else if (copy.part == Part::AllApp && copy.index >= 0 && copy.index < static_cast<int>(m_apps.size()))
            ShowAppMenu(m_apps[copy.index].id, pt);
        else if (copy.part == Part::Recent && copy.index >= 0 && copy.index < static_cast<int>(m_recent.size()))
            ShowFileMenu(m_recent[copy.index].path, pt);
        else if (copy.part == Part::Result && copy.index >= 0 && copy.index < static_cast<int>(m_results.size())) {
            const Result r = m_results[copy.index];
            if (r.kind == Kind::App) ShowAppMenu(r.target, pt);
            else if (r.kind == Kind::File || r.kind == Kind::Folder) ShowFileMenu(r.target, pt);
        }
        return 0;
    }    case WM_MOUSEWHEEL:
    case WM_MOUSEHWHEEL:
        if (QlOwnsInput()) return 0;
        if (Orbit() && !m_query.empty() && msg == WM_MOUSEWHEEL) {  // scroll the results
            const int count = static_cast<int>(m_results.size());
            const int step = GET_WHEEL_DELTA_WPARAM(wp) > 0 ? -1 : 1;
            const int top = std::clamp(m_resultTop + step, 0, std::max(0, count - kOrbitRows));
            if (top != m_resultTop) {
                m_resultTop = top;
                m_sel = std::clamp(m_sel, top, std::min(count, top + kOrbitRows) - 1);
                ShowSelected();
                UpdateLivePreview();
                Kick();
            }
            return 0;
        }
        // the wheel on the home view goes down into every app; back at the top, up returns home
        if (Orbit() && SpotMode() && m_query.empty() && msg == WM_MOUSEWHEEL &&
            (GET_WHEEL_DELTA_WPARAM(wp) < 0 ? !m_orbitAll : m_orbitAll && m_scroll.target <= 0.f)) {
            m_orbitAll = !m_orbitAll;
            SwapPage(m_orbitAll ? 1 : -1);
            m_scroll.SetImmediate(0.f);
            m_hoverPart = Part::None;
            BuildHits();
            Kick();
            return 0;
        }
        if (Orbit() && SpotMode() && m_orbitAll && m_query.empty()) {  // scroll the All apps list
            if (msg == WM_MOUSEWHEEL)
                m_scroll.target = std::clamp(m_scroll.target - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * 56.f, 0.f, OrbitAllMaxScroll());  // under one row per notch
            Kick();
            return 0;
        }
        if (Lp()) {
            if (!m_query.empty()) return 0;
            const DWORD now = GetTickCount();
            const float elapsed = m_lpWheelAt ? std::max(0.008f, (now - m_lpWheelAt) / 1000.f) : 0.016f;
            const float rawDelta = -static_cast<float>(GET_WHEEL_DELTA_WPARAM(wp)) / static_cast<float>(WHEEL_DELTA);
            const float from = m_page.value;
            const float intended = from + rawDelta;
            const float lastPage = static_cast<float>(LpPages() - 1);
            float resisted = intended;
            if (resisted < 0.f) resisted *= 0.35f;
            if (resisted > lastPage) resisted = lastPage + (resisted - lastPage) * 0.35f;
            m_page.value = std::clamp(resisted, -0.22f, lastPage + 0.22f);
            m_page.target = m_page.value;
            m_page.velocity = 0.f;
            m_lpWheelVelocity = std::clamp((m_page.value - from) / elapsed, -9.f, 9.f);
            m_lpWheelAt = now;
            m_lpWheelPending = true;
            m_hoverPart = Part::None;
            m_hlA.target = 0.f;
            Kick();
            return 0;
        }
        if (m_query.empty() && m_page.target > 0.5f) {
            const float view = kBottom - kListTop + 4.f, maxScroll = std::max(0.f, m_rowsHeight - view);
            m_scroll.target = std::clamp(m_scroll.target - GET_WHEEL_DELTA_WPARAM(wp) / 120.f * kCellH, 0.f, maxScroll);
            m_hoverPart = Part::None;
            m_hlA.target = 0.f;
            Kick();
        }
        return 0;
    case WM_KEYDOWN: {
        const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        if (m_openFolder >= 0) {
            if (wp == VK_ESCAPE || wp == VK_RETURN) { m_openFolder = -1; Kick(); }
            return 0;
        }
        if (QlOwnsInput()) {  // Quick Look owns the keyboard while it's up
            switch (wp) {
            case VK_SPACE:
                m_qlSwallowChar = true;
                [[fallthrough]];
            case VK_ESCAPE:
                CloseQuickLook();
                return 0;
            case VK_RETURN: {
                const std::wstring path = m_qlPath;
                if (ctrl) {
                    const std::wstring args = L"/select,\"" + path + L"\"";
                    ShellAsync::Open(L"open", L"explorer.exe", args.c_str(), nullptr, SW_SHOWNORMAL);
                } else {
                    ShellAsync::Open(L"open", path.c_str(), nullptr, nullptr, SW_SHOWNORMAL);
                }
                Close();
                return 0;
            }
            case VK_UP:
            case VK_DOWN:  // flip through the results without closing the preview
                if (!m_query.empty()) {
                    MoveSelection(wp == VK_UP ? -1 : 1);
                    const std::wstring next = QuickLookTarget();
                    if (!next.empty() && next != m_qlPath) OpenQuickLook(next);
                }
                return 0;
            }
            return 0;
        }
        if (wp == VK_SPACE && (m_query.empty() || shift)) {
            const std::wstring target = QuickLookTarget();
            if (!target.empty()) {
                m_qlSwallowChar = true;
                m_qlLive = false;
                OpenQuickLook(target);
                return 0;
            }
        }
        if (Lp() && m_query.empty()) {  // Launchpad keys: arrows / Page keys turn pages, Esc closes
            const int page = static_cast<int>(std::lround(m_page.target));
            switch (wp) {
            case VK_LEFT:
            case VK_PRIOR: LpGoPage(page - 1); return 0;
            case VK_RIGHT:
            case VK_NEXT: LpGoPage(page + 1); return 0;
            case VK_HOME: LpGoPage(0); return 0;
            case VK_END: LpGoPage(LpPages() - 1); return 0;
            case VK_ESCAPE: Close(); return 0;
            case VK_TAB: return 0;
            }
        }
        switch (wp) {
        case VK_ESCAPE:
            if (m_inActions) CloseActions();
            else if (!m_query.empty()) SetQuery(L"");
            else if (m_page.target > 0.5f) m_page.target = 0.f, Kick();
            else Close();
            return 0;
        case VK_RETURN:
            if (!m_query.empty() && m_sel < static_cast<int>(m_results.size())) Activate(m_results[m_sel]);
            return 0;
        case VK_UP: MoveSelection(-1); return 0;
        case VK_DOWN: MoveSelection(1); return 0;
        case VK_TAB:
            if (m_query.empty()) {
                if (m_page.target < 0.5f) m_scroll.SetImmediate(0.f);
                m_page.target = m_page.target < 0.5f ? 1.f : 0.f;
                Kick();
            } else if (m_inActions) {
                CloseActions();  // Tab again: back to the results
            } else if ((GetKeyState(VK_SHIFT) & 0x8000) || !OpenActions()) {
                MoveSelection((GetKeyState(VK_SHIFT) & 0x8000) ? -1 : 1);
            }
            return 0;
        case VK_PRIOR:
        case VK_NEXT:
            if (m_query.empty() && m_page.target > 0.5f) {
                const float view = kBottom - kListTop + 4.f, maxScroll = std::max(0.f, m_rowsHeight - view);
                m_scroll.target = std::clamp(m_scroll.target + (wp == VK_NEXT ? view : -view) * 0.85f, 0.f, maxScroll);
                Kick();
            }
            return 0;
        case 'A':
            if (ctrl && !m_query.empty()) {
                m_selectAll = true;
                Kick();
            }
            return 0;
        case 'V':
            if (ctrl) {
                const std::wstring paste = PasteText(m_hwnd);
                if (!paste.empty()) SetQuery((m_selectAll ? L"" : m_query) + paste);
            }
            return 0;
        case VK_BACK:
            if (ctrl) {  // delete the last word
                std::wstring q = m_selectAll ? L"" : m_query;
                while (!q.empty() && q.back() == L' ') q.pop_back();
                while (!q.empty() && q.back() != L' ') q.pop_back();
                SetQuery(q);
            }
            return 0;
        }
        return 0;
    }
    case WM_CHAR: {
        const wchar_t c = static_cast<wchar_t>(wp);
        if (m_openFolder >= 0 && m_openFolder < static_cast<int>(m_folders.size())) {
            auto& name = m_folders[m_openFolder].name;
            if (c == 8) { if (!name.empty()) name.pop_back(); }
            else if (c >= 32 && c != 127 && name.size() < 32) name += c;
            SaveFolders();
            Kick();
            return 0;
        }
        if (m_qlSwallowChar && c == L' ') {  // the Space that opened / closed Quick Look
            m_qlSwallowChar = false;
            return 0;
        }
        if (QlOwnsInput()) return 0;
        if (c == 8) {
            if (GetKeyState(VK_CONTROL) & 0x8000) return 0;  // handled in WM_KEYDOWN
            std::wstring q = m_selectAll ? L"" : m_query;
            if (!q.empty()) {
                q.pop_back();
                if (!q.empty() && IS_HIGH_SURROGATE(q.back())) q.pop_back();
            }
            SetQuery(q);
        } else if (c >= 32 && c != 127) {
            SetQuery((m_selectAll ? L"" : m_query) + c);
        }
        return 0;
    }
    case WM_TIMER:
        if (wp == kTimerHide) {
            FinishClose();
        } else if (wp == kTimerCaret) {
            m_caretOn = !m_caretOn;
            if (++m_blinks >= 16 && m_caretOn) KillTimer(m_hwnd, kTimerCaret);  // like Windows: stop blinking when idle
            Kick();
        } else if (wp == kTimerFiles) {
            KillTimer(m_hwnd, kTimerFiles);
            if (!m_query.empty()) {
                std::wstring fileQuery = m_query;
                std::wstring low = Lower(fileQuery);
                const bool appsOnly = low.rfind(L"app:", 0) == 0, settingsOnly = low.rfind(L"set:", 0) == 0,
                           webOnly = low.rfind(L"web:", 0) == 0;
                if (appsOnly || settingsOnly || webOnly) return 0;
                if (low.rfind(L"file:", 0) == 0) fileQuery.erase(0, 5);
                m_data.RequestFiles(fileQuery, m_queryGen);
            }
        }
        return 0;
    case WM_DPICHANGED:
    case WM_DISPLAYCHANGE:
        Layout();
        m_icons.clear();
        Kick();
        return 0;
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        ValidateRect(m_hwnd, nullptr);
        Kick();
        return 0;
    }
    return DefWindowProcW(m_hwnd, msg, wp, lp);
}
