using System.Collections.ObjectModel;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Common;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.DesktopHub.Services;
using ZeloraPulse.Localization;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.DesktopHub.ViewModels;

public sealed class MetricCell : ObservableObject
{
    public MetricCell(MetricId id)
    {
        Id = id;
        Definition = MetricCatalog.Get(id);
    }

    public MetricId Id { get; }
    public MetricDefinition Definition { get; }
    public string Label => Loc.Get(Definition.LabelKey);
    public string Value { get; private set => SetProperty(ref field, value); } = "—";
    public string Unit { get; private set => SetProperty(ref field, value); } = string.Empty;
    public AlertSeverity Severity { get; private set => SetProperty(ref field, value); }

    public void Update(LiveData live)
    {
        float v = live.Read(Id);
        Value = MetricCatalog.Format(v, Definition.DefaultFormat, Loc.Instance.Culture);
        Unit = float.IsFinite(v) ? Definition.Unit : string.Empty;
        Severity = live.SeverityOf(Id);
    }

    public void RefreshLabel() => OnPropertyChanged(nameof(Label));
}

public sealed class DashboardCard : ObservableObject
{
    public DashboardCard(string titleKey, string glyph, params MetricId[] metrics)
    {
        TitleKey = titleKey;
        Glyph = glyph;
        Cells = new ObservableCollection<MetricCell>(metrics.Select(m => new MetricCell(m)));
    }

    public string TitleKey { get; }
    public string Glyph { get; }
    public string Title => Loc.Get(TitleKey);
    public string Subtitle { get; set => SetProperty(ref field, value); } = string.Empty;
    public ObservableCollection<MetricCell> Cells { get; }
    public AlertSeverity Severity { get; private set => SetProperty(ref field, value); }

    public void Update(LiveData live)
    {
        AlertSeverity max = AlertSeverity.Normal;
        foreach (MetricCell cell in Cells)
        {
            cell.Update(live);
            if (cell.Severity > max)
            {
                max = cell.Severity;
            }
        }
        Severity = max;
    }

    public void RefreshLabels()
    {
        OnPropertyChanged(nameof(Title));
        foreach (MetricCell c in Cells)
        {
            c.RefreshLabel();
        }
    }
}

public sealed class DashboardViewModel : ObservableObject
{
    private readonly AppServices _services;
    private string _cpuName = string.Empty;
    private string _gpuName = string.Empty;
    private OverlayLayout? _lastLayout;

    public DashboardViewModel(AppServices services)
    {
        _services = services;
        Live = services.Live;
        Fps = new MetricCell(MetricId.FpsInstant);
        Frames = new DashboardCard("Card_Frames", "", MetricId.FpsAverage, MetricId.FpsLow1, MetricId.FpsLow01,
            MetricId.FrameTime, MetricId.FrameTimeP99, MetricId.StuttersWindow, MetricId.PresentApi);
        Cpu = new DashboardCard("Card_Cpu", "", MetricId.CpuLoad, MetricId.CpuMaxCoreLoad, MetricId.CpuClockAvg,
            MetricId.CpuClockMax, MetricId.CpuPackageTemp, MetricId.CpuPackagePower);
        Gpu = new DashboardCard("Card_Gpu", "", MetricId.GpuLoad, MetricId.GpuCoreClock, MetricId.GpuMemClock,
            MetricId.GpuTemp, MetricId.GpuHotspot, MetricId.GpuMemJunction, MetricId.GpuPower, MetricId.GpuFanRpm,
            MetricId.GpuVramUsed, MetricId.GpuVramPct);
        Memory = new DashboardCard("Card_Memory", "", MetricId.MemUsed, MetricId.MemLoad, MetricId.MemPageFaults,
            MetricId.MemHardFaults, MetricId.DiskRead, MetricId.DiskWrite, MetricId.DiskActive);
        Network = new DashboardCard("Card_Network", "", MetricId.NetPing, MetricId.NetJitter, MetricId.NetLoss,
            MetricId.NetDown, MetricId.NetUp);
        Cards = [Cpu, Gpu, Memory, Network];

        Live.SnapshotUpdated += Update;
        Live.PropertyChanged += (_, e) =>
        {
            if (e.PropertyName is nameof(LiveData.TargetProcess) or nameof(LiveData.IsTargetForeground) or nameof(LiveData.TargetApi) or nameof(LiveData.IsDemo))
            {
                RaiseTarget();
            }
        };
        services.Profiles.ActiveProfileChanged += _ => RaiseProfile();
        services.Workspace.Layouts.CollectionChanged += (_, _) => RaiseProfile();
        Loc.Instance.LanguageChanged += () =>
        {
            Fps.RefreshLabel();
            Frames.RefreshLabels();
            foreach (DashboardCard card in Cards)
            {
                card.RefreshLabels();
            }
            RaiseTarget();
        };
        Update();
    }

