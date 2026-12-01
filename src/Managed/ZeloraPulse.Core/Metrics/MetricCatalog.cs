using System.Globalization;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.Core.Metrics;

public enum MetricId
{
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
}

public enum MetricCategory
{
    Frames,
    Cpu,
    Gpu,
    Memory,
    Disk,
    Network,
}

public delegate float MetricGetter(in TelemetrySnapshot snapshot);

/// <param name="LabelKey">Localization key of the display name (resource "Metric_&lt;Id&gt;").</param>
/// <param name="ShortKey">Localization key of the compact overlay label.</param>
public sealed record MetricDefinition(
    MetricId Id,
    MetricCategory Category,
    string Unit,
    string DefaultFormat,
    double DefaultMin,
    double DefaultMax,
    MetricGetter Getter)
{
    public string LabelKey => "Metric_" + Id;
    public string ShortKey => "MetricShort_" + Id;
}

/// <summary>Every metric the overlay, dashboard and alert engine can reference.</summary>
public static class MetricCatalog
{
    private const double BytesPerGb = 1024d * 1024 * 1024;
    private const double BytesPerMb = 1024d * 1024;

    private static readonly MetricDefinition[] Definitions =
    [
        new(MetricId.FpsInstant, MetricCategory.Frames, "FPS", "0", 0, 240, static (in s) => s.Frame.TargetPid == 0 ? float.NaN : s.Frame.InstantFps),
        new(MetricId.FpsAverage, MetricCategory.Frames, "FPS", "0.0", 0, 240, static (in s) => s.Frame.AverageFps),
        new(MetricId.FpsLow1, MetricCategory.Frames, "FPS", "0.0", 0, 240, static (in s) => s.Frame.OnePercentLowFps),
        new(MetricId.FpsLow01, MetricCategory.Frames, "FPS", "0.0", 0, 240, static (in s) => s.Frame.PointOnePercentLowFps),
        new(MetricId.FrameTime, MetricCategory.Frames, "ms", "0.00", 0, 50, static (in s) => s.Frame.FrameTimeMs),
        new(MetricId.FrameTimeAvg, MetricCategory.Frames, "ms", "0.00", 0, 50, static (in s) => s.Frame.FrameTimeAvgMs),
        new(MetricId.FrameTimeP99, MetricCategory.Frames, "ms", "0.00", 0, 50, static (in s) => s.Frame.FrameTimeP99Ms),
        new(MetricId.FrameTimeP999, MetricCategory.Frames, "ms", "0.00", 0, 50, static (in s) => s.Frame.FrameTimeP999Ms),
        new(MetricId.PresentApi, MetricCategory.Frames, "ms", "0.000", 0, 5, static (in s) => s.Frame.PresentApiMs),
        new(MetricId.StuttersWindow, MetricCategory.Frames, "", "0", 0, 50, static (in s) => s.Frame.TargetPid == 0 ? float.NaN : s.Frame.StutterCountWindow),
        new(MetricId.CpuLoad, MetricCategory.Cpu, "%", "0", 0, 100, static (in s) => s.Cpu.TotalLoadPct),
        new(MetricId.CpuMaxCoreLoad, MetricCategory.Cpu, "%", "0", 0, 100, static (in s) => s.Cpu.MaxCoreLoadPct),
        new(MetricId.CpuClockAvg, MetricCategory.Cpu, "MHz", "0", 0, 6000, static (in s) => s.Cpu.AvgEffectiveMhz),
        new(MetricId.CpuClockMax, MetricCategory.Cpu, "MHz", "0", 0, 6000, static (in s) => s.Cpu.MaxEffectiveMhz),
        new(MetricId.CpuPackageTemp, MetricCategory.Cpu, "°C", "0", 20, 105, static (in s) => s.Cpu.PackageTempC),
        new(MetricId.CpuMaxCoreTemp, MetricCategory.Cpu, "°C", "0", 20, 105, static (in s) => s.Cpu.MaxCoreTempC),
        new(MetricId.CpuPackagePower, MetricCategory.Cpu, "W", "0.0", 0, 250, static (in s) => s.Cpu.PackagePowerW),
        new(MetricId.GpuLoad, MetricCategory.Gpu, "%", "0", 0, 100, static (in s) => Gpu(in s).LoadPct),
        new(MetricId.GpuCoreClock, MetricCategory.Gpu, "MHz", "0", 0, 3200, static (in s) => Gpu(in s).CoreClockMhz),
        new(MetricId.GpuMemClock, MetricCategory.Gpu, "MHz", "0", 0, 12000, static (in s) => Gpu(in s).MemClockMhz),
        new(MetricId.GpuTemp, MetricCategory.Gpu, "°C", "0", 20, 100, static (in s) => Gpu(in s).TempC),
        new(MetricId.GpuHotspot, MetricCategory.Gpu, "°C", "0", 20, 110, static (in s) => Gpu(in s).HotspotC),
        new(MetricId.GpuMemJunction, MetricCategory.Gpu, "°C", "0", 20, 110, static (in s) => Gpu(in s).MemJunctionC),
        new(MetricId.GpuPower, MetricCategory.Gpu, "W", "0", 0, 450, static (in s) => Gpu(in s).PowerW),
        new(MetricId.GpuPowerLimitPct, MetricCategory.Gpu, "%", "0", 0, 100, static (in s) => Ratio(Gpu(in s).PowerW, Gpu(in s).PowerLimitW)),
        new(MetricId.GpuFanRpm, MetricCategory.Gpu, "RPM", "0", 0, 3500, static (in s) => Gpu(in s).FanRpm),
        new(MetricId.GpuFanPct, MetricCategory.Gpu, "%", "0", 0, 100, static (in s) => Gpu(in s).FanPct),
        new(MetricId.GpuVramUsed, MetricCategory.Gpu, "GB", "0.0", 0, 24, static (in s) => Bytes(Gpu(in s).VramUsedBytes, BytesPerGb)),
        new(MetricId.GpuVramPct, MetricCategory.Gpu, "%", "0", 0, 100, static (in s) => Ratio(Gpu(in s).VramUsedBytes, Gpu(in s).VramTotalBytes)),
        new(MetricId.GpuMemControllerLoad, MetricCategory.Gpu, "%", "0", 0, 100, static (in s) => Gpu(in s).MemControllerLoadPct),
        new(MetricId.MemUsed, MetricCategory.Memory, "GB", "0.0", 0, 64, static (in s) => Bytes(s.Memory.PhysUsedBytes, BytesPerGb)),
        new(MetricId.MemLoad, MetricCategory.Memory, "%", "0", 0, 100, static (in s) => s.Memory.LoadPct),
        new(MetricId.MemPageFaults, MetricCategory.Memory, "/s", "0", 0, 50000, static (in s) => s.Memory.PageFaultsPerSec),
        new(MetricId.MemHardFaults, MetricCategory.Memory, "/s", "0", 0, 5000, static (in s) => s.Memory.HardFaultsPerSec),
        new(MetricId.DiskRead, MetricCategory.Disk, "MB/s", "0.0", 0, 3000, static (in s) => (float)(s.Disk.ReadBytesPerSec / BytesPerMb)),
        new(MetricId.DiskWrite, MetricCategory.Disk, "MB/s", "0.0", 0, 3000, static (in s) => (float)(s.Disk.WriteBytesPerSec / BytesPerMb)),
        new(MetricId.DiskActive, MetricCategory.Disk, "%", "0", 0, 100, static (in s) => s.Disk.ActiveTimePct),
        new(MetricId.NetPing, MetricCategory.Network, "ms", "0", 0, 200, static (in s) => s.Network.PingMs),
        new(MetricId.NetJitter, MetricCategory.Network, "ms", "0.0", 0, 50, static (in s) => s.Network.JitterMs),
        new(MetricId.NetLoss, MetricCategory.Network, "%", "0", 0, 100, static (in s) => s.Network.PacketLossPct),
        new(MetricId.NetDown, MetricCategory.Network, "MB/s", "0.00", 0, 100, static (in s) => (float)(s.Network.RxBytesPerSec / BytesPerMb)),
        new(MetricId.NetUp, MetricCategory.Network, "MB/s", "0.00", 0, 100, static (in s) => (float)(s.Network.TxBytesPerSec / BytesPerMb)),
    ];

