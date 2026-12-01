#include "Zelora/Telemetry/FrameAnalyzer.h"

#include "Zelora/Telemetry/Win32Util.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace zelora::telemetry {

using ipc::GraphicsApi;

FrameAnalyzer::FrameAnalyzer(AnalyzerConfig config, std::int64_t qpcFrequency, NameResolver resolver, FrameSink sink)
    : config_(std::move(config)),
      qpcFrequency_(qpcFrequency > 0 ? qpcFrequency : 10'000'000),
      resolver_(std::move(resolver)),
      sink_(std::move(sink)),
      window_(kWindowCapacity),
      scratch_(kWindowCapacity) {}

void FrameAnalyzer::AddExcludedProcessName(std::wstring name) { excludedNames_.push_back(std::move(name)); }
void FrameAnalyzer::AddExcludedProcessPrefix(std::wstring prefix) { excludedPrefixes_.push_back(std::move(prefix)); }
void FrameAnalyzer::AddExcludedPid(std::uint32_t pid) { excludedPids_.push_back(pid); }
void FrameAnalyzer::SetExclusionPredicate(std::function<bool(std::uint32_t)> predicate) { excludePredicate_ = std::move(predicate); }

double FrameAnalyzer::ToMs(std::uint64_t qpcDelta) const noexcept {
    return static_cast<double>(qpcDelta) * 1000.0 / static_cast<double>(qpcFrequency_);
}

std::uint64_t FrameAnalyzer::ToQpc(double ms) const noexcept {
    return static_cast<std::uint64_t>(ms * static_cast<double>(qpcFrequency_) / 1000.0);
}

std::uint64_t FrameAnalyzer::TrackedProcessCount() const noexcept {
    return static_cast<std::uint64_t>(std::count_if(slots_.begin(), slots_.end(), [](const ProcessSlot& s) { return s.used; }));
}

bool FrameAnalyzer::IsExcludedName(const wchar_t* name) const {
    const std::wstring_view view(name);
    for (const std::wstring& excluded : excludedNames_) {
        if (EqualsIgnoreCase(view, excluded)) {
            return true;
        }
    }
    for (const std::wstring& prefix : excludedPrefixes_) {
        if (StartsWithIgnoreCase(view, prefix)) {
            return true;
        }
    }
    return false;
}

FrameAnalyzer::ProcessSlot* FrameAnalyzer::Find(std::uint32_t pid) noexcept {
    for (ProcessSlot& slot : slots_) {
        if (slot.used && slot.pid == pid) {
            return &slot;
        }
    }
    return nullptr;
}

FrameAnalyzer::ProcessSlot* FrameAnalyzer::FindOrCreate(std::uint32_t pid, std::uint64_t qpc) {
    if (ProcessSlot* existing = Find(pid)) {
        return existing;
    }
    ProcessSlot* free = nullptr;
    for (ProcessSlot& slot : slots_) {
        if (!slot.used) {
            free = &slot;
            break;
        }
    }
    if (free == nullptr) {
        // Table full: recycle the least recently seen non-target process.
        for (ProcessSlot& slot : slots_) {
            if (&slot == target_) {
                continue;
            }
            if (free == nullptr || slot.lastSeenQpc < free->lastSeenQpc) {
                free = &slot;
            }
        }
        if (free == nullptr) {
            return nullptr;
        }
    }
    *free = ProcessSlot{};
    free->used = true;
    free->pid = pid;
    free->createdQpc = qpc;
    free->lastSeenQpc = qpc;
    if (resolver_ && !resolver_(pid, free->name, ipc::kNameChars)) {
        free->name[0] = L'\0';
    }
    free->excluded = std::find(excludedPids_.begin(), excludedPids_.end(), pid) != excludedPids_.end() ||
                     (free->name[0] != L'\0' && IsExcludedName(free->name)) ||
                     (excludePredicate_ && excludePredicate_(pid));
    return free;
}

