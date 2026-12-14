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
// capture) into small mip-mapped textures the glass shader samples. Supports
// multiple monitors on the shared D3D11 adapter: only monitors that currently
// intersect at least one active glass target maintain a DXGI Output Duplication.
//
// Live mode runs a background thread; snapshot mode (CaptureNow) is used when
// the windows must stay visible in screenshots.
class Backdrop {
public:
    static constexpr int kMaxTargets = 16;
    static constexpr int kMaxOutputs = 4;

    ~Backdrop();

    bool Init(ID3D11Device* device, HMONITOR preferredMonitor = nullptr);  // keeps registered targets
    void RefreshOutputs();  // re-enumerate adapter outputs after WM_DISPLAYCHANGE
    void Shutdown();
    bool IsReady() const { return m_device != nullptr; }
    ID3D11Device* Device() const { return m_device.Get(); }

    int AddTarget(const RECT& screenRegion);  // UI thread; returns target id
    void RemoveTarget(int id);                // UI thread; frees slot when a transient window closes
    void SetRegion(int id, const RECT& screenRegion);
    void SetFast(int id, bool fast);
    void SetActive(int id, bool active);  // inactive: not captured, texture released

    bool CaptureNow(UINT timeoutMs);  // UI thread, only when not live

    void StartLive(HWND notify, UINT msg);
    void StopLive();
    bool IsLive() const { return m_thread.joinable(); }
    void SetSuspended(bool on) { m_suspended = on; }  // fullscreen app: pause capture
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

    struct OutputSlot {
        HMONITOR monitor = nullptr;
        RECT rect{};
        Microsoft::WRL::ComPtr<IDXGIOutputDuplication> dup;
        unsigned dupFails = 0;
    };

    struct PendingOutput {
        Microsoft::WRL::ComPtr<IDXGIResource> resource;
        unsigned mask = 0;
    };

    void EnumerateAdapterOutputs();
    bool CreateOutputDuplication(OutputSlot& out);
    bool EnsureTexture(Target& t);
    void CopyFrom(const RECT& outRect, IDXGIResource* resource, unsigned mask);
    unsigned TargetsOnOutput(const RECT& outRect) const;
    unsigned DirtyMaskForOutput(OutputSlot& out, const DXGI_OUTDUPL_FRAME_INFO& info, unsigned candidateMask);
    void ThreadMain();

    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;

    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_ctx;
    OutputSlot m_outputs[kMaxOutputs];
    int m_outputCount = 0;

    mutable std::mutex m_lock;  // guards target regions/flags and m_pending
    Target m_targets[kMaxTargets];
    PendingOutput m_pending[kMaxOutputs];
    bool m_warnedFormat = false;

    std::atomic<bool> m_refresh{false};
    std::atomic<bool> m_suspended{false};
    std::thread m_thread;
    HANDLE m_stop = nullptr, m_copied = nullptr;
    HWND m_notify = nullptr;
    UINT m_msg = 0;
    std::vector<BYTE> m_meta;
};
