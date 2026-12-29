#pragma once
#include <windows.h>
#include <memory>

// Native glass (v1.0, Phase 1): the compositor's own live blur behind a window, clipped to a
// rounded shape. Uses Windows.UI.Composition's HostBackdropBrush on a DesktopWindowTarget
// that sits *under* the window's DirectComposition content, so the existing swap chain keeps
// drawing tint, rim light and content on top. No desktop capture, no copies, every monitor,
// real time. The compositor turns it into a solid colour by itself when the user switches
// transparency effects off or battery saver is on.
//
// All calls on the UI thread. Heavy WinRT headers stay in NativeGlass.cpp.
class NativeGlass {
public:
    NativeGlass();
    ~NativeGlass();
    NativeGlass(const NativeGlass&) = delete;
    NativeGlass& operator=(const NativeGlass&) = delete;

    // One-time per process (creates the UI thread's DispatcherQueue). False on Windows
    // versions without the composition interop.
    static bool Startup();
    static bool Available();

    bool Attach(HWND hwnd);  // idempotent
    void Detach();
    bool Attached() const;
    // Pixels, window-relative. opacity 0..1 (open / close fades).
    void SetShape(float left, float top, float width, float height, float radius, float opacity);
    void Hide();
    // The blur's half of Renderer::Animate: the compositor slides and fades the current shape.
    void Animate(bool in, float fromX, float fromY, float toX, float toY, float seconds, float scale, float peak, float turn,
                 float ox, float oy);
    void StopAnimation();

private:
    struct Impl;
    std::unique_ptr<Impl> m;
};