void FrameAnalyzer::OnEvent(const PresentEvent& ev) {
    if (ev.pid <= 4) {
        return;  // Idle / System
    }
    ProcessSlot* slot = FindOrCreate(ev.pid, ev.qpc);
    if (slot == nullptr || slot->excluded) {
        return;
    }
    if (ev.qpc > slot->lastSeenQpc) {
        slot->lastSeenQpc = ev.qpc;
    }

    switch (ev.kind) {
        case PresentEventKind::DxgiPresentStart: OnPresentStart(*slot, ev, GraphicsApi::Dxgi); break;
        case PresentEventKind::DxgiPresentStop: OnPresentStop(*slot, ev, GraphicsApi::Dxgi); break;
        case PresentEventKind::D3D9PresentStart: OnPresentStart(*slot, ev, GraphicsApi::D3D9); break;
        case PresentEventKind::D3D9PresentStop: OnPresentStop(*slot, ev, GraphicsApi::D3D9); break;
        case PresentEventKind::KernelFlip:
        case PresentEventKind::KernelFlipMpo:
        case PresentEventKind::KernelPresent: {
            // Runtime-level events are authoritative; kernel events only count for
            // processes that do not present through DXGI / D3D9 (Vulkan, OpenGL, ...).
            if (slot->lastApiEventQpc != 0 && ev.qpc >= slot->lastApiEventQpc &&
                ev.qpc - slot->lastApiEventQpc < ToQpc(config_.apiDominanceMs)) {
                return;
            }
            if (slot->lastFrameQpc != 0 && ev.qpc >= slot->lastFrameQpc &&
                ev.qpc - slot->lastFrameQpc < ToQpc(config_.kernelCoalesceMs)) {
                return;  // several kernel events of the same present
            }
            OnFrame(*slot, ev.qpc, kNaN, GraphicsApi::KernelPresent);
            break;
        }
    }
}

void FrameAnalyzer::OnPresentStart(ProcessSlot& slot, const PresentEvent& ev, GraphicsApi api) {
    slot.lastApiEventQpc = ev.qpc;
    for (PendingPresent& p : slot.pending) {
        if (p.startQpc != 0 && p.tid == ev.tid) {
            // Previous Present on this thread never reported Stop: count it without API time.
            OnFrame(slot, p.startQpc, kNaN, api);
            p.startQpc = ev.qpc;
            return;
        }
    }
    PendingPresent& p = slot.pending[slot.pendingNext % kMaxPendingPresents];
    if (p.startQpc != 0) {
        OnFrame(slot, p.startQpc, kNaN, api);
    }
    p.tid = ev.tid;
    p.startQpc = ev.qpc;
    slot.pendingNext = (slot.pendingNext + 1) % kMaxPendingPresents;
}

void FrameAnalyzer::OnPresentStop(ProcessSlot& slot, const PresentEvent& ev, GraphicsApi api) {
    slot.lastApiEventQpc = ev.qpc;
    for (PendingPresent& p : slot.pending) {
        if (p.startQpc != 0 && p.tid == ev.tid) {
            const float apiMs = ev.qpc >= p.startQpc ? static_cast<float>(ToMs(ev.qpc - p.startQpc)) : kNaN;
            const std::uint64_t start = p.startQpc;
            p.startQpc = 0;
            OnFrame(slot, start, apiMs, api);
            return;
        }
    }
}

void FrameAnalyzer::OnFrame(ProcessSlot& slot, std::uint64_t qpc, float presentApiMs, GraphicsApi api) {
    if (slot.lastFrameQpc != 0 && qpc <= slot.lastFrameQpc) {
        return;  // out-of-order delivery across CPU buffers
    }
    const std::uint64_t previous = slot.lastFrameQpc;
    slot.lastFrameQpc = qpc;
    slot.api = api;
    ++slot.totalFrames;

    if (slot.rateBucketStartQpc == 0) {
        slot.rateBucketStartQpc = qpc;
    }
    const std::uint64_t bucketAge = qpc - slot.rateBucketStartQpc;
    if (bucketAge >= static_cast<std::uint64_t>(qpcFrequency_)) {
        slot.ratePerSecond = static_cast<float>(slot.rateBucketFrames * static_cast<double>(qpcFrequency_) / bucketAge);
        slot.rateBucketStartQpc = qpc;
        slot.rateBucketFrames = 0;
    }
    ++slot.rateBucketFrames;

    if (&slot == target_ && previous != 0) {
        RecordTargetFrame(slot, qpc, static_cast<float>(ToMs(qpc - previous)), presentApiMs);
    }
}

