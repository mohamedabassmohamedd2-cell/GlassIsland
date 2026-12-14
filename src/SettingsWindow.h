#pragma once
#include <windows.h>
#include <wrl/client.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <functional>
#include <memory>
#include <string>
#include <vector>
#include "Renderer.h"
#include "Settings.h"
#include "SettingsFields.h"
#include "Spring.h"

class Gpu;

// The glass Settings app (Phase 19): an acrylic window with a tabbed sidebar,
// animated switches / sliders / segmented controls and a live preview of the
// desktop. Every change is written to settings.ini and applied at once, so the
// real bar, dock and panels double as the preview. Created on demand and fully
// released on close (window, swap chain, brushes), so it costs nothing at rest.
class SettingsWindow {
public:
    ~SettingsWindow();
    void Open(HINSTANCE instance, Settings* settings, Gpu* gpu);
    void OpenWizard(HINSTANCE instance, Settings* settings, Gpu* gpu);  // first-run setup: three questions
    bool IsDialogMessage(MSG*) { return false; }  // keyboard is handled in the window itself
    bool IsOpen() const { return m_hwnd != nullptr; }
    void Refresh();  // settings or theme changed elsewhere: redraw (and re-tint the frame)

    bool IsAnimating() const { return m_hwnd && m_animating && m_renderer; }
    HANDLE FrameWaitHandle() const { return m_renderer ? m_renderer->FrameWaitHandle() : nullptr; }
    void Tick();

    std::function<void()> onChanged;  // settings struct was modified: apply it

private:
    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    struct Row {
        int field;
        float y, h;
        bool first, last;  // first / last row of its card
    };
    enum class HitKind { None, Tab, Row, Close, Minimize, Link, Button, WizCard, WizNext, WizBack, WizSkip, Search };
    struct Hit {
        HitKind kind = HitKind::None;
        int index = -1;
        bool operator==(const Hit& o) const { return kind == o.kind && index == o.index; }
    };

    static LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);
    LRESULT HandleMessage(UINT msg, WPARAM wp, LPARAM lp);
    void Kick();
    void Render();
    void LayoutTab();
    void SelectTab(int tab);
    void ApplyFrameTheme();
    bool CreateText();
    Hit HitTest(float x, float y) const;
    Hit WizardHit(float x, float y) const;
    void DrawWizard(float alpha);
    void DrawPicto(int step, int card, const D2D1_RECT_F& r, float alpha);
    void WizardNext(bool finish);
    void RunButton(int action, int index);
    void ApplyPreset(int preset);
    void ApplyIslandLook(int look);
    void ExportSettings();
    void ImportSettings();
    void Reloaded();  // settings.ini replaced: reload, re-sync the controls, apply
    int ButtonAt(const Row& r, float x) const;
    D2D1_RECT_F ControlRect(const Row& r) const;
    float RowTop(const Row& r) const;
    void Click(const Hit& h, float x, float y);
    void SetSlider(int field, float x, bool final);
    void Commit(int field, bool final);
    void ScrollBy(float dy);
    float MaxScroll() const;

    // drawing helpers (DIPs)
    void Fill(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c);
    void Stroke(const D2D1_RECT_F& r, float radius, D2D1_COLOR_F c, float w = 1.f);
    void Text(const std::wstring& s, IDWriteTextFormat* f, const D2D1_RECT_F& r, D2D1_COLOR_F c);
    void Glyph(wchar_t g, const D2D1_RECT_F& r, D2D1_COLOR_F c, IDWriteTextFormat* f = nullptr);
    void DrawRow(const Row& r, float top, float alpha);
    void DrawPreview(const D2D1_RECT_F& r, float alpha);
    // a choice shown as pictures: a tiny sketch of option `opt` of picture set `id`
    void DrawPicture(int id, int opt, const D2D1_RECT_F& r, float alpha);
    static bool Shown(const SettingsCatalog::Field& f, const Settings& s) { return !f.shown || f.shown(s); }
    bool Matches(const SettingsCatalog::Field& f) const;  // the search box's text is in its label or help
    void SetQuery(std::wstring q);

    // search: type anywhere (or Ctrl+F) to filter every tab's options by name
    std::wstring m_query;
    bool m_searchFocus = false;

    HWND m_hwnd = nullptr;
    HINSTANCE m_instance = nullptr;
    Settings* m_settings = nullptr;
    Gpu* m_gpu = nullptr;
    std::unique_ptr<Renderer> m_renderer;
    ID2D1DeviceContext* m_ctx = nullptr;  // valid while rendering
    ComPtr<ID2D1SolidColorBrush> m_brush;
    ComPtr<IDWriteTextFormat> m_fApp, m_fTitle, m_fBody, m_fSmall, m_fSmallR, m_fGroup, m_fGlyph, m_fGlyphS, m_fSeg;
    UINT m_gen = 0;
    float m_dpi = 96.f;
    bool m_animating = false, m_lastLight = false, m_opaque = false;
    LARGE_INTEGER m_last{}, m_freq{};

    int m_tab = 0;
    std::vector<Row> m_rows;
    float m_contentH = 0;
    Spring m_tabY, m_scroll, m_page;   // sidebar selection, scroll offset, page fade-in
    std::vector<Spring> m_anim;        // per field: switch knob / segment position / slider value
    Hit m_hover, m_press;
    int m_drag = -1;                   // slider being dragged (field index)
    bool m_tracking = false, m_startup = false;
    POINT m_mouse{-1, -1};             // DIP, for the preview dock's magnification
    int m_wizStep = -1;                // setup wizard: -1 off, else 0..2
    int m_wizChoice[3] = {0, 0, 0};    // [0]: the chosen profile (0 Minimalist, 1 Full workspace, 2 Performance)
    bool m_wizSkipped = false;       // Skip: finish without applying a profile
    Spring m_wizSel;                   // the selection ring gliding between the two cards
    ComPtr<IDWriteTextFormat> m_fWrap;  // centred, wrapping (wizard descriptions)
};
