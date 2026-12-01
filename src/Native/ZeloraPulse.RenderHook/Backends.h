// =====================================================================================
//  Zelora Pulse - render hook graphics backends (draw the ImGui overlay into the game's
//  back buffer right before the game's Present call).
//  No reference to a back buffer is kept between frames, so the game's ResizeBuffers and
//  swap-chain teardown always succeed.
// =====================================================================================
#pragma once

#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#include <cstdint>
#include <string>
#include <vector>

namespace zelora::hook {

using Microsoft::WRL::ComPtr;

// UNORM view format for a back-buffer format (typeless -> UNORM); UNKNOWN if not drawable.
DXGI_FORMAT ViewFormat(DXGI_FORMAT format) noexcept;
// Converts a mapped RGBA8 / BGRA8 row block to opaque BGRA. False for other formats.
bool ToBgra(DXGI_FORMAT format, const std::uint8_t* src, std::uint32_t pitch, std::uint32_t width, std::uint32_t height, std::vector<std::uint32_t>& out);

class D3D11Backend {
public:
    bool Attach(ID3D11Device* device);
    void Detach() noexcept;
    bool IsAttached() const noexcept { return device_ != nullptr; }
    bool IsFor(ID3D11Device* device) const noexcept { return device_.Get() == device; }
    void Draw(IDXGISwapChain* swapChain);

private:
    void Capture(ID3D11Texture2D* buffer, const D3D11_TEXTURE2D_DESC& desc);

    ComPtr<ID3D11Device> device_;
    ComPtr<ID3D11DeviceContext> context_;
};

class D3D12Backend {
public:
    bool Attach(IDXGISwapChain3* swapChain, ID3D12CommandQueue* queue);
    void Detach() noexcept;
    bool IsAttached() const noexcept { return device_ != nullptr; }
    bool IsFor(ID3D12CommandQueue* queue) const noexcept { return queue_.Get() == queue; }
    void Draw(IDXGISwapChain3* swapChain);
    // Waits until the GPU finished every overlay command list (call before ResizeBuffers).
    void WaitIdle() noexcept;

private:
    struct Frame {
        ComPtr<ID3D12CommandAllocator> allocator;
        std::uint64_t fenceValue = 0;
    };

    ComPtr<ID3D12Device> device_;
    ComPtr<ID3D12CommandQueue> queue_;
    ComPtr<ID3D12DescriptorHeap> rtvHeap_;
    ComPtr<ID3D12DescriptorHeap> srvHeap_;
    ComPtr<ID3D12GraphicsCommandList> list_;
    ComPtr<ID3D12Fence> fence_;
    HANDLE fenceEvent_ = nullptr;
    std::uint64_t fenceValue_ = 0;
    std::vector<Frame> frames_;
    UINT rtvSize_ = 0;
    DXGI_FORMAT rtvFormat_ = DXGI_FORMAT_UNKNOWN;
    UINT bufferCount_ = 0;
};

// Installs / removes the swap-chain vtable hooks (Present, Present1, ResizeBuffers, ResizeBuffers1).
bool InstallDxgiHooks(std::wstring& error);
// Restores the original vtable entries. False if another tool patched them after us (then the
// DLL must stay loaded, inert).
bool RemoveDxgiHooks() noexcept;
// Waits until no thread is inside a hooked call (timeout in ms). Returns true when idle.
bool WaitForHookCallsToDrain(unsigned timeoutMs) noexcept;
// Releases the graphics backends and the ImGui context (after the hooks are removed).
void ShutdownDxgiBackends() noexcept;

}  // namespace zelora::hook