void FrameAnalyzer::RecordTargetFrame(const ProcessSlot& slot, std::uint64_t qpc, float frameTimeMs, float presentApiMs) {
    if (!(frameTimeMs > 0.0f)) {
        return;
    }
    if (frameTimeMs > config_.targetIdleTimeoutMs) {
        // Paused / minimized / alt-tabbed: a gap, not a frame. Restart the window.
        ResetWindow();
        stutterBaselineMs_ = 0.0;
        return;
    }

    bool stutter = false;
    if (stutterBaselineMs_ > 0.0) {
        stutter = frameTimeMs > stutterBaselineMs_ * config_.stutterRatio &&
                  frameTimeMs - stutterBaselineMs_ > config_.stutterMinDeltaMs;
        // Spikes are clamped so a hitch does not inflate the baseline it is measured against.
        const double clamped = std::min<double>(frameTimeMs, stutterBaselineMs_ * config_.stutterRatio);
        stutterBaselineMs_ += 0.1 * (clamped - stutterBaselineMs_);
    } else {
        stutterBaselineMs_ = frameTimeMs;
    }
    if (stutter) {
        ++stutterTotal_;
    }

    if (windowCount_ == kWindowCapacity) {
        windowHead_ = (windowHead_ + 1) % kWindowCapacity;
        --windowCount_;
    }
    window_[(windowHead_ + windowCount_) % kWindowCapacity] = WindowEntry{qpc, frameTimeMs, presentApiMs, stutter};
    ++windowCount_;
    ++targetFrames_;
    lastFrameTimeMs_ = frameTimeMs;

    if (sink_) {
        std::uint32_t flags = 0;
        if (stutter) flags |= ipc::FrameFlags::Stutter;
        if (targetJustChanged_) flags |= ipc::FrameFlags::TargetChanged;
        if (targetForeground_) flags |= ipc::FrameFlags::ForegroundTarget;
        sink_(ipc::FrameRecord{0, qpc, slot.pid, frameTimeMs, presentApiMs, flags});
    }
    targetJustChanged_ = false;
}

void FrameAnalyzer::ResetWindow() noexcept {
    windowHead_ = 0;
    windowCount_ = 0;
}

void FrameAnalyzer::SetTarget(ProcessSlot* slot, bool foreground) {
    if (slot != target_) {
        target_ = slot;
        ResetWindow();
        targetFrames_ = 0;
        stutterTotal_ = 0;
        stutterBaselineMs_ = 0.0;
        lastFrameTimeMs_ = 0.0f;
        targetJustChanged_ = true;
    }
    targetForeground_ = slot != nullptr && foreground;
}

float FrameAnalyzer::EffectiveRate(const ProcessSlot& slot, std::uint64_t nowQpc) const noexcept {
    if (slot.lastFrameQpc == 0 || nowQpc < slot.lastFrameQpc || nowQpc - slot.lastFrameQpc > static_cast<std::uint64_t>(qpcFrequency_)) {
        return 0.0f;
    }
    float rate = slot.ratePerSecond;
    if (slot.rateBucketStartQpc != 0 && nowQpc > slot.rateBucketStartQpc) {
        const std::uint64_t age = nowQpc - slot.rateBucketStartQpc;
        if (age >= ToQpc(250.0)) {
            rate = std::max(rate, static_cast<float>(slot.rateBucketFrames * static_cast<double>(qpcFrequency_) / age));
        }
    }
    return rate;
}

bool FrameAnalyzer::MatchesForced(const ProcessSlot& slot) const noexcept {
    if (config_.forcedPid != 0) {
        return slot.pid == config_.forcedPid;
    }
    return !config_.forcedProcessName.empty() && EqualsIgnoreCase(slot.name, config_.forcedProcessName);
}

