#include "Backdrop.h"
#include "Log.h"
#include <dxgi1_5.h>
#include <shellapi.h>
#include <algorithm>

Backdrop::~Backdrop() {
    Shutdown();
    if (m_stop) CloseHandle(m_stop);
    if (m_copied) CloseHandle(m_copied);
}

bool Backdrop::Init(ID3D11Device* device, HMONITOR monitor) {
    Shutdown();
    m_device = device;
    m_device->GetImmediateContext(&m_ctx);
    m_monitor = monitor;
    if (!m_stop) m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_copied) m_copied = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    for (Target& t : m_targets)
        if (t.used && t.active) EnsureTexture(t);
    if (!CreateDuplication()) Log(L"Desktop capture unavailable; using flat glass");
    return true;
}

void Backdrop::Shutdown() {
    StopLive();
    m_dup.Reset();
    for (Target& t : m_targets) {  // keep regions, drop GPU resources
        t.srv.Reset();
        t.tex.Reset();
        t.w = t.h = 0;
        t.hasFrame = false;
    }
    {
        std::lock_guard g(m_lock);
        m_pending.Reset();
    }
    m_ctx.Reset();
    m_device.Reset();
}

int Backdrop::AddTarget(const RECT& screenRegion) {
    for (int i = 0; i < kMaxTargets; ++i) {
        if (m_targets[i].used) continue;
        {
            std::lock_guard g(m_lock);
            m_targets[i].used = true;
            m_targets[i].region = screenRegion;
        }
        if (m_device) EnsureTexture(m_targets[i]);
        return i;
    }
    return -1;
}

void Backdrop::SetRegion(int id, const RECT& screenRegion) {
    if (id < 0 || id >= kMaxTargets) return;
    {
        std::lock_guard g(m_lock);
        m_targets[id].region = screenRegion;
    }
    if (m_device && m_targets[id].active) EnsureTexture(m_targets[id]);
}

void Backdrop::SetFast(int id, bool fast) {
    if (id < 0 || id >= kMaxTargets) return;
    std::lock_guard g(m_lock);
    m_targets[id].fast = fast;
}

void Backdrop::SetActive(int id, bool active) {
    if (id < 0 || id >= kMaxTargets) return;
    Target& t = m_targets[id];
    {
        std::lock_guard g(m_lock);
        if (t.active == active) return;
        t.active = active;
        if (!active) {  // hidden window: stop capturing for it and free its texture
            t.srv.Reset();
            t.tex.Reset();
            t.w = t.h = 0;
            t.hasFrame = false;
        }
    }
    if (active && m_device) EnsureTexture(t);
    if (active) m_refresh = true;
}

ID3D11ShaderResourceView* Backdrop::Srv(int id) const {
    if (id < 0 || id >= kMaxTargets) return nullptr;
    const Target& t = m_targets[id];
    return t.hasFrame ? t.srv.Get() : nullptr;
}

float Backdrop::MaxLod(int id) const {
    if (id < 0 || id >= kMaxTargets) return 0.f;
    return m_targets[id].mips > 1 ? static_cast<float>(m_targets[id].mips - 1) : 0.f;
}

unsigned Backdrop::UsedMask() const {
    unsigned m = 0;
    for (int i = 0; i < kMaxTargets; ++i)
        if (m_targets[i].used && m_targets[i].active) m |= 1u << i;
    return m;
}

bool Backdrop::CreateDuplication() {
    m_dup.Reset();
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    if (!m_device || FAILED(m_device.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter))) return false;

    ComPtr<IDXGIOutput> output;
    for (UINT i = 0; adapter->EnumOutputs(i, &output) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_OUTPUT_DESC desc{};
        if (FAILED(output->GetDesc(&desc)) || desc.Monitor != m_monitor) continue;

        HRESULT hr = E_FAIL;
        ComPtr<IDXGIOutput5> out5;
        if (SUCCEEDED(output.As(&out5))) {
            // Ask for 8-bit BGRA even on HDR desktops; Windows converts for us.
            const DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
            hr = out5->DuplicateOutput1(m_device.Get(), 0, 1, formats, &m_dup);
        }
        if (FAILED(hr)) {
            ComPtr<IDXGIOutput1> out1;
            if (SUCCEEDED(output.As(&out1))) hr = out1->DuplicateOutput(m_device.Get(), &m_dup);
        }
        if (FAILED(hr)) {
            if (m_dupFails++ == 0)  // once per streak: Windows refuses on the lock screen, UAC, protected content
                Log(L"DuplicateOutput failed: 0x%08X (retrying quietly)", static_cast<unsigned>(hr));
            return false;
        }
        if (m_dupFails) Log(L"Desktop capture back after %u tries", m_dupFails);
        m_dupFails = 0;
        std::lock_guard g(m_lock);
        m_outputRect = desc.DesktopCoordinates;
        return true;
    }
    return false;
}

