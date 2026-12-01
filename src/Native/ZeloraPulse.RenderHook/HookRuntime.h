// =====================================================================================
//  Zelora Pulse - render hook runtime (inside the game process)
//  Shared by the DXGI hook (DX11/DX12) and the Vulkan layer:
//   * configuration thread: watches runtime.json + the active layout and publishes immutable
//     snapshots to the render thread; writes debug captures; services the unload event;
//   * render-thread API: per-present timing, telemetry polling, overlay draw-data build;
//   * status mapping Local\ZeloraPulse_Hook_<pid> for the hub and the external overlay.
//  The game's render thread never blocks on I/O: it only swaps a shared_ptr when the config
//  version changed and copies the telemetry snapshot at most every 50 ms.
// =====================================================================================
#pragma once

#include "ImGuiOverlay.h"

#include <Zelora/Overlay/OverlayModel.h>
#include <Zelora/Overlay/TelemetryModel.h>
#include <ZeloraHookStatus.h>
#include <ZeloraIpcChannel.h>

#include <windows.h>

#include <array>
#include <limits>
#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace zelora::hook {

enum class HostKind { Injected, VulkanLayer };

struct HookConfig {
    overlay::RuntimeState runtime;
    overlay::Layout layout;
    std::uint64_t version = 0;
};

// A finished debug capture waiting to be encoded off the render thread.
struct PendingCapture {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint32_t> bgra;  // opaque BGRA
};

// Present-interval statistics measured inside the game (no ETW / admin rights required).
class LocalFrameStats {
public:
    static constexpr std::size_t kCapacity = 16384;

    // Returns the frame time in ms of this present (0 for the first one) and whether it stuttered.
    float OnPresent(std::int64_t nowQpc, std::int64_t frequency, bool& stutter) noexcept;
    void OnPresentCallDuration(float ms) noexcept;
    // Fills snapshot.frame for the given window (seconds).
    void Fill(ipc::FrameStats& frame, std::int64_t nowQpc, std::int64_t frequency, std::uint32_t pid, const wchar_t* exeName) noexcept;
    float Fps1s(std::int64_t nowQpc, std::int64_t frequency) const noexcept;

private:
    std::array<float, kCapacity> times_{};
    std::array<std::int64_t, kCapacity> stamps_{};
    std::array<float, kCapacity> scratch_{};
    std::array<std::uint8_t, kCapacity> stutters_{};
    std::size_t head_ = 0;
    std::size_t count_ = 0;
    std::int64_t lastQpc_ = 0;
    float baseline_ = 0;
    float presentApiMs_ = std::numeric_limits<float>::quiet_NaN();
    std::uint64_t total_ = 0;
    std::uint64_t stutterTotal_ = 0;
};

class HookRuntime {
public:
    static HookRuntime& Get() noexcept;

    // Idempotent. Injected: also starts the unload watcher. Returns false when the process must
    // not be hooked (anti-cheat, policy) - `reason` explains.
    bool Start(HMODULE module, HostKind kind, std::wstring& reason);
    // Unload path (injected mode): stops the config thread and closes handles.
    void Shutdown() noexcept;
    bool IsStarted() const noexcept { return started_.load(std::memory_order_acquire); }
    bool IsStopping() const noexcept { return stopping_.load(std::memory_order_acquire); }
    HostKind Kind() const noexcept { return kind_; }
    HMODULE Module() const noexcept { return module_; }
    // Signalled when the hub asks the injected hook to unload.
    HANDLE UnloadEvent() const noexcept { return unloadEvent_; }

    // Policy for the Vulkan layer: may this process draw the in-game overlay?
    static bool ProcessAllowedByRuntime(const std::wstring& dataDir, std::wstring& reason);
    static std::wstring ResolveDataDir();
    static std::wstring ExeName();

    // ---- status mapping -------------------------------------------------------------
    void SetApi(ipc::HookApi api, std::uint32_t width, std::uint32_t height, std::uint32_t format) noexcept;
    void SetState(ipc::HookState state, std::int32_t error = 0, const wchar_t* message = nullptr) noexcept;
    void Log(const wchar_t* format, ...) noexcept;

