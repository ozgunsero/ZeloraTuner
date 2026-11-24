// =====================================================================================
//  Zelora Tuner - native metric catalog
//  Mirror of ZeloraTuner.Core.Metrics.MetricCatalog (C#). Names, order, units and default
//  formats must match exactly: layouts reference metrics by name, and the managed test
//  suite compares both catalogs through `ZeloraTuner.Overlay.exe --dump-catalog`.
// =====================================================================================
#pragma once

#include <ZeloraSharedMemory.h>

#include <cstddef>
#include <cstdint>
#include <span>
#include <string_view>

namespace zelora::overlay {

enum class MetricId : std::uint8_t {
    FpsInstant,
    FpsAverage,
    FpsLow1,
    FpsLow01,
    FrameTime,
    FrameTimeAvg,
    FrameTimeP99,
    FrameTimeP999,
    PresentApi,
    StuttersWindow,
    CpuLoad,
    CpuMaxCoreLoad,
    CpuClockAvg,
    CpuClockMax,
    CpuPackageTemp,
    CpuMaxCoreTemp,
    CpuPackagePower,
    GpuLoad,
    GpuCoreClock,
    GpuMemClock,
    GpuTemp,
    GpuHotspot,
    GpuMemJunction,
    GpuPower,
    GpuPowerLimitPct,
    GpuFanRpm,
    GpuFanPct,
    GpuVramUsed,
    GpuVramPct,
    GpuMemControllerLoad,
    MemUsed,
    MemLoad,
    MemPageFaults,
    MemHardFaults,
    DiskRead,
    DiskWrite,
    DiskActive,
    NetPing,
    NetJitter,
    NetLoss,
    NetDown,
    NetUp,
    Count
};

inline constexpr std::size_t kMetricCount = static_cast<std::size_t>(MetricId::Count);

using MetricGetter = float (*)(const ipc::TelemetrySnapshot&) noexcept;

struct MetricDefinition {
    MetricId id;
    std::string_view name;            // JSON / C# enum name
    std::wstring_view unit;
    std::wstring_view defaultFormat;  // .NET custom numeric format
    std::wstring_view englishShort;   // fallback overlay label (resx neutral "MetricShort_<name>")
    MetricGetter getter;
};

std::span<const MetricDefinition> AllMetrics() noexcept;
const MetricDefinition& GetMetric(MetricId id) noexcept;
bool TryParseMetric(std::string_view name, MetricId& out) noexcept;
float ReadMetric(MetricId id, const ipc::TelemetrySnapshot& snapshot) noexcept;
const ipc::GpuStats& PrimaryGpu(const ipc::TelemetrySnapshot& snapshot) noexcept;

}  // namespace zelora::overlay
