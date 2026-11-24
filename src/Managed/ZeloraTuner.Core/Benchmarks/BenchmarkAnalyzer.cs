namespace ZeloraTuner.Core.Benchmarks;

/// <summary>One metric of a run-vs-baseline comparison.</summary>
/// <param name="Key">Localization key suffix ("AvgFps", "Low1", ...).</param>
/// <param name="HigherIsBetter">FPS: true, frame times / stutters: false.</param>
public sealed record ComparisonRow(string Key, double Run, double Baseline, bool HigherIsBetter)
{
    /// <summary>Relative change in percent (NaN when the baseline is 0 / unavailable).</summary>
    public double DeltaPercent => Baseline > 0 && Run >= 0 ? (Run - Baseline) / Baseline * 100.0 : double.NaN;

    /// <summary>+1 better, -1 worse, 0 within ±1 % (noise).</summary>
    public int Verdict => double.IsNaN(DeltaPercent) || Math.Abs(DeltaPercent) < 1.0 ? 0 : (DeltaPercent > 0) == HigherIsBetter ? 1 : -1;
}

/// <summary>Min / max envelope of a bucket (for drawing millions of frames at screen resolution).</summary>
public readonly record struct Envelope(float Min, float Max, float Mean);

/// <summary>Pure analysis functions over a run's frame times (no I/O).</summary>
public static class BenchmarkAnalyzer
{
    /// <summary>Frame time (ms) at each percentile 0..100 step <paramref name="step"/> (the "percentile curve").</summary>
    public static double[] PercentileCurve(ReadOnlySpan<float> frameTimes, double step = 1.0)
    {
        if (frameTimes.IsEmpty)
        {
            return [];
        }
        float[] sorted = frameTimes.ToArray();
        Array.Sort(sorted);
        int points = (int)Math.Round(100.0 / step) + 1;
        var curve = new double[points];
        for (int i = 0; i < points; i++)
        {
            double p = Math.Min(100.0, i * step) / 100.0;
            int rank = Math.Clamp((int)Math.Ceiling(p * sorted.Length), 1, sorted.Length) - 1;
            curve[i] = sorted[rank];
        }
        return curve;
    }

    /// <summary>Histogram of frame times in <paramref name="binMs"/> bins from 0 to <paramref name="maxMs"/> (last bin = overflow).</summary>
    public static int[] Histogram(ReadOnlySpan<float> frameTimes, double binMs, double maxMs)
    {
        int bins = Math.Max(1, (int)Math.Ceiling(maxMs / binMs)) + 1;
        var counts = new int[bins];
        foreach (float ft in frameTimes)
        {
            counts[Math.Clamp((int)(ft / binMs), 0, bins - 1)]++;
        }
        return counts;
    }

    /// <summary>Reduces a series to <paramref name="buckets"/> min/max/mean envelopes (NaN samples skipped).</summary>
    public static Envelope[] Downsample(ReadOnlySpan<float> values, int buckets)
    {
        if (values.IsEmpty || buckets <= 0)
        {
            return [];
        }
        buckets = Math.Min(buckets, values.Length);
        var result = new Envelope[buckets];
        for (int b = 0; b < buckets; b++)
        {
            int start = (int)((long)b * values.Length / buckets);
            int end = (int)((long)(b + 1) * values.Length / buckets);
            float min = float.MaxValue;
            float max = float.MinValue;
            double sum = 0;
            int n = 0;
            for (int i = start; i < end; i++)
            {
                float v = values[i];
                if (!float.IsFinite(v))
                {
                    continue;
                }
                min = Math.Min(min, v);
                max = Math.Max(max, v);
                sum += v;
                n++;
            }
            result[b] = n == 0 ? new Envelope(float.NaN, float.NaN, float.NaN) : new Envelope(min, max, (float)(sum / n));
        }
        return result;
    }

    /// <summary>FPS over time: frames per <paramref name="windowMs"/> window, as FPS.</summary>
    public static float[] FpsTimeline(ReadOnlySpan<float> timeMs, double windowMs)
    {
        if (timeMs.IsEmpty)
        {
            return [];
        }
        int windows = Math.Max(1, (int)Math.Ceiling((timeMs[^1] + 1e-3) / windowMs));
        var counts = new int[windows];
        foreach (float t in timeMs)
        {
            counts[Math.Clamp((int)(t / windowMs), 0, windows - 1)]++;
        }
        var fps = new float[windows];
        for (int i = 0; i < windows; i++)
        {
            fps[i] = (float)(counts[i] * 1000.0 / windowMs);
        }
        return fps;
    }

    /// <summary>Indexes of frames flagged as stutters (for markers / the stutter list).</summary>
    public static int[] StutterIndexes(ReadOnlySpan<bool> stutter)
    {
        var list = new List<int>();
        for (int i = 0; i < stutter.Length; i++)
        {
            if (stutter[i])
            {
                list.Add(i);
            }
        }
        return [.. list];
    }

    /// <summary>Metric-by-metric comparison of two runs (sensor rows only when both have the sensor).</summary>
    public static IReadOnlyList<ComparisonRow> Compare(BenchmarkResult run, BenchmarkResult baseline)
    {
        var rows = new List<ComparisonRow>
        {
            new("AvgFps", run.AverageFps, baseline.AverageFps, true),
            new("Low1", run.OnePercentLowFps, baseline.OnePercentLowFps, true),
            new("Low01", run.PointOnePercentLowFps, baseline.PointOnePercentLowFps, true),
            new("FrameTimeAvg", run.FrameTimeAvgMs, baseline.FrameTimeAvgMs, false),
            new("P99", run.FrameTimeP99Ms, baseline.FrameTimeP99Ms, false),
            new("P999", run.FrameTimeP999Ms, baseline.FrameTimeP999Ms, false),
            new("StuttersPerMin", PerMinute(run.Stutters, run.DurationSeconds), PerMinute(baseline.Stutters, baseline.DurationSeconds), false),
        };
        void Sensor(string key, double a, double b, bool higherIsBetter)
        {
            if (a >= 0 && b >= 0)
            {
                rows.Add(new ComparisonRow(key, a, b, higherIsBetter));
            }
        }
        Sensor("GpuLoad", run.GpuLoadAvg, baseline.GpuLoadAvg, true);
        Sensor("CpuLoad", run.CpuLoadAvg, baseline.CpuLoadAvg, false);
        Sensor("GpuTemp", run.GpuTempMax, baseline.GpuTempMax, false);
        Sensor("GpuHotspot", run.GpuHotspotMax, baseline.GpuHotspotMax, false);
        Sensor("GpuPower", run.GpuPowerAvg, baseline.GpuPowerAvg, false);
        return rows;
    }

    public static double PerMinute(int count, double seconds) => seconds > 0 ? count * 60.0 / seconds : 0;
}
