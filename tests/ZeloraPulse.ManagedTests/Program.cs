// =====================================================================================
//  ZeloraPulse.ManagedTests - self-contained test runner for the managed layer (Phase 2), the
//  hub <-> native overlay contracts (Phase 3), the in-game render hook (Phase 4) and the
//  benchmark analyzer + web companion (Phase 5) and the GitHub updater. Includes cross-language tests against the
//  real native TelemetryHost and ZeloraPulse.Overlay processes.
//  Exit code = number of failed checks.
// =====================================================================================
using System.Diagnostics;
using System.IO;
using System.Net.Http;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Runtime.CompilerServices;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using ZeloraPulse.Core.Alerts;
using ZeloraPulse.Core.Analysis;
using ZeloraPulse.Companion;
using ZeloraPulse.Core.Benchmarks;
using ZeloraPulse.Core.Hotkeys;
using ZeloraPulse.Core.InGame;
using ZeloraPulse.Core.Layout;
using ZeloraPulse.Core.Metrics;
using ZeloraPulse.Core.Persistence;
using ZeloraPulse.Core.Profiles;
using ZeloraPulse.Core.Settings;
using ZeloraPulse.Core.Updates;
using ZeloraPulse.Localization;
using ZeloraPulse.Telemetry;
using ZeloraPulse.Telemetry.Interop;

int failures = 0;
int checks = 0;

void Check(bool condition, string what, [CallerLineNumber] int line = 0)
{
    checks++;
    if (!condition)
    {
        failures++;
        Console.WriteLine($"    FAIL (line {line}): {what}");
    }
}

void Run(string name, Action test)
{
    int before = failures;
    Console.WriteLine($"[ RUN  ] {name}");
    try
    {
        test();
    }
    catch (Exception ex)
    {
        failures++;
        Console.WriteLine($"    EXCEPTION: {ex}");
    }
    Console.WriteLine($"[ {(failures == before ? " OK " : "FAIL")} ] {name}");
}

static TelemetrySnapshot Snapshot(Action<Ref> configure)
{
    var holder = new Ref();
    holder.Value.GpuCount = 1;
    holder.Value.Frame.TargetPid = 1234;
    holder.Value.Frame.AverageFps = 120;
    configure(holder);
    return holder.Value;
}

// ---------------------------------------------------------------- IPC mirror ----------
Run("IPC: C# mirror structs match the native v1 layout", () =>
{
    IReadOnlyList<string> errors = LayoutGuard.Validate();
    foreach (string e in errors)
    {
        Console.WriteLine("    " + e);
    }
    Check(errors.Count == 0, "LayoutGuard.Validate() reports no mismatch");
    Check(Unsafe.SizeOf<TelemetrySnapshot>() == 3544, "TelemetrySnapshot is 3544 bytes");
});

Run("IPC: cross-language read from the native TelemetryHost", () =>
{
    string host = Path.Combine(AppContext.BaseDirectory, "ZeloraPulse.TelemetryHost.exe");
    if (!File.Exists(host))
    {
        Console.WriteLine("    skipped: native host not built next to the tests");
        return;
    }
    using (var probe = new TelemetryReader())
    {
        if (probe.Open() == ChannelStatus.Ok && probe.IsWriterAlive())
        {
            Console.WriteLine("    skipped: a telemetry engine is already running");
            return;
        }
    }

    using Process process = Process.Start(new ProcessStartInfo(host, "--no-etw --ping-host off --publish-ms 50 --duration-sec 15 --quiet")
    {
        UseShellExecute = false,
        CreateNoWindow = true,
        RedirectStandardOutput = true,
    })!;
    try
    {
        using var reader = new TelemetryReader();
        var sw = Stopwatch.StartNew();
        ChannelStatus status = ChannelStatus.NotFound;
        while (sw.ElapsedMilliseconds < 10000)
        {
            status = reader.Open();
            if (status == ChannelStatus.Ok && reader.State == WriterState.Running)
            {
                break;
            }
            reader.Close();
            Thread.Sleep(200);
        }
        Check(status == ChannelStatus.Ok, $"reader opened the channel ({status})");
        Check(reader.Header.WriterProcessId == (uint)process.Id, "writer PID is the spawned host");
        Check((reader.Capabilities & SourceFlags.Pdh) != 0, "engine reports PDH capability");

        TelemetrySnapshot first = default;
        bool read = false;
        for (int i = 0; i < 40 && !(read = reader.TryReadSnapshot(ref first) && first.PublishCount > 2); i++)
        {
            Thread.Sleep(100);
        }
        Check(read, "seqlock snapshot read succeeded");
        Check(first.Cpu.LogicalCount == (uint)Math.Min(Environment.ProcessorCount, IpcConstants.MaxLogicalCpus), $"logical CPUs {first.Cpu.LogicalCount} == {Environment.ProcessorCount}");
        Check(first.Cpu.GetName().Length > 0, $"CPU name '{first.Cpu.GetName()}'");
        Check(first.Memory.PhysTotalBytes > 0, "physical memory total > 0");
        Check(float.IsFinite(first.Cpu.TotalLoadPct), "CPU load is a number");
        Thread.Sleep(400);
        TelemetrySnapshot second = default;
        Check(reader.TryReadSnapshot(ref second) && second.PublishCount > first.PublishCount, "publish count advances");
        Check(reader.HeartbeatAgeMs() < 1000, $"heartbeat fresh ({reader.HeartbeatAgeMs()} ms)");
        Console.WriteLine($"    native → C#: {first.Cpu.GetName()} · {first.Cpu.LogicalCount} T · load {first.Cpu.TotalLoadPct:0.0}% · GPU0 {TelemetrySnapshot.GetPrimaryGpu(in first).GetName()}");

        // Background service path (what the DesktopHub uses).
        var history = new MetricHistoryStore();
        using var service = new TelemetryService(50);
        service.AddConsumer(history);
        service.Start();
        sw.Restart();
        TelemetrySnapshot latest = default;
        while (sw.ElapsedMilliseconds < 5000 && !(service.State == ConnectionState.Connected && service.CopyLatest(ref latest) && history.Version > 3))
        {
            Thread.Sleep(50);
        }
        Check(service.State == ConnectionState.Connected, $"service connected ({service.State})");
        Check(latest.PublishCount > 0, "service copied a snapshot");
        Check(history.Version > 3, "snapshot consumer was fed");
        Span<float> recent = stackalloc float[4];
        Check(history.CopyRecent(MetricId.CpuLoad, recent) > 0 && float.IsFinite(recent[0]), "metric history holds CPU load samples");
        service.Stop();
    }
    finally
    {
        if (!process.HasExited)
        {
            process.Kill();
        }
    }
});

// ---------------------------------------------------------------- layouts -------------
Run("Layout: default layouts survive a JSON round trip", () =>
{
    foreach (OverlayLayout layout in LayoutTools.CreateDefaults())
    {
        string json = JsonStore.Serialize(layout, ZeloraJsonContext.Default.OverlayLayout);
        OverlayLayout copy = JsonStore.Deserialize(json, ZeloraJsonContext.Default.OverlayLayout)!;
        Check(JsonStore.Serialize(copy, ZeloraJsonContext.Default.OverlayLayout) == json, $"{layout.Id}: stable round trip");
        Check(copy.Widgets.Count == layout.Widgets.Count, $"{layout.Id}: widget count");
        Check(copy.Widgets.Select(w => w.GetType()).SequenceEqual(layout.Widgets.Select(w => w.GetType())), $"{layout.Id}: widget types preserved");
    }
    string sample = JsonStore.Serialize(LayoutTools.CreateDefaults()[1], ZeloraJsonContext.Default.OverlayLayout);
    Check(sample.Contains("\"type\": \"frameTimeGraph\"") && sample.Contains("\"metric\": \"GpuLoad\""), "readable discriminators and enum names");
});

Run("Layout: hand-edited JSON (discriminator not first, comments) and normalisation", () =>
{
    const string json = """
    {
      // hand written
      "id": "x", "name": "Hand", "canvas": { "width": 200, "height": 100 },
      "widgets": [
        { "x": 500, "y": 10, "width": 80, "height": 20, "type": "text", "metric": "NetPing", "id": "a" },
        { "id": "a", "type": "progressBar", "metric": "CpuLoad", "x": 0, "y": 0, "width": 9999, "height": 5 },
      ]
    }
    """;
    OverlayLayout layout = LayoutTools.Normalize(JsonStore.Deserialize(json, ZeloraJsonContext.Default.OverlayLayout)!);
    Check(layout.Widgets[0] is TextWidget { Metric: MetricId.NetPing }, "out-of-order discriminator parsed");
    Check(layout.Widgets[0].X + layout.Widgets[0].Width <= 200, "widget clamped inside the canvas");
    Check(layout.Widgets[1].Width <= 200 && layout.Widgets[1].Height >= layout.Widgets[1].MinHeight, "oversized widget clamped, min height enforced");
    Check(layout.Widgets[0].Id != layout.Widgets[1].Id, "duplicate ids repaired");
});

// ---------------------------------------------------------------- alerts --------------
Run("Alerts: duration filter, hysteresis and per-metric severity", () =>
{
    var engine = new AlertEngine();
    var rule = new AlertRule { Metric = MetricId.GpuHotspot, Op = CompareOp.Greater, Threshold = 85, Hysteresis = 2, MinDurationMs = 1000, Severity = AlertSeverity.Critical };
    engine.Rules.Add(rule);
    TelemetrySnapshot Hot(float c) => Snapshot(r => r.Value.Gpus[0].HotspotC = c);

    Check(engine.Evaluate(Hot(90), 0).Count == 0, "no alert before the duration elapsed");
    Check(engine.Evaluate(Hot(91), 500).Count == 0, "still pending at 500 ms");
    IReadOnlyList<AlertTransition> raised = engine.Evaluate(Hot(92), 1000);
    Check(raised.Count == 1 && raised[0].Raised, "raised after 1000 ms");
    Check(engine.SeverityOf(MetricId.GpuHotspot) == AlertSeverity.Critical, "metric severity is critical");
    Check(engine.Evaluate(Hot(84), 1100).Count == 0 && engine.ActiveAlerts.Count == 1, "84 °C is inside the hysteresis band (stays active)");
    IReadOnlyList<AlertTransition> cleared = engine.Evaluate(Hot(82), 1200);
    Check(cleared.Count == 1 && !cleared[0].Raised && engine.ActiveAlerts.Count == 0, "cleared below threshold - hysteresis");
    Check(engine.Evaluate(Hot(90), 1300).Count == 0 && engine.Evaluate(Hot(80), 1400).Count == 0 && engine.Evaluate(Hot(90), 1500).Count == 0, "a short spike does not fire");
    Check(engine.Evaluate(Hot(float.NaN), 5000).Count == 0, "unavailable metric never fires");
});

