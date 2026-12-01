using System.Globalization;
using System.Runtime.CompilerServices;
using System.Windows;
using System.Windows.Media;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Analysis;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.DesktopHub.Services;
using ZeloraPulse.Localization;

namespace ZeloraPulse.DesktopHub.Rendering;

/// <summary>
/// Draws layout widgets with a DrawingContext. Shared by the layout designer canvas, the
/// dashboard overlay preview and the dashboard graphs, so every surface renders the JSON
/// layout identically (the native overlay of Phase 3 follows the same visual rules).
/// UI thread only; sample buffers are reused between frames.
/// </summary>
internal static class WidgetPainter
{
    private static readonly float[] Samples = new float[4096];
    private static readonly bool[] Flags = new bool[4096];
    private static readonly Dictionary<(string, FontWeight), Typeface> Typefaces = [];
    private static readonly ConditionalWeakTable<FormattedText, Brush> Foregrounds = [];
    private static readonly SolidColorBrush ShadowBrush = Frozen(Color.FromArgb(0x99, 0, 0, 0));

    private sealed record Colors(
        SolidColorBrush Text, SolidColorBrush Muted, SolidColorBrush Accent, SolidColorBrush Good,
        SolidColorBrush Info, SolidColorBrush Warning, SolidColorBrush Critical, SolidColorBrush Panel);

    public static void DrawBackground(DrawingContext dc, LayoutTheme theme, Rect bounds)
    {
        double strength = theme.EffectiveBackground;
        if (strength <= 0)
        {
            return;
        }
        SolidColorBrush background = Faded(BrushCache.Get(theme.Background, BrushCache.WithAlpha(Palette.TextBrush, 0)), strength);
        SolidColorBrush border = Faded(BrushCache.Get(theme.Border, Palette.CardBorderBrush), strength);
        dc.DrawRoundedRectangle(background, BrushCache.Pen(border, 1), bounds, theme.CornerRadius, theme.CornerRadius);
    }

    private static SolidColorBrush Faded(SolidColorBrush brush, double strength) =>
        strength >= 1 ? brush : BrushCache.WithAlpha(brush, (byte)Math.Round(brush.Color.A * strength));

    /// <summary>Text gets a soft shadow when the panel behind it is off or faint (same rule in every renderer).</summary>
    public const double ShadowBelowBackground = 0.35;

    public static void Draw(DrawingContext dc, OverlayWidget widget, LayoutTheme theme, LiveData live, double pixelsPerDip)
    {
        var bounds = new Rect(widget.X, widget.Y, Math.Max(1, widget.Width), Math.Max(1, widget.Height));
        Colors colors = Resolve(theme);
        dc.PushClip(new RectangleGeometry(bounds));
        switch (widget)
        {
            case TextWidget t: DrawText(dc, t, theme, colors, live, bounds, pixelsPerDip); break;
            case ProgressBarWidget p: DrawProgress(dc, p, theme, colors, live, bounds, pixelsPerDip); break;
            case SparklineWidget s: DrawSparkline(dc, s, theme, colors, live, bounds, pixelsPerDip); break;
            case FrameTimeGraphWidget f: DrawFrameGraph(dc, f, theme, colors, live, bounds, pixelsPerDip); break;
            case BottleneckWidget b: DrawBottleneck(dc, b, theme, colors, live, bounds, pixelsPerDip); break;
        }
        dc.Pop();
    }

    // ------------------------------------------------------------------ widgets ---------

