using ZeloraTuner.Core.Metrics;
using ZeloraTuner.Core.Persistence;

namespace ZeloraTuner.Core.Layout;

public static class LayoutTools
{
    public static OverlayWidget CreateWidget(WidgetKind kind) => kind switch
    {
        WidgetKind.Text => new TextWidget { Width = 140, Height = 22 },
        WidgetKind.ProgressBar => new ProgressBarWidget { Width = 200, Height = 22 },
        WidgetKind.Sparkline => new SparklineWidget { Width = 200, Height = 48 },
        WidgetKind.FrameTimeGraph => new FrameTimeGraphWidget { Width = 320, Height = 72 },
        WidgetKind.Bottleneck => new BottleneckWidget { Width = 200, Height = 40 },
        _ => throw new ArgumentOutOfRangeException(nameof(kind)),
    };

    public static double Snap(double value, double grid) =>
        grid >= 2 ? Math.Round(value / grid) * grid : Math.Round(value);

    /// <summary>Keeps a widget inside the canvas and above its minimum size.</summary>
    public static void Clamp(OverlayWidget w, LayoutCanvas canvas)
    {
        w.Width = Math.Clamp(w.Width, w.MinWidth, Math.Max(w.MinWidth, canvas.Width));
        w.Height = Math.Clamp(w.Height, w.MinHeight, Math.Max(w.MinHeight, canvas.Height));
        w.X = Math.Clamp(w.X, 0, Math.Max(0, canvas.Width - w.Width));
        w.Y = Math.Clamp(w.Y, 0, Math.Max(0, canvas.Height - w.Height));
    }

    public static OverlayLayout Clone(OverlayLayout layout) =>
        JsonStore.Deserialize(JsonStore.Serialize(layout, ZeloraJsonContext.Default.OverlayLayout), ZeloraJsonContext.Default.OverlayLayout)
        ?? throw new InvalidOperationException("Layout clone failed.");

    public static OverlayWidget CloneWidget(OverlayWidget widget)
    {
        var holder = new OverlayLayout { Widgets = [widget] };
        OverlayWidget copy = Clone(holder).Widgets[0];
        copy.Id = Guid.NewGuid().ToString("N")[..8];
        return copy;
    }

    /// <summary>Repairs a loaded layout: schema, unique ids, sane canvas and widget bounds.</summary>
    public static OverlayLayout Normalize(OverlayLayout layout)
    {
        layout.SchemaVersion = OverlayLayout.CurrentSchemaVersion;
        layout.Canvas.Width = Math.Clamp(layout.Canvas.Width, 64, 3840);
        layout.Canvas.Height = Math.Clamp(layout.Canvas.Height, 32, 2160);
        layout.Canvas.GridSize = Math.Clamp(layout.Canvas.GridSize, 1, 64);
        layout.Canvas.Opacity = Math.Clamp(layout.Canvas.Opacity, 0.1, 1.0);
        layout.Canvas.Scale = Math.Clamp(layout.Canvas.Scale, 0.5, 3.0);
        layout.Canvas.RefreshHz = Math.Clamp(layout.Canvas.RefreshHz, 0, 360);
        var ids = new HashSet<string>(StringComparer.Ordinal);
        foreach (OverlayWidget w in layout.Widgets)
        {
            if (string.IsNullOrWhiteSpace(w.Id) || !ids.Add(w.Id))
            {
                w.Id = Guid.NewGuid().ToString("N")[..8];
                ids.Add(w.Id);
            }
            w.FontSize = Math.Clamp(w.FontSize, 6, 96);
            Clamp(w, layout.Canvas);
        }
        return layout;
    }

    public static IReadOnlyList<OverlayLayout> CreateDefaults() =>
    [
        Minimal(),
        Detailed(),
        Benchmark(),
    ];

    private static OverlayLayout Minimal()
    {
        var l = new OverlayLayout { Id = "minimal", Name = "Minimal" };
        l.Canvas.Width = 240;
        l.Canvas.Height = 112;
        l.Widgets.Add(new TextWidget { X = 12, Y = 8, Width = 104, Height = 32, Metric = MetricId.FpsInstant, FontSize = 22, Color = "#22C55E" });
        l.Widgets.Add(new TextWidget { X = 124, Y = 8, Width = 104, Height = 16, Metric = MetricId.FpsLow1, FontSize = 11 });
        l.Widgets.Add(new TextWidget { X = 124, Y = 24, Width = 104, Height = 16, Metric = MetricId.FrameTime, FontSize = 11 });
        l.Widgets.Add(new FrameTimeGraphWidget { X = 12, Y = 48, Width = 216, Height = 52, HistoryFrames = 180, ShowReferenceLines = false });
        return l;
    }

