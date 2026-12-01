using System.Collections.ObjectModel;
using System.Collections.Specialized;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Windows;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using Microsoft.Win32;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Benchmarks;
using ZeloraPulse.Core.Hotkeys;
using ZeloraPulse.Core.InGame;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Core.Profiles;
using ZeloraPulse.Core.Settings;
using ZeloraPulse.DesktopHub.Infrastructure;
using ZeloraPulse.DesktopHub.Services;
using ZeloraPulse.Localization;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.DesktopHub.ViewModels;

// ====================================================================== profiles ========

public sealed class ProfilesViewModel : ObservableObject
{
    private readonly AppServices _services;

    public ProfilesViewModel(AppServices services)
    {
        _services = services;
        AddCommand = new RelayCommand(Add);
        AddCurrentGameCommand = new RelayCommand(AddCurrentGame, () => !string.IsNullOrEmpty(services.Live.TargetProcess) && services.Live.HasData);
        DeleteCommand = new RelayCommand(Delete, () => Selected is { IsDefault: false });
        ActivateCommand = new RelayCommand(() => { if (Selected is not null) Manager.Activate(Selected); }, () => Selected is not null);

        foreach (GameProfile p in Profiles)
        {
            Track(p);
        }
        Profiles.CollectionChanged += OnProfilesChanged;
        Manager.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(ProfileManager.AutoSwitch))
            {
                services.Settings.AutoSwitchProfiles = Manager.AutoSwitch;
            }
        };
        Selected = Manager.ActiveProfile ?? Profiles.FirstOrDefault();
    }

    public ProfileManager Manager => _services.Profiles;
    public ObservableCollection<GameProfile> Profiles => Manager.Profiles;
    public ObservableCollection<OverlayLayout> Layouts => _services.Workspace.Layouts;

    public GameProfile? Selected
    {
        get;
        set
        {
            if (SetProperty(ref field, value))
            {
                OnPropertyChanged(nameof(ProcessNamesText));
                OnPropertyChanged(nameof(HasSelection));
            }
        }
    }

    public bool HasSelection => Selected is not null;

    /// <summary>Comma separated editor for <see cref="GameProfile.ProcessNames"/>.</summary>
    public string ProcessNamesText
    {
        get => Selected is null ? string.Empty : string.Join(", ", Selected.ProcessNames);
        set
        {
            if (Selected is null)
            {
                return;
            }
            string[] names = value.Split([',', ';'], StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries);
            Selected.ProcessNames.Clear();
            foreach (string n in names.Distinct(StringComparer.OrdinalIgnoreCase))
            {
                Selected.ProcessNames.Add(n);
            }
            _services.Saver.Request(SaveTarget.Profiles | SaveTarget.Runtime);
            _services.InGame.PolicyChanged();
            OnPropertyChanged();
        }
    }

    public ICommand AddCommand { get; }
    public ICommand AddCurrentGameCommand { get; }
    public ICommand DeleteCommand { get; }
    public ICommand ActivateCommand { get; }

    private void Add()
    {
        Selected = Manager.Add(Loc.Get("Prof_NewName"), _services.Workspace.Layouts[0].Id);
    }

    private void AddCurrentGame()
    {
        string process = _services.Live.TargetProcess;
        GameProfile? existing = Manager.FindForProcess(process);
        if (existing is not null)
        {
            Selected = existing;
            return;
        }
        GameProfile profile = Manager.Add(System.IO.Path.GetFileNameWithoutExtension(process), _services.Workspace.ActiveLayout.Id);
        profile.ProcessNames.Add(process);
        Selected = profile;
        Manager.Activate(profile, manual: false);
    }

    private void Delete()
    {
        if (Selected is not { IsDefault: false } profile)
        {
            return;
        }
        if (MessageBox.Show(Loc.Format("Msg_DeleteProfileConfirm", profile.Name), Loc.Get("Msg_ConfirmTitle"),
                MessageBoxButton.YesNo, MessageBoxImage.Warning) == MessageBoxResult.Yes)
        {
            Manager.Remove(profile);
            Selected = Manager.ActiveProfile;
        }
    }

    private void OnProfilesChanged(object? sender, NotifyCollectionChangedEventArgs e)
    {
        foreach (GameProfile p in e.NewItems?.OfType<GameProfile>() ?? [])
        {
            Track(p);
        }
        _services.Saver.Request(SaveTarget.Profiles);
    }

    private void Track(GameProfile profile) =>
        profile.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(GameProfile.IsDefault) && profile.IsDefault)
            {
                foreach (GameProfile other in Profiles.Where(p => !ReferenceEquals(p, profile)))
                {
                    other.IsDefault = false;
                }
            }
            if (ReferenceEquals(profile, Manager.ActiveProfile))
            {
                _services.Saver.Request(SaveTarget.Runtime);
            }
            if (e.PropertyName == nameof(GameProfile.InGameOverlay))
            {
                _services.Saver.Request(SaveTarget.Runtime);  // Vulkan layer allow-list
                _services.InGame.PolicyChanged();
            }
            _services.Saver.Request(SaveTarget.Profiles);
        };
}