    public LiveData Live { get; }
    public MetricCell Fps { get; }
    public DashboardCard Frames { get; }
    public DashboardCard Cpu { get; }
    public DashboardCard Gpu { get; }
    public DashboardCard Memory { get; }
    public DashboardCard Network { get; }
    public IReadOnlyList<DashboardCard> Cards { get; }

    public FrameTimeGraphWidget FrameGraph { get; } = new() { ShowLabel = false, HistoryFrames = 360, MaxMs = 0, FontSize = 12 };
    public SparklineWidget CpuSpark { get; } = new() { Metric = MetricId.CpuLoad, HistorySeconds = 60, Min = 0, Max = 100, ShowLabel = false, ShowValue = false, Color = "#F97316" };
    public SparklineWidget GpuSpark { get; } = new() { Metric = MetricId.GpuLoad, HistorySeconds = 60, Min = 0, Max = 100, ShowLabel = false, ShowValue = false, Color = "#3B82F6" };
    public SparklineWidget MemSpark { get; } = new() { Metric = MetricId.MemLoad, HistorySeconds = 60, Min = 0, Max = 100, ShowLabel = false, ShowValue = false, Color = "#A855F7" };
    public SparklineWidget NetSpark { get; } = new() { Metric = MetricId.NetPing, HistorySeconds = 60, Min = 0, ShowLabel = false, ShowValue = false, Color = "#22C55E" };
    public BottleneckWidget Bottleneck { get; } = new() { ShowLabel = false, FontSize = 16 };

    public ObservableCollection<ActiveAlert> ActiveAlerts => _services.Alerts.ActiveAlerts;

    public string TargetText => string.IsNullOrEmpty(Live.TargetProcess) ? Loc.Get("Dash_NoTarget") : Live.TargetProcess;

    public string TargetDetails
    {
        get
        {
            if (string.IsNullOrEmpty(Live.TargetProcess))
            {
                return string.Empty;
            }
            string api = Live.TargetApi switch
            {
                GraphicsApi.Dxgi => "DXGI · D3D10/11/12",
                GraphicsApi.D3D9 => "Direct3D 9",
                GraphicsApi.KernelPresent => "DxgKrnl · Vulkan / OpenGL",
                _ => "—",
            };
            return api + " · " + Loc.Get(Live.IsTargetForeground ? "Dash_Foreground" : "Dash_Background");
        }
    }

    public string ActiveProfileName => _services.Profiles.ActiveProfile?.Name ?? string.Empty;

    public OverlayLayout ActiveLayout => _services.Workspace.ActiveLayout;

    private void Update()
    {
        Fps.Update(Live);
        Frames.Update(Live);
        foreach (DashboardCard card in Cards)
        {
            card.Update(Live);
        }
        ref readonly TelemetrySnapshot s = ref Live.Current;
        if (!s.Cpu.ProcessorNameIs(_cpuName))
        {
            _cpuName = s.Cpu.GetName();
            Cpu.Subtitle = $"{_cpuName} · {s.Cpu.PhysicalCount}C / {s.Cpu.LogicalCount}T";
        }
        ref readonly GpuStats gpu = ref TelemetrySnapshot.GetPrimaryGpu(in s);
        if (!gpu.NameIs(_gpuName))
        {
            _gpuName = gpu.GetName();
            Gpu.Subtitle = _gpuName;
        }
        if (!ReferenceEquals(_lastLayout, ActiveLayout))
        {
            _lastLayout = ActiveLayout;
            RaiseProfile();
        }
    }

    private void RaiseTarget()
    {
        OnPropertyChanged(nameof(TargetText));
        OnPropertyChanged(nameof(TargetDetails));
    }

    private void RaiseProfile()
    {
        OnPropertyChanged(nameof(ActiveProfileName));
        OnPropertyChanged(nameof(ActiveLayout));
    }
}
