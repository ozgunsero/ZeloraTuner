// DXGI swap-chain hook: patches the shared IDXGISwapChain vtable (Present, Present1,
// ResizeBuffers, ResizeBuffers1) obtained from throw-away swap chains. For D3D12 the
// ID3D12CommandQueue::ExecuteCommandLists entry is patched too: a D3D12 swap chain does not
// expose the queue it presents on, so the overlay uses the game's last-used direct queue. No code bytes of the
// game or of system DLLs are modified; removing the hook restores the original pointers.
#include "Backends.h"
#include "HookRuntime.h"

#include <imgui.h>

#include <atomic>
#include <mutex>

namespace zelora::hook {

namespace {

constexpr int kSlotPresent = 8;
constexpr int kSlotResizeBuffers = 13;
constexpr int kSlotPresent1 = 22;
constexpr int kSlotResizeBuffers1 = 39;
constexpr int kSlots[] = {kSlotPresent, kSlotResizeBuffers, kSlotPresent1, kSlotResizeBuffers1};

using PresentFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT);
using Present1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain1*, UINT, UINT, const DXGI_PRESENT_PARAMETERS*);
using ResizeBuffersFn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain*, UINT, UINT, UINT, DXGI_FORMAT, UINT);
using ResizeBuffers1Fn = HRESULT(STDMETHODCALLTYPE*)(IDXGISwapChain3*, UINT, UINT, UINT, DXGI_FORMAT, const UINT*, IUnknown* const*);

struct PatchedVtable {
    void** vtable = nullptr;
    void* original[4] = {};
    void* hook[4] = {};
    int slots = 0;  // 2 (IDXGISwapChain) or 4 (IDXGISwapChain3)
};

PatchedVtable g_vtables[2];
int g_vtableCount = 0;

constexpr int kSlotExecuteCommandLists = 10;
using ExecuteCommandListsFn = void(STDMETHODCALLTYPE*)(ID3D12CommandQueue*, UINT, ID3D12CommandList* const*);
void** g_queueVtable = nullptr;
void* g_queueOriginal = nullptr;
void* g_queueHook = nullptr;
std::mutex g_queueLock;
ComPtr<ID3D12CommandQueue> g_directQueue;  // the game's most recently used direct queue
ComPtr<ID3D12CommandQueue> DirectQueueFor(ID3D12Device* device);
std::atomic<int> g_inFlight{0};
std::recursive_mutex g_renderLock;

// Render state (guarded by g_renderLock).
D3D11Backend g_d3d11;
D3D12Backend g_d3d12;
IDXGISwapChain* g_primary = nullptr;  // not AddRef'd: compared only
std::int64_t g_primaryLastQpc = 0;
std::int64_t g_qpcFrequency = 1;

struct InFlight {
    InFlight() noexcept { g_inFlight.fetch_add(1, std::memory_order_acq_rel); }
    ~InFlight() { g_inFlight.fetch_sub(1, std::memory_order_acq_rel); }
};

void* Original(void* object, int slotIndex) noexcept {
    void** vtable = *static_cast<void***>(object);
    for (int i = 0; i < g_vtableCount; ++i) {
        if (g_vtables[i].vtable == vtable && g_vtables[i].original[slotIndex] != nullptr) {
            return g_vtables[i].original[slotIndex];
        }
    }
    return g_vtables[0].original[slotIndex];  // same implementation class
}

std::int64_t Qpc() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

