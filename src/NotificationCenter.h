#pragma once
#include <windows.h>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "Backdrop.h"
#include "Gpu.h"
#include "NotificationStore.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"
#include "Extras.h"

// Notification center, Mac style: a tall glass column that slides in from the right
// edge. Notifications grouped by app as stacks (click to fan out), a month calendar
// at the bottom. Fed by NotificationStore (Windows' own notification store).
class NotificationCenter {
public:
    ~NotificationCenter();
    bool Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop);
    bool IsCreated() const { return m_hwnd != nullptr; }
    void Toggle();
    void Warm();  // while hidden: size the surface and draw once, so the first open has nothing to set up
    void Open();
    void Close();
    bool IsOpen() const { return m_hwnd && m_open.target > 0.5f; }
    bool IsShown() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void ApplySettings(const Settings& settings);
    void SetCaptureExcluded(bool excluded);
    void OnBackdropUpdated();
    // "Up Next" above the month calendar: events of today and tomorrow that haven't ended.
    struct UpNext {
        std::wstring title, when;
        bool now = false;
    };
    void SetUpNext(std::vector<UpNext> items);
    void SetWeather(const WeatherInfo* w);  // nullptr: no card
    int BackdropTarget() const { return m_bdTarget; }
    HWND Hwnd() const { return m_hwnd; }

    bool IsAnimating() const { return m_hwnd && m_animating; }
    HANDLE FrameWaitHandle() const { return m_renderer.FrameWaitHandle(); }
    void Tick();

    std::function<void()> onWake, onIdle;
    std::function<void(const Toast&, const IconPixels*)> onNewToast;  // arrived while we were running
    std::function<void(const std::map<std::wstring, int>&)> onCounts;  // lower-case AUMID -> notifications

private:
    enum class Part { None, Clear, Gear, Card, Dismiss, ShowLess, CalPrev, CalNext, CalTitle, CalToday };
    struct Hit {
        Part part;
        int index;
        D2D1_RECT_F rc;
    };
    struct Group {
        std::wstring aumid, app;
        std::vector<int> toasts;  // indexes into m_toasts, newest first
    };
    struct Row {                  // one laid-out card (or a group header when expanded)
        int group = -1, toast = -1;
        bool header = false;
        float y = 0, h = 0;       // in list coordinates (before scrolling)
        int stack = 0;            // cards peeking out below a collapsed group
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
    void ForceForeground();
    void Pull(bool fromStore);
    void Regroup();
    void LayoutRows();
    void Activate(Part part, int index);
    void Dismiss(int row);
    // Removal: the cards slide out to the side first, then the ones below close the gap.
    void Leave(std::set<int64_t> ids, bool all);
    void CommitLeave();
    float Elapsed(ULONGLONG since, float ms) const;  // 0 .. 1 of a motion lasting ms
    void SaveDismissed();
    std::wstring When(uint64_t arrival) const;

    void Render();
    void DrawCard(const Row& r, float y, float alpha);
    void DrawCalendar(const D2D1_RECT_F& rc, float alpha);
    void Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, D2D1_COLOR_F c);
    ID2D1Bitmap1* Icon(const std::wstring& aumid);
    const Hit* HitAt(float x, float y) const;
    D2D1_POINT_2F ToPanel(LPARAM lp) const;

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    Backdrop* m_backdrop = nullptr;
    int m_bdTarget = -1;
    Settings m_settings;
    NotificationStore m_store;
    uint64_t m_newestSeen = 0;
    bool m_primed = false;
    float m_dpi = 96.f;
    bool m_animating = false;
    LARGE_INTEGER m_freq{}, m_last{};
    ID2D1DeviceContext* m_ctx = nullptr;

    // data
    std::vector<Toast> m_all, m_toasts;  // as stored / after dismissals
    std::vector<Group> m_groups;
    std::vector<Row> m_rows;
    std::set<int64_t> m_dismissed;
    uint64_t m_clearedBefore = 0;
    std::wstring m_expanded;  // app id of the group fanned out
    std::map<std::wstring, IconPixels> m_iconPx;
    std::map<std::wstring, ComPtr<ID2D1Bitmap1>> m_iconBmp;
    int m_monthOffset = 0;
    // With notifications to show, the month calendar folds into a one-line "Today" strip
    // (click it for the month); without any, the month shows in full.
    bool m_calOpen = false;
    bool CalCompact() const { return !m_groups.empty() && !m_calOpen; }
    void DrawToday(const D2D1_RECT_F& rc, float alpha);

    // layout (panel DIP)
    float m_h = 600.f, m_listTop = 0, m_listBottom = 0, m_contentH = 0;
    D2D1_RECT_F m_rcCal{}, m_rcNext{};
    std::vector<UpNext> m_next;
    bool m_hasWx = false;
    WeatherInfo m_wx;
    D2D1_RECT_F m_rcWx{};
    void DrawWeather(const D2D1_RECT_F& rc, float a);
    void DrawWeatherContent(const D2D1_RECT_F& rc, float a);
    // The weather card (11 colour-emoji glyphs) costs ~50 ms to draw: it is drawn once into a
    // bitmap and reused until the forecast, DPI or device changes.
    ComPtr<ID2D1Bitmap> m_wxBmp;
    UINT m_wxGen = 0, m_wxBmpGen = ~0u, m_wxBmpRes = ~0u;
    float m_wxBmpDpi = 0.f, m_wxBmpW = 0.f, m_wxBmpH = 0.f;
    void DrawUpNext(const D2D1_RECT_F& rc, float a);

    // motion
    bool m_closingOut = false;  // the compositor is fading it out; draw nothing meanwhile
    void FinishClose();
    Spring m_open, m_scroll, m_press;
    ULONGLONG m_castAt = 0;  // when the cards started arriving (0: at rest)
    int m_castGroup = -1;    // -1 every card, else the stack that is fanning out
    void Cast(int group);
    float CastPhase(int order) const;  // 0 not there yet .. 1 in place, overshooting a little
    std::set<int64_t> m_leaving;        // toast ids on their way out
    bool m_leavingAll = false;          // "Clear all"
    ULONGLONG m_leaveAt = 0, m_shiftAt = 0;
    std::map<int64_t, float> m_shift;   // toast id -> how far below its new place it was
    int m_hoverRow = -1, m_pressRow = -1;
    Part m_downPart = Part::None;
    int m_downIndex = -1;
    bool m_tracking = false;
    std::vector<Hit> m_hits;

    ComPtr<ID2D1SolidColorBrush> m_solid;
    UINT m_resGen = 0xFFFFFFFF;
    ComPtr<IDWriteTextFormat> m_fmtHeader, m_fmtTitle, m_fmtBody, m_fmtSmall, m_fmtSmallR, m_fmtGlyph, m_fmtDay, m_fmtClock;
};
