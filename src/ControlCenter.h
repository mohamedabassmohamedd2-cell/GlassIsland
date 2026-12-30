#pragma once
#include <windows.h>
#include <wincodec.h>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "Backdrop.h"
#include "Gpu.h"
#include "Media.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"
#include "SysControls.h"
#include "AudioMixer.h"
#include <map>

// Quick settings, Mac style: a glass panel that drops from the top-right corner with
// modules for connectivity, dark mode, screenshot, display and sound sliders, and
// what's playing. A module can morph open to a detail page (sound output picker).
class ControlCenter {
public:
    ~ControlCenter();
    bool Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop);
    bool IsCreated() const { return m_hwnd != nullptr; }
    void Toggle();
    void Warm();  // while hidden: size the surface and draw once, so the first open has nothing to set up
    void Open();
    void Close();
    bool IsOpen() const { return m_hwnd && m_open.target > 0.5f; }
    void ToggleWifi();  // the bar's Wi-Fi icon: open straight on the Wi-Fi list, or close
    bool IsShown() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void ApplySettings(const Settings& settings);
    void SetCaptureExcluded(bool excluded);
    void OnBackdropUpdated();
    int BackdropTarget() const { return m_bdTarget; }
    HWND Hwnd() const { return m_hwnd; }

    bool IsAnimating() const { return m_hwnd && m_animating; }
    HANDLE FrameWaitHandle() const { return m_renderer.FrameWaitHandle(); }
    void Tick();

    // state pushed in by the app
    void SetVolume(float level, bool muted);
    void SetBrightness(bool available, int percent);
    void SetMedia(const MediaInfo& info);
    void SetBattery(bool present, int percent, bool onAc);

    std::function<void(float)> onVolume;
    std::function<void(int)> onMedia;  // 0 previous, 1 play/pause, 2 next
    std::function<void(bool)> onFocus;  // Focus / Do Not Disturb tile
    std::function<bool()> focusState;
    std::function<void(int)> onTool;  // 0 Text Extractor, 1 Color Picker
    std::function<void()> onWake, onIdle;

