// =====================================================================================
//  JSON overlay layout model (schemaVersion 1).
//  This is the contract between the DesktopHub layout designer (Phase 2) and every
//  renderer: the WPF live preview now, the native external overlay (Phase 3) and the
//  in-game render hook (Phase 4) later. Coordinates are DIPs relative to the canvas.
// =====================================================================================
using System.Collections.ObjectModel;
using System.Text.Json.Serialization;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Metrics;

namespace ZeloraPulse.Core.Layout;

public enum WidgetKind
{
    Text,
    ProgressBar,
    Sparkline,
    FrameTimeGraph,
    Bottleneck,
}

public enum OverlayAnchor
{
    TopLeft,
    TopCenter,
    TopRight,
    CenterLeft,
    Center,
    CenterRight,
    BottomLeft,
    BottomCenter,
    BottomRight,
}

/// <summary>How <c>LayoutTools.Arrange</c> lines up the widgets of a layout.</summary>
public enum LayoutOrientation
{
    /// <summary>One column, top to bottom (side panel).</summary>
    Vertical,
    /// <summary>One row, left to right (bar along the top or bottom edge).</summary>
    Horizontal,
}

public enum HorizontalTextAlign
{
    Left,
    Center,
    Right,
}

public sealed class OverlayLayout : ObservableObject
{
    public const int CurrentSchemaVersion = 1;

    public int SchemaVersion { get; set => SetProperty(ref field, value); } = CurrentSchemaVersion;
    public string Id { get; set => SetProperty(ref field, value); } = Guid.NewGuid().ToString("N")[..12];
    public string Name { get; set => SetProperty(ref field, value); } = "Layout";
    public LayoutCanvas Canvas { get; set => SetProperty(ref field, value); } = new();
    public LayoutTheme Theme { get; set => SetProperty(ref field, value); } = new();
    public ObservableCollection<OverlayWidget> Widgets { get; set => SetProperty(ref field, value); } = [];
}

public sealed class LayoutCanvas : ObservableObject
{
    public double Width { get; set => SetProperty(ref field, value); } = 360;
    public double Height { get; set => SetProperty(ref field, value); } = 220;
    public double GridSize { get; set => SetProperty(ref field, value); } = 8;
    public OverlayAnchor Anchor { get; set => SetProperty(ref field, value); } = OverlayAnchor.TopLeft;
    public double OffsetX { get; set => SetProperty(ref field, value); } = 16;
    public double OffsetY { get; set => SetProperty(ref field, value); } = 16;
    public double Opacity { get; set => SetProperty(ref field, value); } = 0.95;
    public double Scale { get; set => SetProperty(ref field, value); } = 1.0;
    /// <summary>Overlay redraw rate; 0 = follow the monitor refresh (60/120/144 Hz adaptive).</summary>
    public int RefreshHz { get; set => SetProperty(ref field, value); }
}

public sealed class LayoutTheme : ObservableObject
{
    public string Background { get; set => SetProperty(ref field, value); } = "#B30F172A";
    public string Panel { get; set => SetProperty(ref field, value); } = "#661E293B";
    public string Border { get; set => SetProperty(ref field, value); } = "#33F8FAFC";
    public string Text { get; set => SetProperty(ref field, value); } = "#F8FAFC";
    public string Muted { get; set => SetProperty(ref field, value); } = "#94A3B8";
    public string Accent { get; set => SetProperty(ref field, value); } = "#F97316";
    public string Good { get; set => SetProperty(ref field, value); } = "#22C55E";
    public string Info { get; set => SetProperty(ref field, value); } = "#3B82F6";
    public string Warning { get; set => SetProperty(ref field, value); } = "#F97316";
    public string Critical { get; set => SetProperty(ref field, value); } = "#EF4444";
    public string FontFamily { get; set => SetProperty(ref field, value); } = "Segoe UI Variable Display, Segoe UI";
    public double CornerRadius { get; set => SetProperty(ref field, value); } = 10;
    public bool ShowBackground
    {
        get;
        set
        {
            if (SetProperty(ref field, value))
            {
                OnPropertyChanged(nameof(BackgroundPercent));
            }
        }
    } = true;

    /// <summary>Strength of the background panel and its border, 0 … 1 (multiplies the colours' own alpha).</summary>
    public double BackgroundOpacity
    {
        get;
        set
        {
            if (SetProperty(ref field, Math.Clamp(value, 0, 1)))
            {
                OnPropertyChanged(nameof(BackgroundPercent));
            }
        }
    } = 1.0;

    /// <summary>Designer slider: 0 % = no background, 100 % = the background colour as defined.</summary>
    [JsonIgnore]
    public double BackgroundPercent
    {
        get => ShowBackground ? Math.Round(BackgroundOpacity * 100) : 0;
        set
        {
            double percent = Math.Clamp(Math.Round(value), 0, 100);
            if (percent > 0)
            {
                BackgroundOpacity = percent / 100;
            }
            ShowBackground = percent > 0;
        }
    }

    /// <summary>Effective background strength used by every renderer (0 when the panel is switched off).</summary>
    [JsonIgnore]
    public double EffectiveBackground => ShowBackground ? BackgroundOpacity : 0;
}

