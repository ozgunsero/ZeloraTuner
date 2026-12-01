using System.Collections.ObjectModel;
using System.IO;
using System.Windows;
using System.Windows.Input;
using System.Windows.Threading;
using Microsoft.Win32;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Core.Persistence;
using ZeloraPulse.DesktopHub.Infrastructure;
using ZeloraPulse.DesktopHub.Services;
using ZeloraPulse.Localization;

namespace ZeloraPulse.DesktopHub.ViewModels;

public sealed class WidgetPaletteItem : ObservableObject
{
    public WidgetPaletteItem(WidgetKind kind, string glyph)
    {
        Kind = kind;
        Glyph = glyph;
        Loc.Instance.LanguageChanged += () => OnPropertyChanged(nameof(Name));
    }

    public WidgetKind Kind { get; }
    public string Glyph { get; }
    public string Name => Loc.Get("Widget_" + Kind);
}

/// <summary>
/// Layout designer: layout library (new / duplicate / delete / import / export / save),
/// widget palette, selection, property editing and JSON-snapshot undo / redo.
/// </summary>
public sealed class LayoutEditorViewModel : ObservableObject
{
    private const int MaxUndo = 60;
    private readonly AppServices _services;
    private readonly LayoutChangeTracker _tracker = new();
    private readonly DispatcherTimer _commitTimer;
    private readonly Stack<string> _undo = new();
    private readonly Stack<string> _redo = new();
    private string _committedJson = string.Empty;
    private string _savedJson = string.Empty;
    private bool _applying;

    public LayoutEditorViewModel(AppServices services)
    {
        _services = services;
        _commitTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(350) };
        _commitTimer.Tick += (_, _) => Commit();
        _tracker.Changed += OnLayoutEdited;

        MetricOptions = new ObservableCollection<LocalizedOption<MetricId>>(
            MetricCatalog.All.Select(d => new LocalizedOption<MetricId>(d.Id, d.LabelKey)));
        AnchorOptions = Options.ForEnum<OverlayAnchor>("Anchor_");
        AlignOptions = Options.ForEnum<HorizontalTextAlign>("Align_");
        Palette =
        [
            new WidgetPaletteItem(WidgetKind.Text, ""),
            new WidgetPaletteItem(WidgetKind.ProgressBar, ""),
            new WidgetPaletteItem(WidgetKind.Sparkline, ""),
            new WidgetPaletteItem(WidgetKind.FrameTimeGraph, ""),
            new WidgetPaletteItem(WidgetKind.Bottleneck, ""),
        ];

        NewLayoutCommand = new RelayCommand(NewLayout);
        DuplicateLayoutCommand = new RelayCommand(DuplicateLayout, () => SelectedLayout is not null);
        DeleteLayoutCommand = new RelayCommand(DeleteLayout, () => SelectedLayout is not null && Layouts.Count > 1);
        ImportCommand = new RelayCommand(Import);
        ExportCommand = new RelayCommand(Export, () => SelectedLayout is not null);
        SaveCommand = new RelayCommand(Save, () => IsDirty);
        UndoCommand = new RelayCommand(Undo, () => _undo.Count > 0);
        RedoCommand = new RelayCommand(Redo, () => _redo.Count > 0);
        AddWidgetCommand = new RelayCommand(p => { if (p is WidgetKind k) AddWidget(k); });
        DeleteWidgetCommand = new RelayCommand(DeleteWidget, () => SelectedWidget is not null);
        DuplicateWidgetCommand = new RelayCommand(DuplicateWidget, () => SelectedWidget is not null);
        BringToFrontCommand = new RelayCommand(BringToFront, () => SelectedWidget is not null);
        ArrangeVerticalCommand = new RelayCommand(() => Arrange(LayoutOrientation.Vertical), () => SelectedLayout is { Widgets.Count: > 0 });
        ArrangeHorizontalCommand = new RelayCommand(() => Arrange(LayoutOrientation.Horizontal), () => SelectedLayout is { Widgets.Count: > 0 });

