using System.ComponentModel;
using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Threading;
using ZeloraTuner.Core.Alerts;
using ZeloraTuner.Core.Benchmarks;
using ZeloraTuner.Core.Hotkeys;
using ZeloraTuner.Core.Metrics;
using ZeloraTuner.Core.Persistence;
using ZeloraTuner.Core.Profiles;
using ZeloraTuner.Core.Settings;
using ZeloraTuner.DesktopHub.Infrastructure;
using ZeloraTuner.Localization;
using ZeloraTuner.Telemetry;

namespace ZeloraTuner.DesktopHub.Services;

/// <summary>Composition root: owns every service and the cross-module wiring of the hub.</summary>
public sealed class AppServices : IDisposable
{
    public AppServices(AppDataPaths? paths = null)
    {
        Workspace = new Workspace(paths ?? new AppDataPaths());
        Workspace.Load();
        Loc.Instance.SetLanguage(Workspace.Settings.Language);

        History = new MetricHistoryStore();
        Telemetry = new TelemetryService(Workspace.Settings.PollIntervalMs);
        Telemetry.AddConsumer(History);
        Telemetry.AddConsumer(Benchmark);
        Telemetry.AddFrameConsumer(Benchmark);
        Live = new LiveData(Telemetry, History, Workspace.Alerts, Workspace.Profiles);
        Saver = new SaveScheduler(Workspace);
        Overlay = new OverlayHost(Workspace.Paths);
        InGame = new InGameOverlayService(Workspace, Live, Toasts);
        Companion = new CompanionService(this);
        Updates = new UpdateService(Workspace.Settings, Toasts);
        _benchmarkTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(500) };
        _benchmarkTimer.Tick += (_, _) => CheckBenchmarkDuration();
        Workspace.Localization = BuildRuntimeLocalization;

