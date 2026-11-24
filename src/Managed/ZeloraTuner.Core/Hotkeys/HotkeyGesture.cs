using System.Text;

namespace ZeloraTuner.Core.Hotkeys;

public enum HotkeyAction
{
    ToggleOverlay,
    NextProfile,
    PreviousProfile,
    ShowHub,
    MuteAlerts,
    ToggleBenchmark,
}

[Flags]
public enum HotkeyModifiers : uint
{
    None = 0,
    Alt = 0x1,      // MOD_ALT
    Control = 0x2,  // MOD_CONTROL
    Shift = 0x4,    // MOD_SHIFT
    Win = 0x8,      // MOD_WIN
}

public sealed class HotkeyBinding
{
    public HotkeyAction Action { get; set; }
    /// <summary>Gesture text such as "Ctrl+Shift+O"; empty = unassigned.</summary>
    public string Gesture { get; set; } = string.Empty;

    public static List<HotkeyBinding> CreateDefaults() =>
    [
        new() { Action = HotkeyAction.ToggleOverlay, Gesture = "Ctrl+Shift+O" },
        new() { Action = HotkeyAction.NextProfile, Gesture = "Ctrl+Shift+PageDown" },
        new() { Action = HotkeyAction.PreviousProfile, Gesture = "Ctrl+Shift+PageUp" },
        new() { Action = HotkeyAction.ShowHub, Gesture = "Ctrl+Shift+Z" },
        new() { Action = HotkeyAction.MuteAlerts, Gesture = "Ctrl+Shift+M" },
        new() { Action = HotkeyAction.ToggleBenchmark, Gesture = "Ctrl+Shift+B" },
    ];
}

/// <summary>Win32 global hotkey (RegisterHotKey modifiers + virtual-key code) with a stable text form.</summary>
public readonly record struct HotkeyGesture(HotkeyModifiers Modifiers, uint VirtualKey)
{
    private static readonly Dictionary<string, uint> NameToKey = BuildNames();
    private static readonly Dictionary<uint, string> KeyToName = NameToKey
        .GroupBy(kv => kv.Value)
        .ToDictionary(g => g.Key, g => g.First().Key);

    public bool IsEmpty => VirtualKey == 0;

    public override string ToString()
    {
        if (IsEmpty)
        {
            return string.Empty;
        }
        var sb = new StringBuilder();
        if (Modifiers.HasFlag(HotkeyModifiers.Control)) sb.Append("Ctrl+");
        if (Modifiers.HasFlag(HotkeyModifiers.Alt)) sb.Append("Alt+");
        if (Modifiers.HasFlag(HotkeyModifiers.Shift)) sb.Append("Shift+");
        if (Modifiers.HasFlag(HotkeyModifiers.Win)) sb.Append("Win+");
        sb.Append(KeyToName.TryGetValue(VirtualKey, out string? name) ? name : $"VK{VirtualKey:X2}");
        return sb.ToString();
    }

    public static bool IsSupportedKey(uint virtualKey) => KeyToName.ContainsKey(virtualKey);

    public static bool TryParse(string? text, out HotkeyGesture gesture)
    {
        gesture = default;
        if (string.IsNullOrWhiteSpace(text))
        {
            return false;
        }
        HotkeyModifiers modifiers = HotkeyModifiers.None;
        uint key = 0;
        foreach (string raw in text.Split('+', StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries))
        {
            switch (raw.ToUpperInvariant())
            {
                case "CTRL":
                case "CONTROL": modifiers |= HotkeyModifiers.Control; break;
                case "ALT": modifiers |= HotkeyModifiers.Alt; break;
                case "SHIFT": modifiers |= HotkeyModifiers.Shift; break;
                case "WIN": modifiers |= HotkeyModifiers.Win; break;
                default:
                    if (key != 0 || !NameToKey.TryGetValue(raw, out key))
                    {
                        if (raw.StartsWith("VK", StringComparison.OrdinalIgnoreCase) &&
                            uint.TryParse(raw.AsSpan(2), System.Globalization.NumberStyles.HexNumber, null, out uint vk) && key == 0)
                        {
                            key = vk;
                            break;
                        }
                        return false;
                    }
                    break;
            }
        }
        // A global hotkey without modifiers would steal the key from every game.
        if (key == 0 || (modifiers == HotkeyModifiers.None && !(key >= 0x70 && key <= 0x87)))
        {
            return false;
        }
        gesture = new HotkeyGesture(modifiers, key);
        return true;
    }

    private static Dictionary<string, uint> BuildNames()
    {
        var map = new Dictionary<string, uint>(StringComparer.OrdinalIgnoreCase);
        for (char c = 'A'; c <= 'Z'; c++) map[c.ToString()] = c;
        for (char c = '0'; c <= '9'; c++) map[c.ToString()] = c;
        for (uint f = 1; f <= 24; f++) map["F" + f] = 0x6F + f;
        for (uint n = 0; n <= 9; n++) map["NumPad" + n] = 0x60 + n;
        map["Space"] = 0x20;
        map["PageUp"] = 0x21;
        map["PageDown"] = 0x22;
        map["End"] = 0x23;
        map["Home"] = 0x24;
        map["Left"] = 0x25;
        map["Up"] = 0x26;
        map["Right"] = 0x27;
        map["Down"] = 0x28;
        map["Insert"] = 0x2D;
        map["Delete"] = 0x2E;
        map["Pause"] = 0x13;
        map["ScrollLock"] = 0x91;
        map["Multiply"] = 0x6A;
        map["Add"] = 0x6B;
        map["Subtract"] = 0x6D;
        map["Decimal"] = 0x6E;
        map["Divide"] = 0x6F;
        map["Tilde"] = 0xC0;
        return map;
    }
}
