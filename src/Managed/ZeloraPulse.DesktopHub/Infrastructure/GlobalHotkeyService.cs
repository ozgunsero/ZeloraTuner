using System.Windows;
using System.Windows.Interop;
using ZeloraPulse.Core.Hotkeys;

namespace ZeloraPulse.DesktopHub.Infrastructure;

public enum HotkeyRegistration
{
    Unassigned,
    Registered,
    Conflict,
    Invalid,
    Duplicate,
}

/// <summary>
/// System-wide hotkeys through RegisterHotKey on the main window's HWND. They fire while
/// any game has focus (no keyboard hook, no injection: anti-cheat friendly).
/// </summary>
public sealed class GlobalHotkeyService : IDisposable
{
    private const int BaseId = 0x5A00;
    private readonly Dictionary<int, HotkeyAction> _registered = [];
    private readonly Dictionary<HotkeyAction, HotkeyRegistration> _status = [];
    private HwndSource? _source;
    private nint _hwnd;
    private IReadOnlyList<HotkeyBinding> _bindings = [];
    private bool _suspended;

    public event Action<HotkeyAction>? Pressed;

    public event Action? StatusChanged;

    public HotkeyRegistration StatusOf(HotkeyAction action) =>
        _status.TryGetValue(action, out HotkeyRegistration s) ? s : HotkeyRegistration.Unassigned;

    public void Attach(Window window)
    {
        _hwnd = new WindowInteropHelper(window).Handle;
        _source = HwndSource.FromHwnd(_hwnd);
        _source?.AddHook(WndProc);
    }

    public void Apply(IReadOnlyList<HotkeyBinding> bindings)
    {
        _bindings = bindings;
        if (!_suspended)
        {
            RegisterAll();
        }
    }

    /// <summary>Releases every hotkey (while the user records a new gesture).</summary>
    public void Suspend()
    {
        _suspended = true;
        UnregisterAll();
    }

    public void Resume()
    {
        _suspended = false;
        RegisterAll();
    }

    private void RegisterAll()
    {
        UnregisterAll();
        _status.Clear();
        var seen = new HashSet<HotkeyGesture>();
        int id = BaseId;
        foreach (HotkeyBinding binding in _bindings)
        {
            if (string.IsNullOrWhiteSpace(binding.Gesture))
            {
                _status[binding.Action] = HotkeyRegistration.Unassigned;
                continue;
            }
            if (!HotkeyGesture.TryParse(binding.Gesture, out HotkeyGesture gesture))
            {
                _status[binding.Action] = HotkeyRegistration.Invalid;
                continue;
            }
            if (!seen.Add(gesture))
            {
                _status[binding.Action] = HotkeyRegistration.Duplicate;
                continue;
            }
            if (_hwnd != 0 && NativeMethods.RegisterHotKey(_hwnd, id, (uint)gesture.Modifiers | NativeMethods.MOD_NOREPEAT, gesture.VirtualKey))
            {
                _registered[id] = binding.Action;
                _status[binding.Action] = HotkeyRegistration.Registered;
            }
            else
            {
                _status[binding.Action] = HotkeyRegistration.Conflict;
            }
            id++;
        }
        StatusChanged?.Invoke();
    }

    private void UnregisterAll()
    {
        foreach (int id in _registered.Keys)
        {
            NativeMethods.UnregisterHotKey(_hwnd, id);
        }
        _registered.Clear();
    }

    private nint WndProc(nint hwnd, int msg, nint wParam, nint lParam, ref bool handled)
    {
        if (msg == NativeMethods.WM_HOTKEY && _registered.TryGetValue((int)wParam, out HotkeyAction action))
        {
            handled = true;
            Pressed?.Invoke(action);
        }
        return 0;
    }

    public void Dispose()
    {
        UnregisterAll();
        _source?.RemoveHook(WndProc);
        _source = null;
    }
}
