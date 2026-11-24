using System.ComponentModel;
using System.Diagnostics;
using System.IO;
using System.Runtime.InteropServices;
using System.Text.Json;
using System.Windows.Threading;
using Microsoft.Win32;
using ZeloraTuner.Core.Alerts;
using ZeloraTuner.Core.Common;
using ZeloraTuner.Core.InGame;
using ZeloraTuner.Core.Persistence;
using ZeloraTuner.Core.Profiles;
using ZeloraTuner.Core.Settings;
using ZeloraTuner.Localization;
using ZeloraTuner.Telemetry.Interop;

namespace ZeloraTuner.DesktopHub.Services;

/// <summary>
/// In-game overlay (mode B) controller. Every second it looks at the analysed game; when the
/// policy allows it (mode + profile + block lists) it runs ZeloraTuner.Injector.exe once for
/// that process. The injector and the hook re-check for anti-cheat and refuse; in every
/// refusal / failure the external overlay (mode A) simply keeps working. Hooks are unloaded
/// when the policy stops allowing them and when the hub closes. Vulkan titles are served by
/// the implicit layer, registered per user only while the setting is on.
/// </summary>
public sealed class InGameOverlayService : ObservableObject, IDisposable
{
    public const string InjectorName = "ZeloraTuner.Injector.exe";
    public const string HookDllName = "ZeloraTuner.RenderHook.dll";
    public const string LayerManifestName = "ZeloraTuner.VulkanLayer.json";
    private const string ImplicitLayersKey = @"Software\Khronos\Vulkan\ImplicitLayers";
    private const double StableTargetSeconds = 2.0;

    private readonly Workspace _workspace;
    private readonly LiveData _live;
    private readonly ToastService _toasts;
    private readonly DispatcherTimer _timer;
    private readonly Dictionary<uint, InjectionResult> _attempts = [];
    private readonly HashSet<uint> _injected = [];
    private uint _candidatePid;
    private DateTime _candidateSince;
    private bool _busy;
    private string _statusKey = "InGame_NoGame";
    private object?[] _statusArgs = [];

    private sealed record InjectionResult(int Code, string Result, string Detail);

    public InGameOverlayService(Workspace workspace, LiveData live, ToastService toasts)
    {
        _workspace = workspace;
        _live = live;
        _toasts = toasts;
        _timer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        _timer.Tick += (_, _) => Evaluate();
        Loc.Instance.LanguageChanged += () => OnPropertyChanged(nameof(StatusText));
    }

    public static string InjectorPath => Path.Combine(AppContext.BaseDirectory, InjectorName);
    public static string HookDllPath => Path.Combine(AppContext.BaseDirectory, HookDllName);
    public static string LayerManifestPath => Path.Combine(AppContext.BaseDirectory, LayerManifestName);

    /// <summary>Process the in-game overlay currently draws in (0 = none). Read by the dashboard.</summary>
    public uint ActiveProcessId { get; private set => SetProperty(ref field, value); }

    public string StatusText => Loc.Format(_statusKey, _statusArgs);

    public void Start()
    {
        ApplyVulkanLayerRegistration();
        _workspace.Settings.PropertyChanged += OnSettingChanged;
        _timer.Start();
    }