    private static OverlayLayout Detailed()
    {
        var l = new OverlayLayout { Id = "detailed", Name = "Detailed" };
        l.Canvas.Width = 360;
        l.Canvas.Height = 336;
        l.Widgets.Add(new TextWidget { X = 12, Y = 8, Width = 112, Height = 34, Metric = MetricId.FpsInstant, FontSize = 24, Color = "#22C55E" });
        l.Widgets.Add(new TextWidget { X = 128, Y = 8, Width = 108, Height = 16, Metric = MetricId.FpsAverage, FontSize = 11 });
        l.Widgets.Add(new TextWidget { X = 128, Y = 26, Width = 108, Height = 16, Metric = MetricId.FpsLow1, FontSize = 11, Color = "#F97316" });
        l.Widgets.Add(new TextWidget { X = 240, Y = 8, Width = 108, Height = 16, Metric = MetricId.FpsLow01, FontSize = 11, Color = "#F97316" });
        l.Widgets.Add(new TextWidget { X = 240, Y = 26, Width = 108, Height = 16, Metric = MetricId.FrameTime, FontSize = 11 });
        l.Widgets.Add(new FrameTimeGraphWidget { X = 12, Y = 48, Width = 336, Height = 64 });
        l.Widgets.Add(new ProgressBarWidget { X = 12, Y = 120, Width = 336, Height = 20, Metric = MetricId.GpuLoad, Color = "#3B82F6" });
        l.Widgets.Add(new TextWidget { X = 12, Y = 144, Width = 108, Height = 18, Metric = MetricId.GpuTemp });
        l.Widgets.Add(new TextWidget { X = 124, Y = 144, Width = 112, Height = 18, Metric = MetricId.GpuHotspot });
        l.Widgets.Add(new TextWidget { X = 240, Y = 144, Width = 108, Height = 18, Metric = MetricId.GpuPower });
        l.Widgets.Add(new ProgressBarWidget { X = 12, Y = 168, Width = 336, Height = 20, Metric = MetricId.GpuVramPct, Color = "#3B82F6" });
        l.Widgets.Add(new ProgressBarWidget { X = 12, Y = 196, Width = 336, Height = 20, Metric = MetricId.CpuLoad, Color = "#F97316" });
        l.Widgets.Add(new TextWidget { X = 12, Y = 220, Width = 108, Height = 18, Metric = MetricId.CpuPackageTemp });
        l.Widgets.Add(new TextWidget { X = 124, Y = 220, Width = 112, Height = 18, Metric = MetricId.CpuClockMax });
        l.Widgets.Add(new TextWidget { X = 240, Y = 220, Width = 108, Height = 18, Metric = MetricId.MemUsed });
        l.Widgets.Add(new SparklineWidget { X = 12, Y = 244, Width = 220, Height = 40, Metric = MetricId.CpuMaxCoreLoad, Min = 0, Max = 100 });
        l.Widgets.Add(new TextWidget { X = 240, Y = 248, Width = 108, Height = 18, Metric = MetricId.NetPing });
        l.Widgets.Add(new BottleneckWidget { X = 12, Y = 292, Width = 336, Height = 36 });
        return l;
    }

    private static OverlayLayout Benchmark()
    {
        var l = new OverlayLayout { Id = "benchmark", Name = "Benchmark" };
        l.Canvas.Width = 400;
        l.Canvas.Height = 200;
        l.Canvas.Anchor = OverlayAnchor.TopRight;
        l.Widgets.Add(new TextWidget { X = 12, Y = 8, Width = 120, Height = 34, Metric = MetricId.FpsAverage, FontSize = 22, Color = "#22C55E" });
        l.Widgets.Add(new TextWidget { X = 140, Y = 8, Width = 120, Height = 34, Metric = MetricId.FpsLow1, FontSize = 18, Color = "#F97316" });
        l.Widgets.Add(new TextWidget { X = 268, Y = 8, Width = 120, Height = 34, Metric = MetricId.FpsLow01, FontSize = 18, Color = "#F97316" });
        l.Widgets.Add(new FrameTimeGraphWidget { X = 12, Y = 48, Width = 376, Height = 88, HistoryFrames = 480, MaxMs = 0 });
        l.Widgets.Add(new TextWidget { X = 12, Y = 144, Width = 120, Height = 18, Metric = MetricId.FrameTimeP99 });
        l.Widgets.Add(new TextWidget { X = 140, Y = 144, Width = 120, Height = 18, Metric = MetricId.StuttersWindow });
        l.Widgets.Add(new BottleneckWidget { X = 12, Y = 164, Width = 376, Height = 30, ShowDetails = false });
        return l;
    }
}