// ---------------------------------------------------------------- profiles ------------
Run("Profiles: auto-switch by process, manual cycling", () =>
{
    var manager = new ProfileManager();
    manager.Load(ProfileStore.CreateDefaults(), "default");
    var changes = new List<string>();
    manager.ActiveProfileChanged += p => changes.Add(p.Id);
    manager.OnTargetProcessChanged("cs2.exe");
    Check(manager.ActiveProfile?.Id == "competitive", "cs2.exe activates the competitive profile");
    manager.OnTargetProcessChanged("CS2.EXE");
    Check(changes.Count == 1, "same process (case-insensitive) does not re-trigger");
    manager.Cycle(+1);
    Check(manager.ActiveProfile?.Id == "default" && manager.IsManualOverride, "manual cycle wraps around");
    manager.OnTargetProcessChanged("notepad.exe");
    Check(manager.ActiveProfile?.Id == "default" && !manager.IsManualOverride, "unknown process falls back to default");
    manager.AutoSwitch = false;
    manager.OnTargetProcessChanged("cs2.exe");
    Check(manager.ActiveProfile?.Id == "default", "auto-switch disabled keeps the profile");
});

// ---------------------------------------------------------------- hotkeys -------------
Run("Hotkeys: gesture parsing and formatting", () =>
{
    Check(HotkeyGesture.TryParse("Ctrl+Shift+O", out HotkeyGesture g) && g.ToString() == "Ctrl+Shift+O", "Ctrl+Shift+O round trip");
    Check(g.Modifiers == (HotkeyModifiers.Control | HotkeyModifiers.Shift) && g.VirtualKey == 'O', "modifiers + VK");
    Check(HotkeyGesture.TryParse("alt+ctrl+pagedown", out g) && g.ToString() == "Ctrl+Alt+PageDown", "normalised order and names");
    Check(HotkeyGesture.TryParse("F10", out g) && g.VirtualKey == 0x79, "function key without modifier allowed");
    Check(!HotkeyGesture.TryParse("O", out _), "letter without modifier rejected (would steal game input)");
    Check(!HotkeyGesture.TryParse("Ctrl+Shift", out _), "modifiers only rejected");
    Check(!HotkeyGesture.TryParse("Ctrl+Nope", out _), "unknown key rejected");
});

// ---------------------------------------------------------------- metrics -------------
Run("Metrics: catalog, history store and bottleneck heuristic", () =>
{
    Check(MetricCatalog.Count == Enum.GetValues<MetricId>().Length, "every MetricId has a definition");
    TelemetrySnapshot s = Snapshot(r =>
    {
        r.Value.Gpus[0].VramUsedBytes = 6UL << 30;
        r.Value.Gpus[0].VramTotalBytes = 12UL << 30;
    });
    Check(Math.Abs(MetricCatalog.Read(MetricId.GpuVramPct, in s) - 50f) < 0.01f, "VRAM % derived");
    Check(Math.Abs(MetricCatalog.Read(MetricId.GpuVramUsed, in s) - 6f) < 0.01f, "VRAM GB derived");
    Check(MetricCatalog.Format(float.NaN, "0") == "—", "NaN formats as a dash");
    Check(MetricCatalog.Format(12.5f, "0.0", CultureInfo.GetCultureInfo("tr-TR")) == "12,5", "Turkish decimal separator");

    var history = new MetricHistoryStore(capacity: 4);
    for (int i = 1; i <= 6; i++)
    {
        int v = i;
        history.OnSnapshot(Snapshot(r => r.Value.Cpu.TotalLoadPct = v));
    }
    Span<float> buffer = stackalloc float[3];
    Check(history.CopyRecent(MetricId.CpuLoad, buffer) == 3 && buffer[0] == 4 && buffer[2] == 6, "history keeps the newest samples in order");

    var analyzer = new BottleneckAnalyzer();
    BottleneckResult gpu = analyzer.Evaluate(Snapshot(r => { r.Value.Gpus[0].LoadPct = 99; r.Value.Cpu.MaxCoreLoadPct = 50; }));
    Check(gpu.Kind == BottleneckKind.Gpu, $"GPU bound ({gpu.Kind})");
    var analyzer2 = new BottleneckAnalyzer();
    BottleneckResult cpu = analyzer2.Evaluate(Snapshot(r => { r.Value.Gpus[0].LoadPct = 55; r.Value.Cpu.MaxCoreLoadPct = 97; }));
    Check(cpu.Kind == BottleneckKind.Cpu, $"CPU bound ({cpu.Kind})");
    Check(new BottleneckAnalyzer().Evaluate(Snapshot(r => r.Value.Frame.TargetPid = 0)).Kind == BottleneckKind.NoData, "no target = no data");
});

Run("Frames: frame-time history follows the target", () =>
{
    var frames = new FrameTimeHistory(16);
    FrameRecord[] batch =
    [
        new() { ProcessId = 1, FrameTimeMs = 7 },
        new() { ProcessId = 1, FrameTimeMs = 8, Flags = FrameFlags.Stutter },
        new() { ProcessId = 2, FrameTimeMs = 16, Flags = FrameFlags.TargetChanged },
        new() { ProcessId = 2, FrameTimeMs = 17 },
    ];
    frames.Append(batch);
    Span<float> t = stackalloc float[8];
    Span<bool> st = stackalloc bool[8];
    int n = frames.CopyRecent(t, st);
    Check(n == 2 && t[0] == 16 && t[1] == 17 && frames.ProcessId == 2, "target change resets the history");
});

// ---------------------------------------------------------------- localisation --------
Run("Localization: TR / EN / DE tables are complete and consistent", () =>
{
    IReadOnlyDictionary<string, string> en = Loc.GetTable(CultureInfo.InvariantCulture);
    IReadOnlyDictionary<string, string> tr = Loc.GetTable(CultureInfo.GetCultureInfo("tr"));
    IReadOnlyDictionary<string, string> de = Loc.GetTable(CultureInfo.GetCultureInfo("de"));
    Check(en.Count > 250, $"neutral table has {en.Count} keys");
    foreach ((string name, IReadOnlyDictionary<string, string> table) in new[] { ("tr", tr), ("de", de) })
    {
        var missing = en.Keys.Except(table.Keys).ToList();
        Check(missing.Count == 0, $"{name}: missing keys {string.Join(", ", missing.Take(5))}");
        Check(table.Values.All(v => v.Length > 0), $"{name}: no empty values");
        var placeholderMismatch = en.Where(kv => table.TryGetValue(kv.Key, out string? v) &&
            Regex.Matches(kv.Value, @"\{\d\}").Count != Regex.Matches(v, @"\{\d\}").Count).Select(kv => kv.Key).ToList();
        Check(placeholderMismatch.Count == 0, $"{name}: placeholder mismatch in {string.Join(", ", placeholderMismatch)}");
    }
    foreach (MetricId id in Enum.GetValues<MetricId>())
    {
        Check(en.ContainsKey("Metric_" + id) && en.ContainsKey("MetricShort_" + id), $"metric {id} has labels");
    }
    Loc.Instance.SetLanguage("de");
    Check(Loc.Get("Nav_Settings") == "Einstellungen", "runtime switch to German");
    Loc.Instance.SetLanguage("tr");
    Check(Loc.Get("Nav_Settings") == "Ayarlar", "runtime switch to Turkish");
    Loc.Instance.SetLanguage("en");
});