void FrameAnalyzer::Tick(std::uint64_t nowQpc, std::uint32_t foregroundPid) {
    const std::uint64_t expiry = ToQpc(config_.processExpiryMs);
    const std::uint64_t pendingExpiry = ToQpc(1000.0);
    for (ProcessSlot& slot : slots_) {
        if (!slot.used) {
            continue;
        }
        if (nowQpc > slot.lastSeenQpc && nowQpc - slot.lastSeenQpc > expiry) {
            if (&slot == target_) {
                SetTarget(nullptr, false);
            }
            slot = ProcessSlot{};
            continue;
        }
        for (PendingPresent& p : slot.pending) {
            if (p.startQpc != 0 && nowQpc > p.startQpc && nowQpc - p.startQpc > pendingExpiry) {
                p.startQpc = 0;
            }
        }
    }

    const bool forced = config_.forcedPid != 0 || !config_.forcedProcessName.empty();
    if (forced) {
        ProcessSlot* best = nullptr;
        for (ProcessSlot& slot : slots_) {
            if (slot.used && !slot.excluded && MatchesForced(slot) && EffectiveRate(slot, nowQpc) > 0.0f &&
                (best == nullptr || slot.lastFrameQpc > best->lastFrameQpc)) {
                best = &slot;
            }
        }
        if (best != nullptr) {
            SetTarget(best, best->pid == foregroundPid);
        } else if (target_ != nullptr && nowQpc - target_->lastFrameQpc > ToQpc(config_.targetIdleTimeoutMs)) {
            SetTarget(nullptr, false);
        }
        return;
    }

    // 1) The process owning the foreground window wins if it is actively presenting.
    if (ProcessSlot* fg = foregroundPid != 0 ? Find(foregroundPid) : nullptr;
        fg != nullptr && !fg->excluded && EffectiveRate(*fg, nowQpc) >= config_.minTargetFps) {
        SetTarget(fg, true);
        return;
    }
    // 2) Otherwise keep the current target while it keeps presenting (loading screens, overlays).
    if (target_ != nullptr && target_->lastFrameQpc != 0 && nowQpc >= target_->lastFrameQpc &&
        nowQpc - target_->lastFrameQpc <= ToQpc(config_.targetIdleTimeoutMs)) {
        targetForeground_ = target_->pid == foregroundPid;
        return;
    }
    // 3) Fall back to the busiest presenting process.
    ProcessSlot* best = nullptr;
    float bestRate = 0.0f;
    for (ProcessSlot& slot : slots_) {
        if (!slot.used || slot.excluded) {
            continue;
        }
        const float rate = EffectiveRate(slot, nowQpc);
        if (rate >= config_.minTargetFps && rate > bestRate) {
            best = &slot;
            bestRate = rate;
        }
    }
    SetTarget(best, best != nullptr && best->pid == foregroundPid);
}