    private static void DrawText(DrawingContext dc, TextWidget w, LayoutTheme theme, Colors c, LiveData live, Rect r, double dpi)
    {
        MetricDefinition def = MetricCatalog.Get(w.Metric);
        float value = live.Read(w.Metric);
        SolidColorBrush valueBrush = SeverityBrush(live.SeverityOf(w.Metric), c) ?? BrushCache.Get(w.Color, c.Text);
        string valueText = MetricCatalog.Format(value, w.Format ?? def.DefaultFormat, Loc.Instance.Culture);

        string labelText = LabelOf(w, def);
        FormattedText? label = w.ShowLabel ? Text(labelText, w.FontSize * 0.72, c.Muted, FontWeights.SemiBold, theme, dpi) : null;
        FormattedText val = Text(valueText, w.FontSize, valueBrush, FontWeights.Bold, theme, dpi);
        // "FPS 140 FPS" -> "FPS 140": skip the unit when the caption already says it.
        bool unitInLabel = w.ShowLabel && string.Equals(labelText, def.Unit, StringComparison.OrdinalIgnoreCase);
        FormattedText? unit = w.ShowUnit && !unitInLabel && def.Unit.Length > 0 && float.IsFinite(value)
            ? Text(def.Unit, w.FontSize * 0.62, c.Muted, FontWeights.Normal, theme, dpi)
            : null;

        double gap = w.FontSize * 0.4;
        double total = (label is null ? 0 : label.WidthIncludingTrailingWhitespace + gap) + val.WidthIncludingTrailingWhitespace +
                       (unit is null ? 0 : unit.WidthIncludingTrailingWhitespace + 3);
        double x = w.Align switch
        {
            HorizontalTextAlign.Center => r.X + (r.Width - total) / 2,
            HorizontalTextAlign.Right => r.Right - total - 2,
            _ => r.X + 2,
        };
        double baseline = r.Y + (r.Height - val.Height) / 2 + val.Baseline;
        if (label is not null)
        {
            Put(dc, theme, label, new Point(x, baseline - label.Baseline));
            x += label.WidthIncludingTrailingWhitespace + gap;
        }
        Put(dc, theme, val, new Point(x, baseline - val.Baseline));
        x += val.WidthIncludingTrailingWhitespace + 3;
        if (unit is not null)
        {
            Put(dc, theme, unit, new Point(x, baseline - unit.Baseline));
        }
    }

    private static void DrawProgress(DrawingContext dc, ProgressBarWidget w, LayoutTheme theme, Colors c, LiveData live, Rect r, double dpi)
    {
        MetricDefinition def = MetricCatalog.Get(w.Metric);
        float value = live.Read(w.Metric);
        double radius = Math.Min(r.Height / 2, Math.Max(3, theme.CornerRadius * 0.6));
        dc.DrawRoundedRectangle(Palette.TrackBrush, null, r, radius, radius);
        double span = w.Max - w.Min;
        if (float.IsFinite(value) && span > 0)
        {
            double fraction = Math.Clamp((value - w.Min) / span, 0, 1);
            if (fraction > 0)
            {
                SolidColorBrush bar = SeverityBrush(live.SeverityOf(w.Metric), c) ?? BrushCache.Get(w.Color, c.Accent);
                var fill = new Rect(r.X, r.Y, Math.Max(radius * 2, r.Width * fraction), r.Height);
                dc.DrawRoundedRectangle(BrushCache.WithAlpha(bar, 0xD9), null, fill, radius, radius);
            }
        }
        double fs = Math.Min(w.FontSize, r.Height * 0.72);
        if (w.ShowLabel)
        {
            FormattedText label = Text(LabelOf(w, def), fs * 0.85, c.Text, FontWeights.SemiBold, theme, dpi);
            Put(dc, theme, label, new Point(r.X + 8, r.Y + (r.Height - label.Height) / 2));
        }
        if (w.ShowValue)
        {
            string text = MetricCatalog.Format(value, w.Format ?? def.DefaultFormat, Loc.Instance.Culture);
            if (float.IsFinite(value) && def.Unit.Length > 0)
            {
                text += " " + def.Unit;
            }
            FormattedText val = Text(text, fs, c.Text, FontWeights.Bold, theme, dpi);
            Put(dc, theme, val, new Point(r.Right - val.Width - 8, r.Y + (r.Height - val.Height) / 2));
        }
    }

