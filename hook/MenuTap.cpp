// Runs inside explorer.exe. Gives Explorer's WinUI right-click menus GlassIsland's look through
// XAML Diagnostics (the interface behind Visual Studio's Live Visual Tree). No code is patched:
// it only sets properties on menu elements as they appear, and puts them back when turned off.
#include <windows.h>
#include <unknwn.h>
#include <ocidl.h>
#include <xamlom.h>
#undef GetCurrentTime
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.UI.h>
#include <winrt/Microsoft.UI.Xaml.h>
#include <winrt/Microsoft.UI.Xaml.Controls.h>
#include <winrt/Microsoft.UI.Xaml.Controls.Primitives.h>
#include <winrt/Microsoft.UI.Xaml.Input.h>
#include <winrt/Microsoft.UI.Xaml.Media.h>
#include <cstdio>
#include <share.h>
#include <string>
#include <vector>
#include "../src/MenuHookShared.h"

namespace wf = winrt::Windows::Foundation;
namespace mux = winrt::Microsoft::UI::Xaml;

namespace {
// {6B0E8C1D-2F4A-4C55-9A57-0D3C7E5B91A4}
constexpr GUID kTapClsid{0x6b0e8c1d, 0x2f4a, 0x4c55, {0x9a, 0x57, 0x0d, 0x3c, 0x7e, 0x5b, 0x91, 0xa4}};

HMODULE g_module = nullptr;
uint32_t g_build = 0;
MenuHook::Shared* g_shared = nullptr;
volatile LONG g_started = 0;

void Log(const wchar_t* text) {
    wchar_t path[MAX_PATH];
    if (!GetEnvironmentVariableW(L"LOCALAPPDATA", path, MAX_PATH)) return;
    const std::wstring file = std::wstring(path) + L"\\GlassIsland\\menus-tap.log";
    FILE* f = _wfsopen(file.c_str(), L"a, ccs=UTF-8", _SH_DENYNO);  // readable while Explorer writes
    if (!f) return;
    fwprintf(f, L"%s\n", text);
    fclose(f);
}

bool MapShared() {
    if (g_shared) return true;
    HANDLE map = OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, MenuHook::kMapName);
    if (!map) return false;
    g_shared = static_cast<MenuHook::Shared*>(MapViewOfFile(map, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(MenuHook::Shared)));
    CloseHandle(map);  // the view keeps it alive
    return g_shared != nullptr;
}

// Style only while GlassIsland is running, has the option on, and this is its current library.
bool Active() {
    if (!g_shared || !g_shared->enabled || g_shared->build != g_build) return false;
    static thread_local DWORD pid = 0;
    static thread_local HANDLE owner = nullptr;
    if (pid != g_shared->ownerPid) {
        if (owner) CloseHandle(owner);
        pid = g_shared->ownerPid;
        owner = OpenProcess(SYNCHRONIZE, FALSE, pid);
    }
    return owner && WaitForSingleObject(owner, 0) == WAIT_TIMEOUT;
}

// ---- styling (always on the element's own UI thread) -----------------------------------------

struct Styled {
    winrt::weak_ref<mux::FrameworkElement> element;
    wf::IInspectable background, border, radius, thickness, theme;  // local values before us
    std::vector<winrt::hstring> addedKeys;
    mux::UIElement::PointerEntered_revoker entered;  // rows only
    mux::UIElement::PointerExited_revoker exited;
};
thread_local std::vector<Styled> t_styled;

void Put(const mux::DependencyObject& d, const mux::DependencyProperty& p, const wf::IInspectable& old) {
    if (old == mux::DependencyProperty::UnsetValue()) d.ClearValue(p);
    else d.SetValue(p, old);
}

void Tint(const mux::Controls::Control& row, bool on);

