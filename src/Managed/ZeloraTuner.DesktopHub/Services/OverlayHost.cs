using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Threading;
using System.Windows.Threading;
using ZeloraTuner.Core.Common;
using ZeloraTuner.Core.Persistence;
using ZeloraTuner.Core.Settings;
using ZeloraTuner.Localization;

namespace ZeloraTuner.DesktopHub.Services;

public enum OverlayHostState
{
    Off,
    NotFound,
    Starting,
    Running,
    Crashed,
}

/// <summary>
/// Owns ZeloraTuner.Overlay.exe (external overlay, mode A): starts it with the hub, passes the
/// hub's process id so the overlay exits with it, restarts it after a crash (max 3 times per
/// minute) and surfaces its overlay-status.json as localized text. The overlay runs without
/// admin rights; only the telemetry engine needs elevation.
/// </summary>
public sealed class OverlayHost : ObservableObject, IDisposable
{
    public const string ExecutableName = "ZeloraTuner.Overlay.exe";
    private const string QuitEventName = @"Local\ZeloraTuner_Overlay_Quit";
    private const int MaxRestartsPerMinute = 3;

    private readonly AppDataPaths _paths;
    private readonly DispatcherTimer _poll;
    private readonly Queue<long> _restarts = new();
    private Process? _process;
    private DateTime _statusStamp;
    private bool _stopping;

    public OverlayHost(AppDataPaths paths)
    {
        _paths = paths;
        _poll = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        _poll.Tick += (_, _) => Poll();
        Loc.Instance.LanguageChanged += () => OnPropertyChanged(nameof(StatusText));
    }

    public static string ExecutablePath => Path.Combine(AppContext.BaseDirectory, ExecutableName);

    public OverlayHostState State
    {
        get;
        private set
        {
            if (SetProperty(ref field, value))
            {
                OnPropertyChanged(nameof(StatusText));
            }
        }
    }

    public OverlayStatus? Status { get; private set; }

    /// <summary>One-line localized description for the settings page / title bar tooltip.</summary>
    public string StatusText
    {
        get
        {
            switch (State)
            {
                case OverlayHostState.Off: return Loc.Get("OverlayState_Off");
                case OverlayHostState.NotFound: return Loc.Format("OverlayState_NotFound", ExecutableName);
                case OverlayHostState.Crashed: return Loc.Get("OverlayState_Crashed");
                case OverlayHostState.Starting: return Loc.Get("OverlayState_Starting");
            }
            OverlayStatus? s = Status;
            if (s is null || s.ProcessId != _process?.Id)
            {
                return Loc.Get("OverlayState_Starting");
            }
            string text = Loc.Get("OverlayState_" + s.State);
            if (s.State == "Visible")
            {
                text += $" · {s.RefreshHz} Hz";
                if (s.ExclusiveFullscreen)
                {
                    text += " · " + Loc.Get("OverlayState_ExclusiveFullscreen");
                }
            }
            if (s.SoftwareRendering)
            {
                text += " · " + Loc.Get("OverlayState_Software");
            }
            return text;
        }
    }

    public void Start()
    {
        _poll.Start();
        if (_process is { HasExited: false })
        {
            return;
        }
        _stopping = false;
        string path = ExecutablePath;
        if (!File.Exists(path))
        {
            State = OverlayHostState.NotFound;
            return;
        }
        // An overlay left over from a previous hub session (or started by hand) owns the
        // single-instance mutex: ask it to close first.
        SignalQuit();
        foreach (Process stale in Process.GetProcessesByName(Path.GetFileNameWithoutExtension(ExecutableName)))
        {
            using (stale)
            {
                stale.WaitForExit(1500);
            }
        }
        var info = new ProcessStartInfo(path)
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            WorkingDirectory = AppContext.BaseDirectory,
        };
        info.ArgumentList.Add("--parent-pid");
        info.ArgumentList.Add(Environment.ProcessId.ToString(System.Globalization.CultureInfo.InvariantCulture));
        info.ArgumentList.Add("--data-dir");
        info.ArgumentList.Add(_paths.Root);
        try
        {
            Process? process = Process.Start(info);
            if (process is null)
            {
                State = OverlayHostState.Crashed;
                return;
            }
            process.EnableRaisingEvents = true;
            process.Exited += OnExited;
            _process = process;
            Status = null;
            State = OverlayHostState.Starting;
        }
        catch (Win32Exception)
        {
            State = OverlayHostState.Crashed;
        }
    }

    public void Stop()
    {
        _stopping = true;
        Process? process = _process;
        _process = null;
        if (process is not null)
        {
            process.Exited -= OnExited;
            if (!process.HasExited)
            {
                SignalQuit();
                if (!process.WaitForExit(2000))
                {
                    try
                    {
                        process.Kill();
                    }
                    catch (InvalidOperationException)
                    {
                        // exited in the meantime
                    }
                    catch (Win32Exception)
                    {
                        // access denied: it will still exit with the hub (parent-pid watch)
                    }
                }
            }
            process.Dispose();
        }
        Status = null;
        State = OverlayHostState.Off;
    }

    public void Restart()
    {
        Stop();
        _restarts.Clear();
        Start();
    }

    private static void SignalQuit()
    {
        if (EventWaitHandle.TryOpenExisting(QuitEventName, out EventWaitHandle? quit))
        {
            using (quit)
            {
                quit.Set();
            }
        }
    }

    private void OnExited(object? sender, EventArgs e) => _poll.Dispatcher.BeginInvoke(() =>
    {
        if (_stopping || !ReferenceEquals(sender, _process))
        {
            return;
        }
        _process?.Dispose();
        _process = null;
        long now = Environment.TickCount64;
        while (_restarts.Count > 0 && now - _restarts.Peek() > 60_000)
        {
            _restarts.Dequeue();
        }
        if (_restarts.Count >= MaxRestartsPerMinute)
        {
            State = OverlayHostState.Crashed;
            return;
        }
        _restarts.Enqueue(now);
        State = OverlayHostState.Starting;
        var delay = new DispatcherTimer { Interval = TimeSpan.FromSeconds(2) };
        delay.Tick += (_, _) =>
        {
            delay.Stop();
            if (!_stopping && _process is null)
            {
                Start();
            }
        };
        delay.Start();
    });

    private void Poll()
    {
        if (_process is null || _process.HasExited)
        {
            return;
        }
        DateTime stamp = File.Exists(_paths.OverlayStatus) ? File.GetLastWriteTimeUtc(_paths.OverlayStatus) : default;
        if (stamp == _statusStamp && Status is not null)
        {
            return;
        }
        OverlayStatus? status = JsonStore.TryLoadShared(_paths.OverlayStatus, ZeloraJsonContext.Default.OverlayStatus);
        if (status is null)
        {
            return;
        }
        _statusStamp = stamp;
        Status = status;
        State = status.ProcessId == _process.Id ? OverlayHostState.Running : OverlayHostState.Starting;
        OnPropertyChanged(nameof(Status));
        OnPropertyChanged(nameof(StatusText));
    }

    public void Dispose()
    {
        _poll.Stop();
        Stop();
    }
}