    private static void DrawSparkline(DrawingContext dc, SparklineWidget w, LayoutTheme theme, Colors c, LiveData live, Rect r, double dpi)
    {
        MetricDefinition def = MetricCatalog.Get(w.Metric);
        double header = 0;
        if (w.ShowLabel || w.ShowValue)
        {
            double fs = w.FontSize * 0.8;
            header = fs * 1.45;
            if (w.ShowLabel)
            {
                Put(dc, theme, Text(LabelOf(w, def), fs, c.Muted, FontWeights.SemiBold, theme, dpi), new Point(r.X + 2, r.Y));
            }
            if (w.ShowValue)
            {
                float current = live.Read(w.Metric);
                string text = MetricCatalog.Format(current, def.DefaultFormat, Loc.Instance.Culture) + (float.IsFinite(current) ? " " + def.Unit : string.Empty);
                FormattedText val = Text(text, fs, SeverityBrush(live.SeverityOf(w.Metric), c) ?? c.Text, FontWeights.Bold, theme, dpi);
                Put(dc, theme, val, new Point(r.Right - val.Width - 2, r.Y));
            }
        }
        var graph = new Rect(r.X, r.Y + header, r.Width, Math.Max(4, r.Height - header));
        int wanted = (int)Math.Clamp(w.HistorySeconds * live.SamplesPerSecond, 2, Samples.Length);
        int n = live.CopyMetricHistory(w.Metric, Samples.AsSpan(0, wanted));
        if (n < 2)
        {
            return;
        }
        (double min, double max) = Range(Samples.AsSpan(0, n), w.Min, w.Max);
        SolidColorBrush line = BrushCache.Get(w.Color, c.Info);
        DrawSeries(dc, Samples.AsSpan(0, n), wanted, graph, min, max, line, w.Fill);
    }

    private static void DrawFrameGraph(DrawingContext dc, FrameTimeGraphWidget w, LayoutTheme theme, Colors c, LiveData live, Rect r, double dpi)
    {
        double header = 0;
        if (w.ShowLabel)
        {
            double fs = w.FontSize * 0.8;
            header = fs * 1.45;
            string label = string.IsNullOrWhiteSpace(w.Label) ? Loc.Get("Metric_FrameTime") : w.Label;
            Put(dc, theme, Text(label, fs, c.Muted, FontWeights.SemiBold, theme, dpi), new Point(r.X + 2, r.Y));
            float ft = live.Read(MetricId.FrameTime);
            string text = MetricCatalog.Format(ft, "0.00", Loc.Instance.Culture) + (float.IsFinite(ft) ? " ms" : string.Empty);
            FormattedText val = Text(text, fs, SeverityBrush(live.SeverityOf(MetricId.FrameTime), c) ?? c.Text, FontWeights.Bold, theme, dpi);
            Put(dc, theme, val, new Point(r.Right - val.Width - 2, r.Y));
        }
        var graph = new Rect(r.X, r.Y + header, r.Width, Math.Max(4, r.Height - header));
        dc.DrawRoundedRectangle(BrushCache.WithAlpha(Palette.TextBrush, 0x0C), null, graph, 4, 4);

        int wanted = Math.Clamp(w.HistoryFrames, 16, Samples.Length);
        int n = live.CopyFrames(Samples.AsSpan(0, wanted), Flags.AsSpan(0, wanted));
        double maxMs = w.MaxMs;
        if (maxMs <= 0)
        {
            float peak = 0;
            for (int i = 0; i < n; i++)
            {
                peak = Math.Max(peak, Samples[i]);
            }
            maxMs = Math.Max(20, peak * 1.15);
        }
        if (w.ShowReferenceLines)
        {
            ReferenceLine(dc, graph, maxMs, 1000.0 / 60, "60", c, theme, dpi);
            ReferenceLine(dc, graph, maxMs, 1000.0 / 30, "30", c, theme, dpi);
        }
        if (n < 2)
        {
            return;
        }
        SolidColorBrush line = BrushCache.Get(w.Color, c.Good);
        DrawSeries(dc, Samples.AsSpan(0, n), wanted, graph, 0, maxMs, line, fill: true);
        if (w.ShowStutters)
        {
            double step = graph.Width / (wanted - 1);
            double x0 = graph.Right - (n - 1) * step;
            for (int i = 0; i < n; i++)
            {
                if (Flags[i])
                {
                    double x = x0 + i * step;
                    double y = graph.Bottom - Math.Clamp(Samples[i] / maxMs, 0, 1) * graph.Height;
                    dc.DrawLine(BrushCache.Pen(c.Warning, 1.5), new Point(x, graph.Bottom), new Point(x, y));
                    dc.DrawEllipse(c.Warning, null, new Point(x, y), 2.2, 2.2);
                }
            }
        }
    }

