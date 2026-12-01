using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Effects;
using Microsoft.Win32;
using ZeloraPulse.DesktopHub.Rendering;

namespace ZeloraPulse.DesktopHub.Services;

/// <summary>Day / night choice, independent of the colour theme.</summary>
public enum AppearanceMode
{
    /// <summary>Follow the Windows app mode (Settings → Personalisation → Colours).</summary>
    System,
    Day,
    Night,
}

/// <summary>
/// Resolved colours of one theme in one mode. Text / muted colours give >= 4.5:1 on the card colour and
/// OnAccent >= 4.5:1 on the accent gradient (ui-ux-pro-max: color-accessible-pairs, color-dark-mode).
/// </summary>
public sealed record ThemeColors(
    bool IsLight,
    Color Text, Color Muted, Color Accent, Color OnAccent, Color Info, Color Success, Color Warning, Color Critical, Color Focus,
    Color CardBorder, Color GlassCard, Color GlassStrong, Color SubtleFill, Color HoverFill, Color SelectedFill, Color Track, Color Scrim,
    Color[] WindowTint, Color[] WindowSolid, Color[] AccentGradient, double ShadowOpacity);

/// <summary>A colour theme with its night (dark) and day (light) variants.</summary>
public sealed record HubTheme(string Id, ThemeColors Night, ThemeColors Day)
{
    public ThemeColors For(bool light) => light ? Day : Night;

    /// <summary>Preview screenshot for the Settings theme card (night or day variant).</summary>
    public string PreviewUri(bool light) => $"pack://application:,,,/Assets/Themes/{Id}-{(light ? "day" : "night")}.png";
}

/// <summary>
/// Applies a theme by replacing the theme brushes of Themes/Theme.xaml (DynamicResource keys), switching the Fluent control
/// theme and the window caption, and telling code-drawn visuals to redraw.
/// </summary>
public static class ThemeService
{
    public const string DefaultId = "pulse";

    private static Color C(uint argb) => Color.FromArgb((byte)(argb >> 24), (byte)(argb >> 16), (byte)(argb >> 8), (byte)argb);

    private static Color WithAlpha(Color c, byte a) => Color.FromArgb(a, c.R, c.G, c.B);

    /// <summary>Night variant: theme-tinted dark background with white-alpha surfaces.</summary>
    private static ThemeColors Night(uint bg0, uint bg1, uint bg2, uint card, uint text, uint muted,
                                     uint accent, uint gradientFrom, uint gradientTo, uint onAccent, uint info, uint focus) =>
        new(false,
            C(text), C(muted), C(accent), C(onAccent), C(info), C(0xFF22C55E), C(0xFFFBBF24), C(0xFFF04848), C(focus),
            C(0x1FFFFFFF), WithAlpha(C(card), 0xB3), WithAlpha(C(card), 0xF2), C(0x0FFFFFFF), C(0x17FFFFFF), WithAlpha(C(accent), 0x2E),
            C(0x2EFFFFFF), C(0xA6050608),
            [WithAlpha(C(bg0), 0xCC), WithAlpha(C(bg1), 0xD9), WithAlpha(C(bg2), 0xE6)], [C(bg0), C(bg1), C(bg2)],
            [C(gradientFrom), C(gradientTo)], 0.35);

    /// <summary>Day variant: theme-tinted light background with white cards and dark-alpha surfaces.</summary>
    private static ThemeColors Day(uint bg0, uint bg1, uint bg2, uint accent, uint gradientFrom, uint gradientTo, uint info, uint focus) =>
        new(true,
            C(0xFF0F172A), C(0xFF475569), C(accent), C(0xFFFFFFFF), C(info), C(0xFF15803D), C(0xFFB45309), C(0xFFDC2626), C(focus),
            C(0x260F172A), C(0xD9FFFFFF), C(0xFAFFFFFF), C(0x0A0F172A), C(0x120F172A), WithAlpha(C(accent), 0x1F),
            C(0x1F0F172A), C(0x660F172A),
            [WithAlpha(C(bg0), 0xE6), WithAlpha(C(bg1), 0xEB), WithAlpha(C(bg2), 0xF0)], [C(bg0), C(bg1), C(bg2)],
            [C(gradientFrom), C(gradientTo)], 0.12);