        Live.AlertTransitions += OnAlertTransitions;
        Live.AlertsCleared += PublishRuntimeNow;
        Loc.Instance.LanguageChanged += () => Saver.Request(SaveTarget.Runtime);
        Workspace.Profiles.ActiveProfileChanged += OnActiveProfileChanged;
        Workspace.Settings.PropertyChanged += OnSettingChanged;
        Hotkeys.Pressed += OnHotkey;
    }

    public Workspace Workspace { get; }
    public AppSettings Settings => Workspace.Settings;
    public ProfileManager Profiles => Workspace.Profiles;
    public AlertEngine Alerts => Workspace.Alerts;
    public TelemetryService Telemetry { get; }
    public MetricHistoryStore History { get; }
    public LiveData Live { get; }
    public GlobalHotkeyService Hotkeys { get; } = new();
    public ToastService Toasts { get; } = new();
    public AlertSoundPlayer Sound { get; } = new();
    public SaveScheduler Saver { get; }
    public OverlayHost Overlay { get; }
    public InGameOverlayService InGame { get; }
    public CompanionService Companion { get; }
    public UpdateService Updates { get; }
    public BenchmarkRecorder Benchmark { get; } = new();
    public BenchmarkResult? LastBenchmark { get; private set; }

    /// <summary>Raised on the UI thread when a benchmark starts or stops.</summary>
    public event Action? BenchmarkChanged;

    private readonly DispatcherTimer _benchmarkTimer;

    /// <summary>Raised when the "show hub" hotkey is pressed.</summary>
    public event Action? ShowHubRequested;

    public void Start(Window mainWindow)
    {
        Hotkeys.Attach(mainWindow);
        Hotkeys.Apply(Settings.Hotkeys);
        Telemetry.Start();
        Live.Start();
        PublishRuntimeNow();
        if (Settings.ExternalOverlayEnabled)
        {
            Overlay.Start();
        }
        InGame.Start();
        Companion.Start();
        Updates.Start();
        if (Workspace.LoadErrors.Count > 0)
        {
            Toasts.Show(Loc.Get("Msg_LoadErrors") + " " + string.Join(", ", Workspace.LoadErrors), AlertSeverity.Warning);
        }
    }

    public void ApplyHotkeys()
    {
        Hotkeys.Apply(Settings.Hotkeys);
        Saver.Request(SaveTarget.Settings);
    }

    public void ToggleOverlay()
    {
        Settings.OverlayVisible = !Settings.OverlayVisible;
        Notify(Loc.Get(Settings.OverlayVisible ? "Toast_OverlayShown" : "Toast_OverlayHidden"));
    }

    /// <summary>
    /// Feedback for actions triggered from inside a game: an in-app toast plus a short notice drawn
    /// by the overlays (the hub window is usually not visible while playing).
    /// </summary>
    public void Notify(string text, AlertSeverity severity = AlertSeverity.Normal)
    {
        Toasts.Show(text, severity);
        Workspace.Notice = new RuntimeNotice { Text = text, Severity = severity, ExpiresUtc = DateTime.UtcNow.AddSeconds(2.5) };
        PublishRuntimeNow();
        var clear = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2.7) };
        clear.Tick += (_, _) =>
        {
            clear.Stop();
            if (Workspace.Notice is { } n && n.ExpiresUtc <= DateTime.UtcNow)
            {
                Workspace.Notice = null;
                PublishRuntimeNow();
            }
        };
        clear.Start();
    }

    // ------------------------------------------------------------------ benchmark -------

    public void ToggleBenchmark()
    {
        if (Benchmark.IsRecording)
        {
            StopBenchmark();
            return;
        }
        ref readonly ZeloraTuner.Telemetry.Interop.FrameStats frame = ref Live.Current.Frame;
        if (!Live.HasData || frame.TargetPid == 0)
        {
            Notify(Loc.Get("Bench_NoGame"), AlertSeverity.Warning);
            return;
        }
        Benchmark.Start(frame.TargetPid, Live.TargetProcess, Profiles.ActiveProfile?.Name ?? string.Empty);
        Workspace.Benchmark = new RuntimeBenchmark { Recording = true, StartedUtc = Benchmark.StartedUtc, Label = Loc.Get("Bench_RecLabel") };
        _benchmarkTimer.Start();
        Notify(Loc.Format("Bench_Started", Live.TargetProcess));
        BenchmarkChanged?.Invoke();
    }

    public void StopBenchmark()
    {
        _benchmarkTimer.Stop();
        BenchmarkResult? result;
        try
        {
            result = Benchmark.Stop(Workspace.Paths.Benchmarks);
        }
        catch (IOException ex)
        {
            Workspace.Benchmark = new RuntimeBenchmark();
            Notify(Loc.Format("Bench_WriteFailed", ex.Message), AlertSeverity.Warning);
            BenchmarkChanged?.Invoke();
            return;
        }
        Workspace.Benchmark = new RuntimeBenchmark();
        if (result is not null)
        {
            LastBenchmark = result;
            if (result.Frames == 0)
            {
                Notify(Loc.Get("Bench_NoFrames"), AlertSeverity.Warning);
            }
            else
            {
                Notify(Loc.Format("Bench_Saved", result.AverageFps.ToString("0.0", Loc.Instance.Culture),
                    result.OnePercentLowFps.ToString("0.0", Loc.Instance.Culture)));
            }
        }
        else
        {
            PublishRuntimeNow();
        }
        BenchmarkChanged?.Invoke();
    }

    private void CheckBenchmarkDuration()
    {
        int limit = Settings.BenchmarkDurationSeconds;
        if (Benchmark.IsRecording && limit > 0 && Benchmark.Elapsed.TotalSeconds >= limit)
        {
            StopBenchmark();
        }
    }

    public EngineStartResult StartEngine()
    {
        EngineStartResult result = EngineLauncher.Start(Settings.EngineExecutablePath, Loc.Instance.Culture.TwoLetterISOLanguageName, Settings.PingHost);
        switch (result)
        {
            case EngineStartResult.Started: Toasts.Show(Loc.Get("Conn_EngineStarting")); break;
            case EngineStartResult.NotFound: Toasts.Show(Loc.Get("Conn_EngineNotFound"), AlertSeverity.Warning); break;
            case EngineStartResult.Cancelled: Toasts.Show(Loc.Get("Conn_EngineStartCancelled"), AlertSeverity.Warning); break;
            default: Toasts.Show(Loc.Get("Conn_EngineNotFound"), AlertSeverity.Warning); break;
        }
        return result;
    }

    private void OnActiveProfileChanged(GameProfile profile)
    {
        Notify(Loc.Format("Toast_ProfileActivated", profile.Name));
        Saver.Request(SaveTarget.Settings);
        InGame.PolicyChanged();
    }

    private void OnSettingChanged(object? sender, PropertyChangedEventArgs e)
    {
        switch (e.PropertyName)
        {
            case nameof(AppSettings.Language):
                Loc.Instance.SetLanguage(Settings.Language);
                break;
            case nameof(AppSettings.PollIntervalMs):
                Telemetry.IntervalMs = Settings.PollIntervalMs;
                break;
            case nameof(AppSettings.AutoSwitchProfiles):
                Profiles.AutoSwitch = Settings.AutoSwitchProfiles;
                break;
            case nameof(AppSettings.OverlayVisible):
            case nameof(AppSettings.InGameOverlayMode):
            case nameof(AppSettings.OverlayFocusMode):
            case nameof(AppSettings.OverlayHideFromCapture):
                Saver.Request(SaveTarget.Runtime);
                break;
            case nameof(AppSettings.ExternalOverlayEnabled):
                if (Settings.ExternalOverlayEnabled)
                {
                    Overlay.Start();
                }
                else
                {
                    Overlay.Stop();
                }
                break;
        }
        Saver.Request(SaveTarget.Settings);
    }

    /// <summary>Writes runtime.json immediately (alert colours must reach the overlay without the save debounce).</summary>
    public void PublishRuntimeNow()
    {
        try
        {
            Workspace.PublishRuntimeState();
        }
        catch (IOException)
        {
            Saver.Request(SaveTarget.Runtime);
        }
        catch (UnauthorizedAccessException)
        {
            Saver.Request(SaveTarget.Runtime);
        }
    }

    /// <summary>Overlay texts in the current UI language, resolved from the resx tables.</summary>
    private static RuntimeLocalization BuildRuntimeLocalization()
    {
        CultureInfo culture = Loc.Instance.Culture;
        var strings = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (string key in OverlayStringKeys.All)
        {
            strings[key] = key == OverlayStringKeys.BottleneckCaption ? Loc.Get("Card_Bottleneck").ToUpper(culture) : Loc.Get(key);
        }
        return new RuntimeLocalization(culture.TwoLetterISOLanguageName, culture.NumberFormat.NumberDecimalSeparator,
            culture.NumberFormat.NumberGroupSeparator, strings);
    }

    private void OnAlertTransitions(IReadOnlyList<AlertTransition> transitions)
    {
        PublishRuntimeNow();
        foreach (AlertTransition t in transitions)
        {
            if (!t.Raised)
            {
                continue;
            }
            AlertRule rule = t.Rule;
            if (Settings.VisualAlerts && rule.ShowVisual)
            {
                Toasts.Show(Loc.Format("Alert_Raised", Loc.Get(MetricCatalog.Get(rule.Metric).LabelKey), DescribeValue(rule, t.Value)), rule.Severity);
            }
            if (Settings.SoundAlerts && !Settings.AlertsMuted && rule.PlaySound)
            {
                Sound.Play(rule.Severity);
            }
        }
    }

    public static string DescribeValue(AlertRule rule, float value)
    {
        MetricDefinition def = MetricCatalog.Get(rule.Metric);
        string op = rule.Op switch
        {
            CompareOp.Greater => ">",
            CompareOp.GreaterOrEqual => "≥",
            CompareOp.Less => "<",
            _ => "≤",
        };
        string current = MetricCatalog.Format(value, def.DefaultFormat, Loc.Instance.Culture);
        return $"{current} {def.Unit} ({op} {rule.Threshold.ToString("0.##", Loc.Instance.Culture)} {def.Unit})".Replace("  ", " ");
    }

    /// <summary>Runs a hotkey action (global hotkeys and the web companion).</summary>
    public void ExecuteHotkey(HotkeyAction action) => OnHotkey(action);

    private void OnHotkey(HotkeyAction action)
    {
        switch (action)
        {
            case HotkeyAction.ToggleOverlay:
                ToggleOverlay();
                break;
            case HotkeyAction.NextProfile:
                Profiles.Cycle(+1);
                break;
            case HotkeyAction.PreviousProfile:
                Profiles.Cycle(-1);
                break;
            case HotkeyAction.ShowHub:
                ShowHubRequested?.Invoke();
                break;
            case HotkeyAction.MuteAlerts:
                Settings.AlertsMuted = !Settings.AlertsMuted;
                Notify(Loc.Get(Settings.AlertsMuted ? "Alert_Muted" : "Alert_Unmuted"));
                break;
            case HotkeyAction.ToggleBenchmark:
                ToggleBenchmark();
                break;
        }
    }

    public void Dispose()
    {
        if (Benchmark.IsRecording)
        {
            StopBenchmark();
        }
        Companion.Dispose();
        Updates.Dispose();
        InGame.Dispose();
        Overlay.Dispose();
        Saver.Flush();
        Workspace.SaveAll();
        Live.Stop();
        Telemetry.Dispose();
        Hotkeys.Dispose();
    }
}
