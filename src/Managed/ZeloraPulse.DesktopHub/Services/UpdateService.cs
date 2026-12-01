using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Reflection;
using System.Windows;
using System.Windows.Threading;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Settings;
using ZeloraPulse.Core.Updates;
using ZeloraPulse.Localization;

namespace ZeloraPulse.DesktopHub.Services;

public enum UpdateState
{
    Idle,
    Checking,
    UpToDate,
    Available,
    Downloading,
    Installing,
    Failed,
}

/// <summary>
/// Checks GitHub for a newer release (at start-up and every 6 hours when enabled), and — only after the
/// user confirms — downloads the single-file executable, verifies its SHA-256, swaps it in place of the
/// running file and restarts. A folder (zip) install cannot be swapped file by file, so there the
/// update button opens the release page instead.
/// </summary>
public sealed class UpdateService : ObservableObject, IDisposable
{
    public const string AfterUpdateArgument = "--after-update";
    private static readonly TimeSpan FirstCheckDelay = TimeSpan.FromSeconds(5);
    private static readonly TimeSpan CheckInterval = TimeSpan.FromHours(6);

    private readonly AppSettings _settings;
    private readonly ToastService _toasts;
    private readonly HttpClient _http;
    private readonly DispatcherTimer _timer;
    private CancellationTokenSource? _work;
    private UpdateState _state;
    private ReleaseInfo? _latest;
    private double _progress;
    private string _error = string.Empty;
    private bool _bannerVisible;

    public UpdateService(AppSettings settings, ToastService toasts)
    {
        _settings = settings;
        _toasts = toasts;
        CurrentVersion = UpdateFeed.CurrentVersion(Assembly.GetExecutingAssembly());
        _http = new HttpClient { Timeout = TimeSpan.FromMinutes(10) };
        // GitHub requires a User-Agent; a generic product token, nothing that identifies the user.
        _http.DefaultRequestHeaders.UserAgent.ParseAdd($"ZeloraPulse-Updater/{CurrentVersion}");
        _timer = new DispatcherTimer { Interval = FirstCheckDelay };
        _timer.Tick += async (_, _) =>
        {
            _timer.Interval = CheckInterval;
            if (_settings.AutoCheckUpdates)
            {
                await CheckAsync(manual: false);
            }
        };
        _settings.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName == nameof(AppSettings.AutoCheckUpdates) && _settings.AutoCheckUpdates && _state is UpdateState.Idle)
            {
                _ = CheckAsync(manual: false);
            }
        };
        Loc.Instance.LanguageChanged += () =>
        {
            OnPropertyChanged(nameof(StatusText));
            OnPropertyChanged(nameof(BannerText));
        };
    }

    public Version CurrentVersion { get; }

    /// <summary>The running file can be replaced in place (single-file build).</summary>
#pragma warning disable IL3000 // An empty Location is exactly the single-file signal we are testing for.
    public static bool IsSingleFile => string.IsNullOrEmpty(typeof(UpdateService).Assembly.Location);
