#include "Zelora/Overlay/MetricCatalog.h"

#include <array>
#include <cmath>
#include <limits>

namespace zelora::overlay {

namespace {

constexpr double kBytesPerGb = 1024.0 * 1024.0 * 1024.0;
constexpr double kBytesPerMb = 1024.0 * 1024.0;
constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();

float Ratio(double value, double total) noexcept {
    return total > 0 && std::isfinite(value) ? static_cast<float>(100.0 * value / total) : kNaN;
}

float Bytes(std::uint64_t value, double unit) noexcept {
    return value == 0 ? kNaN : static_cast<float>(static_cast<double>(value) / unit);
}

using S = ipc::TelemetrySnapshot;

// Keep in the exact order of MetricId (checked at compile time below).
constexpr std::array<MetricDefinition, kMetricCount> kDefinitions = {{
    {MetricId::FpsInstant, "FpsInstant", L"FPS", L"0", L"FPS",
     [](const S& s) noexcept { return s.frame.targetPid == 0 ? kNaN : s.frame.instantFps; }},
    {MetricId::FpsAverage, "FpsAverage", L"FPS", L"0.0", L"AVG", [](const S& s) noexcept { return s.frame.averageFps; }},
    {MetricId::FpsLow1, "FpsLow1", L"FPS", L"0.0", L"1%", [](const S& s) noexcept { return s.frame.onePercentLowFps; }},
    {MetricId::FpsLow01, "FpsLow01", L"FPS", L"0.0", L"0.1%", [](const S& s) noexcept { return s.frame.pointOnePercentLowFps; }},
    {MetricId::FrameTime, "FrameTime", L"ms", L"0.00", L"FT", [](const S& s) noexcept { return s.frame.frameTimeMs; }},
    {MetricId::FrameTimeAvg, "FrameTimeAvg", L"ms", L"0.00", L"FT AVG", [](const S& s) noexcept { return s.frame.frameTimeAvgMs; }},
    {MetricId::FrameTimeP99, "FrameTimeP99", L"ms", L"0.00", L"P99", [](const S& s) noexcept { return s.frame.frameTimeP99Ms; }},
    {MetricId::FrameTimeP999, "FrameTimeP999", L"ms", L"0.00", L"P99.9", [](const S& s) noexcept { return s.frame.frameTimeP999Ms; }},
    {MetricId::PresentApi, "PresentApi", L"ms", L"0.000", L"API", [](const S& s) noexcept { return s.frame.presentApiMs; }},
    {MetricId::StuttersWindow, "StuttersWindow", L"", L"0", L"STUTTER",
     [](const S& s) noexcept { return s.frame.targetPid == 0 ? kNaN : static_cast<float>(s.frame.stutterCountWindow); }},
    {MetricId::CpuLoad, "CpuLoad", L"%", L"0", L"CPU", [](const S& s) noexcept { return s.cpu.totalLoadPct; }},
    {MetricId::CpuMaxCoreLoad, "CpuMaxCoreLoad", L"%", L"0", L"CPU MAX", [](const S& s) noexcept { return s.cpu.maxCoreLoadPct; }},
    {MetricId::CpuClockAvg, "CpuClockAvg", L"MHz", L"0", L"CPU MHz", [](const S& s) noexcept { return s.cpu.avgEffectiveMhz; }},
    {MetricId::CpuClockMax, "CpuClockMax", L"MHz", L"0", L"CPU MHz", [](const S& s) noexcept { return s.cpu.maxEffectiveMhz; }},
    {MetricId::CpuPackageTemp, "CpuPackageTemp", L"°C", L"0", L"CPU °C", [](const S& s) noexcept { return s.cpu.packageTempC; }},
    {MetricId::CpuMaxCoreTemp, "CpuMaxCoreTemp", L"°C", L"0", L"CORE °C", [](const S& s) noexcept { return s.cpu.maxCoreTempC; }},
    {MetricId::CpuPackagePower, "CpuPackagePower", L"W", L"0.0", L"CPU W", [](const S& s) noexcept { return s.cpu.packagePowerW; }},
    {MetricId::GpuLoad, "GpuLoad", L"%", L"0", L"GPU", [](const S& s) noexcept { return PrimaryGpu(s).loadPct; }},
    {MetricId::GpuCoreClock, "GpuCoreClock", L"MHz", L"0", L"GPU MHz", [](const S& s) noexcept { return PrimaryGpu(s).coreClockMhz; }},
    {MetricId::GpuMemClock, "GpuMemClock", L"MHz", L"0", L"VRAM MHz", [](const S& s) noexcept { return PrimaryGpu(s).memClockMhz; }},
    {MetricId::GpuTemp, "GpuTemp", L"°C", L"0", L"GPU °C", [](const S& s) noexcept { return PrimaryGpu(s).tempC; }},
    {MetricId::GpuHotspot, "GpuHotspot", L"°C", L"0", L"HOTSPOT", [](const S& s) noexcept { return PrimaryGpu(s).hotspotC; }},
    {MetricId::GpuMemJunction, "GpuMemJunction", L"°C", L"0", L"VRAM °C", [](const S& s) noexcept { return PrimaryGpu(s).memJunctionC; }},
    {MetricId::GpuPower, "GpuPower", L"W", L"0", L"GPU W", [](const S& s) noexcept { return PrimaryGpu(s).powerW; }},
    {MetricId::GpuPowerLimitPct, "GpuPowerLimitPct", L"%", L"0", L"PWR %",
     [](const S& s) noexcept { return Ratio(PrimaryGpu(s).powerW, PrimaryGpu(s).powerLimitW); }},
    {MetricId::GpuFanRpm, "GpuFanRpm", L"RPM", L"0", L"FAN", [](const S& s) noexcept { return PrimaryGpu(s).fanRpm; }},
    {MetricId::GpuFanPct, "GpuFanPct", L"%", L"0", L"FAN %", [](const S& s) noexcept { return PrimaryGpu(s).fanPct; }},
    {MetricId::GpuVramUsed, "GpuVramUsed", L"GB", L"0.0", L"VRAM",
     [](const S& s) noexcept { return Bytes(PrimaryGpu(s).vramUsedBytes, kBytesPerGb); }},
    {MetricId::GpuVramPct, "GpuVramPct", L"%", L"0", L"VRAM %",
     [](const S& s) noexcept {
         return Ratio(static_cast<double>(PrimaryGpu(s).vramUsedBytes), static_cast<double>(PrimaryGpu(s).vramTotalBytes));
     }},
    {MetricId::GpuMemControllerLoad, "GpuMemControllerLoad", L"%", L"0", L"MC %",
     [](const S& s) noexcept { return PrimaryGpu(s).memControllerLoadPct; }},
    {MetricId::MemUsed, "MemUsed", L"GB", L"0.0", L"RAM", [](const S& s) noexcept { return Bytes(s.memory.physUsedBytes, kBytesPerGb); }},
    {MetricId::MemLoad, "MemLoad", L"%", L"0", L"RAM %", [](const S& s) noexcept { return s.memory.loadPct; }},
    {MetricId::MemPageFaults, "MemPageFaults", L"/s", L"0", L"PF", [](const S& s) noexcept { return s.memory.pageFaultsPerSec; }},
    {MetricId::MemHardFaults, "MemHardFaults", L"/s", L"0", L"HPF", [](const S& s) noexcept { return s.memory.hardFaultsPerSec; }},
    {MetricId::DiskRead, "DiskRead", L"MB/s", L"0.0", L"DISK R",
     [](const S& s) noexcept { return static_cast<float>(s.disk.readBytesPerSec / kBytesPerMb); }},
    {MetricId::DiskWrite, "DiskWrite", L"MB/s", L"0.0", L"DISK W",
     [](const S& s) noexcept { return static_cast<float>(s.disk.writeBytesPerSec / kBytesPerMb); }},
    {MetricId::DiskActive, "DiskActive", L"%", L"0", L"DISK %", [](const S& s) noexcept { return s.disk.activeTimePct; }},
    {MetricId::NetPing, "NetPing", L"ms", L"0", L"PING", [](const S& s) noexcept { return s.network.pingMs; }},
    {MetricId::NetJitter, "NetJitter", L"ms", L"0.0", L"JITTER", [](const S& s) noexcept { return s.network.jitterMs; }},
    {MetricId::NetLoss, "NetLoss", L"%", L"0", L"LOSS", [](const S& s) noexcept { return s.network.packetLossPct; }},
    {MetricId::NetDown, "NetDown", L"MB/s", L"0.00", L"↓",
     [](const S& s) noexcept { return static_cast<float>(s.network.rxBytesPerSec / kBytesPerMb); }},
    {MetricId::NetUp, "NetUp", L"MB/s", L"0.00", L"↑",
     [](const S& s) noexcept { return static_cast<float>(s.network.txBytesPerSec / kBytesPerMb); }},
}};

constexpr bool OrderMatches() {
    for (std::size_t i = 0; i < kDefinitions.size(); ++i) {
        if (static_cast<std::size_t>(kDefinitions[i].id) != i) {
            return false;
        }
    }
    return true;
}
static_assert(OrderMatches(), "kDefinitions must follow the MetricId order.");

}  // namespace

std::span<const MetricDefinition> AllMetrics() noexcept { return kDefinitions; }

const MetricDefinition& GetMetric(MetricId id) noexcept {
    const auto index = static_cast<std::size_t>(id);
    return kDefinitions[index < kDefinitions.size() ? index : 0];
}

bool TryParseMetric(std::string_view name, MetricId& out) noexcept {
    for (const MetricDefinition& def : kDefinitions) {
        if (def.name.size() == name.size()) {
            bool equal = true;
            for (std::size_t i = 0; i < name.size() && equal; ++i) {
                const char a = name[i] >= 'A' && name[i] <= 'Z' ? static_cast<char>(name[i] + 32) : name[i];
                const char b = def.name[i] >= 'A' && def.name[i] <= 'Z' ? static_cast<char>(def.name[i] + 32) : def.name[i];
                equal = a == b;
            }
            if (equal) {
                out = def.id;
                return true;
            }
        }
    }
    return false;
}

float ReadMetric(MetricId id, const ipc::TelemetrySnapshot& snapshot) noexcept { return GetMetric(id).getter(snapshot); }

const ipc::GpuStats& PrimaryGpu(const ipc::TelemetrySnapshot& s) noexcept {
    const std::uint32_t index = s.gpuCount > 0 && s.primaryGpuIndex < ipc::kMaxGpus ? s.primaryGpuIndex : 0;
    return s.gpus[index];
}

}  // namespace zelora::overlay