// Draws the overlay into `swapChain` if it is the game's primary swap chain.
void OnPresent(IDXGISwapChain* swapChain, UINT flags) {
    HookRuntime& rt = HookRuntime::Get();
    if ((flags & DXGI_PRESENT_TEST) != 0 || rt.IsStopping() || !rt.IsStarted()) {
        return;
    }
    std::scoped_lock lock(g_renderLock);
    const std::int64_t now = Qpc();
    // Some games present several swap chains (launcher, menus, video); keep drawing on one
    // until it has been idle for a second.
    if (swapChain != g_primary) {
        if (g_primary != nullptr && now - g_primaryLastQpc < g_qpcFrequency) {
            return;
        }
        g_primary = swapChain;
        g_d3d11.Detach();
        g_d3d12.Detach();
    }
    g_primaryLastQpc = now;
    rt.OnPresent();
    if (!rt.Overlay().HasContext() && !rt.Overlay().CreateContext()) {
        rt.SetState(ipc::HookState::Failed, 0, L"ImGui context creation failed");
        return;
    }
    ImGui::SetCurrentContext(rt.Overlay().Context());

    ComPtr<ID3D12Device> device12;
    if (SUCCEEDED(swapChain->GetDevice(IID_PPV_ARGS(&device12)))) {
        ComPtr<ID3D12CommandQueue> queue = DirectQueueFor(device12.Get());
        if (queue == nullptr) {
            return;  // no direct queue seen yet (first frames): try again next present
        }
        ComPtr<IDXGISwapChain3> sc3;
        if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&sc3)))) {
            return;
        }
        if (!g_d3d12.IsFor(queue.Get())) {
            g_d3d11.Detach();
            if (!g_d3d12.Attach(sc3.Get(), queue.Get())) {
                return;
            }
            rt.Log(L"DX12 overlay attached");
        }
        g_d3d12.Draw(sc3.Get());
        return;
    }
    ComPtr<ID3D11Device> device;
    if (SUCCEEDED(swapChain->GetDevice(IID_PPV_ARGS(&device)))) {
        if (!g_d3d11.IsFor(device.Get())) {
            g_d3d12.Detach();
            if (!g_d3d11.Attach(device.Get())) {
                rt.SetState(ipc::HookState::Failed, 0, L"ImGui DX11 backend init failed");
                return;
            }
            rt.Log(L"DX11 overlay attached");
        }
        g_d3d11.Draw(swapChain);
        return;
    }
    rt.SetState(ipc::HookState::Failed, 0, L"swap chain device is neither D3D11 nor D3D12 (D3D10 / D2D-only apps are not supported)");
}

ComPtr<ID3D12CommandQueue> DirectQueueFor(ID3D12Device* device) {
    std::scoped_lock lock(g_queueLock);
    if (g_directQueue == nullptr) {
        return nullptr;
    }
    ComPtr<ID3D12Device> owner;
    if (FAILED(g_directQueue->GetDevice(IID_PPV_ARGS(&owner))) || owner.Get() != device) {
        return nullptr;
    }
    return g_directQueue;
}

void BeforeResize(IDXGISwapChain* swapChain) {
    std::scoped_lock lock(g_renderLock);
    if (swapChain == g_primary) {
        g_d3d12.WaitIdle();  // our command lists must be done with the old buffers
    }
}

