using System.Collections.ObjectModel;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.InGame;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Core.Profiles;
using ZeloraPulse.Core.Settings;

namespace ZeloraPulse.Core.Persistence;

/// <summary>
/// Loads and saves everything the user configures (settings, layouts, profiles, alert rules)
/// and publishes runtime.json for the overlay renderers. Seeds defaults on first run and
/// recovers from corrupt files by falling back to defaults (errors are reported, not thrown).
/// </summary>
public sealed class Workspace
{
    public Workspace(AppDataPaths paths)
    {
        Paths = paths;
    }

    public AppDataPaths Paths { get; }

    public AppSettings Settings { get; private set; } = new();

    public ObservableCollection<OverlayLayout> Layouts { get; } = [];

    public ProfileManager Profiles { get; } = new();

    public AlertEngine Alerts { get; } = new();

    public List<string> LoadErrors { get; } = [];

    /// <summary>Supplies the UI language and overlay strings for runtime.json (set by the UI layer).</summary>
    public Func<RuntimeLocalization>? Localization { get; set; }

    /// <summary>Benchmark badge state published to the overlays (set by the UI layer).</summary>
    public RuntimeBenchmark Benchmark { get; set; } = new();

    /// <summary>Current overlay notification (set by the UI layer; expires by itself).</summary>
    public RuntimeNotice? Notice { get; set; }

    public void Load()
    {
        Paths.EnsureCreated();
        LoadErrors.Clear();

        Settings = JsonStore.TryLoad(Paths.Settings, ZeloraJsonContext.Default.AppSettings, out string? error) ?? new AppSettings();
        Report(error);
        MergeMissingHotkeys(Settings);

        Layouts.Clear();
        foreach (string file in Directory.EnumerateFiles(Paths.Layouts, "*.json").Order(StringComparer.OrdinalIgnoreCase))
        {
            OverlayLayout? layout = JsonStore.TryLoad(file, ZeloraJsonContext.Default.OverlayLayout, out error);
            Report(error);
            if (layout is not null && Layouts.All(l => l.Id != layout.Id))
            {
                Layouts.Add(LayoutTools.Normalize(layout));
            }
        }
        // Built-in layouts: all on the first run; afterwards only ones added in a newer version (e.g. "bar" in 0.7.0),
        // each offered once so a layout the user deleted does not come back.
        var seeded = new HashSet<string>(Settings.SeededLayouts.Split(',', StringSplitOptions.RemoveEmptyEntries | StringSplitOptions.TrimEntries),
                                         StringComparer.Ordinal);
        if (Layouts.Count > 0 && seeded.Count == 0)
        {
            seeded.UnionWith(LayoutTools.LegacyDefaultIds);
        }
        foreach (OverlayLayout layout in LayoutTools.CreateDefaults())
        {
            if (seeded.Add(layout.Id) && Layouts.All(l => l.Id != layout.Id))
            {
                Layouts.Add(layout);
                SaveLayout(layout);
            }
        }
        Settings.SeededLayouts = string.Join(',', seeded.Order(StringComparer.Ordinal));

        ProfileStore profiles = JsonStore.TryLoad(Paths.Profiles, ZeloraJsonContext.Default.ProfileStore, out error) ?? ProfileStore.CreateDefaults();
        Report(error);
        foreach (GameProfile p in profiles.Profiles.Where(p => FindLayout(p.LayoutId) is null))
        {
            p.LayoutId = Layouts[0].Id;
        }
        Profiles.AutoSwitch = Settings.AutoSwitchProfiles;
        Profiles.Load(profiles, Settings.ActiveProfileId);

        AlertRuleStore alerts = JsonStore.TryLoad(Paths.Alerts, ZeloraJsonContext.Default.AlertRuleStore, out error) ?? AlertRuleStore.CreateDefaults();
        Report(error);
        Alerts.Rules.Clear();
        foreach (AlertRule rule in alerts.Rules)
        {
            Alerts.Rules.Add(rule);
        }
        SaveAll();
    }

    public OverlayLayout? FindLayout(string id) => Layouts.FirstOrDefault(l => l.Id == id);

    public OverlayLayout ActiveLayout =>
        (Profiles.ActiveProfile is { } p ? FindLayout(p.LayoutId) : null) ?? Layouts[0];

    public void SaveSettings()
    {
        Settings.AutoSwitchProfiles = Profiles.AutoSwitch;
        Settings.ActiveProfileId = Profiles.ActiveProfile?.Id ?? Settings.ActiveProfileId;
        JsonStore.Save(Paths.Settings, Settings, ZeloraJsonContext.Default.AppSettings);
    }

