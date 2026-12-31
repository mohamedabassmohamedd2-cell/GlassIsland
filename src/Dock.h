#pragma once
#include <windows.h>
#include <wincodec.h>
#include <cmath>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include <thread>
#include "Backdrop.h"
#include "DockPopup.h"
#include "Gpu.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"

// Floating liquid-glass dock at the bottom of the primary monitor.
// Shows a launcher tile, the user's pinned taskbar apps (from Explorer's own
// pin folder) and other running apps. Hover magnifies icons with a smooth
// falloff, launches bounce, the focused app gets a wider indicator.
// Window tracking is event-driven (shell hook): no polling, zero CPU at rest.
class Dock {
public:
    Dock();
    ~Dock();
    Dock(const Dock&) = delete;
    Dock& operator=(const Dock&) = delete;

    bool Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop, HWND menuOwner);
    // Your own dock pins on top of the taskbar's: [Dock] Added / Hidden in settings.ini.
    void AddApp(const std::wstring& launch);
    void RescanSoon() { ScheduleScan(120); }  // e.g. after a virtual desktop switch
    bool IsCreated() const { return m_hwnd != nullptr; }
    void Reassert() { m_reserved = {}; m_placed = {}; Layout(); }  // after sleep / unlock
    void Show(bool show);
    bool IsShown() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void ApplySettings(const Settings& settings);
    void SetCaptureExcluded(bool excluded);
    void OnBackdropUpdated();
    int BackdropTarget() const { return m_bdTarget; }

    bool IsAnimating() const { return m_hwnd && (m_animating || m_popup.IsAnimating()); }
    // while only the popup animates, pace on its swap chain (ours stops signalling when idle)
    HANDLE FrameWaitHandle() const { return m_animating ? m_renderer.FrameWaitHandle() : m_popup.FrameWaitHandle(); }
    void Tick();

    std::function<void()> onStart;   // the Start tile: our launcher
    std::function<void()> onSearch;  // the Search tile
    std::function<void(POINT)> onContextMenu;  // right-click on the launcher / empty glass
    std::function<void()> onWake;              // glass needs a fresh backdrop (snapshot mode)
    std::function<void()> onIdle;              // every animation finished
    // Pulse: "Chrome · 4% CPU · 812 MB" under a running app's icon
    std::function<std::wstring(const std::vector<HWND>&)> statsFor;
    std::function<void(bool)> onStatsHover;    // a running app is hovered (monitor wants per-app data)
    void RefreshTip();
    void Refresh() { ReloadItems(); }          // re-read pinned apps
    HMONITOR Monitor() const { return m_monitor; }
    void MoveToMonitor(HMONITOR monitor);
    void SetStartOpen(bool on) {  // the Start menu is up: an auto-hiding dock stays with it
        if (on == m_startOpen) return;
        m_startOpen = on;
        if (m_hwnd) UpdateShown();
    }
    void SetPeek(bool on) {  // the corner pill was brought up from the edge: come with it
        if (on == m_peek) return;
        m_peek = on;
        if (!m_hwnd) return;
        UpdateShown();
        if (on) SetWindowPos(m_hwnd, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
    }
    void SetFilled(bool on) {  // a maximized / full-height window on the dock's screen (mode 3)
        if (on == m_filled) return;
        m_filled = on;
        if (m_hwnd) UpdateShown();
    }
    void SetFullscreen(bool on) {  // the app's own detection (borderless games, F11)
        m_fsApp = on;
        if (m_hwnd) ApplyVisibility();
    }
    std::function<void()> onFullscreenHint;  // Explorer reported a fullscreen change
    void SetBadges(const std::map<std::wstring, int>& counts);  // lower-case AUMID -> unread count
    // progress rings: L"::downloads", or a lower-case exe name / AUMID -> (0..1 or < -1.5 for
    // indeterminate, update count). Driven by live activities; no timer of its own.
    void SetProgress(const std::map<std::wstring, std::pair<float, UINT>>& p);

private:
    struct Item;
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);

    void Kick();
    void ConfigureSprings(Item& it) const;
    void ConfigureSprings();
    void Metrics(UINT& pw, UINT& ph);
    void Layout();
    void RegisterAppBar(bool on);
    void ApplyVisibility();
    void TickDock();
    bool m_slidingOut = false;  // the compositor is sliding it away; m_showA stays 1 until it lands
    void Slide(bool in);
    void SlideDone();
    void UpdateShown();      // auto-hide: slide in / out
    void CheckCovered();     // "hide when covered": does the active window overlap the dock?
    void AddStacks();        // Downloads + Recycle Bin
    void RefreshTrash();
    void ApplyTrash(bool full);
    RECT m_placed{};  // last window rect Layout() set: skip the work when nothing moved
    float m_placedDpi = 0;
    POINT PopupAnchor(const Item* it) const;
    void WatchPins();
    HMONITOR Mon();      // the dock's monitor (primary until it follows the mouse)
    bool OnPrimary();

    void ReloadItems();
    void LoadPins();
    void ApplyDockEdits();  // hide removed pins, add the user's own
    void RemoveFromDock(Item* it);
    void KeepInDock(Item* it);
    bool LoadTaskbandPins();                    // Explorer's own ordered pin list (incl. Store apps)
    void AddLinkPin(const std::wstring& lnk);
    void Rescan();
    void ScheduleScan(UINT ms);
    void UpdateActive(HWND fg);

    void ComputeBase();
    void ComputeRendered(double now);
    void UpdateMagnify();
    void UpdateHover();
    void SetTipText(const std::wstring& text);
    bool m_statsHover = false;
    Item* HitItem() const;
    bool Alive(const Item* it) const;

    void Activate(Item* it);
    void Launch(Item* it);
    void Bounce(Item* it, int hops);
    void ItemMenu(Item* it, POINT pt);

    void EnsureResources(ID2D1DeviceContext* ctx);
    static bool NeedsTile(IWICBitmap* bmp);
    static bool IsWindowsSettings(const Item& it);
    void DrawSettingsIcon(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void IconShadow(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawSettingsVector(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void EnsureIcon(Item& it, ID2D1DeviceContext* ctx);
    // Shell icon extraction (one icon can take 10-80 ms) runs on its own thread; results come
    // back as kMsgIcon so the UI thread never waits for the shell.
    struct IconQueue;
    std::shared_ptr<IconQueue> m_iconQ;
    std::map<std::wstring, bool> m_iconInFlight;
    void RequestIcon(const std::wstring& source);
    void StopIconWorker();
    void OnIconLoaded(LPARAM lp);
    bool m_trashQuery = false;
    void Render(double now);
    void DrawStart(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawSearch(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawFolder(ID2D1DeviceContext* ctx, Item& folder, const D2D1_RECT_F& rc, float a);
    // folder stacks ([Dock] Folders=Name>key>key|Name>...): built after the pins are loaded
    void ApplyFolders();
    std::vector<Item*> FolderMembers(const Item& folder) const;
    void SaveFolders();
    void AddToFolder(Item* pin, const std::wstring& folderName);  // empty name: a new folder
    void TakeOutOfFolder(Item* folder, const std::wstring& key);
    void Ungroup(Item* folder);
    void UpdateRegion();

    float IconSize() const { return m_settings.dockIconSize; }
    float Gap() const { return std::round(m_settings.dockIconSize * 0.18f); }
    float BodyH() const { return m_settings.dockIconSize + 18.f; }
    bool Fluent() const { return m_settings.dockStyle == 1; }
    float m_fit = 1.f;   // icons shrunk to fit beside the bottom status pill (1 = full size)
    UINT m_restPx = 0;   // device px the icons rest at: their sharp copies are made at exactly this size

    HWND m_hwnd = nullptr;
    HWND m_menuOwner = nullptr;
    Renderer m_renderer;
    Backdrop* m_backdrop = nullptr;
    int m_bdTarget = -1;
    Settings m_settings;
    float m_dpi = 96.f;
    float m_canvasW = 0, m_canvasH = 0;  // DIP
    UINT m_iconPx = 0;

    std::vector<std::unique_ptr<Item>> m_items;
    std::map<std::wstring, ComPtr<IWICBitmap>> m_iconCache;
    ComPtr<IWICImagingFactory> m_wic;

    Spring m_sepA, m_tipA, m_tipX, m_showA;
    std::vector<float> m_seps;               // separator x positions between groups
    float m_bodyB = 0;                       // body bottom this frame (slides down when hidden)
    bool m_peek = false;
    bool m_covered = false, m_filled = false, m_menuOpen = false, m_startOpen = false, m_trashFull = false;
    std::wstring m_downloads;
    std::map<std::wstring, int> m_badges;
    std::map<std::wstring, std::pair<float, UINT>> m_progress;
    bool m_revealPending = false;  // hidden dock: waiting for the pointer to rest at the edge
    const std::pair<float, UINT>* ProgressFor(const Item& it) const;
    DockPopup m_popup;
    HMONITOR m_monitor = nullptr;
    std::thread m_pinThread;
    HANDLE m_pinStop = nullptr;
    std::thread m_trashThread;
    ComPtr<IDWriteTextFormat> m_fmtBadge;
    LONGLONG m_iconDeadline = 0;
    bool m_iconsPending = false;
    int m_iconsLoaded = 0;
    float m_sepX = -1.f, m_bodyL = 0, m_bodyR = 0, m_tipBottom = 0, m_tipW = 0;
    std::wstring m_tipText;
    // mouse wheel over a running app: its own volume, shown in the tooltip for a moment
    Item* m_volItem = nullptr;
    Item* m_openFolder = nullptr;  // the folder whose grid is showing
    std::vector<std::pair<std::wstring, std::vector<std::wstring>>> m_folders;  // saved: name -> pin keys
    int m_volPct = -1;
    void NudgeVolume(Item* item, int notches);
    ComPtr<IDWriteTextLayout> m_tipLayout;
    ComPtr<IDWriteTextFormat> m_fmtTip;

    bool m_animating = false;
    LARGE_INTEGER m_freq{}, m_last{};
    bool m_hovered = false, m_tracking = false;
    float m_mouseX = 0, m_mouseY = 0;
    Item* m_hover = nullptr;
    Item* m_pressed = nullptr;
    HWND m_fgAtPress = nullptr;
    RECT m_lastRgn{};

    UINT m_shellMsg = 0;
    bool m_appBar = false, m_userShown = false, m_fullscreen = false, m_fsApp = false;
    RECT m_reserved{};

    struct Resources {
        UINT generation = 0xFFFFFFFF;
        ComPtr<ID2D1SolidColorBrush> solid;
        ComPtr<ID2D1LinearGradientBrush> gloss, rim;
        ComPtr<ID2D1RadialGradientBrush> shadow;  // icon contact shadow
        // the vector Settings gear, rendered once into bitmaps (big and resting size): its
        // 36-tooth path was being re-tessellated on the CPU every frame
        ComPtr<ID2D1Bitmap1> gearBig, gearRest;
        UINT gearBigPx = 0, gearRestPx = 0;
    } m_res;
};

struct Dock::Item {
    enum Kind { kStart, kPinned, kRunning, kDownloads, kTrash, kSearch, kFolder } kind = kRunning;
    bool folded = false;                 // a pin kept in a folder: hidden while it has no windows
    std::vector<std::wstring> members;   // kFolder: the pins' keys, in order
    std::wstring name, launch, iconSource;
    std::wstring path, aumid;  // lower-case match keys
    std::vector<HWND> windows;  // z-order, topmost first
    bool removing = false, iconTried = false;
    int tile = -1;  // -1 not measured yet, 0 the icon is already a full tile, 1 put it on one
    ComPtr<IWICBitmap> iconWic;
    ComPtr<ID2D1Bitmap1> icon;
    // a copy pre-scaled (once, high quality) to the resting size: drawn 1:1, so it's sharp and
    // the per-frame draw is a cheap linear blit instead of a 256 px cubic resample
    ComPtr<ID2D1Bitmap1> iconRest;
    UINT iconRestPx = 0;
    UINT iconGen = 0xFFFFFFFF;
    Spring scale, appear, run, act, press, hov;  // hov: Fluent hover tile (0..1)
    float baseX = 0, x = 0, slot = 0, size = 0, top = 0;
    double bounceStart = 0, bounceEnd = 0;

    bool Matches(const std::wstring& wPath, const std::wstring& wAumid) const {
        if (kind == kStart || kind == kSearch || kind == kDownloads || kind == kTrash || kind == kFolder) return false;
        if (!aumid.empty() && aumid == wAumid) return true;
        if (path.empty() || wPath.empty()) return false;
        if (path == wPath) return true;
        // Self-updating apps (Squirrel: Discord, Claude, Teams...) pin a launcher stub
        // "<dir>\app.exe" but run "<dir>\app-1.2.3\app.exe".
        const size_t slash = path.find_last_of(L'\\');
        if (slash == std::wstring::npos) return false;
        const std::wstring dir = path.substr(0, slash + 1), file = path.substr(slash);
        return wPath.size() > path.size() && wPath.compare(0, dir.size(), dir) == 0 &&
               wPath.compare(wPath.size() - file.size(), file.size(), file) == 0;
    }
    bool Owns(HWND h) const { return std::find(windows.begin(), windows.end(), h) != windows.end(); }
};