// ---------------------------------------------------------------- persistence ---------
Run("Layout: vertical / horizontal arrange and the new bar layout", () =>
{
    OverlayLayout detailed = LayoutTools.CreateDefaults().First(l => l.Id == "detailed");
    int count = detailed.Widgets.Count;
    LayoutTools.Arrange(detailed, LayoutOrientation.Horizontal, padding: 10, gap: 6);
    Check(detailed.Widgets.Count == count, "no widget lost");
    static bool Overlap(OverlayWidget a, OverlayWidget b) =>
        a.X < b.X + b.Width && b.X < a.X + a.Width && a.Y < b.Y + b.Height && b.Y < a.Y + a.Height;
    Check(detailed.Widgets.SelectMany((a, i) => detailed.Widgets.Skip(i + 1), (a, b) => Overlap(a, b)).All(o => !o), "rows without overlap");
    Check(detailed.Canvas.Width <= 1840 && detailed.Canvas.Width > 2 * detailed.Canvas.Height, "a wide strip that still fits a 1920 px screen");
    OverlayLayout few = LayoutTools.CreateDefaults().First(l => l.Id == "minimal");
    LayoutTools.Arrange(few, LayoutOrientation.Horizontal, padding: 10, gap: 6);
    Check(few.Widgets.Select(w => w.Y + w.Height / 2).Distinct().Count() == 1 || few.Canvas.Height == few.Widgets.Max(w => w.Height) + 20, "small layouts stay a single row");
    Check(detailed.Widgets.All(w => w.X + w.Width <= detailed.Canvas.Width && w.Y + w.Height <= detailed.Canvas.Height), "every widget inside the canvas");
    LayoutTools.Arrange(detailed, LayoutOrientation.Vertical, padding: 10, gap: 6);
    Check(detailed.Widgets.Zip(detailed.Widgets.Skip(1)).All(p => p.Second.Y >= p.First.Y + p.First.Height + 6 - 0.01) && detailed.Widgets.All(w => w.X == 10),
          "back to one column");
    Check(detailed.Canvas.Width == detailed.Widgets.Max(w => w.Width) + 20 && detailed.Canvas.Height > detailed.Canvas.Width, "canvas fits a tall panel");
    var theme = new LayoutTheme();
    theme.BackgroundPercent = 40;
    Check(theme.ShowBackground && Math.Abs(theme.BackgroundOpacity - 0.4) < 1e-9 && theme.EffectiveBackground == 0.4, "background slider 40 %");
    theme.BackgroundPercent = 0;
    Check(!theme.ShowBackground && theme.EffectiveBackground == 0 && theme.BackgroundPercent == 0, "slider at 0 % switches the panel off");
    theme.BackgroundPercent = 100;
    Check(theme.ShowBackground && theme.BackgroundOpacity == 1, "slider back to 100 %");
    var faint = new OverlayLayout();
    faint.Theme.BackgroundOpacity = 0.25;
    OverlayLayout roundTrip = LayoutTools.Clone(faint);
    Check(Math.Abs(roundTrip.Theme.BackgroundOpacity - 0.25) < 1e-9, "backgroundOpacity survives JSON");
    OverlayLayout bar = LayoutTools.CreateDefaults().First(l => l.Id == "bar");
    Check(bar.Canvas.Width > 4 * bar.Canvas.Height && bar.Canvas.Anchor == OverlayAnchor.TopCenter, "bar layout is a top-centred strip");

    string root = Path.Combine(Path.GetTempPath(), "zelora-tests-" + Guid.NewGuid().ToString("N")[..8]);
    try
    {
        // a 0.6 workspace where the user kept only "detailed": "bar" arrives once, the deleted ones stay deleted
        var paths = new AppDataPaths(root);
        paths.EnsureCreated();
        File.WriteAllText(paths.LayoutFile("detailed"), JsonStore.Serialize(LayoutTools.CreateDefaults()[1], ZeloraJsonContext.Default.OverlayLayout));
        var ws = new Workspace(paths);
        ws.Load();
        Check(ws.Layouts.Select(l => l.Id).Order().SequenceEqual(["bar", "detailed"]), "upgrade adds only the new built-in layout");
        File.Delete(paths.LayoutFile("bar"));
        var again = new Workspace(paths);
        again.Load();
        Check(again.Layouts.Count == 1, "a deleted built-in layout is not re-added");
    }
    finally
    {
        try { Directory.Delete(root, recursive: true); } catch (IOException) { }
    }
});

Run("Migration: data from the Zelora Tuner folder is copied once", () =>
{
    string root = Path.Combine(Path.GetTempPath(), "zelora-tests-" + Guid.NewGuid().ToString("N")[..8]);
    try
    {
        string legacy = Path.Combine(root, "ZeloraTuner");
        string target = Path.Combine(root, "ZeloraPulse");
        Directory.CreateDirectory(Path.Combine(legacy, "layouts"));
        File.WriteAllText(Path.Combine(legacy, "settings.json"), "{\"pollIntervalMs\": 250}");
        File.WriteAllText(Path.Combine(legacy, "layouts", "mine.json"), "{}");
        Check(LegacyMigration.MigrateData(legacy, target), "copied on first start");
        Check(File.ReadAllText(Path.Combine(target, "settings.json")).Contains("250") && File.Exists(Path.Combine(target, "layouts", "mine.json")),
              "files and sub folders arrive");
        Check(Directory.Exists(legacy), "old folder kept as a backup");
        File.WriteAllText(Path.Combine(target, "settings.json"), "{}");
        Check(!LegacyMigration.MigrateData(legacy, target) && File.ReadAllText(Path.Combine(target, "settings.json")) == "{}",
              "never overwrites an existing new folder");
        Check(!LegacyMigration.MigrateData(Path.Combine(root, "missing"), Path.Combine(root, "other")), "nothing to migrate");
        LegacyMigration.CleanupLocal(legacy);
        Check(!Directory.Exists(legacy), "local cleanup removes the old folder");
    }
    finally
    {
        try { Directory.Delete(root, recursive: true); } catch (IOException) { }
    }
});

Run("Workspace: first-run seeding, corrupt-file recovery, runtime.json", () =>
{
    string root = Path.Combine(Path.GetTempPath(), "zelora-tests-" + Guid.NewGuid().ToString("N")[..8]);
    try
    {
        var ws = new Workspace(new AppDataPaths(root));
        ws.Load();
        Check(ws.Layouts.Count == 4 && ws.Profiles.Profiles.Count == 2 && ws.Alerts.Rules.Count > 0, "defaults seeded");
        Check(File.Exists(Path.Combine(root, "runtime.json")) && File.Exists(Path.Combine(root, "layouts", "detailed.json")), "files written");
        ws.Settings.PollIntervalMs = 250;
        ws.Profiles.Activate(ws.Profiles.Profiles[1]);
        ws.SaveAll();
        string runtime = File.ReadAllText(Path.Combine(root, "runtime.json"));
        Check(runtime.Contains("\"activeLayoutId\": \"minimal\""), "runtime.json points at the active profile's layout");

        var reloaded = new Workspace(new AppDataPaths(root));
        reloaded.Load();
        Check(reloaded.Settings.PollIntervalMs == 250 && reloaded.Profiles.ActiveProfile?.Id == "competitive", "settings + active profile persisted");

        File.WriteAllText(Path.Combine(root, "settings.json"), "{ this is not json");
        var corrupt = new Workspace(new AppDataPaths(root));
        corrupt.Load();
        Check(corrupt.LoadErrors.Count == 1 && corrupt.Settings.PollIntervalMs == 100, "corrupt settings reported and replaced by defaults");
    }
    finally
    {
        Directory.Delete(root, recursive: true);
    }
});

// ---------------------------------------------------------------- overlay (Phase 3) ---
Run("Overlay: runtime.json carries alerts, focus mode and localized strings", () =>
{
    string root = Path.Combine(Path.GetTempPath(), "zelora-tests-" + Guid.NewGuid().ToString("N")[..8]);
    try
    {
        var ws = new Workspace(new AppDataPaths(root));
        ws.Load();
        ws.Settings.OverlayFocusMode = OverlayFocusMode.Always;
        ws.Settings.OverlayHideFromCapture = true;
        ws.Localization = () => new RuntimeLocalization("tr", ",", ".",
            OverlayStringKeys.All.ToDictionary(k => k, k => "tr:" + k));
        ws.Alerts.Rules.Clear();
        ws.Alerts.Rules.Add(new AlertRule { Metric = MetricId.GpuHotspot, Op = CompareOp.Greater, Threshold = 85, MinDurationMs = 0, Severity = AlertSeverity.Critical });
        TelemetrySnapshot hot = Snapshot(r => r.Value.Gpus[0].HotspotC = 99);
        ws.Alerts.Evaluate(in hot, 1000);
        ws.Alerts.Evaluate(in hot, 2000);
        ws.PublishRuntimeState();

        using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(ws.Paths.Runtime));
        JsonElement r = doc.RootElement;
        Check(r.GetProperty("overlayFocusMode").GetString() == "Always", "focus mode written as enum name");
        Check(r.GetProperty("overlayHideFromCapture").GetBoolean(), "capture exclusion written");
        Check(r.GetProperty("hubProcessId").GetInt32() == Environment.ProcessId, "hub pid written");
        Check(r.GetProperty("language").GetString() == "tr", "language written");
        Check(r.GetProperty("numberFormat").GetProperty("decimalSeparator").GetString() == ",", "number format written");
        JsonElement alerts = r.GetProperty("alerts");
        Check(alerts.GetArrayLength() == 1 && alerts[0].GetProperty("metric").GetString() == "GpuHotspot" &&
              alerts[0].GetProperty("severity").GetString() == "Critical", "active alert published by metric name");
        JsonElement strings = r.GetProperty("strings");
        Check(strings.TryGetProperty("MetricShort_FpsInstant", out JsonElement fps) && fps.GetString() == "tr:MetricShort_FpsInstant",
              "string keys are not camel-cased");
        Check(strings.EnumerateObject().Count() == MetricCatalog.Count + OverlayStringKeys.Fixed.Count, "every overlay string published");

        string layoutJson = File.ReadAllText(Path.Combine(root, "layouts", "detailed.json"));
        Check(!layoutJson.Contains("\"kind\"") && !layoutJson.Contains("\"boundMetric\"") && !layoutJson.Contains("\"minWidth\""),
              "computed widget properties are not serialized");
    }
    finally
    {
        Directory.Delete(root, recursive: true);
    }
});

Run("Overlay: native catalog and string keys match the managed ones", () =>
{
    string exe = Path.Combine(AppContext.BaseDirectory, "ZeloraPulse.Overlay.exe");
    if (!File.Exists(exe))
    {
        Console.WriteLine("    skipped: native overlay not built next to the tests");
        return;
    }
    string dump = Path.Combine(Path.GetTempPath(), "zelora-catalog-" + Guid.NewGuid().ToString("N")[..8] + ".json");
    try
    {
        using (Process p = Process.Start(new ProcessStartInfo(exe) { ArgumentList = { "--dump-catalog", dump }, UseShellExecute = false })!)
        {
            Check(p.WaitForExit(10_000) && p.ExitCode == 0, "--dump-catalog exits with 0");
        }
        using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(dump));
        JsonElement[] metrics = [.. doc.RootElement.GetProperty("metrics").EnumerateArray()];
        IReadOnlyDictionary<string, string> en = Loc.GetTable(CultureInfo.InvariantCulture);
        Check(metrics.Length == MetricCatalog.Count, $"native catalog has {metrics.Length} metrics");
        for (int i = 0; i < Math.Min(metrics.Length, MetricCatalog.Count); i++)
        {
            MetricDefinition def = MetricCatalog.All[i];
            JsonElement m = metrics[i];
            Check(m.GetProperty("id").GetString() == def.Id.ToString(), $"#{i}: id {def.Id}");
            Check(m.GetProperty("unit").GetString() == def.Unit, $"{def.Id}: unit");
            Check(m.GetProperty("format").GetString() == def.DefaultFormat, $"{def.Id}: default format");
            Check(m.GetProperty("englishShort").GetString() == en[def.ShortKey], $"{def.Id}: English fallback label equals the resx text");
        }
        string[] keys = [.. doc.RootElement.GetProperty("stringKeys").EnumerateArray().Select(e => e.GetString()!)];
        Check(keys.SequenceEqual(OverlayStringKeys.Fixed), "fixed string keys identical and in the same order");
        foreach (string key in OverlayStringKeys.Fixed.Where(k => k != OverlayStringKeys.BottleneckCaption))
        {
            Check(en.ContainsKey(key), $"resx has {key}");
        }
    }
    finally
    {
        File.Delete(dump);
    }
});

