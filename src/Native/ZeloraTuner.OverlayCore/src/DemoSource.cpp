#include "Zelora/Overlay/DemoSource.h"

#include <cmath>
#include <cwchar>

namespace zelora::overlay {

namespace {

// Small deterministic hash noise in [-1, 1].
float Noise(std::uint64_t n) noexcept {
    n ^= n >> 33;
    n *= 0xff51afd7ed558ccdULL;
    n ^= n >> 33;
    n *= 0xc4ceb9fe1a85ec53ULL;
    n ^= n >> 33;
    return static_cast<float>(static_cast<double>(n & 0xFFFFFF) / static_cast<double>(0xFFFFFF) * 2.0 - 1.0);
}

float Wave(double t, double period, double phase = 0.0) noexcept {
    return static_cast<float>(std::sin((t / period + phase) * 6.283185307179586));
}

// Frame time (ms) of the demo game at time t: ~144 FPS with load waves and a stutter
// every ~3.7 s.
float DemoFrameTime(double t, std::uint64_t index, bool& stutter) noexcept {
    const double cycle = std::fmod(t, 3.7);
    stutter = cycle < 0.008;
    const float base = 6.95f + 0.55f * Wave(t, 9.0) + 0.35f * Wave(t, 2.3, 0.4);
    const float jitter = 0.22f * Noise(index);
    return stutter ? base * 3.2f : base + jitter;
}

void CopyName(wchar_t (&dst)[ipc::kNameChars], const wchar_t* src) noexcept { wcsncpy_s(dst, src, _TRUNCATE); }

}  // namespace

void DemoSource::Snapshot(double t, ipc::TelemetrySnapshot& s) noexcept {
    s = {};
    s.publishCount = ++publishCount_;
    s.unixTimeMs = static_cast<std::int64_t>(t * 1000.0);
    s.gpuCount = 1;
    s.primaryGpuIndex = 0;

    ipc::FrameStats& f = s.frame;
    f.targetPid = kDemoPid;
    f.api = ipc::GraphicsApi::Dxgi;
    CopyName(f.processName, L"ZeloraDemo.exe");
    bool stutter = false;
    const float ft = DemoFrameTime(t, frameIndex_, stutter);
    f.frameTimeMs = ft;
    f.instantFps = 1000.0f / (6.95f + 0.55f * Wave(t, 9.0));
    f.averageFps = 143.2f + 2.0f * Wave(t, 17.0);
    f.onePercentLowFps = 118.0f + 4.0f * Wave(t, 13.0);
    f.pointOnePercentLowFps = 61.0f + 6.0f * Wave(t, 11.0);
    f.frameTimeAvgMs = 1000.0f / f.averageFps;
    f.frameTimeP99Ms = 1000.0f / f.onePercentLowFps;
    f.frameTimeP999Ms = 1000.0f / f.pointOnePercentLowFps;
    f.frameTimeMinMs = 6.1f;
    f.frameTimeMaxMs = 22.4f;
    f.presentApiMs = 0.145f + 0.02f * Wave(t, 5.0);
    f.windowSeconds = 10.0f;
    f.windowFrameCount = 1432;
    f.stutterCountWindow = 3;
    f.stutterCountTotal = static_cast<std::uint64_t>(t / 3.7);
    f.totalFrames = frameIndex_;
    f.flags = ipc::FrameFlags::ForegroundTarget;

    ipc::CpuStats& c = s.cpu;
    CopyName(c.name, L"Demo CPU 8C/16T");
    c.logicalCount = 16;
    c.physicalCount = 8;
    c.totalLoadPct = 38.0f + 6.0f * Wave(t, 7.0);
    c.maxCoreLoadPct = 71.0f + 9.0f * Wave(t, 5.5, 0.2);
    c.maxCoreLoadIndex = 2;
    c.avgEffectiveMhz = 4320.0f + 60.0f * Wave(t, 6.0);
    c.maxEffectiveMhz = 4510.0f;
    c.baseMhz = 3000.0f;
    c.packageTempC = 68.0f + 3.0f * Wave(t, 23.0);
    c.maxCoreTempC = 72.0f + 3.0f * Wave(t, 19.0);
    c.packagePowerW = 74.0f + 8.0f * Wave(t, 8.0);
    for (std::uint32_t i = 0; i < c.logicalCount; ++i) {
        c.cores[i].loadPct = 25.0f + 20.0f * (0.5f + 0.5f * Wave(t, 3.0 + i * 0.37, i * 0.13));
        c.cores[i].effectiveMhz = c.avgEffectiveMhz;
        c.cores[i].tempC = c.maxCoreTempC - 2.0f;
    }

    ipc::GpuStats& g = s.gpus[0];
    CopyName(g.name, L"Demo GPU");
    g.vendorId = 0x10DE;
    g.loadPct = 96.0f + 3.0f * Wave(t, 4.0);
    g.coreClockMhz = 1905.0f + 30.0f * Wave(t, 6.5);
    g.memClockMhz = 9501.0f;
    g.tempC = 71.0f + 2.0f * Wave(t, 21.0);
    g.hotspotC = 83.0f + 3.0f * Wave(t, 21.0, 0.1);
    g.memJunctionC = 88.0f + 2.0f * Wave(t, 25.0);
    g.powerW = 318.0f + 18.0f * Wave(t, 7.5);
    g.powerLimitW = 350.0f;
    g.fanRpm = 1840.0f + 60.0f * Wave(t, 30.0);
    g.fanPct = 58.0f;
    g.vramTotalBytes = 12ULL * 1024 * 1024 * 1024;
    g.vramUsedBytes = static_cast<std::uint64_t>((7.6 + 0.2 * Wave(t, 40.0)) * 1024 * 1024 * 1024);
    g.memControllerLoadPct = 47.0f + 5.0f * Wave(t, 6.0);

    ipc::MemoryStats& m = s.memory;
    m.physTotalBytes = 32ULL * 1024 * 1024 * 1024;
    m.physUsedBytes = static_cast<std::uint64_t>(14.2 * 1024 * 1024 * 1024);
    m.loadPct = 44.0f;
    m.pageFaultsPerSec = 2400.0f + 300.0f * Wave(t, 3.0);
    m.hardFaultsPerSec = 3.0f;

    s.disk.readBytesPerSec = (12.0 + 8.0 * (0.5 + 0.5 * Wave(t, 9.0))) * 1024 * 1024;
    s.disk.writeBytesPerSec = 1.4 * 1024 * 1024;
    s.disk.activeTimePct = 6.0f;

    s.network.rxBytesPerSec = 0.42 * 1024 * 1024;
    s.network.txBytesPerSec = 0.08 * 1024 * 1024;
    s.network.pingMs = 18.0f + 2.0f * Wave(t, 4.5);
    s.network.jitterMs = 1.3f;
    s.network.packetLossPct = 0.0f;
    CopyName(s.network.pingTarget, L"1.1.1.1");
}

std::size_t DemoSource::Frames(double t, std::span<ipc::FrameRecord> out) noexcept {
    std::size_t n = 0;
    while (n < out.size()) {
        bool stutter = false;
        const float ft = DemoFrameTime(frameClock_, frameIndex_, stutter);
        if (frameClock_ + ft / 1000.0 > t) {
            break;
        }
        frameClock_ += ft / 1000.0;
        ipc::FrameRecord& r = out[n++];
        r = {};
        r.sequence = ++frameIndex_;
        r.processId = kDemoPid;
        r.frameTimeMs = ft;
        r.presentApiMs = 0.14f;
        r.flags = ipc::FrameFlags::ForegroundTarget | (stutter ? ipc::FrameFlags::Stutter : 0u);
    }
    if (n == out.size()) {
        frameClock_ = t;  // caller fell far behind: drop the backlog instead of replaying it
    }
    return n;
}

}  // namespace zelora::overlay
