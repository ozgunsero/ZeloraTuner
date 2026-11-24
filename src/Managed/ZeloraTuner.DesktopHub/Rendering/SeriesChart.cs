using System.Globalization;
using System.Windows;
using System.Windows.Media;
using ZeloraTuner.Localization;

namespace ZeloraTuner.DesktopHub.Rendering;

public enum SeriesStyle
{
    Line,
    Area,
    Bars,
}

/// <summary>One series of a <see cref="SeriesChart"/>; X and Y have the same length.</summary>
public sealed class ChartSeries
{
    public required string Label { get; init; }
    public required Color Color { get; init; }
    public required float[] X { get; init; }
    public required float[] Y { get; init; }
    /// <summary>Optional min / max band drawn behind the line (downsampled envelopes).</summary>
    public float[]? BandMin { get; init; }
    public float[]? BandMax { get; init; }
    public SeriesStyle Style { get; init; } = SeriesStyle.Line;
}

public sealed class ChartModel
{
    public List<ChartSeries> Series { get; } = [];
    public double? YMin { get; init; }
    public double? YMax { get; init; }
    /// <summary>.NET format for axis labels, e.g. "0 s", "0.0 ms", "0'%'".</summary>
    public string XFormat { get; init; } = "0";
    public string YFormat { get; init; } = "0";
    public List<(double Y, string Label)> ReferenceLines { get; } = [];
    /// <summary>Points highlighted with a marker (e.g. stutters): (x, y).</summary>
    public List<(float X, float Y)> Markers { get; } = [];
    public Color MarkerColor { get; init; } = Color.FromRgb(0xF9, 0x73, 0x16);
}