private:
    enum class Part {
        None, Wifi, Bluetooth, Hotspot, Airplane, Dark, Shot, Night, Bright, Volume, SoundMore,
        Prev, Play, Next, Gear, Back, Device, WifiMore, BtMore, PageToggle, Link, Power, Mic, Cast, Project,
        AppVol, AppMute, Focus, TextGrab, ColorPick
    };
    enum class Page { Sound, Wifi, Bluetooth };  // what the expand morph opens into
    struct PageRow {
        wchar_t glyph = 0, trailing = 0;
        std::wstring title, sub;
        bool active = false;  // blue icon: connected / default
        int action = 0;       // page specific: 0 = the item at its index, 1 = location settings
    };
    struct Hit {
        Part part;
        int index;
        D2D1_RECT_F rc;
    };
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void Kick();
    // the screen the panel opens on: the one under the pointer when it opened (you clicked a
    // bar or pill there), so a second monitor's bar opens its panel on that monitor
    HMONITOR m_mon = nullptr;
    HMONITOR PanelMonitor() const;
    void Layout();
    bool m_bottom = false;  // opens from the bottom-right corner, above Windows' taskbar
    float PanelTop() const;  // panel top inside the window, DIP
    void LayoutModules();
    void ForceForeground();
    void Activate(Part part, int index);
    void SetSlider(Part part, float x, float y);
    void VSlider(const D2D1_RECT_F& t, float value, wchar_t glyph, float alpha);  // tall capsule, fills upward
    void Expand(bool open, Page page = Page::Sound);
    std::vector<PageRow> PageRows() const;
    const wchar_t* PageTitle() const;
    const wchar_t* PageSettings() const;
    void PageGeometry(const D2D1_RECT_F& r, D2D1_RECT_F& header, D2D1_RECT_F& link, float& rowsTop, float& rowsBottom) const;
    void DrawConn(const D2D1_RECT_F& rc, float alpha, int only = -1);  // only: 0 Wi-Fi, 1 Bluetooth, filling rc
    D2D1_RECT_F RadioRc(int i) const;
    void DrawSoundBody(const D2D1_RECT_F& r, float alpha);
    void DrawPage(const D2D1_RECT_F& r, float alpha);
    void DrawSwitch(Part part, const D2D1_RECT_F& rc, bool on, float alpha);
    void PullSys();
    void DecodeArt(const std::vector<uint8_t>& bytes);

    void Render();
    void BuildHits();
    const Hit* HitAt(float x, float y) const;
    void Module(const D2D1_RECT_F& rc, float alpha);
    void Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, float alpha);
    void Glyph(wchar_t g, IDWriteTextFormat* f, const D2D1_RECT_F& rc, D2D1_COLOR_F color);
    void DrawToggle(Part part, D2D1_POINT_2F c, float r, wchar_t glyph, bool on, bool enabled, float alpha);
    void Slider(const D2D1_RECT_F& track, float value, wchar_t glyph, float alpha);
    float PressScale(Part part) const;
    D2D1_POINT_2F ToPanel(LPARAM lp) const;

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    Backdrop* m_backdrop = nullptr;
    int m_bdTarget = -1;
    Settings m_settings;
    SysControls m_sys;
    float m_dpi = 96.f;
    bool m_animating = false;
    LARGE_INTEGER m_freq{}, m_last{};
    ID2D1DeviceContext* m_ctx = nullptr;

    // state
    float m_volume = 0.f;
    bool m_muted = false;
    bool m_haveBright = false;
    int m_bright = 50;
    bool m_dark = true, m_focus = false;
    ULONGLONG m_scanUntil = 0;
    ULONGLONG m_closedAt = 0;  // a click on the bar that just closed us must not reopen us  // Wi-Fi scan in progress: a "Searching…" row until then
    void StartWifiScan();
    bool m_hasBattery = false, m_onAc = true;
    int m_battery = 100;
    MediaInfo m_media;
    uint32_t m_artId = 0;
    ComPtr<IWICImagingFactory> m_wic;
    ComPtr<IWICBitmapSource> m_artWic;
    ComPtr<ID2D1Bitmap1> m_art;
    std::vector<AudioOutput> m_outputs;
    // per-app mixer on the Sound page
    AudioMixer m_mixer;
    std::vector<MixerApp> m_apps;
    std::map<DWORD, ComPtr<ID2D1Bitmap1>> m_appIcons;
    int m_dragApp = -1;
    D2D1_RECT_F m_dragRect{};
    UINT m_mixerTicks = 0;
    float AppsTop(float rowsTop) const { return rowsTop + m_outputs.size() * 44.f + 6.f; }
    void DrawApps(const D2D1_RECT_F& r, float top, float bottom, float alpha);
    std::wstring m_defaultOutput;
    int m_power = -1, m_night = -1, m_mic = -1;  // system tiles, read on open
    Page m_page = Page::Sound;
    std::vector<WifiNetwork> m_nets;
    std::vector<BtDevice> m_bts;
    std::wstring m_ssid, m_connecting;

    // layout (panel DIP)
    float m_h = 400.f, m_maxH = 480.f;
    D2D1_RECT_F m_rcConn{}, m_rcHot{}, m_rcPlane{}, m_rcDark{}, m_rcFocus{}, m_rcShot{}, m_rcNight{}, m_rcPower{}, m_rcMic{}, m_rcCast{}, m_rcProject{}, m_rcDisplay{}, m_rcSound{}, m_rcMedia{}, m_rcFoot{};

    // motion
    bool m_closingOut = false;  // the compositor is fading it out; draw nothing meanwhile
    void FinishClose();
    Spring m_open, m_expand, m_volFill, m_brightFill, m_press;
    std::map<int, Spring> m_onSp;  // per toggle: on/off fades its colour and slides its knob
    float OnAnim(Part part, bool on);
    void PullQuick();  // the slower system reads: audio outputs, mic, power mode, night light
    // Hover (Phase 21.2): a soft highlight glides to the control under the mouse.
    Spring m_hvA, m_hvL, m_hvT, m_hvR, m_hvB;
    Part m_hoverPart = Part::None;
    int m_hoverIndex = -1;
    bool m_tracking = false;
    void UpdateHover(const Hit* h);
    static D2D1_COLOR_F Tint(Part part);  // each switch has its own colour when on
    Part m_pressPart = Part::None, m_downPart = Part::None, m_drag = Part::None;
    int m_downIndex = -1;
    std::vector<Hit> m_hits;

    ComPtr<ID2D1SolidColorBrush> m_solid;
    UINT m_resGen = 0xFFFFFFFF;
    ComPtr<IDWriteTextFormat> m_fmtTitle, m_fmtText, m_fmtSub, m_fmtSmall, m_fmtTile, m_fmtGlyph, m_fmtGlyphBig;
};