// ====================================================================== alerts ==========

public sealed class AlertsViewModel : ObservableObject
{
    private readonly AppServices _services;

    public AlertsViewModel(AppServices services)
    {
        _services = services;
        MetricOptions = new ObservableCollection<LocalizedOption<MetricId>>(MetricCatalog.All.Select(d => new LocalizedOption<MetricId>(d.Id, d.LabelKey)));
        SeverityOptions = new ObservableCollection<LocalizedOption<AlertSeverity>>(
            [new(AlertSeverity.Warning, "Severity_Warning"), new(AlertSeverity.Critical, "Severity_Critical")]);
        OpOptions =
        [
            new OpOption(CompareOp.Greater, ">"),
            new OpOption(CompareOp.GreaterOrEqual, "≥"),
            new OpOption(CompareOp.Less, "<"),
            new OpOption(CompareOp.LessOrEqual, "≤"),
        ];
        AddCommand = new RelayCommand(() => Rules.Add(new AlertRule()));
        DeleteCommand = new RelayCommand(p => { if (p is AlertRule r) Rules.Remove(r); });
        TestSoundCommand = new RelayCommand(p => services.Sound.Play(p is AlertSeverity s ? s : AlertSeverity.Warning, force: true));

        foreach (AlertRule rule in Rules)
        {
            rule.PropertyChanged += OnRuleChanged;
        }
        Rules.CollectionChanged += (_, e) =>
        {
            foreach (AlertRule r in e.NewItems?.OfType<AlertRule>() ?? [])
            {
                r.PropertyChanged += OnRuleChanged;
            }
            services.Saver.Request(SaveTarget.Alerts);
        };
    }

    public sealed record OpOption(CompareOp Value, string Name);

    public ObservableCollection<AlertRule> Rules => _services.Alerts.Rules;
    public ObservableCollection<ActiveAlert> ActiveAlerts => _services.Alerts.ActiveAlerts;
    public ObservableCollection<LocalizedOption<MetricId>> MetricOptions { get; }
    public ObservableCollection<LocalizedOption<AlertSeverity>> SeverityOptions { get; }
    public IReadOnlyList<OpOption> OpOptions { get; }
    public AppSettings Settings => _services.Settings;
    public ICommand AddCommand { get; }
    public ICommand DeleteCommand { get; }
    public ICommand TestSoundCommand { get; }

    private void OnRuleChanged(object? sender, PropertyChangedEventArgs e) => _services.Saver.Request(SaveTarget.Alerts);
}

// ====================================================================== hotkeys =========

public sealed class HotkeyItem : ObservableObject
{
    public HotkeyItem(HotkeyBinding binding)
    {
        Binding = binding;
    }

    public HotkeyBinding Binding { get; }
    public HotkeyAction Action => Binding.Action;
    public string Name => Loc.Get("Action_" + Action);

