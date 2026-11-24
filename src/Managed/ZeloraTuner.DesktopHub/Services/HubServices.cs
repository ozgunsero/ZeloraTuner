using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Windows.Threading;
using ZeloraTuner.Core.Alerts;
using ZeloraTuner.Core.Persistence;
using ZeloraTuner.DesktopHub.Infrastructure;

namespace ZeloraTuner.DesktopHub.Services;

public sealed class Toast
{
    public required string Message { get; init; }
    public AlertSeverity Severity { get; init; }
}

/// <summary>In-app notification stack (top-right of the main window, 4 s each, max 4).</summary>
public sealed class ToastService
{
    public ObservableCollection<Toast> Items { get; } = [];

    public void Show(string message, AlertSeverity severity = AlertSeverity.Normal)
    {
        var toast = new Toast { Message = message, Severity = severity };
        Items.Insert(0, toast);
        while (Items.Count > 4)
        {
            Items.RemoveAt(Items.Count - 1);
        }
        var timer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(severity == AlertSeverity.Critical ? 7 : 4) };
        timer.Tick += (_, _) =>
        {
            timer.Stop();
            Items.Remove(toast);
        };
        timer.Start();
    }
}

/// <summary>Alert sounds via MessageBeep (honours the Windows sound scheme), rate-limited.</summary>
public sealed class AlertSoundPlayer
{
    private long _lastPlayMs = long.MinValue / 2;

    public void Play(AlertSeverity severity, bool force = false)
    {
        long now = Environment.TickCount64;
        if (!force && now - _lastPlayMs < 1500)
        {
            return;
        }
        _lastPlayMs = now;
        NativeMethods.MessageBeep(severity == AlertSeverity.Critical ? NativeMethods.MB_ICONHAND : NativeMethods.MB_ICONEXCLAMATION);
    }
}

public enum EngineStartResult
{
    Started,
    NotFound,
    Cancelled,
    Failed,
}

/// <summary>Starts ZeloraTuner.TelemetryHost.exe elevated (UAC prompt) because ETW needs admin rights.</summary>
public static class EngineLauncher
{
    public const string ExecutableName = "ZeloraTuner.TelemetryHost.exe";

    public static string Resolve(string configuredPath) =>
        !string.IsNullOrWhiteSpace(configuredPath) ? configuredPath : Path.Combine(AppContext.BaseDirectory, ExecutableName);

    public static EngineStartResult Start(string configuredPath, string languageCode, string pingHost)
    {
        string path = Resolve(configuredPath);
        if (!File.Exists(path))
        {
            return EngineStartResult.NotFound;
        }
        var info = new ProcessStartInfo(path)
        {
            UseShellExecute = true,
            Verb = "runas",
            WorkingDirectory = Path.GetDirectoryName(path) ?? AppContext.BaseDirectory,
            WindowStyle = ProcessWindowStyle.Minimized,
        };
        info.ArgumentList.Add("--lang");
        info.ArgumentList.Add(string.IsNullOrEmpty(languageCode) ? "en" : languageCode);
        info.ArgumentList.Add("--ping-host");
        info.ArgumentList.Add(string.IsNullOrWhiteSpace(pingHost) ? "off" : pingHost.Trim());
        try
        {
            using Process? process = Process.Start(info);
            return process is null ? EngineStartResult.Failed : EngineStartResult.Started;
        }
        catch (Win32Exception ex) when (ex.NativeErrorCode == 1223)
        {
            return EngineStartResult.Cancelled;   // user declined the UAC prompt
        }
        catch (Win32Exception)
        {
            return EngineStartResult.Failed;
        }
    }
}

[Flags]
public enum SaveTarget
{
    None = 0,
    Settings = 1,
    Profiles = 2,
    Alerts = 4,
    Runtime = 8,
}

/// <summary>Coalesces frequent edits into one disk write per target (600 ms debounce).</summary>
public sealed class SaveScheduler
{
    private readonly Workspace _workspace;
    private readonly DispatcherTimer _timer;
    private SaveTarget _pending;

    public SaveScheduler(Workspace workspace)
    {
        _workspace = workspace;
        _timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(600) };
        _timer.Tick += (_, _) => Flush();
    }

    public void Request(SaveTarget target)
    {
        _pending |= target;
        _timer.Stop();
        _timer.Start();
    }

    public void Flush()
    {
        _timer.Stop();
        SaveTarget pending = _pending;
        _pending = SaveTarget.None;
        try
        {
            if (pending.HasFlag(SaveTarget.Settings)) _workspace.SaveSettings();
            if (pending.HasFlag(SaveTarget.Profiles)) _workspace.SaveProfiles();
            if (pending.HasFlag(SaveTarget.Alerts)) _workspace.SaveAlerts();
            if (pending.HasFlag(SaveTarget.Runtime)) _workspace.PublishRuntimeState();
        }
        catch (IOException ex)
        {
            Trace.TraceError("Zelora: save failed: " + ex.Message);
        }
        catch (UnauthorizedAccessException ex)
        {
            Trace.TraceError("Zelora: save failed: " + ex.Message);
        }
    }
}
