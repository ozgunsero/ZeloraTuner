#include "Zelora/Overlay/GraphicsDevice.h"

#include <cstring>

namespace zelora::overlay {

HRESULT GraphicsDevice::CreateFactories() {
    if (d2dFactory_ != nullptr) {
        return S_OK;
    }
    D2D1_FACTORY_OPTIONS options{};
    options.debugLevel = D2D1_DEBUG_LEVEL_NONE;
    HRESULT hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, __uuidof(ID2D1Factory1), &options,
                                   reinterpret_cast<void**>(d2dFactory_.ReleaseAndGetAddressOf()));
    if (FAILED(hr)) {
        return hr;
    }
    return DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory), reinterpret_cast<IUnknown**>(dwrite_.ReleaseAndGetAddressOf()));
}

void GraphicsDevice::ReleaseDevice() noexcept {
    context_.Reset();
    d2dDevice_.Reset();
    dxgiFactory_.Reset();
    dxgiDevice_.Reset();
    d3d_.Reset();
    warp_ = false;
}

HRESULT GraphicsDevice::CreateDevice() {
    ReleaseDevice();
    HRESULT hr = CreateFactories();
    if (FAILED(hr)) {
        return hr;
    }
    constexpr D3D_FEATURE_LEVEL kLevels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0};
    constexpr UINT kFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, kFlags, kLevels, static_cast<UINT>(std::size(kLevels)), D3D11_SDK_VERSION,
                           d3d_.ReleaseAndGetAddressOf(), nullptr, nullptr);
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, kFlags, kLevels, static_cast<UINT>(std::size(kLevels)), D3D11_SDK_VERSION,
                               d3d_.ReleaseAndGetAddressOf(), nullptr, nullptr);
        warp_ = SUCCEEDED(hr);
    }
    if (FAILED(hr)) {
        return hr;
    }
    if (FAILED(hr = d3d_.As(&dxgiDevice_))) {
        return hr;
    }
    // The overlay never queues frames: one in flight keeps latency and memory minimal.
    dxgiDevice_->SetMaximumFrameLatency(1);
    // A background overlay must never compete with the game for the GPU.
    dxgiDevice_->SetGPUThreadPriority(-1);

    ComPtr<IDXGIAdapter> adapter;
    if (FAILED(hr = dxgiDevice_->GetAdapter(&adapter))) {
        return hr;
    }
    if (FAILED(hr = adapter->GetParent(IID_PPV_ARGS(&dxgiFactory_)))) {
        return hr;
    }
    if (FAILED(hr = d2dFactory_->CreateDevice(dxgiDevice_.Get(), &d2dDevice_))) {
        return hr;
    }
    if (FAILED(hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &context_))) {
        return hr;
    }
    // Premultiplied transparent targets cannot use ClearType.
    context_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
    context_->SetUnitMode(D2D1_UNIT_MODE_DIPS);
    return S_OK;
}

HRESULT GraphicsDevice::RenderToPixels(std::uint32_t width, std::uint32_t height, float dpi, const std::function<void(ID2D1DeviceContext*)>& draw,
                                       std::vector<std::uint32_t>& pixels) {
    if (!HasDevice()) {
        return E_NOT_VALID_STATE;
    }
    const D2D1_PIXEL_FORMAT format = D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED);
    ComPtr<ID2D1Bitmap1> target;
    HRESULT hr = context_->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0,
                                        D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET, format, dpi, dpi), &target);
    if (FAILED(hr)) {
        return hr;
    }
    ComPtr<ID2D1Bitmap1> readback;
    hr = context_->CreateBitmap(D2D1::SizeU(width, height), nullptr, 0,
                                D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW, format, dpi, dpi), &readback);
    if (FAILED(hr)) {
        return hr;
    }
    context_->SetTarget(target.Get());
    context_->SetDpi(dpi, dpi);
    context_->BeginDraw();
    context_->Clear(D2D1::ColorF(0, 0, 0, 0));
    context_->SetTransform(D2D1::Matrix3x2F::Identity());
    draw(context_.Get());
    hr = context_->EndDraw();
    context_->SetTarget(nullptr);
    if (FAILED(hr)) {
        return hr;
    }
    if (FAILED(hr = readback->CopyFromBitmap(nullptr, target.Get(), nullptr))) {
        return hr;
    }
    D2D1_MAPPED_RECT mapped{};
    if (FAILED(hr = readback->Map(D2D1_MAP_OPTIONS_READ, &mapped))) {
        return hr;
    }
    pixels.resize(static_cast<std::size_t>(width) * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        std::memcpy(pixels.data() + static_cast<std::size_t>(y) * width, mapped.bits + static_cast<std::size_t>(y) * mapped.pitch,
                    static_cast<std::size_t>(width) * 4);
    }
    readback->Unmap();
    return S_OK;
}

}  // namespace zelora::overlay