    private static void DrawBottleneck(DrawingContext dc, BottleneckWidget w, LayoutTheme theme, Colors c, LiveData live, Rect r, double dpi)
    {
        BottleneckResult result = live.Bottleneck;
        SolidColorBrush chip = result.Kind switch
        {
            BottleneckKind.Gpu => c.Info,
            BottleneckKind.Cpu => c.Accent,
            BottleneckKind.FrameLimited or BottleneckKind.Balanced => c.Good,
            _ => c.Muted,
        };
        double fs = w.FontSize;
        double x = r.X + 2;
        if (w.ShowLabel)
        {
            string label = string.IsNullOrWhiteSpace(w.Label) ? Loc.Get("Card_Bottleneck").ToUpper(Loc.Instance.Culture) : w.Label;
            FormattedText caption = Text(label, fs * 0.72, c.Muted, FontWeights.SemiBold, theme, dpi);
            Put(dc, theme, caption, new Point(x, r.Y + (r.Height - caption.Height) / 2));
            x += caption.Width + 8;
        }
        FormattedText kind = Text(Loc.Get("Bottleneck_" + result.Kind), fs * 0.9, c.Text, FontWeights.Bold, theme, dpi);
        double chipHeight = Math.Min(r.Height - 4, kind.Height + 6);
        var chipRect = new Rect(x, r.Y + (r.Height - chipHeight) / 2, kind.Width + 18, chipHeight);
        dc.DrawRoundedRectangle(BrushCache.WithAlpha(chip, 0x4D), BrushCache.Pen(chip, 1), chipRect, chipHeight / 2, chipHeight / 2);
        Put(dc, theme, kind, new Point(chipRect.X + 9, chipRect.Y + (chipHeight - kind.Height) / 2));
        if (w.ShowDetails && result.Kind != BottleneckKind.NoData)
        {
            string details = Loc.Format("Bottleneck_Details",
                MetricCatalog.Format(result.GpuLoad, "0", Loc.Instance.Culture) + "%",
                MetricCatalog.Format(result.CpuMaxCoreLoad, "0", Loc.Instance.Culture) + "%");
            FormattedText d = Text(details, fs * 0.72, c.Muted, FontWeights.Normal, theme, dpi);
            Put(dc, theme, d, new Point(chipRect.Right + 8, r.Y + (r.Height - d.Height) / 2));
        }
    }

    // ------------------------------------------------------------------ helpers ---------

    private static void DrawSeries(DrawingContext dc, ReadOnlySpan<float> values, int slots, Rect area, double min, double max, SolidColorBrush brush, bool fill)
    {
        double range = max - min;
        if (range <= 0)
        {
            range = 1;
        }
        double step = area.Width / Math.Max(1, slots - 1);
        double x0 = area.Right - (values.Length - 1) * step;
        var line = new StreamGeometry();
        var area2 = fill ? new StreamGeometry() : null;
        using (StreamGeometryContext g = line.Open())
        using (StreamGeometryContext? f = area2?.Open())
        {
            bool open = false;
            double firstX = 0;
            double lastX = 0;
            for (int i = 0; i < values.Length; i++)
            {
                float v = values[i];
                if (!float.IsFinite(v))
                {
                    if (open && f is not null)
                    {
                        f.LineTo(new Point(lastX, area.Bottom), false, false);
                        f.LineTo(new Point(firstX, area.Bottom), false, false);
                    }
                    open = false;
                    continue;
                }
                double x = x0 + i * step;
                double y = area.Bottom - Math.Clamp((v - min) / range, 0, 1) * area.Height;
                var p = new Point(x, y);
                if (!open)
                {
                    g.BeginFigure(p, false, false);
                    f?.BeginFigure(new Point(x, area.Bottom), true, true);
                    f?.LineTo(p, false, false);
                    firstX = x;
                    open = true;
                }
                else
                {
                    g.LineTo(p, true, true);
                    f?.LineTo(p, false, false);
                }
                lastX = x;
            }
            if (open && f is not null)
            {
                f.LineTo(new Point(lastX, area.Bottom), false, false);
            }
        }
        line.Freeze();
        if (area2 is not null)
        {
            area2.Freeze();
            dc.DrawGeometry(BrushCache.WithAlpha(brush, 0x33), null, area2);
        }
        dc.DrawGeometry(null, BrushCache.Pen(brush, 1.6), line);
    }

