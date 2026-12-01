using System.Windows;
using System.Windows.Media;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.DesktopHub.Services;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.DesktopHub.Rendering;

/// <summary>Base for lightweight live visuals: redraws on telemetry updates while loaded.</summary>
public abstract class LiveElement : FrameworkElement
{
    public static readonly DependencyProperty LiveProperty = DependencyProperty.Register(
        nameof(Live), typeof(LiveData), typeof(LiveElement), new PropertyMetadata(null, OnLiveChanged));

    private LiveData? _subscribed;

    protected LiveElement()
    {
        Loaded += (_, _) => Subscribe(Live);
        Unloaded += (_, _) => Subscribe(null);
    }

    public LiveData? Live
    {
        get => (LiveData?)GetValue(LiveProperty);
        set => SetValue(LiveProperty, value);
    }

    protected virtual bool RedrawOnFrames => false;

    private static void OnLiveChanged(DependencyObject d, DependencyPropertyChangedEventArgs e)
    {
        var element = (LiveElement)d;
        if (element.IsLoaded)
        {
            element.Subscribe(e.NewValue as LiveData);
        }
        element.InvalidateVisual();
    }

    private void Subscribe(LiveData? live)
    {
        if (_subscribed is not null)
        {
            _subscribed.SnapshotUpdated -= InvalidateVisual;
            _subscribed.FramesUpdated -= OnFrames;
        }
        _subscribed = live;
        if (live is not null)
        {
            live.SnapshotUpdated += InvalidateVisual;
            live.FramesUpdated += OnFrames;
        }
    }

    private void OnFrames()
    {
        if (RedrawOnFrames)
        {
            InvalidateVisual();
        }
    }
}

/// <summary>Renders a single layout widget stretched to the element (dashboard graphs).</summary>
public sealed class WidgetView : LiveElement
{
    public static readonly DependencyProperty WidgetProperty = DependencyProperty.Register(
        nameof(Widget), typeof(OverlayWidget), typeof(WidgetView), new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsRender));

    private static readonly LayoutTheme DefaultTheme = new() { ShowBackground = false };

    public OverlayWidget? Widget
    {
        get => (OverlayWidget?)GetValue(WidgetProperty);
        set => SetValue(WidgetProperty, value);
    }

    protected override bool RedrawOnFrames => Widget is FrameTimeGraphWidget;

    protected override void OnRender(DrawingContext dc)
    {
        if (Widget is not { } w || Live is not { } live || ActualWidth < 2 || ActualHeight < 2)
        {
            return;
        }
        w.X = 0;
        w.Y = 0;
        w.Width = ActualWidth;
        w.Height = ActualHeight;
        WidgetPainter.Draw(dc, w, DefaultTheme, live, VisualTreeHelper.GetDpi(this).PixelsPerDip);
    }
}

/// <summary>Per-logical-core load bars (green → orange → red).</summary>
public sealed class CoreLoadBars : LiveElement
{
    protected override void OnRender(DrawingContext dc)
    {
        if (Live is not { } live)
        {
            return;
        }
        ref readonly CpuStats cpu = ref live.Current.Cpu;
        int count = (int)Math.Min(cpu.LogicalCount, IpcConstants.MaxLogicalCpus);
        if (count == 0 || ActualWidth < 4)
        {
            return;
        }
        double gap = count > 32 ? 1 : 2;
        double barWidth = Math.Max(1, (ActualWidth - gap * (count - 1)) / count);
        double height = ActualHeight;
        for (int i = 0; i < count; i++)
        {
            float load = cpu.Cores[i].LoadPct;
            double x = i * (barWidth + gap);
            var track = new Rect(x, 0, barWidth, height);
            dc.DrawRoundedRectangle(Palette.TrackBrush, null, track, 2, 2);
            if (float.IsFinite(load) && load > 0)
            {
                double h = Math.Max(2, height * Math.Clamp(load / 100.0, 0, 1));
                SolidColorBrush brush = load >= 90 ? Palette.CriticalBrush : load >= 70 ? Palette.WarningBrush : Palette.SuccessBrush;
                dc.DrawRoundedRectangle(brush, null, new Rect(x, height - h, barWidth, h), 2, 2);
            }
        }
    }
}
