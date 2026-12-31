#pragma once
#include <windows.h>
#include <functional>
#include <map>
#include <string>
#include <vector>
#include "Backdrop.h"
#include "Gpu.h"
#include "LauncherData.h"
#include "Renderer.h"
#include "Settings.h"
#include "Spring.h"
#include "QuickLook.h"
#include <memory>
#include "Extras.h"
#include "Media.h"

// The Start menu replacement: a liquid-glass panel that drops from the top of the
// screen. Home shows pinned apps and recent files; "All apps" slides in the full
// list; typing searches apps, settings pages, files (Windows Search), does maths
// and offers a web search. Hidden, it costs nothing: no frames, no capture.
class Launcher {
public:
    ~Launcher();
    bool Create(HINSTANCE instance, const Settings& settings, Gpu* gpu, Backdrop* backdrop);
    bool IsCreated() const { return m_hwnd != nullptr; }
    void Toggle();
    void Warm();  // while hidden: size the surface and draw once, so the first open has nothing to set up
    void Open();
    void OpenGrid();  // the Launchpad grid even when the launcher is in Spotlight style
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

    std::function<void()> onWake;  // about to show: refresh the glass (snapshot mode)
    std::function<void(int)> onMedia;  // the menu's player: 0 previous, 1 play / pause, 2 next
    void SetWidgets(const WeatherInfo* weather, const MediaInfo& media);  // nullptr: no forecast yet
    std::function<void(const std::wstring&)> onAddTask;  // "todo ..."
    std::function<void(bool)> onShownChanged;  // the Start menu opened / closed
    std::function<void()> onIdle;  // closed and settled
    std::function<void(const std::wstring&)> onAddToDock;  // "Add to Dock" on an app
    std::function<void(int)> onTool;
    // clipboard history in search: entries newest first; index = position in the history
    struct ClipItem {
        int index = 0;
        std::wstring text;  // text, or a display line for pictures / files
        bool picture = false, files = false, pinned = false;
    };
    std::function<std::vector<ClipItem>()> clipsFor;
    std::function<void(int index, int mode, HWND target)> onClipPaste;  // mode 0 paste, 1 plain text, 2 copy only
    std::function<void(int index)> onClipPin;
    std::function<void()> onClipboard;  // the Clipboard tile: the notch opens on its Clipboard tab  // built-in tool chosen: 0 Text Extractor, 1 Color Picker

private:
    enum class Part { None, Search, Pin, AllApp, Recent, Result, AllAppsBtn, BackBtn, User, SettingsBtn, FilesBtn, Power, PageDot, FolderApp, Category, Chip, Tool, PowerAct, Player };
    int m_lpCat = 0;  // Launchpad filter: 0 All, 1 Pinned, 2 Productivity, 3 Dev Tools, 4 Media & Games, 5 System
    struct Hit {
        Part part;
        int index;
        D2D1_RECT_F rc;  // panel coordinates (DIP)
    };
    enum class Kind { App, Setting, File, Folder, Calc, Web, Tool, Command, Clip };
    // Tab on a result: its actions replace the list until Tab / Shift+Tab / Esc go back
    HWND m_prevFg = nullptr;  // the window that had focus before the launcher: clips paste there
    bool m_inActions = false;
    int m_baseSel = 0;
    bool OpenActions();
    void CloseActions();
    void ClipResults(const std::wstring& filter, size_t max, bool all);
    struct Result {
        Kind kind;
        std::wstring title, subtitle, icon, target;  // icon = icon key; target = app id / uri / path / text
        wchar_t glyph = 0;
        float score = 0;
        int swatch = -1;  // 0xRRGGBB: a colour result shows the colour instead of a glyph
    };
    std::vector<Result> m_baseResults;  // the list behind the actions
    std::wstring m_matchQ;              // the query the results matched (prefixes removed), for highlighting
    LARGE_INTEGER m_lpOpenAt{};         // Launchpad opened: drives the icons' entrance wave
    void DrawMatchedTitle(const std::wstring& title, const D2D1_RECT_F& rc, float alpha);
    struct Icon {
        std::vector<BYTE> px;
        UINT w = 0, h = 0;
        Microsoft::WRL::ComPtr<ID2D1Bitmap1> bmp;
        bool requested = false, none = false;
    };
    struct Row {  // all-apps list: a letter header or up to kCols apps
        wchar_t letter = 0;
        int first = 0, count = 0;
        float y = 0, h = 0;
    };
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void Kick();
    bool MotionReduced() const;
    void Layout();
    void ForceForeground();
    void OnData(WPARAM kind);