    private static void ReferenceLine(DrawingContext dc, Rect graph, double maxMs, double ms, string text, Colors c, LayoutTheme theme, double dpi)
    {
        if (ms >= maxMs)
        {
            return;
        }
        double y = graph.Bottom - ms / maxMs * graph.Height;
        dc.DrawLine(BrushCache.Pen(BrushCache.WithAlpha(c.Muted, 0x66), 1, dashed: true), new Point(graph.X, y), new Point(graph.Right, y));
        FormattedText label = Text(text, 9, BrushCache.WithAlpha(c.Muted, 0xAA), FontWeights.Normal, theme, dpi);
        Put(dc, theme, label, new Point(graph.X + 3, y - label.Height));
    }

    private static (double Min, double Max) Range(ReadOnlySpan<float> values, double? fixedMin, double? fixedMax)
    {
        double min = double.MaxValue;
        double max = double.MinValue;
        foreach (float v in values)
        {
            if (float.IsFinite(v))
            {
                min = Math.Min(min, v);
                max = Math.Max(max, v);
            }
        }
        if (min > max)
        {
            min = 0;
            max = 1;
        }
        double pad = Math.Max((max - min) * 0.15, Math.Abs(max) * 0.02 + 0.5);
        return (fixedMin ?? Math.Max(0, min - pad), fixedMax ?? max + pad);
    }

    private static string LabelOf(OverlayWidget w, MetricDefinition def) =>
        string.IsNullOrWhiteSpace(w.Label) ? Loc.Get(def.ShortKey) : w.Label;

    private static SolidColorBrush? SeverityBrush(AlertSeverity severity, Colors c) => severity switch
    {
        AlertSeverity.Critical => c.Critical,
        AlertSeverity.Warning => c.Warning,
        _ => null,
    };

    private static Colors Resolve(LayoutTheme t) => new(
        BrushCache.Get(t.Text, Palette.TextBrush),
        BrushCache.Get(t.Muted, Palette.MutedBrush),
        BrushCache.Get(t.Accent, Palette.AccentBrush),
        BrushCache.Get(t.Good, Palette.SuccessBrush),
        BrushCache.Get(t.Info, Palette.InfoBrush),
        BrushCache.Get(t.Warning, Palette.AccentBrush),
        BrushCache.Get(t.Critical, Palette.CriticalBrush),
        BrushCache.Get(t.Panel, Palette.TrackBrush));

    private static FormattedText Text(string text, double size, Brush brush, FontWeight weight, LayoutTheme theme, double dpi)
    {
        if (!Typefaces.TryGetValue((theme.FontFamily, weight), out Typeface? typeface))
        {
            typeface = new Typeface(new FontFamily(theme.FontFamily), FontStyles.Normal, weight, FontStretches.Normal);
            Typefaces[(theme.FontFamily, weight)] = typeface;
        }
        var formatted = new FormattedText(text, CultureInfo.CurrentUICulture, FlowDirection.LeftToRight, typeface, Math.Max(1, size), brush, dpi);
        Foregrounds.AddOrUpdate(formatted, brush);
        return formatted;
    }

    /// <summary>
    /// Draws text; without the background panel a 1 px soft shadow keeps it readable over bright
    /// scenes (the native overlay renderer applies the same rule).
    /// </summary>
    private static void Put(DrawingContext dc, LayoutTheme theme, FormattedText text, Point origin)
    {
        if (theme.EffectiveBackground < ShadowBelowBackground && Foregrounds.TryGetValue(text, out Brush? foreground))
        {
            text.SetForegroundBrush(ShadowBrush);
            dc.DrawText(text, new Point(origin.X + 1, origin.Y + 1));
            text.SetForegroundBrush(foreground);
        }
        dc.DrawText(text, origin);
    }

    private static SolidColorBrush Frozen(Color color)
    {
        var brush = new SolidColorBrush(color);
        brush.Freeze();
        return brush;
    }
}
