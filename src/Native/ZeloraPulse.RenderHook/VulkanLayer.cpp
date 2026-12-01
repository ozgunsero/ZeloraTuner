// =====================================================================================
//  VK_LAYER_ZELORA_overlay - Vulkan implicit layer (in-game overlay for Vulkan titles)
//
//  Registered by the hub only when the user enables it (HKCU\...\Khronos\Vulkan\ImplicitLayers).
//  The loader then loads this DLL into Vulkan applications; the layer becomes *active* only
//  in executables the hub allows (runtime.json "inGame.allowedProcesses") that show no
//  anti-cheat component. Everywhere else every call is forwarded untouched: the layer returns
//  the next layer's function pointers, so it adds no per-call overhead.
//  Active: vkQueuePresentKHR records one render pass (LOAD/STORE, PRESENT_SRC -> PRESENT_SRC)
//  drawing the ImGui overlay into the presented image, chained with the app's semaphores.
// =====================================================================================
#define VK_USE_PLATFORM_WIN32_KHR
#include "HookRuntime.h"

#include <vulkan/vk_layer.h>
#include <vulkan/vulkan.h>

#include <imgui.h>
#include <imgui_impl_vulkan.h>

#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace {

using namespace zelora::hook;
using Key = void*;

template <typename T>
Key KeyOf(T handle) noexcept {
    return *reinterpret_cast<void**>(handle);  // loader dispatch table pointer
}

HMODULE ThisModule() noexcept {
    HMODULE module = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&ThisModule), &module);
    return module;
}

struct InstanceData {
    VkInstance instance = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_vkDestroyInstance destroyInstance = nullptr;
    PFN_vkCreateWin32SurfaceKHR createWin32Surface = nullptr;
    PFN_vkGetPhysicalDeviceQueueFamilyProperties queueFamilyProperties = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties memoryProperties = nullptr;
    std::uint32_t apiVersion = VK_API_VERSION_1_0;
    bool active = false;
};

struct ImageResources {
    VkImageView view = VK_NULL_HANDLE;
    VkFramebuffer framebuffer = VK_NULL_HANDLE;
    VkCommandPool pool = VK_NULL_HANDLE;
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore done = VK_NULL_HANDLE;
};

struct SwapchainData {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkExtent2D extent{};
    HWND window = nullptr;
    bool transferSrc = false;
    std::vector<VkImage> images;
    std::vector<ImageResources> perImage;
};

#define ZELORA_DEVICE_FUNCTIONS(X)                                                                                          \
    X(GetDeviceQueue) X(DestroyDevice) X(CreateSwapchainKHR) X(DestroySwapchainKHR) X(GetSwapchainImagesKHR) X(QueuePresentKHR) \
    X(DeviceWaitIdle) X(CreateRenderPass) X(DestroyRenderPass) X(CreateImageView) X(DestroyImageView) X(CreateFramebuffer)    \
    X(DestroyFramebuffer) X(CreateCommandPool) X(DestroyCommandPool) X(ResetCommandPool) X(AllocateCommandBuffers)            \
    X(BeginCommandBuffer) X(EndCommandBuffer) X(CmdBeginRenderPass) X(CmdEndRenderPass) X(CmdPipelineBarrier)                 \
    X(CmdCopyImageToBuffer) X(CreateFence) X(DestroyFence) X(WaitForFences) X(ResetFences) X(CreateSemaphore)                  \
    X(DestroySemaphore) X(QueueSubmit) X(CreateBuffer) X(DestroyBuffer) X(GetBufferMemoryRequirements) X(AllocateMemory)       \
    X(FreeMemory) X(BindBufferMemory) X(MapMemory) X(UnmapMemory)

struct DeviceData {
    VkDevice device = VK_NULL_HANDLE;
    VkPhysicalDevice physicalDevice = VK_NULL_HANDLE;
    InstanceData* instance = nullptr;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    PFN_vkSetDeviceLoaderData setLoaderData = nullptr;
    std::uint32_t graphicsFamily = UINT32_MAX;
    std::vector<VkQueueFamilyProperties> families;
    std::unordered_map<VkQueue, std::uint32_t> queueFamilies;
    std::unordered_map<VkSwapchainKHR, SwapchainData> swapchains;
    VkRenderPass renderPass = VK_NULL_HANDLE;
    VkFormat renderPassFormat = VK_FORMAT_UNDEFINED;
#define ZELORA_DECLARE(name) PFN_vk##name name = nullptr;
    ZELORA_DEVICE_FUNCTIONS(ZELORA_DECLARE)
#undef ZELORA_DECLARE
};

