#include "Gpu.h"
#include "Log.h"
#include <d3d11_4.h>

namespace {
Microsoft::WRL::ComPtr<IDXGIAdapter1> AdapterForWindow(HWND hwnd) {
    Microsoft::WRL::ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return nullptr;
    const HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTOPRIMARY);
    Microsoft::WRL::ComPtr<IDXGIAdapter1> adapter;
    for (UINT i = 0; factory->EnumAdapters1(i, &adapter) != DXGI_ERROR_NOT_FOUND; ++i) {
        Microsoft::WRL::ComPtr<IDXGIOutput> output;
        for (UINT j = 0; adapter->EnumOutputs(j, &output) != DXGI_ERROR_NOT_FOUND; ++j) {
            DXGI_OUTPUT_DESC desc{};
            if (SUCCEEDED(output->GetDesc(&desc)) && desc.Monitor == mon) return adapter;
        }
    }
    return nullptr;
}
}  // namespace

bool Gpu::Create(HWND windowOnTargetMonitor) {
    m_hwnd = windowOnTargetMonitor;
    D2D1_FACTORY_OPTIONS opts{};
    CHECK_HR(D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &opts,
                               reinterpret_cast<void**>(m_d2dFactory.GetAddressOf())));
    CHECK_HR(DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                                 reinterpret_cast<IUnknown**>(m_dwrite.GetAddressOf())));
    return CreateDevice();
}

bool Gpu::CreateDevice() {
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1,
                                        D3D_FEATURE_LEVEL_10_0};
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    auto adapter = AdapterForWindow(m_hwnd);
    HRESULT hr = D3D11CreateDevice(adapter.Get(), adapter ? D3D_DRIVER_TYPE_UNKNOWN : D3D_DRIVER_TYPE_HARDWARE,
                                   nullptr, flags, levels, ARRAYSIZE(levels), D3D11_SDK_VERSION, &m_d3d, nullptr,
                                   &m_ctx);
    if (FAILED(hr))  // no usable GPU (VM, remote desktop): software rasterizer
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, flags, levels, ARRAYSIZE(levels),
                               D3D11_SDK_VERSION, &m_d3d, nullptr, &m_ctx);
    CHECK_HR(hr);

    // The desktop-capture thread touches the device too: serialize context access.
    ComPtr<ID3D11Multithread> mt;
    if (SUCCEEDED(m_ctx.As(&mt))) mt->SetMultithreadProtected(TRUE);

    CHECK_HR(m_d3d.As(&m_dxgi));
    // A little ahead of normal apps in the GPU queue, so a busy game or video doesn't starve the
    // glass (range -7..7; kept small as Microsoft advises).
    m_dxgi->SetGPUThreadPriority(2);
    CHECK_HR(m_d2dFactory->CreateDevice(m_dxgi.Get(), &m_d2dDevice));
    ++m_generation;
    return true;
}

void Gpu::Recover() {
    if (m_ctx) m_ctx->ClearState();
    m_d2dDevice.Reset();
    m_dxgi.Reset();
    m_ctx.Reset();
    m_d3d.Reset();
    if (!CreateDevice()) Log(L"GPU device recovery failed");
}
