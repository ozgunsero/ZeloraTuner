using System.Globalization;
using System.Windows.Media;

namespace ZeloraPulse.DesktopHub.Rendering;

/// <summary>
/// Theme brushes for code-drawn visuals, looked up on every use so they follow
/// <see cref="ZeloraPulse.DesktopHub.Services.ThemeService"/>. Outside a running app (tests) frozen defaults are used.
/// </summary>
internal static class Palette
{
    private static readonly Dictionary<string, SolidColorBrush> Fallbacks = new(StringComparer.Ordinal)
    {
        ["AccentBrush"] = Frozen(0xFF, 0xFF, 0x8A, 0x1F),
        ["InfoBrush"] = Frozen(0xFF, 0x22, 0xC3, 0xFF),
        ["SuccessBrush"] = Frozen(0xFF, 0x22, 0xC5, 0x5E),
        ["WarningBrush"] = Frozen(0xFF, 0xFB, 0xBF, 0x24),
        ["TextBrush"] = Frozen(0xFF, 0xF4, 0xF5, 0xF7),
        ["MutedBrush"] = Frozen(0xFF, 0xA3, 0xA9, 0xB3),
        ["CriticalBrush"] = Frozen(0xFF, 0xF0, 0x48, 0x48),
        ["CardBorderBrush"] = Frozen(0x1F, 0xFF, 0xFF, 0xFF),
        ["TrackBrush"] = Frozen(0x2E, 0xFF, 0xFF, 0xFF),
    };

    public static SolidColorBrush AccentBrush => Get("AccentBrush");
    public static SolidColorBrush InfoBrush => Get("InfoBrush");
    public static SolidColorBrush SuccessBrush => Get("SuccessBrush");
    public static SolidColorBrush WarningBrush => Get("WarningBrush");
    public static SolidColorBrush TextBrush => Get("TextBrush");
    public static SolidColorBrush MutedBrush => Get("MutedBrush");
    public static SolidColorBrush CriticalBrush => Get("CriticalBrush");
    public static SolidColorBrush CardBorderBrush => Get("CardBorderBrush");
    public static SolidColorBrush TrackBrush => Get("TrackBrush");

    private static SolidColorBrush Get(string key) =>
        System.Windows.Application.Current?.TryFindResource(key) as SolidColorBrush ?? Fallbacks[key];

    private static SolidColorBrush Frozen(byte a, byte r, byte g, byte b)
    {
        var brush = new SolidColorBrush(Color.FromArgb(a, r, g, b));
        brush.Freeze();
        return brush;
    }
}

/// <summary>Frozen brushes / pens keyed by "#RRGGBB" or "#AARRGGBB" (UI thread only).</summary>
internal static class BrushCache
{
    private static readonly Dictionary<string, SolidColorBrush> Brushes = new(StringComparer.OrdinalIgnoreCase);
    private static readonly Dictionary<(SolidColorBrush, double, bool), Pen> Pens = [];
    private static readonly Dictionary<(SolidColorBrush, byte), SolidColorBrush> Faded = [];

    public static SolidColorBrush? TryGet(string? hex)
    {
        if (string.IsNullOrWhiteSpace(hex))
        {
            return null;
        }
        if (Brushes.TryGetValue(hex, out SolidColorBrush? cached))
        {
            return cached;
        }
        if (!TryParse(hex, out Color color))
        {
            return null;
        }
        var brush = new SolidColorBrush(color);
        brush.Freeze();
        Brushes[hex] = brush;
        return brush;
    }

    public static SolidColorBrush Get(string? hex, SolidColorBrush fallback) => TryGet(hex) ?? fallback;

    public static Pen Pen(SolidColorBrush brush, double thickness, bool dashed = false)
    {
        if (!Pens.TryGetValue((brush, thickness, dashed), out Pen? pen))
        {
            // Freezing a pen freezes its brush: never freeze a live theme brush, use a snapshot instead.
            SolidColorBrush stroke = brush.IsFrozen ? brush : (SolidColorBrush)brush.GetCurrentValueAsFrozen();
            pen = new Pen(stroke, thickness) { LineJoin = PenLineJoin.Round, StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round };
            if (dashed)
            {
                pen.DashStyle = new DashStyle([3, 3], 0);
            }
            pen.Freeze();
            Pens[(brush, thickness, dashed)] = pen;
        }
        return pen;
    }

    /// <summary>Drops pens and faded copies derived from theme brushes (called after a theme switch).</summary>
    public static void ClearDerived()
    {
        Pens.Clear();
        Faded.Clear();
    }

    /// <summary>Same colour with the given alpha (0-255).</summary>
    public static SolidColorBrush WithAlpha(SolidColorBrush brush, byte alpha)
    {
        if (!Faded.TryGetValue((brush, alpha), out SolidColorBrush? faded))
        {
            Color c = brush.Color;
            faded = new SolidColorBrush(Color.FromArgb(alpha, c.R, c.G, c.B));
            faded.Freeze();
            Faded[(brush, alpha)] = faded;
        }
        return faded;
    }

    public static bool TryParse(string hex, out Color color)
    {
        color = default;
        ReadOnlySpan<char> s = hex.AsSpan().Trim();
        if (s.Length > 0 && s[0] == '#')
        {
            s = s[1..];
        }
        if ((s.Length != 6 && s.Length != 8) || !uint.TryParse(s, NumberStyles.HexNumber, CultureInfo.InvariantCulture, out uint v))
        {
            return false;
        }
        if (s.Length == 6)
        {
            v |= 0xFF000000u;
        }
        color = Color.FromArgb((byte)(v >> 24), (byte)(v >> 16), (byte)(v >> 8), (byte)v);
        return true;
    }
}