HRESULT STDMETHODCALLTYPE HookPresent(IDXGISwapChain* self, UINT syncInterval, UINT flags) {
    InFlight guard;
    OnPresent(self, flags);
    const std::int64_t start = Qpc();
    const HRESULT hr = reinterpret_cast<PresentFn>(Original(self, 0))(self, syncInterval, flags);
    if (self == g_primary) {
        HookRuntime::Get().OnPresentCallDuration(static_cast<float>(static_cast<double>(Qpc() - start) * 1000.0 / static_cast<double>(g_qpcFrequency)));
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookResizeBuffers(IDXGISwapChain* self, UINT count, UINT width, UINT height, DXGI_FORMAT format, UINT flags) {
    InFlight guard;
    BeforeResize(self);
    return reinterpret_cast<ResizeBuffersFn>(Original(self, 1))(self, count, width, height, format, flags);
}

HRESULT STDMETHODCALLTYPE HookPresent1(IDXGISwapChain1* self, UINT syncInterval, UINT flags, const DXGI_PRESENT_PARAMETERS* params) {
    InFlight guard;
    OnPresent(self, flags);
    const std::int64_t start = Qpc();
    const HRESULT hr = reinterpret_cast<Present1Fn>(Original(self, 2))(self, syncInterval, flags, params);
    if (self == g_primary) {
        HookRuntime::Get().OnPresentCallDuration(static_cast<float>(static_cast<double>(Qpc() - start) * 1000.0 / static_cast<double>(g_qpcFrequency)));
    }
    return hr;
}

HRESULT STDMETHODCALLTYPE HookResizeBuffers1(IDXGISwapChain3* self, UINT count, UINT width, UINT height, DXGI_FORMAT format, const UINT* masks,
                                             IUnknown* const* queues) {
    InFlight guard;
    BeforeResize(self);
    return reinterpret_cast<ResizeBuffers1Fn>(Original(self, 3))(self, count, width, height, format, masks, queues);
}

void STDMETHODCALLTYPE HookExecuteCommandLists(ID3D12CommandQueue* self, UINT count, ID3D12CommandList* const* lists) {
    InFlight guard;
    if (self->GetDesc().Type == D3D12_COMMAND_LIST_TYPE_DIRECT) {
        std::scoped_lock lock(g_queueLock);
        if (g_directQueue.Get() != self) {
            g_directQueue = self;
        }
    }
    reinterpret_cast<ExecuteCommandListsFn>(g_queueOriginal)(self, count, lists);
}

void* const kHooks[] = {reinterpret_cast<void*>(&HookPresent), reinterpret_cast<void*>(&HookResizeBuffers),
                        reinterpret_cast<void*>(&HookPresent1), reinterpret_cast<void*>(&HookResizeBuffers1)};

bool PatchSlot(void** vtable, int slot, void* replacement, void*& original) noexcept {
    DWORD oldProtect = 0;
    if (!VirtualProtect(&vtable[slot], sizeof(void*), PAGE_READWRITE, &oldProtect)) {
        return false;
    }
    original = InterlockedExchangePointer(&vtable[slot], replacement);
    DWORD ignored = 0;
    VirtualProtect(&vtable[slot], sizeof(void*), oldProtect, &ignored);
    FlushInstructionCache(GetCurrentProcess(), &vtable[slot], sizeof(void*));
    return true;
}

bool AddVtable(IDXGISwapChain* swapChain, std::wstring& error) {
    void** vtable = *reinterpret_cast<void***>(swapChain);
    for (int i = 0; i < g_vtableCount; ++i) {
        if (g_vtables[i].vtable == vtable) {
            return true;
        }
    }
    if (g_vtableCount >= 2) {
        return true;
    }
    ComPtr<IDXGISwapChain3> sc3;
    const int slots = SUCCEEDED(swapChain->QueryInterface(IID_PPV_ARGS(&sc3))) ? 4 : 2;
    PatchedVtable& entry = g_vtables[g_vtableCount];
    entry.vtable = vtable;
    entry.slots = slots;
    for (int i = 0; i < slots; ++i) {
        if (vtable[kSlots[i]] == kHooks[i]) {
            continue;  // already ours (second dummy shares the vtable)
        }
        if (!PatchSlot(vtable, kSlots[i], kHooks[i], entry.original[i])) {
            error = L"VirtualProtect failed on the swap-chain vtable";
            return false;
        }
        entry.hook[i] = kHooks[i];
    }
    ++g_vtableCount;
    return true;
}

LRESULT CALLBACK DummyProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) { return DefWindowProcW(hwnd, msg, wp, lp); }

}  // namespace

