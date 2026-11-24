using System.Globalization;
using System.Text;
using ZeloraTuner.Core.Persistence;

namespace ZeloraTuner.Core.Benchmarks;

/// <summary>A recorded run as listed in the library (summary only, cheap to enumerate).</summary>
public sealed record BenchmarkRunInfo(string Id, string JsonPath, BenchmarkResult Summary)
{
    public string Title => $"{Summary.Game} · {Summary.StartedUtc.ToLocalTime():yyyy-MM-dd HH:mm}";
}

/// <summary>Sensor time series of a run (NaN = sample unavailable).</summary>
public sealed class SensorSeries
{
    public required string Key { get; init; }
    public required float[] TimeMs { get; init; }
    public required float[] Values { get; init; }
}

/// <summary>A fully loaded run: frame times + sensors.</summary>
public sealed class BenchmarkRun
{
    public required BenchmarkRunInfo Info { get; init; }
    /// <summary>Time of each frame since the first one (ms).</summary>
    public required float[] TimeMs { get; init; }
    public required float[] FrameTimeMs { get; init; }
    public required bool[] Stutter { get; init; }
    public required IReadOnlyList<SensorSeries> Sensors { get; init; }
}

/// <summary>
/// Reads and writes the benchmark folder (format written by <see cref="BenchmarkRecorder"/>):
/// &lt;stem&gt;.json summary, &lt;stem&gt;_frames.csv, &lt;stem&gt;_sensors.csv. Also imports PresentMon
/// captures (1.x "MsBetweenPresents" and 2.x "FrameTime" columns).
/// </summary>
public static class BenchmarkLibrary
{
    public static readonly string[] SensorColumns =
        ["CpuLoadPct", "CpuMaxCoreLoadPct", "GpuLoadPct", "GpuTempC", "GpuHotspotC", "CpuPackageTempC", "GpuPowerW", "VramUsedGB"];

    public static IReadOnlyList<BenchmarkRunInfo> List(string folder)
    {
        if (!Directory.Exists(folder))
        {
            return [];
        }
        var runs = new List<BenchmarkRunInfo>();
        foreach (string json in Directory.EnumerateFiles(folder, "*.json"))
        {
            BenchmarkResult? summary = JsonStore.TryLoad(json, ZeloraJsonContext.Default.BenchmarkResult, out _);
            if (summary is not null && summary.SchemaVersion >= 1)
            {
                runs.Add(new BenchmarkRunInfo(Path.GetFileNameWithoutExtension(json), json, summary));
            }
        }
        return [.. runs.OrderByDescending(r => r.Summary.StartedUtc)];
    }

