using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Core.Persistence;

namespace ZeloraPulse.Core.Layout;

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
        layout.Theme.BackgroundOpacity = Math.Clamp(layout.Theme.BackgroundOpacity, 0, 1);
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

    /// <summary>
    /// Re-flows the widgets into one column (<see cref="LayoutOrientation.Vertical"/>) or into rows
    /// (<see cref="LayoutOrientation.Horizontal"/>) in reading order (top to bottom, then left to right), keeping every
    /// widget's size, and fits the canvas around them. A horizontal row wraps before it gets wider than
    /// <paramref name="maxWidth"/> (default: fits a 1920 px screen), so big layouts become a short multi-row strip.
    /// </summary>
    public static void Arrange(OverlayLayout layout, LayoutOrientation orientation, double padding = 12, double gap = 8, double maxWidth = 1840)
    {
        List<OverlayWidget> ordered = [.. layout.Widgets.OrderBy(w => Math.Round(w.Y / 4)).ThenBy(w => w.X)];
        if (ordered.Count == 0)
        {
            return;
        }
        if (orientation == LayoutOrientation.Vertical)
        {
            double y = padding;
            foreach (OverlayWidget w in ordered)
            {
                w.X = padding;
                w.Y = y;
                y += w.Height + gap;
            }
            layout.Canvas.Width = Math.Clamp(ordered.Max(w => w.Width) + 2 * padding, 64, 3840);
            layout.Canvas.Height = Math.Clamp(y - gap + padding, 32, 2160);
        }
        else
        {
            // split into rows that fit maxWidth, then centre each widget vertically on its row
            var rows = new List<List<OverlayWidget>> { new() };
            double length = padding;
            foreach (OverlayWidget w in ordered)
            {
                if (rows[^1].Count > 0 && length + w.Width + padding > maxWidth)
                {
                    rows.Add([]);
                    length = padding;
                }
                rows[^1].Add(w);
                length += w.Width + gap;
            }
            double y = padding;
            double widest = 0;
            foreach (List<OverlayWidget> row in rows)
            {
                double rowHeight = row.Max(w => w.Height);
                double x = padding;
                foreach (OverlayWidget w in row)
                {
                    w.X = x;
                    w.Y = y + Math.Round((rowHeight - w.Height) / 2);
                    x += w.Width + gap;
                }
                widest = Math.Max(widest, x - gap);
                y += rowHeight + gap;
            }
            layout.Canvas.Width = Math.Clamp(widest + padding, 64, 3840);
            layout.Canvas.Height = Math.Clamp(y - gap + padding, 32, 2160);
        }
        // keep the widgets in reading order so later arranges and keyboard focus follow the same sequence
        for (int i = 0; i < ordered.Count; i++)
        {
            int current = layout.Widgets.IndexOf(ordered[i]);
            if (current != i)
            {
                layout.Widgets.Move(current, i);
            }
        }
    }

    /// <summary>Built-in layouts that existed before 0.7.0 (an upgraded workspace already had the chance to keep them).</summary>
    public static IReadOnlyList<string> LegacyDefaultIds { get; } = ["minimal", "detailed", "benchmark"];

    public static IReadOnlyList<OverlayLayout> CreateDefaults() =>
    [
        Minimal(),
        Detailed(),
        Benchmark(),
        Bar(),
    ];

    /// <summary>Horizontal strip for the top edge of the screen: the key numbers in one row.</summary>
    private static OverlayLayout Bar()
    {
        var l = new OverlayLayout { Id = "bar", Name = "Bar" };
        l.Canvas.Anchor = OverlayAnchor.TopCenter;
        l.Canvas.OffsetX = 0;
        l.Canvas.OffsetY = 8;
        l.Theme.CornerRadius = 8;
        l.Widgets.Add(new TextWidget { Width = 92, Height = 28, Metric = MetricId.FpsInstant, FontSize = 18, Color = "#22C55E" });
        l.Widgets.Add(new TextWidget { Width = 96, Height = 18, Metric = MetricId.FpsLow1, FontSize = 12, Color = "#F97316" });
        l.Widgets.Add(new TextWidget { Width = 104, Height = 18, Metric = MetricId.FrameTime, FontSize = 12 });
        l.Widgets.Add(new FrameTimeGraphWidget { Width = 140, Height = 28, HistoryFrames = 180, ShowReferenceLines = false });
        l.Widgets.Add(new TextWidget { Width = 84, Height = 18, Metric = MetricId.GpuLoad, FontSize = 12 });
        l.Widgets.Add(new TextWidget { Width = 84, Height = 18, Metric = MetricId.GpuTemp, FontSize = 12 });
        l.Widgets.Add(new TextWidget { Width = 84, Height = 18, Metric = MetricId.CpuLoad, FontSize = 12 });
        l.Widgets.Add(new TextWidget { Width = 92, Height = 18, Metric = MetricId.CpuPackageTemp, FontSize = 12 });
        l.Widgets.Add(new TextWidget { Width = 96, Height = 18, Metric = MetricId.MemUsed, FontSize = 12 });
        for (int i = 0; i < l.Widgets.Count; i++)
        {
            l.Widgets[i].X = i;   // reading order for Arrange
        }
        Arrange(l, LayoutOrientation.Horizontal, padding: 8, gap: 12);
        return l;
    }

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