    // ---- render thread ----------------------------------------------------------------
    // Call once per present of the primary swap chain, before drawing.
    void OnPresent() noexcept;
    void OnPresentCallDuration(float ms) noexcept { stats_.OnPresentCallDuration(ms); }
    // Builds (or reuses) the overlay draw data for a back buffer. nullptr = nothing to draw.
    // `backendNewFrame` is the ImGui backend's NewFrame (called only when a rebuild is needed).
    ImDrawData* PrepareOverlay(std::uint32_t width, std::uint32_t height, HWND window, void (*backendNewFrame)());
    // Forces a rebuild on the next frame (backend re-created, device lost).
    void InvalidateDrawData() noexcept;
    ImGuiOverlay& Overlay() noexcept { return overlay_; }
    void OnOverlayDrawn(std::int64_t startQpc) noexcept;

    // Debug capture (ZELORA_HOOK_CAPTURE=<png>): due once after ~90 drawn frames.
    bool CaptureDue() const noexcept;
    void SubmitCapture(PendingCapture capture);

private:
    HookRuntime() = default;
    static DWORD WINAPI ConfigThreadMain(void* self);
    void ConfigThread();
    bool ReloadConfig(bool force);
    void PollTelemetry(std::int64_t nowQpc);
    void Heartbeat(std::int64_t nowQpc) noexcept;

    std::atomic<bool> started_{false};
    std::atomic<bool> stopping_{false};
    std::mutex startLock_;
    HostKind kind_ = HostKind::Injected;
    HMODULE module_ = nullptr;
    std::wstring dataDir_;
    std::wstring exeName_;
    std::uint32_t pid_ = 0;
    std::int64_t qpcFrequency_ = 1;

    HANDLE statusMapping_ = nullptr;
    ipc::HookStatus* status_ = nullptr;
    HANDLE logFile_ = nullptr;
    HANDLE unloadEvent_ = nullptr;
    HANDLE stopEvent_ = nullptr;
    HANDLE configThread_ = nullptr;
    std::mutex logLock_;

    // Config: written by the config thread, read by the render thread.
    std::mutex configLock_;
    std::shared_ptr<const HookConfig> pendingConfig_;
    std::atomic<std::uint64_t> configVersion_{0};
    std::shared_ptr<const HookConfig> config_;  // render thread copy
    FILETIME runtimeStamp_{};
    FILETIME layoutStamp_{};
    std::wstring layoutPath_;

    // Render thread state.
    ipc::TelemetryReader reader_;
    std::unique_ptr<overlay::TelemetryModel> model_;
    std::unique_ptr<ipc::TelemetrySnapshot> snapshot_;
    LocalFrameStats stats_;
    std::array<ipc::FrameRecord, 256> pendingFrames_{};
    std::size_t pendingFrameCount_ = 0;
    std::int64_t lastPollQpc_ = 0;
    std::int64_t lastOpenQpc_ = 0;
    std::int64_t lastBuildQpc_ = 0;
    std::uint64_t builtSnapshotVersion_ = ~0ULL;
    std::uint64_t builtFrameVersion_ = ~0ULL;
    std::uint64_t builtConfigVersion_ = ~0ULL;
    std::uint64_t builtBadgeStamp_ = ~0ULL;
    std::uint32_t builtWidth_ = 0;
    std::uint32_t builtHeight_ = 0;
    float builtScale_ = 0;
    bool hasDrawData_ = false;
    ImGuiOverlay overlay_;
    double drawUsAvg_ = 0;

    // Capture.
    std::wstring capturePath_;
    std::atomic<std::uint64_t> drawnFrames_{0};
    std::atomic<bool> captureDone_{false};
    std::mutex captureLock_;
    std::unique_ptr<PendingCapture> pendingCapture_;
    HANDLE captureEvent_ = nullptr;
};

}  // namespace zelora::hook