    public static BenchmarkRun Load(BenchmarkRunInfo info)
    {
        string folder = Path.GetDirectoryName(info.JsonPath) ?? string.Empty;
        string framesCsv = Resolve(info.Summary.FramesCsv, folder, info.Id + "_frames.csv");
        string sensorsCsv = Resolve(info.Summary.SensorsCsv, folder, info.Id + "_sensors.csv");
        var time = new List<float>();
        var ft = new List<float>();
        var stutter = new List<bool>();
        if (File.Exists(framesCsv))
        {
            using var reader = new StreamReader(framesCsv);
            Dictionary<string, int> columns = Header(reader.ReadLine());
            int timeCol = columns.GetValueOrDefault("TimeMs", -1);
            int ftCol = columns.GetValueOrDefault("MsBetweenPresents", -1);
            int stutterCol = columns.GetValueOrDefault("Stutter", -1);
            for (string? line = reader.ReadLine(); line is not null; line = reader.ReadLine())
            {
                string[] cells = line.Split(',');
                if (ftCol < 0 || ftCol >= cells.Length || !TryFloat(cells[ftCol], out float frame))
                {
                    continue;
                }
                ft.Add(frame);
                time.Add(timeCol >= 0 && timeCol < cells.Length && TryFloat(cells[timeCol], out float t) ? t : (time.Count == 0 ? 0 : time[^1] + frame));
                stutter.Add(stutterCol >= 0 && stutterCol < cells.Length && cells[stutterCol].Trim() == "1");
            }
        }
        var sensors = new List<SensorSeries>();
        if (File.Exists(sensorsCsv))
        {
            string[] lines = File.ReadAllLines(sensorsCsv);
            Dictionary<string, int> columns = Header(lines.Length > 0 ? lines[0] : null);
            int timeCol = columns.GetValueOrDefault("TimeMs", -1);
            var times = new float[Math.Max(0, lines.Length - 1)];
            for (int i = 1; i < lines.Length; i++)
            {
                string[] cells = lines[i].Split(',');
                times[i - 1] = timeCol >= 0 && timeCol < cells.Length && TryFloat(cells[timeCol], out float t) ? t : float.NaN;
            }
            foreach (string key in SensorColumns)
            {
                if (!columns.TryGetValue(key, out int col))
                {
                    continue;
                }
                var values = new float[times.Length];
                bool any = false;
                for (int i = 1; i < lines.Length; i++)
                {
                    string[] cells = lines[i].Split(',');
                    values[i - 1] = col < cells.Length && TryFloat(cells[col], out float v) ? v : float.NaN;
                    any |= float.IsFinite(values[i - 1]);
                }
                if (any)
                {
                    sensors.Add(new SensorSeries { Key = key, TimeMs = times, Values = values });
                }
            }
        }
        return new BenchmarkRun { Info = info, TimeMs = [.. time], FrameTimeMs = [.. ft], Stutter = [.. stutter], Sensors = sensors };
    }

    /// <summary>Deletes a run's summary and CSV files.</summary>
    public static void Delete(BenchmarkRunInfo info)
    {
        string folder = Path.GetDirectoryName(info.JsonPath) ?? string.Empty;
        foreach (string path in new[]
                 {
                     info.JsonPath, Resolve(info.Summary.FramesCsv, folder, info.Id + "_frames.csv"),
                     Resolve(info.Summary.SensorsCsv, folder, info.Id + "_sensors.csv"),
                 })
        {
            if (File.Exists(path) && IsInside(path, folder))
            {
                File.Delete(path);
            }
        }
    }

