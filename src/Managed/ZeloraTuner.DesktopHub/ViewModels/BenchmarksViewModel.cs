using System.Collections.ObjectModel;
using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Input;
using System.Windows.Media;
using Microsoft.Win32;
using ZeloraTuner.Core.Alerts;
using ZeloraTuner.Core.Benchmarks;
using ZeloraTuner.Core.Common;
using ZeloraTuner.DesktopHub.Infrastructure;
using ZeloraTuner.DesktopHub.Rendering;
using ZeloraTuner.DesktopHub.Services;
using ZeloraTuner.Localization;

namespace ZeloraTuner.DesktopHub.ViewModels;

public sealed record SummaryItem(string Label, string Value);

public sealed record BaselineChoice(BenchmarkRunInfo? Run, string Title);

public sealed record ComparisonView(string Metric, string Run, string Baseline, string Delta, Brush DeltaBrush);

/// <summary>Benchmark analyzer page: run library, summary, run-vs-baseline comparison and charts.</summary>
public sealed class BenchmarksViewModel : ObservableObject
{
    private static readonly Color RunColor = Color.FromRgb(0xF9, 0x73, 0x16);
    private static readonly Color BaselineColor = Color.FromRgb(0x3B, 0x82, 0xF6);
    private static readonly Color GoodColor = Color.FromRgb(0x22, 0xC5, 0x5E);
    private static readonly Brush BetterBrush = Frozen(GoodColor);
    private static readonly Brush WorseBrush = Frozen(Color.FromRgb(0xEF, 0x44, 0x44));
    private static readonly Brush NeutralBrush = Frozen(Color.FromRgb(0x94, 0xA3, 0xB8));

    private readonly AppServices _services;
    private int _loadGeneration;

    public BenchmarksViewModel(AppServices services)
    {
        _services = services;
        RefreshCommand = new RelayCommand(Refresh);
        ImportCommand = new RelayCommand(Import);
        ExportCommand = new RelayCommand(Export, () => Runs.Count > 0);
        OpenFolderCommand = new RelayCommand(() =>
        {
            Directory.CreateDirectory(Folder);
            Process.Start(new ProcessStartInfo(Folder) { UseShellExecute = true });
        });
        DeleteCommand = new RelayCommand(Delete, () => Selected is not null);
        services.BenchmarkChanged += Refresh;
        Loc.Instance.LanguageChanged += () => _ = LoadAsync();
        Refresh();
    }

    private string Folder => _services.Workspace.Paths.Benchmarks;

    public ObservableCollection<BenchmarkRunInfo> Runs { get; } = [];
    public ObservableCollection<BaselineChoice> BaselineChoices { get; } = [];
    public ObservableCollection<SummaryItem> Summary { get; } = [];
    public ObservableCollection<ComparisonView> Comparison { get; } = [];

    public BenchmarkRunInfo? Selected
    {
        get;
        set
        {
            if (SetProperty(ref field, value))
            {
                RebuildBaselineChoices();
                OnPropertyChanged(nameof(HasSelection));
                _ = LoadAsync();
            }
        }
    }

    public BaselineChoice? Baseline
    {
        get;
        set
        {
            if (SetProperty(ref field, value))
            {
                _ = LoadAsync();
            }
        }
    }

    public bool HasSelection => Selected is not null;
    public bool HasRuns => Runs.Count > 0;
    public bool HasComparison => Comparison.Count > 0;
    public bool IsLoading { get; private set => SetProperty(ref field, value); }
    /// <summary>Why the run is incomplete; null when it is complete.</summary>
    public string? Warning { get; private set => SetProperty(ref field, value); }

    public ChartModel? FrameTimeChart { get; private set => SetProperty(ref field, value); }
    public ChartModel? PercentileChart { get; private set => SetProperty(ref field, value); }
    public ChartModel? HistogramChart { get; private set => SetProperty(ref field, value); }
    public ChartModel? SensorChart { get; private set => SetProperty(ref field, value); }

    public ICommand RefreshCommand { get; }
    public ICommand ImportCommand { get; }
    public ICommand ExportCommand { get; }
    public ICommand OpenFolderCommand { get; }
    public ICommand DeleteCommand { get; }

    public void Refresh()
    {
        string? keep = Selected?.Id;
        Runs.Clear();
        foreach (BenchmarkRunInfo run in BenchmarkLibrary.List(Folder))
        {
            Runs.Add(run);
        }
        OnPropertyChanged(nameof(HasRuns));
        Selected = Runs.FirstOrDefault(r => r.Id == keep) ?? Runs.FirstOrDefault();
    }

    private void RebuildBaselineChoices()
    {
        string? keep = Baseline?.Run?.Id;
        BaselineChoices.Clear();
        BaselineChoices.Add(new BaselineChoice(null, Loc.Get("BenchA_NoBaseline")));
        foreach (BenchmarkRunInfo r in Runs.Where(r => !ReferenceEquals(r, Selected)))
        {
            BaselineChoices.Add(new BaselineChoice(r, r.Title));
        }
        Baseline = BaselineChoices.FirstOrDefault(c => c.Run?.Id == keep) ?? BaselineChoices[0];
    }

