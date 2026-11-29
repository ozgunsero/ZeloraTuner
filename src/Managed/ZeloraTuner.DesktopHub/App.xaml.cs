using System.Diagnostics;
using System.IO;
using System.Windows;
using System.Windows.Threading;
using ZeloraTuner.DesktopHub.Services;
using ZeloraTuner.DesktopHub.ViewModels;
using ZeloraTuner.DesktopHub.Views;

namespace ZeloraTuner.DesktopHub;

public partial class App : Application
{
    private const string InstanceMutexName = @"Local\ZeloraTuner_DesktopHub";
    private const string ShowEventName = @"Local\ZeloraTuner_DesktopHub_Show";

    private Mutex? _instanceMutex;
    private EventWaitHandle? _showEvent;
    private RegisteredWaitHandle? _showWait;
    private AppServices? _services;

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
        _services = new AppServices(dataDir >= 0 && dataDir + 1 < e.Args.Length ? new Core.Persistence.AppDataPaths(e.Args[dataDir + 1]) : null);
        _services.Updates.UpdatedFrom = updatedFrom;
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

    protected override void OnExit(ExitEventArgs e)
    {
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
        MessageBox.Show(e.Exception.Message, "Zelora Tuner", MessageBoxButton.OK, MessageBoxImage.Error);
        e.Handled = true;
    }
}