    public string Gesture
    {
        get => Binding.Gesture;
        set
        {
            if (Binding.Gesture != value)
            {
                Binding.Gesture = value;
                OnPropertyChanged();
            }
        }
    }

    public HotkeyRegistration Status { get; set => SetProperty(ref field, value); }

    public string StatusText => Loc.Get("Hotkey_" + Status);

    public bool IsOk => Status is HotkeyRegistration.Registered or HotkeyRegistration.Unassigned;

    public void Refresh(HotkeyRegistration status)
    {
        Status = status;
        OnPropertyChanged(nameof(StatusText));
        OnPropertyChanged(nameof(IsOk));
        OnPropertyChanged(nameof(Name));
    }
}

public sealed class HotkeysViewModel : ObservableObject
{
    private readonly AppServices _services;

    public HotkeysViewModel(AppServices services)
    {
        _services = services;
        Items = new ObservableCollection<HotkeyItem>(services.Settings.Hotkeys.Select(b => new HotkeyItem(b)));
        ResetCommand = new RelayCommand(Reset);
        services.Hotkeys.StatusChanged += RefreshStatus;
        Loc.Instance.LanguageChanged += RefreshStatus;
        RefreshStatus();
    }

    public ObservableCollection<HotkeyItem> Items { get; }
    public ICommand ResetCommand { get; }

    public void BeginRecording() => _services.Hotkeys.Suspend();

    public void EndRecording() => _services.Hotkeys.Resume();

    public void SetGesture(HotkeyItem item, string gesture)
    {
        item.Gesture = gesture;
        _services.ApplyHotkeys();
    }

    private void Reset()
    {
        List<HotkeyBinding> defaults = HotkeyBinding.CreateDefaults();
        foreach (HotkeyItem item in Items)
        {
            item.Gesture = defaults.FirstOrDefault(d => d.Action == item.Action)?.Gesture ?? string.Empty;
        }
        _services.ApplyHotkeys();
    }

    private void RefreshStatus()
    {
        foreach (HotkeyItem item in Items)
        {
            item.Refresh(_services.Hotkeys.StatusOf(item.Action));
        }
    }
}

// ====================================================================== settings ========

/// <summary>Theme card on the Settings page: name, description, swatches and a screenshot of the theme.</summary>
public sealed class ThemeOption : ObservableObject
{
    public ThemeOption(HubTheme theme)
    {
        Theme = theme;
        Loc.Instance.LanguageChanged += () =>
        {
            OnPropertyChanged(nameof(Name));
            OnPropertyChanged(nameof(Description));
        };
        ThemeService.Changed += () =>
        {
            OnPropertyChanged(nameof(Preview));
            OnPropertyChanged(nameof(Swatches));
        };
    }

    public HubTheme Theme { get; }
    public string Id => Theme.Id;
    public string Name => Loc.Get("Theme_" + Theme.Id);
    public string Description => Loc.Get("ThemeDesc_" + Theme.Id);

    /// <summary>Background, card, accent and info colours of the variant matching the current day / night mode.</summary>
    public IReadOnlyList<SolidColorBrush> Swatches
    {
        get
        {
            ThemeColors c = Theme.For(ThemeService.IsLight);
            return [Frozen(c.WindowSolid[0]), Frozen(Color.FromRgb(c.GlassStrong.R, c.GlassStrong.G, c.GlassStrong.B)), Frozen(c.Accent), Frozen(c.Info)];
        }
    }

    /// <summary>Screenshot of the hub in this theme (day or night, following the current mode); null if not bundled.</summary>
    public ImageSource? Preview
    {
        get
        {
            try
            {
                var image = new BitmapImage();
                image.BeginInit();
                image.UriSource = new Uri(Theme.PreviewUri(ThemeService.IsLight), UriKind.Absolute);
                image.DecodePixelWidth = 480;
                image.CacheOption = BitmapCacheOption.OnLoad;
                image.EndInit();
                image.Freeze();
                return image;
            }
            catch (IOException)
            {
                return null;
            }
        }
    }

