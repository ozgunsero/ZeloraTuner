using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;
using System.Windows.Data;
using System.Windows.Input;
using System.Windows.Markup;
using ZeloraTuner.Core.Common;
using ZeloraTuner.Core.Layout;
using ZeloraTuner.Localization;

namespace ZeloraTuner.DesktopHub.Infrastructure;

public sealed class RelayCommand(Action<object?> execute, Func<object?, bool>? canExecute = null) : ICommand
{
    public RelayCommand(Action execute, Func<bool>? canExecute = null)
        : this(_ => execute(), canExecute is null ? null : _ => canExecute())
    {
    }

    public event EventHandler? CanExecuteChanged
    {
        add => CommandManager.RequerySuggested += value;
        remove => CommandManager.RequerySuggested -= value;
    }

    public bool CanExecute(object? parameter) => canExecute?.Invoke(parameter) ?? true;

    public void Execute(object? parameter) => execute(parameter);
}

/// <summary>XAML: Text="{loc:Tr Nav_Dashboard}" — live-updating localized text.</summary>
[MarkupExtensionReturnType(typeof(string))]
public sealed class TrExtension : MarkupExtension
{
    public TrExtension()
    {
    }

    public TrExtension(string key)
    {
        Key = key;
    }

    [ConstructorArgument("key")]
    public string Key { get; set; } = string.Empty;

    public override object ProvideValue(IServiceProvider serviceProvider) =>
        new Binding($"[{Key}]") { Source = Loc.Instance, Mode = BindingMode.OneWay }.ProvideValue(serviceProvider);
}

/// <summary>Combo-box item whose display name follows the UI language.</summary>
public sealed class LocalizedOption<T> : ObservableObject
{
    public LocalizedOption(T value, string key)
    {
        Value = value;
        Key = key;
        Loc.Instance.LanguageChanged += () => OnPropertyChanged(nameof(Name));
    }

    public T Value { get; }

    public string Key { get; }

    public string Name => Loc.Get(Key);

    public override string ToString() => Name;
}

public static class Options
{
    public static ObservableCollection<LocalizedOption<TEnum>> ForEnum<TEnum>(string keyPrefix)
        where TEnum : struct, Enum =>
        new(Enum.GetValues<TEnum>().Select(v => new LocalizedOption<TEnum>(v, keyPrefix + v)));
}

/// <summary>
/// Raises <see cref="Changed"/> for any change anywhere inside a layout (canvas, theme,
/// widget list, any widget property) and keeps subscriptions in sync when parts are replaced.
/// </summary>
public sealed class LayoutChangeTracker : IDisposable
{
    private OverlayLayout? _layout;
    private LayoutCanvas? _canvas;
    private LayoutTheme? _theme;
    private ObservableCollection<OverlayWidget>? _widgets;
    private readonly HashSet<OverlayWidget> _tracked = new(ReferenceEqualityComparer.Instance);

    public event Action? Changed;

    public OverlayLayout? Layout
    {
        get => _layout;
        set
        {
            if (ReferenceEquals(_layout, value))
            {
                return;
            }
            if (_layout is not null)
            {
                _layout.PropertyChanged -= OnLayoutChanged;
            }
            _layout = value;
            if (_layout is not null)
            {
                _layout.PropertyChanged += OnLayoutChanged;
            }
            Rebind();
            Changed?.Invoke();
        }
    }

    private void OnLayoutChanged(object? sender, PropertyChangedEventArgs e)
    {
        Rebind();
        Changed?.Invoke();
    }

    private void Rebind()
    {
        if (_canvas is not null) _canvas.PropertyChanged -= OnPartChanged;
        if (_theme is not null) _theme.PropertyChanged -= OnPartChanged;
        if (_widgets is not null) _widgets.CollectionChanged -= OnWidgetsChanged;
        foreach (OverlayWidget w in _tracked)
        {
            w.PropertyChanged -= OnPartChanged;
        }
        _tracked.Clear();

        _canvas = _layout?.Canvas;
        _theme = _layout?.Theme;
        _widgets = _layout?.Widgets;
        if (_canvas is not null) _canvas.PropertyChanged += OnPartChanged;
        if (_theme is not null) _theme.PropertyChanged += OnPartChanged;
        if (_widgets is not null)
        {
            _widgets.CollectionChanged += OnWidgetsChanged;
            foreach (OverlayWidget w in _widgets)
            {
                if (_tracked.Add(w))
                {
                    w.PropertyChanged += OnPartChanged;
                }
            }
        }
    }

    private void OnWidgetsChanged(object? sender, NotifyCollectionChangedEventArgs e)
    {
        Rebind();
        Changed?.Invoke();
    }

    private void OnPartChanged(object? sender, PropertyChangedEventArgs e) => Changed?.Invoke();

    public void Dispose() => Layout = null;
}
