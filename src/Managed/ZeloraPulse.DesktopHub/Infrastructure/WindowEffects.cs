using System.Windows;
using System.Windows.Interop;
using System.Windows.Media;

namespace ZeloraPulse.DesktopHub.Infrastructure;

/// <summary>Windows 11 DWM effects: dark caption, rounded corners and the acrylic system backdrop.</summary>
internal static class WindowEffects
{
    /// <summary>Dark or light caption / backdrop material, matching the hub theme.</summary>
    public static void SetDarkCaption(Window window, bool dark)
    {
        nint hwnd = new WindowInteropHelper(window).Handle;
        if (hwnd == 0)
        {
            return;
        }
        int value = dark ? 1 : 0;
        NativeMethods.DwmSetWindowAttribute(hwnd, NativeMethods.DWMWA_USE_IMMERSIVE_DARK_MODE, ref value, sizeof(int));
    }

    /// <summary>Returns true when the acrylic backdrop is active (Windows 11 22H2+).</summary>
    public static bool Apply(Window window)
    {
        nint hwnd = new WindowInteropHelper(window).Handle;
        if (hwnd == 0)
        {
            return false;
        }
        SetDarkCaption(window, !Services.ThemeService.IsLight);
        int corner = NativeMethods.DWMWCP_ROUND;
        NativeMethods.DwmSetWindowAttribute(hwnd, NativeMethods.DWMWA_WINDOW_CORNER_PREFERENCE, ref corner, sizeof(int));

        if (Environment.OSVersion.Version.Build < 22621)
        {
            return false;
        }
        int backdrop = NativeMethods.DWMSBT_TRANSIENTWINDOW;
        if (NativeMethods.DwmSetWindowAttribute(hwnd, NativeMethods.DWMWA_SYSTEMBACKDROP_TYPE, ref backdrop, sizeof(int)) != 0)
        {
            return false;
        }
        if (HwndSource.FromHwnd(hwnd) is { CompositionTarget: { } target })
        {
            target.BackgroundColor = Colors.Transparent;
        }
        var margins = new NativeMethods.Margins { Left = -1, Right = -1, Top = -1, Bottom = -1 };
        NativeMethods.DwmExtendFrameIntoClientArea(hwnd, ref margins);
        return true;
    }
}
