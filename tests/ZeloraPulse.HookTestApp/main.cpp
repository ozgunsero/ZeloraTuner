// =====================================================================================
//  ZeloraPulse.HookTestApp - minimal "game" for render-hook tests.
//  Clears a 640x360 window to a solid colour and presents at ~120 FPS with DX11, DX12 or
//  Vulkan, so the in-game overlay can be verified end to end without a real game.
//
//    --api dx11|dx12|vk   graphics API (default dx11)
//    --seconds <n>        run time (default 10)
//    --self-load <dll>    LoadLibrary the render hook and call ZeloraHook_Start (DX only)
//  Vulkan: the overlay layer is enabled by the caller through VK_ADD_LAYER_PATH /
//  VK_INSTANCE_LAYERS. Swap-chain images are created with TRANSFER_SRC usage so the layer's
//  debug capture (ZELORA_HOOK_CAPTURE) can read them back.
//  Exit code 0 = ran to completion, 1 = graphics initialisation failed.
// =====================================================================================
#define VK_USE_PLATFORM_WIN32_KHR
#define VK_NO_PROTOTYPES
#include <windows.h>

#include <shellapi.h>

#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <vulkan/vulkan.h>
#include <wrl/client.h>

#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

using Microsoft::WRL::ComPtr;

namespace {

constexpr UINT kWidth = 640;
constexpr UINT kHeight = 360;
constexpr float kClear[4] = {0.10f, 0.32f, 0.55f, 1.0f};  // steel blue: the overlay must differ from it

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_CLOSE) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

HWND CreateTestWindow(const wchar_t* title) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = WindowProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = L"ZeloraHookTestApp";
    RegisterClassExW(&wc);
    RECT r{0, 0, static_cast<LONG>(kWidth), static_cast<LONG>(kHeight)};
    AdjustWindowRectEx(&r, WS_OVERLAPPEDWINDOW, FALSE, 0);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, title, WS_OVERLAPPEDWINDOW, 40, 40, r.right - r.left, r.bottom - r.top, nullptr, nullptr,
                                wc.hInstance, nullptr);
    ShowWindow(hwnd, SW_SHOWNOACTIVATE);
    return hwnd;
}

bool Pump() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) return false;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// ~120 FPS pacing without vsync.
void Pace(LARGE_INTEGER& next, LONGLONG period) {
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    if (now.QuadPart < next.QuadPart) {
        const auto ms = static_cast<DWORD>((next.QuadPart - now.QuadPart) * 1000 / (period * 120));
        if (ms > 1) Sleep(ms - 1);
        do {
            QueryPerformanceCounter(&now);
        } while (now.QuadPart < next.QuadPart);
    }
    next.QuadPart = std::max(next.QuadPart + period, now.QuadPart);
}

// ------------------------------------------------------------------ DX11 ------------

int RunD3D11(HWND hwnd, double seconds) {
    DXGI_SWAP_CHAIN_DESC desc{};
    desc.BufferCount = 2;
    desc.BufferDesc.Width = kWidth;
    desc.BufferDesc.Height = kHeight;
    desc.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.OutputWindow = hwnd;
    desc.SampleDesc.Count = 1;
    desc.Windowed = TRUE;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain> swapChain;
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    if (FAILED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &desc, &swapChain, &device,
                                             nullptr, &context))) {
        return 1;
    }
    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER start{};
    QueryPerformanceCounter(&start);
    LARGE_INTEGER next = start;
    const LONGLONG period = freq.QuadPart / 120;
    while (Pump()) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (static_cast<double>(now.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart) >= seconds) break;
        ComPtr<ID3D11Texture2D> buffer;
        swapChain->GetBuffer(0, IID_PPV_ARGS(&buffer));
        ComPtr<ID3D11RenderTargetView> rtv;
        device->CreateRenderTargetView(buffer.Get(), nullptr, &rtv);
        context->ClearRenderTargetView(rtv.Get(), kClear);
        swapChain->Present(0, 0);
        Pace(next, period);
    }
    return 0;
}