std::recursive_mutex g_lock;  // maps + rendering; recursive: the ImGui loader re-enters vkGet*ProcAddr while presenting
std::unordered_map<Key, InstanceData> g_instances;
std::unordered_map<Key, DeviceData> g_devices;
std::unordered_map<VkSurfaceKHR, HWND> g_surfaces;
DeviceData* g_imguiDevice = nullptr;
std::uint32_t g_imguiImageCount = 0;
VkSwapchainKHR g_primary = VK_NULL_HANDLE;

InstanceData* FindInstance(Key key) {
    const auto it = g_instances.find(key);
    return it == g_instances.end() ? nullptr : &it->second;
}

DeviceData* FindDevice(Key key) {
    const auto it = g_devices.find(key);
    return it == g_devices.end() ? nullptr : &it->second;
}

bool CaptureRequested() noexcept { return GetEnvironmentVariableW(L"ZELORA_HOOK_CAPTURE", nullptr, 0) > 0; }

// ------------------------------------------------------------------ ImGui backend ----

VKAPI_ATTR VkResult VKAPI_CALL WrappedAllocateCommandBuffers(VkDevice device, const VkCommandBufferAllocateInfo* info, VkCommandBuffer* buffers) {
    DeviceData* d = g_imguiDevice;
    const VkResult r = d->AllocateCommandBuffers(device, info, buffers);
    if (r == VK_SUCCESS && d->setLoaderData != nullptr) {
        for (std::uint32_t i = 0; i < info->commandBufferCount; ++i) {
            d->setLoaderData(device, buffers[i]);  // command buffers created inside a layer need the loader's dispatch
        }
    }
    return r;
}

PFN_vkVoidFunction ImGuiLoader(const char* name, void* user) {
    auto* d = static_cast<DeviceData*>(user);
    if (std::strcmp(name, "vkAllocateCommandBuffers") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(&WrappedAllocateCommandBuffers);
    }
    if (PFN_vkVoidFunction f = d->gdpa(d->device, name); f != nullptr) {
        return f;
    }
    return d->instance->gipa(d->instance->instance, name);
}

