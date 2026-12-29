#pragma once
#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <dwrite.h>
#include <dcomp.h>
#include "Gpu.h"
#include "NativeGlass.h"

// Constant buffer for the liquid-glass pixel shader (shaders/GlassPS.hlsl). Pixels.
struct GlassParams {
    float cx, cy, hw, hh;
    float radius, scale, refraction, blurLod;
    float darkness, hasBackdrop, opacity, maxLod;
    float canvasW, canvasH, fadeOut, light;  // fadeOut: 0 solid .. 1 invisible; light: set by the renderer
};
static_assert(sizeof(GlassParams) == 64, "must match the HLSL cbuffer");

// Per-window renderer on the shared Gpu: composition swap chain (premultiplied
// alpha) -> DirectComposition visual. Each frame: a D3D pass draws the glass
// (shader), then Direct2D draws highlights and content on top.
class Renderer {
public:
    static inline bool s_trace = false;  // [Debug] FrameLog: time EndDraw / Present
    static void LogFrameStats();         // frames shown / missed per surface since the last call
    // Native glass (v1.0): DrawGlass puts the compositor's live blur behind the shape instead of
    // sampling a captured desktop. Set by the app from [Glass] Liquid / Native.
    static inline bool s_native = false;
    static inline bool s_noShaders = false;  // safe mode: plain Direct2D glass, no pixel shader
    ~Renderer();

    bool Init(Gpu* gpu, HWND hwnd, UINT width, UINT height);
    bool Resize(UINT width, UINT height);

    bool HasGlass() const { return m_ps != nullptr; }
    void SetAlwaysDark(bool on) { m_alwaysDark = on; }
    void SetNoShadow(bool on) { m_noShadow = on; }  // floating panels: no soft shadow around the glass  // the island stays dark in light mode
    void DrawGlass(const GlassParams& params, ID3D11ShaderResourceView* backdrop);  // clears + draws glass
    ID2D1DeviceContext* BeginDraw(float dpi, bool clear = true);
    void EndDrawAndPresent();

    HANDLE FrameWaitHandle() const { return m_frameWait; }  // vsync pacing
    // Entrance / exit run by the compositor: the frame already drawn (and its blur) fades and
    // slides on DWM's own thread, so a busy UI thread cannot make it stutter. In: from the
    // offset (pixels) to rest; out: from rest to the offset.
    // scale < 1 also grows it (in) or shrinks it (out) about the point (ox, oy) in window pixels,
    // with a small overshoot on the way in, the way a phone opens a panel from its button.
    void Animate(bool in, float dx, float dy, float seconds, float scale = 1.f, float ox = 0.f, float oy = 0.f);
    void ResetMotion();  // fully visible, in place
    // Non-blocking: a frame the compositor isn't ready for is dropped instead of stalling the UI
    // thread every window shares; the owner keeps animating while Dropped() so the next vsync redraws.
    void SetNonBlocking(bool on) { m_nonBlocking = on; }
    bool Dropped() const { return m_dropped; }
    IDWriteFactory* DWrite() const { return m_gpu->DWrite(); }
    // Changes whenever this renderer's device resources were rebuilt.
    UINT Generation() const { return m_builtFor; }

private:
    bool EnsureCurrent();
    bool m_noShadow = false;
    bool m_alwaysDark = false;  // rebuild after the shared device was recreated
    bool CreateResources();
    void ReleaseResources();
    bool CreateTargets();
    bool CreateGlassPipeline();

    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    Gpu* m_gpu = nullptr;
    HWND m_hwnd = nullptr;
    UINT m_width = 1, m_height = 1;
    UINT m_builtFor = 0;
    HANDLE m_frameWait = nullptr;
    NativeGlass m_native;
    bool m_glassUsed = false;  // DrawGlass ran this frame (else the native backdrop hides)

    ComPtr<IDXGISwapChain1> m_swapChain;
    ComPtr<ID2D1DeviceContext> m_ctx;
    ComPtr<ID2D1Bitmap1> m_target;
    ComPtr<ID3D11RenderTargetView> m_rtv;
    ComPtr<IDCompositionDevice> m_dcomp;
    ComPtr<IDCompositionTarget> m_dcompTarget;
    ComPtr<IDCompositionVisual> m_visual;
    ComPtr<IDCompositionScaleTransform> m_scale;
    ComPtr<IDCompositionEffectGroup> m_effect;  // opacity of the whole surface

    ComPtr<ID3D11VertexShader> m_vs;
    ComPtr<ID3D11PixelShader> m_ps;
    ComPtr<ID3D11Buffer> m_cb;
    ComPtr<ID3D11SamplerState> m_sampler;
    bool m_nonBlocking = false, m_dropped = false;
};
