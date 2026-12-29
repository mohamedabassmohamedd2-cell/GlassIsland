#include "NativeGlass.h"
#include "Log.h"
#include <dwmapi.h>
#include <DispatcherQueue.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Numerics.h>
#include <winrt/Windows.System.h>
#include <winrt/Windows.UI.h>
#include <winrt/Windows.UI.Composition.h>
#include <winrt/Windows.UI.Composition.Desktop.h>
#include <windows.ui.composition.interop.h>
#include <algorithm>
#include <cmath>

namespace wuc = winrt::Windows::UI::Composition;
namespace abi = ABI::Windows::UI::Composition::Desktop;

namespace {
// One compositor for the UI thread; it lives until the process ends.
ABI::Windows::System::IDispatcherQueueController* g_queue = nullptr;
wuc::Compositor g_comp{nullptr};
bool g_tried = false;
}  // namespace

bool NativeGlass::Startup() {
    if (g_tried) return static_cast<bool>(g_comp);
    g_tried = true;
    try {
        // The UI thread is already an OLE STA (main.cpp): only add the DispatcherQueue.
        DispatcherQueueOptions o{sizeof(o), DQTYPE_THREAD_CURRENT, DQTAT_COM_NONE};
        if (FAILED(CreateDispatcherQueueController(o, &g_queue))) {
            Log(L"Native glass: no DispatcherQueue");
            return false;
        }
        g_comp = wuc::Compositor();
    } catch (const winrt::hresult_error& e) {
        Log(L"Native glass unavailable: 0x%08X", static_cast<unsigned>(e.code()));
        g_comp = nullptr;
    }
    return static_cast<bool>(g_comp);
}

bool NativeGlass::Available() { return static_cast<bool>(g_comp); }

struct NativeGlass::Impl {
    HWND hwnd = nullptr;
    wuc::Desktop::DesktopWindowTarget target{nullptr};
    wuc::SpriteVisual sprite{nullptr};
    wuc::CompositionRoundedRectangleGeometry geo{nullptr};
    float l = -1, t = -1, w = -1, h = -1, r = -1, a = -1;
    bool shown = false;
};

NativeGlass::NativeGlass() : m(std::make_unique<Impl>()) {}
NativeGlass::~NativeGlass() { Detach(); }

bool NativeGlass::Attached() const { return static_cast<bool>(m->sprite); }

bool NativeGlass::Attach(HWND hwnd) {
    if (m->sprite && m->hwnd == hwnd) return true;
    Detach();
    if (!g_comp || !hwnd) return false;
    try {
        BOOL on = TRUE;  // DWMWA_USE_HOSTBACKDROPBRUSH: let DWM feed the backdrop brush
        DwmSetWindowAttribute(hwnd, 17, &on, sizeof(on));
        auto interop = g_comp.as<abi::ICompositorDesktopInterop>();
        // isTopmost = FALSE: below the window's DirectComposition target (the swap chain)
        winrt::check_hresult(interop->CreateDesktopWindowTarget(
            hwnd, FALSE, reinterpret_cast<abi::IDesktopWindowTarget**>(winrt::put_abi(m->target))));
        auto root = g_comp.CreateContainerVisual();
        root.RelativeSizeAdjustment({1.f, 1.f});
        m->sprite = g_comp.CreateSpriteVisual();
        m->sprite.Brush(g_comp.CreateHostBackdropBrush());
        m->geo = g_comp.CreateRoundedRectangleGeometry();
        m->sprite.Clip(g_comp.CreateGeometricClip(m->geo));
        m->sprite.IsVisible(false);
        root.Children().InsertAtTop(m->sprite);
        m->target.Root(root);
        m->hwnd = hwnd;
        return true;
    } catch (const winrt::hresult_error& e) {
        Log(L"Native glass: attach failed 0x%08X", static_cast<unsigned>(e.code()));
        m->sprite = nullptr;
        m->geo = nullptr;
        m->target = nullptr;
        return false;
    }
}

