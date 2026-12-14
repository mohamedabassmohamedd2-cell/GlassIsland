#pragma once
#include <windows.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <wrl/client.h>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

// Captures the desktop *behind* our glass windows (they are excluded from
// capture) into small mip-mapped textures the glass shader samples. One
// capture feeds several targets (island at the top, dock at the bottom).
//
// Uses DXGI Desktop Duplication: Windows reports which screen areas changed, so
// a target only re-renders when something behind it really changed, at most
// ~30 times a second. Paused while a full-screen game or presentation runs.
//
// Live mode runs a background thread; snapshot mode (CaptureNow) is used when
// the windows must stay visible in screenshots.
class Backdrop {
public:
    static constexpr int kMaxTargets = 7;

    ~Backdrop();

    bool Init(ID3D11Device* device, HMONITOR monitor);  // keeps registered targets
    void Shutdown();
    bool IsReady() const { return m_device != nullptr; }
    ID3D11Device* Device() const { return m_device.Get(); }

    int AddTarget(const RECT& screenRegion);  // UI thread; returns target id
    void SetRegion(int id, const RECT& screenRegion);
    void SetFast(int id, bool fast);
    void SetActive(int id, bool active);  // inactive: not captured, texture released  // any fast target -> ~30 fps, else ~5 fps

    bool CaptureNow(UINT timeoutMs);  // UI thread, only when not live

    void StartLive(HWND notify, UINT msg);
    void StopLive();
    bool IsLive() const { return m_thread.joinable(); }
    void SetSuspended(bool on) { m_suspended = on; }  // fullscreen app on our monitor: no capture at all
    unsigned OnFrameReady();  // UI thread; returns a bit mask of updated targets

    ID3D11ShaderResourceView* Srv(int id) const;
    float MaxLod(int id) const;

private:
    struct Target {
        bool used = false;
        bool fast = false;
        bool active = true;
        RECT region{};
        Microsoft::WRL::ComPtr<ID3D11Texture2D> tex;
        Microsoft::WRL::ComPtr<ID3D11ShaderResourceView> srv;
        UINT w = 0, h = 0, mips = 1;
        bool hasFrame = false;
    };

    unsigned m_dupFails = 0;  // capture attempts refused in a row
    bool CreateDuplication();
    bool EnsureTexture(Target& t);
    void CopyFrom(IDXGIResource* resource, unsigned mask);
    unsigned DirtyMask(const DXGI_OUTDUPL_FRAME_INFO& info);
    unsigned UsedMask() const;
    void ThreadMain();

    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_ctx;
    ComPtr<IDXGIOutputDuplication> m_dup;
    HMONITOR m_monitor = nullptr;

    mutable std::mutex m_lock;  // guards target regions/fast flags, m_outputRect, m_pending*
    Target m_targets[kMaxTargets];
    RECT m_outputRect{};
    ComPtr<IDXGIResource> m_pending;
    unsigned m_pendingMask = 0;
    bool m_warnedFormat = false;

    std::atomic<bool> m_refresh{false};
    std::atomic<bool> m_suspended{false};
    std::thread m_thread;
    HANDLE m_stop = nullptr, m_copied = nullptr;
    HWND m_notify = nullptr;
    UINT m_msg = 0;
    std::vector<BYTE> m_meta;
};
