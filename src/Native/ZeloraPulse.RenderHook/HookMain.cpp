// =====================================================================================
//  ZeloraPulse.RenderHook.dll - entry points
//   * ZeloraHook_Start : called (on a fresh thread) by ZeloraPulse.Injector after LoadLibrary,
//                        or by a host that loads the DLL itself. Installs the DXGI hook on a
//                        worker thread and returns immediately.
//   * Vulkan layer     : vkNegotiateLoaderLayerInterfaceVersion (VulkanLayer.cpp).
//  DllMain only records the module handle: no work under the loader lock.
// =====================================================================================
#include "Backends.h"
#include "HookRuntime.h"

#include <windows.h>

#include <atomic>

namespace {

HMODULE g_module = nullptr;
std::atomic<bool> g_injectedStarted{false};

DWORD WINAPI InjectedWorker(void*) {
    using namespace zelora::hook;
    HookRuntime& rt = HookRuntime::Get();
    std::wstring reason;
    bool hooked = false;
    if (rt.Start(g_module, HostKind::Injected, reason)) {
        std::wstring error;
        hooked = InstallDxgiHooks(error);
        if (!hooked) {
            rt.SetState(zelora::ipc::HookState::Failed, 0, error.c_str());
            rt.Log(L"DXGI hook installation failed: %ls", error.c_str());
        } else {
            rt.Log(L"DXGI hooks installed; waiting for frames");
        }
    }
    if (hooked) {
        // Stay until the hub asks us to leave (the process exiting simply ends the thread).
        WaitForSingleObject(rt.UnloadEvent(), INFINITE);
        rt.SetState(zelora::ipc::HookState::Unloading, 0, L"unload requested");
        if (!RemoveDxgiHooks()) {
            // Another overlay hooked on top of ours: unloading would leave dangling pointers in
            // its chain. Stay loaded but inert.
            rt.Log(L"another tool hooked the swap chain after us: staying loaded, overlay disabled");
            ShutdownDxgiBackends();
            return 0;
        }
        if (!WaitForHookCallsToDrain(3000)) {
            rt.Log(L"a present call did not return in time: staying loaded, overlay disabled");
            return 0;
        }
        ShutdownDxgiBackends();
    } else {
        Sleep(3000);  // keep the Failed status readable for the hub, then leave the game
    }
    rt.Shutdown();
    g_injectedStarted.store(false);
    FreeLibraryAndExitThread(g_module, hooked ? 0 : 1);
}

}  // namespace

BOOL APIENTRY DllMain(HMODULE module, DWORD reason, LPVOID) {
    if (reason == DLL_PROCESS_ATTACH) {
        g_module = module;
        DisableThreadLibraryCalls(module);
    }
    return TRUE;
}

extern "C" __declspec(dllexport) DWORD WINAPI ZeloraHook_Start(void*) {
    if (g_injectedStarted.exchange(true)) {
        return 2;  // already running in this process
    }
    // The worker takes over the caller's LoadLibrary reference and releases it on unload
    // (FreeLibraryAndExitThread), so the DLL leaves the game completely.
    HANDLE thread = CreateThread(nullptr, 0, InjectedWorker, nullptr, 0, nullptr);
    if (thread == nullptr) {
        g_injectedStarted.store(false);
        return 1;
    }
    SetThreadDescription(thread, L"Zelora.HookWorker");
    CloseHandle(thread);
    return 0;
}