    public static IReadOnlyList<HubTheme> All { get; } =
    [
        // Pulse (default): anthracite with the brand orange, neon blue for focus / info.
        new("pulse",
            Night(0xFF1E2024, 0xFF1A1B1E, 0xFF221E1B, 0xFF282B30, 0xFFF4F5F7, 0xFFA3A9B3, 0xFFFF8A1F, 0xFFFFA43A, 0xFFFF6A00, 0xFF16171A, 0xFF22C3FF, 0xFF4CC9FF),
            Day(0xFFF3F4F6, 0xFFECEDEF, 0xFFF5F1EC, 0xFFC2410C, 0xFFC2410C, 0xFF9A3412, 0xFF0369A1, 0xFF0284C7)),
        // Nebula: the ui-ux-pro-max palette for this product (deep navy, neon violet, rose).
        new("nebula",
            Night(0xFF0F0F23, 0xFF0B0B1A, 0xFF1A1033, 0xFF1E1C35, 0xFFE2E8F0, 0xFF9CA3C0, 0xFFA78BFA, 0xFF7C3AED, 0xFF6D28D9, 0xFFFFFFFF, 0xFFFB7185, 0xFFC4B5FD),
            Day(0xFFF5F3FF, 0xFFEFEDFB, 0xFFFBF1F5, 0xFF6D28D9, 0xFF7C3AED, 0xFF6D28D9, 0xFFBE123C, 0xFF7C3AED)),
        // Glacier: cool slate with ice cyan.
        new("glacier",
            Night(0xFF0B1218, 0xFF091016, 0xFF0C1620, 0xFF131D26, 0xFFF1F5F9, 0xFF9AA8B6, 0xFF22D3EE, 0xFF67E8F9, 0xFF06B6D4, 0xFF041014, 0xFF60A5FA, 0xFF67E8F9),
            Day(0xFFF0F9FF, 0xFFE9F4FA, 0xFFEEF6FB, 0xFF0E7490, 0xFF0E7490, 0xFF155E75, 0xFF1D4ED8, 0xFF0891B2)),
        // Aurora: deep teal with emerald.
        new("aurora",
            Night(0xFF0A1614, 0xFF08110F, 0xFF0B1B22, 0xFF122520, 0xFFECFDF5, 0xFF9FB8B0, 0xFF34D399, 0xFF6EE7B7, 0xFF10B981, 0xFF04130F, 0xFF38BDF8, 0xFF5EEAD4),
            Day(0xFFECFDF5, 0xFFE6F7F0, 0xFFEAF6F8, 0xFF047857, 0xFF047857, 0xFF065F46, 0xFF0369A1, 0xFF059669)),
        // Crimson: dark wine with rose.
        new("crimson",
            Night(0xFF1A1215, 0xFF150E11, 0xFF1C1014, 0xFF261A1E, 0xFFFDF2F4, 0xFFB8A4AA, 0xFFFB7185, 0xFFFDA4AF, 0xFFF43F5E, 0xFF1A0A0E, 0xFF38BDF8, 0xFFFDA4AF),
            Day(0xFFFFF1F2, 0xFFFCEBEE, 0xFFFDF2F4, 0xFFBE123C, 0xFFBE123C, 0xFF9F1239, 0xFF0369A1, 0xFFE11D48)),
    ];

    public static HubTheme Current { get; private set; } = All[0];

    public static bool IsLight { get; private set; }

    /// <summary>Raised after the brushes changed (code-drawn visuals redraw, windows update their caption).</summary>
    public static event Action? Changed;

    public static HubTheme Find(string? id) =>
        All.FirstOrDefault(t => string.Equals(t.Id, id, StringComparison.OrdinalIgnoreCase)) ?? All[0];

    public static AppearanceMode ParseMode(string? value) =>
        Enum.TryParse(value, ignoreCase: true, out AppearanceMode mode) ? mode : AppearanceMode.Night;

    /// <summary>True when Windows apps are set to light mode (HKCU ... Personalize\AppsUseLightTheme = 1).</summary>
    public static bool SystemUsesLightMode()
    {
        using RegistryKey? key = Registry.CurrentUser.OpenSubKey(@"Software\Microsoft\Windows\CurrentVersion\Themes\Personalize");
        return key?.GetValue("AppsUseLightTheme") is int value && value == 1;
    }

