using System.Globalization;
using System.Windows;
using System.Windows.Data;
using System.Windows.Media;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.DesktopHub.Rendering;

namespace ZeloraPulse.DesktopHub.Infrastructure;

public sealed class SeverityToBrushConverter : IValueConverter
{
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) => value switch
    {
        AlertSeverity.Critical => Palette.CriticalBrush,
        AlertSeverity.Warning => Palette.WarningBrush,
        // parameter: a brush or the key of a theme brush (ConverterParameter=TextBrush), resolved at convert time
        _ => parameter as Brush ?? (parameter is string key ? Application.Current?.TryFindResource(key) as Brush : null) ?? Palette.CardBorderBrush,
    };

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) => Binding.DoNothing;
}

public sealed class HexToBrushConverter : IValueConverter
{
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        BrushCache.TryGet(value as string) ?? Brushes.Transparent;

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) => Binding.DoNothing;
}

public sealed class BoolToVisibilityConverter : IValueConverter
{
    public bool Invert { get; set; }

    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        (value is true) ^ Invert ? Visibility.Visible : Visibility.Collapsed;

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        value is Visibility v && (v == Visibility.Visible) ^ Invert;
}

public sealed class NullToVisibilityConverter : IValueConverter
{
    public bool Invert { get; set; }

    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        (value is not null) ^ Invert ? Visibility.Visible : Visibility.Collapsed;

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) => Binding.DoNothing;
}

/// <summary>Two-way binding of nullable doubles to a TextBox: empty text = null.</summary>
public sealed class NullableDoubleConverter : IValueConverter
{
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        value is double d ? d.ToString("0.##", culture) : string.Empty;

    public object? ConvertBack(object value, Type targetType, object parameter, CultureInfo culture)
    {
        string text = (value as string ?? string.Empty).Trim();
        if (text.Length == 0)
        {
            return null;
        }
        return double.TryParse(text, NumberStyles.Float, culture, out double d) ? d : DependencyProperty.UnsetValue;
    }
}

/// <summary>MetricId → localized display name (re-evaluated when the bound value changes).</summary>
public sealed class MetricNameConverter : IValueConverter
{
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) =>
        value is Core.Metrics.MetricId id ? Localization.Loc.Get(Core.Metrics.MetricCatalog.Get(id).LabelKey) : string.Empty;

    public object ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) => Binding.DoNothing;
}

/// <summary>Empty text box = null string (theme colour / automatic label).</summary>
public sealed class EmptyToNullConverter : IValueConverter
{
    public object Convert(object value, Type targetType, object parameter, CultureInfo culture) => value as string ?? string.Empty;

    public object? ConvertBack(object value, Type targetType, object parameter, CultureInfo culture) =>
        string.IsNullOrWhiteSpace(value as string) ? null : ((string)value).Trim();
}

/// <summary>True when both bound values are the same object (e.g. "is this the active profile").</summary>
public sealed class ReferenceEqualsConverter : IMultiValueConverter
{
    public static ReferenceEqualsConverter Instance { get; } = new();

    public object Convert(object[] values, Type targetType, object parameter, CultureInfo culture) =>
        values.Length == 2 && values[0] is not null && ReferenceEquals(values[0], values[1]);

    public object[] ConvertBack(object value, Type[] targetTypes, object parameter, CultureInfo culture) => [];
}