#pragma warning restore IL3000

    public static string? ExecutablePath => Environment.ProcessPath;

    public static string DownloadFolder =>
        Path.Combine(Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData), "ZeloraPulse", "updates");

    public UpdateState State
    {
        get => _state;
        private set
        {
            if (SetProperty(ref _state, value))
            {
                OnPropertyChanged(nameof(StatusText));
                OnPropertyChanged(nameof(IsAvailable));
                OnPropertyChanged(nameof(IsBusy));
            }
        }
    }

    public ReleaseInfo? Latest => _latest;
    public bool IsAvailable => _state is UpdateState.Available or UpdateState.Failed && _latest is not null && _latest.Version > CurrentVersion;
    public bool IsBusy => _state is UpdateState.Checking or UpdateState.Downloading or UpdateState.Installing;

    public double Progress
    {
        get => _progress;
        private set
        {
            if (SetProperty(ref _progress, value))
            {
                OnPropertyChanged(nameof(StatusText));
            }
        }
    }

    public bool BannerVisible
    {
        get => _bannerVisible;
        private set => SetProperty(ref _bannerVisible, value);
    }

    public string BannerText => _latest is null ? string.Empty : Loc.Format("Upd_Banner", _latest.Version.ToString(3));

    public string StatusText => _state switch
    {
        UpdateState.Checking => Loc.Get("Upd_Checking"),
        UpdateState.UpToDate => Loc.Format("Upd_UpToDate", CurrentVersion.ToString(3)),
        UpdateState.Available => Loc.Format("Upd_Available", _latest!.Version.ToString(3), CurrentVersion.ToString(3)) +
                                 (IsSingleFile ? string.Empty : " " + Loc.Get("Upd_FolderMode")),
        UpdateState.Downloading => Loc.Format("Upd_Downloading", (_progress * 100).ToString("0", Loc.Instance.Culture)),
        UpdateState.Installing => Loc.Get("Upd_Installing"),
        UpdateState.Failed => _error,
        _ => Loc.Format("Upd_Idle", CurrentVersion.ToString(3)),
    };

    /// <summary>Set by the app when it was started by <see cref="AfterUpdateArgument"/> (the process id of the old version).</summary>
    public int? UpdatedFrom { get; set; }

    /// <summary>Removes the previous version's backup, schedules the automatic checks, reports a finished update.</summary>
    public void Start()
    {
        UpdateInstaller.Cleanup(IsSingleFile ? ExecutablePath : null, DownloadFolder);
        if (UpdatedFrom is not null)
        {
            _toasts.Show(Loc.Format("Upd_Updated", CurrentVersion.ToString(3)));
        }
        _timer.Start();
    }

    public async Task CheckAsync(bool manual)
    {
        if (IsBusy)
        {
            return;
        }
        State = UpdateState.Checking;
        _work = new CancellationTokenSource(TimeSpan.FromSeconds(30));
        try
        {
            ReleaseInfo? latest = await UpdateFeed.GetLatestAsync(_http, _work.Token);
            _latest = latest;
            OnPropertyChanged(nameof(Latest));
            OnPropertyChanged(nameof(BannerText));
            if (latest is not null && latest.Version > CurrentVersion)
            {
                State = UpdateState.Available;
                BannerVisible = true;
            }
            else
            {
                State = UpdateState.UpToDate;
                BannerVisible = false;
            }
        }
        catch (Exception ex) when (ex is UpdateException or OperationCanceledException or HttpRequestException)
        {
            _error = Loc.Format("Upd_CheckFailed", Describe(ex));
            State = manual ? UpdateState.Failed : UpdateState.Idle;
            if (manual)
            {
                _toasts.Show(_error, AlertSeverity.Warning);
            }
            Trace.TraceWarning("Zelora: update check failed: " + ex.Message);
        }
    }

    /// <summary>User confirmed: download, verify, swap and restart (or open the page for folder installs).</summary>
    public async Task InstallAsync()
    {
        if (_latest is null || IsBusy)
        {
            return;
        }
        string? executable = ExecutablePath;
        if (!IsSingleFile || executable is null)
        {
            OpenReleasePage();
            return;
        }
        if (!UpdateInstaller.CanWrite(Path.GetDirectoryName(executable)!))
        {
            Fail(Loc.Format("Upd_NotWritable", Path.GetDirectoryName(executable)!));
            return;
        }

        BannerVisible = false;
        Progress = 0;
        State = UpdateState.Downloading;
        _work = new CancellationTokenSource();
        try
        {
            var progress = new Progress<double>(p => Progress = p);
            string downloaded = await UpdateInstaller.DownloadAsync(_http, _latest, DownloadFolder, progress, _work.Token);
            State = UpdateState.Installing;
            UpdateInstaller.Install(executable, downloaded);
            Restart(executable);
        }
        catch (Exception ex) when (ex is UpdateException or OperationCanceledException or IOException or HttpRequestException)
        {
            Fail(Loc.Format("Upd_Failed", Describe(ex)));
            BannerVisible = true;
        }
    }

    public void Dismiss() => BannerVisible = false;

    public void OpenReleasePage()
    {
        string url = _latest?.PageUrl is { Length: > 0 } page ? page : $"https://github.com/{UpdateFeed.Repository}/releases/latest";
        try
        {
            Process.Start(new ProcessStartInfo(url) { UseShellExecute = true })?.Dispose();
        }
        catch (System.ComponentModel.Win32Exception)
        {
            // no default browser
        }
    }

    private void Restart(string executable)
    {
        var info = new ProcessStartInfo(executable) { UseShellExecute = false, WorkingDirectory = Path.GetDirectoryName(executable)! };
        string[] args = Environment.GetCommandLineArgs();
        for (int i = 1; i < args.Length; i++)
        {
            if (args[i] is AfterUpdateArgument or "--capture")
            {
                i++;   // skip the option and its value
                continue;
            }
            info.ArgumentList.Add(args[i]);
        }
        info.ArgumentList.Add(AfterUpdateArgument);
        info.ArgumentList.Add(Environment.ProcessId.ToString(System.Globalization.CultureInfo.InvariantCulture));
        Process.Start(info)?.Dispose();
        Application.Current.Shutdown();
    }

    private void Fail(string message)
    {
        _error = message;
        State = UpdateState.Failed;
        _toasts.Show(message, AlertSeverity.Warning);
    }

    private static string Describe(Exception ex) => ex switch
    {
        UpdateException { Error: UpdateError.ChecksumMismatch } => Loc.Get("Upd_ErrChecksum"),
        UpdateException { Error: UpdateError.ChecksumsMissing } => Loc.Get("Upd_ErrNoChecksums"),
        UpdateException { Error: UpdateError.NoExecutableAsset } => Loc.Get("Upd_ErrNoAsset"),
        UpdateException { Error: UpdateError.SizeMismatch } => Loc.Get("Upd_ErrIncomplete"),
        UpdateException { Error: UpdateError.Network } or HttpRequestException or OperationCanceledException => Loc.Get("Upd_ErrNetwork"),
        _ => ex.Message,
    };

    public void Dispose()
    {
        _timer.Stop();
        _work?.Cancel();
        _http.Dispose();
    }
}