/// <summary>Lightweight chart (DrawingContext): axes, grid, legend, line / area / bar series, envelopes, markers.</summary>
public sealed class SeriesChart : FrameworkElement
{
    public static readonly DependencyProperty ModelProperty = DependencyProperty.Register(
        nameof(Model), typeof(ChartModel), typeof(SeriesChart), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));

    private static readonly Typeface Face = new("Segoe UI");
    private static readonly SolidColorBrush AxisBrush = Frozen(Color.FromArgb(0x99, 0x94, 0xA3, 0xB8));
    private static readonly Pen GridPen = FrozenPen(Color.FromArgb(0x22, 0xF8, 0xFA, 0xFC), 1, false);
    private static readonly Pen ReferencePen = FrozenPen(Color.FromArgb(0x66, 0x94, 0xA3, 0xB8), 1, true);

    public ChartModel? Model
    {
        get => (ChartModel?)GetValue(ModelProperty);
        set => SetValue(ModelProperty, value);
    }

    protected override void OnRender(DrawingContext dc)
    {
        dc.DrawRectangle(Brushes.Transparent, null, new Rect(RenderSize));
        ChartModel? model = Model;
        double dpi = VisualTreeHelper.GetDpi(this).PixelsPerDip;
        if (model is null || model.Series.Count == 0 || model.Series.All(s => s.X.Length == 0))
        {
            FormattedText empty = Label("—", 14, AxisBrush, dpi);
            dc.DrawText(empty, new Point((ActualWidth - empty.Width) / 2, (ActualHeight - empty.Height) / 2));
            return;
        }
        (double xMin, double xMax, double yMin, double yMax) = Bounds(model);
        const double left = 52;
        const double bottom = 22;
        const double top = 22;
        var plot = new Rect(left, top, Math.Max(10, ActualWidth - left - 10), Math.Max(10, ActualHeight - top - bottom));
        double Px(double x) => plot.Left + (x - xMin) / (xMax - xMin) * plot.Width;
        double Py(double y) => plot.Bottom - (Math.Clamp(y, yMin, yMax) - yMin) / (yMax - yMin) * plot.Height;

        // Grid + Y labels.
        for (int i = 0; i <= 4; i++)
        {
            double v = yMin + (yMax - yMin) * i / 4;
            double y = Py(v);
            dc.DrawLine(GridPen, new Point(plot.Left, y), new Point(plot.Right, y));
            FormattedText t = Label(v.ToString(model.YFormat, Loc.Instance.Culture), 10, AxisBrush, dpi);
            dc.DrawText(t, new Point(plot.Left - t.Width - 6, y - t.Height / 2));
        }
        foreach ((double v, string text) in model.ReferenceLines)
        {
            if (v <= yMin || v >= yMax)
            {
                continue;
            }
            double y = Py(v);
            dc.DrawLine(ReferencePen, new Point(plot.Left, y), new Point(plot.Right, y));
            FormattedText t = Label(text, 10, AxisBrush, dpi);
            dc.DrawText(t, new Point(plot.Right - t.Width - 2, y - t.Height));
        }
        for (int i = 0; i <= 4; i++)
        {
            double v = xMin + (xMax - xMin) * i / 4;
            FormattedText t = Label(v.ToString(model.XFormat, Loc.Instance.Culture), 10, AxisBrush, dpi);
            double x = Math.Clamp(Px(v) - t.Width / 2, plot.Left - 4, plot.Right - t.Width);
            dc.DrawText(t, new Point(x, plot.Bottom + 4));
        }

        dc.PushClip(new RectangleGeometry(new Rect(plot.Left, plot.Top - 2, plot.Width, plot.Height + 4)));
        foreach (ChartSeries s in model.Series)
        {
            var brush = Frozen(s.Color);
            int n = Math.Min(s.X.Length, s.Y.Length);
            if (n == 0)
            {
                continue;
            }
            if (s.Style == SeriesStyle.Bars)
            {
                double width = Math.Max(1, plot.Width / n - 1);
                var fill = Frozen(Color.FromArgb(0xB0, s.Color.R, s.Color.G, s.Color.B));
                for (int i = 0; i < n; i++)
                {
                    if (!float.IsFinite(s.Y[i]) || s.Y[i] <= yMin) continue;
                    double x = Px(s.X[i]);
                    double y = Py(s.Y[i]);
                    dc.DrawRectangle(fill, null, new Rect(x, y, width, plot.Bottom - y));
                }
                continue;
            }
            if (s.BandMin is { } bandMin && s.BandMax is { } bandMax)
            {
                dc.DrawGeometry(Frozen(Color.FromArgb(0x30, s.Color.R, s.Color.G, s.Color.B)), null,
                    Band(s.X, bandMin, bandMax, n, Px, Py));
            }
            StreamGeometry line = Polyline(s.X, s.Y, n, Px, Py, s.Style == SeriesStyle.Area ? plot.Bottom : double.NaN, out StreamGeometry? area);
            if (area is not null)
            {
                dc.DrawGeometry(Frozen(Color.FromArgb(0x33, s.Color.R, s.Color.G, s.Color.B)), null, area);
            }
            dc.DrawGeometry(null, FrozenPen(s.Color, 1.4, false), line);
        }
        foreach ((float mx, float my) in model.Markers)
        {
            dc.DrawEllipse(Frozen(model.MarkerColor), null, new Point(Px(mx), Py(my)), 2.6, 2.6);
        }
        dc.Pop();

        // Legend.
        double lx = plot.Left;
        foreach (ChartSeries s in model.Series)
        {
            dc.DrawRectangle(Frozen(s.Color), null, new Rect(lx, 6, 10, 10));
            FormattedText t = Label(s.Label, 11, Frozen(Color.FromRgb(0xF8, 0xFA, 0xFC)), dpi);
            dc.DrawText(t, new Point(lx + 14, 3));
            lx += t.Width + 30;
        }
    }

    private static (double, double, double, double) Bounds(ChartModel model)
    {
        double xMin = double.MaxValue, xMax = double.MinValue, yMin = double.MaxValue, yMax = double.MinValue;
        foreach (ChartSeries s in model.Series)
        {
            int n = Math.Min(s.X.Length, s.Y.Length);
            for (int i = 0; i < n; i++)
            {
                xMin = Math.Min(xMin, s.X[i]);
                xMax = Math.Max(xMax, s.X[i]);
                float hi = s.BandMax is { } bm && float.IsFinite(bm[i]) ? bm[i] : s.Y[i];
                float lo = s.BandMin is { } bl && float.IsFinite(bl[i]) ? bl[i] : s.Y[i];
                if (float.IsFinite(hi)) yMax = Math.Max(yMax, hi);
                if (float.IsFinite(lo)) yMin = Math.Min(yMin, lo);
            }
        }
        if (xMin >= xMax) { xMin -= 0.5; xMax += 0.5; }
        if (yMin > yMax) { yMin = 0; yMax = 1; }
        double pad = Math.Max((yMax - yMin) * 0.08, 0.5);
        yMin = model.YMin ?? Math.Max(0, yMin - pad);
        yMax = model.YMax ?? yMax + pad;
        if (yMax <= yMin) yMax = yMin + 1;
        return (xMin, xMax, yMin, yMax);
    }

    private static StreamGeometry Polyline(float[] xs, float[] ys, int n, Func<double, double> px, Func<double, double> py, double fillBottom, out StreamGeometry? area)
    {
        var line = new StreamGeometry();
        area = double.IsNaN(fillBottom) ? null : new StreamGeometry();
        using (StreamGeometryContext g = line.Open())
        using (StreamGeometryContext? f = area?.Open())
        {
            bool open = false;
            double lastX = 0;
            for (int i = 0; i < n; i++)
            {
                if (!float.IsFinite(ys[i]))
                {
                    if (open && f is not null) f.LineTo(new Point(lastX, fillBottom), false, false);
                    open = false;
                    continue;
                }
                var p = new Point(px(xs[i]), py(ys[i]));
                if (!open)
                {
                    g.BeginFigure(p, false, false);
                    f?.BeginFigure(new Point(p.X, fillBottom), true, true);
                    f?.LineTo(p, false, false);
                    open = true;
                }
                else
                {
                    g.LineTo(p, true, true);
                    f?.LineTo(p, false, false);
                }
                lastX = p.X;
            }
            if (open && f is not null) f.LineTo(new Point(lastX, fillBottom), false, false);
        }
        line.Freeze();
        area?.Freeze();
        return line;
    }

    private static StreamGeometry Band(float[] xs, float[] lo, float[] hi, int n, Func<double, double> px, Func<double, double> py)
    {
        var band = new StreamGeometry();
        using (StreamGeometryContext g = band.Open())
        {
            bool started = false;
            for (int i = 0; i < n; i++)
            {
                if (!float.IsFinite(hi[i])) continue;
                var p = new Point(px(xs[i]), py(hi[i]));
                if (!started)
                {
                    g.BeginFigure(p, true, true);
                    started = true;
                }
                else
                {
                    g.LineTo(p, false, false);
                }
            }
            for (int i = n - 1; i >= 0 && started; i--)
            {
                if (!float.IsFinite(lo[i])) continue;
                g.LineTo(new Point(px(xs[i]), py(lo[i])), false, false);
            }
        }
        band.Freeze();
        return band;
    }

    private static FormattedText Label(string text, double size, Brush brush, double dpi) =>
        new(text, CultureInfo.CurrentUICulture, FlowDirection.LeftToRight, Face, size, brush, dpi);

    private static SolidColorBrush Frozen(Color c)
    {
        var b = new SolidColorBrush(c);
        b.Freeze();
        return b;
    }

    private static Pen FrozenPen(Color c, double thickness, bool dashed)
    {
        var pen = new Pen(Frozen(c), thickness) { LineJoin = PenLineJoin.Round };
        if (dashed) pen.DashStyle = DashStyles.Dash;
        pen.Freeze();
        return pen;
    }
}
