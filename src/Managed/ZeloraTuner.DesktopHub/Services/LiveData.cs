using System.Windows.Threading;
using ZeloraTuner.Core.Alerts;
using ZeloraTuner.Core.Analysis;
using ZeloraTuner.Core.Common;
using ZeloraTuner.Core.Metrics;
using ZeloraTuner.Core.Profiles;
using ZeloraTuner.Telemetry;
using ZeloraTuner.Telemetry.Interop;

namespace ZeloraTuner.DesktopHub.Services;

/// <summary>
/// UI-thread view of the telemetry: copies the latest snapshot from the background service
/// (30 Hz check, work only when a new snapshot arrived), runs alert rules, bottleneck
/// detection and profile auto-switching, and is the single data source of every renderer.
/// Falls back to animated demo data while the engine is not connected.
/// </summary>
public sealed class LiveData : ObservableObject
{
    private readonly TelemetryService _service;
    private readonly MetricHistoryStore _history;
    private readonly AlertEngine _alerts;
    private readonly ProfileManager _profiles;
    private readonly BottleneckAnalyzer _bottleneck = new();
    private readonly DispatcherTimer _timer;
    private TelemetrySnapshot _snapshot;
    private TelemetrySnapshot _incoming;
    private long _lastDemoMs;
    private long _lastFramesVersion = -1;

    public LiveData(TelemetryService service, MetricHistoryStore history, AlertEngine alerts, ProfileManager profiles)
    {
        _service = service;
        _history = history;
        _alerts = alerts;
        _profiles = profiles;
        _timer = new DispatcherTimer(DispatcherPriority.Render) { Interval = TimeSpan.FromMilliseconds(33) };
        _timer.Tick += (_, _) => Tick();
    }

    public event Action? SnapshotUpdated;

    public event Action? FramesUpdated;

    public event Action<IReadOnlyList<AlertTransition>>? AlertTransitions;

    /// <summary>All alerts were dropped because the engine disconnected.</summary>
    public event Action? AlertsCleared;

    /// <summary>The snapshot to display (live, or demo data when disconnected).</summary>
    public ref readonly TelemetrySnapshot Current => ref HasData ? ref _snapshot : ref DemoData.Snapshot;

    public bool HasData
    {
        get;
        private set
        {
            if (SetProperty(ref field, value))
            {
                OnPropertyChanged(nameof(IsDemo));
            }
        }
    }

    public bool IsDemo => !HasData;

    public ConnectionState Connection { get; private set => SetProperty(ref field, value); } = ConnectionState.Disconnected;

    public SourceFlags Capabilities { get; private set => SetProperty(ref field, value); }

    public BottleneckResult Bottleneck { get; private set; }

    public string TargetProcess { get; private set => SetProperty(ref field, value); } = string.Empty;

    public bool IsTargetForeground { get; private set => SetProperty(ref field, value); }

    public GraphicsApi TargetApi { get; private set => SetProperty(ref field, value); }

    public long DroppedFrames => _service.DroppedFrames;

    public int SamplesPerSecond => Math.Max(1, 1000 / Math.Max(16, _service.IntervalMs));

    public void Start() => _timer.Start();

    public void Stop() => _timer.Stop();

    public float Read(MetricId metric) => MetricCatalog.Read(metric, in Current);

    public AlertSeverity SeverityOf(MetricId metric) => HasData ? _alerts.SeverityOf(metric) : AlertSeverity.Normal;

    public int CopyMetricHistory(MetricId metric, Span<float> destination) =>
        HasData ? _history.CopyRecent(metric, destination) : DemoData.CopyHistory(metric, destination);

    public int CopyFrames(Span<float> frameTimes, Span<bool> stutter) =>
        HasData ? _service.Frames.CopyRecent(frameTimes, stutter) : DemoData.CopyFrames(frameTimes, stutter);

    private void Tick()
    {
        ConnectionState state = _service.State;
        Connection = state;
        long now = Environment.TickCount64;

        if (state == ConnectionState.Connected && _service.CopyLatest(ref _incoming))
        {
            if (!HasData || _incoming.PublishCount != _snapshot.PublishCount)
            {
                _snapshot = _incoming;
                HasData = true;
                Capabilities = _service.Capabilities;
                IReadOnlyList<AlertTransition> transitions = _alerts.Evaluate(in _snapshot, now);
                if (transitions.Count > 0)
                {
                    AlertTransitions?.Invoke(transitions);
                }
                Bottleneck = _bottleneck.Evaluate(in _snapshot);
                UpdateTarget(switchProfiles: true);
                SnapshotUpdated?.Invoke();
            }
        }
        else if (state != ConnectionState.Connected)
        {
            if (HasData)
            {
                HasData = false;
                _alerts.Reset();
                AlertsCleared?.Invoke();
                Capabilities = SourceFlags.None;
                _profiles.OnTargetProcessChanged(string.Empty);
            }
            if (now - _lastDemoMs >= 100)
            {
                _lastDemoMs = now;
                DemoData.Update(now / 1000.0);
                Bottleneck = _bottleneck.Evaluate(in DemoData.Snapshot);
                UpdateTarget(switchProfiles: false);
                SnapshotUpdated?.Invoke();
            }
        }

        long framesVersion = HasData ? _service.Frames.Version : DemoData.Version;
        if (framesVersion != _lastFramesVersion)
        {
            _lastFramesVersion = framesVersion;
            FramesUpdated?.Invoke();
        }
    }

    private void UpdateTarget(bool switchProfiles)
    {
        ref readonly FrameStats frame = ref Current.Frame;
        if (frame.TargetPid == 0)
        {
            TargetProcess = string.Empty;
        }
        else if (!frame.ProcessNameEquals(TargetProcess))
        {
            TargetProcess = frame.GetProcessName();
        }
        IsTargetForeground = (frame.Flags & FrameFlags.ForegroundTarget) != 0;
        TargetApi = frame.Api;
        if (switchProfiles)
        {
            _profiles.OnTargetProcessChanged(TargetProcess);
        }
    }
}