    public static void Apply(string? id, AppearanceMode mode)
    {
        HubTheme theme = Find(id);
        bool light = mode switch
        {
            AppearanceMode.Day => true,
            AppearanceMode.Night => false,
            _ => SystemUsesLightMode(),
        };
        ThemeColors colors = theme.For(light);
        ResourceDictionary resources = Application.Current.Resources;
        Set(resources, "TextBrush", colors.Text);
        Set(resources, "MutedBrush", colors.Muted);
        Set(resources, "AccentBrush", colors.Accent);
        Set(resources, "OnAccentBrush", colors.OnAccent);
        Set(resources, "InfoBrush", colors.Info);
        Set(resources, "SuccessBrush", colors.Success);
        Set(resources, "WarningBrush", colors.Warning);
        Set(resources, "CriticalBrush", colors.Critical);
        Set(resources, "FocusBrush", colors.Focus);
        Set(resources, "CardBorderBrush", colors.CardBorder);
        Set(resources, "GlassCardBrush", colors.GlassCard);
        Set(resources, "GlassStrongBrush", colors.GlassStrong);
        Set(resources, "SubtleFillBrush", colors.SubtleFill);
        Set(resources, "HoverFillBrush", colors.HoverFill);
        Set(resources, "SelectedFillBrush", colors.SelectedFill);
        Set(resources, "TrackBrush", colors.Track);
        Set(resources, "ScrimBrush", colors.Scrim);
        SetStops(resources, "WindowTintBrush", colors.WindowTint);
        SetStops(resources, "WindowSolidBrush", colors.WindowSolid);
        SetStops(resources, "AccentGradientBrush", colors.AccentGradient);
        if (resources["CardShadow"] is DropShadowEffect template)
        {
            DropShadowEffect shadow = template.CloneCurrentValue();
            shadow.Opacity = colors.ShadowOpacity;
            shadow.Freeze();
            resources["CardShadow"] = shadow;
        }
        // Fluent controls (ComboBox, CheckBox, Slider, TextBox) follow day / night and the theme accent.
        Application.Current.ThemeMode = light ? ThemeMode.Light : ThemeMode.Dark;
        // Fluent resolves its accent through the SystemColors keys; app-level entries for the same keys win.
        (ResourceKey Color, ResourceKey Brush)[] accentKeys =
        [
            (SystemColors.AccentColorKey, SystemColors.AccentColorBrushKey),
            (SystemColors.AccentColorLight1Key, SystemColors.AccentColorLight1BrushKey),
            (SystemColors.AccentColorLight2Key, SystemColors.AccentColorLight2BrushKey),
            (SystemColors.AccentColorLight3Key, SystemColors.AccentColorLight3BrushKey),
            (SystemColors.AccentColorDark1Key, SystemColors.AccentColorDark1BrushKey),
            (SystemColors.AccentColorDark2Key, SystemColors.AccentColorDark2BrushKey),
            (SystemColors.AccentColorDark3Key, SystemColors.AccentColorDark3BrushKey),
        ];
        foreach ((ResourceKey colorKey, ResourceKey brushKey) in accentKeys)
        {
            resources[colorKey] = colors.Accent;
            var accentBrush = new SolidColorBrush(colors.Accent);
            accentBrush.Freeze();
            resources[brushKey] = accentBrush;
        }

        BrushCache.ClearDerived();
        Current = theme;
        IsLight = light;
        Changed?.Invoke();
    }

    // Styles freeze the brushes they use, so a theme switch puts new frozen brushes under the same keys
    // (Application.Resources wins over the merged Theme.xaml); views reference them with DynamicResource.
    private static void Set(ResourceDictionary resources, string key, Color color)
    {
        var brush = new SolidColorBrush(color);
        brush.Freeze();
        resources[key] = brush;
    }

    private static void SetStops(ResourceDictionary resources, string key, Color[] colors)
    {
        if (resources[key] is GradientBrush template)
        {
            GradientBrush brush = template.CloneCurrentValue();
            for (int i = 0; i < brush.GradientStops.Count && i < colors.Length; i++)
            {
                brush.GradientStops[i].Color = colors[i];
            }
            brush.Freeze();
            resources[key] = brush;
        }
    }
}
