using System.Diagnostics;
using System.Globalization;
using System.Text;
using ZeloraTuner.Core.Metrics;
using ZeloraTuner.Telemetry;
using ZeloraTuner.Telemetry.Interop;

namespace ZeloraTuner.Core.Benchmarks;

/// <summary>Summary written next to the CSV files (benchmarks/&lt;stamp&gt;_&lt;game&gt;.json); input of the Phase 5 analyzer.</summary>
public sealed class BenchmarkResult
{
    public int SchemaVersion { get; set; } = 1;
    public string Game { get; set; } = string.Empty;
    public uint ProcessId { get; set; }
    public string Profile { get; set; } = string.Empty;
    public string Cpu { get; set; } = string.Empty;
    public string Gpu { get; set; } = string.Empty;
    public DateTime StartedUtc { get; set; }
    public double DurationSeconds { get; set; }
    public int Frames { get; set; }
    public double AverageFps { get; set; }
    public double OnePercentLowFps { get; set; }
    public double PointOnePercentLowFps { get; set; }
    public double FrameTimeAvgMs { get; set; }
    public double FrameTimeP99Ms { get; set; }
    public double FrameTimeP999Ms { get; set; }
    public double FrameTimeMinMs { get; set; }
    public double FrameTimeMaxMs { get; set; }
    public int Stutters { get; set; }
    public double CpuLoadAvg { get; set; }
    public double CpuMaxCoreLoadAvg { get; set; }
    public double GpuLoadAvg { get; set; }
    public double GpuTempMax { get; set; }
    public double GpuHotspotMax { get; set; }
    public double CpuTempMax { get; set; }
    public double GpuPowerAvg { get; set; }
    public string FramesCsv { get; set; } = string.Empty;
    public string SensorsCsv { get; set; } = string.Empty;
    /// <summary>Empty, or why the result is incomplete (e.g. no frames: engine without ETW).</summary>
    public string Warning { get; set; } = string.Empty;
}

/// <summary>
/// Records the target game's frames (from the engine's frame ring) and the sensor snapshots
/// between Start and Stop, then writes frames CSV, sensors CSV and a JSON summary. Frame
/// statistics use the engine's definitions (lows = mean of the slowest 1 % / 0.1 % frames).
/// Thread-safe: OnFrames / OnSnapshot run on the telemetry thread, Start / Stop on the UI thread.
/// </summary>
public sealed class BenchmarkRecorder : ISnapshotConsumer, IFrameConsumer
{
    private readonly Lock _lock = new();
    private readonly List<FrameSample> _frames = new(1 << 16);
    private readonly List<SensorSample> _sensors = new(4096);
    private uint _pid;
    private long _startQpc;

    private readonly record struct FrameSample(long PresentQpc, float FrameTimeMs, float PresentApiMs, bool Stutter);

    private readonly record struct SensorSample(long Qpc, float CpuLoad, float CpuMaxCore, float GpuLoad, float GpuTemp, float Hotspot, float CpuTemp, float GpuPower, float VramGb);

    public bool IsRecording { get; private set; }

    public DateTime StartedUtc { get; private set; }

    public string Game { get; private set; } = string.Empty;

    public string Profile { get; private set; } = string.Empty;

    private string _cpuName = string.Empty;
    private string _gpuName = string.Empty;

    public TimeSpan Elapsed => IsRecording ? DateTime.UtcNow - StartedUtc : TimeSpan.Zero;

    public bool Start(uint targetPid, string game, string profile)
    {
        if (targetPid == 0)
        {
            return false;
        }
        lock (_lock)
        {
            _frames.Clear();
            _sensors.Clear();
            _pid = targetPid;
            _startQpc = Stopwatch.GetTimestamp();
            Game = game;
            Profile = profile;
            StartedUtc = DateTime.UtcNow;
            _cpuName = _gpuName = string.Empty;
            IsRecording = true;
        }
        return true;
    }