void DestroyImageResources(DeviceData& d, SwapchainData& sc) {
    for (ImageResources& r : sc.perImage) {
        if (r.fence != VK_NULL_HANDLE) d.WaitForFences(d.device, 1, &r.fence, VK_TRUE, 1'000'000'000ULL);
        if (r.framebuffer != VK_NULL_HANDLE) d.DestroyFramebuffer(d.device, r.framebuffer, nullptr);
        if (r.view != VK_NULL_HANDLE) d.DestroyImageView(d.device, r.view, nullptr);
        if (r.pool != VK_NULL_HANDLE) d.DestroyCommandPool(d.device, r.pool, nullptr);
        if (r.fence != VK_NULL_HANDLE) d.DestroyFence(d.device, r.fence, nullptr);
        if (r.done != VK_NULL_HANDLE) d.DestroySemaphore(d.device, r.done, nullptr);
    }
    sc.perImage.clear();
}

void ShutdownImGui() {
    if (g_imguiDevice == nullptr) {
        return;
    }
    DeviceData& d = *g_imguiDevice;
    d.DeviceWaitIdle(d.device);
    ImGui::SetCurrentContext(HookRuntime::Get().Overlay().Context());
    ImGui_ImplVulkan_Shutdown();
    for (auto& [handle, sc] : d.swapchains) {
        DestroyImageResources(d, sc);
    }
    if (d.renderPass != VK_NULL_HANDLE) {
        d.DestroyRenderPass(d.device, d.renderPass, nullptr);
        d.renderPass = VK_NULL_HANDLE;
    }
    g_imguiDevice = nullptr;
}

bool EnsureImGui(DeviceData& d, SwapchainData& sc, VkQueue queue, std::uint32_t family) {
    HookRuntime& rt = HookRuntime::Get();
    const auto imageCount = static_cast<std::uint32_t>(sc.images.size());
    if (g_imguiDevice == &d && d.renderPassFormat == sc.format && g_imguiImageCount == imageCount) {
        return true;
    }
    ShutdownImGui();
    if (!rt.Overlay().HasContext() && !rt.Overlay().CreateContext()) {
        return false;
    }
    ImGui::SetCurrentContext(rt.Overlay().Context());

    VkAttachmentDescription attachment{};
    attachment.format = sc.format;
    attachment.samples = VK_SAMPLE_COUNT_1_BIT;
    attachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
    attachment.initialLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
    VkAttachmentReference colorRef{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkSubpassDescription subpass{};
    subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    subpass.colorAttachmentCount = 1;
    subpass.pColorAttachments = &colorRef;
    VkSubpassDependency dependency{};
    dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
    dependency.dstSubpass = 0;
    dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
    dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo rp{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    rp.attachmentCount = 1;
    rp.pAttachments = &attachment;
    rp.subpassCount = 1;
    rp.pSubpasses = &subpass;
    rp.dependencyCount = 1;
    rp.pDependencies = &dependency;
    if (d.CreateRenderPass(d.device, &rp, nullptr, &d.renderPass) != VK_SUCCESS) {
        rt.SetState(zelora::ipc::HookState::Failed, 0, L"Vulkan render pass creation failed");
        return false;
    }
    d.renderPassFormat = sc.format;
    g_imguiDevice = &d;
    if (!ImGui_ImplVulkan_LoadFunctions(d.instance->apiVersion, ImGuiLoader, &d)) {
        rt.SetState(zelora::ipc::HookState::Failed, 0, L"Vulkan function loading failed");
        d.DestroyRenderPass(d.device, d.renderPass, nullptr);
        d.renderPass = VK_NULL_HANDLE;
        g_imguiDevice = nullptr;
        return false;
    }
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = d.instance->apiVersion;
    info.Instance = d.instance->instance;
    info.PhysicalDevice = d.physicalDevice;
    info.Device = d.device;
    info.QueueFamily = family;
    info.Queue = queue;
    info.DescriptorPoolSize = 8;
    info.RenderPass = d.renderPass;
    info.MinImageCount = std::max<std::uint32_t>(2, imageCount);
    info.ImageCount = std::max<std::uint32_t>(2, imageCount);
    info.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    if (!ImGui_ImplVulkan_Init(&info)) {
        rt.SetState(zelora::ipc::HookState::Failed, 0, L"ImGui Vulkan backend init failed");
        d.DestroyRenderPass(d.device, d.renderPass, nullptr);
        d.renderPass = VK_NULL_HANDLE;
        g_imguiDevice = nullptr;
        return false;
    }
    g_imguiImageCount = imageCount;
    rt.InvalidateDrawData();
    rt.Log(L"Vulkan overlay attached (format %d, %u images)", static_cast<int>(sc.format), imageCount);
    return true;
}

bool EnsureImageResources(DeviceData& d, SwapchainData& sc, std::uint32_t family) {
    if (!sc.perImage.empty()) {
        return true;
    }
    sc.perImage.resize(sc.images.size());
    for (std::size_t i = 0; i < sc.images.size(); ++i) {
        ImageResources& r = sc.perImage[i];
        VkImageViewCreateInfo view{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        view.image = sc.images[i];
        view.viewType = VK_IMAGE_VIEW_TYPE_2D;
        view.format = sc.format;
        view.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkCommandPoolCreateInfo pool{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pool.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pool.queueFamilyIndex = family;
        VkFenceCreateInfo fence{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fence.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        VkSemaphoreCreateInfo semaphore{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        if (d.CreateImageView(d.device, &view, nullptr, &r.view) != VK_SUCCESS || d.CreateCommandPool(d.device, &pool, nullptr, &r.pool) != VK_SUCCESS ||
            d.CreateFence(d.device, &fence, nullptr, &r.fence) != VK_SUCCESS || d.CreateSemaphore(d.device, &semaphore, nullptr, &r.done) != VK_SUCCESS) {
            DestroyImageResources(d, sc);
            return false;
        }
        VkFramebufferCreateInfo fb{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
        fb.renderPass = d.renderPass;
        fb.attachmentCount = 1;
        fb.pAttachments = &r.view;
        fb.width = sc.extent.width;
        fb.height = sc.extent.height;
        fb.layers = 1;
        VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        alloc.commandPool = r.pool;
        alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        alloc.commandBufferCount = 1;
        if (d.CreateFramebuffer(d.device, &fb, nullptr, &r.framebuffer) != VK_SUCCESS ||
            d.AllocateCommandBuffers(d.device, &alloc, &r.cmd) != VK_SUCCESS) {
            DestroyImageResources(d, sc);
            return false;
        }
        if (d.setLoaderData != nullptr) {
            d.setLoaderData(d.device, r.cmd);
        }
    }
    return true;
}

std::uint32_t HostVisibleMemoryType(const DeviceData& d, std::uint32_t typeBits) {
    VkPhysicalDeviceMemoryProperties props{};
    d.instance->memoryProperties(d.physicalDevice, &props);
    constexpr VkMemoryPropertyFlags kWanted = VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT;
    for (std::uint32_t i = 0; i < props.memoryTypeCount; ++i) {
        if ((typeBits & (1u << i)) != 0 && (props.memoryTypes[i].propertyFlags & kWanted) == kWanted) {
            return i;
        }
    }
    return UINT32_MAX;
}

// Draws the overlay into the presented image. Returns the semaphore the present must wait on
// (VK_NULL_HANDLE = nothing drawn, present unchanged).
VkSemaphore DrawOverlay(DeviceData& d, VkQueue presentQueue, const VkPresentInfoKHR* info) {
    HookRuntime& rt = HookRuntime::Get();
    const VkSwapchainKHR handle = info->pSwapchains[0];
    const auto scIt = d.swapchains.find(handle);
    if (scIt == d.swapchains.end()) {
        return VK_NULL_HANDLE;
    }
    SwapchainData& sc = scIt->second;
    if (g_primary != handle) {
        g_primary = handle;
    }
    rt.OnPresent();

    // Draw on the present queue when it can do graphics (it is externally synchronised by this
    // very call); otherwise on the device's graphics queue.
    std::uint32_t family = UINT32_MAX;
    if (const auto q = d.queueFamilies.find(presentQueue); q != d.queueFamilies.end()) family = q->second;
    VkQueue queue = presentQueue;
    if (family == UINT32_MAX || family >= d.families.size() || (d.families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) == 0) {
        if (d.graphicsFamily == UINT32_MAX) return VK_NULL_HANDLE;
        family = d.graphicsFamily;
        d.GetDeviceQueue(d.device, family, 0, &queue);
        if (d.setLoaderData != nullptr) d.setLoaderData(d.device, queue);
    }
    if (!EnsureImGui(d, sc, queue, family) || !EnsureImageResources(d, sc, family)) {
        return VK_NULL_HANDLE;
    }
    rt.SetApi(zelora::ipc::HookApi::Vulkan, sc.extent.width, sc.extent.height, static_cast<std::uint32_t>(sc.format));
    ImGui::SetCurrentContext(rt.Overlay().Context());
    ImDrawData* drawData = rt.PrepareOverlay(sc.extent.width, sc.extent.height, sc.window, ImGui_ImplVulkan_NewFrame);
    if (drawData == nullptr) {
        return VK_NULL_HANDLE;
    }
    LARGE_INTEGER start{};
    QueryPerformanceCounter(&start);
    const std::uint32_t index = info->pImageIndices[0];
    if (index >= sc.perImage.size()) {
        return VK_NULL_HANDLE;
    }
    ImageResources& r = sc.perImage[index];
    d.WaitForFences(d.device, 1, &r.fence, VK_TRUE, 1'000'000'000ULL);
    d.ResetFences(d.device, 1, &r.fence);
    d.ResetCommandPool(d.device, r.pool, 0);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    d.BeginCommandBuffer(r.cmd, &begin);
    VkRenderPassBeginInfo pass{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    pass.renderPass = d.renderPass;
    pass.framebuffer = r.framebuffer;
    pass.renderArea.extent = sc.extent;
    d.CmdBeginRenderPass(r.cmd, &pass, VK_SUBPASS_CONTENTS_INLINE);
    ImGui_ImplVulkan_RenderDrawData(drawData, r.cmd);
    d.CmdEndRenderPass(r.cmd);

    // Optional debug capture (image created with TRANSFER_SRC by our vkCreateSwapchainKHR).
    VkBuffer readback = VK_NULL_HANDLE;
    VkDeviceMemory readbackMemory = VK_NULL_HANDLE;
    const bool capture = rt.CaptureDue() && sc.transferSrc &&
                         (sc.format == VK_FORMAT_B8G8R8A8_UNORM || sc.format == VK_FORMAT_B8G8R8A8_SRGB || sc.format == VK_FORMAT_R8G8B8A8_UNORM ||
                          sc.format == VK_FORMAT_R8G8B8A8_SRGB);
    const VkDeviceSize bytes = static_cast<VkDeviceSize>(sc.extent.width) * sc.extent.height * 4;
    if (capture) {
        VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
        bufferInfo.size = bytes;
        bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
        VkMemoryRequirements req{};
        if (d.CreateBuffer(d.device, &bufferInfo, nullptr, &readback) == VK_SUCCESS) {
            d.GetBufferMemoryRequirements(d.device, readback, &req);
            VkMemoryAllocateInfo alloc{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            alloc.allocationSize = req.size;
            alloc.memoryTypeIndex = HostVisibleMemoryType(d, req.memoryTypeBits);
            if (alloc.memoryTypeIndex == UINT32_MAX || d.AllocateMemory(d.device, &alloc, nullptr, &readbackMemory) != VK_SUCCESS ||
                d.BindBufferMemory(d.device, readback, readbackMemory, 0) != VK_SUCCESS) {
                if (readbackMemory != VK_NULL_HANDLE) d.FreeMemory(d.device, readbackMemory, nullptr);
                d.DestroyBuffer(d.device, readback, nullptr);
                readback = VK_NULL_HANDLE;
                readbackMemory = VK_NULL_HANDLE;
            }
        }
        if (readback != VK_NULL_HANDLE) {
            VkImageMemoryBarrier barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            barrier.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
            barrier.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            barrier.newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.srcQueueFamilyIndex = barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            barrier.image = sc.images[index];
            barrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            d.CmdPipelineBarrier(r.cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
            VkBufferImageCopy region{};
            region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            region.imageExtent = {sc.extent.width, sc.extent.height, 1};
            d.CmdCopyImageToBuffer(r.cmd, sc.images[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback, 1, &region);
            barrier.srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
            barrier.dstAccessMask = 0;
            barrier.oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
            barrier.newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
            d.CmdPipelineBarrier(r.cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 1, &barrier);
        }
    }
    d.EndCommandBuffer(r.cmd);

    std::vector<VkPipelineStageFlags> stages(info->waitSemaphoreCount, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.waitSemaphoreCount = info->waitSemaphoreCount;
    submit.pWaitSemaphores = info->pWaitSemaphores;
    submit.pWaitDstStageMask = stages.data();
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &r.cmd;
    submit.signalSemaphoreCount = 1;
    submit.pSignalSemaphores = &r.done;
    const VkResult result = d.QueueSubmit(queue, 1, &submit, r.fence);
    if (result != VK_SUCCESS) {
        rt.SetState(zelora::ipc::HookState::Failed, static_cast<std::int32_t>(result), L"vkQueueSubmit failed");
        return VK_NULL_HANDLE;
    }
    rt.OnOverlayDrawn(start.QuadPart);

    if (readback != VK_NULL_HANDLE) {
        d.WaitForFences(d.device, 1, &r.fence, VK_TRUE, 2'000'000'000ULL);
        void* data = nullptr;
        if (d.MapMemory(d.device, readbackMemory, 0, bytes, 0, &data) == VK_SUCCESS) {
            PendingCapture pending;
            pending.width = sc.extent.width;
            pending.height = sc.extent.height;
            pending.bgra.resize(static_cast<std::size_t>(bytes / 4));
            const auto* src = static_cast<const std::uint32_t*>(data);
            const bool rgba = sc.format == VK_FORMAT_R8G8B8A8_UNORM || sc.format == VK_FORMAT_R8G8B8A8_SRGB;
            for (std::size_t i = 0; i < pending.bgra.size(); ++i) {
                const std::uint32_t p = src[i];
                pending.bgra[i] = 0xFF000000u | (rgba ? ((p & 0xFF) << 16) | (p & 0xFF00) | ((p >> 16) & 0xFF) : (p & 0xFFFFFF));
            }
            d.UnmapMemory(d.device, readbackMemory);
            rt.SubmitCapture(std::move(pending));
        }
        d.DestroyBuffer(d.device, readback, nullptr);
        d.FreeMemory(d.device, readbackMemory, nullptr);
    }
    return r.done;
}

// ------------------------------------------------------------------ intercepts -------

VKAPI_ATTR VkResult VKAPI_CALL Layer_CreateInstance(const VkInstanceCreateInfo* ci, const VkAllocationCallbacks* alloc, VkInstance* out) {
    auto* link = static_cast<const VkLayerInstanceCreateInfo*>(ci->pNext);
    while (link != nullptr && !(link->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO && link->function == VK_LAYER_LINK_INFO)) {
        link = static_cast<const VkLayerInstanceCreateInfo*>(link->pNext);
    }
    if (link == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const PFN_vkGetInstanceProcAddr next = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const_cast<VkLayerInstanceCreateInfo*>(link)->u.pLayerInfo = link->u.pLayerInfo->pNext;  // hand the chain to the next layer
    auto create = reinterpret_cast<PFN_vkCreateInstance>(next(VK_NULL_HANDLE, "vkCreateInstance"));
    if (create == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult result = create(ci, alloc, out);
    if (result != VK_SUCCESS) {
        return result;
    }
    InstanceData data;
    data.instance = *out;
    data.gipa = next;
    data.apiVersion = ci->pApplicationInfo != nullptr && ci->pApplicationInfo->apiVersion != 0 ? ci->pApplicationInfo->apiVersion : VK_API_VERSION_1_0;
    data.destroyInstance = reinterpret_cast<PFN_vkDestroyInstance>(next(*out, "vkDestroyInstance"));
    data.createWin32Surface = reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(next(*out, "vkCreateWin32SurfaceKHR"));
    data.queueFamilyProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceQueueFamilyProperties>(next(*out, "vkGetPhysicalDeviceQueueFamilyProperties"));
    data.memoryProperties = reinterpret_cast<PFN_vkGetPhysicalDeviceMemoryProperties>(next(*out, "vkGetPhysicalDeviceMemoryProperties"));

    // Activation: never in processes the hub did not allow, never next to anti-cheat.
    std::wstring reason;
    if (GetEnvironmentVariableW(L"ZELORA_VK_LAYER_DISABLE", nullptr, 0) == 0 &&
        HookRuntime::ProcessAllowedByRuntime(HookRuntime::ResolveDataDir(), reason)) {
        data.active = HookRuntime::Get().Start(ThisModule(), HostKind::VulkanLayer, reason);
    }
    std::scoped_lock lock(g_lock);
    g_instances[KeyOf(*out)] = data;
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL Layer_DestroyInstance(VkInstance instance, const VkAllocationCallbacks* alloc) {
    PFN_vkDestroyInstance destroy = nullptr;
    {
        std::scoped_lock lock(g_lock);
        if (InstanceData* d = FindInstance(KeyOf(instance))) {
            destroy = d->destroyInstance;
            g_instances.erase(KeyOf(instance));
        }
    }
    if (destroy != nullptr) {
        destroy(instance, alloc);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_CreateWin32SurfaceKHR(VkInstance instance, const VkWin32SurfaceCreateInfoKHR* ci, const VkAllocationCallbacks* alloc,
                                                           VkSurfaceKHR* surface) {
    PFN_vkCreateWin32SurfaceKHR next = nullptr;
    {
        std::scoped_lock lock(g_lock);
        if (InstanceData* d = FindInstance(KeyOf(instance))) next = d->createWin32Surface;
    }
    if (next == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const VkResult r = next(instance, ci, alloc, surface);
    if (r == VK_SUCCESS) {
        std::scoped_lock lock(g_lock);
        g_surfaces[*surface] = ci->hwnd;
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_CreateDevice(VkPhysicalDevice physical, const VkDeviceCreateInfo* ci, const VkAllocationCallbacks* alloc, VkDevice* out) {
    const VkLayerDeviceCreateInfo* link = nullptr;
    const VkLayerDeviceCreateInfo* loaderData = nullptr;
    for (auto* p = static_cast<const VkLayerDeviceCreateInfo*>(ci->pNext); p != nullptr; p = static_cast<const VkLayerDeviceCreateInfo*>(p->pNext)) {
        if (p->sType == VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO) {
            if (p->function == VK_LAYER_LINK_INFO && link == nullptr) link = p;
            if (p->function == VK_LOADER_DATA_CALLBACK && loaderData == nullptr) loaderData = p;
        }
    }
    if (link == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const PFN_vkGetInstanceProcAddr gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const PFN_vkGetDeviceProcAddr gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    const_cast<VkLayerDeviceCreateInfo*>(link)->u.pLayerInfo = link->u.pLayerInfo->pNext;

    InstanceData* instance = nullptr;
    {
        std::scoped_lock lock(g_lock);
        instance = FindInstance(KeyOf(physical));
    }
    if (instance == nullptr) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    auto create = reinterpret_cast<PFN_vkCreateDevice>(gipa(instance->instance, "vkCreateDevice"));
    const VkResult result = create(physical, ci, alloc, out);
    if (result != VK_SUCCESS) {
        return result;
    }
    DeviceData d;
    d.device = *out;
    d.physicalDevice = physical;
    d.instance = instance;
    d.gdpa = gdpa;
    d.setLoaderData = loaderData != nullptr ? loaderData->u.pfnSetDeviceLoaderData : nullptr;
#define ZELORA_LOAD(name) d.name = reinterpret_cast<PFN_vk##name>(gdpa(*out, "vk" #name));
    ZELORA_DEVICE_FUNCTIONS(ZELORA_LOAD)
#undef ZELORA_LOAD
    std::uint32_t familyCount = 0;
    instance->queueFamilyProperties(physical, &familyCount, nullptr);
    d.families.resize(familyCount);
    instance->queueFamilyProperties(physical, &familyCount, d.families.data());
    for (std::uint32_t i = 0; i < ci->queueCreateInfoCount; ++i) {
        const std::uint32_t family = ci->pQueueCreateInfos[i].queueFamilyIndex;
        if (family < familyCount && (d.families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT) != 0 && d.graphicsFamily == UINT32_MAX) {
            d.graphicsFamily = family;
        }
    }
    std::scoped_lock lock(g_lock);
    g_devices[KeyOf(*out)] = std::move(d);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL Layer_DestroyDevice(VkDevice device, const VkAllocationCallbacks* alloc) {
    PFN_vkDestroyDevice destroy = nullptr;
    {
        std::scoped_lock lock(g_lock);
        DeviceData* d = FindDevice(KeyOf(device));
        if (d == nullptr) {
            return;
        }
        if (g_imguiDevice == d) {
            ShutdownImGui();
        }
        for (auto& [handle, sc] : d->swapchains) {
            DestroyImageResources(*d, sc);
        }
        destroy = d->DestroyDevice;
        g_devices.erase(KeyOf(device));
    }
    destroy(device, alloc);
}

VKAPI_ATTR void VKAPI_CALL Layer_GetDeviceQueue(VkDevice device, std::uint32_t family, std::uint32_t index, VkQueue* queue) {
    std::scoped_lock lock(g_lock);
    DeviceData* d = FindDevice(KeyOf(device));
    d->GetDeviceQueue(device, family, index, queue);
    if (*queue != VK_NULL_HANDLE) d->queueFamilies[*queue] = family;
}

VKAPI_ATTR void VKAPI_CALL Layer_GetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* info, VkQueue* queue) {
    std::scoped_lock lock(g_lock);
    DeviceData* d = FindDevice(KeyOf(device));
    auto next = reinterpret_cast<PFN_vkGetDeviceQueue2>(d->gdpa(device, "vkGetDeviceQueue2"));
    next(device, info, queue);
    if (*queue != VK_NULL_HANDLE) d->queueFamilies[*queue] = info->queueFamilyIndex;
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_CreateSwapchainKHR(VkDevice device, const VkSwapchainCreateInfoKHR* ci, const VkAllocationCallbacks* alloc,
                                                        VkSwapchainKHR* out) {
    std::scoped_lock lock(g_lock);
    DeviceData* d = FindDevice(KeyOf(device));
    VkSwapchainCreateInfoKHR info = *ci;
    const bool capture = CaptureRequested();
    if (capture) {
        info.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;  // debug capture only (ZELORA_HOOK_CAPTURE)
    }
    VkResult r = d->CreateSwapchainKHR(device, &info, alloc, out);
    if (r != VK_SUCCESS && capture) {
        r = d->CreateSwapchainKHR(device, ci, alloc, out);
        info = *ci;
    }
    if (r != VK_SUCCESS) {
        return r;
    }
    SwapchainData sc;
    sc.format = ci->imageFormat;
    sc.extent = ci->imageExtent;
    sc.transferSrc = (info.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
    if (const auto s = g_surfaces.find(ci->surface); s != g_surfaces.end()) sc.window = s->second;
    std::uint32_t count = 0;
    d->GetSwapchainImagesKHR(device, *out, &count, nullptr);
    sc.images.resize(count);
    d->GetSwapchainImagesKHR(device, *out, &count, sc.images.data());
    if (ci->oldSwapchain != VK_NULL_HANDLE) {
        if (auto old = d->swapchains.find(ci->oldSwapchain); old != d->swapchains.end()) {
            DestroyImageResources(*d, old->second);
        }
    }
    d->swapchains[*out] = std::move(sc);
    return VK_SUCCESS;
}

VKAPI_ATTR void VKAPI_CALL Layer_DestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain, const VkAllocationCallbacks* alloc) {
    std::scoped_lock lock(g_lock);
    DeviceData* d = FindDevice(KeyOf(device));
    if (auto it = d->swapchains.find(swapchain); it != d->swapchains.end()) {
        DestroyImageResources(*d, it->second);
        d->swapchains.erase(it);
    }
    if (g_primary == swapchain) g_primary = VK_NULL_HANDLE;
    d->DestroySwapchainKHR(device, swapchain, alloc);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_QueuePresentKHR(VkQueue queue, const VkPresentInfoKHR* info) {
    std::scoped_lock lock(g_lock);
    DeviceData* d = FindDevice(KeyOf(queue));
    if (d == nullptr) {
        return VK_ERROR_DEVICE_LOST;
    }
    VkSemaphore done = VK_NULL_HANDLE;
    if (d->instance->active && info->swapchainCount > 0 && !HookRuntime::Get().IsStopping()) {
        done = DrawOverlay(*d, queue, info);
    }
    if (done == VK_NULL_HANDLE) {
        return d->QueuePresentKHR(queue, info);
    }
    VkPresentInfoKHR patched = *info;
    patched.waitSemaphoreCount = 1;
    patched.pWaitSemaphores = &done;
    return d->QueuePresentKHR(queue, &patched);
}

PFN_vkVoidFunction DeviceIntercept(const char* name) {
    struct Entry {
        const char* name;
        PFN_vkVoidFunction fn;
    };
    static const Entry kEntries[] = {
        {"vkDestroyDevice", reinterpret_cast<PFN_vkVoidFunction>(&Layer_DestroyDevice)},
        {"vkGetDeviceQueue", reinterpret_cast<PFN_vkVoidFunction>(&Layer_GetDeviceQueue)},
        {"vkGetDeviceQueue2", reinterpret_cast<PFN_vkVoidFunction>(&Layer_GetDeviceQueue2)},
        {"vkCreateSwapchainKHR", reinterpret_cast<PFN_vkVoidFunction>(&Layer_CreateSwapchainKHR)},
        {"vkDestroySwapchainKHR", reinterpret_cast<PFN_vkVoidFunction>(&Layer_DestroySwapchainKHR)},
        {"vkQueuePresentKHR", reinterpret_cast<PFN_vkVoidFunction>(&Layer_QueuePresentKHR)},
    };
    for (const Entry& e : kEntries) {
        if (std::strcmp(name, e.name) == 0) return e.fn;
    }
    return nullptr;
}

}  // namespace

extern "C" {

__declspec(dllexport) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ZeloraVk_GetDeviceProcAddr(VkDevice device, const char* name) {
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(&ZeloraVk_GetDeviceProcAddr);
    }
    DeviceData* d = nullptr;
    {
        std::scoped_lock lock(g_lock);
        d = FindDevice(KeyOf(device));
    }
    if (d == nullptr) {
        return nullptr;
    }
    if (d->instance->active || std::strcmp(name, "vkDestroyDevice") == 0 || std::strcmp(name, "vkGetDeviceQueue") == 0 ||
        std::strcmp(name, "vkGetDeviceQueue2") == 0) {
        if (PFN_vkVoidFunction f = DeviceIntercept(name)) return f;
    }
    return d->gdpa(device, name);  // inactive: the next layer's function, zero overhead
}

__declspec(dllexport) VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL ZeloraVk_GetInstanceProcAddr(VkInstance instance, const char* name) {
    if (std::strcmp(name, "vkGetInstanceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&ZeloraVk_GetInstanceProcAddr);
    if (std::strcmp(name, "vkCreateInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&Layer_CreateInstance);
    if (std::strcmp(name, "vkGetDeviceProcAddr") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&ZeloraVk_GetDeviceProcAddr);
    if (instance == VK_NULL_HANDLE) {
        return nullptr;
    }
    InstanceData* data = nullptr;
    {
        std::scoped_lock lock(g_lock);
        data = FindInstance(KeyOf(instance));
    }
    if (data == nullptr) {
        return nullptr;
    }
    // Always: chain bookkeeping (link advance) and teardown.
    if (std::strcmp(name, "vkCreateDevice") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&Layer_CreateDevice);
    if (std::strcmp(name, "vkDestroyInstance") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&Layer_DestroyInstance);
    if (std::strcmp(name, "vkCreateWin32SurfaceKHR") == 0) return reinterpret_cast<PFN_vkVoidFunction>(&Layer_CreateWin32SurfaceKHR);
    if (data->active || std::strcmp(name, "vkDestroyDevice") == 0 || std::strcmp(name, "vkGetDeviceQueue") == 0 ||
        std::strcmp(name, "vkGetDeviceQueue2") == 0) {
        if (PFN_vkVoidFunction f = DeviceIntercept(name)) return f;
    }
    return data->gipa(instance, name);
}

// Declared by vk_layer.h; exported by name through the linker directive below.
#pragma comment(linker, "/EXPORT:vkNegotiateLoaderLayerInterfaceVersion")
VKAPI_ATTR VkResult VKAPI_CALL vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* p) {
    if (p == nullptr || p->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (p->loaderLayerInterfaceVersion >= 2) {
        p->pfnGetInstanceProcAddr = ZeloraVk_GetInstanceProcAddr;
        p->pfnGetDeviceProcAddr = ZeloraVk_GetDeviceProcAddr;
        p->pfnGetPhysicalDeviceProcAddr = nullptr;
    }
    if (p->loaderLayerInterfaceVersion > 2) {
        p->loaderLayerInterfaceVersion = 2;
    }
    return VK_SUCCESS;
}

}  // extern "C"