    private async Task LoadAsync()
    {
        int generation = ++_loadGeneration;
        BenchmarkRunInfo? info = Selected;
        BenchmarkRunInfo? baselineInfo = Baseline?.Run;
        Summary.Clear();
        Comparison.Clear();
        OnPropertyChanged(nameof(HasComparison));
        if (info is null)
        {
            FrameTimeChart = PercentileChart = HistogramChart = SensorChart = null;
            Warning = null;
            return;
        }
        IsLoading = true;
        (BenchmarkRun run, BenchmarkRun? baseline) = await Task.Run(() => (BenchmarkLibrary.Load(info), baselineInfo is null ? null : BenchmarkLibrary.Load(baselineInfo)));
        if (generation != _loadGeneration)
        {
            return;  // selection changed while loading
        }
        IsLoading = false;
        BuildSummary(run.Info.Summary);
        Warning = string.IsNullOrEmpty(run.Info.Summary.Warning) ? null : run.Info.Summary.Warning;
        if (baseline is not null)
        {
            BuildComparison(run.Info.Summary, baseline.Info.Summary);
        }
        FrameTimeChart = BuildFrameTimeChart(run);
        PercentileChart = BuildPercentileChart(run, baseline);
        HistogramChart = BuildHistogramChart(run, baseline);
        SensorChart = BuildSensorChart(run);
    }

    // ------------------------------------------------------------------ content ------

    private void BuildSummary(BenchmarkResult s)
    {
        var c = Loc.Instance.Culture;
        Summary.Add(new SummaryItem(Loc.Get("BenchA_Metric_AvgFps"), s.AverageFps.ToString("0.0", c)));
        Summary.Add(new SummaryItem(Loc.Get("BenchA_Metric_Low1"), s.OnePercentLowFps.ToString("0.0", c)));
        Summary.Add(new SummaryItem(Loc.Get("BenchA_Metric_Low01"), s.PointOnePercentLowFps.ToString("0.0", c)));
        Summary.Add(new SummaryItem(Loc.Get("BenchA_Metric_P99"), s.FrameTimeP99Ms.ToString("0.00", c) + " ms"));
        Summary.Add(new SummaryItem(Loc.Get("BenchA_Stutters"), s.Stutters.ToString(c)));
        Summary.Add(new SummaryItem(Loc.Get("BenchA_Duration"), s.DurationSeconds.ToString("0", c) + " s · " + s.Frames.ToString("N0", c)));
    }

    private void BuildComparison(BenchmarkResult run, BenchmarkResult baseline)
    {
        var c = Loc.Instance.Culture;
        foreach (ComparisonRow row in BenchmarkAnalyzer.Compare(run, baseline))
        {
            string format = row.Key is "P99" or "P999" or "FrameTimeAvg" ? "0.00" : row.Key.StartsWith("Gpu", StringComparison.Ordinal) || row.Key == "CpuLoad" ? "0" : "0.0";
            string delta = double.IsNaN(row.DeltaPercent) ? "—" : (row.DeltaPercent >= 0 ? "+" : string.Empty) + row.DeltaPercent.ToString("0.0", c) + " %";
            Brush brush = row.Verdict > 0 ? BetterBrush : row.Verdict < 0 ? WorseBrush : NeutralBrush;
            Comparison.Add(new ComparisonView(Loc.Get("BenchA_Metric_" + row.Key), row.Run.ToString(format, c), row.Baseline.ToString(format, c), delta, brush));
        }
        OnPropertyChanged(nameof(HasComparison));
    }

    private static ChartModel BuildFrameTimeChart(BenchmarkRun run)
    {
        var model = new ChartModel { XFormat = "0 s", YFormat = "0.0" };
        int n = run.FrameTimeMs.Length;
        if (n == 0)
        {
            return model;
        }
        const int buckets = 900;
        Envelope[] env = BenchmarkAnalyzer.Downsample(run.FrameTimeMs, buckets);
        var x = new float[env.Length];
        for (int b = 0; b < env.Length; b++)
        {
            int mid = (int)(((long)b * n + (long)(b + 1) * n) / (2L * env.Length));
            x[b] = run.TimeMs[Math.Clamp(mid, 0, n - 1)] / 1000f;
        }
        model.Series.Add(new ChartSeries
        {
            Label = Loc.Get("BenchA_FrameTime"),
            Color = GoodColor,
            X = x,
            Y = [.. env.Select(e => e.Mean)],
            BandMin = [.. env.Select(e => e.Min)],
            BandMax = [.. env.Select(e => e.Max)],
        });
        foreach (int i in BenchmarkAnalyzer.StutterIndexes(run.Stutter).Take(400))
        {
            model.Markers.Add((run.TimeMs[i] / 1000f, run.FrameTimeMs[i]));
        }
        model.ReferenceLines.Add((1000.0 / 60, "60 FPS"));
        model.ReferenceLines.Add((1000.0 / 30, "30 FPS"));
        return model;
    }