    public void OnFrames(ReadOnlySpan<FrameRecord> frames)
    {
        lock (_lock)
        {
            if (!IsRecording)
            {
                return;
            }
            foreach (ref readonly FrameRecord f in frames)
            {
                if (f.ProcessId == _pid && (long)f.PresentQpc >= _startQpc && float.IsFinite(f.FrameTimeMs) && f.FrameTimeMs > 0)
                {
                    _frames.Add(new FrameSample((long)f.PresentQpc, f.FrameTimeMs, f.PresentApiMs, (f.Flags & FrameFlags.Stutter) != 0));
                }
            }
        }
    }

    public void OnSnapshot(in TelemetrySnapshot snapshot)
    {
        lock (_lock)
        {
            if (!IsRecording)
            {
                return;
            }
            if (_cpuName.Length == 0)
            {
                _cpuName = snapshot.Cpu.GetName();
                _gpuName = TelemetrySnapshot.GetPrimaryGpu(in snapshot).GetName();
            }
            _sensors.Add(new SensorSample(Stopwatch.GetTimestamp(),
                MetricCatalog.Read(MetricId.CpuLoad, in snapshot), MetricCatalog.Read(MetricId.CpuMaxCoreLoad, in snapshot),
                MetricCatalog.Read(MetricId.GpuLoad, in snapshot), MetricCatalog.Read(MetricId.GpuTemp, in snapshot),
                MetricCatalog.Read(MetricId.GpuHotspot, in snapshot), MetricCatalog.Read(MetricId.CpuPackageTemp, in snapshot),
                MetricCatalog.Read(MetricId.GpuPower, in snapshot), MetricCatalog.Read(MetricId.GpuVramUsed, in snapshot)));
        }
    }

    /// <summary>Stops recording and writes the files into <paramref name="folder"/>. Null when not recording.</summary>
    public BenchmarkResult? Stop(string folder)
    {
        FrameSample[] frames;
        SensorSample[] sensors;
        lock (_lock)
        {
            if (!IsRecording)
            {
                return null;
            }
            IsRecording = false;
            frames = [.. _frames];
            sensors = [.. _sensors];
        }
        var result = new BenchmarkResult
        {
            Game = Game,
            ProcessId = _pid,
            Profile = Profile,
            Cpu = _cpuName,
            Gpu = _gpuName,
            StartedUtc = StartedUtc,
            DurationSeconds = (DateTime.UtcNow - StartedUtc).TotalSeconds,
        };
        Summarize(frames, sensors, result);

        Directory.CreateDirectory(folder);
        string stem = Path.Combine(folder, $"{StartedUtc.ToLocalTime():yyyyMMdd-HHmmss}_{Sanitize(Path.GetFileNameWithoutExtension(Game))}");
        result.FramesCsv = stem + "_frames.csv";
        result.SensorsCsv = stem + "_sensors.csv";
        File.WriteAllText(result.FramesCsv, FramesCsv(frames), Encoding.UTF8);
        File.WriteAllText(result.SensorsCsv, SensorsCsv(sensors), Encoding.UTF8);
        Persistence.JsonStore.Save(stem + ".json", result, Persistence.ZeloraJsonContext.Default.BenchmarkResult);
        return result;
    }

    /// <summary>Frame statistics with the engine's definitions (public for tests).</summary>
    public static void Summarize(ReadOnlySpan<float> frameTimes, int stutters, BenchmarkResult result)
    {
        result.Frames = frameTimes.Length;
        result.Stutters = stutters;
        if (frameTimes.Length == 0)
        {
            result.Warning = "no frames recorded (frame analysis needs the engine running as administrator)";
            return;
        }
        float[] sorted = frameTimes.ToArray();
        Array.Sort(sorted);
        double sum = 0;
        foreach (float ft in sorted)
        {
            sum += ft;
        }
        int n = sorted.Length;
        result.FrameTimeAvgMs = sum / n;
        result.AverageFps = 1000.0 / result.FrameTimeAvgMs;
        result.FrameTimeMinMs = sorted[0];
        result.FrameTimeMaxMs = sorted[^1];
        result.FrameTimeP99Ms = sorted[Math.Clamp((int)Math.Ceiling(0.99 * n), 1, n) - 1];
        result.FrameTimeP999Ms = sorted[Math.Clamp((int)Math.Ceiling(0.999 * n), 1, n) - 1];
        result.OnePercentLowFps = 1000.0 / WorstMean(sorted, Math.Max(1, n / 100));
        result.PointOnePercentLowFps = 1000.0 / WorstMean(sorted, Math.Max(1, n / 1000));
    }

