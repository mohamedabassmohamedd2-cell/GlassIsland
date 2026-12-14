#pragma once
#include <windows.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>

// Drag-to-notch snapping (v1.0 Phase 4). While a window is being dragged by its title bar,
// moving the pointer into the notch area at the top centre shows four drop targets below
// it: Left half, Maximize, Centre, Right half. Dropping on one places the window there.
// Costs nothing when no window is being dragged (a WinEvent hook; the 30 ms poll runs only
// during a drag).
class SnapZone {
public:
    ~SnapZone() { Stop(); }
    bool Start(HINSTANCE instance);
    void Stop();
    bool Running() const { return m_hook != nullptr; }
    void SetCaptureExcluded(bool excluded);

private:
    static void CALLBACK OnEvent(HWINEVENTHOOK, DWORD ev, HWND hwnd, LONG obj, LONG, DWORD, DWORD);
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void Begin(HWND w);
    void End();
    void Poll();
    void ShowPanel(bool show);
    void Paint();
    void Apply(int target, HWND w);
    int TargetAt(POINT pt) const;

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;   // the drop-target panel (layered, never activates)
    HWINEVENTHOOK m_hook = nullptr;
    HWND m_dragged = nullptr;
    HMONITOR m_mon = nullptr;
    RECT m_panel{};          // screen rect of the panel
    float m_scale = 1.f, m_fmtScale = 0.f;
    int m_hover = -1;
    bool m_shown = false, m_excluded = false;
    Microsoft::WRL::ComPtr<ID2D1Factory> m_d2d;
    Microsoft::WRL::ComPtr<IDWriteFactory> m_dw;
    Microsoft::WRL::ComPtr<IDWriteTextFormat> m_fmt;
};
