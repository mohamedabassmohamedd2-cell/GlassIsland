#pragma once
#include <windows.h>
#include <wrl/client.h>
#include <d3d11.h>
#include <dxgi1_3.h>
#include <d2d1_1.h>
#include <dwrite.h>

// One GPU device shared by every window (island, dock) and the desktop capture.
// Created on the adapter that drives the main monitor: Desktop Duplication only
// works there, and hybrid laptops avoid cross-GPU copies.
class Gpu {
public:
    bool Create(HWND windowOnTargetMonitor);
    void Recover();  // after device loss (driver update, GPU reset)
    bool Ready() const { return m_d3d != nullptr; }

    ID3D11Device* Device() const { return m_d3d.Get(); }
    ID3D11DeviceContext* Context() const { return m_ctx.Get(); }
    IDXGIDevice* Dxgi() const { return m_dxgi.Get(); }
    ID2D1Factory1* D2DFactory() const { return m_d2dFactory.Get(); }
    ID2D1Device* D2DDevice() const { return m_d2dDevice.Get(); }
    IDWriteFactory* DWrite() const { return m_dwrite.Get(); }
    UINT Generation() const { return m_generation; }  // bumped on every (re)creation

private:
    bool CreateDevice();

    template <typename T> using ComPtr = Microsoft::WRL::ComPtr<T>;
    HWND m_hwnd = nullptr;
    UINT m_generation = 0;
    ComPtr<ID3D11Device> m_d3d;
    ComPtr<ID3D11DeviceContext> m_ctx;
    ComPtr<IDXGIDevice> m_dxgi;
    ComPtr<ID2D1Factory1> m_d2dFactory;
    ComPtr<ID2D1Device> m_d2dDevice;
    ComPtr<IDWriteFactory> m_dwrite;
};