void Restore(Styled& s) {
    s.entered.revoke();
    s.exited.revoke();
    auto e = s.element.get();
    if (!e) return;
    if (auto c = e.try_as<mux::Controls::Control>()) {
        Tint(c, false);
        Put(c, mux::Controls::Control::BackgroundProperty(), s.background);
        Put(c, mux::Controls::Control::BorderBrushProperty(), s.border);
        Put(c, mux::Controls::Control::CornerRadiusProperty(), s.radius);
        Put(c, mux::Controls::Control::BorderThicknessProperty(), s.thickness);
    }
    Put(e, mux::FrameworkElement::RequestedThemeProperty(), s.theme);
    auto res = e.Resources();
    for (const auto& k : s.addedKeys)
        if (res.HasKey(winrt::box_value(k))) res.Remove(winrt::box_value(k));
}

mux::Media::SolidColorBrush Brush(uint8_t a, uint32_t rgb) {
    return mux::Media::SolidColorBrush{winrt::Windows::UI::Color{
        a, static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8), static_cast<uint8_t>(rgb)}};
}

// The menu itself (background and frame), the command bar around it, or one of its rows.
enum class Part { Surface, Bar, Item };

bool InMenu(const mux::DependencyObject& e) {
    auto parent = mux::Media::VisualTreeHelper::GetParent(e);
    for (int i = 0; parent && i < 24; ++i) {
        if (parent.try_as<mux::Controls::MenuFlyoutPresenter>() ||
            parent.try_as<mux::Controls::CommandBarOverflowPresenter>())
            return true;
        parent = mux::Media::VisualTreeHelper::GetParent(parent);
    }
    return false;
}

// Explorer's rows repaint their highlight a moment after the pointer arrives, over any colour or
// resource set on them. A tint placed inside that highlight border stays whatever they do.
void Tint(const mux::Controls::Control& row, bool on) {
    if (mux::Media::VisualTreeHelper::GetChildrenCount(row) == 0) return;
    auto root = mux::Media::VisualTreeHelper::GetChild(row, 0).try_as<mux::FrameworkElement>();
    if (!root) return;
    if (auto border = root.FindName(L"AppBarButtonInnerBorder").try_as<mux::Controls::Border>()) {
        if (!on) {
            border.Child(nullptr);
            return;
        }
        mux::Controls::Border fill;
        fill.Background(Brush(0x80, g_shared->accent));
        fill.CornerRadius(border.CornerRadius());
        border.Child(fill);
        return;
    }
    // MenuFlyout rows are a grid: the tint goes underneath the icon and text.
    auto grid = root.try_as<mux::Controls::Grid>();
    if (!grid) return;
    const auto cells = grid.Children();
    for (uint32_t i = 0; i < cells.Size(); ++i) {
        const auto cell = cells.GetAt(i).try_as<mux::FrameworkElement>();
        if (cell && cell.Name() == L"GlassTint") {
            cells.RemoveAt(i);
            break;
        }
    }
    if (!on) return;
    mux::Controls::Border fill;
    fill.Name(L"GlassTint");
    fill.Background(Brush(0x80, g_shared->accent));
    fill.CornerRadius({8, 8, 8, 8});
    const auto pad = grid.Padding();
    fill.Margin({-pad.Left, -pad.Top, -pad.Right, -pad.Bottom});
    mux::Controls::Grid::SetColumnSpan(fill, 16);
    mux::Controls::Grid::SetRowSpan(fill, 4);
    cells.InsertAt(0, fill);
}

