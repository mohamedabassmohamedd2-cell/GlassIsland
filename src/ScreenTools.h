#pragma once
#include <windows.h>
#include <functional>
#include <string>

// v1.0 Phase 5 screen tools. Both freeze the screen first (one capture), then draw over it:
//  - Text Extractor: drag a rectangle; Windows' own OCR (Windows.Media.Ocr) reads it and the
//    text goes to the clipboard.
//  - Color Picker: a magnifying loupe follows the pointer; click copies the colour as HEX,
//    RGB or HSL (right-click switches format; arrow keys move one pixel).
// Esc cancels either. Nothing runs until one is started.
class ScreenTools {
public:
    enum Mode { Text, Color };
    ~ScreenTools();
    bool Start(HINSTANCE instance, Mode mode);
    bool Active() const { return m_active; }
    void Cancel() {
        if (m_active) Finish();
    }
    bool excludeFromCapture = true;  // follows [Glass] VisibleInScreenshots
    std::function<void(const std::wstring& title, const std::wstring& sub)> onResult;  // shown in the notch

private:
    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT Handle(UINT msg, WPARAM wp, LPARAM lp);
    void Paint(HDC dc);
    void Finish();
    void RunOcr(RECT r);
    void CopyColor();
    std::wstring ColorText(COLORREF c) const;
    COLORREF PixelAt(POINT p) const;  // p in overlay client coordinates

    HINSTANCE m_instance = nullptr;
    HWND m_hwnd = nullptr;
    Mode m_mode = Text;
    bool m_active = false, m_dragging = false;
    int m_format = 0;          // 0 HEX, 1 RGB, 2 HSL
    RECT m_virt{};             // the virtual screen
    HDC m_memShot = nullptr, m_memDim = nullptr, m_memBack = nullptr;
    HBITMAP m_shot = nullptr, m_dim = nullptr, m_back = nullptr;
    HGDIOBJ m_oldShot = nullptr, m_oldDim = nullptr, m_oldBack = nullptr;
    BYTE* m_pixels = nullptr;  // m_shot's BGRA bits (top-down)
    POINT m_down{}, m_cur{};
    HFONT m_font = nullptr, m_fontSmall = nullptr;
};