Run("Overlay: live process follows runtime.json (visible -> hidden -> quit)", () =>
{
    string exe = Path.Combine(AppContext.BaseDirectory, "ZeloraPulse.Overlay.exe");
    if (!File.Exists(exe))
    {
        Console.WriteLine("    skipped: native overlay not built next to the tests");
        return;
    }
    if (Process.GetProcessesByName("ZeloraPulse.Overlay").Length > 0)
    {
        Console.WriteLine("    skipped: an overlay is already running (single instance)");
        return;
    }
    string root = Path.Combine(Path.GetTempPath(), "zelora-tests-" + Guid.NewGuid().ToString("N")[..8]);
    var ws = new Workspace(new AppDataPaths(root));
    ws.Load();   // seeds layouts + runtime.json (detailed layout, visible)
    OverlayStatus? WaitFor(string state, int timeoutMs)
    {
        var sw = Stopwatch.StartNew();
        OverlayStatus? last = null;
        while (sw.ElapsedMilliseconds < timeoutMs)
        {
            last = JsonStore.TryLoadShared(ws.Paths.OverlayStatus, ZeloraJsonContext.Default.OverlayStatus) ?? last;
            if (last?.State == state)
            {
                return last;
            }
            Thread.Sleep(50);
        }
        Console.WriteLine($"    last state: {last?.State ?? "(none)"}");
        return null;
    }
    try
    {
        using Process p = Process.Start(new ProcessStartInfo(exe)
        {
            ArgumentList = { "--data-dir", root, "--demo", "--always", "--duration-sec", "20", "--parent-pid", Environment.ProcessId.ToString(CultureInfo.InvariantCulture) },
            UseShellExecute = false,
        })!;
        OverlayStatus? visible = WaitFor("Visible", 8000);
        Check(visible is not null && visible.ProcessId == p.Id, "overlay reports Visible");
        Check(visible is not null && (visible.RefreshHz is 60 or 120 or 144 || (visible.MonitorHz < 60 && visible.RefreshHz >= 30)),
              $"adaptive refresh tier ({visible?.RefreshHz} Hz on a {visible?.MonitorHz} Hz monitor)");
        Check(visible?.LayoutId == ws.ActiveLayout.Id, "draws the active profile's layout");

        ws.Settings.OverlayVisible = false;   // what the Ctrl+Shift+O hotkey does
        var sw = Stopwatch.StartNew();
        ws.PublishRuntimeState();
        Check(WaitFor("Disabled", 3000) is not null, "hides after runtime.json changes");
        Console.WriteLine($"    runtime.json change applied in {sw.ElapsedMilliseconds} ms");

        ws.Settings.OverlayVisible = true;
        ws.PublishRuntimeState();
        Check(WaitFor("Visible", 3000) is not null, "shows again");

        using (EventWaitHandle quit = EventWaitHandle.OpenExisting(@"Local\ZeloraPulse_Overlay_Quit"))
        {
            quit.Set();
        }
        Check(p.WaitForExit(3000) && p.ExitCode == 0, "exits cleanly on the hub's quit event");
        Check(WaitFor("Stopped", 1000) is not null, "final status Stopped");
        string log = File.ReadAllText(Path.Combine(root, "overlay.log"));
        Check(log.Contains("click-through=1") && log.Contains("topmost=1") && log.Contains("visible=1"), "window self-check: visible, top-most, click-through");
    }
    finally
    {
        for (int i = 0; i < 10; i++)
        {
            try
            {
                Directory.Delete(root, recursive: true);
                break;
            }
            catch (IOException)
            {
                Thread.Sleep(100);
            }
        }
    }
});

// ---------------------------------------------------------------- in-game overlay (Phase 4)
Run("InGame: hook status mirror matches the native v1 layout", () =>
{
    Check(Marshal.SizeOf<HookStatus>() == 272, $"HookStatus is {Marshal.SizeOf<HookStatus>()} bytes");
    Check(Marshal.OffsetOf<HookStatus>(nameof(HookStatus.Presents)) == 40, "Presents at 40");
    Check(Marshal.OffsetOf<HookStatus>(nameof(HookStatus.MessageBuffer)) == 80, "Message at 80");
    Check(!HookStatusReader.TryRead((uint)Environment.ProcessId, out _), "no hook in the test process");
});

Run("InGame: policy (modes, whitelist, block lists)", () =>
{
    var game = new GameProfile { Name = "Game", InGameOverlay = true };
    game.ProcessNames.Add("mygame.exe");
    var other = new GameProfile { Name = "Other" };
    other.ProcessNames.Add("other.exe");
    string[] none = [];
    Check(HookPolicy.Decide("mygame.exe", InGameOverlayMode.Disabled, game, none) == HookDecision.ModeDisabled, "disabled mode");
    Check(HookPolicy.Decide("mygame.exe", InGameOverlayMode.WhitelistOnly, game, none) == HookDecision.Allowed, "whitelisted profile");
    Check(HookPolicy.Decide("MYGAME.EXE", InGameOverlayMode.WhitelistOnly, game, none) == HookDecision.Allowed, "case-insensitive");
    Check(HookPolicy.Decide("other.exe", InGameOverlayMode.WhitelistOnly, other, none) == HookDecision.NotWhitelisted, "profile without in-game flag");
    Check(HookPolicy.Decide("other.exe", InGameOverlayMode.AllowAll, other, none) == HookDecision.Allowed, "allow-all mode");
    Check(HookPolicy.Decide("cs2.exe", InGameOverlayMode.AllowAll, null, none) == HookDecision.Blocked, "built-in anti-cheat title");
    Check(HookPolicy.Decide("mygame.exe", InGameOverlayMode.WhitelistOnly, game, [" MyGame.exe "]) == HookDecision.Blocked, "user block list wins");
    game.ProcessNames.Add("VALORANT-Win64-Shipping.exe");
    List<string> allowed = HookPolicy.AllowedProcesses(InGameOverlayMode.WhitelistOnly, [game, other], []);
    Check(allowed.Count == 1 && allowed[0] == "mygame.exe", "allow-list = whitelisted minus blocked: " + string.Join(",", allowed));
    Check(HookPolicy.AllowedProcesses(InGameOverlayMode.AllowAll, [game], []).SequenceEqual(["*"]), "allow-all publishes *");
    Check(HookPolicy.AllowedProcesses(InGameOverlayMode.Disabled, [game], []).Count == 0, "disabled publishes nothing");
});

Run("InGame: native block lists equal the managed one", () =>
{
    string injector = Path.Combine(AppContext.BaseDirectory, "ZeloraPulse.Injector.exe");
    if (!File.Exists(injector))
    {
        Console.WriteLine("    skipped: injector not built next to the tests");
        return;
    }
    using Process p = Process.Start(new ProcessStartInfo(injector, "--list-blocked") { UseShellExecute = false, RedirectStandardOutput = true })!;
    string json = p.StandardOutput.ReadToEnd();
    p.WaitForExit();
    using JsonDocument doc = JsonDocument.Parse(json);
    string[] native = [.. doc.RootElement.GetProperty("executables").EnumerateArray().Select(e => e.GetString()!)];
    Check(native.SequenceEqual(HookPolicy.BuiltInBlockedExecutables), "same executables in the same order");
    Check(doc.RootElement.GetProperty("modules").GetArrayLength() >= 10 && doc.RootElement.GetProperty("folders").GetArrayLength() >= 5, "module / folder lists present");
});

Run("Benchmark: statistics, CSV and JSON output", () =>
{
    var stats = new BenchmarkResult();
    float[] times = [.. Enumerable.Repeat(10f, 990), .. Enumerable.Repeat(40f, 10)];
    BenchmarkRecorder.Summarize(times, 10, stats);
    Check(stats.Frames == 1000 && stats.Stutters == 10, "counts");
    Check(Math.Abs(stats.FrameTimeAvgMs - 10.3) < 1e-6, $"average frame time {stats.FrameTimeAvgMs}");
    Check(Math.Abs(stats.OnePercentLowFps - 25.0) < 1e-6, $"1% low = mean of the worst 10 frames ({stats.OnePercentLowFps})");
    Check(Math.Abs(stats.PointOnePercentLowFps - 25.0) < 1e-6, "0.1% low");
    Check(stats.FrameTimeP99Ms == 10f && stats.FrameTimeP999Ms == 40f && stats.FrameTimeMaxMs == 40f, "percentiles");
    var empty = new BenchmarkResult();
    BenchmarkRecorder.Summarize([], 0, empty);
    Check(empty.Warning.Length > 0, "empty run explains why");

    string folder = Path.Combine(Path.GetTempPath(), "zelora-bench-" + Guid.NewGuid().ToString("N")[..8]);
    try
    {
        var recorder = new BenchmarkRecorder();
        Check(recorder.Start(4242, "Game.exe", "Default"), "starts");
        var frames = new FrameRecord[300];
        long qpc = Stopwatch.GetTimestamp();
        for (int i = 0; i < frames.Length; i++)
        {
            qpc += Stopwatch.Frequency / 144;
            frames[i] = new FrameRecord { ProcessId = i % 50 == 0 ? 7u : 4242u, PresentQpc = (ulong)qpc, FrameTimeMs = 6.94f, PresentApiMs = 0.2f };
        }
        recorder.OnFrames(frames);
        TelemetrySnapshot s = Snapshot(r => { r.Value.Gpus[0].LoadPct = 97; r.Value.Gpus[0].HotspotC = 84; });
        recorder.OnSnapshot(in s);
        BenchmarkResult? result = recorder.Stop(folder);
        Check(result is not null && result.Frames == 294, $"other processes filtered ({result?.Frames})");
        Check(result is not null && Math.Abs(result.AverageFps - 1000 / 6.94) < 0.01, "average FPS");
        Check(result is not null && result.GpuLoadAvg == 97 && result.GpuHotspotMax == 84, "sensor summary");
        Check(result is not null && File.ReadLines(result.FramesCsv).Count() == 295, "frames CSV: header + one row per frame");
        Check(result is not null && File.ReadLines(result.SensorsCsv).First().StartsWith("TimeMs,CpuLoadPct"), "sensors CSV header");
        string jsonPath = Path.ChangeExtension(result!.FramesCsv.Replace("_frames", string.Empty), ".json");
        Check(File.Exists(jsonPath) && File.ReadAllText(jsonPath).Contains("\"onePercentLowFps\""), "JSON summary written");
        Check(recorder.Stop(folder) is null && !recorder.IsRecording, "second stop is a no-op");
    }
    finally
    {
        Directory.Delete(folder, recursive: true);
    }
});

