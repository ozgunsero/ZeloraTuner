// =====================================================================================
//  Zelora Pulse - overlay data model
//  Holds what the renderer draws: the latest snapshot, a per-metric sample history for
//  sparklines (2 min at the engine publish rate), the target's frame-time history and the
//  bottleneck estimate. Every buffer is allocated once; updates never touch the heap.
// =====================================================================================
#pragma once

#include "Zelora/Overlay/MetricCatalog.h"
#include "Zelora/Overlay/OverlayModel.h"

#include <ZeloraSharedMemory.h>

#include <array>
#include <cstdint>
#include <limits>
#include <span>

namespace zelora::overlay {

struct BottleneckResult {
    BottleneckKind kind = BottleneckKind::NoData;
    float confidence = 0;
    float gpuLoad = kNaNf();
    float cpuMaxCoreLoad = kNaNf();

    static constexpr float kNaNf() noexcept { return std::numeric_limits<float>::quiet_NaN(); }
};

// Port of ZeloraPulse.Core.Analysis.BottleneckAnalyzer (same thresholds and smoothing).
class BottleneckAnalyzer {
public:
    BottleneckResult Evaluate(const ipc::TelemetrySnapshot& s) noexcept;
    void Reset() noexcept;

private:
    float gpu_ = BottleneckResult::kNaNf();
    float cpu_ = BottleneckResult::kNaNf();
};

class TelemetryModel {
public:
    static constexpr std::size_t kHistoryCapacity = 1200;
    static constexpr std::size_t kFrameCapacity = 4096;

    TelemetryModel() noexcept;

    // New engine snapshot (call only when publishCount changed).
    void OnSnapshot(const ipc::TelemetrySnapshot& snapshot, std::uint32_t publishIntervalMs) noexcept;
    // Frame records from the broadcast ring; records of other processes are ignored.
    void OnFrames(std::span<const ipc::FrameRecord> frames) noexcept;
    // Engine gone / stale: values become unavailable, histories are cleared.
    void OnDisconnected() noexcept;

    bool HasData() const noexcept { return hasData_; }
    const ipc::TelemetrySnapshot& Snapshot() const noexcept { return snapshot_; }
    std::uint32_t TargetPid() const noexcept { return hasData_ ? snapshot_.frame.targetPid : 0; }
    float Read(MetricId id) const noexcept;
    const BottleneckResult& Bottleneck() const noexcept { return bottleneck_; }
    double SamplesPerSecond() const noexcept { return samplesPerSecond_; }

    // Most recent samples, oldest first; returns the count written (<= destination size).
    std::size_t CopyHistory(MetricId id, std::span<float> destination) const noexcept;
    std::size_t CopyFrames(std::span<float> frameTimes, std::span<std::uint8_t> stutter) const noexcept;

    // Change counters for redraw decisions: snapshot-driven widgets vs. the frame-time graph.
    std::uint64_t SnapshotVersion() const noexcept { return snapshotVersion_; }
    std::uint64_t FrameVersion() const noexcept { return frameVersion_; }

private:
    void ClearHistories() noexcept;

    ipc::TelemetrySnapshot snapshot_{};
    bool hasData_ = false;
    std::uint32_t historyTargetPid_ = 0;
    double samplesPerSecond_ = 10.0;
    BottleneckAnalyzer analyzer_;
    BottleneckResult bottleneck_;

    std::array<std::array<float, kHistoryCapacity>, kMetricCount> history_{};
    std::size_t historyHead_ = 0;   // next write position
    std::size_t historyCount_ = 0;

    std::array<float, kFrameCapacity> frameTimes_{};
    std::array<std::uint8_t, kFrameCapacity> frameStutter_{};
    std::size_t frameHead_ = 0;
    std::size_t frameCount_ = 0;

    std::uint64_t snapshotVersion_ = 0;
    std::uint64_t frameVersion_ = 0;
    bool initialized_ = false;
};

}  // namespace zelora::overlay