void FrameAnalyzer::FillStats(std::uint64_t nowQpc, ipc::FrameStats& out) {
    out = ipc::FrameStats{};
    out.instantFps = out.averageFps = out.onePercentLowFps = out.pointOnePercentLowFps = kNaN;
    out.frameTimeMs = out.frameTimeAvgMs = out.frameTimeP99Ms = out.frameTimeP999Ms = kNaN;
    out.frameTimeMinMs = out.frameTimeMaxMs = out.presentApiMs = kNaN;
    out.windowSeconds = 0.0f;
    if (target_ == nullptr) {
        return;
    }

    out.targetPid = target_->pid;
    out.api = target_->api;
    CopyName(out.processName, target_->name);
    out.totalFrames = targetFrames_;
    out.lastPresentQpc = target_->lastFrameQpc;
    out.stutterCountTotal = stutterTotal_;
    out.flags = targetForeground_ ? ipc::FrameFlags::ForegroundTarget : 0u;

    // Evict entries that fell out of the sliding window.
    const std::uint64_t windowQpc = ToQpc(config_.windowSeconds * 1000.0);
    const std::uint64_t cutoff = nowQpc > windowQpc ? nowQpc - windowQpc : 0;
    while (windowCount_ > 0 && window_[windowHead_].qpc < cutoff) {
        windowHead_ = (windowHead_ + 1) % kWindowCapacity;
        --windowCount_;
    }
    const std::size_t n = windowCount_;
    out.windowFrameCount = static_cast<std::uint32_t>(n);
    if (n == 0) {
        return;
    }

    double sum = 0.0;
    double apiSum = 0.0;
    std::size_t apiCount = 0;
    float minFt = window_[windowHead_].frameTimeMs;
    float maxFt = minFt;
    std::uint32_t stutters = 0;
    for (std::size_t i = 0; i < n; ++i) {
        const WindowEntry& e = window_[(windowHead_ + i) % kWindowCapacity];
        scratch_[i] = e.frameTimeMs;
        sum += e.frameTimeMs;
        minFt = std::min(minFt, e.frameTimeMs);
        maxFt = std::max(maxFt, e.frameTimeMs);
        if (std::isfinite(e.presentApiMs)) {
            apiSum += e.presentApiMs;
            ++apiCount;
        }
        if (e.stutter) {
            ++stutters;
        }
    }

    const double avgFt = sum / static_cast<double>(n);
    out.frameTimeMs = lastFrameTimeMs_;
    out.frameTimeAvgMs = static_cast<float>(avgFt);
    out.averageFps = static_cast<float>(1000.0 / avgFt);
    out.frameTimeMinMs = minFt;
    out.frameTimeMaxMs = maxFt;
    out.presentApiMs = apiCount > 0 ? static_cast<float>(apiSum / static_cast<double>(apiCount)) : kNaN;
    out.windowSeconds = static_cast<float>(sum / 1000.0);
    out.stutterCountWindow = stutters;

    // Instant FPS over the most recent frames; 0 when the target stalled.
    const std::uint64_t instantQpc = ToQpc(config_.instantWindowMs);
    if (nowQpc > target_->lastFrameQpc && nowQpc - target_->lastFrameQpc > 2 * instantQpc) {
        out.instantFps = 0.0f;
    } else {
        const std::uint64_t instantCutoff = nowQpc > instantQpc ? nowQpc - instantQpc : 0;
        double instantSum = 0.0;
        std::size_t instantCount = 0;
        for (std::size_t i = n; i-- > 0;) {
            const WindowEntry& e = window_[(windowHead_ + i) % kWindowCapacity];
            if (e.qpc < instantCutoff && instantCount > 0) {
                break;
            }
            instantSum += e.frameTimeMs;
            ++instantCount;
        }
        out.instantFps = instantSum > 0.0 ? static_cast<float>(instantCount * 1000.0 / instantSum) : kNaN;
    }

    // Percentiles and lows via partial selection: O(n), no allocation.
    auto first = scratch_.begin();
    auto last = scratch_.begin() + static_cast<std::ptrdiff_t>(n);
    auto percentileIndex = [n](double p) {
        const auto idx = static_cast<std::size_t>(std::ceil(p * static_cast<double>(n)));
        return idx == 0 ? std::size_t{0} : std::min(idx - 1, n - 1);
    };
    const std::size_t i99 = percentileIndex(0.99);
    const std::size_t i999 = std::max(i99, percentileIndex(0.999));
    std::nth_element(first, first + static_cast<std::ptrdiff_t>(i99), last);
    out.frameTimeP99Ms = scratch_[i99];
    std::nth_element(first + static_cast<std::ptrdiff_t>(i99), first + static_cast<std::ptrdiff_t>(i999), last);
    out.frameTimeP999Ms = scratch_[i999];

    auto worstMean = [&](std::size_t k) {
        const auto from = first + static_cast<std::ptrdiff_t>(n - k);
        std::nth_element(first, from, last);
        double s = 0.0;
        for (auto it = from; it != last; ++it) {
            s += *it;
        }
        return s / static_cast<double>(k);
    };
    const std::size_t k1 = std::max<std::size_t>(1, n / 100);
    const std::size_t k01 = std::max<std::size_t>(1, n / 1000);
    out.onePercentLowFps = static_cast<float>(1000.0 / worstMean(k1));
    out.pointOnePercentLowFps = static_cast<float>(1000.0 / worstMean(k01));
}

}  // namespace zelora::telemetry
