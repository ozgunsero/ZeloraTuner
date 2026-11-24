using System.Globalization;
using System.Windows.Media;

namespace ZeloraTuner.DesktopHub.Rendering;

/// <summary>Zelora design palette for code-drawn visuals (mirrors Themes/Theme.xaml).</summary>
internal static class Palette
{
    public static readonly SolidColorBrush OrangeBrush = Freeze(0xF9, 0x73, 0x16);
    public static readonly SolidColorBrush BlueBrush = Freeze(0x3B, 0x82, 0xF6);
    public static readonly SolidColorBrush GreenBrush = Freeze(0x22, 0xC5, 0x5E);
    public static readonly SolidColorBrush WhiteBrush = Freeze(0xF8, 0xFA, 0xFC);
    public static readonly SolidColorBrush MutedBrush = Freeze(0x94, 0xA3, 0xB8);
    public static readonly SolidColorBrush CriticalBrush = Freeze(0xEF, 0x44, 0x44);
    public static readonly SolidColorBrush CardBorderBrush = Freeze(0x26, 0xF8, 0xFA, 0xFC, alpha: true);
    public static readonly SolidColorBrush TrackBrush = Freeze(0x2E, 0xF8, 0xFA, 0xFC, alpha: true);

    private static SolidColorBrush Freeze(byte r, byte g, byte b) => Freeze(0xFF, r, g, b, alpha: true);

    private static SolidColorBrush Freeze(byte a, byte r, byte g, byte b, bool alpha)
    {
        _ = alpha;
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
            pen = new Pen(brush, thickness) { LineJoin = PenLineJoin.Round, StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round };
            if (dashed)
            {
                pen.DashStyle = new DashStyle([3, 3], 0);
            }
            pen.Freeze();
            Pens[(brush, thickness, dashed)] = pen;
        }
        return pen;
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
