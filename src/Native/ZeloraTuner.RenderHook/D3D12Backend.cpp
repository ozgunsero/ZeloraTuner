#include "Backends.h"
#include "HookRuntime.h"

#include <imgui.h>
#include <imgui_impl_dx12.h>

namespace zelora::hook {

namespace {

void SrvAlloc(ImGui_ImplDX12_InitInfo* info, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
    // ImGui 1.91 needs exactly one SRV (the font atlas): the heap has one slot.
    *cpu = info->SrvDescriptorHeap->GetCPUDescriptorHandleForHeapStart();
    *gpu = info->SrvDescriptorHeap->GetGPUDescriptorHandleForHeapStart();
}

void SrvFree(ImGui_ImplDX12_InitInfo*, D3D12_CPU_DESCRIPTOR_HANDLE, D3D12_GPU_DESCRIPTOR_HANDLE) {}

D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* resource, D3D12_RESOURCE_STATES before, D3D12_RESOURCE_STATES after) noexcept {
    D3D12_RESOURCE_BARRIER b{};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = resource;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = before;
    b.Transition.StateAfter = after;
    return b;
}

}  // namespace

bool D3D12Backend::Attach(IDXGISwapChain3* swapChain, ID3D12CommandQueue* queue) {
    Detach();
    HookRuntime& rt = HookRuntime::Get();
    if (queue->GetDesc().Type != D3D12_COMMAND_LIST_TYPE_DIRECT) {
        rt.SetState(ipc::HookState::Failed, 0, L"swap chain queue is not a direct queue");
        return false;
    }
    DXGI_SWAP_CHAIN_DESC1 desc{};
    if (FAILED(swapChain->GetDesc1(&desc)) || FAILED(queue->GetDevice(IID_PPV_ARGS(&device_)))) {
        device_.Reset();
        return false;
    }
    queue_ = queue;
    bufferCount_ = desc.BufferCount;
    rtvFormat_ = ViewFormat(desc.Format);
    if (rtvFormat_ == DXGI_FORMAT_UNKNOWN || bufferCount_ == 0) {
        rt.SetState(ipc::HookState::Failed, 0, L"unsupported DX12 back-buffer format");
        Detach();
        return false;
    }
    D3D12_DESCRIPTOR_HEAP_DESC rtvDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, bufferCount_, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    D3D12_DESCRIPTOR_HEAP_DESC srvDesc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 1, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
    HRESULT hr = device_->CreateDescriptorHeap(&rtvDesc, IID_PPV_ARGS(&rtvHeap_));
    if (SUCCEEDED(hr)) hr = device_->CreateDescriptorHeap(&srvDesc, IID_PPV_ARGS(&srvHeap_));
    rtvSize_ = device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    frames_.resize(bufferCount_);
    for (Frame& f : frames_) {
        if (SUCCEEDED(hr)) hr = device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&f.allocator));
    }
    if (SUCCEEDED(hr)) hr = device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, frames_[0].allocator.Get(), nullptr, IID_PPV_ARGS(&list_));
    if (SUCCEEDED(hr)) hr = list_->Close();
    if (SUCCEEDED(hr)) hr = device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence_));
    fenceEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (FAILED(hr) || fenceEvent_ == nullptr) {
        rt.SetState(ipc::HookState::Failed, hr, L"DX12 overlay resources could not be created");
        Detach();
        return false;
    }
    ImGui_ImplDX12_InitInfo info;
    info.Device = device_.Get();
    info.CommandQueue = queue_.Get();
    info.NumFramesInFlight = static_cast<int>(bufferCount_);
    info.RTVFormat = rtvFormat_;
    info.DSVFormat = DXGI_FORMAT_UNKNOWN;
    info.UserData = this;
    info.SrvDescriptorHeap = srvHeap_.Get();
    info.SrvDescriptorAllocFn = SrvAlloc;
    info.SrvDescriptorFreeFn = SrvFree;
    if (!ImGui_ImplDX12_Init(&info)) {
        rt.SetState(ipc::HookState::Failed, 0, L"ImGui DX12 backend init failed");
        frames_.clear();
        list_.Reset();
        device_.Reset();
        Detach();
        return false;
    }
    rt.InvalidateDrawData();
    return true;
}

void D3D12Backend::WaitIdle() noexcept {
    if (queue_ == nullptr || fence_ == nullptr) {
        return;
    }
    const std::uint64_t value = ++fenceValue_;
    if (SUCCEEDED(queue_->Signal(fence_.Get(), value)) && fence_->GetCompletedValue() < value &&
        SUCCEEDED(fence_->SetEventOnCompletion(value, fenceEvent_))) {
        WaitForSingleObject(fenceEvent_, 2000);
    }
}

void D3D12Backend::Detach() noexcept {
    if (device_ != nullptr && list_ != nullptr) {
        WaitIdle();
        ImGui_ImplDX12_Shutdown();
    }
    frames_.clear();
    list_.Reset();
    fence_.Reset();
    srvHeap_.Reset();
    rtvHeap_.Reset();
    queue_.Reset();
    device_.Reset();
    if (fenceEvent_ != nullptr) {
        CloseHandle(fenceEvent_);
        fenceEvent_ = nullptr;
    }
    fenceValue_ = 0;
    bufferCount_ = 0;
}