// ------------------------------------------------------------------ DX12 ------------

int RunD3D12(HWND hwnd, double seconds) {
    ComPtr<ID3D12Device> device;
    ComPtr<IDXGIFactory4> factory;
    if (FAILED(D3D12CreateDevice(nullptr, D3D_FEATURE_LEVEL_11_0, IID_PPV_ARGS(&device))) || FAILED(CreateDXGIFactory2(0, IID_PPV_ARGS(&factory)))) {
        return 1;
    }
    D3D12_COMMAND_QUEUE_DESC queueDesc{};
    queueDesc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    ComPtr<ID3D12CommandQueue> queue;
    device->CreateCommandQueue(&queueDesc, IID_PPV_ARGS(&queue));
    constexpr UINT kBuffers = 3;
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = kWidth;
    desc.Height = kHeight;
    desc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = kBuffers;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    ComPtr<IDXGISwapChain1> sc1;
    ComPtr<IDXGISwapChain3> swapChain;
    if (FAILED(factory->CreateSwapChainForHwnd(queue.Get(), hwnd, &desc, nullptr, nullptr, &sc1)) || FAILED(sc1.As(&swapChain))) {
        return 1;
    }
    D3D12_DESCRIPTOR_HEAP_DESC heapDesc{D3D12_DESCRIPTOR_HEAP_TYPE_RTV, kBuffers, D3D12_DESCRIPTOR_HEAP_FLAG_NONE, 0};
    ComPtr<ID3D12DescriptorHeap> heap;
    device->CreateDescriptorHeap(&heapDesc, IID_PPV_ARGS(&heap));
    const UINT rtvSize = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    ComPtr<ID3D12CommandAllocator> allocators[kBuffers];
    UINT64 fenceValues[kBuffers] = {};
    for (auto& a : allocators) device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&a));
    ComPtr<ID3D12GraphicsCommandList> list;
    device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[0].Get(), nullptr, IID_PPV_ARGS(&list));
    list->Close();
    ComPtr<ID3D12Fence> fence;
    device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence));
    HANDLE event = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    UINT64 fenceValue = 0;

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER start{};
    QueryPerformanceCounter(&start);
    LARGE_INTEGER next = start;
    const LONGLONG period = freq.QuadPart / 120;
    while (Pump()) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (static_cast<double>(now.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart) >= seconds) break;
        const UINT index = swapChain->GetCurrentBackBufferIndex();
        if (fence->GetCompletedValue() < fenceValues[index]) {
            fence->SetEventOnCompletion(fenceValues[index], event);
            WaitForSingleObject(event, INFINITE);
        }
        ComPtr<ID3D12Resource> buffer;
        swapChain->GetBuffer(index, IID_PPV_ARGS(&buffer));
        D3D12_CPU_DESCRIPTOR_HANDLE rtv = heap->GetCPUDescriptorHandleForHeapStart();
        rtv.ptr += static_cast<SIZE_T>(index) * rtvSize;
        device->CreateRenderTargetView(buffer.Get(), nullptr, rtv);
        allocators[index]->Reset();
        list->Reset(allocators[index].Get(), nullptr);
        D3D12_RESOURCE_BARRIER barrier{};
        barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        barrier.Transition.pResource = buffer.Get();
        barrier.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_PRESENT;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_RENDER_TARGET;
        list->ResourceBarrier(1, &barrier);
        list->ClearRenderTargetView(rtv, kClear, 0, nullptr);
        barrier.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        barrier.Transition.StateAfter = D3D12_RESOURCE_STATE_PRESENT;
        list->ResourceBarrier(1, &barrier);
        list->Close();
        ID3D12CommandList* lists[] = {list.Get()};
        queue->ExecuteCommandLists(1, lists);
        swapChain->Present(0, 0);
        fenceValues[index] = ++fenceValue;
        queue->Signal(fence.Get(), fenceValue);
        Pace(next, period);
    }
    queue->Signal(fence.Get(), ++fenceValue);
    fence->SetEventOnCompletion(fenceValue, event);
    WaitForSingleObject(event, 5000);
    CloseHandle(event);
    return 0;
}