    // content
    void Prefetch(std::vector<std::wstring> keys);
    void LoadPins();
    void SavePins();
    void LoadFolders();
    void SaveFolders();
    void CreateFolder(const std::wstring& first, const std::wstring& second);
    void DrawFolderCard(float alpha);
    bool IsPinned(const std::wstring& id) const;
    void TogglePin(const std::wstring& id);
    void LoadFrecency();
    void RecordLaunch(const std::wstring& id);
    float FrecencyScore(const std::wstring& id) const;
    const AppEntry* FindApp(const std::wstring& id) const;
    void BuildRows();
    void SetQuery(std::wstring q);
    void RebuildResults();
    void UpdateLivePreview();
    void Activate(const Result& r);
    void LaunchApp(const std::wstring& id, bool admin = false);
    void ShowAppMenu(const std::wstring& id, POINT pt);
    void ShowFileMenu(const std::wstring& path, POINT pt);
    // Quick Look (bonus): Space on a hovered recent file, Shift+Space on a file result
    std::wstring QuickLookTarget() const;
    void OpenQuickLook(const std::wstring& path);
    void CloseQuickLook();
    void DrawQuickLook(float alpha);
    D2D1_RECT_F QuickLookRect() const;
    void ShowPowerMenu(POINT pt);
    void ActivateHit(const Hit& h);
    int m_resultTop = 0;  // Orbit: first result shown
    void ShowSelected();  // scrolls so the selection is visible and moves the highlight there
    void MoveSelection(int delta);

    // drawing
    void Render();
    void BuildHits();
    const Hit* HitAt(float x, float y) const;
    ID2D1Bitmap1* IconFor(const std::wstring& key);
    void DrawIcon(const std::wstring& key, const D2D1_RECT_F& rc, float alpha);
    void DrawText(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& rc, float alpha);
    void DrawGlyph(wchar_t g, IDWriteTextFormat* f, const D2D1_RECT_F& rc, float alpha);
    void DrawHome(float x0, float alpha);
    void DrawAllApps(float x0, float alpha);
    void DrawResults(float alpha, float width = 720.f);
    void DrawLivePreview(float alpha, const D2D1_RECT_F& rc);
    void DrawFooter(float alpha);
    D2D1_POINT_2F ToPanel(LPARAM lp) const;

    // Launchpad (Phase 20.7): every app on a full-screen grid of pages over a blurred desktop
    bool Lp() const { return m_settings.launcherStyle == 0 || Spotish(); }
    // Spotlight (2) and Orbit (3) share the full-screen surface and the search machinery
    bool Spotish() const { return m_settings.launcherStyle == 2 || m_settings.launcherStyle == 3; }
    bool Orbit() const { return m_settings.launcherStyle == 3; }
    float m_orbitX = 0.f, m_orbitBottom = 0.f;  // Orbit: where it rises from (DIP, above the Start button)
    void PlaceOrbit();  // anchors the card (where it was asked for) and fits the window to it
    void FitOrbit();
    bool m_closingOut = false;  // Orbit: the compositor is fading it out; draw nothing meanwhile
    void FinishClose();
    POINT m_orbitAnchor{};
    bool m_orbitPlaced = false;
    int m_orbitTab = 0;       // Orbit, field empty: 0 All, 1 Pinned, 2 Recent, 3 Tools
    bool m_orbitAll = false;  // Orbit: "All apps" shows as a scrolling list inside the hub
    float OrbitAllMaxScroll() const;
    float OrbitAllLetterY(int letter) const;  // 0 = "#", 1..26 = A..Z: where that section starts in the list
    void DrawOrbitHome(const D2D1_RECT_F& area, float alpha);
    int ChipIndex() const;       // the selected chip: home view, or search scope while typing
    void SwapPage(int direction);  // the new page slides in from the right (+1) or left (-1)
    float SwapShift() const { return (1.f - m_swap.value) * 36.f * m_swapDir; }
    float SwapAlpha() const { return std::clamp(m_swap.value, 0.f, 1.f); }
    Spring m_swap, m_chip;
    float m_swapDir = 1.f;
    void BuildHitsLp();
    void RenderLp();
    void LpGrid(float& left, float& top, float& cellW, float& cellH) const;
    int LpPages() const;
    void LpGoPage(int page);
    D2D1_POINT_2F LpColumn() const { return {(m_lpW - kPanelW) / 2.f, Spotish() ? 66.f : 2.f}; }  // where search results sit
    static constexpr float kPanelW = 720.f;
    int LpCols() const { return m_settings.launcherGridDensity == 0 ? 6 : (m_settings.launcherGridDensity == 2 ? 8 : 7); }
    int LpRows() const { return m_settings.launcherGridDensity == 0 ? 4 : (m_settings.launcherGridDensity == 2 ? 6 : 5); }
    float m_lpW = 0, m_lpH = 0;        // the layout area: the whole screen (Spotlight) or the floating card
    float m_winW = 0, m_winH = 0;      // the full-screen input surface
    float m_cardX = 0, m_cardY = 0;    // where the floating app grid card sits on it
    void ApplyLpFrame();
    std::vector<int> m_lpOrder;  // indices into m_apps: pinned first, then A-Z
    int m_lpWheel = 0;
    DWORD m_lpWheelAt = 0;
    float m_lpWheelVelocity = 0.f;
    bool m_lpWheelPending = false;