Run("InGame: runtime.json carries the in-game policy, benchmark badge and notice", () =>
{
    string root = Path.Combine(Path.GetTempPath(), "zelora-tests-" + Guid.NewGuid().ToString("N")[..8]);
    try
    {
        var ws = new Workspace(new AppDataPaths(root));
        ws.Load();
        ws.Profiles.Profiles[1].InGameOverlay = true;   // "competitive" lists cs2.exe (blocked) and others
        ws.Settings.HookBlacklist.Add("r5apex.exe");
        ws.Benchmark = new RuntimeBenchmark { Recording = true, StartedUtc = DateTime.UtcNow, Label = "REC" };
        ws.Notice = new RuntimeNotice { Text = "Profile: X", ExpiresUtc = DateTime.UtcNow.AddSeconds(5) };
        ws.PublishRuntimeState();
        using JsonDocument doc = JsonDocument.Parse(File.ReadAllText(ws.Paths.Runtime));
        JsonElement r = doc.RootElement;
        Check(r.GetProperty("inGame").GetProperty("mode").GetString() == "WhitelistOnly", "mode");
        string[] allowed = [.. r.GetProperty("inGame").GetProperty("allowedProcesses").EnumerateArray().Select(e => e.GetString()!)];
        Check(!allowed.Contains("cs2.exe", StringComparer.OrdinalIgnoreCase) && !allowed.Contains("r5apex.exe", StringComparer.OrdinalIgnoreCase),
              "blocked executables never published: " + string.Join(",", allowed));
        Check(r.GetProperty("benchmark").GetProperty("recording").GetBoolean(), "benchmark badge");
        Check(r.GetProperty("notice").GetProperty("text").GetString() == "Profile: X", "notice");
        ws.Notice = new RuntimeNotice { Text = "old", ExpiresUtc = DateTime.UtcNow.AddSeconds(-1) };
        ws.PublishRuntimeState();
        Check(!File.ReadAllText(ws.Paths.Runtime).Contains("\"old\""), "expired notice dropped");
    }
    finally
    {
        Directory.Delete(root, recursive: true);
    }
});

// Runs the hook test "game", hooks it (injector / Vulkan layer), and checks status + captured pixels.
void HookEndToEnd(string api, bool viaInjector)
{
    string bin = AppContext.BaseDirectory;
    string app = Path.Combine(bin, "ZeloraPulse.HookTestApp.exe");
    string dll = Path.Combine(bin, "ZeloraPulse.RenderHook.dll");
    string injector = Path.Combine(bin, "ZeloraPulse.Injector.exe");
    if (!File.Exists(app) || !File.Exists(dll) || !File.Exists(injector))
    {
        Console.WriteLine("    skipped: hook binaries not built next to the tests");
        return;
    }
    string root = Path.Combine(Path.GetTempPath(), "zelora-hook-" + Guid.NewGuid().ToString("N")[..8]);
    var ws = new Workspace(new AppDataPaths(root));
    ws.Load();
    ws.Settings.InGameOverlayMode = InGameOverlayMode.WhitelistOnly;
    GameProfile profile = ws.Profiles.Profiles[0];
    profile.ProcessNames.Add("ZeloraPulse.HookTestApp.exe");
    profile.InGameOverlay = true;
    ws.Profiles.Activate(profile);
    ws.PublishRuntimeState();
    string capture = Path.Combine(root, "capture-" + api + ".png");
    var info = new ProcessStartInfo(app) { UseShellExecute = false, ArgumentList = { "--api", api, "--seconds", "8" } };
    info.Environment["ZELORA_DATA_DIR"] = root;
    info.Environment["ZELORA_HOOK_CAPTURE"] = capture;
    if (!viaInjector)
    {
        info.Environment["VK_ADD_LAYER_PATH"] = bin;
        info.Environment["VK_INSTANCE_LAYERS"] = "VK_LAYER_ZELORA_overlay";
    }
    using Process game = Process.Start(info)!;
    try
    {
        Thread.Sleep(700);
        if (viaInjector)
        {
            using Process inj = Process.Start(new ProcessStartInfo(injector)
            {
                UseShellExecute = false,
                RedirectStandardOutput = true,
                ArgumentList = { "--pid", game.Id.ToString(CultureInfo.InvariantCulture), "--dll", dll },
            })!;
            string output = inj.StandardOutput.ReadToEnd();
            inj.WaitForExit();
            Check(inj.ExitCode == 0, $"{api}: injector result {output.Trim()}");
        }
        HookStatus status = default;
        var sw = Stopwatch.StartNew();
        while (sw.ElapsedMilliseconds < 5000 && !(HookStatusReader.TryRead((uint)game.Id, out status) && status.IsDrawing && File.Exists(capture)))
        {
            Thread.Sleep(50);
        }
        Check(status.IsDrawing, $"{api}: hook reports Drawing (state {status.State}, message '{status.Message}')");
        HookApi expected = api switch { "dx12" => HookApi.D3D12, "vk" => HookApi.Vulkan, _ => HookApi.D3D11 };
        Check(status.Api == expected && status.Width == 640 && status.Height == 360, $"{api}: api {status.Api} {status.Width}x{status.Height}");
        Check(status.OverlayFrames > 30 && status.GameFps > 30, $"{api}: {status.OverlayFrames} overlay frames, game {status.GameFps:0} FPS");
        Console.WriteLine($"    {api}: overlay CPU {status.DrawCpuUsAvg:0} µs/frame, game {status.GameFps:0} FPS");
        Thread.Sleep(300);
        Check(File.Exists(capture), $"{api}: back-buffer capture written");
        if (File.Exists(capture))
        {
            var decoder = new PngBitmapDecoder(new Uri(capture), BitmapCreateOptions.PreservePixelFormat, BitmapCacheOption.OnLoad);
            var bitmap = new FormatConvertedBitmap(decoder.Frames[0], PixelFormats.Bgra32, null, 0);
            var pixels = new int[bitmap.PixelWidth * bitmap.PixelHeight];
            bitmap.CopyPixels(pixels, bitmap.PixelWidth * 4, 0);
            int Px(int x, int y) => pixels[y * bitmap.PixelWidth + x] & 0xFFFFFF;
            int clear = Px(620, 340);   // outside the canvas: the game's own clear colour
            int r = (clear >> 16) & 0xFF, g = (clear >> 8) & 0xFF, b = clear & 0xFF;
            Check(Math.Abs(r - 26) < 6 && Math.Abs(g - 82) < 6 && Math.Abs(b - 140) < 6, $"{api}: game pixels untouched outside the overlay (#{clear:X6})");
            int changed = 0;
            for (int y = 16; y < 336; y += 4)
            {
                for (int x = 16; x < 360; x += 4)
                {
                    if (Px(x, y) != clear) changed++;
                }
            }
            Check(changed > 5000, $"{api}: overlay drawn into the frame ({changed} sampled pixels differ)");
        }
        if (viaInjector)
        {
            using Process inj = Process.Start(new ProcessStartInfo(injector)
            {
                UseShellExecute = false,
                RedirectStandardOutput = true,
                ArgumentList = { "--pid", game.Id.ToString(CultureInfo.InvariantCulture), "--unload" },
            })!;
            inj.StandardOutput.ReadToEnd();
            inj.WaitForExit();
            Check(inj.ExitCode == 0, $"{api}: unload");
            game.Refresh();
            Check(!game.Modules.Cast<ProcessModule>().Any(m => m.ModuleName.StartsWith("ZeloraPulse.RenderHook", StringComparison.OrdinalIgnoreCase)),
                  $"{api}: DLL left the game");
        }
        Check(game.WaitForExit(12_000) && game.ExitCode == 0, $"{api}: game kept running and exited normally");
    }
    finally
    {
        if (!game.HasExited) game.Kill();
        for (int i = 0; i < 20; i++)
        {
            try
            {
                Directory.Delete(root, recursive: true);
                break;
            }
            catch (IOException)
            {
                Thread.Sleep(100);
            }
            catch (UnauthorizedAccessException)
            {
                Thread.Sleep(100);
            }
        }
    }
}

Run("InGame: DX11 hook end to end (injector -> draw -> unload)", () => HookEndToEnd("dx11", viaInjector: true));
Run("InGame: DX12 hook end to end (injector -> draw -> unload)", () => HookEndToEnd("dx12", viaInjector: true));
Run("InGame: Vulkan layer end to end", () => HookEndToEnd("vk", viaInjector: false));

