using System.Buffers;
using System.ComponentModel;
using System.Diagnostics;
using System.Net.Sockets;
using System.Text.Json;
using System.Windows.Threading;
using ZeloraPulse.Companion;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Benchmarks;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Hotkeys;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Core.Settings;
using ZeloraPulse.Localization;
using ZeloraPulse.Telemetry;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.DesktopHub.Services;

/// <summary>
/// Hosts the LAN web companion (ZeloraPulse.Companion) for the hub: starts / stops the server
/// from the settings, pushes live telemetry (10 Hz, only while a client is connected) and runs
/// remote actions on the UI thread when remote control is allowed.
/// </summary>
public sealed class CompanionService : ObservableObject, ICompanionHost, IDisposable
{
    private static readonly string[] WebStringKeys =
    [
        "Web_Subtitle", "Web_Connected", "Web_Stale", "Web_Disconnected", "Web_EngineOff", "Web_TabLive", "Web_TabRuns", "Web_Target",
        "Web_NoGame", "Web_FrameTime", "Web_Controls", "Web_ShowOverlay", "Web_HideOverlay", "Web_StartBenchmark", "Web_StopBenchmark",
        "Web_PrevProfile", "Web_NextProfile", "Web_MuteAlerts", "Web_Runs", "Web_NoRuns", "Web_RunFrameTime", "Web_RunPercentile",
        "Web_RunFps", "Web_Avg", "Web_Low1", "Web_Low01", "Web_P99", "Web_Stutters", "Web_Duration", "Web_ActionFailed",
        "Card_Bottleneck", "Card_Frames", "Card_Cpu", "Card_Gpu", "Card_Memory", "Card_Disk", "Card_Network", "Bench_RecLabel",
    ];

    private readonly AppServices _services;
    private readonly DispatcherTimer _push;
    private readonly float[] _frames = new float[240];
    private readonly bool[] _stutter = new bool[240];
    private CompanionServer? _server;

    public CompanionService(AppServices services)
    {
        _services = services;
        _push = new DispatcherTimer(DispatcherPriority.Background) { Interval = TimeSpan.FromMilliseconds(100) };
        _push.Tick += (_, _) => PushLive();
        services.Settings.PropertyChanged += OnSettingChanged;
        services.BenchmarkChanged += () => _server?.Broadcast("{\"type\":\"benchmarks\"}"u8.ToArray());
        Loc.Instance.LanguageChanged += () => OnPropertyChanged(nameof(StatusText));
    }

    private AppSettings Settings => _services.Settings;

    public bool IsRunning => _server?.IsRunning == true;

    public int Clients { get; private set => SetProperty(ref field, value); }

    public string? LastError { get; private set; }

    public IReadOnlyList<string> Urls { get; private set => SetProperty(ref field, value); } = [];

    public string StatusText => !Settings.CompanionEnabled
        ? Loc.Get("Web_StatusOff")
        : LastError is not null
            ? Loc.Format("Web_StatusError", LastError)
            : Loc.Format("Web_StatusRunning", _server?.Port ?? Settings.CompanionPort, Clients);

    public void Start()
    {
        if (string.IsNullOrEmpty(Settings.CompanionToken))
        {
            Settings.CompanionToken = CompanionServer.NewToken();
        }
        Apply();
    }

    public void RegenerateToken()
    {
        Settings.CompanionToken = CompanionServer.NewToken();  // restarts the server: every client must reconnect
    }

    private void OnSettingChanged(object? sender, PropertyChangedEventArgs e)
    {
        if (e.PropertyName is nameof(AppSettings.CompanionEnabled) or nameof(AppSettings.CompanionLanAccess) or nameof(AppSettings.CompanionPort) or
            nameof(AppSettings.CompanionAllowControl) or nameof(AppSettings.CompanionToken))
        {
            Apply();
        }
    }

    private void Apply()
    {
        StopServer();
        LastError = null;
        if (Settings.CompanionEnabled)
        {
            var server = new CompanionServer(this, new CompanionOptions(Settings.CompanionPort, Settings.CompanionLanAccess, Settings.CompanionToken,
                Settings.CompanionAllowControl));
            try
            {
                server.Start();
                server.ClientCountChanged += count => _push.Dispatcher.BeginInvoke(() =>
                {
                    Clients = count;
                    OnPropertyChanged(nameof(StatusText));
                });
                _server = server;
                Urls = CompanionServer.AccessUrls(server.Port, Settings.CompanionLanAccess, Settings.CompanionToken);
                _push.Start();
            }
            catch (SocketException ex)
            {
                LastError = ex.SocketErrorCode == SocketError.AddressAlreadyInUse ? Loc.Format("Web_PortInUse", Settings.CompanionPort) : ex.Message;
                Trace.TraceError("Zelora: companion server failed: " + ex.Message);
                _ = server.DisposeAsync();
            }
        }
        if (_server is null)
        {
            Urls = [];
        }
        Clients = 0;
        OnPropertyChanged(nameof(IsRunning));
        OnPropertyChanged(nameof(StatusText));
    }

    private void StopServer()
    {
        _push.Stop();
        if (_server is { } server)
        {
            _server = null;
            server.DisposeAsync().AsTask().Wait(2000);
        }
    }

