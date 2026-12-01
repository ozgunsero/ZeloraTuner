using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Hotkeys;
using ZeloraPulse.Core.InGame;
using ZeloraPulse.Core.Metrics;

namespace ZeloraPulse.Core.Settings;

/// <summary>When the external overlay (mode A) is shown.</summary>
public enum OverlayFocusMode
{
    /// <summary>Only while the analysed game owns the foreground window.</summary>
    GameOnly,
    /// <summary>Over any foreground window, including the desktop (testing, streaming setups).</summary>
    Always,
}

public sealed class AppSettings : ObservableObject
{
    /// <summary>"tr", "en", "de" or "" = follow Windows.</summary>
    public string Language { get; set => SetProperty(ref field, value); } = string.Empty;
    /// <summary>Hub colour theme id ("pulse", "nebula", "glacier", "aurora", "crimson").</summary>
    public string Theme { get; set => SetProperty(ref field, value); } = "pulse";
    /// <summary>"System", "Day" or "Night" (default: night, the anthracite look).</summary>
    public string Appearance { get; set => SetProperty(ref field, value); } = "Night";
    /// <summary>Comma-separated ids of built-in layouts already added once (a deleted one is not re-added).</summary>
    public string SeededLayouts { get; set => SetProperty(ref field, value); } = string.Empty;
    public int PollIntervalMs { get; set => SetProperty(ref field, value); } = 100;
    public bool SoundAlerts { get; set => SetProperty(ref field, value); } = true;
    public bool VisualAlerts { get; set => SetProperty(ref field, value); } = true;
    public bool AlertsMuted { get; set => SetProperty(ref field, value); }
    public bool AutoSwitchProfiles { get; set => SetProperty(ref field, value); } = true;
    public bool OverlayVisible { get; set => SetProperty(ref field, value); } = true;
    public string ActiveProfileId { get; set => SetProperty(ref field, value); } = "default";
    /// <summary>Full path of ZeloraPulse.TelemetryHost.exe; empty = next to the hub.</summary>
    public string EngineExecutablePath { get; set => SetProperty(ref field, value); } = string.Empty;
    public string PingHost { get; set => SetProperty(ref field, value); } = "1.1.1.1";
    public bool ShowEditorGrid { get; set => SetProperty(ref field, value); } = true;
    /// <summary>Run the external overlay process (mode A) while the hub is open.</summary>
    public bool ExternalOverlayEnabled { get; set => SetProperty(ref field, value); } = true;
    public OverlayFocusMode OverlayFocusMode { get; set => SetProperty(ref field, value); } = OverlayFocusMode.GameOnly;
    /// <summary>Hide the overlay from screenshots, recordings and streams (WDA_EXCLUDEFROMCAPTURE).</summary>
    public bool OverlayHideFromCapture { get; set => SetProperty(ref field, value); }
    /// <summary>Where the in-game overlay (mode B) may run; anti-cheat titles always use mode A.</summary>
    public InGameOverlayMode InGameOverlayMode { get; set => SetProperty(ref field, value); } = InGameOverlayMode.WhitelistOnly;
    /// <summary>Register the Vulkan implicit layer (loaded by every Vulkan app, active only in allowed games).</summary>
    public bool VulkanLayerEnabled { get; set => SetProperty(ref field, value); }
    /// <summary>User additions to the block list (executable names, e.g. "mygame.exe").</summary>
    public List<string> HookBlacklist { get; set; } = [];
    /// <summary>Benchmark auto-stop in seconds; 0 = stop with the hotkey.</summary>
    public int BenchmarkDurationSeconds { get; set => SetProperty(ref field, value); } = 60;
    /// <summary>Run the web companion server (HTTP + WebSocket).</summary>
    public bool CompanionEnabled { get; set => SetProperty(ref field, value); }
    /// <summary>false = this PC only (127.0.0.1); true = every device on the local network.</summary>
    public bool CompanionLanAccess { get; set => SetProperty(ref field, value); }
    public int CompanionPort { get; set => SetProperty(ref field, value); } = 8787;
    /// <summary>Let companion clients trigger overlay / benchmark / profile actions.</summary>
    public bool CompanionAllowControl { get; set => SetProperty(ref field, value); }
    /// <summary>Access token (generated on first start; regenerate to revoke every client).</summary>
    public string CompanionToken { get; set => SetProperty(ref field, value); } = string.Empty;
    public List<HotkeyBinding> Hotkeys { get; set; } = HotkeyBinding.CreateDefaults();
    /// <summary>Look for a newer release on GitHub at start-up and every few hours (installing always asks first).</summary>
    public bool AutoCheckUpdates { get; set => SetProperty(ref field, value); } = true;
}

