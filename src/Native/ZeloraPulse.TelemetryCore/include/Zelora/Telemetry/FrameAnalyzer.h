#pragma once

#include "Zelora/Telemetry/PresentEvent.h"

#include <ZeloraSharedMemory.h>

#include <array>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace zelora::telemetry {

struct AnalyzerConfig {
    double windowSeconds = 10.0;           // sliding window for avg / 1% / 0.1% lows
    double instantWindowMs = 500.0;        // window for the "instant" FPS readout
    double targetIdleTimeoutMs = 2000.0;   // target dropped after this long without frames
    double processExpiryMs = 5000.0;       // per-process state recycled after this long silent
    double apiDominanceMs = 2000.0;        // DXGI/D3D9 events suppress DxgKrnl frames for this long
    double kernelCoalesceMs = 0.5;         // DxgKrnl events closer than this belong to one frame
    double stutterRatio = 2.0;             // frame time > baseline * ratio ...
    double stutterMinDeltaMs = 4.0;        // ... and at least this many ms above baseline
    float minTargetFps = 5.0f;             // processes below this rate are not auto-selected
    std::uint32_t forcedPid = 0;           // 0 = automatic target selection
    std::wstring forcedProcessName;        // e.g. L"game.exe"; empty = automatic
};

// Per-process present tracking, automatic target selection and frame-time statistics.
// Single-threaded by design: owned and driven by the engine analysis thread.
// No allocations in steady state (fixed process table, preallocated window ring).
class FrameAnalyzer {
public:
    // Resolves a PID to its executable file name (e.g. L"game.exe"). Called once per new PID.
    using NameResolver = std::function<bool(std::uint32_t pid, wchar_t* buffer, std::size_t capacity)>;
    // Receives every frame of the current target (published into the shared frame ring).
    using FrameSink = std::function<void(const ipc::FrameRecord&)>;

    FrameAnalyzer(AnalyzerConfig config, std::int64_t qpcFrequency, NameResolver resolver, FrameSink sink);

    void AddExcludedProcessName(std::wstring name);   // exact, case-insensitive
    void AddExcludedProcessPrefix(std::wstring prefix);
    void AddExcludedPid(std::uint32_t pid);
    // Extra check for every newly seen process (e.g. "is this one of our own executables?").
    void SetExclusionPredicate(std::function<bool(std::uint32_t pid)> predicate);

    void OnEvent(const PresentEvent& ev);
    // Runs target selection and housekeeping. `foregroundPid` = owner of the foreground window.
    void Tick(std::uint64_t nowQpc, std::uint32_t foregroundPid);
    // Computes window statistics for the current target into `out`.
    void FillStats(std::uint64_t nowQpc, ipc::FrameStats& out);

    std::uint32_t TargetPid() const noexcept { return target_ != nullptr ? target_->pid : 0; }
    std::uint64_t TrackedProcessCount() const noexcept;

private:
    static constexpr std::size_t kMaxProcesses = 64;
    static constexpr std::size_t kMaxPendingPresents = 8;
    static constexpr std::size_t kWindowCapacity = 16384;  // >= 10 s at 1600 FPS

    struct PendingPresent {
        std::uint32_t tid = 0;
        std::uint64_t startQpc = 0;
    };

    struct ProcessSlot {
        bool used = false;
        bool excluded = false;
        std::uint32_t pid = 0;
        ipc::GraphicsApi api = ipc::GraphicsApi::Unknown;
        wchar_t name[ipc::kNameChars]{};
        std::uint64_t createdQpc = 0;
        std::uint64_t lastSeenQpc = 0;
        std::uint64_t lastFrameQpc = 0;
        std::uint64_t lastApiEventQpc = 0;
        std::uint64_t totalFrames = 0;
        std::uint64_t rateBucketStartQpc = 0;
        std::uint32_t rateBucketFrames = 0;
        float ratePerSecond = 0.0f;
        std::array<PendingPresent, kMaxPendingPresents> pending{};
        std::uint32_t pendingNext = 0;
    };

    struct WindowEntry {
        std::uint64_t qpc;
        float frameTimeMs;
        float presentApiMs;
        bool stutter;
    };

    ProcessSlot* Find(std::uint32_t pid) noexcept;
    ProcessSlot* FindOrCreate(std::uint32_t pid, std::uint64_t qpc);
    bool IsExcludedName(const wchar_t* name) const;
    void OnPresentStart(ProcessSlot& slot, const PresentEvent& ev, ipc::GraphicsApi api);
    void OnPresentStop(ProcessSlot& slot, const PresentEvent& ev, ipc::GraphicsApi api);
    void OnFrame(ProcessSlot& slot, std::uint64_t qpc, float presentApiMs, ipc::GraphicsApi api);
    void RecordTargetFrame(const ProcessSlot& slot, std::uint64_t qpc, float frameTimeMs, float presentApiMs);
    void SetTarget(ProcessSlot* slot, bool foreground);
    void ResetWindow() noexcept;
    float EffectiveRate(const ProcessSlot& slot, std::uint64_t nowQpc) const noexcept;
    bool MatchesForced(const ProcessSlot& slot) const noexcept;
    double ToMs(std::uint64_t qpcDelta) const noexcept;
    std::uint64_t ToQpc(double ms) const noexcept;

    AnalyzerConfig config_;
    std::int64_t qpcFrequency_;
    NameResolver resolver_;
    FrameSink sink_;
    std::vector<std::wstring> excludedNames_;
    std::vector<std::wstring> excludedPrefixes_;
    std::function<bool(std::uint32_t)> excludePredicate_;
    std::vector<std::uint32_t> excludedPids_;

    std::array<ProcessSlot, kMaxProcesses> slots_{};
    ProcessSlot* target_ = nullptr;
    bool targetForeground_ = false;
    bool targetJustChanged_ = false;
    std::uint64_t targetFrames_ = 0;
    std::uint64_t stutterTotal_ = 0;
    double stutterBaselineMs_ = 0.0;
    float lastFrameTimeMs_ = 0.0f;

    std::vector<WindowEntry> window_;
    std::size_t windowHead_ = 0;   // index of the oldest entry
    std::size_t windowCount_ = 0;
    std::vector<float> scratch_;
};

}  // namespace zelora::telemetry