    HWND m_hwnd = nullptr;
    Renderer m_renderer;
    Backdrop* m_backdrop = nullptr;
    int m_bdTarget = -1;
    Settings m_settings;
    LauncherData m_data;
    float m_dpi = 96.f;
    bool m_animating = false;
    LARGE_INTEGER m_freq{}, m_last{};
    ID2D1DeviceContext* m_ctx = nullptr;  // valid during Render only

    // data
    struct Frecency { unsigned count = 0; long long last = 0; };
    int m_fgCategory = 0;  // AppCategory() of the app in front when the launcher opened
    static int ForegroundCategory();
    std::map<std::wstring, Frecency> m_frecency;
    bool m_frecencyLoaded = false;
    std::vector<AppEntry> m_apps;
    struct AppFolder { std::wstring name; std::vector<std::wstring> apps; };
    std::vector<AppFolder> m_folders;
    int m_openFolder = -1;
    std::vector<std::wstring> m_pins;
    bool m_pinsLoaded = false;
    std::vector<FileEntry> m_recent, m_files;
    std::vector<Row> m_rows;
    float m_rowsHeight = 0;
    std::wstring m_user, m_userPic;
    WeatherInfo m_wx;
    MediaInfo m_np;  // now playing
    bool m_hasWx = false;
    DWORD m_appsAt = 0;
    std::map<std::wstring, Icon> m_icons;
    std::vector<std::wstring> m_wantIcons;
    UINT m_iconPx = 48;

    // search
    std::wstring m_query;
    bool m_selectAll = false, m_caretOn = true;
    int m_blinks = 0;
    UINT m_queryGen = 0, m_filesGen = 0;
    std::vector<Result> m_results;
    int m_sel = 0;

    // motion
    Spring m_open, m_page, m_scroll, m_search, m_selY;
    // Spotlight (v1.0 redesign): one glass panel that grows down from the search bar
    Spring m_spotH;
    // Orbit's "haptic" press: the thing under the pointer squashes while held and springs back
    // past its size on release (an underdamped spring), so a click is felt as well as seen
    Spring m_tap;
    Part m_tapPart = Part::None;
    int m_tapIndex = -1;
    bool m_tapDown = false;
    float TapScale(Part part, int index) const {
        return part == m_tapPart && index == m_tapIndex ? 1.f - 0.07f * std::clamp(m_tap.value, -0.6f, 1.f) : 1.f;
    }
    bool m_spotGrid = false;  // "Apps" chip / dock tile: show the Launchpad grid instead
    bool m_qlLive = false;    // the file preview inside the results, not a full Quick Look: typing goes on
    bool SpotMode() const { return Spotish() && !m_spotGrid; }
    bool QlOwnsInput() const { return m_qlA.target > 0.f && !m_qlLive; }
    D2D1_RECT_F SpotPanel() const;
    float SpotTargetH() const;
    void BuildHitsSpot();
    void RenderSpot();
    void DrawSpotPreview(const D2D1_RECT_F& rc, float alpha);
    Spring m_hlX, m_hlY, m_hlW, m_hlH, m_hlA;
    Spring m_tabUX, m_tabUW;  // the app grid's gliding category underline
    // Bento app grid: the right rail (recent files, tool tiles, power) and the grid beside it
    float RailX() const { return m_lpW - 300.f - 28.f; }
    float GridRight() const { return RailX() - 28.f; }
    void RunPower(int cmd);
    void DrawRail(float alpha);
    std::vector<Hit> m_hits;
    Part m_hoverPart = Part::None;
    int m_hoverIndex = -1;
    bool m_tracking = false;
    bool m_pinDragCandidate = false, m_pinDragging = false;
    int m_dragFolderIndex = -1;
    std::wstring m_dragPinId;
    D2D1_POINT_2F m_dragOrigin{};
    bool m_menuOpen = false;  // a popup menu takes focus: don't treat that as "clicked away"
    Spring m_qlA;
    std::wstring m_qlPath;
    std::unique_ptr<QuickLookContent> m_ql;
    ComPtr<ID2D1Bitmap1> m_qlBmp;
    UINT m_qlGen = 0, m_qlBmpGen = 0xFFFFFFFF;
    bool m_qlSwallowChar = false;

    ComPtr<ID2D1SolidColorBrush> m_solid;
    UINT m_resGen = 0xFFFFFFFF;
    ComPtr<IDWriteTextFormat> m_fmtSearch, m_fmtHeader, m_fmtLabel, m_fmtTitle, m_fmtSub, m_fmtGlyph, m_fmtGlyphBig, m_fmtWidget,
        m_fmtLetter, m_fmtMono;
    ComPtr<IDWriteTextFormat> m_fmtOrbitTime, m_fmtOrbitName, m_fmtRail;  // Orbit: clock, app name, A-Z rail
};
