#pragma once
#include <windows.h>
#include <wincodec.h>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>
#include "Backdrop.h"
#include "Gpu.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"
#include "TrayHost.h"
#include "DockPopup.h"

// Thin liquid-glass bar across the top of the primary monitor (replace mode).
// Left: launcher + name of the app in front. Right: other apps' tray icons,
// network / volume / battery, and the clock. The island sits in its centre.
// Redraws only on change (foreground switch, minute tick, tray change, hover).
class TopBar {
public:
    std::function<void()> onWifi;  // the Wi-Fi icon: straight to the network list
    ~TopBar();
    // monitor == nullptr: the primary bar (tray icons, app name, live glass). Otherwise a
    // lighter bar for another monitor: same clock / status / launcher, frosted without capture.
    bool Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop, TrayHost* tray,
                HMONITOR monitor = nullptr);
    HMONITOR Monitor() const { return m_monitor; }
    std::function<void()> onDisplayChange;
    bool IsCreated() const { return m_hwnd != nullptr; }
    void Reassert() { m_reserved = {}; Layout(); }  // after sleep / unlock: send the reservation again
    void Show(bool show);
    bool IsShown() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void ApplySettings(const Settings& settings);
    void SetCaptureExcluded(bool excluded);
    void OnBackdropUpdated();
    int BackdropTarget() const { return m_bdTarget; }
    HWND Hwnd() const { return m_hwnd; }
    static constexpr float kHeight = 32.f;  // DIP

    bool IsAnimating() const { return m_hwnd && (m_animating || m_trayPop.IsAnimating()); }
    HANDLE FrameWaitHandle() const { return m_animating ? m_renderer.FrameWaitHandle() : m_trayPop.FrameWaitHandle(); }
    void Tick();

    void SetFullscreen(bool on) {
        m_fsApp = on;
        if (m_hwnd) ApplyVisibility();
    }
    void SetStartOpen(bool on) {  // the Start menu is up: the pill shows with the dock
        if (on == m_startOpen) return;
        m_startOpen = on;
        if (m_hwnd) ApplyVisibility();
    }
    std::function<void(bool)> onPeek;  // the edge brought the bar back over a maximized window (or let it go)
    void SetMaximized(bool on) {  // a maximized window on this monitor (with "hide when maximized")
        if (m_maxApp == on) return;
        m_maxApp = on;
        if (m_hwnd) ApplyVisibility();
    }
    std::function<void()> onFullscreenHint;
    void OnTrayChanged();
    void SetVolume(float level, bool muted);
    void SetBattery(bool present, int percent, bool onAc);
    void SetPrivacy(bool camera, bool mic);  // orange / green dots by the status icons
    void SetDesktop(int index, int count, const std::wstring& name);  // virtual desktops (shown when count > 1)
    void SetWeather(const std::wstring& icon, const std::wstring& temp);  // empty: hidden
    struct Pulse {
        float cpu = 0, gpu = 0, ram = 0;
        std::vector<float> hCpu, hGpu, hRam;
        bool hasGpu = true;
    };
    void SetPulse(const Pulse& p);

    std::function<void()> onLauncher, onControlCenter, onNotifications, onWake;
    std::function<void(POINT)> onContextMenu;
    std::function<void(float)> onScrollVolume;  // wheel over the volume icon
    std::function<void(POINT)> onPulse;         // sparklines clicked: open Activity below this point
    std::function<void(int)> onSwitchDesktop;   // -1 / +1 (wheel or sideways scroll)
    std::function<void()> onTaskView, onWeather;
    std::function<bool()> panelOpen;            // is a panel opened from the bar still showing?

