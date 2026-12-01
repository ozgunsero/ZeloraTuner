using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Threading;
using ZeloraPulse.DesktopHub.Services;
using ZeloraPulse.DesktopHub.ViewModels;
using ZeloraPulse.DesktopHub.Views;

namespace ZeloraPulse.DesktopHub;

public partial class App : Application
{
    private const string InstanceMutexName = @"Local\ZeloraPulse_DesktopHub";
    private const string ShowEventName = @"Local\ZeloraPulse_DesktopHub_Show";

    private Mutex? _instanceMutex;
    private EventWaitHandle? _showEvent;
    private RegisteredWaitHandle? _showWait;
    private AppServices? _services;
    private string? _themeOverride;
    private string? _appearanceOverride;

    protected override void OnStartup(StartupEventArgs e)
    {
        // Started by the updater: let the previous version close (it is restarting us) before the instance check.
        int? updatedFrom = null;
        int after = Array.IndexOf(e.Args, UpdateService.AfterUpdateArgument);
        if (after >= 0 && after + 1 < e.Args.Length && int.TryParse(e.Args[after + 1], out int oldPid))
        {
            updatedFrom = oldPid;
            WaitForExit(oldPid, TimeSpan.FromSeconds(20));
        }

        // Single instance: a second launch brings the running hub to the front.
        _instanceMutex = new Mutex(initiallyOwned: true, InstanceMutexName, out bool createdNew);
        _showEvent = new EventWaitHandle(false, EventResetMode.AutoReset, ShowEventName);
        if (!createdNew)
        {
            _showEvent.Set();
            Shutdown();
            return;
        }

        DispatcherUnhandledException += OnUnhandledException;
        base.OnStartup(e);

        // --data-dir <folder>: use another configuration folder (tests, portable setups).
        int dataDir = Array.IndexOf(e.Args, "--data-dir");
        if (dataDir < 0)
        {
            // First start after the rename from "Zelora Tuner": bring settings, layouts, profiles and benchmarks along.
            try
            {
                Core.Persistence.LegacyMigration.MigrateData(Core.Persistence.LegacyMigration.LegacyDataRoot, new Core.Persistence.AppDataPaths().Root);
            }
            catch (Exception ex) when (ex is IOException or UnauthorizedAccessException)
            {
                Trace.TraceError("Zelora: settings migration failed: " + ex.Message);
            }
            _ = Task.Run(() => Core.Persistence.LegacyMigration.CleanupLocal(Core.Persistence.LegacyMigration.LegacyLocalRoot));
        }
        _services = new AppServices(dataDir >= 0 && dataDir + 1 < e.Args.Length ? new Core.Persistence.AppDataPaths(e.Args[dataDir + 1]) : null);
        _services.Updates.UpdatedFrom = updatedFrom;
        // --theme <id> / --appearance <Day|Night|System>: show a theme without saving it (theme preview captures).
        _themeOverride = ArgumentValue(e.Args, "--theme");
        _appearanceOverride = ArgumentValue(e.Args, "--appearance");
        ApplyTheme();
        _services.Workspace.Settings.PropertyChanged += (_, args) =>
        {
            if (args.PropertyName is nameof(Core.Settings.AppSettings.Theme) or nameof(Core.Settings.AppSettings.Appearance))
            {
                _themeOverride = _appearanceOverride = null;
                ApplyTheme();
            }
        };
        Microsoft.Win32.SystemEvents.UserPreferenceChanged += OnUserPreferenceChanged;
        var window = new MainWindow(_services, new MainViewModel(_services));
        MainWindow = window;
        _services.ShowHubRequested += window.BringToFront;
        _showWait = ThreadPool.RegisterWaitForSingleObject(_showEvent,
            (_, _) => Dispatcher.BeginInvoke(window.BringToFront), null, Timeout.Infinite, executeOnlyOnce: false);
        window.Show();

        int capture = Array.IndexOf(e.Args, "--capture");
        if (capture >= 0 && capture + 1 < e.Args.Length)
        {
            _ = window.CaptureAllPagesAsync(e.Args[capture + 1]);
        }
    }

    private void ApplyTheme()
    {
        if (_services is null)
        {
            return;
        }
        ThemeService.Apply(_themeOverride ?? _services.Workspace.Settings.Theme,
                           ThemeService.ParseMode(_appearanceOverride ?? _services.Workspace.Settings.Appearance));
    }

    private void OnUserPreferenceChanged(object sender, Microsoft.Win32.UserPreferenceChangedEventArgs e)
    {
        // Windows switched between light and dark apps: follow it when the appearance is "System".
        if (e.Category == Microsoft.Win32.UserPreferenceCategory.General && _services is not null &&
            ThemeService.ParseMode(_appearanceOverride ?? _services.Workspace.Settings.Appearance) == AppearanceMode.System)
        {
            Dispatcher.BeginInvoke(ApplyTheme);
        }
    }

    private static string? ArgumentValue(string[] args, string name)
    {
        int index = Array.IndexOf(args, name);
        return index >= 0 && index + 1 < args.Length ? args[index + 1] : null;
    }

    protected override void OnExit(ExitEventArgs e)
    {
        Microsoft.Win32.SystemEvents.UserPreferenceChanged -= OnUserPreferenceChanged;
        _showWait?.Unregister(null);
        _services?.Dispose();
        _showEvent?.Dispose();
        if (_instanceMutex is not null)
        {
            try
            {
                _instanceMutex.ReleaseMutex();
            }
            catch (ApplicationException)
            {
                // not owned (second instance path)
            }
            _instanceMutex.Dispose();
        }
        base.OnExit(e);
    }

    private static void WaitForExit(int processId, TimeSpan timeout)
    {
        try
        {
            using Process old = Process.GetProcessById(processId);
            old.WaitForExit(timeout);
        }
        catch (ArgumentException)
        {
            // already gone
        }
        catch (InvalidOperationException)
        {
            // already gone
        }
    }

    private void OnUnhandledException(object sender, DispatcherUnhandledExceptionEventArgs e)
    {
        try
        {
            string log = Path.Combine(_services?.Workspace.Paths.Root ?? Path.GetTempPath(), "hub-error.log");
            File.AppendAllText(log, $"[{DateTime.Now:O}] {e.Exception}{Environment.NewLine}");
        }
        catch (IOException)
        {
            Trace.TraceError(e.Exception.ToString());
        }
        MessageBox.Show(e.Exception.Message, "Zelora Pulse", MessageBoxButton.OK, MessageBoxImage.Error);
        e.Handled = true;
    }
}
