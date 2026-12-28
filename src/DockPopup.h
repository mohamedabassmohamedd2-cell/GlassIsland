#pragma once
#include <windows.h>
#include <dwmapi.h>
#include <wincodec.h>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "Gpu.h"
#include "LauncherData.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"

// A small glass card that floats above the dock. Two modes:
//  - Windows: live DWM thumbnails of an app's windows (click to switch, ✕ to close)
//  - Files:   a "stack" grid of the newest files in a folder (Downloads)
// Never activates (the dock keeps focus behaviour simple); the dock decides when
// it opens and closes from hover.
class DockPopup {
public:
    ~DockPopup();
    bool Create(HINSTANCE instance, Gpu* gpu, const Settings& settings);
    void ApplySettings(const Settings& settings) { m_settings = settings; }
    // newLaunch: what "New window" starts (the app's own launch path); empty = no such tile
    void ShowWindows(const std::vector<HWND>& windows, int anchorX, int bottomY, const std::wstring& newLaunch = {});
    void ShowFiles(const std::wstring& title, const std::wstring& folder, int anchorX, int bottomY);
    // a dock folder stack: these apps (name, launch target) in a grid; click one to start it
    void ShowApps(const std::wstring& title, const std::vector<std::pair<std::wstring, std::wstring>>& apps, int anchorX,
                  int bottomY);
    // hidden tray icons (the bottom pill's "^"): a small icon grid; the name shows on hover
    void ShowIcons(const std::vector<std::pair<std::wstring, Microsoft::WRL::ComPtr<IWICBitmapSource>>>& icons,
                   int anchorX, int bottomY);
    bool IsIcons() const { return m_iconMode; }
    std::function<void(int, bool)> onIconClick;  // index, right button
    void Hide();
    bool IsShown() const { return m_hwnd && m_open.target > 0.5f; }
    bool IsFiles() const { return m_files; }
    bool IsHovered() const { return m_hovered; }
    void SetCaptureExcluded(bool excluded);

    bool IsAnimating() const { return m_hwnd && m_animating; }
    void Tick();
    HANDLE FrameWaitHandle() const { return m_renderer.FrameWaitHandle(); }

    std::function<void(bool)> onHover;  // mouse entered / left the card
    std::function<void()> onHidden;     // finished closing

private:
    struct Cell {
        HWND hwnd = nullptr;            // windows mode
        HTHUMBNAIL thumb = nullptr;
        std::wstring title, path;       // files mode: path
        D2D1_RECT_F rc{};               // whole cell (DIP, card coordinates)
        D2D1_RECT_F img{};              // thumbnail / icon area
        bool minimized = false;
        Microsoft::WRL::ComPtr<IWICBitmapSource> wic;  // icon grid mode
    };
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void Kick();
    void Place(float w, float h, int anchorX, int bottomY);
    void ClearThumbs();
    void UpdateThumbs();
    void Render();
    int CellAt(float x, float y) const;
    bool OnClose(float x, float y, int cell) const;
    ID2D1Bitmap1* FileIcon(const std::wstring& path, ID2D1DeviceContext* ctx);

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    Settings m_settings;
    float m_dpi = 96.f, m_w = 0, m_h = 0;
    bool m_animating = false, m_tracking = false, m_hovered = false, m_files = false;
    LARGE_INTEGER m_freq{}, m_last{};
    bool m_closingOut = false;  // the compositor is fading a grid out; draw nothing meanwhile
    void Appear(bool wasShown);
    void FinishHide();
    Spring m_open;
    std::vector<Cell> m_cells;
    std::wstring m_title, m_folder;
    int m_hoverCell = -1;
    bool m_hoverClose = false, m_hoverFooter = false, m_hoverNew = false;
    bool m_iconMode = false;
    std::map<IWICBitmapSource*, ComPtr<ID2D1Bitmap1>> m_wicBmp;  // icon grid: per-source D2D copies
    std::wstring m_newLaunch;   // windows mode: the "New window" tile's target (empty = none)
    D2D1_RECT_F m_newRc{};
    int m_anchorX = 0, m_bottomY = 0;
    bool OnNewTile(float x, float y) const;
    float FootH() const;  // files grid footer ("Open in File Explorer"); none for an app folder
    void ShowGrid(const std::vector<std::pair<std::wstring, std::wstring>>& cells, int anchorX, int bottomY);
    void CloseCell(int cell);  // close that window, then show the rest (or hide when none are left)

    std::map<std::wstring, IconPixels> m_iconPx;
    std::map<std::wstring, ComPtr<ID2D1Bitmap1>> m_iconBmp;
    UINT m_resGen = 0xFFFFFFFF;
    ComPtr<ID2D1SolidColorBrush> m_solid;
    ComPtr<IDWriteTextFormat> m_fmtTitle, m_fmtCell, m_fmtFile, m_fmtGlyph;
};