    /// <summary>
    /// Imports a PresentMon CSV (the application with the most frames) into the library.
    /// Throws <see cref="InvalidDataException"/> when no frame-time column is found.
    /// </summary>
    public static BenchmarkRunInfo ImportPresentMon(string csvPath, string folder)
    {
        using var reader = new StreamReader(csvPath);
        Dictionary<string, int> columns = Header(reader.ReadLine());
        int ftCol = FirstColumn(columns, "MsBetweenPresents", "msBetweenPresents", "FrameTime", "MsBetweenDisplayChange");
        if (ftCol < 0)
        {
            throw new InvalidDataException("no MsBetweenPresents / FrameTime column");
        }
        int appCol = FirstColumn(columns, "Application", "ProcessName");
        int pidCol = FirstColumn(columns, "ProcessID", "ProcessId");
        int timeCol = FirstColumn(columns, "TimeInSeconds", "CPUStartTime");
        bool timeInMs = columns.ContainsKey("CPUStartTime") && !columns.ContainsKey("TimeInSeconds");
        int apiCol = FirstColumn(columns, "MsInPresentAPI", "CPUBusy");

        var perApp = new Dictionary<string, List<(double Time, float Ft, float Api)>>(StringComparer.OrdinalIgnoreCase);
        var pids = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
        for (string? line = reader.ReadLine(); line is not null; line = reader.ReadLine())
        {
            string[] cells = SplitCsv(line);
            if (ftCol >= cells.Length || !TryFloat(cells[ftCol], out float ft) || ft <= 0)
            {
                continue;
            }
            string app = appCol >= 0 && appCol < cells.Length ? cells[appCol] : "game.exe";
            if (!perApp.TryGetValue(app, out var list))
            {
                perApp[app] = list = [];
                if (pidCol >= 0 && pidCol < cells.Length && uint.TryParse(cells[pidCol], CultureInfo.InvariantCulture, out uint pid))
                {
                    pids[app] = pid;
                }
            }
            double time = timeCol >= 0 && timeCol < cells.Length && double.TryParse(cells[timeCol], NumberStyles.Float, CultureInfo.InvariantCulture, out double t)
                ? (timeInMs ? t : t * 1000.0)
                : double.NaN;
            float api = apiCol >= 0 && apiCol < cells.Length && TryFloat(cells[apiCol], out float a) ? a : float.NaN;
            list.Add((time, ft, api));
        }
        if (perApp.Count == 0)
        {
            throw new InvalidDataException("no frames");
        }
        KeyValuePair<string, List<(double Time, float Ft, float Api)>> best = perApp.MaxBy(kv => kv.Value.Count);
        string game = best.Key;
        List<(double Time, float Ft, float Api)> frames = best.Value;

        var started = File.GetLastWriteTimeUtc(csvPath);
        double origin = double.IsFinite(frames[0].Time) ? frames[0].Time : 0;
        double running = 0;
        var csv = new StringBuilder(frames.Count * 40);
        csv.AppendLine("Frame,TimeMs,MsBetweenPresents,MsInPresentAPI,Stutter");
        float baseline = 0;
        int stutters = 0;
        var times = new float[frames.Count];
        for (int i = 0; i < frames.Count; i++)
        {
            (double time, float ft, float api) = frames[i];
            running = double.IsFinite(time) ? time - origin : running + (i == 0 ? 0 : ft);
            // Same stutter rule as the engine: > 2x rolling baseline and > baseline + 4 ms.
            bool stutter = baseline > 0 && ft > 2 * baseline && ft > baseline + 4;
            baseline = baseline <= 0 ? ft : baseline + 0.05f * (Math.Min(ft, baseline * 1.5f) - baseline);
            stutters += stutter ? 1 : 0;
            times[i] = ft;
            csv.Append(i).Append(',').Append(running.ToString("0.000", CultureInfo.InvariantCulture)).Append(',')
               .Append(ft.ToString("0.000", CultureInfo.InvariantCulture)).Append(',')
               .Append(float.IsFinite(api) ? api.ToString("0.000", CultureInfo.InvariantCulture) : string.Empty).Append(',')
               .Append(stutter ? '1' : '0').AppendLine();
        }
        var summary = new BenchmarkResult
        {
            Game = game,
            ProcessId = pids.GetValueOrDefault(game),
            Profile = "PresentMon",
            StartedUtc = started,
            DurationSeconds = running / 1000.0,
            CpuLoadAvg = -1, CpuMaxCoreLoadAvg = -1, GpuLoadAvg = -1, GpuTempMax = -1, GpuHotspotMax = -1, CpuTempMax = -1, GpuPowerAvg = -1,
        };
        BenchmarkRecorder.Summarize(times, stutters, summary);
        Directory.CreateDirectory(folder);
        string stem = Path.Combine(folder, $"{started.ToLocalTime():yyyyMMdd-HHmmss}_{Sanitize(Path.GetFileNameWithoutExtension(game))}_presentmon");
        summary.FramesCsv = stem + "_frames.csv";
        summary.SensorsCsv = string.Empty;
        File.WriteAllText(summary.FramesCsv, csv.ToString(), Encoding.UTF8);
        JsonStore.Save(stem + ".json", summary, ZeloraJsonContext.Default.BenchmarkResult);
        return new BenchmarkRunInfo(Path.GetFileName(stem), stem + ".json", summary);
    }