Run("InGame: injector refuses games with anti-cheat (nothing is loaded)", () =>
{
    string bin = AppContext.BaseDirectory;
    string app = Path.Combine(bin, "ZeloraPulse.HookTestApp.exe");
    string injector = Path.Combine(bin, "ZeloraPulse.Injector.exe");
    if (!File.Exists(app) || !File.Exists(injector))
    {
        Console.WriteLine("    skipped: hook binaries not built next to the tests");
        return;
    }
    string dir = Path.Combine(Path.GetTempPath(), "zelora-ac-" + Guid.NewGuid().ToString("N")[..8]);
    Directory.CreateDirectory(Path.Combine(dir, "BattlEye"));
    string game = Path.Combine(dir, "ProtectedGame.exe");
    File.Copy(app, game);
    try
    {
        using Process p = Process.Start(new ProcessStartInfo(game) { UseShellExecute = false, ArgumentList = { "--api", "dx11", "--seconds", "3" } })!;
        Thread.Sleep(500);
        using Process inj = Process.Start(new ProcessStartInfo(injector)
        {
            UseShellExecute = false,
            RedirectStandardOutput = true,
            ArgumentList = { "--pid", p.Id.ToString(CultureInfo.InvariantCulture), "--dll", Path.Combine(bin, "ZeloraPulse.RenderHook.dll") },
        })!;
        string output = inj.StandardOutput.ReadToEnd();
        inj.WaitForExit();
        Check(inj.ExitCode == 23 && output.Contains("AntiCheatDetected"), "refused: " + output.Trim());
        p.Refresh();
        Check(!p.Modules.Cast<ProcessModule>().Any(m => m.ModuleName.StartsWith("ZeloraPulse", StringComparison.OrdinalIgnoreCase)), "no Zelora module in the game");
        Check(!HookStatusReader.TryRead((uint)p.Id, out _), "no hook status mapping");
        p.WaitForExit(6000);
    }
    finally
    {
        for (int i = 0; i < 20; i++)
        {
            try
            {
                Directory.Delete(dir, recursive: true);
                break;
            }
            catch (UnauthorizedAccessException)
            {
                Thread.Sleep(100);
            }
            catch (IOException)
            {
                Thread.Sleep(100);
            }
        }
    }
});

// ---------------------------------------------------------------- analyzer + companion (Phase 5)
Run("Analyzer: percentiles, histogram, downsampling, FPS timeline, comparison", () =>
{
    float[] ft = [.. Enumerable.Range(0, 1000).Select(i => i < 990 ? 10f : 40f)];
    double[] curve = BenchmarkAnalyzer.PercentileCurve(ft, 1.0);
    Check(curve.Length == 101 && curve[0] == 10 && curve[50] == 10 && curve[99] == 10 && curve[100] == 40, "percentile curve");
    int[] hist = BenchmarkAnalyzer.Histogram(ft, 1.0, 30);
    Check(hist[10] == 990 && hist[^1] == 10 && hist.Sum() == 1000, "histogram with overflow bin");
    Envelope[] env = BenchmarkAnalyzer.Downsample(ft, 10);
    Check(env.Length == 10 && env[0].Min == 10 && env[9].Max == 40 && Math.Abs(env[9].Mean - 13) < 1e-4, "min/max/mean envelopes");
    Check(BenchmarkAnalyzer.Downsample([float.NaN, float.NaN], 1)[0].Mean is float m && float.IsNaN(m), "all-NaN bucket stays NaN");
    float[] times = [.. Enumerable.Range(0, 300).Select(i => i * 10f)];   // 100 FPS for 3 s
    float[] fps = BenchmarkAnalyzer.FpsTimeline(times, 1000);
    Check(fps.Length == 3 && fps.All(f => Math.Abs(f - 100) < 0.01), "FPS timeline: " + string.Join(",", fps));
    Check(BenchmarkAnalyzer.StutterIndexes([false, true, false, true]).SequenceEqual([1, 3]), "stutter indexes");

    var a = new BenchmarkResult { AverageFps = 110, OnePercentLowFps = 80, PointOnePercentLowFps = 60, FrameTimeAvgMs = 9, FrameTimeP99Ms = 12, FrameTimeP999Ms = 16, Stutters = 6, DurationSeconds = 60, GpuLoadAvg = 97, CpuLoadAvg = -1 };
    var b = new BenchmarkResult { AverageFps = 100, OnePercentLowFps = 80.4, PointOnePercentLowFps = 70, FrameTimeAvgMs = 10, FrameTimeP99Ms = 12, FrameTimeP999Ms = 14, Stutters = 3, DurationSeconds = 60, GpuLoadAvg = 95, CpuLoadAvg = 30 };
    IReadOnlyList<ComparisonRow> rows = BenchmarkAnalyzer.Compare(a, b);
    ComparisonRow Row(string key) => rows.First(r => r.Key == key);
    Check(Math.Abs(Row("AvgFps").DeltaPercent - 10) < 1e-9 && Row("AvgFps").Verdict == 1, "higher FPS is better");
    Check(Row("Low1").Verdict == 0, "within 1 % is neutral");
    Check(Row("Low01").Verdict == -1 && Row("P999").Verdict == -1 && Row("FrameTimeAvg").Verdict == 1, "lower frame time is better");
    Check(Row("StuttersPerMin").Run == 6 && Row("StuttersPerMin").Verdict == -1, "stutters per minute");
    Check(rows.Any(r => r.Key == "GpuLoad") && rows.All(r => r.Key != "CpuLoad"), "sensor rows only when both runs have them");
});

Run("Analyzer: library load / delete and PresentMon 1.x + 2.x import", () =>
{
    string folder = Path.Combine(Path.GetTempPath(), "zelora-lib-" + Guid.NewGuid().ToString("N")[..8]);
    try
    {
        var recorder = new BenchmarkRecorder();
        recorder.Start(99, "Game.exe", "Default");
        long qpc = Stopwatch.GetTimestamp();
        var frames = new FrameRecord[500];
        for (int i = 0; i < frames.Length; i++)
        {
            qpc += Stopwatch.Frequency / 100;
            frames[i] = new FrameRecord { ProcessId = 99, PresentQpc = (ulong)qpc, FrameTimeMs = i == 250 ? 50f : 10f, Flags = i == 250 ? FrameFlags.Stutter : 0 };
        }
        recorder.OnFrames(frames);
        TelemetrySnapshot s = Snapshot(r => r.Value.Gpus[0].LoadPct = 90);
        recorder.OnSnapshot(in s);
        recorder.OnSnapshot(in s);
        recorder.Stop(folder);

        string pm1 = Path.Combine(folder, "pm1.csv");
        File.WriteAllText(pm1, "Application,ProcessID,SwapChainAddress,Runtime,SyncInterval,PresentFlags,TimeInSeconds,MsInPresentAPI,MsBetweenPresents\n" +
            string.Concat(Enumerable.Range(0, 200).Select(i => $"Game.exe,1234,0x1,DXGI,0,0,{(i * 0.008).ToString(CultureInfo.InvariantCulture)},0.15,8.000\n")) +
            "dwm.exe,99,0x2,DXGI,1,0,0.1,0.1,16.6\n");
        string pm2 = Path.Combine(folder, "pm2.csv");
        File.WriteAllText(pm2, "Application,ProcessID,SwapChainAddress,PresentRuntime,CPUStartTime,FrameTime,CPUBusy,\"Quoted, column\"\n" +
            string.Concat(Enumerable.Range(0, 120).Select(i => $"\"Other, Game.exe\",77,0x1,DXGI,{i * 5},5.0,1.0,\"x\"\n")));
        BenchmarkRunInfo imported1 = BenchmarkLibrary.ImportPresentMon(pm1, folder);
        BenchmarkRunInfo imported2 = BenchmarkLibrary.ImportPresentMon(pm2, folder);
        Check(imported1.Summary.Game == "Game.exe" && imported1.Summary.Frames == 200 && Math.Abs(imported1.Summary.AverageFps - 125) < 0.01, "PresentMon 1.x: busiest app, 125 FPS");
        Check(imported2.Summary.Game == "Other, Game.exe" && imported2.Summary.Frames == 120 && Math.Abs(imported2.Summary.AverageFps - 200) < 0.01, "PresentMon 2.x (FrameTime, quoted cells)");
        bool rejected = false;
        try
        {
            File.WriteAllText(Path.Combine(folder, "bad.csv"), "A,B\n1,2\n");
            BenchmarkLibrary.ImportPresentMon(Path.Combine(folder, "bad.csv"), folder);
        }
        catch (InvalidDataException)
        {
            rejected = true;
        }
        Check(rejected, "CSV without a frame-time column is rejected");

        IReadOnlyList<BenchmarkRunInfo> runs = BenchmarkLibrary.List(folder);
        Check(runs.Count == 3, $"library lists 3 runs ({runs.Count})");
        BenchmarkRunInfo ours = runs.First(r => r.Summary.Profile == "Default");
        BenchmarkRun run = BenchmarkLibrary.Load(ours);
        Check(run.FrameTimeMs.Length == 500 && run.Stutter.Count(x => x) == 1 && run.TimeMs[^1] > 4900, "frames CSV loaded with time and stutter flags");
        Check(run.Sensors.Any(x => x.Key == "GpuLoadPct" && x.Values.Length == 2 && x.Values[0] == 90), "sensor series loaded");
        BenchmarkRun pm = BenchmarkLibrary.Load(runs.First(r => r.Id == imported1.Id));
        Check(pm.FrameTimeMs.Length == 200 && Math.Abs(pm.TimeMs[^1] - 199 * 8) < 0.01 && pm.Sensors.Count == 0, "imported run loads (time from TimeInSeconds)");
        string table = BenchmarkLibrary.SummaryTableCsv(runs);
        Check(table.Split('\n', StringSplitOptions.RemoveEmptyEntries).Length == 4 && table.Contains("\"Other, Game.exe\""), "summary table CSV with quoting");
        BenchmarkLibrary.Delete(ours);
        Check(BenchmarkLibrary.List(folder).Count == 2 && !File.Exists(ours.JsonPath) && Directory.GetFiles(folder, "*Game_frames.csv").Length == 0, "delete removes summary + CSVs");
    }
    finally
    {
        Directory.Delete(folder, recursive: true);
    }
});