void NativeGlass::Detach() {
    m->sprite = nullptr;
    m->geo = nullptr;
    m->target = nullptr;
    m->hwnd = nullptr;
    m->shown = false;
    m->l = m->t = m->w = m->h = m->r = m->a = -1;
}

void NativeGlass::SetShape(float left, float top, float width, float height, float radius, float opacity) {
    if (!m->sprite) return;
    width = std::max(width, 0.f);
    height = std::max(height, 0.f);
    radius = std::clamp(radius, 0.f, std::min(width, height) / 2);
    opacity = std::clamp(opacity, 0.f, 1.f);
    const bool visible = opacity > 0.003f && width > 0.5f && height > 0.5f;
    if (visible != m->shown) {
        m->sprite.IsVisible(visible);
        m->shown = visible;
    }
    if (!visible) return;
    // Only touch what changed: each property set is a cross-process compositor update.
    if (left != m->l || top != m->t) m->sprite.Offset({left, top, 0.f});
    if (width != m->w || height != m->h) {
        m->sprite.Size({width, height});
        m->geo.Size({width, height});
    }
    if (radius != m->r) m->geo.CornerRadius({radius, radius});
    if (opacity != m->a) m->sprite.Opacity(opacity);
    m->l = left, m->t = top, m->w = width, m->h = height, m->r = radius, m->a = opacity;
}

void NativeGlass::Animate(bool in, float fromX, float fromY, float toX, float toY, float seconds, float scale, float peak,
                          float turn, float ox, float oy) {
    if (!m->sprite || m->w <= 0.f) return;
    const auto ease = g_comp.CreateCubicBezierEasingFunction({0.33f, 1.f}, {0.68f, 1.f});
    const auto span = [](float t) { return winrt::Windows::Foundation::TimeSpan{static_cast<long long>(t * 1e7f)}; };  // 100 ns
    auto offset = g_comp.CreateVector3KeyFrameAnimation();
    offset.InsertKeyFrame(0.f, {m->l + fromX, m->t + fromY, 0.f});
    offset.InsertKeyFrame(1.f, {m->l + toX, m->t + toY, 0.f}, ease);
    offset.Duration(span(seconds));
    auto opacity = g_comp.CreateScalarKeyFrameAnimation();
    opacity.InsertKeyFrame(0.f, in ? 0.f : 1.f);
    opacity.InsertKeyFrame(1.f, in ? 1.f : 0.f, ease);
    opacity.Duration(span(in ? seconds * 0.5f : seconds));
    auto size = g_comp.CreateVector3KeyFrameAnimation();
    size.InsertKeyFrame(0.f, in ? winrt::Windows::Foundation::Numerics::float3{scale, scale, 1.f}
                                : winrt::Windows::Foundation::Numerics::float3{1.f, 1.f, 1.f});
    if (in) size.InsertKeyFrame(turn, {peak, peak, 1.f}, ease);
    size.InsertKeyFrame(1.f, in ? winrt::Windows::Foundation::Numerics::float3{1.f, 1.f, 1.f}
                                : winrt::Windows::Foundation::Numerics::float3{scale, scale, 1.f}, ease);
    size.Duration(span(seconds));
    m->sprite.CenterPoint({ox - m->l, oy - m->t, 0.f});  // the same point the content scales about
    m->sprite.StartAnimation(L"Scale", size);
    m->sprite.StartAnimation(L"Offset", offset);
    m->sprite.StartAnimation(L"Opacity", opacity);
}

void NativeGlass::StopAnimation() {
    if (!m->sprite) return;
    m->sprite.StopAnimation(L"Offset");
    m->sprite.StopAnimation(L"Opacity");
    m->sprite.StopAnimation(L"Scale");
    m->sprite.Scale({1.f, 1.f, 1.f});
    m->l = m->t = m->a = -1;  // the next SetShape writes them again
}

void NativeGlass::Hide() {
    if (m->sprite && m->shown) {
        m->sprite.IsVisible(false);
        m->shown = false;
    }
}