void Style(const mux::FrameworkElement& e, Part part) {
    size_t at = t_styled.size();
    for (size_t i = 0; i < t_styled.size();) {
        auto other = t_styled[i].element.get();
        if (!other) {
            t_styled.erase(t_styled.begin() + i);  // menu gone
            if (at > i) --at;
            continue;
        }
        if (other == e) at = i;
        ++i;
    }
    if (at > t_styled.size()) at = t_styled.size();
    const bool known = at < t_styled.size() && t_styled[at].element.get() == e;

    if (!Active()) {
        if (known) {
            Restore(t_styled[at]);
            t_styled.erase(t_styled.begin() + at);
        }
        return;
    }

    auto control = e.try_as<mux::Controls::Control>();
    if (!known) {
        Styled s;
        s.element = winrt::make_weak(e);
        if (control) {
            s.background = control.ReadLocalValue(mux::Controls::Control::BackgroundProperty());
            s.border = control.ReadLocalValue(mux::Controls::Control::BorderBrushProperty());
            s.radius = control.ReadLocalValue(mux::Controls::Control::CornerRadiusProperty());
            s.thickness = control.ReadLocalValue(mux::Controls::Control::BorderThicknessProperty());
        }
        s.theme = e.ReadLocalValue(mux::FrameworkElement::RequestedThemeProperty());
        t_styled.push_back(std::move(s));
        at = t_styled.size() - 1;
    }

    // Item highlight in the accent colour. Items look these keys up through their menu.
    static constexpr const wchar_t* kHighlight[] = {
        L"MenuFlyoutItemBackgroundPointerOver",       L"MenuFlyoutItemBackgroundPressed",
        L"MenuFlyoutSubItemBackgroundPointerOver",    L"MenuFlyoutSubItemBackgroundPressed",
        L"MenuFlyoutSubItemBackgroundSubMenuOpened",  L"ToggleMenuFlyoutItemBackgroundPointerOver",
        L"ToggleMenuFlyoutItemBackgroundPressed",     L"RadioMenuFlyoutItemBackgroundPointerOver",
        L"RadioMenuFlyoutItemBackgroundPressed",      L"AppBarButtonBackgroundPointerOver",
        L"AppBarButtonBackgroundPressed",             L"AppBarButtonBackgroundSubMenuOpened",
        L"AppBarToggleButtonBackgroundPointerOver",   L"AppBarToggleButtonBackgroundPressed",
        L"CommandBarFlyoutAppBarButtonBackgroundPointerOver", L"CommandBarFlyoutAppBarButtonBackgroundPressed",
        L"CommandBarFlyoutAppBarButtonBackgroundSubMenuOpened",
    };
    const uint32_t accent = g_shared->accent;
    auto res = e.Resources();
    for (const wchar_t* key : kHighlight) {
        const auto boxed = winrt::box_value(winrt::hstring{key});
        bool ours = false;
        for (const auto& k : t_styled[at].addedKeys) ours = ours || k == key;
        if (!ours && res.HasKey(boxed)) continue;  // Explorer's own: leave it
        res.Insert(boxed, Brush(0x70, accent));
        if (!ours) t_styled[at].addedKeys.emplace_back(key);
    }
    e.RequestedTheme(mux::ElementTheme::Dark);  // light text on the dark glass

    if (part == Part::Surface && control) {
        // Acrylic, so what is behind the menu is blurred instead of showing through as text.
        mux::Media::AcrylicBrush glass;
        glass.TintColor({0xFF, 0x0B, 0x0B, 0x0D});
        glass.TintOpacity(0.72);
        glass.TintLuminosityOpacity(winrt::box_value(0.86).as<wf::IReference<double>>());
        glass.FallbackColor({0xF2, 0x0B, 0x0B, 0x0D});
        control.Background(glass);
        control.BorderBrush(Brush(0x2E, 0xFFFFFF));
        control.BorderThickness({1, 1, 1, 1});
    }
    if (part == Part::Item && control) {
        // Explorer's rows ignore the colour keys above, so the row itself is tinted while the
        // pointer is on it; Windows' own faint fill stays on top.
        const auto own = t_styled[at].background;
        Tint(control, false);  // a closed menu may have left it lit
        Put(control, mux::Controls::Control::BackgroundProperty(), own);
        if (!known) {
            t_styled[at].entered = control.PointerEntered(winrt::auto_revoke, [](const wf::IInspectable& sender, const auto&) {
                if (!Active()) return;
                if (auto c = sender.try_as<mux::Controls::Control>()) Tint(c, true);
            });
            t_styled[at].exited = control.PointerExited(winrt::auto_revoke, [own](const wf::IInspectable& sender, const auto&) {
                if (auto c = sender.try_as<mux::Controls::Control>()) {
                    Tint(c, false);
                    Put(c, mux::Controls::Control::BackgroundProperty(), own);
                }
            });
        }
    }
    if (control) {
        const double r = part == Part::Item ? 8 : 14;
        control.CornerRadius({r, r, r, r});
    }
}