[JsonPolymorphic(TypeDiscriminatorPropertyName = "type")]
[JsonDerivedType(typeof(TextWidget), "text")]
[JsonDerivedType(typeof(ProgressBarWidget), "progressBar")]
[JsonDerivedType(typeof(SparklineWidget), "sparkline")]
[JsonDerivedType(typeof(FrameTimeGraphWidget), "frameTimeGraph")]
[JsonDerivedType(typeof(BottleneckWidget), "bottleneck")]
public abstract class OverlayWidget : ObservableObject
{
    public string Id { get; set => SetProperty(ref field, value); } = Guid.NewGuid().ToString("N")[..8];
    public double X { get; set => SetProperty(ref field, value); }
    public double Y { get; set => SetProperty(ref field, value); }
    public double Width { get; set => SetProperty(ref field, value); } = 160;
    public double Height { get; set => SetProperty(ref field, value); } = 24;
    /// <summary>Custom caption; null = localized metric short name.</summary>
    public string? Label { get; set => SetProperty(ref field, value); }
    public bool ShowLabel { get; set => SetProperty(ref field, value); } = true;
    public double FontSize { get; set => SetProperty(ref field, value); } = 13;
    /// <summary>Primary colour override (#RRGGBB / #AARRGGBB); null = theme colour.</summary>
    public string? Color { get; set => SetProperty(ref field, value); }
    public bool Visible { get; set => SetProperty(ref field, value); } = true;

    [JsonIgnore]
    public abstract WidgetKind Kind { get; }

    /// <summary>Metric shown by the widget, if any (used for alert colouring).</summary>
    [JsonIgnore]
    public virtual MetricId? BoundMetric => null;

    [JsonIgnore]
    public virtual double MinWidth => 24;

    [JsonIgnore]
    public virtual double MinHeight => 14;
}

public sealed class TextWidget : OverlayWidget
{
    public MetricId Metric { get; set => SetProperty(ref field, value); } = MetricId.FpsInstant;
    /// <summary>.NET numeric format; null = metric default.</summary>
    public string? Format { get; set => SetProperty(ref field, value); }
    public bool ShowUnit { get; set => SetProperty(ref field, value); } = true;
    public HorizontalTextAlign Align { get; set => SetProperty(ref field, value); } = HorizontalTextAlign.Left;
    [JsonIgnore]
    public override WidgetKind Kind => WidgetKind.Text;
    [JsonIgnore]
    public override MetricId? BoundMetric => Metric;
}

public sealed class ProgressBarWidget : OverlayWidget
{
    public MetricId Metric { get; set => SetProperty(ref field, value); } = MetricId.GpuLoad;
    public double Min { get; set => SetProperty(ref field, value); }
    public double Max { get; set => SetProperty(ref field, value); } = 100;
    public string? Format { get; set => SetProperty(ref field, value); }
    public bool ShowValue { get; set => SetProperty(ref field, value); } = true;
    [JsonIgnore]
    public override WidgetKind Kind => WidgetKind.ProgressBar;
    [JsonIgnore]
    public override MetricId? BoundMetric => Metric;
    [JsonIgnore]
    public override double MinHeight => 18;
}

public sealed class SparklineWidget : OverlayWidget
{
    public MetricId Metric { get; set => SetProperty(ref field, value); } = MetricId.CpuLoad;
    public double HistorySeconds { get; set => SetProperty(ref field, value); } = 30;
    /// <summary>Fixed axis; null = auto-scale to the visible samples.</summary>
    public double? Min { get; set => SetProperty(ref field, value); }
    public double? Max { get; set => SetProperty(ref field, value); }
    public bool Fill { get; set => SetProperty(ref field, value); } = true;
    public bool ShowValue { get; set => SetProperty(ref field, value); } = true;
    [JsonIgnore]
    public override WidgetKind Kind => WidgetKind.Sparkline;
    [JsonIgnore]
    public override MetricId? BoundMetric => Metric;
    [JsonIgnore]
    public override double MinHeight => 28;
}

public sealed class FrameTimeGraphWidget : OverlayWidget
{
    public int HistoryFrames { get; set => SetProperty(ref field, value); } = 240;
    /// <summary>Vertical range in ms; 0 = auto.</summary>
    public double MaxMs { get; set => SetProperty(ref field, value); } = 40;
    public bool ShowStutters { get; set => SetProperty(ref field, value); } = true;
    public bool ShowReferenceLines { get; set => SetProperty(ref field, value); } = true;
    [JsonIgnore]
    public override WidgetKind Kind => WidgetKind.FrameTimeGraph;
    [JsonIgnore]
    public override MetricId? BoundMetric => MetricId.FrameTime;
    [JsonIgnore]
    public override double MinHeight => 32;
    [JsonIgnore]
    public override double MinWidth => 80;
}

public sealed class BottleneckWidget : OverlayWidget
{
    public bool ShowDetails { get; set => SetProperty(ref field, value); } = true;
    [JsonIgnore]
    public override WidgetKind Kind => WidgetKind.Bottleneck;
    [JsonIgnore]
    public override double MinWidth => 80;
}