bool Backdrop::EnsureTexture(Target& t) {
    RECT region;
    {
        std::lock_guard g(m_lock);
        region = t.region;
    }
    const UINT w = static_cast<UINT>(std::max<LONG>(region.right - region.left, 1));
    const UINT h = static_cast<UINT>(std::max<LONG>(region.bottom - region.top, 1));
    if (t.tex && w == t.w && h == t.h) return true;

    t.srv.Reset();
    t.tex.Reset();
    t.hasFrame = false;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 0;  // full mip chain: cheap, high-quality frosting
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
    CHECK_HR(m_device->CreateTexture2D(&td, nullptr, &t.tex));
    CHECK_HR(m_device->CreateShaderResourceView(t.tex.Get(), nullptr, &t.srv));
    t.tex->GetDesc(&td);
    t.w = w;
    t.h = h;
    t.mips = td.MipLevels;
    return true;
}

void Backdrop::CopyFrom(IDXGIResource* resource, unsigned mask) {
    ComPtr<ID3D11Texture2D> src;
    if (!resource || FAILED(resource->QueryInterface(IID_PPV_ARGS(&src)))) return;
    D3D11_TEXTURE2D_DESC sd{};
    src->GetDesc(&sd);
    if (sd.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        if (!m_warnedFormat) Log(L"Desktop format %u not supported for glass", static_cast<unsigned>(sd.Format));
        m_warnedFormat = true;
        return;
    }
    RECT out;
    {
        std::lock_guard g(m_lock);
        out = m_outputRect;
    }
    for (int i = 0; i < kMaxTargets; ++i) {
        Target& t = m_targets[i];
        if (!(mask & (1u << i)) || !t.used || !t.active || !t.tex) continue;
        RECT region;
        {
            std::lock_guard g(m_lock);
            region = t.region;
        }
        // region in output-local pixels, clipped to the output
        const LONG left = region.left - out.left, top = region.top - out.top;
        const LONG srcL = std::max<LONG>(left, 0), srcT = std::max<LONG>(top, 0);
        const LONG srcR = std::min<LONG>(left + static_cast<LONG>(t.w), static_cast<LONG>(sd.Width));
        const LONG srcB = std::min<LONG>(top + static_cast<LONG>(t.h), static_cast<LONG>(sd.Height));
        if (srcR <= srcL || srcB <= srcT) continue;
        const D3D11_BOX box{static_cast<UINT>(srcL), static_cast<UINT>(srcT), 0, static_cast<UINT>(srcR),
                            static_cast<UINT>(srcB), 1};
        m_ctx->CopySubresourceRegion(t.tex.Get(), 0, static_cast<UINT>(srcL - left), static_cast<UINT>(srcT - top),
                                     0, src.Get(), 0, &box);
        m_ctx->GenerateMips(t.srv.Get());
        t.hasFrame = true;
    }
}

bool Backdrop::CaptureNow(UINT timeoutMs) {
    if (!m_device || IsLive()) return false;
    if (!m_dup && !CreateDuplication()) return false;

    DXGI_OUTDUPL_FRAME_INFO info{};
    ComPtr<IDXGIResource> resource;
    const HRESULT hr = m_dup->AcquireNextFrame(timeoutMs, &info, &resource);
    if (hr == DXGI_ERROR_WAIT_TIMEOUT) return true;  // nothing changed: keep the old images
    if (FAILED(hr)) {
        m_dup.Reset();
        return false;
    }
    CopyFrom(resource.Get(), UsedMask());
    resource.Reset();
    m_dup->ReleaseFrame();
    return true;
}