// ---- XAML Diagnostics ------------------------------------------------------------------------

struct Tap : winrt::implements<Tap, IObjectWithSite, IVisualTreeServiceCallback2, winrt::non_agile> {
    winrt::com_ptr<IVisualTreeService> service;
    winrt::com_ptr<IXamlDiagnostics> diagnostics;
    winrt::com_ptr<IUnknown> site;

    HRESULT STDMETHODCALLTYPE SetSite(IUnknown* s) noexcept override {
        site.copy_from(s);
        if (!s) return S_OK;
        service = site.try_as<IVisualTreeService>();
        diagnostics = site.try_as<IXamlDiagnostics>();
        if (!service || !diagnostics) return E_NOINTERFACE;
        // Advising on this thread deadlocks Explorer, so a short-lived one does it.
        AddRef();
        HANDLE t = CreateThread(nullptr, 0, [](void* p) -> DWORD {
            auto* self = static_cast<Tap*>(p);
            const HRESULT hr = self->service->AdviseVisualTreeChange(self);
            if (g_shared) g_shared->status = SUCCEEDED(hr) ? MenuHook::kAttached : MenuHook::kFailed;
            self->Release();
            return 0;
        }, this, 0, nullptr);
        if (t) CloseHandle(t);
        else Release();
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSite(REFIID iid, void** out) noexcept override {
        if (!site) return E_FAIL;
        return site->QueryInterface(iid, out);
    }

    HRESULT STDMETHODCALLTYPE OnVisualTreeChange(ParentChildRelation, VisualElement element,
                                                 VisualMutationType mutation) noexcept override {
        if (mutation != Add || !element.Type || !g_shared) return S_OK;
        const std::wstring_view type{element.Type};
        if (g_shared->debug) Log(element.Type);
        const bool surface = type == L"Microsoft.UI.Xaml.Controls.MenuFlyoutPresenter" ||
                             type == L"Microsoft.UI.Xaml.Controls.CommandBarOverflowPresenter" ||
                             type == L"Microsoft.UI.Xaml.Controls.Primitives.CommandBarOverflowPresenter";
        const bool bar = type == L"Microsoft.UI.Xaml.Controls.CommandBarFlyoutCommandBar" ||
                         type == L"Microsoft.UI.Xaml.Controls.Primitives.CommandBarFlyoutCommandBar";
        const bool item = type == L"Microsoft.UI.Xaml.Controls.AppBarButton" ||
                          type == L"Microsoft.UI.Xaml.Controls.AppBarToggleButton" ||
                          type == L"Microsoft.UI.Xaml.Controls.MenuFlyoutItem" ||
                          type == L"Microsoft.UI.Xaml.Controls.ToggleMenuFlyoutItem" ||
                          type == L"Microsoft.UI.Xaml.Controls.RadioMenuFlyoutItem" ||
                          type == L"Microsoft.UI.Xaml.Controls.MenuFlyoutSubItem";
        if (!surface && !bar && !item) return S_OK;
        try {
            wf::IInspectable obj;
            winrt::check_hresult(diagnostics->GetIInspectableFromHandle(
                element.Handle, reinterpret_cast<::IInspectable**>(winrt::put_abi(obj))));
            auto fe = obj.try_as<mux::FrameworkElement>();
            if (!fe || (item && !InMenu(fe))) return S_OK;  // toolbar buttons are AppBarButtons too
            Style(fe, surface ? Part::Surface : bar ? Part::Bar : Part::Item);
        } catch (...) {
            if (g_shared->debug) Log(L"styling failed");
        }
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnElementStateChanged(InstanceHandle, VisualElementState, LPCWSTR) noexcept override {
        return S_OK;
    }
};

struct Factory : winrt::implements<Factory, IClassFactory, winrt::non_agile> {
    HRESULT STDMETHODCALLTYPE CreateInstance(IUnknown* outer, REFIID iid, void** out) noexcept override {
        if (outer) return CLASS_E_NOAGGREGATION;
        try {
            return winrt::make<Tap>().as(iid, out), S_OK;
        } catch (...) {
            return winrt::to_hresult();
        }
    }
    HRESULT STDMETHODCALLTYPE LockServer(BOOL) noexcept override { return S_OK; }
};

DWORD WINAPI Attach(void*) {
    using Initialize = HRESULT(WINAPI*)(LPCWSTR, DWORD, LPCWSTR, LPCWSTR, CLSID, LPCWSTR);
    HMODULE udk = nullptr;
    for (int i = 0; i < 120 && !udk; ++i) {  // a fresh Explorer loads WinUI a little later
        udk = GetModuleHandleW(L"Microsoft.Internal.FrameworkUdk.dll");
        if (!udk) Sleep(500);
    }
    const auto initialize = udk ? reinterpret_cast<Initialize>(GetProcAddress(udk, "InitializeXamlDiagnosticsEx")) : nullptr;
    wchar_t path[MAX_PATH];
    HRESULT hr = E_FAIL;
    if (initialize && GetModuleFileNameW(g_module, path, MAX_PATH)) {
        hr = HRESULT_FROM_WIN32(ERROR_NOT_FOUND);
        for (int i = 1; i <= 64 && hr == HRESULT_FROM_WIN32(ERROR_NOT_FOUND); ++i) {
            wchar_t name[64];
            swprintf_s(name, L"WinUIVisualDiagConnection%d", i);
            hr = initialize(name, GetCurrentProcessId(), L"", path, kTapClsid, nullptr);
        }
    }
    if (FAILED(hr)) {
        wchar_t line[64];
        swprintf_s(line, L"attach failed: 0x%08X", static_cast<unsigned>(hr));
        Log(line);
        if (g_shared) g_shared->status = MenuHook::kFailed;
        InterlockedExchange(&g_started, 0);  // let the next request try again
    }
    return 0;
}
}  // namespace

// GlassIsland hooks the desktop thread with this to get the library loaded, then posts the message.
extern "C" LRESULT CALLBACK GlassMenusHook(int code, WPARAM wp, LPARAM lp) {
    static const UINT attach = RegisterWindowMessageW(MenuHook::kAttachMessage);
    if (code == HC_ACTION && reinterpret_cast<const MSG*>(lp)->message == attach && MapShared() &&
        InterlockedExchange(&g_started, 1) == 0) {
        // Stay loaded after the hook is removed: unloading code XAML still calls would crash Explorer.
        HMODULE pin = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_PIN,
                           reinterpret_cast<LPCWSTR>(&GlassMenusHook), &pin);
        if (HANDLE t = CreateThread(nullptr, 0, &Attach, nullptr, 0, nullptr)) CloseHandle(t);
    }
    return CallNextHookEx(nullptr, code, wp, lp);
}

STDAPI DllGetClassObject(REFCLSID clsid, REFIID iid, void** out) {
    if (clsid != kTapClsid) return CLASS_E_CLASSNOTAVAILABLE;
    try {
        MapShared();
        return winrt::make<Factory>().as(iid, out), S_OK;
    } catch (...) {
        return winrt::to_hresult();
    }
}

STDAPI DllCanUnloadNow() { return S_FALSE; }

BOOL WINAPI DllMain(HINSTANCE module, DWORD reason, void*) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
        // The file is named GlassIslandMenus-<build id in hex>.dll.
        wchar_t path[MAX_PATH]{};
        GetModuleFileNameW(module, path, MAX_PATH);
        if (const wchar_t* dash = wcsrchr(path, L'-')) g_build = wcstoul(dash + 1, nullptr, 16);
    }
    return TRUE;
}
