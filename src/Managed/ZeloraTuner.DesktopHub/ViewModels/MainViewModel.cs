using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Windows.Input;
using ZeloraTuner.Core.Common;
using ZeloraTuner.Core.Settings;
using ZeloraTuner.DesktopHub.Infrastructure;
using ZeloraTuner.DesktopHub.Services;
using ZeloraTuner.Localization;
using ZeloraTuner.Telemetry;
using ZeloraTuner.Telemetry.Interop;

namespace ZeloraTuner.DesktopHub.ViewModels;

public enum HubPage
{
    Dashboard,
    LayoutEditor,
    Profiles,
    Alerts,
    Hotkeys,
    Benchmarks,
    Settings,
    About,
}

public sealed class NavItem : ObservableObject
{
    public NavItem(HubPage page, string glyph, string key)
    {
        Page = page;
        Glyph = glyph;
        Key = key;
        Loc.Instance.LanguageChanged += () => OnPropertyChanged(nameof(Title));
    }

    public HubPage Page { get; }
    public string Glyph { get; }
    public string Key { get; }
    public string Title => Loc.Get(Key);
}

public sealed class MainViewModel : ObservableObject
{
    private readonly AppServices _services;
    private readonly Dictionary<HubPage, object> _pages = [];

    public MainViewModel(AppServices services)
    {
        _services = services;
        Nav =
        [
            new NavItem(HubPage.Dashboard, "", "Nav_Dashboard"),
            new NavItem(HubPage.LayoutEditor, "", "Nav_LayoutEditor"),
            new NavItem(HubPage.Profiles, "", "Nav_Profiles"),
            new NavItem(HubPage.Alerts, "", "Nav_Alerts"),
            new NavItem(HubPage.Hotkeys, "", "Nav_Hotkeys"),
            new NavItem(HubPage.Benchmarks, "", "Nav_Benchmarks"),
            new NavItem(HubPage.Settings, "", "Nav_Settings"),
            new NavItem(HubPage.About, "", "Nav_About"),
        ];
        StartEngineCommand = new RelayCommand(() => _services.StartEngine());
        ToggleOverlayCommand = new RelayCommand(_services.ToggleOverlay);
        InstallUpdateCommand = new RelayCommand(() => _ = _services.Updates.InstallAsync(), () => !_services.Updates.IsBusy);
        DismissUpdateCommand = new RelayCommand(_services.Updates.Dismiss);
        ReleaseNotesCommand = new RelayCommand(_services.Updates.OpenReleasePage);
        services.Live.PropertyChanged += OnLiveChanged;
        services.Settings.PropertyChanged += OnSettingsChanged;
        services.Profiles.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(services.Profiles.ActiveProfile))
            {
                OnPropertyChanged(nameof(ActiveProfileName));
            }
        };
        Loc.Instance.LanguageChanged += RaiseStatus;
        SelectedNav = Nav[0];
    }

    public ObservableCollection<NavItem> Nav { get; }

    public NavItem? SelectedNav
    {
        get;
        set
        {
            if (value is not null && SetProperty(ref field, value))
            {
                OnPropertyChanged(nameof(CurrentPage));
            }
        }
    }

    public object CurrentPage
    {
        get
        {
            HubPage page = SelectedNav?.Page ?? HubPage.Dashboard;
            if (!_pages.TryGetValue(page, out object? vm))
            {
                vm = page switch
                {
                    HubPage.Dashboard => new DashboardViewModel(_services),
                    HubPage.LayoutEditor => new LayoutEditorViewModel(_services),
                    HubPage.Profiles => new ProfilesViewModel(_services),
                    HubPage.Alerts => new AlertsViewModel(_services),
                    HubPage.Hotkeys => new HotkeysViewModel(_services),
                    HubPage.Benchmarks => new BenchmarksViewModel(_services),
                    HubPage.About => new AboutViewModel(_services),
                    _ => new SettingsViewModel(_services),
                };
                _pages[page] = vm;
            }
            return vm;
        }
    }

    /// <summary>Lets the window ask the editor about unsaved changes before navigating / closing.</summary>
    public LayoutEditorViewModel? Editor => _pages.TryGetValue(HubPage.LayoutEditor, out object? vm) ? (LayoutEditorViewModel)vm : null;

    public ICommand StartEngineCommand { get; }

    public ICommand ToggleOverlayCommand { get; }

    public ICommand InstallUpdateCommand { get; }

    public ICommand DismissUpdateCommand { get; }

    public ICommand ReleaseNotesCommand { get; }

    public UpdateService Updates => _services.Updates;

    public ObservableCollection<Toast> Toasts => _services.Toasts.Items;

    public LiveData Live => _services.Live;

    public OverlayHost Overlay => _services.Overlay;

    public string VersionText { get; } =
        $"v{System.Reflection.Assembly.GetExecutingAssembly().GetName().Version?.ToString(2) ?? "0"} · IPC v{IpcConstants.VersionMajor}.{IpcConstants.VersionMinor}";

    public string ConnectionText => _services.Live.Connection switch
    {
        ConnectionState.Connected => Loc.Get("Conn_Connected"),
        ConnectionState.Stale => Loc.Get("Conn_Stale"),
        _ => Loc.Get("Conn_Disconnected"),
    };

    public bool IsConnected => _services.Live.Connection == ConnectionState.Connected;

    public bool IsStale => _services.Live.Connection == ConnectionState.Stale;

    /// <summary>Engine runs but without ETW (not elevated): frame analysis unavailable.</summary>
    public bool EtwMissing => IsConnected && (_services.Live.Capabilities & SourceFlags.EtwPresent) == 0;

    public string ActiveProfileName => _services.Profiles.ActiveProfile?.Name ?? string.Empty;

    public bool OverlayVisible => _services.Settings.OverlayVisible;

    public string OverlayStateText => Loc.Get(OverlayVisible ? "Dash_OverlayVisible" : "Dash_OverlayHidden");

    private void OnLiveChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(LiveData.Connection) or nameof(LiveData.Capabilities))
        {
            RaiseStatus();
        }
    }

    private void OnSettingsChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(AppSettings.OverlayVisible))
        {
            OnPropertyChanged(nameof(OverlayVisible));
            OnPropertyChanged(nameof(OverlayStateText));
        }
    }

    private void RaiseStatus()
    {
        OnPropertyChanged(nameof(ConnectionText));
        OnPropertyChanged(nameof(IsConnected));
        OnPropertyChanged(nameof(IsStale));
        OnPropertyChanged(nameof(EtwMissing));
        OnPropertyChanged(nameof(OverlayStateText));
    }
}