    // ------------------------------------------------------------------ live push ------

    private void PushLive()
    {
        if (_server is not { ClientCount: > 0 } server)
        {
            return;
        }
        LiveData live = _services.Live;
        var buffer = new ArrayBufferWriter<byte>(4096);
        using (var w = new Utf8JsonWriter(buffer))
        {
            w.WriteStartObject();
            w.WriteString("type", "live");
            w.WriteBoolean("connected", live.HasData);
            w.WriteString("engine", live.Connection switch { ConnectionState.Connected => "connected", ConnectionState.Stale => "stale", _ => "off" });
            w.WriteString("target", live.HasData ? live.TargetProcess : string.Empty);
            w.WriteString("api", live.HasData && live.Current.Frame.TargetPid != 0 ? live.TargetApi switch
            {
                GraphicsApi.Dxgi => "DirectX 10-12",
                GraphicsApi.D3D9 => "DirectX 9",
                GraphicsApi.KernelPresent => "Vulkan / OpenGL",
                _ => string.Empty,
            } : string.Empty);
            w.WriteString("profile", _services.Profiles.ActiveProfile?.Name ?? string.Empty);
            w.WriteBoolean("overlay", Settings.OverlayVisible);
            w.WriteBoolean("recording", _services.Benchmark.IsRecording);
            w.WriteNumber("recordSeconds", Math.Round(_services.Benchmark.Elapsed.TotalSeconds));
            w.WriteString("bottleneck", live.HasData ? Loc.Get("Bottleneck_" + live.Bottleneck.Kind) : string.Empty);
            w.WriteString("inGame", _services.InGame.StatusText);
            w.WriteStartArray("metrics");
            foreach (MetricDefinition m in MetricCatalog.All)
            {
                float v = live.HasData ? live.Read(m.Id) : float.NaN;
                if (float.IsFinite(v)) w.WriteNumberValue(Math.Round(v, 3)); else w.WriteNullValue();
            }
            w.WriteEndArray();
            w.WriteStartArray("severity");
            foreach (MetricDefinition m in MetricCatalog.All)
            {
                w.WriteNumberValue((int)live.SeverityOf(m.Id));
            }
            w.WriteEndArray();
            w.WriteStartArray("frames");
            int n = live.HasData ? live.CopyFrames(_frames, _stutter) : 0;
            for (int i = 0; i < n; i++)
            {
                w.WriteNumberValue(Math.Round(_frames[i], 2));
            }
            w.WriteEndArray();
            w.WriteEndObject();
        }
        server.Broadcast(buffer.WrittenMemory.ToArray());
    }

    // ------------------------------------------------------------------ ICompanionHost -

    public (string Language, IReadOnlyDictionary<string, string> Strings) GetStrings()
    {
        var strings = new Dictionary<string, string>(StringComparer.Ordinal);
        foreach (string key in WebStringKeys)
        {
            strings[key] = Loc.Get(key);
        }
        return (Loc.Instance.Culture.TwoLetterISOLanguageName, strings);
    }

    public void WriteMeta(Utf8JsonWriter w)
    {
        w.WriteStartArray();
        foreach (MetricDefinition m in MetricCatalog.All)
        {
            w.WriteStartObject();
            w.WriteString("id", m.Id.ToString());
            w.WriteString("category", m.Category.ToString());
            w.WriteString("unit", m.Unit);
            int dot = m.DefaultFormat.IndexOf('.');
            w.WriteNumber("decimals", dot < 0 ? 0 : m.DefaultFormat.Length - dot - 1);
            w.WriteString("label", Loc.Get(m.LabelKey));
            w.WriteEndObject();
        }
        w.WriteEndArray();
    }

    public IReadOnlyList<BenchmarkRunInfo> ListBenchmarks() => BenchmarkLibrary.List(_services.Workspace.Paths.Benchmarks);

    public BenchmarkRun? LoadBenchmark(string id)
    {
        BenchmarkRunInfo? info = ListBenchmarks().FirstOrDefault(r => r.Id == id);
        return info is null ? null : BenchmarkLibrary.Load(info);
    }

    public bool Execute(CompanionAction action) => _push.Dispatcher.Invoke(() =>
    {
        switch (action)
        {
            case CompanionAction.ToggleOverlay: _services.ExecuteHotkey(HotkeyAction.ToggleOverlay); return true;
            case CompanionAction.NextProfile: _services.ExecuteHotkey(HotkeyAction.NextProfile); return true;
            case CompanionAction.PreviousProfile: _services.ExecuteHotkey(HotkeyAction.PreviousProfile); return true;
            case CompanionAction.MuteAlerts: _services.ExecuteHotkey(HotkeyAction.MuteAlerts); return true;
            case CompanionAction.ToggleBenchmark:
                bool wasRecording = _services.Benchmark.IsRecording;
                _services.ExecuteHotkey(HotkeyAction.ToggleBenchmark);
                return wasRecording || _services.Benchmark.IsRecording;
            default: return false;
        }
    });

    public void Dispose()
    {
        _services.Settings.PropertyChanged -= OnSettingChanged;
        StopServer();
    }
}