Run("Companion: HTTP API, token, origin, rate limit, static files, actions", () =>
{
    var host = new FakeCompanionHost();
    string token = CompanionServer.NewToken();
    Check(token.Length >= 32 && !token.Contains('+') && !token.Contains('/'), "URL-safe token");
    var server = new CompanionServer(host, new CompanionOptions(0, LanAccess: false, token, AllowControl: false));
    server.Start();
    try
    {
        string baseUrl = $"http://127.0.0.1:{server.Port}";
        using var http = new HttpClient();
        HttpResponseMessage Send(string method, string path, string? bearer = null, string? origin = null, string? body = null)
        {
            var req = new HttpRequestMessage(new HttpMethod(method), baseUrl + path);
            if (bearer is not null) req.Headers.Authorization = new System.Net.Http.Headers.AuthenticationHeaderValue("Bearer", bearer);
            if (origin is not null) req.Headers.Add("Origin", origin);
            if (body is not null) req.Content = new StringContent(body, System.Text.Encoding.UTF8, "application/json");
            return http.Send(req);
        }
        HttpResponseMessage index = Send("GET", "/");
        Check(index.StatusCode == System.Net.HttpStatusCode.OK && index.Content.ReadAsStringAsync().Result.Contains("app.js"), "index.html served without token");
        Check(index.Headers.Contains("X-Frame-Options") && index.Content.Headers.ContentType?.MediaType == "text/html", "security headers + content type");
        Check(Send("GET", "/app.js").StatusCode == System.Net.HttpStatusCode.OK, "app.js");
        Check(Send("GET", "/..%2F..%2Fwindows%2Fwin.ini").StatusCode == System.Net.HttpStatusCode.NotFound, "no path traversal");
        Check(Send("GET", "/api/meta").StatusCode == System.Net.HttpStatusCode.Unauthorized, "API needs the token");
        Check(Send("GET", "/api/meta", token[..^1] + "x").StatusCode == System.Net.HttpStatusCode.Unauthorized, "wrong token refused");
        HttpResponseMessage meta = Send("GET", "/api/meta", token);
        using (JsonDocument doc = JsonDocument.Parse(meta.Content.ReadAsStringAsync().Result))
        {
            Check(doc.RootElement.GetProperty("language").GetString() == "tr" && doc.RootElement.GetProperty("strings").GetProperty("Web_TabLive").GetString() == "Canlı",
                  "meta: language + strings");
            Check(!doc.RootElement.GetProperty("control").GetBoolean() && doc.RootElement.GetProperty("metrics").GetArrayLength() == 1, "meta: control flag + metrics");
        }
        Check(Send("GET", "/api/meta", token, origin: "http://evil.example").StatusCode == System.Net.HttpStatusCode.Forbidden, "cross-origin refused");
        Check(Send("GET", "/api/meta", token, origin: baseUrl).StatusCode == System.Net.HttpStatusCode.OK, "same origin accepted");
        Check(Send("GET", "/api/benchmarks/..%5Csecret", token).StatusCode == System.Net.HttpStatusCode.NotFound, "unsafe run id refused");
        Check(Send("POST", "/api/action", token, body: "{\"action\":\"ToggleOverlay\"}").StatusCode == System.Net.HttpStatusCode.Forbidden && host.Actions.Count == 0,
              "actions refused while control is off");

        // Rate limit: 10 failures from one address block it (also for the right token).
        for (int i = 0; i < 10; i++)
        {
            Send("GET", "/api/meta", "nope");
        }
        Check(Send("GET", "/api/meta", token).StatusCode == System.Net.HttpStatusCode.TooManyRequests, "address blocked after 10 failures");
    }
    finally
    {
        server.DisposeAsync().AsTask().Wait();
    }

    var control = new CompanionServer(host, new CompanionOptions(0, false, token, AllowControl: true));
    control.Start();
    try
    {
        using var http = new HttpClient();
        var req = new HttpRequestMessage(HttpMethod.Post, $"http://127.0.0.1:{control.Port}/api/action")
        {
            Content = new StringContent("{\"action\":\"toggleBenchmark\"}", System.Text.Encoding.UTF8, "application/json"),
        };
        req.Headers.Authorization = new System.Net.Http.Headers.AuthenticationHeaderValue("Bearer", token);
        Check(http.Send(req).StatusCode == System.Net.HttpStatusCode.OK && host.Actions.SequenceEqual([CompanionAction.ToggleBenchmark]), "action executed when allowed");
        var bad = new HttpRequestMessage(HttpMethod.Post, $"http://127.0.0.1:{control.Port}/api/action") { Content = new StringContent("{\"action\":\"FormatDisk\"}") };
        bad.Headers.Authorization = new System.Net.Http.Headers.AuthenticationHeaderValue("Bearer", token);
        Check(http.Send(bad).StatusCode == System.Net.HttpStatusCode.BadRequest, "unknown action rejected");
        var big = new HttpRequestMessage(HttpMethod.Post, $"http://127.0.0.1:{control.Port}/api/action") { Content = new StringContent(new string('x', 10_000)) };
        big.Headers.Authorization = new System.Net.Http.Headers.AuthenticationHeaderValue("Bearer", token);
        bool refused;
        try
        {
            refused = http.Send(big).StatusCode == System.Net.HttpStatusCode.BadRequest;
        }
        catch (HttpRequestException)
        {
            refused = true;  // server closed the connection before reading the oversized body
        }
        Check(refused, "oversized body refused");
    }
    finally
    {
        control.DisposeAsync().AsTask().Wait();
    }
});

Run("Companion: WebSocket handshake, live push, benchmark API", () =>
{
    string folder = Path.Combine(Path.GetTempPath(), "zelora-ws-" + Guid.NewGuid().ToString("N")[..8]);
    var host = new FakeCompanionHost { Folder = folder };
    string token = CompanionServer.NewToken();
    var server = new CompanionServer(host, new CompanionOptions(0, false, token, false));
    server.Start();
    try
    {
        var recorder = new BenchmarkRecorder();
        recorder.Start(5, "Bench.exe", "Default");
        long qpc = Stopwatch.GetTimestamp();
        recorder.OnFrames([.. Enumerable.Range(0, 2000).Select(i => new FrameRecord { ProcessId = 5, PresentQpc = (ulong)(qpc += Stopwatch.Frequency / 120), FrameTimeMs = 8.33f })]);
        BenchmarkResult result = recorder.Stop(folder)!;

        using (var unauthorized = new System.Net.WebSockets.ClientWebSocket())
        {
            bool refused = false;
            try
            {
                unauthorized.ConnectAsync(new Uri($"ws://127.0.0.1:{server.Port}/ws"), CancellationToken.None).Wait();
            }
            catch (AggregateException)
            {
                refused = true;
            }
            Check(refused, "WebSocket without token refused");
        }
        using var ws = new System.Net.WebSockets.ClientWebSocket();
        ws.ConnectAsync(new Uri($"ws://127.0.0.1:{server.Port}/ws?t={Uri.EscapeDataString(token)}"), CancellationToken.None).Wait();
        Check(ws.State == System.Net.WebSockets.WebSocketState.Open, "WebSocket handshake");
        var sw = Stopwatch.StartNew();
        while (server.ClientCount == 0 && sw.ElapsedMilliseconds < 2000) Thread.Sleep(10);
        Check(server.ClientCount == 1, "client registered");
        server.Broadcast("{\"type\":\"live\",\"n\":1}"u8.ToArray());
        string big = "{\"type\":\"live\",\"pad\":\"" + new string('x', 70_000) + "\"}";
        server.Broadcast(System.Text.Encoding.UTF8.GetBytes(big));
        var buffer = new byte[200_000];
        string Receive()
        {
            int total = 0;
            bool end;
            do
            {
                System.Net.WebSockets.ValueWebSocketReceiveResult r = ws.ReceiveAsync(buffer.AsMemory(total), CancellationToken.None).AsTask().Result;
                total += r.Count;
                end = r.EndOfMessage;
            }
            while (!end);
            return System.Text.Encoding.UTF8.GetString(buffer, 0, total);
        }
        string first = Receive();
        Check(first.Contains("\"type\":\"live\""), "live message received");
        string second = first.Length > 1000 ? first : Receive();
        Check(second.Length == big.Length || first.Length == big.Length, "64-bit length frame (70 KB) received intact");
        ws.CloseAsync(System.Net.WebSockets.WebSocketCloseStatus.NormalClosure, "bye", CancellationToken.None).Wait(2000);
        sw.Restart();
        while (server.ClientCount != 0 && sw.ElapsedMilliseconds < 2000) Thread.Sleep(10);
        Check(server.ClientCount == 0, "close handshake removes the client");

        using var http = new HttpClient();
        http.DefaultRequestHeaders.Authorization = new System.Net.Http.Headers.AuthenticationHeaderValue("Bearer", token);
        using JsonDocument list = JsonDocument.Parse(http.GetStringAsync($"http://127.0.0.1:{server.Port}/api/benchmarks").Result);
        string id = list.RootElement[0].GetProperty("id").GetString()!;
        Check(list.RootElement.GetArrayLength() == 1 && list.RootElement[0].GetProperty("summary").GetProperty("game").GetString() == "Bench.exe", "benchmark list");
        using JsonDocument detail = JsonDocument.Parse(http.GetStringAsync($"http://127.0.0.1:{server.Port}/api/benchmarks/{id}").Result);
        Check(detail.RootElement.GetProperty("frameTime").GetProperty("mean").GetArrayLength() == 500, "frame-time envelope downsampled to 500");
        Check(detail.RootElement.GetProperty("percentile").GetArrayLength() == 200 && detail.RootElement.GetProperty("fps").GetArrayLength() >= 16, "percentile + FPS series");
        Check(Math.Abs(result.AverageFps - 120) < 0.1, "recorded 120 FPS run");
    }
    finally
    {
        server.DisposeAsync().AsTask().Wait();
        Directory.Delete(folder, recursive: true);
    }
});