    private static void Summarize(FrameSample[] frames, SensorSample[] sensors, BenchmarkResult result)
    {
        Summarize(frames.Select(f => f.FrameTimeMs).ToArray(), frames.Count(f => f.Stutter), result);
        result.CpuLoadAvg = Average(sensors.Select(s => s.CpuLoad));
        result.CpuMaxCoreLoadAvg = Average(sensors.Select(s => s.CpuMaxCore));
        result.GpuLoadAvg = Average(sensors.Select(s => s.GpuLoad));
        result.GpuPowerAvg = Average(sensors.Select(s => s.GpuPower));
        result.GpuTempMax = Max(sensors.Select(s => s.GpuTemp));
        result.GpuHotspotMax = Max(sensors.Select(s => s.Hotspot));
        result.CpuTempMax = Max(sensors.Select(s => s.CpuTemp));
    }

    private static double WorstMean(float[] sorted, int k)
    {
        double total = 0;
        for (int i = sorted.Length - k; i < sorted.Length; i++)
        {
            total += sorted[i];
        }
        return total / k;
    }

    // Sensor averages / maxima are -1 when the sensor was unavailable for the whole run.
    private static double Average(IEnumerable<float> values)
    {
        float[] finite = [.. values.Where(float.IsFinite)];
        return finite.Length == 0 ? -1 : finite.Average();
    }

    private static double Max(IEnumerable<float> values)
    {
        float[] finite = [.. values.Where(float.IsFinite)];
        return finite.Length == 0 ? -1 : finite.Max();
    }

    private string FramesCsv(FrameSample[] frames)
    {
        var sb = new StringBuilder(frames.Length * 40 + 64);
        sb.AppendLine("Frame,TimeMs,MsBetweenPresents,MsInPresentAPI,Stutter");
        double frequency = Stopwatch.Frequency;
        long origin = frames.Length > 0 ? frames[0].PresentQpc : _startQpc;
        for (int i = 0; i < frames.Length; i++)
        {
            FrameSample f = frames[i];
            sb.Append(i).Append(',')
              .Append(((f.PresentQpc - origin) * 1000.0 / frequency).ToString("0.000", CultureInfo.InvariantCulture)).Append(',')
              .Append(f.FrameTimeMs.ToString("0.000", CultureInfo.InvariantCulture)).Append(',')
              .Append(float.IsFinite(f.PresentApiMs) ? f.PresentApiMs.ToString("0.000", CultureInfo.InvariantCulture) : string.Empty).Append(',')
              .Append(f.Stutter ? '1' : '0').AppendLine();
        }
        return sb.ToString();
    }

    private string SensorsCsv(SensorSample[] sensors)
    {
        var sb = new StringBuilder(sensors.Length * 64 + 128);
        sb.AppendLine("TimeMs,CpuLoadPct,CpuMaxCoreLoadPct,GpuLoadPct,GpuTempC,GpuHotspotC,CpuPackageTempC,GpuPowerW,VramUsedGB");
        double frequency = Stopwatch.Frequency;
        foreach (SensorSample s in sensors)
        {
            sb.Append(((s.Qpc - _startQpc) * 1000.0 / frequency).ToString("0", CultureInfo.InvariantCulture));
            foreach (float v in (ReadOnlySpan<float>)[s.CpuLoad, s.CpuMaxCore, s.GpuLoad, s.GpuTemp, s.Hotspot, s.CpuTemp, s.GpuPower, s.VramGb])
            {
                sb.Append(',');
                if (float.IsFinite(v))
                {
                    sb.Append(v.ToString("0.0", CultureInfo.InvariantCulture));
                }
            }
            sb.AppendLine();
        }
        return sb.ToString();
    }

    private static string Sanitize(string name)
    {
        var sb = new StringBuilder(name.Length);
        foreach (char c in name)
        {
            sb.Append(char.IsLetterOrDigit(c) || c is '-' or '_' ? c : '_');
        }
        return sb.Length == 0 ? "game" : sb.ToString();
    }
}