    static MetricCatalog()
    {
        for (int i = 0; i < Definitions.Length; i++)
        {
            if ((int)Definitions[i].Id != i)
            {
                throw new InvalidOperationException($"Metric catalog order mismatch at {i}: {Definitions[i].Id}");
            }
        }
    }

    public static int Count => Definitions.Length;

    public static IReadOnlyList<MetricDefinition> All => Definitions;

    public static MetricDefinition Get(MetricId id) => Definitions[(int)id];

    public static float Read(MetricId id, in TelemetrySnapshot snapshot) => Definitions[(int)id].Getter(in snapshot);

    /// <summary>Formats a value with the metric's number format; "—" when unavailable.</summary>
    public static string Format(float value, string? format, IFormatProvider? culture = null) =>
        float.IsFinite(value) ? value.ToString(string.IsNullOrWhiteSpace(format) ? "0" : format, culture ?? CultureInfo.CurrentCulture) : "—";

    private static ref readonly GpuStats Gpu(in TelemetrySnapshot s) => ref TelemetrySnapshot.GetPrimaryGpu(in s);

    private static float Ratio(double value, double total) =>
        total > 0 && double.IsFinite(value) ? (float)(100.0 * value / total) : float.NaN;

    private static float Bytes(ulong value, double unit) => value == 0 ? float.NaN : (float)(value / unit);
}