    private static SolidColorBrush Frozen(Color color)
    {
        var brush = new SolidColorBrush(color);
        brush.Freeze();
        return brush;
    }
}

public sealed class SettingsViewModel : ObservableObject
{
    private readonly AppServices _services;

    public SettingsViewModel(AppServices services)
    {
        _services = services;
        BrowseEngineCommand = new RelayCommand(BrowseEngine);
        OpenDataFolderCommand = new RelayCommand(() => Process.Start(new ProcessStartInfo(services.Workspace.Paths.Root) { UseShellExecute = true }));
        StartEngineCommand = new RelayCommand(() => services.StartEngine());
        RestartOverlayCommand = new RelayCommand(services.Overlay.Restart);
        FocusModeOptions = Options.ForEnum<OverlayFocusMode>("FocusMode_");
        AppearanceOptions = Options.ForEnum<AppearanceMode>("Appearance_");
        Themes = ThemeService.All.Select(t => new ThemeOption(t)).ToList();
        services.Workspace.Settings.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(AppSettings.Theme))
            {
                OnPropertyChanged(nameof(SelectedTheme));
            }
            else if (e.PropertyName == nameof(AppSettings.Appearance))
            {
                OnPropertyChanged(nameof(Appearance));
            }
        };
        InGameModeOptions = Options.ForEnum<InGameOverlayMode>("InGameMode_");
        ToggleBenchmarkCommand = new RelayCommand(services.ToggleBenchmark);
        RegenerateTokenCommand = new RelayCommand(services.Companion.RegenerateToken);
        CheckUpdatesCommand = new RelayCommand(() => _ = services.Updates.CheckAsync(manual: true), () => !services.Updates.IsBusy);
        InstallUpdateCommand = new RelayCommand(() => _ = services.Updates.InstallAsync(), () => services.Updates.IsAvailable && !services.Updates.IsBusy);
        ReleaseNotesCommand = new RelayCommand(services.Updates.OpenReleasePage);
        CopyUrlCommand = new RelayCommand(parameter =>
        {
            if (parameter is string { Length: > 0 } url)
            {
                Clipboard.SetText(url);
                services.Toasts.Show(Loc.Get("Web_Copied"));
            }
        });
        OpenBenchmarksCommand = new RelayCommand(() =>
        {
            Directory.CreateDirectory(services.Workspace.Paths.Benchmarks);
            Process.Start(new ProcessStartInfo(services.Workspace.Paths.Benchmarks) { UseShellExecute = true });
        });
        services.BenchmarkChanged += () =>
        {
            OnPropertyChanged(nameof(IsRecording));
            OnPropertyChanged(nameof(BenchmarkButtonText));
            OnPropertyChanged(nameof(LastBenchmarkText));
        };
        Loc.Instance.LanguageChanged += () =>
        {
            OnPropertyChanged(nameof(BenchmarkButtonText));
            OnPropertyChanged(nameof(LastBenchmarkText));
        };
        services.Live.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName is nameof(LiveData.Capabilities) or nameof(LiveData.Connection))
            {
                OnPropertyChanged(nameof(SourcesText));
                OnPropertyChanged(nameof(DroppedFrames));
            }
        };
    }

    public AppSettings Settings => _services.Settings;
    public IReadOnlyList<LanguageOption> Languages => Loc.Languages;
    public string DataFolder => _services.Workspace.Paths.Root;
    public string EngineResolvedPath => EngineLauncher.Resolve(Settings.EngineExecutablePath);
    public string Version => Assembly.GetExecutingAssembly().GetName().Version?.ToString(3) ?? "0.2.0";
    public string IpcVersion => $"{IpcConstants.MappingName} · v{IpcConstants.VersionMajor}.{IpcConstants.VersionMinor} · {LayoutGuard.TotalSize:N0} B";
    public long DroppedFrames => _services.Live.DroppedFrames;

    public string SourcesText
    {
        get
        {
            SourceFlags caps = _services.Live.Capabilities;
            if (caps == SourceFlags.None)
            {
                return "—";
            }
            return string.Join("  ", Enum.GetValues<SourceFlags>().Where(f => f != SourceFlags.None && caps.HasFlag(f)).Select(f => f.ToString()));
        }
    }

    public ICommand BrowseEngineCommand { get; }
    public ICommand OpenDataFolderCommand { get; }
    public ICommand StartEngineCommand { get; }
    public ICommand RestartOverlayCommand { get; }
    public OverlayHost Overlay => _services.Overlay;
    public ObservableCollection<LocalizedOption<OverlayFocusMode>> FocusModeOptions { get; }

    public ObservableCollection<LocalizedOption<AppearanceMode>> AppearanceOptions { get; }

    public IReadOnlyList<ThemeOption> Themes { get; }

    public ThemeOption SelectedTheme
    {
        get => Themes.FirstOrDefault(t => string.Equals(t.Id, _services.Workspace.Settings.Theme, StringComparison.OrdinalIgnoreCase)) ?? Themes[0];
        set
        {
            if (value is not null)
            {
                _services.Workspace.Settings.Theme = value.Id;
            }
        }
    }

    public AppearanceMode Appearance
    {
        get => ThemeService.ParseMode(_services.Workspace.Settings.Appearance);
        set => _services.Workspace.Settings.Appearance = value.ToString();
    }
    public ObservableCollection<LocalizedOption<InGameOverlayMode>> InGameModeOptions { get; }
    public InGameOverlayService InGame => _services.InGame;
    public ICommand ToggleBenchmarkCommand { get; }
    public ICommand RegenerateTokenCommand { get; }
    public ICommand CopyUrlCommand { get; }
    public CompanionService Companion => _services.Companion;
    public UpdateService Updates => _services.Updates;
    public ICommand CheckUpdatesCommand { get; }
    public ICommand InstallUpdateCommand { get; }
    public ICommand ReleaseNotesCommand { get; }
    public ICommand OpenBenchmarksCommand { get; }
    public bool IsRecording => _services.Benchmark.IsRecording;
    public string BenchmarkButtonText => Loc.Get(IsRecording ? "Bench_Stop" : "Bench_Start");
    public string BuiltInBlockedText => string.Join(", ", HookPolicy.BuiltInBlockedExecutables);

    public string LastBenchmarkText
    {
        get
        {
            BenchmarkResult? r = _services.LastBenchmark;
            if (r is null)
            {
                return "—";
            }
            if (r.Frames == 0)
            {
                return Loc.Get("Bench_NoFrames");
            }
            return Loc.Format("Bench_LastSummary", r.Game, r.DurationSeconds.ToString("0", Loc.Instance.Culture),
                r.AverageFps.ToString("0.0", Loc.Instance.Culture), r.OnePercentLowFps.ToString("0.0", Loc.Instance.Culture),
                r.PointOnePercentLowFps.ToString("0.0", Loc.Instance.Culture), r.Stutters);
        }
    }

    /// <summary>Comma separated editor for the user block list.</summary>
    public string HookBlacklistText
    {
        get => string.Join(", ", Settings.HookBlacklist);
        set
        {
            Settings.HookBlacklist = [.. value.Split([',', ';'], StringSplitOptions.TrimEntries | StringSplitOptions.RemoveEmptyEntries)
                .Distinct(StringComparer.OrdinalIgnoreCase)];
            _services.Saver.Request(SaveTarget.Settings | SaveTarget.Runtime);
            _services.InGame.PolicyChanged();
            OnPropertyChanged();
        }
    }

    private void BrowseEngine()
    {
        var dialog = new OpenFileDialog { Filter = Loc.Get("Set_ExeFilter"), FileName = EngineLauncher.ExecutableName, CheckFileExists = true };
        if (dialog.ShowDialog() == true)
        {
            Settings.EngineExecutablePath = dialog.FileName;
            OnPropertyChanged(nameof(EngineResolvedPath));
        }
    }
}
