// PNG encoding through WIC (no Direct2D dependency, usable from the render hook).
#include "Zelora/Overlay/GraphicsDevice.h"

#include <wincodec.h>

namespace zelora::overlay {

HRESULT WritePng(const std::wstring& path, std::uint32_t width, std::uint32_t height, const std::vector<std::uint32_t>& pixels) {
    if (pixels.size() < static_cast<std::size_t>(width) * height) {
        return E_INVALIDARG;
    }
    // PNG stores straight alpha.
    std::vector<std::uint32_t> straight(pixels.begin(), pixels.begin() + static_cast<std::ptrdiff_t>(width) * height);
    for (std::uint32_t& px : straight) {
        const std::uint32_t a = px >> 24;
        if (a != 0 && a != 255) {
            auto un = [a](std::uint32_t c) { return static_cast<std::uint32_t>((c * 255 + a / 2) / a) & 0xFF; };
            px = (a << 24) | (un((px >> 16) & 0xFF) << 16) | (un((px >> 8) & 0xFF) << 8) | un(px & 0xFF);
        }
    }
    ComPtr<IWICImagingFactory> wic;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr)) return hr;
    ComPtr<IWICStream> stream;
    if (FAILED(hr = wic->CreateStream(&stream))) return hr;
    if (FAILED(hr = stream->InitializeFromFilename(path.c_str(), GENERIC_WRITE))) return hr;
    ComPtr<IWICBitmapEncoder> encoder;
    if (FAILED(hr = wic->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder))) return hr;
    if (FAILED(hr = encoder->Initialize(stream.Get(), WICBitmapEncoderNoCache))) return hr;
    ComPtr<IWICBitmapFrameEncode> frame;
    if (FAILED(hr = encoder->CreateNewFrame(&frame, nullptr))) return hr;
    if (FAILED(hr = frame->Initialize(nullptr))) return hr;
    if (FAILED(hr = frame->SetSize(width, height))) return hr;
    WICPixelFormatGUID pixelFormat = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(hr = frame->SetPixelFormat(&pixelFormat))) return hr;
    if (pixelFormat != GUID_WICPixelFormat32bppBGRA) return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    if (FAILED(hr = frame->WritePixels(height, width * 4, width * height * 4, reinterpret_cast<BYTE*>(straight.data())))) return hr;
    if (FAILED(hr = frame->Commit())) return hr;
    return encoder->Commit();
}

}  // namespace zelora::overlay