/// <summary>
/// State shared with the overlay renderers (Phase 3 external overlay / Phase 4 hook):
/// written to %APPDATA%\ZeloraPulse\runtime.json whenever it changes. Every field added after
/// schemaVersion 1 is optional for readers (they fall back to defaults).
/// </summary>
public sealed class RuntimeState
{
    public int SchemaVersion { get; set; } = 1;
    public string ActiveProfileId { get; set; } = string.Empty;
    public string ActiveLayoutId { get; set; } = string.Empty;
    public string ActiveLayoutPath { get; set; } = string.Empty;
    public bool OverlayVisible { get; set; } = true;
    public bool OverlayEnabledForProfile { get; set; } = true;
    public OverlayFocusMode OverlayFocusMode { get; set; }
    public bool OverlayHideFromCapture { get; set; }
    public int HubProcessId { get; set; }
    /// <summary>Two-letter UI language the strings below are in.</summary>
    public string Language { get; set; } = "en";
    public RuntimeNumberFormat NumberFormat { get; set; } = new();
    /// <summary>Metrics with an active alert (overlay colours them warning / critical).</summary>
    public List<RuntimeAlert> Alerts { get; set; } = [];
    /// <summary>Localized overlay texts keyed by resource name (see <see cref="OverlayStringKeys"/>).</summary>
    public Dictionary<string, string> Strings { get; set; } = [];
    public RuntimeInGame InGame { get; set; } = new();
    public RuntimeBenchmark Benchmark { get; set; } = new();
    public RuntimeNotice? Notice { get; set; }
    public DateTime UpdatedUtc { get; set; }
}

public sealed class RuntimeInGame
{
    public InGameOverlayMode Mode { get; set; }
    /// <summary>Executables the Vulkan layer may activate in ("*" = all except blocked).</summary>
    public List<string> AllowedProcesses { get; set; } = [];
}

public sealed class RuntimeBenchmark
{
    public bool Recording { get; set; }
    public DateTime StartedUtc { get; set; }
    /// <summary>Localized badge text ("REC" / "KAYIT" / "AUFN").</summary>
    public string Label { get; set; } = "REC";
}

/// <summary>Short notification drawn by the overlays (hotkey feedback while a game has focus).</summary>
public sealed class RuntimeNotice
{
    public string Text { get; set; } = string.Empty;
    public AlertSeverity Severity { get; set; }
    public DateTime ExpiresUtc { get; set; }
}

public sealed class RuntimeNumberFormat
{
    public string DecimalSeparator { get; set; } = ".";
    public string GroupSeparator { get; set; } = ",";
}

public sealed class RuntimeAlert
{
    public MetricId Metric { get; set; }
    public AlertSeverity Severity { get; set; }
}

/// <summary>Localization handed to the overlay renderers by the UI layer.</summary>
public sealed record RuntimeLocalization(string Language, string DecimalSeparator, string GroupSeparator, IReadOnlyDictionary<string, string> Strings);

/// <summary>Resource keys the native overlay reads from runtime.json "strings".</summary>
public static class OverlayStringKeys
{
    /// <summary>Computed by the hub: the "Card_Bottleneck" caption upper-cased in the UI culture.</summary>
    public const string BottleneckCaption = "Overlay_BottleneckCaption";

    /// <summary>Keys that are not per-metric (order matches the native OverlayStrings::FixedKeys).</summary>
    public static IReadOnlyList<string> Fixed { get; } =
    [
        "Metric_FrameTime",
        BottleneckCaption,
        "Bottleneck_NoData",
        "Bottleneck_Gpu",
        "Bottleneck_Cpu",
        "Bottleneck_FrameLimited",
        "Bottleneck_Balanced",
        "Bottleneck_Details",
    ];

    public static IEnumerable<string> All => MetricCatalog.All.Select(m => m.ShortKey).Concat(Fixed);
}

/// <summary>overlay-status.json, written by ZeloraPulse.Overlay.exe on every state change.</summary>
public sealed class OverlayStatus
{
    public int SchemaVersion { get; set; }
    public int ProcessId { get; set; }
    /// <summary>Starting, Visible, Disabled, WaitingForEngine, WaitingForGame, GameNotFocused, GraphicsError, Stopped.</summary>
    public string State { get; set; } = string.Empty;
    public int RefreshHz { get; set; }
    public int MonitorHz { get; set; }
    public string LayoutId { get; set; } = string.Empty;
    public uint TargetProcessId { get; set; }
    public bool ExclusiveFullscreen { get; set; }
    public bool SoftwareRendering { get; set; }
    public DateTime UpdatedUtc { get; set; }
}
