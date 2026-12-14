#pragma once
#include <windows.h>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>
#include "Backdrop.h"
#include "Gpu.h"
#include "LauncherData.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"
#include "SysMonitor.h"

// Activity: a glass panel that drops from the top bar's Pulse graphs. CPU (with
// per-core bars), GPU (engines + video memory), a memory ring, network and disk
// graphs, the busiest apps (sortable, with Quit) and a "Free up RAM" button.
// Fed once a second by SysMonitor while it is open; draws nothing when closed.
class PulsePanel {
public:
    ~PulsePanel();
    bool Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop);
    bool IsCreated() const { return m_hwnd != nullptr; }
    void Toggle(POINT anchor);
    void Open(POINT anchor);
    void Close();
    bool IsOpen() const { return m_hwnd && m_open.target > 0.5f; }
    bool IsShown() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    void ApplySettings(const Settings& settings);
    void SetCaptureExcluded(bool excluded);
    void OnBackdropUpdated();
    int BackdropTarget() const { return m_bdTarget; }
    HWND Hwnd() const { return m_hwnd; }

    bool IsAnimating() const { return m_hwnd && m_animating; }
    HANDLE FrameWaitHandle() const { return m_renderer.FrameWaitHandle(); }
    void Tick();

    void SetSample(SysMonitor::Sample&& s);
    void OnFreed(int64_t bytes);

    std::function<void()> onWake, onIdle, onFreeMemory;
    std::function<void(bool)> onShownChanged;  // monitor demand follows visibility

private:
    enum class Part { None, SortCpu, SortMem, SortGpu, Quit, Row, Free, TaskMgr };
    struct Hit {
        Part part;
        int index;
        D2D1_RECT_F rc;
    };
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void Kick();
    void Layout();
    void ForceForeground();
    void Render();
    void Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, D2D1_COLOR_F c);
    void Card(const D2D1_RECT_F& rc);
    void Graph(const D2D1_RECT_F& rc, const std::vector<float>& h, float maxV, D2D1_COLOR_F c, bool fill = true);
    void Ring(D2D1_POINT_2F c, float r, float v, D2D1_COLOR_F color);
    void Button(Part part, const D2D1_RECT_F& rc, const std::wstring& label, bool accent);
    ID2D1Bitmap1* Icon(const std::wstring& path);
    const Hit* HitAt(float x, float y) const;
    D2D1_POINT_2F ToPanel(LPARAM lp) const;
    std::vector<int> Order() const;  // app indexes in the chosen sort
    void QuitApp(int index);

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    Backdrop* m_backdrop = nullptr;
    int m_bdTarget = -1;
    Settings m_settings;
    float m_dpi = 96.f, m_h = 0;
    POINT m_anchor{};
    bool m_animating = false, m_tracking = false;
    LARGE_INTEGER m_freq{}, m_last{};
    Spring m_open, m_press;

    SysMonitor::Sample m_s;
    std::set<DWORD> m_windowPids;  // processes with a visible top-level window (can be asked to quit)
    int m_sort = 0;                // 0 CPU, 1 memory, 2 GPU
    int m_hoverRow = -1;
    Part m_hoverPart = Part::None, m_downPart = Part::None;
    int m_downIndex = -1;
    bool m_freeing = false;
    std::wstring m_freedText;
    std::vector<Hit> m_hits;

    std::map<std::wstring, IconPixels> m_iconPx;  // path -> pixels (kept while closed)
    std::map<std::wstring, ComPtr<ID2D1Bitmap1>> m_iconBmp;
    std::set<std::wstring> m_iconFailed;

    ID2D1DeviceContext* m_ctx = nullptr;
    ComPtr<ID2D1SolidColorBrush> m_solid;
    UINT m_resGen = 0xFFFFFFFF;
    ComPtr<IDWriteTextFormat> m_fmtHeader, m_fmtBig, m_fmtLabel, m_fmtSmall, m_fmtSmallR, m_fmtSmallC, m_fmtRow,
        m_fmtButton;
};
