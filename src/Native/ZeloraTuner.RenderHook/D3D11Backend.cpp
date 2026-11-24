#include "Backends.h"
#include "HookRuntime.h"

#include <imgui.h>
#include <imgui_impl_dx11.h>

#include <cstring>

namespace zelora::hook {

DXGI_FORMAT ViewFormat(DXGI_FORMAT format) noexcept {
    switch (format) {
        case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
        case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
        case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
        case DXGI_FORMAT_R16G16B16A16_TYPELESS: return DXGI_FORMAT_R16G16B16A16_FLOAT;
        case DXGI_FORMAT_R8G8B8A8_UNORM:
        case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        case DXGI_FORMAT_B8G8R8A8_UNORM:
        case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        case DXGI_FORMAT_R10G10B10A2_UNORM:
        case DXGI_FORMAT_R16G16B16A16_FLOAT: return format;
        default: return DXGI_FORMAT_UNKNOWN;
    }
}

bool ToBgra(DXGI_FORMAT format, const std::uint8_t* src, std::uint32_t pitch, std::uint32_t width, std::uint32_t height,
            std::vector<std::uint32_t>& out) {
    const bool rgba = format == DXGI_FORMAT_R8G8B8A8_UNORM || format == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || format == DXGI_FORMAT_R8G8B8A8_TYPELESS;
    const bool bgra = format == DXGI_FORMAT_B8G8R8A8_UNORM || format == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || format == DXGI_FORMAT_B8G8R8A8_TYPELESS ||
                      format == DXGI_FORMAT_B8G8R8X8_UNORM;
    if (!rgba && !bgra) {
        return false;
    }
    out.resize(static_cast<std::size_t>(width) * height);
    for (std::uint32_t y = 0; y < height; ++y) {
        const auto* row = reinterpret_cast<const std::uint32_t*>(src + static_cast<std::size_t>(y) * pitch);
        std::uint32_t* dst = out.data() + static_cast<std::size_t>(y) * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t p = row[x];
            dst[x] = 0xFF000000u | (rgba ? ((p & 0x0000FF) << 16) | (p & 0x00FF00) | ((p & 0xFF0000) >> 16) : (p & 0x00FFFFFF));
        }
    }
    return true;
}

bool D3D11Backend::Attach(ID3D11Device* device) {
    Detach();
    device_ = device;
    device_->GetImmediateContext(&context_);
    if (!ImGui_ImplDX11_Init(device_.Get(), context_.Get())) {
        context_.Reset();
        device_.Reset();
        return false;
    }
    HookRuntime::Get().InvalidateDrawData();
    return true;
}

void D3D11Backend::Detach() noexcept {
    if (device_ != nullptr) {
        ImGui_ImplDX11_Shutdown();
    }
    context_.Reset();
    device_.Reset();
}

void D3D11Backend::Draw(IDXGISwapChain* swapChain) {
    HookRuntime& rt = HookRuntime::Get();
    DXGI_SWAP_CHAIN_DESC desc{};
    if (FAILED(swapChain->GetDesc(&desc))) {
        return;
    }
    ComPtr<ID3D11Texture2D> buffer;
    if (FAILED(swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer)))) {
        return;
    }
    D3D11_TEXTURE2D_DESC texture{};
    buffer->GetDesc(&texture);
    const DXGI_FORMAT viewFormat = ViewFormat(texture.Format);
    if (viewFormat == DXGI_FORMAT_UNKNOWN) {
        rt.SetState(ipc::HookState::Failed, 0, L"unsupported back-buffer format");
        return;
    }
    rt.SetApi(ipc::HookApi::D3D11, texture.Width, texture.Height, static_cast<std::uint32_t>(texture.Format));
    ImDrawData* drawData = rt.PrepareOverlay(texture.Width, texture.Height, desc.OutputWindow, ImGui_ImplDX11_NewFrame);
    if (drawData == nullptr) {
        return;
    }
    LARGE_INTEGER start{};
    QueryPerformanceCounter(&start);

    D3D11_RENDER_TARGET_VIEW_DESC viewDesc{};
    viewDesc.Format = viewFormat;
    viewDesc.ViewDimension = texture.SampleDesc.Count > 1 ? D3D11_RTV_DIMENSION_TEXTURE2DMS : D3D11_RTV_DIMENSION_TEXTURE2D;
    ComPtr<ID3D11RenderTargetView> rtv;
    if (FAILED(device_->CreateRenderTargetView(buffer.Get(), &viewDesc, &rtv))) {
        return;
    }
    // ImGui's DX11 backend restores pipeline state itself, except the output-merger targets.
    ID3D11RenderTargetView* savedRtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* savedDsv = nullptr;
    context_->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRtv, &savedDsv);
    ID3D11RenderTargetView* target = rtv.Get();
    context_->OMSetRenderTargets(1, &target, nullptr);
    ImGui_ImplDX11_RenderDrawData(drawData);
    context_->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, savedRtv, savedDsv);
    for (ID3D11RenderTargetView* v : savedRtv) {
        if (v != nullptr) v->Release();
    }
    if (savedDsv != nullptr) savedDsv->Release();

    rt.OnOverlayDrawn(start.QuadPart);
    if (rt.CaptureDue() && texture.SampleDesc.Count == 1) {
        Capture(buffer.Get(), texture);
    }
}

void D3D11Backend::Capture(ID3D11Texture2D* buffer, const D3D11_TEXTURE2D_DESC& desc) {
    D3D11_TEXTURE2D_DESC staging = desc;
    staging.Usage = D3D11_USAGE_STAGING;
    staging.BindFlags = 0;
    staging.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    staging.MiscFlags = 0;
    staging.MipLevels = 1;
    staging.ArraySize = 1;
    ComPtr<ID3D11Texture2D> copy;
    if (FAILED(device_->CreateTexture2D(&staging, nullptr, &copy))) {
        return;
    }
    context_->CopyResource(copy.Get(), buffer);
    D3D11_MAPPED_SUBRESOURCE mapped{};
    if (FAILED(context_->Map(copy.Get(), 0, D3D11_MAP_READ, 0, &mapped))) {
        return;
    }
    PendingCapture capture;
    capture.width = desc.Width;
    capture.height = desc.Height;
    const bool ok = ToBgra(desc.Format, static_cast<const std::uint8_t*>(mapped.pData), mapped.RowPitch, desc.Width, desc.Height, capture.bgra);
    context_->Unmap(copy.Get(), 0);
    if (ok) {
        HookRuntime::Get().SubmitCapture(std::move(capture));
    } else {
        HookRuntime::Get().Log(L"capture skipped: back-buffer format %u", static_cast<unsigned>(desc.Format));
    }
}

}  // namespace zelora::hook