    public void SaveProfiles() => JsonStore.Save(Paths.Profiles, Profiles.ToStore(), ZeloraJsonContext.Default.ProfileStore);

    public void SaveAlerts() => JsonStore.Save(Paths.Alerts, new AlertRuleStore { Rules = [.. Alerts.Rules] }, ZeloraJsonContext.Default.AlertRuleStore);

    public void SaveLayout(OverlayLayout layout) =>
        JsonStore.Save(Paths.LayoutFile(layout.Id), LayoutTools.Normalize(layout), ZeloraJsonContext.Default.OverlayLayout);

    public void SaveAll()
    {
        SaveSettings();
        SaveProfiles();
        SaveAlerts();
        PublishRuntimeState();
    }

    public OverlayLayout AddLayout(OverlayLayout layout)
    {
        while (FindLayout(layout.Id) is not null)
        {
            layout.Id = Guid.NewGuid().ToString("N")[..12];
        }
        LayoutTools.Normalize(layout);
        Layouts.Add(layout);
        SaveLayout(layout);
        return layout;
    }

    public bool DeleteLayout(OverlayLayout layout)
    {
        if (Layouts.Count <= 1)
        {
            return false;
        }
        Layouts.Remove(layout);
        string file = Paths.LayoutFile(layout.Id);
        if (File.Exists(file))
        {
            File.Delete(file);
        }
        Profiles.ReplaceLayout(layout.Id, Layouts[0].Id);
        SaveProfiles();
        PublishRuntimeState();
        return true;
    }

    public OverlayLayout ImportLayout(string path)
    {
        OverlayLayout layout = JsonStore.TryLoad(path, ZeloraJsonContext.Default.OverlayLayout, out string? error)
            ?? throw new InvalidDataException(error ?? path);
        return AddLayout(layout);
    }

    public void ExportLayout(OverlayLayout layout, string path) =>
        JsonStore.Save(path, LayoutTools.Normalize(layout), ZeloraJsonContext.Default.OverlayLayout);

    /// <summary>Writes runtime.json: the contract read by the overlay renderers.</summary>
    public void PublishRuntimeState()
    {
        GameProfile? profile = Profiles.ActiveProfile;
        OverlayLayout layout = ActiveLayout;
        var state = new RuntimeState
        {
            ActiveProfileId = profile?.Id ?? string.Empty,
            ActiveLayoutId = layout.Id,
            ActiveLayoutPath = Paths.LayoutFile(layout.Id),
            OverlayVisible = Settings.OverlayVisible,
            OverlayEnabledForProfile = profile?.OverlayEnabled ?? true,
            OverlayFocusMode = Settings.OverlayFocusMode,
            OverlayHideFromCapture = Settings.OverlayHideFromCapture,
            HubProcessId = Environment.ProcessId,
            UpdatedUtc = DateTime.UtcNow,
            InGame = new RuntimeInGame
            {
                Mode = Settings.InGameOverlayMode,
                AllowedProcesses = HookPolicy.AllowedProcesses(Settings.InGameOverlayMode, Profiles.Profiles, Settings.HookBlacklist),
            },
            Benchmark = Benchmark,
            Notice = Notice is { } n && n.ExpiresUtc > DateTime.UtcNow ? n : null,
        };
        foreach (MetricDefinition metric in MetricCatalog.All)
        {
            AlertSeverity severity = Alerts.SeverityOf(metric.Id);
            if (severity != AlertSeverity.Normal)
            {
                state.Alerts.Add(new RuntimeAlert { Metric = metric.Id, Severity = severity });
            }
        }
        if (Localization?.Invoke() is { } loc)
        {
            state.Language = loc.Language;
            state.NumberFormat = new RuntimeNumberFormat { DecimalSeparator = loc.DecimalSeparator, GroupSeparator = loc.GroupSeparator };
            foreach ((string key, string value) in loc.Strings)
            {
                state.Strings[key] = value;
            }
        }
        JsonStore.Save(Paths.Runtime, state, ZeloraJsonContext.Default.RuntimeState);
    }

    private void Report(string? error)
    {
        if (error is not null)
        {
            LoadErrors.Add(error);
        }
    }

    private static void MergeMissingHotkeys(AppSettings settings)
    {
        foreach (var binding in Hotkeys.HotkeyBinding.CreateDefaults())
        {
            if (settings.Hotkeys.All(h => h.Action != binding.Action))
            {
                settings.Hotkeys.Add(binding);
            }
        }
    }
}