private:
    enum class Part { None, Launcher, App, Tray, Network, Volume, Battery, Clock, Privacy, Pulse, Desktop, Weather };
    static constexpr int kTrayOverflow = -2;  // Part::Tray index of the "»" button
    int m_trayHidden = 0;
    DockPopup m_trayPop;            // bottom pill: the "^" hidden-icons grid (made on first use)
    bool m_trayPopMade = false;
    Gpu* m_gpu = nullptr;
    HINSTANCE m_instance = nullptr;
    std::vector<TrayIcon> m_trayPopIcons;  // what the grid shows, by index                     // tray icons the notch covers (the first ones)
    void ShowTrayOverflow(POINT pt, bool right);
    struct Hit {
        Part part;
        int index;
        D2D1_RECT_F rc;
    };
    struct IconCache {
        UINT64 serial = 0;
        Microsoft::WRL::ComPtr<IWICBitmapSource> wic;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
        UINT gen = 0xFFFFFFFF;
    };
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    static void CALLBACK OnForeground(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD);

    void Kick();
    void Layout();
    void RegisterAppBar(bool on);
    void ApplyVisibility();
    void UpdateClock();
    void UpdateNetwork();
    void ApplyNetwork(int net, int signal);
    bool m_netBusy = false;
    void UpdateApp(HWND fg);
    void ShowAppMenu(POINT pt);
    void Render();
    void BuildHits(ID2D1DeviceContext* ctx);
    const Hit* HitAt(float x, float y) const;
    void DrawBattery(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc, float a);
    void DrawPulse(ID2D1DeviceContext* ctx, const D2D1_RECT_F& rc);
    Pulse m_pulse;

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    Backdrop* m_backdrop = nullptr;
    TrayHost* m_tray = nullptr;
    int m_bdTarget = -1;
    Settings m_settings;
    float m_dpi = 96.f, m_w = 0;
    bool m_animating = false;
    LARGE_INTEGER m_freq{}, m_last{};
    HWINEVENTHOOK m_fgHook = nullptr;

    // content
    std::wstring m_app, m_clock;
    std::wstring m_clockTime, m_clockDate;  // bottom pill: time over date, like the Windows taskbar
    float m_clockTW = 0.f, m_clockDW = 0.f;
    DWORD m_appPid = 0;
    int m_net = 0;  // 0 offline, 1 wifi, 2 ethernet
    int m_signal = 100;  // Wi-Fi signal quality 0..100
    HANDLE m_netNotify = nullptr, m_wlan = nullptr;
    bool m_micInUse = false, m_camInUse = false;  // privacy dots (orange mic, green camera)
    int m_deskIndex = 0, m_deskCount = 1, m_hwheel = 0;
    std::wstring m_deskName, m_wxIcon, m_wxTemp;
    HWND m_fgWnd = nullptr;  // the app window the name belongs to (for the app menu)
    float m_volume = 0.f;
    bool m_muted = false, m_hasBattery = false, m_onAc = true;
    int m_battery = 100;
    std::vector<TrayIcon> m_icons;
    std::map<std::pair<HWND, UINT>, IconCache> m_iconCache;
    ComPtr<IWICImagingFactory> m_wic;

    // interaction: a highlight pill glides to the hovered item
    std::vector<Hit> m_hits;
    Part m_hoverPart = Part::None;
    int m_hoverIndex = -1;
    Spring m_hlA, m_hlX, m_hlW;
    // "Open" highlight (Phase 21.1): like the Mac menu bar, the icon whose panel or menu is
    // showing keeps a brighter pill until that panel closes.
    Spring m_actA;
    Part m_actPart = Part::None;
    int m_actIndex = -1;
    HWND m_actFg = nullptr, m_actPopup = nullptr;
    DWORD m_actSince = 0;
    void SetActive(Part part, int index);
    void PollActive();
    // Phase 20: "corner pill" style. Only a rounded glass pill in the top-right corner is
    // drawn (and clickable); its left edge glides when items come and go.
    bool Pill() const { return m_settings.barStyle == 0; }
    bool Bottom() const { return BarAtBottom(m_settings); }
    // the pill's lower edge (DIP): at the bottom it is exactly as tall as the dock beside it
    float BarB() const { return Bottom() ? 4.f + m_settings.dockIconSize + 18.f : kHeight; }
    // corner rounding: a capsule up top, the dock's own rounding at the bottom
    float PillR(float h) const { return Bottom() ? h * 0.36f : h / 2; }
    bool Reserve() const { return !m_settings.barHideMaximized && !Bottom(); }  // a bottom pill reserves nothing: the dock does
    Spring m_pillL;
    // Phase 20.3: hidden over a fullscreen app, it slides down when the mouse rests on the top edge
    Spring m_slide;
    bool m_peek = false;
    int m_edgeTicks = 0, m_awayTicks = 0;
    LONG m_slideY = LONG_MIN;
    void PollReveal();
    void PlaceSlide();
    float SlideOffset() const;  // DIPs the drawing is shifted up by while it slides
    float m_pillTarget = 0.f, m_bandT = 0.f, m_bandB = kHeight;
    void UpdatePillRegion();
    bool m_tracking = false;
    RECT m_lastRgn{}, m_lastWin{};

    bool m_appBar = false, m_userShown = false, m_startOpen = false, m_fsApp = false, m_maxApp = false;
    bool m_secondary = false;
    LONG m_screenL = 0;  // monitor's left edge (pixels)
    HMONITOR m_monitor = nullptr;
    RECT m_reserved{};

    ComPtr<ID2D1SolidColorBrush> m_solid;
    ComPtr<ID2D1LinearGradientBrush> m_gloss;
    UINT m_resGen = 0xFFFFFFFF;
    ComPtr<IDWriteTextFormat> m_fmtApp, m_fmtText, m_fmtIcon, m_fmtMini, m_fmtMiniR;
};
