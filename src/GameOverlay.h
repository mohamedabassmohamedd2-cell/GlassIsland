#pragma once
#include <windows.h>
#include <string>
#include "Gpu.h"
#include "Renderer.h"

// Tiny click-through stats pill shown over fullscreen apps (games, video) when
// everything else hides: CPU / GPU / RAM / VRAM and the clock. Drawn only when a
// new sample arrives (every 2 s): no animation loop, no backdrop capture.
class GameOverlay {
public:
    ~GameOverlay();
    bool Create(HINSTANCE instance, Gpu* gpu);
    void Show(HMONITOR monitor);  // top-left corner of that monitor
    void Hide();
    bool IsShown() const { return m_hwnd && IsWindowVisible(m_hwnd); }
    struct Stats {
        float cpu = 0, gpu = 0, ram = 0;
        double vramUsedGb = 0, vramTotalGb = 0;
        int battery = -1;  // -1: on AC / no battery
        bool hasGpu = false;
    };
    void SetStats(const Stats& s);
    void SetCaptureExcluded(bool excluded);

private:
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    void Render();

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    float m_dpi = 96.f, m_w = 0, m_h = 0;
    Stats m_stats;
    ComPtr<ID2D1SolidColorBrush> m_solid;
    ComPtr<IDWriteTextFormat> m_fmtLabel, m_fmtValue;
    UINT m_gen = 0xFFFFFFFF;
};