    private void OnSettingChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName == nameof(AppSettings.VulkanLayerEnabled))
        {
            ApplyVulkanLayerRegistration();
        }
        if (e.PropertyName is nameof(AppSettings.InGameOverlayMode) or nameof(AppSettings.VulkanLayerEnabled))
        {
            _attempts.Clear();  // re-decide with the new policy (refusals are not sticky)
            Evaluate();
        }
    }

    /// <summary>Profile toggles / block-list edits call this to re-decide immediately.</summary>
    public void PolicyChanged()
    {
        _attempts.Clear();
        Evaluate();
    }

    private void SetStatus(string key, params object?[] args)
    {
        _statusKey = key;
        _statusArgs = args;
        OnPropertyChanged(nameof(StatusText));
    }

    // ------------------------------------------------------------------ evaluation ----

    private void Evaluate()
    {
        if (_busy)
        {
            return;
        }
        AppSettings settings = _workspace.Settings;
        UnloadDisallowed(settings);

        (uint pid, string name, GraphicsApi api, _) = Candidate(settings);
        if (pid == 0)
        {
            ActiveProcessId = 0;
            SetStatus(settings.InGameOverlayMode == InGameOverlayMode.Disabled ? "InGame_Disabled" : "InGame_NoGame");
            return;
        }
        if (pid != _candidatePid)
        {
            _candidatePid = pid;
            _candidateSince = DateTime.UtcNow;
        }

        if (HookStatusReader.TryRead(pid, out HookStatus status) && status.State != HookState.Unloading)
        {
            ReportHookStatus(name, status);
            return;
        }
        ActiveProcessId = 0;

        GameProfile? profile = _workspace.Profiles.Profiles.FirstOrDefault(p => p.Matches(name)) ?? _workspace.Profiles.ActiveProfile;
        HookDecision decision = HookPolicy.Decide(name, settings.InGameOverlayMode, profile, settings.HookBlacklist);
        switch (decision)
        {
            case HookDecision.ModeDisabled: SetStatus("InGame_Disabled"); return;
            case HookDecision.NotWhitelisted: SetStatus("InGame_NotWhitelisted", name); return;
            case HookDecision.Blocked: SetStatus("InGame_Blocked", name); return;
        }
        if (api == GraphicsApi.KernelPresent)
        {
            // Native Vulkan / OpenGL: served by the layer (needs a game restart after enabling it).
            SetStatus(settings.VulkanLayerEnabled ? "InGame_VulkanRestart" : "InGame_VulkanNeedsLayer", name);
            return;
        }
        if (api == GraphicsApi.D3D9)
        {
            SetStatus("InGame_Unsupported", name, "Direct3D 9");
            return;
        }
        if (_attempts.TryGetValue(pid, out InjectionResult? previous))
        {
            ReportInjection(name, previous);
            return;
        }
        if ((DateTime.UtcNow - _candidateSince).TotalSeconds < StableTargetSeconds)
        {
            SetStatus("InGame_Injecting", name);
            return;  // let the game settle (launchers, splash screens, device creation)
        }
        if (!File.Exists(InjectorPath) || !File.Exists(HookDllPath))
        {
            SetStatus("InGame_NotFound");
            return;
        }
        _ = InjectAsync(pid, name);
    }

    /// <summary>
    /// The game to hook: the engine's frame-analysis target (needs ETW), otherwise the foreground
    /// process when its executable is explicitly whitelisted by a profile.
    /// </summary>
    private (uint Pid, string Name, GraphicsApi Api, bool Etw) Candidate(AppSettings settings)
    {
        if (settings.InGameOverlayMode == InGameOverlayMode.Disabled)
        {
            return (0, string.Empty, GraphicsApi.Unknown, false);
        }
        bool etw = _live.HasData && (_live.Capabilities & SourceFlags.EtwPresent) != 0;
        if (etw)
        {
            ref readonly FrameStats frame = ref _live.Current.Frame;
            return frame.TargetPid != 0 && _live.IsTargetForeground ? (frame.TargetPid, _live.TargetProcess, frame.Api, true) : (0, string.Empty, GraphicsApi.Unknown, true);
        }
        IntPtr window = GetForegroundWindow();
        if (window == IntPtr.Zero || GetWindowThreadProcessId(window, out uint pid) == 0 || pid == 0 || pid == Environment.ProcessId)
        {
            return (0, string.Empty, GraphicsApi.Unknown, false);
        }
        string name;
        try
        {
            using Process process = Process.GetProcessById((int)pid);
            name = process.ProcessName + ".exe";
        }
        catch (ArgumentException)
        {
            return (0, string.Empty, GraphicsApi.Unknown, false);
        }
        bool whitelisted = _workspace.Profiles.Profiles.Any(p => p.InGameOverlay && p.Matches(name));
        return whitelisted ? (pid, name, GraphicsApi.Unknown, false) : (0, string.Empty, GraphicsApi.Unknown, false);
    }

    private void ReportHookStatus(string name, HookStatus status)
    {
        string api = status.Api switch
        {
            HookApi.D3D11 => "DirectX 11",
            HookApi.D3D12 => "DirectX 12",
            HookApi.Vulkan => "Vulkan",
            _ => "—",
        };
        switch (status.State)
        {
            case HookState.Drawing when status.IsDrawing:
                ActiveProcessId = status.ProcessId;
                SetStatus("InGame_Active", name, api, status.GameFps.ToString("0", Loc.Instance.Culture),
                    (status.DrawCpuUsAvg / 1000.0).ToString("0.00", Loc.Instance.Culture));
                break;
            case HookState.Hidden:
                ActiveProcessId = 0;
                SetStatus("InGame_Hidden", name, api);
                break;
            case HookState.Failed:
                ActiveProcessId = 0;
                SetStatus("InGame_Failed", name, status.Message);
                break;
            default:
                ActiveProcessId = 0;
                SetStatus("InGame_Waiting", name);
                break;
        }
    }

    private void ReportInjection(string name, InjectionResult r)
    {
        switch (r.Code)
        {
            case 0:
            case 10: SetStatus("InGame_Waiting", name); break;
            case 23: SetStatus("InGame_AntiCheat", name, r.Detail); break;
            case 20:
            case 22: SetStatus("InGame_AccessDenied", name); break;
            case 21: SetStatus("InGame_Unsupported", name, "32-bit"); break;
            default: SetStatus("InGame_Failed", name, r.Result + (r.Detail.Length > 0 ? ": " + r.Detail : string.Empty)); break;
        }
    }

    // ------------------------------------------------------------------ inject / unload

    private async Task InjectAsync(uint pid, string name)
    {
        _busy = true;
        SetStatus("InGame_Injecting", name);
        InjectionResult result = await Task.Run(() => RunInjector("--pid", pid.ToString(System.Globalization.CultureInfo.InvariantCulture), "--dll", HookDllPath));
        _busy = false;
        _attempts[pid] = result;
        ReportInjection(name, result);
        switch (result.Code)
        {
            case 0:
                _injected.Add(pid);
                _toasts.Show(Loc.Format("Toast_InGameActive", name));
                break;
            case 23:
                _toasts.Show(Loc.Format("InGame_AntiCheat", name, result.Detail), AlertSeverity.Warning);
                break;
            case 10:
                _injected.Add(pid);
                break;
        }
        Trace.TraceInformation($"Zelora: injector for {name} ({pid}): {result.Code} {result.Result} {result.Detail}");
    }

    private void UnloadDisallowed(AppSettings settings)
    {
        foreach (uint pid in _injected.ToArray())
        {
            string name;
            try
            {
                using Process process = Process.GetProcessById((int)pid);
                name = process.ProcessName + ".exe";
            }
            catch (ArgumentException)
            {
                _injected.Remove(pid);  // game exited
                continue;
            }
            GameProfile? profile = _workspace.Profiles.Profiles.FirstOrDefault(p => p.Matches(name)) ?? _workspace.Profiles.ActiveProfile;
            if (HookPolicy.Decide(name, settings.InGameOverlayMode, profile, settings.HookBlacklist) != HookDecision.Allowed)
            {
                Unload(pid);
            }
        }
    }

    private void Unload(uint pid)
    {
        RunInjector("--pid", pid.ToString(System.Globalization.CultureInfo.InvariantCulture), "--unload", "--timeout-ms", "3000");
        _injected.Remove(pid);
        _attempts.Remove(pid);
    }

    private static InjectionResult RunInjector(params string[] args)
    {
        var info = new ProcessStartInfo(InjectorPath)
        {
            UseShellExecute = false,
            CreateNoWindow = true,
            RedirectStandardOutput = true,
            WorkingDirectory = AppContext.BaseDirectory,
        };
        foreach (string a in args)
        {
            info.ArgumentList.Add(a);
        }
        try
        {
            using Process process = Process.Start(info)!;
            string output = process.StandardOutput.ReadToEnd();
            if (!process.WaitForExit(15_000))
            {
                process.Kill();
                return new InjectionResult(32, "Timeout", string.Empty);
            }
            using JsonDocument doc = JsonDocument.Parse(output.Trim());
            JsonElement root = doc.RootElement;
            return new InjectionResult(root.GetProperty("code").GetInt32(), root.GetProperty("result").GetString() ?? string.Empty,
                root.GetProperty("detail").GetString() ?? string.Empty);
        }
        catch (Exception ex) when (ex is Win32Exception or JsonException or InvalidOperationException or KeyNotFoundException)
        {
            return new InjectionResult(30, "InjectorError", ex.Message);
        }
    }

    // ------------------------------------------------------------------ Vulkan layer ---

    /// <summary>Adds / removes the per-user implicit layer registration (no admin rights needed).</summary>
    public void ApplyVulkanLayerRegistration()
    {
        try
        {
            using RegistryKey key = Registry.CurrentUser.CreateSubKey(ImplicitLayersKey, writable: true);
            foreach (string value in key.GetValueNames())
            {
                if (value.EndsWith(LayerManifestName, StringComparison.OrdinalIgnoreCase) &&
                    (!_workspace.Settings.VulkanLayerEnabled || !string.Equals(value, LayerManifestPath, StringComparison.OrdinalIgnoreCase)))
                {
                    key.DeleteValue(value, throwOnMissingValue: false);  // disabled, or a stale path of an older install
                }
            }
            if (_workspace.Settings.VulkanLayerEnabled && File.Exists(LayerManifestPath))
            {
                key.SetValue(LayerManifestPath, 0, RegistryValueKind.DWord);
            }
        }
        catch (Exception ex) when (ex is UnauthorizedAccessException or IOException or System.Security.SecurityException)
        {
            Trace.TraceError("Zelora: Vulkan layer registration failed: " + ex.Message);
        }
    }

    public static bool IsVulkanLayerRegistered()
    {
        using RegistryKey? key = Registry.CurrentUser.OpenSubKey(ImplicitLayersKey);
        return key?.GetValue(LayerManifestPath) is int value && value == 0;
    }

    public void Dispose()
    {
        _timer.Stop();
        _workspace.Settings.PropertyChanged -= OnSettingChanged;
        foreach (uint pid in _injected.ToArray())
        {
            Unload(pid);  // leave no hook behind when the hub closes
        }
    }

    [DllImport("user32.dll")]
    private static extern IntPtr GetForegroundWindow();

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr hwnd, out uint processId);
}