// ---------------------------------------------------------------- GitHub updater
Run("Updates: version parsing, release JSON, checksum list", () =>
{
    Check(UpdateFeed.TryParseVersion("v1.2.3", out Version v1) && v1 == new Version(1, 2, 3), "v1.2.3");
    Check(UpdateFeed.TryParseVersion("0.6.0+cc46e88", out Version v2) && v2 == new Version(0, 6, 0), "build metadata ignored");
    Check(UpdateFeed.TryParseVersion("1.4", out Version v3) && v3 == new Version(1, 4, 0), "missing patch = 0");
    Check(!UpdateFeed.TryParseVersion("v1.0.0-beta", out _) && !UpdateFeed.TryParseVersion("", out _), "pre-release / empty rejected");
    Check(new Version(0, 10, 0) > new Version(0, 9, 9), "numeric (not text) comparison");

    string Release(string tag, bool draft = false, bool pre = false, string exe = "ZeloraPulse-1.2.3-win-x64.exe") =>
        $$"""
        {"tag_name":"{{tag}}","draft":{{(draft ? "true" : "false")}},"prerelease":{{(pre ? "true" : "false")}},"html_url":"https://example.test/r","body":"notes",
         "assets":[{"name":"{{exe}}","size":42,"browser_download_url":"https://example.test/{{exe}}"},
                   {"name":"ZeloraPulse-1.2.3-win-x64.zip","size":7,"browser_download_url":"https://example.test/z.zip"},
                   {"name":"SHA256SUMS.txt","size":1,"browser_download_url":"https://example.test/SHA256SUMS.txt"}]}
        """;
    ReleaseInfo? info = UpdateFeed.Parse(Release("v1.2.3"));
    Check(info is { Version.Major: 1, Version.Minor: 2, Version.Build: 3, ExeSize: 42, ExeName: "ZeloraPulse-1.2.3-win-x64.exe", ChecksumsUrl: "https://example.test/SHA256SUMS.txt" },
          "exe asset, size and checksum list picked");
    Check(UpdateFeed.Parse(Release("v1.2.3", draft: true)) is null && UpdateFeed.Parse(Release("v1.2.3", pre: true)) is null, "drafts and pre-releases ignored");
    bool noAsset = false;
    try
    {
        UpdateFeed.Parse(Release("v1.2.4"));   // exe of another version only
    }
    catch (UpdateException ex) when (ex.Error == UpdateError.NoExecutableAsset)
    {
        noAsset = true;
    }
    Check(noAsset, "an exe whose version differs from the tag is not offered");

    string hash = new('a', 64);
    string sums = $"{new string('b', 64)}  other.zip\r\n{hash} *ZeloraPulse-1.2.3-win-x64.exe\n";
    Check(UpdateFeed.FindChecksum(sums, "zelorapulse-1.2.3-win-x64.EXE") == hash, "checksum found (case-insensitive, binary marker)");
    Check(UpdateFeed.FindChecksum(sums, "missing.exe") is null && UpdateFeed.FindChecksum("xyz  a.exe", "a.exe") is null, "missing / malformed lines");
});

Run("Updates: check, download, verify and swap against a local release server", () =>
{
    string folder = Path.Combine(Path.GetTempPath(), "zt-update-" + Guid.NewGuid().ToString("N"));
    Directory.CreateDirectory(folder);
    byte[] payload = new byte[300_000];
    Random.Shared.NextBytes(payload);
    string goodHash = Convert.ToHexStringLower(System.Security.Cryptography.SHA256.HashData(payload));
    string sums = $"{goodHash}  ZeloraPulse-9.9.9-win-x64.exe\n";
    bool releaseMissing = false;
    var listener = new System.Net.Sockets.TcpListener(System.Net.IPAddress.Loopback, 0);
    listener.Start();
    int port = ((System.Net.IPEndPoint)listener.LocalEndpoint).Port;
    string root = $"http://127.0.0.1:{port}";
    var cts = new CancellationTokenSource();
    Task serverTask = Task.Run(async () =>
    {
        while (!cts.IsCancellationRequested)
        {
            System.Net.Sockets.TcpClient client;
            try
            {
                client = await listener.AcceptTcpClientAsync(cts.Token);
            }
            catch (OperationCanceledException)
            {
                break;
            }
            using (client)
            {
                var stream = client.GetStream();
                var reader = new StreamReader(stream, System.Text.Encoding.ASCII, false, 1024, leaveOpen: true);
                string path = (await reader.ReadLineAsync() ?? string.Empty).Split(' ').ElementAtOrDefault(1) ?? "/";
                while (!string.IsNullOrEmpty(await reader.ReadLineAsync()))
                {
                }
                (int status, byte[] body) = path switch
                {
                    "/repos/ozgunsero/ZeloraPulse/releases/latest" when releaseMissing => (404, "{}"u8.ToArray()),
                    "/repos/ozgunsero/ZeloraPulse/releases/latest" => (200, System.Text.Encoding.UTF8.GetBytes(
                        $$"""
                        {"tag_name":"v9.9.9","draft":false,"prerelease":false,"html_url":"{{root}}/page","body":"",
                         "assets":[{"name":"ZeloraPulse-9.9.9-win-x64.exe","size":{{payload.Length}},"browser_download_url":"{{root}}/dl/app.exe"},
                                   {"name":"SHA256SUMS.txt","size":10,"browser_download_url":"{{root}}/dl/sums"}]}
                        """)),
                    "/dl/app.exe" => (200, payload),
                    "/dl/sums" => (200, System.Text.Encoding.ASCII.GetBytes(sums)),
                    _ => (404, Array.Empty<byte>()),
                };
                byte[] head = System.Text.Encoding.ASCII.GetBytes(
                    $"HTTP/1.1 {status} X\r\nContent-Length: {body.Length}\r\nConnection: close\r\n\r\n");
                await stream.WriteAsync(head);
                await stream.WriteAsync(body);
            }
        }
    });
    using var http = new HttpClient();
    http.DefaultRequestHeaders.UserAgent.ParseAdd("ZeloraPulse-Updater/test");
    try
    {
        ReleaseInfo? latest = UpdateFeed.GetLatestAsync(http, CancellationToken.None, root).Result;
        Check(latest is { Version.Major: 9 } && latest.ExeSize == payload.Length, "latest release read from the API");

        double lastProgress = 0;
        string downloads = Path.Combine(folder, "updates");
        string file = UpdateInstaller.DownloadAsync(http, latest!, downloads, new SyncProgress(p => lastProgress = p), CancellationToken.None).Result;
        Check(File.ReadAllBytes(file).AsSpan().SequenceEqual(payload) && lastProgress == 1.0, "download verified and complete");
        Check(!Directory.EnumerateFiles(downloads, "*.part").Any(), "no partial file left");

        sums = $"{new string('0', 64)}  ZeloraPulse-9.9.9-win-x64.exe\n";
        UpdateError? tampered = null;
        try
        {
            UpdateInstaller.DownloadAsync(http, latest!, downloads, null, CancellationToken.None).GetAwaiter().GetResult();
        }
        catch (UpdateException ex)
        {
            tampered = ex.Error;
        }
        Check(tampered == UpdateError.ChecksumMismatch, "tampered download rejected");

        UpdateError? noSums = null, insecure = null;
        try
        {
            UpdateInstaller.DownloadAsync(http, latest! with { ChecksumsUrl = null }, downloads, null, CancellationToken.None).GetAwaiter().GetResult();
        }
        catch (UpdateException ex)
        {
            noSums = ex.Error;
        }
        try
        {
            UpdateInstaller.DownloadAsync(http, latest! with { ExeUrl = "http://example.test/app.exe" }, downloads, null, CancellationToken.None).GetAwaiter().GetResult();
        }
        catch (UpdateException ex)
        {
            insecure = ex.Error;
        }
        Check(noSums == UpdateError.ChecksumsMissing && insecure == UpdateError.InsecureUrl, "missing checksum list and plain-http URL refused");

        releaseMissing = true;
        Check(UpdateFeed.GetLatestAsync(http, CancellationToken.None, root).Result is null, "no release yet = no update");

        // Swap while the "running" exe is open the way Windows holds an executing image (share read + delete).
        string current = Path.Combine(folder, "ZeloraPulse.exe");
        File.WriteAllText(current, "old version");
        using (var running = new FileStream(current, FileMode.Open, FileAccess.Read, FileShare.Read | FileShare.Delete))
        {
            UpdateInstaller.Install(current, file);
        }
        Check(File.ReadAllBytes(current).AsSpan().SequenceEqual(payload), "new version is at the original path");
        Check(File.ReadAllText(current + UpdateInstaller.BackupSuffix) == "old version", "old version kept as .old until the next start");
        UpdateInstaller.Cleanup(current, downloads);
        Check(!File.Exists(current + UpdateInstaller.BackupSuffix) && !Directory.EnumerateFiles(downloads).Any(), "backup and downloads cleaned up");
    }
    finally
    {
        cts.Cancel();
        listener.Stop();
        serverTask.Wait(2000);
        // An antivirus may still be scanning the downloaded "exe"; leftovers in %TEMP% are harmless.
        for (int attempt = 0; attempt < 10 && Directory.Exists(folder); attempt++)
        {
            try
            {
                Directory.Delete(folder, recursive: true);
            }
            catch (IOException)
            {
                Thread.Sleep(300);
            }
        }
    }
});

Console.WriteLine();
Console.WriteLine($"{checks} checks, {failures} failed");
return failures;

/// <summary>Mutable holder so lambdas can configure a large struct in place.</summary>
internal sealed class Ref
{
    public TelemetrySnapshot Value;
}

/// <summary>Companion host for the tests (no WPF, Turkish strings, one metric).</summary>
internal sealed class FakeCompanionHost : ZeloraPulse.Companion.ICompanionHost
{
    public string Folder { get; init; } = Path.Combine(Path.GetTempPath(), "zelora-none");
    public List<ZeloraPulse.Companion.CompanionAction> Actions { get; } = [];

    public (string Language, IReadOnlyDictionary<string, string> Strings) GetStrings() =>
        ("tr", new Dictionary<string, string> { ["Web_TabLive"] = "Canlı" });

    public void WriteMeta(System.Text.Json.Utf8JsonWriter writer)
    {
        writer.WriteStartArray();
        writer.WriteStartObject();
        writer.WriteString("id", "FpsInstant");
        writer.WriteEndObject();
        writer.WriteEndArray();
    }

    public IReadOnlyList<BenchmarkRunInfo> ListBenchmarks() => BenchmarkLibrary.List(Folder);

    public BenchmarkRun? LoadBenchmark(string id) =>
        ListBenchmarks().FirstOrDefault(r => r.Id == id) is { } info ? BenchmarkLibrary.Load(info) : null;

    public bool Execute(ZeloraPulse.Companion.CompanionAction action)
    {
        Actions.Add(action);
        return true;
    }
}

/// <summary>IProgress that reports synchronously (Progress&lt;T&gt; posts to the thread pool).</summary>
sealed class SyncProgress(Action<double> report) : IProgress<double>
{
    public void Report(double value) => report(value);
}