    private static ChartModel BuildPercentileChart(BenchmarkRun run, BenchmarkRun? baseline)
    {
        var model = new ChartModel { XFormat = "0'%'", YFormat = "0.0" };
        void Add(BenchmarkRun r, string label, Color color)
        {
            double[] curve = BenchmarkAnalyzer.PercentileCurve(r.FrameTimeMs, 0.1);
            if (curve.Length < 2)
            {
                return;
            }
            int n = curve.Length - 1;  // up to 99.9 %: the single worst frame would flatten the curve
            model.Series.Add(new ChartSeries
            {
                Label = label,
                Color = color,
                X = [.. Enumerable.Range(0, n).Select(i => i * 0.1f)],
                Y = [.. curve.Take(n).Select(v => (float)v)],
            });
        }
        Add(run, run.Info.Summary.Game, RunColor);
        if (baseline is not null)
        {
            Add(baseline, Loc.Get("BenchA_Baseline"), BaselineColor);
        }
        return model;
    }

    private static ChartModel BuildHistogramChart(BenchmarkRun run, BenchmarkRun? baseline)
    {
        var model = new ChartModel { XFormat = "0 ms", YFormat = "0.0'%'" };
        if (run.FrameTimeMs.Length == 0)
        {
            return model;
        }
        double maxMs = Math.Max(20, run.Info.Summary.FrameTimeP999Ms * 1.4);
        const double bin = 0.5;
        (float[] X, float[] Y) Bins(float[] frames)
        {
            int[] counts = BenchmarkAnalyzer.Histogram(frames, bin, maxMs);
            return ([.. Enumerable.Range(0, counts.Length).Select(i => (float)(i * bin))],
                    [.. counts.Select(c => (float)(c * 100.0 / Math.Max(1, frames.Length)))]);
        }
        (float[] rx, float[] ry) = Bins(run.FrameTimeMs);
        model.Series.Add(new ChartSeries { Label = run.Info.Summary.Game, Color = RunColor, X = rx, Y = ry, Style = SeriesStyle.Bars });
        if (baseline is not null && baseline.FrameTimeMs.Length > 0)
        {
            (float[] bx, float[] by) = Bins(baseline.FrameTimeMs);
            model.Series.Add(new ChartSeries { Label = Loc.Get("BenchA_Baseline"), Color = BaselineColor, X = bx, Y = by });
        }
        return model;
    }

    private static ChartModel BuildSensorChart(BenchmarkRun run)
    {
        var model = new ChartModel { XFormat = "0 s", YFormat = "0", YMin = 0, YMax = 105 };
        (string Key, string Label, Color Color)[] wanted =
        [
            ("GpuLoadPct", Loc.Get("MetricShort_GpuLoad") + " %", BaselineColor),
            ("CpuMaxCoreLoadPct", Loc.Get("MetricShort_CpuMaxCoreLoad") + " %", RunColor),
            ("GpuTempC", Loc.Get("MetricShort_GpuTemp"), Color.FromRgb(0xEF, 0x44, 0x44)),
        ];
        foreach ((string key, string label, Color color) in wanted)
        {
            SensorSeries? s = run.Sensors.FirstOrDefault(x => x.Key == key);
            if (s is not null)
            {
                model.Series.Add(new ChartSeries { Label = label, Color = color, X = [.. s.TimeMs.Select(t => t / 1000f)], Y = s.Values });
            }
        }
        return model;
    }

    // ------------------------------------------------------------------ commands -----

    private void Import()
    {
        var dialog = new OpenFileDialog { Filter = Loc.Get("BenchA_CsvFilter"), CheckFileExists = true };
        if (dialog.ShowDialog() != true)
        {
            return;
        }
        try
        {
            BenchmarkRunInfo imported = BenchmarkLibrary.ImportPresentMon(dialog.FileName, Folder);
            Refresh();
            Selected = Runs.FirstOrDefault(r => r.Id == imported.Id) ?? Selected;
            _services.Toasts.Show(Loc.Format("BenchA_Imported", imported.Summary.Game, imported.Summary.Frames));
        }
        catch (Exception ex) when (ex is InvalidDataException or IOException or UnauthorizedAccessException)
        {
            _services.Toasts.Show(Loc.Format("BenchA_ImportFailed", ex.Message), AlertSeverity.Warning);
        }
    }

    private void Export()
    {
        var dialog = new SaveFileDialog { Filter = Loc.Get("BenchA_CsvFilter"), FileName = "zelora-benchmarks.csv" };
        if (dialog.ShowDialog() == true)
        {
            File.WriteAllText(dialog.FileName, BenchmarkLibrary.SummaryTableCsv(Runs), System.Text.Encoding.UTF8);
        }
    }

    private void Delete()
    {
        if (Selected is not { } run ||
            MessageBox.Show(Loc.Format("BenchA_DeleteConfirm", run.Title), Loc.Get("Msg_ConfirmTitle"), MessageBoxButton.YesNo, MessageBoxImage.Question) != MessageBoxResult.Yes)
        {
            return;
        }
        BenchmarkLibrary.Delete(run);
        Selected = null;
        Refresh();
    }

    private static SolidColorBrush Frozen(Color c)
    {
        var b = new SolidColorBrush(c);
        b.Freeze();
        return b;
    }
}
