using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Telemetry.Interop;

namespace ZeloraPulse.DesktopHub.Services;

/// <summary>
/// Animated sample telemetry used while the engine is not connected, so the dashboard
/// and the layout designer always show realistic content.
/// </summary>
internal static unsafe class DemoData
{
    private static TelemetrySnapshot _snapshot;
    private static readonly float[] Frames = new float[2048];
    private static readonly bool[] Stutter = new bool[2048];
    private static int _frameCount;
    private static long _version;
    private static readonly Random Rng = new(7);

    static DemoData()
    {
        fixed (char* p = _snapshot.Frame.ProcessName) Write(p, "DemoGame.exe");
        fixed (char* p = _snapshot.Cpu.Name) Write(p, "Demo CPU 8-Core");
        fixed (char* p = _snapshot.Network.PingTarget) Write(p, "1.1.1.1");
        _snapshot.GpuCount = 1;
        fixed (char* p = _snapshot.Gpus[0].Name) Write(p, "Demo GPU");
        Update(0);
    }

    public static ref TelemetrySnapshot Snapshot => ref _snapshot;

    public static long Version => _version;

    public static void Update(double t)
    {
        double wave = Math.Sin(t * 0.7);
        ref TelemetrySnapshot s = ref _snapshot;
        s.PublishCount++;
        s.UnixTimeMs = DateTimeOffset.UtcNow.ToUnixTimeMilliseconds();

        // Frames: ~144 FPS with jitter and an occasional hitch.
        for (int i = 0; i < 14; i++)
        {
            bool hitch = Rng.NextDouble() < 0.01;
            float ft = hitch ? 22f + (float)Rng.NextDouble() * 10f : 6.94f + (float)(Rng.NextDouble() - 0.5) * 1.2f + (float)wave * 0.4f;
            int idx = _frameCount % Frames.Length;
            Frames[idx] = ft;
            Stutter[idx] = hitch;
            _frameCount++;
        }
        _version++;
        ref FrameStats f = ref s.Frame;
        f.TargetPid = 4242;
        f.Api = GraphicsApi.Dxgi;
        f.Flags = FrameFlags.ForegroundTarget;
        f.FrameTimeMs = Frames[(_frameCount - 1) % Frames.Length];
        f.FrameTimeAvgMs = 7.02f + (float)wave * 0.2f;
        f.InstantFps = 1000f / (6.94f + (float)wave * 0.35f);
        f.AverageFps = 1000f / f.FrameTimeAvgMs;
        f.OnePercentLowFps = 96.4f + (float)wave * 3f;
        f.PointOnePercentLowFps = 71.8f + (float)wave * 4f;
        f.FrameTimeP99Ms = 10.4f;
        f.FrameTimeP999Ms = 14.2f;
        f.FrameTimeMinMs = 5.9f;
        f.FrameTimeMaxMs = 31.6f;
        f.PresentApiMs = 0.21f;
        f.WindowSeconds = 10f;
        f.WindowFrameCount = 1420;
        f.StutterCountWindow = 3;
        f.TotalFrames += 14;

        ref CpuStats c = ref s.Cpu;
        c.LogicalCount = 16;
        c.PhysicalCount = 8;
        c.TotalLoadPct = 38f + (float)wave * 6f;
        c.BaseMhz = 3400;
        c.PackageTempC = 67f + (float)wave * 3f;
        c.MaxCoreTempC = 72f + (float)wave * 3f;
        c.PackagePowerW = 74f + (float)wave * 8f;
        float maxLoad = 0;
        for (int i = 0; i < 16; i++)
        {
            float load = (float)Math.Clamp(25 + 40 * Math.Sin(t * 0.5 + i * 0.9) + (i == 2 ? 45 : 0), 2, 100);
            c.Cores[i] = new CpuCoreSample { LoadPct = load, EffectiveMhz = 4450 + i * 12 + (float)wave * 120, TempC = float.NaN };
            if (load > maxLoad)
            {
                maxLoad = load;
                c.MaxCoreLoadIndex = (uint)i;
            }
        }
        c.MaxCoreLoadPct = maxLoad;
        c.AvgEffectiveMhz = 4520 + (float)wave * 90;
        c.MaxEffectiveMhz = 4680 + (float)wave * 60;

        ref GpuStats g = ref s.Gpus[0];
        g.VendorId = 0x10DE;
        g.LoadPct = 96f + (float)wave * 3f;
        g.CoreClockMhz = 2745 + (float)wave * 30;
        g.MemClockMhz = 10501;
        g.MemControllerLoadPct = 48 + (float)wave * 5;
        g.TempC = 66 + (float)wave * 2;
        g.HotspotC = 79 + (float)wave * 4;
        g.MemJunctionC = 74 + (float)wave * 2;
        g.PowerW = 286 + (float)wave * 18;
        g.PowerLimitW = 350;
        g.FanRpm = 1650 + (float)wave * 60;
        g.FanPct = 54;
        g.VramTotalBytes = 12UL * 1024 * 1024 * 1024;
        g.VramUsedBytes = (ulong)((8.6 + wave * 0.2) * 1024 * 1024 * 1024);

        ref MemoryStats m = ref s.Memory;
        m.PhysTotalBytes = 32UL * 1024 * 1024 * 1024;
        m.PhysUsedBytes = (ulong)(17.4 * 1024 * 1024 * 1024);
        m.LoadPct = 54.4f;
        m.CommitUsedBytes = 26UL * 1024 * 1024 * 1024;
        m.CommitLimitBytes = 38UL * 1024 * 1024 * 1024;
        m.PageFaultsPerSec = 3200 + (float)wave * 800;
        m.HardFaultsPerSec = 40;

        s.Disk.ReadBytesPerSec = (12 + wave * 6) * 1024 * 1024;
        s.Disk.WriteBytesPerSec = 1.5 * 1024 * 1024;
        s.Disk.ActiveTimePct = 4;
        s.Network.PingMs = 14 + (float)Math.Abs(wave) * 4;
        s.Network.JitterMs = 1.3f;
        s.Network.PacketLossPct = 0;
        s.Network.RxBytesPerSec = 1.2 * 1024 * 1024;
        s.Network.TxBytesPerSec = 0.2 * 1024 * 1024;
    }

    public static int CopyFrames(Span<float> frameTimes, Span<bool> stutter)
    {
        int n = Math.Min(Math.Min(frameTimes.Length, _frameCount), Frames.Length);
        int start = _frameCount - n;
        for (int i = 0; i < n; i++)
        {
            int idx = (start + i) % Frames.Length;
            frameTimes[i] = Frames[idx];
            if (!stutter.IsEmpty)
            {
                stutter[i] = Stutter[idx];
            }
        }
        return n;
    }

    public static int CopyHistory(MetricId metric, Span<float> destination)
    {
        float baseValue = MetricCatalog.Read(metric, in _snapshot);
        if (!float.IsFinite(baseValue))
        {
            destination.Fill(float.NaN);
            return destination.Length;
        }
        double phase = (_snapshot.PublishCount * 0.1) + (int)metric;
        for (int i = 0; i < destination.Length; i++)
        {
            double k = 1 + 0.07 * Math.Sin((i + phase * 10) * 0.13) + 0.03 * Math.Sin((i + phase) * 0.71);
            destination[i] = (float)(baseValue * k);
        }
        return destination.Length;
    }

    private static void Write(char* destination, string text)
    {
        int n = Math.Min(text.Length, IpcConstants.NameChars - 1);
        for (int i = 0; i < n; i++)
        {
            destination[i] = text[i];
        }
        destination[n] = '\0';
    }
}
