// =====================================================================================
//  Zelora Tuner - D3D11 / Direct2D / DirectWrite device stack for the overlay.
//  Device-independent factories live for the whole process; the device-dependent part can
//  be recreated after DXGI_ERROR_DEVICE_REMOVED / D2DERR_RECREATE_TARGET.
// =====================================================================================
#pragma once

#include <d2d1_1.h>
#include <d3d11.h>
#include <dwrite.h>
#include <dxgi1_2.h>
#include <wrl/client.h>

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace zelora::overlay {

using Microsoft::WRL::ComPtr;

class GraphicsDevice {
public:
    // Creates the D2D / DirectWrite factories (once).
    HRESULT CreateFactories();
    // Creates (or recreates) the hardware device; falls back to WARP when no GPU device is
    // available (remote sessions, driver reset in progress).
    HRESULT CreateDevice();
    void ReleaseDevice() noexcept;
    bool HasDevice() const noexcept { return context_ != nullptr; }
    bool IsWarp() const noexcept { return warp_; }

    ID2D1Factory1* D2DFactory() const noexcept { return d2dFactory_.Get(); }
    IDWriteFactory* DWrite() const noexcept { return dwrite_.Get(); }
    ID3D11Device* D3D() const noexcept { return d3d_.Get(); }
    IDXGIDevice1* Dxgi() const noexcept { return dxgiDevice_.Get(); }
    IDXGIFactory2* DxgiFactory() const noexcept { return dxgiFactory_.Get(); }
    ID2D1DeviceContext* Context() const noexcept { return context_.Get(); }

    // Renders into an offscreen bitmap and returns premultiplied BGRA pixels (row-major).
    HRESULT RenderToPixels(std::uint32_t width, std::uint32_t height, float dpi, const std::function<void(ID2D1DeviceContext*)>& draw,
                           std::vector<std::uint32_t>& pixels);

private:
    ComPtr<ID2D1Factory1> d2dFactory_;
    ComPtr<IDWriteFactory> dwrite_;
    ComPtr<ID3D11Device> d3d_;
    ComPtr<IDXGIDevice1> dxgiDevice_;
    ComPtr<IDXGIFactory2> dxgiFactory_;
    ComPtr<ID2D1Device> d2dDevice_;
    ComPtr<ID2D1DeviceContext> context_;
    bool warp_ = false;
};

// Writes premultiplied BGRA pixels as a PNG (straight alpha) through WIC. COM must be
// initialized on the calling thread.
HRESULT WritePng(const std::wstring& path, std::uint32_t width, std::uint32_t height, const std::vector<std::uint32_t>& pixels);

}  // namespace zelora::overlay