// ------------------------------------------------------------------ Vulkan ----------

int RunVulkan(HWND hwnd, double seconds) {
    HMODULE vulkan = LoadLibraryW(L"vulkan-1.dll");
    if (vulkan == nullptr) return 1;
    auto gipa = reinterpret_cast<PFN_vkGetInstanceProcAddr>(GetProcAddress(vulkan, "vkGetInstanceProcAddr"));
#define GI(name) auto name = reinterpret_cast<PFN_##name>(gipa(instance, #name))
#define GD(name) auto name = reinterpret_cast<PFN_##name>(vkGetDeviceProcAddr(device, #name))
    VkInstance instance = VK_NULL_HANDLE;
    GI(vkCreateInstance);
    const char* instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
    VkApplicationInfo app{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app.pApplicationName = "ZeloraHookTestApp";
    app.apiVersion = VK_API_VERSION_1_1;
    VkInstanceCreateInfo ici{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ici.pApplicationInfo = &app;
    ici.enabledExtensionCount = 2;
    ici.ppEnabledExtensionNames = instanceExtensions;
    if (vkCreateInstance(&ici, nullptr, &instance) != VK_SUCCESS) return 1;
    GI(vkEnumeratePhysicalDevices);
    GI(vkGetPhysicalDeviceQueueFamilyProperties);
    GI(vkCreateWin32SurfaceKHR);
    GI(vkGetPhysicalDeviceSurfaceSupportKHR);
    GI(vkGetPhysicalDeviceSurfaceCapabilitiesKHR);
    GI(vkGetPhysicalDeviceSurfaceFormatsKHR);
    GI(vkCreateDevice);
    GI(vkGetDeviceProcAddr);
    GI(vkDestroyInstance);
    GI(vkDestroySurfaceKHR);

    VkWin32SurfaceCreateInfoKHR sci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    sci.hinstance = GetModuleHandleW(nullptr);
    sci.hwnd = hwnd;
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    if (vkCreateWin32SurfaceKHR(instance, &sci, nullptr, &surface) != VK_SUCCESS) return 1;
    std::uint32_t count = 0;
    vkEnumeratePhysicalDevices(instance, &count, nullptr);
    std::vector<VkPhysicalDevice> gpus(count);
    vkEnumeratePhysicalDevices(instance, &count, gpus.data());
    VkPhysicalDevice gpu = VK_NULL_HANDLE;
    std::uint32_t family = UINT32_MAX;
    for (VkPhysicalDevice candidate : gpus) {
        std::uint32_t n = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, nullptr);
        std::vector<VkQueueFamilyProperties> props(n);
        vkGetPhysicalDeviceQueueFamilyProperties(candidate, &n, props.data());
        for (std::uint32_t i = 0; i < n && family == UINT32_MAX; ++i) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(candidate, i, surface, &present);
            if ((props[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && present) {
                gpu = candidate;
                family = i;
            }
        }
        if (gpu != VK_NULL_HANDLE) break;
    }
    if (gpu == VK_NULL_HANDLE) return 1;
    const float priority = 1.0f;
    VkDeviceQueueCreateInfo qci{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qci.queueFamilyIndex = family;
    qci.queueCount = 1;
    qci.pQueuePriorities = &priority;
    const char* deviceExtensions[] = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    VkDeviceCreateInfo dci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    dci.queueCreateInfoCount = 1;
    dci.pQueueCreateInfos = &qci;
    dci.enabledExtensionCount = 1;
    dci.ppEnabledExtensionNames = deviceExtensions;
    VkDevice device = VK_NULL_HANDLE;
    if (vkCreateDevice(gpu, &dci, nullptr, &device) != VK_SUCCESS) return 1;
    GD(vkGetDeviceQueue);
    GD(vkCreateSwapchainKHR);
    GD(vkGetSwapchainImagesKHR);
    GD(vkAcquireNextImageKHR);
    GD(vkQueuePresentKHR);
    GD(vkCreateCommandPool);
    GD(vkAllocateCommandBuffers);
    GD(vkBeginCommandBuffer);
    GD(vkEndCommandBuffer);
    GD(vkCmdPipelineBarrier);
    GD(vkCmdClearColorImage);
    GD(vkQueueSubmit);
    GD(vkCreateSemaphore);
    GD(vkCreateFence);
    GD(vkWaitForFences);
    GD(vkResetFences);
    GD(vkResetCommandBuffer);
    GD(vkDeviceWaitIdle);
    GD(vkDestroySwapchainKHR);
    GD(vkDestroyDevice);
    GD(vkDestroyCommandPool);
    GD(vkDestroySemaphore);
    GD(vkDestroyFence);
    VkQueue queue = VK_NULL_HANDLE;
    vkGetDeviceQueue(device, family, 0, &queue);

    VkSurfaceCapabilitiesKHR caps{};
    vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu, surface, &caps);
    std::uint32_t formatCount = 0;
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &formatCount, nullptr);
    std::vector<VkSurfaceFormatKHR> formats(formatCount);
    vkGetPhysicalDeviceSurfaceFormatsKHR(gpu, surface, &formatCount, formats.data());
    VkSurfaceFormatKHR format = formats[0];
    for (const VkSurfaceFormatKHR& f : formats) {
        if (f.format == VK_FORMAT_B8G8R8A8_UNORM) format = f;
    }
    VkSwapchainCreateInfoKHR sw{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    sw.surface = surface;
    sw.minImageCount = std::max(2u, caps.minImageCount);
    sw.imageFormat = format.format;
    sw.imageColorSpace = format.colorSpace;
    sw.imageExtent = caps.currentExtent.width != UINT32_MAX ? caps.currentExtent : VkExtent2D{kWidth, kHeight};
    sw.imageArrayLayers = 1;
    sw.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    sw.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    sw.preTransform = caps.currentTransform;
    sw.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    sw.presentMode = VK_PRESENT_MODE_IMMEDIATE_KHR;
    sw.clipped = VK_TRUE;
    VkSwapchainKHR swapchain = VK_NULL_HANDLE;
    if (vkCreateSwapchainKHR(device, &sw, nullptr, &swapchain) != VK_SUCCESS) {
        sw.presentMode = VK_PRESENT_MODE_FIFO_KHR;
        if (vkCreateSwapchainKHR(device, &sw, nullptr, &swapchain) != VK_SUCCESS) return 1;
    }
    std::uint32_t imageCount = 0;
    vkGetSwapchainImagesKHR(device, swapchain, &imageCount, nullptr);
    std::vector<VkImage> images(imageCount);
    vkGetSwapchainImagesKHR(device, swapchain, &imageCount, images.data());

    VkCommandPoolCreateInfo pci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
    pci.queueFamilyIndex = family;
    VkCommandPool pool = VK_NULL_HANDLE;
    vkCreateCommandPool(device, &pci, nullptr, &pool);
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkCommandBufferAllocateInfo cai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    cai.commandPool = pool;
    cai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    cai.commandBufferCount = 1;
    vkAllocateCommandBuffers(device, &cai, &cmd);
    VkSemaphoreCreateInfo semInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    VkSemaphore acquired = VK_NULL_HANDLE;
    VkSemaphore rendered = VK_NULL_HANDLE;
    vkCreateSemaphore(device, &semInfo, nullptr, &acquired);
    vkCreateSemaphore(device, &semInfo, nullptr, &rendered);
    VkFenceCreateInfo fci{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    fci.flags = VK_FENCE_CREATE_SIGNALED_BIT;
    VkFence fence = VK_NULL_HANDLE;
    vkCreateFence(device, &fci, nullptr, &fence);

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);
    LARGE_INTEGER start{};
    QueryPerformanceCounter(&start);
    LARGE_INTEGER next = start;
    const LONGLONG period = freq.QuadPart / 120;
    const VkClearColorValue clear{{kClear[2], kClear[1], kClear[0], 1.0f}};  // BGRA image: same on-screen colour as DX
    const VkClearColorValue clearRgba{{kClear[0], kClear[1], kClear[2], 1.0f}};
    const bool bgra = format.format == VK_FORMAT_B8G8R8A8_UNORM || format.format == VK_FORMAT_B8G8R8A8_SRGB;
    (void)clear;
    while (Pump()) {
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        if (static_cast<double>(now.QuadPart - start.QuadPart) / static_cast<double>(freq.QuadPart) >= seconds) break;
        vkWaitForFences(device, 1, &fence, VK_TRUE, UINT64_MAX);
        vkResetFences(device, 1, &fence);
        std::uint32_t index = 0;
        if (vkAcquireNextImageKHR(device, swapchain, UINT64_MAX, acquired, VK_NULL_HANDLE, &index) < 0) break;
        vkResetCommandBuffer(cmd, 0);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        vkBeginCommandBuffer(cmd, &begin);
        VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        barrier.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        barrier.image = images[index];
        barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        // vkCmdClearColorImage takes the colour in the image's channel order semantics (RGBA).
        (void)bgra;
        vkCmdClearColorImage(cmd, images[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &clearRgba, 1, &barrier.subresourceRange);
        barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        barrier.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        barrier.dstAccessMask = 0;
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        vkEndCommandBuffer(cmd);
        const VkPipelineStageFlags wait = VK_PIPELINE_STAGE_TRANSFER_BIT;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.waitSemaphoreCount = 1;
        submit.pWaitSemaphores = &acquired;
        submit.pWaitDstStageMask = &wait;
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &cmd;
        submit.signalSemaphoreCount = 1;
        submit.pSignalSemaphores = &rendered;
        vkQueueSubmit(queue, 1, &submit, fence);
        VkPresentInfoKHR present{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &rendered;
        present.swapchainCount = 1;
        present.pSwapchains = &swapchain;
        present.pImageIndices = &index;
        if (vkQueuePresentKHR(queue, &present) < 0) break;
        Pace(next, period);
    }
    vkDeviceWaitIdle(device);
    vkDestroyFence(device, fence, nullptr);
    vkDestroySemaphore(device, acquired, nullptr);
    vkDestroySemaphore(device, rendered, nullptr);
    vkDestroyCommandPool(device, pool, nullptr);
    vkDestroySwapchainKHR(device, swapchain, nullptr);
    vkDestroyDevice(device, nullptr);
    vkDestroySurfaceKHR(instance, surface, nullptr);
    vkDestroyInstance(instance, nullptr);
#undef GI
#undef GD
    return 0;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::wstring api = L"dx11";
    std::wstring selfLoad;
    double seconds = 10;
    for (int i = 1; i < argc; ++i) {
        const std::wstring arg = argv[i];
        if (arg == L"--api" && i + 1 < argc) api = argv[++i];
        else if (arg == L"--seconds" && i + 1 < argc) seconds = std::wcstod(argv[++i], nullptr);
        else if (arg == L"--self-load" && i + 1 < argc) selfLoad = argv[++i];
    }
    LocalFree(argv);
    HWND hwnd = CreateTestWindow((L"Zelora hook test (" + api + L")").c_str());
    if (!selfLoad.empty()) {
        if (api == L"dx12") {
            LoadLibraryW(L"d3d12.dll");  // the hook creates its DX12 dummy only when the game uses D3D12
        }
        HMODULE hook = LoadLibraryW(selfLoad.c_str());
        auto start = hook != nullptr ? reinterpret_cast<DWORD(WINAPI*)(void*)>(GetProcAddress(hook, "ZeloraHook_Start")) : nullptr;
        if (start == nullptr || start(nullptr) != 0) {
            return 2;
        }
        Sleep(300);  // hooks are installed on the hook's worker thread
    }
    int result = 1;
    if (api == L"dx12") result = RunD3D12(hwnd, seconds);
    else if (api == L"vk") result = RunVulkan(hwnd, seconds);
    else result = RunD3D11(hwnd, seconds);
    DestroyWindow(hwnd);
    return result;
}