bool InstallDxgiHooks(std::wstring& error) {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    g_qpcFrequency = f.QuadPart > 0 ? f.QuadPart : 1;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DummyProc;
    wc.hInstance = HookRuntime::Get().Module();
    wc.lpszClassName = L"ZeloraHookDummy";
    RegisterClassExW(&wc);
    HWND window = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPED, 0, 0, 64, 64, nullptr, nullptr, wc.hInstance, nullptr);
    if (window == nullptr) {
        error = L"dummy window creation failed";
        return false;
    }
    bool ok = false;
    {
        // D3D11 swap chain: the IDXGISwapChain implementation used by DX10/11 titles.
        DXGI_SWAP_CHAIN_DESC desc{};
        desc.BufferCount = 2;
        desc.BufferDesc.Width = 64;
        desc.BufferDesc.Height = 64;
        desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.OutputWindow = window;
        desc.SampleDesc.Count = 1;
        desc.Windowed = TRUE;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        ComPtr<IDXGISwapChain> swapChain;
        ComPtr<ID3D11Device> device;
        HRESULT hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain,
                                                   &device, nullptr, nullptr);
        if (FAILED(hr)) {
            hr = D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device,
                                               nullptr, nullptr);
        }
        if (SUCCEEDED(hr)) {
            ok = AddVtable(swapChain.Get(), error);
        } else {
            error = L"dummy D3D11 swap chain failed";
        }
    }
    // D3D12 swap chain (only if the game already uses D3D12): may use a different class.
    if (ok && GetModuleHandleW(L"d3d12.dll") != nullptr) {
        ComPtr<ID3D12Device> device;
        ComPtr<IDXGIFactory2> factory;
        if (SUCCEEDED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) &&
            SUCCEEDED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
            D3D12_COMMAND_QUEUE_DESC queueDesc{};
            queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
            ComPtr<ID3D12CommandQueue> queue;
            DXGI_SWAP_CHAIN_DESC1 desc{};
            desc.Width = 64;
            desc.Height = 64;
            desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
            desc.SampleDesc.Count = 1;
            desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            desc.BufferCount = 2;
            desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            ComPtr<IDXGISwapChain1> swapChain;
            if (SUCCEEDED(device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue))) &&
                SUCCEEDED(factory->CreateSwapChainForHwnd(queue.Get(), window, &desc, nullptr, nullptr, &swapChain))) {
                ok = AddVtable(swapChain.Get(), error);
                void** vtable = *reinterpret_cast<void***>(queue.Get());
                if (ok && vtable[kSlotExecuteCommandLists] != reinterpret_cast<void*>(&HookExecuteCommandLists)) {
                    if (PatchSlot(vtable, kSlotExecuteCommandLists, reinterpret_cast<void*>(&HookExecuteCommandLists), g_queueOriginal)) {
                        g_queueVtable = vtable;
                        g_queueHook = reinterpret_cast<void*>(&HookExecuteCommandLists);
                    }
                }
            }
        }
    }
    DestroyWindow(window);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return ok && g_vtableCount > 0;
}

bool RemoveDxgiHooks() noexcept {
    bool clean = true;
    if (g_queueVtable != nullptr && g_queueHook != nullptr) {
        if (g_queueVtable[kSlotExecuteCommandLists] == g_queueHook) {
            void* ignored = nullptr;
            PatchSlot(g_queueVtable, kSlotExecuteCommandLists, g_queueOriginal, ignored);
            g_queueHook = nullptr;
        } else {
            clean = false;
        }
    }
    for (int v = 0; v < g_vtableCount; ++v) {
        PatchedVtable& entry = g_vtables[v];
        for (int i = 0; i < entry.slots; ++i) {
            if (entry.hook[i] == nullptr) {
                continue;
            }
            if (entry.vtable[kSlots[i]] != entry.hook[i]) {
                clean = false;  // someone hooked on top of us: restoring would break their chain
                continue;
            }
            void* ignored = nullptr;
            PatchSlot(entry.vtable, kSlots[i], entry.original[i], ignored);
            entry.hook[i] = nullptr;
        }
    }
    return clean;
}

bool WaitForHookCallsToDrain(unsigned timeoutMs) noexcept {
    const ULONGLONG deadline = GetTickCount64() + timeoutMs;
    while (g_inFlight.load(std::memory_order_acquire) != 0) {
        if (GetTickCount64() > deadline) {
            return false;
        }
        Sleep(5);
    }
    Sleep(50);  // let the last caller leave the hook's epilogue
    return true;
}

void ShutdownDxgiBackends() noexcept {
    std::scoped_lock lock(g_renderLock);
    HookRuntime& rt = HookRuntime::Get();
    if (rt.Overlay().HasContext()) {
        ImGui::SetCurrentContext(rt.Overlay().Context());
        g_d3d11.Detach();
        g_d3d12.Detach();
        rt.Overlay().DestroyContext();
    }
    g_primary = nullptr;
    std::scoped_lock queueLock(g_queueLock);
    g_directQueue.Reset();
}

}  // namespace zelora::hook