unsigned Backdrop::DirtyMask(const DXGI_OUTDUPL_FRAME_INFO& info) {
    RECT regions[kMaxTargets]{};
    unsigned used = 0;
    {
        std::lock_guard g(m_lock);
        for (int i = 0; i < kMaxTargets; ++i) {
            if (!m_targets[i].used || !m_targets[i].active) continue;
            used |= 1u << i;
            regions[i] = m_targets[i].region;
            OffsetRect(&regions[i], -m_outputRect.left, -m_outputRect.top);
        }
    }
    if (info.TotalMetadataBufferSize == 0) return used;  // no metadata: assume changed
    if (m_meta.size() < info.TotalMetadataBufferSize) m_meta.resize(info.TotalMetadataBufferSize);

    unsigned mask = 0;
    auto test = [&](const RECT& r) {
        for (int i = 0; i < kMaxTargets; ++i) {
            RECT hit;
            if ((used & (1u << i)) && IntersectRect(&hit, &r, &regions[i])) mask |= 1u << i;
        }
    };
    UINT bytes = 0;
    if (SUCCEEDED(m_dup->GetFrameMoveRects(static_cast<UINT>(m_meta.size()),
                                           reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(m_meta.data()), &bytes))) {
        const auto* moves = reinterpret_cast<const DXGI_OUTDUPL_MOVE_RECT*>(m_meta.data());
        for (UINT i = 0; i < bytes / sizeof(DXGI_OUTDUPL_MOVE_RECT); ++i) test(moves[i].DestinationRect);
    }
    if (FAILED(m_dup->GetFrameDirtyRects(static_cast<UINT>(m_meta.size()), reinterpret_cast<RECT*>(m_meta.data()),
                                         &bytes)))
        return used;
    const auto* rects = reinterpret_cast<const RECT*>(m_meta.data());
    for (UINT i = 0; i < bytes / sizeof(RECT); ++i) test(rects[i]);
    return mask;
}

void Backdrop::StartLive(HWND notify, UINT msg) {
    if (IsLive() || !m_device) return;
    m_notify = notify;
    m_msg = msg;
    ResetEvent(m_stop);
    m_thread = std::thread([this] { ThreadMain(); });
}

void Backdrop::StopLive() {
    if (!m_thread.joinable()) return;
    SetEvent(m_stop);
    m_thread.join();
    std::lock_guard g(m_lock);
    m_pending.Reset();
    m_pendingMask = 0;
}

void Backdrop::ThreadMain() {
    SetThreadDescription(GetCurrentThread(), L"GlassIsland backdrop");
    DWORD lastCheck = 0;
    bool paused = false;
    while (WaitForSingleObject(m_stop, 0) != WAIT_OBJECT_0) {
        // Full-screen game or presentation: stop capturing entirely (no overhead for games).
        const DWORD now = GetTickCount();
        if (now - lastCheck > 2000) {
            lastCheck = now;
            QUERY_USER_NOTIFICATION_STATE st{};
            paused = SUCCEEDED(SHQueryUserNotificationState(&st)) &&
                     (st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE);
            if (paused) m_dup.Reset();
        }
        if (paused || m_suspended) {
            if (m_suspended) m_dup.Reset();
            WaitForSingleObject(m_stop, m_suspended ? 500 : 2000);
            continue;
        }
        if (m_refresh.exchange(false)) m_dup.Reset();  // a target was (re)activated: next frame is a full one
        if (!m_dup && !CreateDuplication()) {
            // back off while Windows keeps refusing (1 s, 2 s, 4 s ... 15 s): no busy retry loop
            const DWORD wait = std::min<DWORD>(15000, 1000u << std::min(m_dupFails > 0 ? m_dupFails - 1 : 0u, 4u));
            WaitForSingleObject(m_stop, wait);
            continue;
        }

        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const HRESULT hr = m_dup->AcquireNextFrame(500, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
        if (FAILED(hr)) {  // mode change, secure desktop (UAC), etc.: rebuild shortly
            m_dup.Reset();
            WaitForSingleObject(m_stop, 500);
            continue;
        }

        // LastPresentTime == 0 means only the mouse moved.
        const unsigned mask = info.LastPresentTime.QuadPart != 0 ? DirtyMask(info) : 0;
        if (mask) {
            {
                std::lock_guard g(m_lock);
                m_pending = resource;
                m_pendingMask = mask;
            }
            ResetEvent(m_copied);
            PostMessageW(m_notify, m_msg, 0, 0);
            HANDLE wait[2] = {m_copied, m_stop};
            WaitForMultipleObjects(2, wait, FALSE, 1000);
            std::lock_guard g(m_lock);
            m_pending.Reset();
            m_pendingMask = 0;
        }
        resource.Reset();
        m_dup->ReleaseFrame();

        bool fast = false;
        {
            std::lock_guard g(m_lock);
            for (const Target& t : m_targets) fast = fast || (t.used && t.active && t.fast);
        }
        WaitForSingleObject(m_stop, fast ? 33 : 200);  // cap the update rate
    }
}

unsigned Backdrop::OnFrameReady() {
    ComPtr<IDXGIResource> resource;
    unsigned mask = 0;
    {
        std::lock_guard g(m_lock);
        resource = m_pending;
        mask = m_pendingMask;
    }
    if (resource) CopyFrom(resource.Get(), mask);
    resource.Reset();
    {
        std::lock_guard g(m_lock);
        m_pending.Reset();
        m_pendingMask = 0;
    }
    SetEvent(m_copied);
    return mask;
}
