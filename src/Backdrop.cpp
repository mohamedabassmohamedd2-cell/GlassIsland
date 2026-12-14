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

bool Backdrop::Init(ID3D11Device* device, HMONITOR) {
    Shutdown();
    if (!device) return false;
    m_device = device;
    m_device->GetImmediateContext(&m_ctx);
    if (!m_stop) m_stop = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!m_copied) m_copied = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    EnumerateAdapterOutputs();
    for (Target& t : m_targets)
        if (t.used && t.active) EnsureTexture(t);
    bool anyDup = false;
    for (int o = 0; o < m_outputCount; ++o)
        if (TargetsOnOutput(m_outputs[o].rect) != 0) anyDup |= CreateOutputDuplication(m_outputs[o]);
    if (m_outputCount == 0) Log(L"Desktop capture unavailable; using flat glass");
    (void)anyDup;
    return true;
}

void Backdrop::RefreshOutputs() {
    if (!m_device) return;
    const bool wasLive = IsLive();
    HWND notify = m_notify;
    UINT msg = m_msg;
    if (wasLive) StopLive();
    for (OutputSlot& o : m_outputs) {
        o.dup.Reset();
        o.dupFails = 0;
    }
    EnumerateAdapterOutputs();
    m_refresh = true;
    if (wasLive) StartLive(notify, msg);
}

void Backdrop::Shutdown() {
    StopLive();
    for (OutputSlot& o : m_outputs) {
        o.dup.Reset();
        o.monitor = nullptr;
        o.rect = {};
        o.dupFails = 0;
    }
    m_outputCount = 0;
    for (Target& t : m_targets) {  // keep regions, drop GPU resources
        t.srv.Reset();
        t.tex.Reset();
        t.w = t.h = 0;
        t.hasFrame = false;
    }
    {
        std::lock_guard g(m_lock);
        for (PendingOutput& p : m_pending) {
            p.resource.Reset();
            p.mask = 0;
        }
    }
    m_ctx.Reset();
    m_device.Reset();
}

void Backdrop::EnumerateAdapterOutputs() {
    m_outputCount = 0;
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    if (!m_device || FAILED(m_device.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter))) return;

    ComPtr<IDXGIOutput> output;
    for (UINT i = 0; m_outputCount < kMaxOutputs && adapter->EnumOutputs(i, &output) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_OUTPUT_DESC desc{};
        if (FAILED(output->GetDesc(&desc)) || !desc.AttachedToDesktop || !desc.Monitor) continue;
        OutputSlot& slot = m_outputs[m_outputCount++];
        slot.monitor = desc.Monitor;
        slot.rect = desc.DesktopCoordinates;
        slot.dup.Reset();
        slot.dupFails = 0;
    }
}

int Backdrop::AddTarget(const RECT& screenRegion) {
    int slot = -1;
    {
        std::lock_guard g(m_lock);
        for (int i = 0; i < kMaxTargets; ++i) {
            if (m_targets[i].used) continue;
            m_targets[i].used = true;
            m_targets[i].active = true;
            m_targets[i].fast = false;
            m_targets[i].region = screenRegion;
            slot = i;
            break;
        }
    }
    if (slot >= 0) {
        if (m_device) EnsureTexture(m_targets[slot]);
        m_refresh = true;
    }
    return slot;
}

void Backdrop::RemoveTarget(int id) {
    if (id < 0 || id >= kMaxTargets) return;
    Target& t = m_targets[id];
    {
        std::lock_guard g(m_lock);
        t.used = false;
        t.active = false;
        t.fast = false;
        t.region = {};
    }
    t.srv.Reset();
    t.tex.Reset();
    t.w = t.h = 0;
    t.hasFrame = false;
}