    /// <summary>All runs as one CSV table (one row per run) for spreadsheets.</summary>
    public static string SummaryTableCsv(IEnumerable<BenchmarkRunInfo> runs)
    {
        var sb = new StringBuilder();
        sb.AppendLine("Game,Profile,StartedUtc,DurationS,Frames,AvgFps,Low1Fps,Low01Fps,FrameTimeAvgMs,P99Ms,P999Ms,Stutters,CpuLoadAvg,GpuLoadAvg,GpuTempMax,GpuHotspotMax,Cpu,Gpu");
        foreach (BenchmarkRunInfo r in runs)
        {
            BenchmarkResult s = r.Summary;
            string F(double v) => v.ToString("0.###", CultureInfo.InvariantCulture);
            sb.AppendJoin(',', Quote(s.Game), Quote(s.Profile), s.StartedUtc.ToString("o", CultureInfo.InvariantCulture), F(s.DurationSeconds), s.Frames,
                F(s.AverageFps), F(s.OnePercentLowFps), F(s.PointOnePercentLowFps), F(s.FrameTimeAvgMs), F(s.FrameTimeP99Ms), F(s.FrameTimeP999Ms),
                s.Stutters, F(s.CpuLoadAvg), F(s.GpuLoadAvg), F(s.GpuTempMax), F(s.GpuHotspotMax), Quote(s.Cpu), Quote(s.Gpu));
            sb.AppendLine();
        }
        return sb.ToString();
    }

    // ------------------------------------------------------------------ helpers -------

    private static string Resolve(string recorded, string folder, string fallbackName)
    {
        // Prefer the file next to the JSON (the folder may have been moved / copied).
        string local = Path.Combine(folder, string.IsNullOrEmpty(recorded) ? fallbackName : Path.GetFileName(recorded));
        return File.Exists(local) || string.IsNullOrEmpty(recorded) ? local : recorded;
    }

    private static bool IsInside(string path, string folder) =>
        Path.GetFullPath(path).StartsWith(Path.GetFullPath(folder).TrimEnd(Path.DirectorySeparatorChar) + Path.DirectorySeparatorChar, StringComparison.OrdinalIgnoreCase);

    private static Dictionary<string, int> Header(string? line)
    {
        var map = new Dictionary<string, int>(StringComparer.OrdinalIgnoreCase);
        if (line is null)
        {
            return map;
        }
        string[] cells = SplitCsv(line);
        for (int i = 0; i < cells.Length; i++)
        {
            map.TryAdd(cells[i].Trim(), i);
        }
        return map;
    }

    private static int FirstColumn(Dictionary<string, int> columns, params string[] names)
    {
        foreach (string n in names)
        {
            if (columns.TryGetValue(n, out int i))
            {
                return i;
            }
        }
        return -1;
    }

    // RFC 4180-ish split (quoted cells, doubled quotes).
    private static string[] SplitCsv(string line)
    {
        if (!line.Contains('"'))
        {
            return line.Split(',');
        }
        var cells = new List<string>();
        var current = new StringBuilder();
        bool quoted = false;
        for (int i = 0; i < line.Length; i++)
        {
            char c = line[i];
            if (quoted)
            {
                if (c == '"' && i + 1 < line.Length && line[i + 1] == '"')
                {
                    current.Append('"');
                    i++;
                }
                else if (c == '"')
                {
                    quoted = false;
                }
                else
                {
                    current.Append(c);
                }
            }
            else if (c == '"')
            {
                quoted = true;
            }
            else if (c == ',')
            {
                cells.Add(current.ToString());
                current.Clear();
            }
            else
            {
                current.Append(c);
            }
        }
        cells.Add(current.ToString());
        return [.. cells];
    }

    private static bool TryFloat(string text, out float value) =>
        float.TryParse(text.Trim(), NumberStyles.Float, CultureInfo.InvariantCulture, out value) && float.IsFinite(value);

    private static string Quote(string s) => "\"" + s.Replace("\"", "\"\"") + "\"";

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