void D3D12Backend::Draw(IDXGISwapChain3* swapChain) {
    HookRuntime& rt = HookRuntime::Get();
    DXGI_SWAP_CHAIN_DESC1 desc{};
    if (FAILED(swapChain->GetDesc1(&desc))) {
        return;
    }
    if (desc.BufferCount != bufferCount_ || ViewFormat(desc.Format) != rtvFormat_) {
        ComPtr<ID3D12CommandQueue> queue = queue_;
        if (!Attach(swapChain, queue.Get())) {  // resized with a new buffer count / format
            return;
        }
    }
    HWND window = nullptr;
    swapChain->GetHwnd(&window);
    rt.SetApi(ipc::HookApi::D3D12, desc.Width, desc.Height, static_cast<std::uint32_t>(desc.Format));
    ImDrawData* drawData = rt.PrepareOverlay(desc.Width, desc.Height, window, ImGui_ImplDX12_NewFrame);
    if (drawData == nullptr) {
        return;
    }
    LARGE_INTEGER start{};
    QueryPerformanceCounter(&start);

    const UINT index = swapChain->GetCurrentBackBufferIndex();
    if (index >= frames_.size()) {
        return;
    }
    Frame& frame = frames_[index];
    if (fence_->GetCompletedValue() < frame.fenceValue && SUCCEEDED(fence_->SetEventOnCompletion(frame.fenceValue, fenceEvent_))) {
        WaitForSingleObject(fenceEvent_, 1000);
    }
    ComPtr<ID3D12Resource> buffer;
    if (FAILED(swapChain->GetBuffer(index, IID_PPV_ARGS(&buffer)))) {
        return;
    }
    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap_->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += static_cast<SIZE_T>(index) * rtvSize_;
    D3D12_RENDER_TARGET_VIEW_DESC viewDesc{};
    viewDesc.Format = rtvFormat_;
    viewDesc.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device_->CreateRenderTargetView(buffer.Get(), &viewDesc, rtv);

    const bool capture = rt.CaptureDue();
    D3D12_RESOURCE_DESC resourceDesc = buffer->GetDesc();
    D3D12_PLACED_SUBRESOURCE_FOOTPRINT footprint{};
    UINT64 readbackSize = 0;
    ComPtr<ID3D12Resource> readback;
    if (capture) {
        device_->GetCopyableFootprints(&resourceDesc, 0, 1, 0, &footprint, nullptr, nullptr, &readbackSize);
        D3D12_HEAP_PROPERTIES heap{D3D12_HEAP_TYPE_READBACK, D3D12_CPU_PAGE_PROPERTY_UNKNOWN, D3D12_MEMORY_POOL_UNKNOWN, 0, 0};
        D3D12_RESOURCE_DESC bufferDesc{};
        bufferDesc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
        bufferDesc.Width = readbackSize;
        bufferDesc.Height = 1;
        bufferDesc.DepthOrArraySize = 1;
        bufferDesc.MipLevels = 1;
        bufferDesc.SampleDesc.Count = 1;
        bufferDesc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
        if (FAILED(device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &bufferDesc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr,
                                                    IID_PPV_ARGS(&readback)))) {
            readback.Reset();
        }
    }

    frame.allocator->Reset();
    list_->Reset(frame.allocator.Get(), nullptr);
    D3D12_RESOURCE_BARRIER toTarget = Transition(buffer.Get(), D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    list_->ResourceBarrier(1, &toTarget);
    list_->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    ID3D12DescriptorHeap* heaps[] = {srvHeap_.Get()};
    list_->SetDescriptorHeaps(1, heaps);
    ImGui_ImplDX12_RenderDrawData(drawData, list_.Get());
    if (readback != nullptr) {
        D3D12_RESOURCE_BARRIER toCopy = Transition(buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_COPY_SOURCE);
        list_->ResourceBarrier(1, &toCopy);
        D3D12_TEXTURE_COPY_LOCATION dst{};
        dst.pResource = readback.Get();
        dst.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        dst.PlacedFootprint = footprint;
        D3D12_TEXTURE_COPY_LOCATION src{};
        src.pResource = buffer.Get();
        src.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        src.SubresourceIndex = 0;
        list_->CopyTextureRegion(&dst, 0, 0, 0, &src, nullptr);
        D3D12_RESOURCE_BARRIER toPresent = Transition(buffer.Get(), D3D12_RESOURCE_STATE_COPY_SOURCE, D3D12_RESOURCE_STATE_PRESENT);
        list_->ResourceBarrier(1, &toPresent);
    } else {
        D3D12_RESOURCE_BARRIER toPresent = Transition(buffer.Get(), D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
        list_->ResourceBarrier(1, &toPresent);
    }
    if (FAILED(list_->Close())) {
        return;
    }
    ID3D12CommandList* lists[] = {list_.Get()};
    queue_->ExecuteCommandLists(1, lists);
    frame.fenceValue = ++fenceValue_;
    queue_->Signal(fence_.Get(), frame.fenceValue);
    rt.OnOverlayDrawn(start.QuadPart);

    if (readback != nullptr) {
        WaitIdle();
        void* data = nullptr;
        D3D12_RANGE range{0, static_cast<SIZE_T>(readbackSize)};
        if (SUCCEEDED(readback->Map(0, &range, &data))) {
            PendingCapture pending;
            pending.width = static_cast<std::uint32_t>(resourceDesc.Width);
            pending.height = resourceDesc.Height;
            const bool ok = ToBgra(resourceDesc.Format, static_cast<const std::uint8_t*>(data) + footprint.Offset, footprint.Footprint.RowPitch,
                                   pending.width, pending.height, pending.bgra);
            D3D12_RANGE none{0, 0};
            readback->Unmap(0, &none);
            if (ok) {
                rt.SubmitCapture(std::move(pending));
            }
        }
    }
}

}  // namespace zelora::hook
