using System.Windows;
using System.Windows.Input;
using System.Windows.Media;
using ZeloraTuner.Core.Layout;
using ZeloraTuner.DesktopHub.Infrastructure;
using ZeloraTuner.DesktopHub.Services;

namespace ZeloraTuner.DesktopHub.Rendering;

/// <summary>
/// Renders a whole <see cref="OverlayLayout"/>. In editable mode it is the layout designer
/// surface: click to select, drag to move, drag the bottom-right handle to resize, with grid
/// snapping and canvas clamping. Raises <see cref="EditCommitted"/> after each gesture.
/// </summary>
public sealed class OverlayCanvas : FrameworkElement
{
    private const double HandleSize = 9;

    public static readonly DependencyProperty LayoutProperty = DependencyProperty.Register(
        nameof(Layout), typeof(OverlayLayout), typeof(OverlayCanvas),
        new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.AffectsMeasure | FrameworkPropertyMetadataOptions.AffectsRender, OnLayoutChanged));

    public static readonly DependencyProperty LiveProperty = DependencyProperty.Register(
        nameof(Live), typeof(LiveData), typeof(OverlayCanvas), new PropertyMetadata(null, OnLiveChanged));

    public static readonly DependencyProperty IsEditableProperty = DependencyProperty.Register(
        nameof(IsEditable), typeof(bool), typeof(OverlayCanvas), new FrameworkPropertyMetadata(false, FrameworkPropertyMetadataOptions.AffectsRender));

    public static readonly DependencyProperty ShowGridProperty = DependencyProperty.Register(
        nameof(ShowGrid), typeof(bool), typeof(OverlayCanvas), new FrameworkPropertyMetadata(true, FrameworkPropertyMetadataOptions.AffectsRender));

    public static readonly DependencyProperty SelectedWidgetProperty = DependencyProperty.Register(
        nameof(SelectedWidget), typeof(OverlayWidget), typeof(OverlayCanvas),
        new FrameworkPropertyMetadata(null, FrameworkPropertyMetadataOptions.BindsTwoWayByDefault | FrameworkPropertyMetadataOptions.AffectsRender));

    private readonly LayoutChangeTracker _tracker = new();
    private LiveData? _subscribedLive;
    private OverlayWidget? _dragWidget;
    private bool _resizing;
    private Point _dragStart;
    private Rect _startBounds;
    private bool _moved;

    public OverlayCanvas()
    {
        Focusable = true;
        FocusVisualStyle = null;
        ClipToBounds = true;
        _tracker.Changed += () =>
        {
            InvalidateMeasure();
            InvalidateVisual();
        };
        Loaded += (_, _) => Subscribe(Live);
        Unloaded += (_, _) => Subscribe(null);
    }

    public event Action? EditCommitted;

    public OverlayLayout? Layout
    {
        get => (OverlayLayout?)GetValue(LayoutProperty);
        set => SetValue(LayoutProperty, value);
    }

    public LiveData? Live
    {
        get => (LiveData?)GetValue(LiveProperty);
        set => SetValue(LiveProperty, value);
    }

    public bool IsEditable
    {
        get => (bool)GetValue(IsEditableProperty);
        set => SetValue(IsEditableProperty, value);
    }

    public bool ShowGrid
    {
        get => (bool)GetValue(ShowGridProperty);
        set => SetValue(ShowGridProperty, value);
    }

    public OverlayWidget? SelectedWidget
    {
        get => (OverlayWidget?)GetValue(SelectedWidgetProperty);
        set => SetValue(SelectedWidgetProperty, value);
    }

    private static void OnLayoutChanged(DependencyObject d, DependencyPropertyChangedEventArgs e) =>
        ((OverlayCanvas)d)._tracker.Layout = e.NewValue as OverlayLayout;

    private static void OnLiveChanged(DependencyObject d, DependencyPropertyChangedEventArgs e)
    {
        var canvas = (OverlayCanvas)d;
        if (canvas.IsLoaded)
        {
            canvas.Subscribe(e.NewValue as LiveData);
        }
    }

    private void Subscribe(LiveData? live)
    {
        if (_subscribedLive is not null)
        {
            _subscribedLive.SnapshotUpdated -= InvalidateVisual;
            _subscribedLive.FramesUpdated -= OnFrames;
        }
        _subscribedLive = live;
        if (live is not null)
        {
            live.SnapshotUpdated += InvalidateVisual;
            live.FramesUpdated += OnFrames;
        }
    }

    private void OnFrames()
    {
        if (Layout?.Widgets.Any(w => w is FrameTimeGraphWidget && w.Visible) == true)
        {
            InvalidateVisual();
        }
    }

    protected override Size MeasureOverride(Size availableSize) =>
        Layout is null ? new Size(0, 0) : new Size(Layout.Canvas.Width, Layout.Canvas.Height);

    protected override void OnRender(DrawingContext dc)
    {
        OverlayLayout? layout = Layout;
        if (layout is null)
        {
            return;
        }
        var bounds = new Rect(0, 0, layout.Canvas.Width, layout.Canvas.Height);
        double dpi = VisualTreeHelper.GetDpi(this).PixelsPerDip;
        dc.DrawRectangle(Brushes.Transparent, null, bounds);   // hit-testable everywhere
        dc.PushOpacity(Math.Clamp(layout.Canvas.Opacity, 0.1, 1));
        WidgetPainter.DrawBackground(dc, layout.Theme, bounds);

        if (IsEditable && ShowGrid && layout.Canvas.GridSize >= 4)
        {
            Pen gridPen = BrushCache.Pen(BrushCache.WithAlpha(Palette.WhiteBrush, 0x10), 1);
            for (double x = layout.Canvas.GridSize; x < bounds.Width; x += layout.Canvas.GridSize)
            {
                dc.DrawLine(gridPen, new Point(x + 0.5, 0), new Point(x + 0.5, bounds.Height));
            }
            for (double y = layout.Canvas.GridSize; y < bounds.Height; y += layout.Canvas.GridSize)
            {
                dc.DrawLine(gridPen, new Point(0, y + 0.5), new Point(bounds.Width, y + 0.5));
            }
        }

        if (Live is { } live)
        {
            foreach (OverlayWidget w in layout.Widgets)
            {
                if (!w.Visible && !IsEditable)
                {
                    continue;
                }
                if (!w.Visible)
                {
                    dc.PushOpacity(0.3);
                }
                WidgetPainter.Draw(dc, w, layout.Theme, live, dpi);
                if (!w.Visible)
                {
                    dc.Pop();
                }
            }
        }
        dc.Pop();

        if (IsEditable)
        {
            Pen outline = BrushCache.Pen(BrushCache.WithAlpha(Palette.WhiteBrush, 0x30), 1, dashed: true);
            foreach (OverlayWidget w in layout.Widgets)
            {
                dc.DrawRectangle(null, outline, Bounds(w));
            }
            if (SelectedWidget is { } selected && layout.Widgets.Contains(selected))
            {
                Rect r = Bounds(selected);
                dc.DrawRectangle(BrushCache.WithAlpha(Palette.OrangeBrush, 0x14), BrushCache.Pen(Palette.OrangeBrush, 1.5), r);
                dc.DrawRectangle(Palette.OrangeBrush, null, HandleRect(r));
            }
        }
    }

    private static Rect Bounds(OverlayWidget w) => new(w.X + 0.5, w.Y + 0.5, Math.Max(1, w.Width - 1), Math.Max(1, w.Height - 1));

    private static Rect HandleRect(Rect r) => new(r.Right - HandleSize / 2, r.Bottom - HandleSize / 2, HandleSize, HandleSize);

    private OverlayWidget? HitTestWidget(Point p)
    {
        if (Layout is null)
        {
            return null;
        }
        for (int i = Layout.Widgets.Count - 1; i >= 0; i--)
        {
            OverlayWidget w = Layout.Widgets[i];
            if (new Rect(w.X, w.Y, w.Width, w.Height).Contains(p))
            {
                return w;
            }
        }
        return null;
    }

    protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
    {
        base.OnMouseLeftButtonDown(e);
        if (!IsEditable || Layout is null)
        {
            return;
        }
        Focus();
        Point p = e.GetPosition(this);
        if (SelectedWidget is { } selected && HandleRect(Bounds(selected)).Contains(p))
        {
            _dragWidget = selected;
            _resizing = true;
        }
        else
        {
            _dragWidget = HitTestWidget(p);
            _resizing = false;
            SelectedWidget = _dragWidget;
        }
        if (_dragWidget is not null)
        {
            _dragStart = p;
            _startBounds = new Rect(_dragWidget.X, _dragWidget.Y, _dragWidget.Width, _dragWidget.Height);
            _moved = false;
            CaptureMouse();
        }
        e.Handled = true;
    }

    protected override void OnMouseMove(MouseEventArgs e)
    {
        base.OnMouseMove(e);
        if (!IsEditable || Layout is null)
        {
            return;
        }
        Point p = e.GetPosition(this);
        if (_dragWidget is null)
        {
            bool overHandle = SelectedWidget is { } s && HandleRect(Bounds(s)).Contains(p);
            Cursor = overHandle ? Cursors.SizeNWSE : HitTestWidget(p) is not null ? Cursors.SizeAll : Cursors.Arrow;
            return;
        }
        Vector delta = p - _dragStart;
        double grid = Keyboard.Modifiers.HasFlag(ModifierKeys.Alt) ? 1 : Layout.Canvas.GridSize;
        if (_resizing)
        {
            _dragWidget.Width = LayoutTools.Snap(_startBounds.Width + delta.X, grid);
            _dragWidget.Height = LayoutTools.Snap(_startBounds.Height + delta.Y, grid);
        }
        else
        {
            _dragWidget.X = LayoutTools.Snap(_startBounds.X + delta.X, grid);
            _dragWidget.Y = LayoutTools.Snap(_startBounds.Y + delta.Y, grid);
        }
        LayoutTools.Clamp(_dragWidget, Layout.Canvas);
        _moved = true;
    }

    protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e)
    {
        base.OnMouseLeftButtonUp(e);
        if (_dragWidget is null)
        {
            return;
        }
        ReleaseMouseCapture();
        _dragWidget = null;
        if (_moved)
        {
            EditCommitted?.Invoke();
        }
    }

    protected override void OnKeyDown(KeyEventArgs e)
    {
        base.OnKeyDown(e);
        if (!IsEditable || Layout is null || SelectedWidget is not { } w)
        {
            return;
        }
        double step = Keyboard.Modifiers.HasFlag(ModifierKeys.Shift) ? 1 : Math.Max(1, Layout.Canvas.GridSize);
        switch (e.Key)
        {
            case Key.Left: w.X -= step; break;
            case Key.Right: w.X += step; break;
            case Key.Up: w.Y -= step; break;
            case Key.Down: w.Y += step; break;
            default: return;
        }
        LayoutTools.Clamp(w, Layout.Canvas);
        EditCommitted?.Invoke();
        e.Handled = true;
    }
}