void Backdrop::SetRegion(int id, const RECT& screenRegion) {
    if (id < 0 || id >= kMaxTargets) return;
    bool changed = false;
    bool active = false;
    {
        std::lock_guard g(m_lock);
        changed = !EqualRect(&m_targets[id].region, &screenRegion);
        m_targets[id].region = screenRegion;
        active = m_targets[id].active;
    }
    if (m_device && active) EnsureTexture(m_targets[id]);
    if (changed && active) m_refresh = true;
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
    }
    if (!active) {
        t.srv.Reset();
        t.tex.Reset();
        t.w = t.h = 0;
        t.hasFrame = false;
        return;
    }
    if (m_device) EnsureTexture(t);
    m_refresh = true;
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

unsigned Backdrop::TargetsOnOutput(const RECT& outRect) const {
    std::lock_guard g(m_lock);
    unsigned m = 0;
    for (int i = 0; i < kMaxTargets; ++i) {
        if (!m_targets[i].used || !m_targets[i].active) continue;
        RECT hit{};
        if (IntersectRect(&hit, &m_targets[i].region, &outRect)) m |= (1u << i);
    }
    return m;
}

bool Backdrop::CreateOutputDuplication(OutputSlot& slot) {
    slot.dup.Reset();
    ComPtr<IDXGIDevice> dxgiDevice;
    ComPtr<IDXGIAdapter> adapter;
    if (!m_device || !slot.monitor || FAILED(m_device.As(&dxgiDevice)) || FAILED(dxgiDevice->GetAdapter(&adapter)))
        return false;

    ComPtr<IDXGIOutput> output;
    for (UINT i = 0; adapter->EnumOutputs(i, &output) != DXGI_ERROR_NOT_FOUND; ++i) {
        DXGI_OUTPUT_DESC desc{};
        if (FAILED(output->GetDesc(&desc)) || desc.Monitor != slot.monitor) continue;

        HRESULT hr = E_FAIL;
        ComPtr<IDXGIOutput5> out5;
        if (SUCCEEDED(output.As(&out5))) {
            const DXGI_FORMAT formats[] = {DXGI_FORMAT_B8G8R8A8_UNORM};
            hr = out5->DuplicateOutput1(m_device.Get(), 0, 1, formats, &slot.dup);
        }
        if (FAILED(hr)) {
            ComPtr<IDXGIOutput1> out1;
            if (SUCCEEDED(output.As(&out1))) hr = out1->DuplicateOutput(m_device.Get(), &slot.dup);
        }
        if (FAILED(hr)) {
            if (slot.dupFails++ == 0)
                Log(L"DuplicateOutput failed: 0x%08X (retrying quietly)", static_cast<unsigned>(hr));
            return false;
        }
        if (slot.dupFails) Log(L"Desktop capture back after %u tries", slot.dupFails);
        slot.dupFails = 0;
        slot.rect = desc.DesktopCoordinates;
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
    td.MipLevels = 0;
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

void Backdrop::CopyFrom(const RECT& out, IDXGIResource* resource, unsigned mask) {
    ComPtr<ID3D11Texture2D> src;
    if (!resource || FAILED(resource->QueryInterface(IID_PPV_ARGS(&src)))) return;
    D3D11_TEXTURE2D_DESC sd{};
    src->GetDesc(&sd);
    if (sd.Format != DXGI_FORMAT_B8G8R8A8_UNORM) {
        if (!m_warnedFormat) Log(L"Desktop format %u not supported for glass", static_cast<unsigned>(sd.Format));
        m_warnedFormat = true;
        return;
    }
    for (int i = 0; i < kMaxTargets; ++i) {
        Target& t = m_targets[i];
        if (!(mask & (1u << i)) || !t.tex) continue;
        RECT region{};
        bool active = false;
        {
            std::lock_guard g(m_lock);
            active = t.used && t.active;
            region = t.region;
        }
        if (!active) continue;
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
    bool anyOk = false;
    for (int o = 0; o < m_outputCount; ++o) {
        OutputSlot& slot = m_outputs[o];
        const unsigned mask = TargetsOnOutput(slot.rect);
        if (!mask) {
            slot.dup.Reset();
            continue;
        }
        if (!slot.dup && !CreateOutputDuplication(slot)) continue;

        DXGI_OUTDUPL_FRAME_INFO info{};
        ComPtr<IDXGIResource> resource;
        const HRESULT hr = slot.dup->AcquireNextFrame(timeoutMs, &info, &resource);
        if (hr == DXGI_ERROR_WAIT_TIMEOUT) {
            anyOk = true;
            continue;
        }
        if (FAILED(hr)) {
            slot.dup.Reset();
            continue;
        }
        CopyFrom(slot.rect, resource.Get(), mask);
        resource.Reset();
        slot.dup->ReleaseFrame();
        anyOk = true;
    }
    return anyOk;
}

unsigned Backdrop::DirtyMaskForOutput(OutputSlot& slot, const DXGI_OUTDUPL_FRAME_INFO& info, unsigned candidateMask) {
    RECT regions[kMaxTargets]{};
    unsigned used = 0;
    {
        std::lock_guard g(m_lock);
        for (int i = 0; i < kMaxTargets; ++i) {
            if (!(candidateMask & (1u << i)) || !m_targets[i].used || !m_targets[i].active) continue;
            used |= 1u << i;
            regions[i] = m_targets[i].region;
            OffsetRect(&regions[i], -slot.rect.left, -slot.rect.top);
        }
    }
    if (!used || info.TotalMetadataBufferSize == 0) return used;
    if (m_meta.size() < info.TotalMetadataBufferSize) m_meta.resize(info.TotalMetadataBufferSize);

    unsigned mask = 0;
    auto test = [&](const RECT& r) {
        for (int i = 0; i < kMaxTargets; ++i) {
            RECT hit;
            if ((used & (1u << i)) && IntersectRect(&hit, &r, &regions[i])) mask |= 1u << i;
        }
    };
    UINT bytes = 0;
    if (SUCCEEDED(slot.dup->GetFrameMoveRects(static_cast<UINT>(m_meta.size()),
                                              reinterpret_cast<DXGI_OUTDUPL_MOVE_RECT*>(m_meta.data()), &bytes))) {
        const auto* moves = reinterpret_cast<const DXGI_OUTDUPL_MOVE_RECT*>(m_meta.data());
        for (UINT i = 0; i < bytes / sizeof(DXGI_OUTDUPL_MOVE_RECT); ++i) test(moves[i].DestinationRect);
    }
    if (FAILED(slot.dup->GetFrameDirtyRects(static_cast<UINT>(m_meta.size()), reinterpret_cast<RECT*>(m_meta.data()),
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
    for (PendingOutput& p : m_pending) {
        p.resource.Reset();
        p.mask = 0;
    }
}

void Backdrop::ThreadMain() {
    SetThreadDescription(GetCurrentThread(), L"GlassIsland backdrop");
    DWORD lastCheck = 0;
    bool paused = false;
    while (WaitForSingleObject(m_stop, 0) != WAIT_OBJECT_0) {
        const DWORD now = GetTickCount();
        if (now - lastCheck > 2000) {
            lastCheck = now;
            QUERY_USER_NOTIFICATION_STATE st{};
            paused = SUCCEEDED(SHQueryUserNotificationState(&st)) &&
                     (st == QUNS_RUNNING_D3D_FULL_SCREEN || st == QUNS_PRESENTATION_MODE);
            if (paused) {
                for (int o = 0; o < m_outputCount; ++o) m_outputs[o].dup.Reset();
            }
        }
        if (paused || m_suspended) {
            if (m_suspended) {
                for (int o = 0; o < m_outputCount; ++o) m_outputs[o].dup.Reset();
            }
            WaitForSingleObject(m_stop, m_suspended ? 500 : 2000);
            continue;
        }
        if (m_refresh.exchange(false)) {
            for (int o = 0; o < m_outputCount; ++o) m_outputs[o].dup.Reset();
        }

        unsigned outMasks[kMaxOutputs]{};
        int neededCount = 0;
        for (int o = 0; o < m_outputCount; ++o) {
            outMasks[o] = TargetsOnOutput(m_outputs[o].rect);
            if (outMasks[o]) ++neededCount;
            else m_outputs[o].dup.Reset();  // release unused monitor duplication
        }
        if (neededCount == 0) {
            WaitForSingleObject(m_stop, 250);
            continue;
        }

        ComPtr<IDXGIResource> acquired[kMaxOutputs];
        bool holdingFrame[kMaxOutputs]{};
        unsigned dirtyMasks[kMaxOutputs]{};
        bool anyDirty = false;
        bool anyReady = false;
        unsigned maxFails = 0;

        for (int o = 0; o < m_outputCount; ++o) {
            if (!outMasks[o]) continue;
            OutputSlot& slot = m_outputs[o];
            if (!slot.dup && !CreateOutputDuplication(slot)) {
                maxFails = std::max(maxFails, slot.dupFails);
                continue;
            }
            anyReady = true;
            DXGI_OUTDUPL_FRAME_INFO info{};
            const UINT waitMs = (neededCount == 1) ? 500 : 16;
            const HRESULT hr = slot.dup->AcquireNextFrame(waitMs, &info, &acquired[o]);
            if (hr == DXGI_ERROR_WAIT_TIMEOUT) continue;
            if (FAILED(hr)) {
                slot.dup.Reset();
                continue;
            }
            holdingFrame[o] = true;
            const unsigned dirty = info.LastPresentTime.QuadPart != 0 ? DirtyMaskForOutput(slot, info, outMasks[o]) : 0;
            if (dirty) {
                dirtyMasks[o] = dirty;
                anyDirty = true;
            } else {
                acquired[o].Reset();
                slot.dup->ReleaseFrame();
                holdingFrame[o] = false;
            }
        }

        if (!anyReady) {
            const DWORD wait = std::min<DWORD>(15000, 1000u << std::min(maxFails > 0 ? maxFails - 1 : 0u, 4u));
            WaitForSingleObject(m_stop, wait);
            continue;
        }

        if (anyDirty) {
            {
                std::lock_guard g(m_lock);
                for (int o = 0; o < m_outputCount; ++o) {
                    m_pending[o].resource = acquired[o];
                    m_pending[o].mask = dirtyMasks[o];
                }
            }
            ResetEvent(m_copied);
            PostMessageW(m_notify, m_msg, 0, 0);
            HANDLE wait[2] = {m_copied, m_stop};
            WaitForMultipleObjects(2, wait, FALSE, 1000);
            std::lock_guard g(m_lock);
            for (int o = 0; o < m_outputCount; ++o) {
                m_pending[o].resource.Reset();
                m_pending[o].mask = 0;
            }
        }

        for (int o = 0; o < m_outputCount; ++o) {
            if (holdingFrame[o]) {
                acquired[o].Reset();
                if (m_outputs[o].dup) m_outputs[o].dup->ReleaseFrame();
            }
        }

        bool fast = false;
        {
            std::lock_guard g(m_lock);
            for (const Target& t : m_targets) fast = fast || (t.used && t.active && t.fast);
        }
        WaitForSingleObject(m_stop, fast ? 33 : 200);
    }
}

unsigned Backdrop::OnFrameReady() {
    PendingOutput local[kMaxOutputs];
    {
        std::lock_guard g(m_lock);
        for (int o = 0; o < m_outputCount; ++o) {
            local[o] = std::move(m_pending[o]);
            m_pending[o].mask = 0;
        }
    }
    unsigned totalMask = 0;
    for (int o = 0; o < m_outputCount; ++o) {
        if (local[o].resource && local[o].mask) {
            CopyFrom(m_outputs[o].rect, local[o].resource.Get(), local[o].mask);
            totalMask |= local[o].mask;
        }
        local[o].resource.Reset();
    }
    SetEvent(m_copied);
    return totalMask;
}
