using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.Core.Analysis;

public enum BottleneckKind
{
    NoData,
    Gpu,
    Cpu,
    FrameLimited,
    Balanced,
}

public readonly record struct BottleneckResult(BottleneckKind Kind, float Confidence, float GpuLoad, float CpuMaxCoreLoad);

/// <summary>
/// Heuristic bottleneck classifier on smoothed utilisation:
///   GPU-bound      : GPU load ≥ 95 %
///   CPU-bound      : busiest logical core ≥ 85 % while GPU &lt; 90 % (main/render thread saturated)
///   Frame-limited  : GPU and CPU both &lt; 80 % with a steady frame time (FPS cap / V-Sync)
///   Balanced       : none of the above
/// </summary>
public sealed class BottleneckAnalyzer
{
    private const float Alpha = 0.2f;   // ~1 s time constant at 10 Hz
    private float _gpu = float.NaN;
    private float _cpu = float.NaN;

    public BottleneckResult Evaluate(in TelemetrySnapshot s)
    {
        if (s.Frame.TargetPid == 0 || !float.IsFinite(s.Frame.AverageFps))
        {
            _gpu = _cpu = float.NaN;
            return new BottleneckResult(BottleneckKind.NoData, 0, float.NaN, float.NaN);
        }
        _gpu = Smooth(_gpu, TelemetrySnapshot.GetPrimaryGpu(in s).LoadPct);
        _cpu = Smooth(_cpu, s.Cpu.MaxCoreLoadPct);
        if (!float.IsFinite(_gpu) || !float.IsFinite(_cpu))
        {
            return new BottleneckResult(BottleneckKind.NoData, 0, _gpu, _cpu);
        }

        if (_gpu >= 95f)
        {
            return new BottleneckResult(BottleneckKind.Gpu, Math.Clamp((_gpu - 90f) / 10f, 0.5f, 1f), _gpu, _cpu);
        }
        if (_cpu >= 85f && _gpu < 90f)
        {
            float confidence = Math.Clamp((_cpu - 80f) / 20f + (90f - _gpu) / 60f, 0.4f, 1f);
            return new BottleneckResult(BottleneckKind.Cpu, confidence, _gpu, _cpu);
        }
        float avg = s.Frame.FrameTimeAvgMs;
        float p99 = s.Frame.FrameTimeP99Ms;
        bool steady = float.IsFinite(avg) && float.IsFinite(p99) && avg > 0 && p99 / avg < 1.25f;
        if (_gpu < 80f && _cpu < 80f && steady)
        {
            return new BottleneckResult(BottleneckKind.FrameLimited, Math.Clamp((80f - _gpu) / 40f, 0.4f, 1f), _gpu, _cpu);
        }
        return new BottleneckResult(BottleneckKind.Balanced, 0.5f, _gpu, _cpu);
    }

    private static float Smooth(float previous, float value)
    {
        if (!float.IsFinite(value))
        {
            return previous;
        }
        return float.IsFinite(previous) ? previous + Alpha * (value - previous) : value;
    }
}
