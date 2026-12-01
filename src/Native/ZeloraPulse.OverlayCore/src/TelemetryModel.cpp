#include "Zelora/Overlay/TelemetryModel.h"

#include <algorithm>
#include <cmath>

namespace zelora::overlay {

namespace {
constexpr float kAlpha = 0.2f;  // ~1 s time constant at 10 Hz, same as the hub

float Smooth(float previous, float value) noexcept {
    if (!std::isfinite(value)) {
        return previous;
    }
    return std::isfinite(previous) ? previous + kAlpha * (value - previous) : value;
}
}  // namespace

// ------------------------------------------------------------------ bottleneck -------

void BottleneckAnalyzer::Reset() noexcept { gpu_ = cpu_ = BottleneckResult::kNaNf(); }

BottleneckResult BottleneckAnalyzer::Evaluate(const ipc::TelemetrySnapshot& s) noexcept {
    BottleneckResult r;
    if (s.frame.targetPid == 0 || !std::isfinite(s.frame.averageFps)) {
        Reset();
        return r;
    }
    gpu_ = Smooth(gpu_, PrimaryGpu(s).loadPct);
    cpu_ = Smooth(cpu_, s.cpu.maxCoreLoadPct);
    r.gpuLoad = gpu_;
    r.cpuMaxCoreLoad = cpu_;
    if (!std::isfinite(gpu_) || !std::isfinite(cpu_)) {
        return r;
    }
    if (gpu_ >= 95.0f) {
        r.kind = BottleneckKind::Gpu;
        r.confidence = std::clamp((gpu_ - 90.0f) / 10.0f, 0.5f, 1.0f);
        return r;
    }
    if (cpu_ >= 85.0f && gpu_ < 90.0f) {
        r.kind = BottleneckKind::Cpu;
        r.confidence = std::clamp((cpu_ - 80.0f) / 20.0f + (90.0f - gpu_) / 60.0f, 0.4f, 1.0f);
        return r;
    }
    const float avg = s.frame.frameTimeAvgMs;
    const float p99 = s.frame.frameTimeP99Ms;
    const bool steady = std::isfinite(avg) && std::isfinite(p99) && avg > 0 && p99 / avg < 1.25f;
    if (gpu_ < 80.0f && cpu_ < 80.0f && steady) {
        r.kind = BottleneckKind::FrameLimited;
        r.confidence = std::clamp((80.0f - gpu_) / 40.0f, 0.4f, 1.0f);
        return r;
    }
    r.kind = BottleneckKind::Balanced;
    r.confidence = 0.5f;
    return r;
}

// ------------------------------------------------------------------ model ------------

TelemetryModel::TelemetryModel() noexcept { OnDisconnected(); }

void TelemetryModel::ClearHistories() noexcept {
    historyHead_ = historyCount_ = 0;
    frameHead_ = frameCount_ = 0;
}

void TelemetryModel::OnDisconnected() noexcept {
    if (!hasData_ && initialized_) {
        return;
    }
    initialized_ = true;
    hasData_ = false;
    snapshot_ = {};
    snapshot_.frame.targetPid = 0;
    historyTargetPid_ = 0;
    analyzer_.Reset();
    bottleneck_ = {};
    ClearHistories();
    ++snapshotVersion_;
    ++frameVersion_;
}

void TelemetryModel::OnSnapshot(const ipc::TelemetrySnapshot& snapshot, std::uint32_t publishIntervalMs) noexcept {
    snapshot_ = snapshot;
    hasData_ = true;
    samplesPerSecond_ = 1000.0 / std::max<std::uint32_t>(16, publishIntervalMs == 0 ? 100 : publishIntervalMs);
    if (snapshot.frame.targetPid != historyTargetPid_) {
        // New game: frame history belongs to the previous target.
        historyTargetPid_ = snapshot.frame.targetPid;
        frameHead_ = frameCount_ = 0;
        ++frameVersion_;
    }
    for (std::size_t m = 0; m < kMetricCount; ++m) {
        history_[m][historyHead_] = ReadMetric(static_cast<MetricId>(m), snapshot_);
    }
    historyHead_ = (historyHead_ + 1) % kHistoryCapacity;
    historyCount_ = std::min(historyCount_ + 1, kHistoryCapacity);
    bottleneck_ = analyzer_.Evaluate(snapshot_);
    ++snapshotVersion_;
}

void TelemetryModel::OnFrames(std::span<const ipc::FrameRecord> frames) noexcept {
    const std::uint32_t target = TargetPid();
    bool changed = false;
    for (const ipc::FrameRecord& f : frames) {
        if (target == 0 || f.processId != target) {
            continue;
        }
        if ((f.flags & ipc::FrameFlags::TargetChanged) != 0) {
            frameHead_ = frameCount_ = 0;
        }
        frameTimes_[frameHead_] = f.frameTimeMs;
        frameStutter_[frameHead_] = (f.flags & ipc::FrameFlags::Stutter) != 0 ? 1 : 0;
        frameHead_ = (frameHead_ + 1) % kFrameCapacity;
        frameCount_ = std::min(frameCount_ + 1, kFrameCapacity);
        changed = true;
    }
    if (changed) {
        ++frameVersion_;
    }
}

float TelemetryModel::Read(MetricId id) const noexcept {
    return hasData_ ? ReadMetric(id, snapshot_) : std::numeric_limits<float>::quiet_NaN();
}

std::size_t TelemetryModel::CopyHistory(MetricId id, std::span<float> destination) const noexcept {
    const std::size_t n = std::min(destination.size(), historyCount_);
    const auto& ring = history_[static_cast<std::size_t>(id)];
    std::size_t index = (historyHead_ + kHistoryCapacity - n) % kHistoryCapacity;
    for (std::size_t i = 0; i < n; ++i) {
        destination[i] = ring[index];
        index = (index + 1) % kHistoryCapacity;
    }
    return n;
}

std::size_t TelemetryModel::CopyFrames(std::span<float> frameTimes, std::span<std::uint8_t> stutter) const noexcept {
    const std::size_t n = std::min({frameTimes.size(), stutter.size(), frameCount_});
    std::size_t index = (frameHead_ + kFrameCapacity - n) % kFrameCapacity;
    for (std::size_t i = 0; i < n; ++i) {
        frameTimes[i] = frameTimes_[index];
        stutter[i] = frameStutter_[index];
        index = (index + 1) % kFrameCapacity;
    }
    return n;
}

}  // namespace zelora::overlay