        SelectedLayout = services.Workspace.ActiveLayout;
    }

    public LiveData Live => _services.Live;
    public ObservableCollection<OverlayLayout> Layouts => _services.Workspace.Layouts;
    public ObservableCollection<WidgetPaletteItem> Palette { get; }
    public ObservableCollection<LocalizedOption<MetricId>> MetricOptions { get; }
    public ObservableCollection<LocalizedOption<OverlayAnchor>> AnchorOptions { get; }
    public ObservableCollection<LocalizedOption<HorizontalTextAlign>> AlignOptions { get; }

    public bool ShowGrid
    {
        get => _services.Settings.ShowEditorGrid;
        set
        {
            _services.Settings.ShowEditorGrid = value;
            OnPropertyChanged();
        }
    }

    public OverlayLayout? SelectedLayout
    {
        get;
        set
        {
            if (ReferenceEquals(field, value) || _applying)
            {
                return;
            }
            if (field is not null && IsDirty && !ConfirmLeave())
            {
                // Revert the list selection to the layout still being edited.
                Application.Current.Dispatcher.BeginInvoke(() => OnPropertyChanged(nameof(SelectedLayout)));
                return;
            }
            field = value;
            _tracker.Layout = value;
            SelectedWidget = null;
            _undo.Clear();
            _redo.Clear();
            _committedJson = _savedJson = value is null ? string.Empty : Serialize(value);
            OnPropertyChanged();
            OnPropertyChanged(nameof(IsDirty));
            OnPropertyChanged(nameof(StatusText));
        }
    }

    public OverlayWidget? SelectedWidget
    {
        get;
        set
        {
            if (SetProperty(ref field, value))
            {
                OnPropertyChanged(nameof(HasSelection));
            }
        }
    }

    public bool HasSelection => SelectedWidget is not null;

    public bool IsDirty => SelectedLayout is not null && Serialize(SelectedLayout) != _savedJson;

    public string StatusText => Loc.Get(IsDirty ? "Editor_Unsaved" : "Editor_Saved");

    public ICommand NewLayoutCommand { get; }
    public ICommand DuplicateLayoutCommand { get; }
    public ICommand DeleteLayoutCommand { get; }
    public ICommand ImportCommand { get; }
    public ICommand ExportCommand { get; }
    public ICommand SaveCommand { get; }
    public ICommand UndoCommand { get; }
    public ICommand RedoCommand { get; }
    public ICommand AddWidgetCommand { get; }
    public ICommand DeleteWidgetCommand { get; }
    public ICommand DuplicateWidgetCommand { get; }
    public ICommand BringToFrontCommand { get; }
    public ICommand ArrangeVerticalCommand { get; }
    public ICommand ArrangeHorizontalCommand { get; }

    /// <summary>Called by the canvas after a drag / resize / nudge gesture.</summary>
    public void CommitNow()
    {
        _commitTimer.Stop();
        Commit();
    }

    /// <summary>Asks to save pending changes. Returns false if the user cancelled.</summary>
    public bool ConfirmLeave()
    {
        if (!IsDirty)
        {
            return true;
        }
        MessageBoxResult answer = MessageBox.Show(Loc.Get("Msg_UnsavedOnSwitch"), Loc.Get("Msg_ConfirmTitle"),
            MessageBoxButton.YesNoCancel, MessageBoxImage.Question);
        if (answer == MessageBoxResult.Cancel)
        {
            return false;
        }
        if (answer == MessageBoxResult.Yes)
        {
            Save();
        }
        else if (SelectedLayout is { } layout)
        {
            Apply(layout, _savedJson);   // discard edits
        }
        return true;
    }

    private void OnLayoutEdited()
    {
        if (_applying)
        {
            return;
        }
        _commitTimer.Stop();
        _commitTimer.Start();
    }

    private void Commit()
    {
        _commitTimer.Stop();
        if (SelectedLayout is not { } layout)
        {
            return;
        }
        string json = Serialize(layout);
        if (json != _committedJson)
        {
            _undo.Push(_committedJson);
            TrimUndo();
            _redo.Clear();
            _committedJson = json;
        }
        OnPropertyChanged(nameof(IsDirty));
        OnPropertyChanged(nameof(StatusText));
        CommandManager.InvalidateRequerySuggested();
    }

    private void Undo()
    {
        Commit();
        if (SelectedLayout is not { } layout || _undo.Count == 0)
        {
            return;
        }
        _redo.Push(_committedJson);
        _committedJson = _undo.Pop();
        Apply(layout, _committedJson);
    }

    private void Redo()
    {
        if (SelectedLayout is not { } layout || _redo.Count == 0)
        {
            return;
        }
        _undo.Push(_committedJson);
        _committedJson = _redo.Pop();
        Apply(layout, _committedJson);
    }

    private void Apply(OverlayLayout target, string json)
    {
        OverlayLayout? source = JsonStore.Deserialize(json, ZeloraJsonContext.Default.OverlayLayout);
        if (source is null)
        {
            return;
        }
        string? selectedId = SelectedWidget?.Id;
        _applying = true;
        try
        {
            target.Name = source.Name;
            target.Canvas = source.Canvas;
            target.Theme = source.Theme;
            target.Widgets = source.Widgets;
        }
        finally
        {
            _applying = false;
        }
        SelectedWidget = target.Widgets.FirstOrDefault(w => w.Id == selectedId);
        OnPropertyChanged(nameof(IsDirty));
        OnPropertyChanged(nameof(StatusText));
        CommandManager.InvalidateRequerySuggested();
    }

    private void TrimUndo()
    {
        if (_undo.Count <= MaxUndo)
        {
            return;
        }
        string[] keep = _undo.Take(MaxUndo).Reverse().ToArray();
        _undo.Clear();
        foreach (string s in keep)
        {
            _undo.Push(s);
        }
    }

    private void Save()
    {
        Commit();
        if (SelectedLayout is not { } layout)
        {
            return;
        }
        _services.Workspace.SaveLayout(layout);
        _savedJson = Serialize(layout);
        _services.Saver.Request(SaveTarget.Runtime);
        _services.Toasts.Show(Loc.Format("Toast_LayoutSaved", layout.Name));
        OnPropertyChanged(nameof(IsDirty));
        OnPropertyChanged(nameof(StatusText));
    }

    private void NewLayout()
    {
        OverlayLayout layout = LayoutTools.Clone(LayoutTools.CreateDefaults()[0]);
        layout.Id = Guid.NewGuid().ToString("N")[..12];
        layout.Name = Loc.Get("Editor_NewLayout");
        SelectedLayout = _services.Workspace.AddLayout(layout);
    }

    private void DuplicateLayout()
    {
        if (SelectedLayout is not { } source)
        {
            return;
        }
        Commit();
        OverlayLayout copy = LayoutTools.Clone(source);
        copy.Id = Guid.NewGuid().ToString("N")[..12];
        copy.Name = $"{source.Name} ({Loc.Get("Common_Copy")})";
        SelectedLayout = _services.Workspace.AddLayout(copy);
    }

    private void DeleteLayout()
    {
        if (SelectedLayout is not { } layout)
        {
            return;
        }
        if (Layouts.Count <= 1)
        {
            MessageBox.Show(Loc.Get("Msg_LastLayout"), Loc.Get("App_Title"), MessageBoxButton.OK, MessageBoxImage.Information);
            return;
        }
        if (MessageBox.Show(Loc.Format("Msg_DeleteLayoutConfirm", layout.Name), Loc.Get("Msg_ConfirmTitle"),
                MessageBoxButton.YesNo, MessageBoxImage.Warning) != MessageBoxResult.Yes)
        {
            return;
        }
        _savedJson = Serialize(layout);   // nothing to save any more
        int index = Layouts.IndexOf(layout);
        _services.Workspace.DeleteLayout(layout);
        SelectedLayout = Layouts[Math.Clamp(index, 0, Layouts.Count - 1)];
    }

    private void Import()
    {
        var dialog = new OpenFileDialog { Filter = Loc.Get("Editor_LayoutJsonFilter"), CheckFileExists = true };
        if (dialog.ShowDialog() != true)
        {
            return;
        }
        try
        {
            SelectedLayout = _services.Workspace.ImportLayout(dialog.FileName);
        }
        catch (Exception ex) when (ex is InvalidDataException or IOException or UnauthorizedAccessException)
        {
            MessageBox.Show(Loc.Format("Msg_ImportFailed", ex.Message), Loc.Get("App_Title"), MessageBoxButton.OK, MessageBoxImage.Error);
        }
    }

    private void Export()
    {
        if (SelectedLayout is not { } layout)
        {
            return;
        }
        Commit();
        var dialog = new SaveFileDialog
        {
            Filter = Loc.Get("Editor_LayoutJsonFilter"),
            FileName = AppDataPaths.SanitizeId(layout.Name) + ".json",
        };
        if (dialog.ShowDialog() == true)
        {
            _services.Workspace.ExportLayout(layout, dialog.FileName);
        }
    }

    private void AddWidget(WidgetKind kind)
    {
        if (SelectedLayout is not { } layout)
        {
            return;
        }
        OverlayWidget widget = LayoutTools.CreateWidget(kind);
        // Place below the lowest widget, snapped to the grid.
        double y = layout.Widgets.Count == 0 ? 8 : layout.Widgets.Max(w => w.Y + w.Height) + 4;
        widget.X = 8;
        widget.Y = LayoutTools.Snap(y, layout.Canvas.GridSize);
        if (widget.Y + widget.Height > layout.Canvas.Height)
        {
            layout.Canvas.Height = Math.Min(2160, widget.Y + widget.Height + 8);
        }
        LayoutTools.Clamp(widget, layout.Canvas);
        layout.Widgets.Add(widget);
        SelectedWidget = widget;
        CommitNow();
    }

    public void DeleteWidget()
    {
        if (SelectedLayout is { } layout && SelectedWidget is { } widget)
        {
            layout.Widgets.Remove(widget);
            SelectedWidget = null;
            CommitNow();
        }
    }

    private void DuplicateWidget()
    {
        if (SelectedLayout is not { } layout || SelectedWidget is not { } widget)
        {
            return;
        }
        OverlayWidget copy = LayoutTools.CloneWidget(widget);
        copy.X += layout.Canvas.GridSize;
        copy.Y += layout.Canvas.GridSize;
        LayoutTools.Clamp(copy, layout.Canvas);
        layout.Widgets.Add(copy);
        SelectedWidget = copy;
        CommitNow();
    }

    /// <summary>Lines the widgets up in one column or one row and fits the canvas (one undo step).</summary>
    private void Arrange(LayoutOrientation orientation)
    {
        if (SelectedLayout is { } layout)
        {
            LayoutTools.Arrange(layout, orientation, padding: 12, gap: layout.Canvas.GridSize >= 2 ? layout.Canvas.GridSize : 8);
            CommitNow();
        }
    }

    private void BringToFront()
    {
        if (SelectedLayout is { } layout && SelectedWidget is { } widget && layout.Widgets.IndexOf(widget) is int i && i >= 0)
        {
            layout.Widgets.Move(i, layout.Widgets.Count - 1);
            CommitNow();
        }
    }

    private static string Serialize(OverlayLayout layout) => JsonStore.Serialize(layout, ZeloraJsonContext.Default.OverlayLayout);
}
