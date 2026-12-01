// =====================================================================================
//  Phase 3 overlay core tests: JSON reader, colour / number formatting, layout and runtime
//  contracts, telemetry model, bottleneck port and an offscreen Direct2D render.
// =====================================================================================
#include "TestHarness.h"

#include <Zelora/Overlay/DemoSource.h>
#include <Zelora/Overlay/GraphicsDevice.h>
#include <Zelora/Overlay/Json.h>
#include <Zelora/Overlay/MetricCatalog.h>
#include <Zelora/Overlay/OverlayModel.h>
#include <Zelora/Overlay/TelemetryModel.h>
#include <Zelora/Overlay/Text.h>
#include <Zelora/Overlay/WidgetRenderer.h>

#include <objbase.h>
#include <windows.h>

#include <array>
#include <chrono>
#include <cmath>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace zelora;
using namespace zelora::overlay;

namespace {

std::wstring Fmt(double value, std::wstring_view format, NumberCulture culture = {}) {
    ValueText text;
    AppendNumber(text, value, format, culture);
    return std::wstring(text.View());
}

void TestJson() {
    json::Value v;
    json::ParseError error;
    const char* doc = "\xEF\xBB\xBF{ // comment\n \"A\": 1.5e2, \"b\": [true, false, null, \"x\\u00e7\\ud83d\\ude00\\n\",],\n"
                      " /* block */ \"nested\": {\"k\": -0.25,}, }";
    CHECK(json::Parse(doc, v, &error));
    CHECK(v.IsObject());
    CHECK(v.Find("a") != nullptr && v.Find("a")->AsNumber(0) == 150.0);  // case-insensitive
    const json::Value* b = v.Find("B");
    CHECK(b != nullptr && b->IsArray() && b->Items().size() == 4);
    if (b != nullptr && b->Items().size() == 4) {
        CHECK(b->Items()[0].AsBool(false));
        CHECK(!b->Items()[1].AsBool(true));
        CHECK(b->Items()[2].IsNull());
        CHECK(b->Items()[3].AsString() == "x\xC3\xA7\xF0\x9F\x98\x80\n");
    }
    CHECK(v.Find("nested") != nullptr && v.Find("nested")->Find("k")->AsNumber(0) == -0.25);
    CHECK(v.Find("missing") == nullptr);

    CHECK(!json::Parse("{\"a\": \"unterminated}", v, &error));
    CHECK(!error.message.empty());
    CHECK(!json::Parse("{\"a\": tru}", v));
    CHECK(!json::Parse("{\"a\": 1} trailing", v));
    CHECK(!json::Parse("[1, 2", v));
    CHECK(!json::Parse("{\"a\": \"\\ud83d\"}", v));  // unpaired surrogate
    CHECK(!json::Parse("/* open", v));
    std::string deep(200, '[');
    deep += std::string(200, ']');
    CHECK(!json::Parse(deep, v));  // nesting limit
    CHECK(json::Parse("  42  ", v) && v.AsNumber(0) == 42);
}

void TestColors() {
    Color c;
    CHECK(TryParseColor("#F97316", c) && std::fabs(c.r - 0xF9 / 255.0f) < 1e-6f && c.a == 1.0f);
    CHECK(TryParseColor("#B30F172A", c) && std::fabs(c.a - 0xB3 / 255.0f) < 1e-6f && std::fabs(c.b - 0x2A / 255.0f) < 1e-6f);
    CHECK(TryParseColor("#fff", c) && c.r == 1.0f && c.g == 1.0f);
    CHECK(TryParseColor("#8000", c) && std::fabs(c.a - 0x88 / 255.0f) < 1e-6f && c.r == 0.0f);
    CHECK(!TryParseColor("F97316", c));
    CHECK(!TryParseColor("#F9731G", c));
    CHECK(!TryParseColor("#12345", c));
}

void TestNumberFormat() {
    const NumberCulture tr{L',', L'.'};
    CHECK(Fmt(2.5, L"0") == L"3");  // half away from zero like .NET
    CHECK(Fmt(-2.5, L"0") == L"-3");
    CHECK(Fmt(141.26, L"0.0") == L"141.3");
    CHECK(Fmt(7.2449, L"0.00", tr) == L"7,24");
    CHECK(Fmt(0.145, L"0.000") == L"0.145");
    CHECK(Fmt(12345.6, L"N0") == L"12,346");
    CHECK(Fmt(12345.6, L"N1", tr) == L"12.345,6");
    CHECK(Fmt(1234.56, L"#,##0.0") == L"1,234.6");
    CHECK(Fmt(1.5, L"0.##") == L"1.5");
    CHECK(Fmt(2.0, L"0.##") == L"2");
    CHECK(Fmt(0.5, L"#.##") == L".5");
    CHECK(Fmt(-0.001, L"F2") == L"0.00");  // no "-0.00"
    CHECK(Fmt(7, L"D3") == L"007");
    CHECK(Fmt(0.256, L"P1") == L"25.6%");
    CHECK(Fmt(60, L"0' FPS'") == L"60 FPS");
    CHECK(Fmt(0.42, L"0%") == L"42%");
    CHECK(Fmt(3.14159, L"F") == L"3.14");
    CHECK(Fmt(5, L"0.0;(0.0)") == L"5.0");
    CHECK(Fmt(std::nan(""), L"0") == L"\u2014");
    CHECK(Fmt(INFINITY, L"0.0") == L"\u2014");
    CHECK(Fmt(3e20, L"0") == L"300000000000000000000");

    ValueText t;
    AppendFormat2(t, L"GPU {0} \u00B7 CPU {1} {2}", L"97%", L"64%");
    CHECK(t.View() == L"GPU 97% \u00B7 CPU 64% {2}");
    FixedText<8> tiny;
    tiny.Append(L"0123456789");
    CHECK(tiny.Size() == 7);  // truncates, never overflows
}

void TestMetricCatalog() {
    std::set<std::string_view> names;
    for (const MetricDefinition& m : AllMetrics()) {
        names.insert(m.name);
        CHECK(!m.defaultFormat.empty());
        CHECK(!m.englishShort.empty());
    }
    CHECK(names.size() == kMetricCount);
    CHECK(kMetricCount == 42);
    MetricId id{};
    CHECK(TryParseMetric("gpuhotspot", id) && id == MetricId::GpuHotspot);
    CHECK(!TryParseMetric("GpuHotspots", id));

    auto s = std::make_unique<ipc::TelemetrySnapshot>();
    s->gpuCount = 2;
    s->primaryGpuIndex = 1;
    s->gpus[1].vramUsedBytes = 3ULL << 30;
    s->gpus[1].vramTotalBytes = 12ULL << 30;
    s->gpus[1].powerW = 150;
    s->gpus[1].powerLimitW = 300;
    s->frame.instantFps = 99;
    CHECK(std::isnan(ReadMetric(MetricId::FpsInstant, *s)));  // no target -> unavailable
    s->frame.targetPid = 42;
    CHECK(ReadMetric(MetricId::FpsInstant, *s) == 99.0f);
    CHECK_NEAR(ReadMetric(MetricId::GpuVramPct, *s), 25.0, 1e-4);
    CHECK_NEAR(ReadMetric(MetricId::GpuVramUsed, *s), 3.0, 1e-6);
    CHECK_NEAR(ReadMetric(MetricId::GpuPowerLimitPct, *s), 50.0, 1e-4);
    CHECK(std::isnan(ReadMetric(MetricId::MemUsed, *s)));  // 0 bytes = not reported
}

void TestLayoutParsing() {
    const char* doc = R"({
      "schemaVersion": 1, "id": "detailed", "name": "Detailed",
      "canvas": { "width": 360, "height": 336, "anchor": "BottomRight", "offsetX": 20, "opacity": 0.8, "scale": 9, "refreshHz": 120 },
      "theme": { "background": "#80101010", "accent": "#00FF00", "fontFamily": "Consolas", "showBackground": false, "text": "bogus" },
      "widgets": [
        { "metric": "GpuHotspot", "type": "text", "x": 10, "y": 5, "width": 100, "height": 30, "format": "0.0",
          "kind": "Text", "boundMetric": "GpuHotspot", "align": "Right", "color": "#EF4444" },
        { "type": "progressBar", "metric": "GpuLoad", "min": 10, "max": 90, "x": 500, "width": 50 },
        { "type": "sparkline", "metric": "CpuLoad", "max": 100, "historySeconds": 60, "fill": false },
        { "type": "frameTimeGraph", "historyFrames": 1, "maxMs": 0, "showStutters": false },
        { "type": "bottleneck", "showDetails": false, "visible": false },
        { "type": "hologram" },
        { "type": "text", "metric": "Teleport" },
        // trailing comma + comment accepted
      ],
    })";
    json::Value root;
    CHECK(json::Parse(doc, root));
    Layout layout;
    std::vector<std::wstring> warnings;
    CHECK(ParseLayout(root, layout, warnings));
    CHECK(warnings.size() == 2);  // unknown type + unknown metric
    CHECK(layout.id == L"detailed");
    CHECK(layout.canvas.anchor == Anchor::BottomRight);
    CHECK(layout.canvas.scale == 4.0);  // clamped
    CHECK(layout.canvas.refreshHz == 120);
    CHECK(layout.canvas.offsetY == 16);  // default kept
    CHECK(!layout.theme.showBackground);
    CHECK(layout.theme.fontFamily == L"Consolas");
    CHECK(std::fabs(layout.theme.background.a - 0x80 / 255.0f) < 1e-6f);
    CHECK(layout.theme.text.r > 0.97f);  // invalid colour keeps the default
    CHECK(layout.widgets.size() == 5);
    if (layout.widgets.size() == 5) {
        const Widget& t = layout.widgets[0];
        CHECK(t.kind == WidgetKind::Text && t.metric == MetricId::GpuHotspot && t.format == L"0.0" && t.align == TextAlign::Right);
        CHECK(t.color.has_value() && t.color->r == 0xEF / 255.0f);
        const Widget& p = layout.widgets[1];
        CHECK(p.kind == WidgetKind::ProgressBar && p.barMin == 10 && p.barMax == 90);
        CHECK(p.x + p.width <= layout.canvas.width);  // pulled back inside the canvas
        const Widget& s = layout.widgets[2];
        CHECK(s.kind == WidgetKind::Sparkline && !s.rangeMin.has_value() && s.rangeMax == 100.0 && !s.fill && s.historySeconds == 60);
        const Widget& f = layout.widgets[3];
        CHECK(f.kind == WidgetKind::FrameTimeGraph && f.historyFrames == 16 && f.maxMs == 0 && !f.showStutters);
        CHECK(!layout.widgets[4].visible && !layout.widgets[4].showDetails);
    }
    CHECK(layout.HasVisibleWidgets());
    CHECK(layout.NeedsFrameRate());

    const Layout fallback = CreateFallbackLayout();
    CHECK(fallback.HasVisibleWidgets() && fallback.NeedsFrameRate());

    std::wstring error;
    CHECK(!LoadLayoutFile(L"Z:\\definitely\\missing\\layout.json", layout, error, warnings));
    CHECK(!error.empty());
}

void TestRuntimeParsing() {
    const char* doc = R"({
      "schemaVersion": 1, "activeProfileId": "competitive", "activeLayoutId": "minimal",
      "activeLayoutPath": "C:\\Users\\x\\ZeloraPulse\\layouts\\minimal.json",
      "overlayVisible": false, "overlayEnabledForProfile": true,
      "overlayFocusMode": "Always", "overlayHideFromCapture": true, "hubProcessId": 4242,
      "language": "tr", "numberFormat": { "decimalSeparator": ",", "groupSeparator": "." },
      "alerts": [ { "metric": "GpuHotspot", "severity": "Warning" }, { "metric": "GpuHotspot", "severity": "Critical" },
                  { "metric": "NetPing", "severity": "Warning" }, { "metric": "Nope", "severity": "Critical" } ],
      "strings": { "MetricShort_FpsAverage": "ORT", "Overlay_BottleneckCaption": "DARBOĞAZ",
                   "Bottleneck_Gpu": "GPU sınırlı", "Bottleneck_Details": "GPU {0} · CPU çekirdek {1}", "Unknown_Key": "x" }
    })";
    json::Value root;
    CHECK(json::Parse(doc, root));
    RuntimeState state;
    std::vector<std::wstring> warnings;
    CHECK(ParseRuntime(root, state, warnings));
    CHECK(warnings.size() == 1);
    CHECK(!state.overlayVisible && state.overlayEnabledForProfile);
    CHECK(state.focusMode == FocusMode::Always && state.hideFromCapture);
    CHECK(state.hubProcessId == 4242);
    CHECK(state.activeLayoutPath == L"C:\\Users\\x\\ZeloraPulse\\layouts\\minimal.json");
    CHECK(state.language == L"tr");
    CHECK(state.culture.decimalSeparator == L',' && state.culture.groupSeparator == L'.');
    CHECK(state.severities[static_cast<std::size_t>(MetricId::GpuHotspot)] == Severity::Critical);  // highest wins
    CHECK(state.severities[static_cast<std::size_t>(MetricId::NetPing)] == Severity::Warning);
    CHECK(state.severities[static_cast<std::size_t>(MetricId::CpuLoad)] == Severity::Normal);
    CHECK(state.strings.MetricShort(MetricId::FpsAverage) == L"ORT");
    CHECK(state.strings.MetricShort(MetricId::FpsInstant) == L"FPS");  // default kept
    CHECK(state.strings.BottleneckCaption() == L"DARBOĞAZ");
    CHECK(state.strings.Bottleneck(BottleneckKind::Gpu) == L"GPU sınırlı");
    CHECK(state.strings.Bottleneck(BottleneckKind::Cpu) == L"CPU bound");

    RuntimeState defaults;
    CHECK(json::Parse("{}", root) && ParseRuntime(root, defaults, warnings));
    CHECK(defaults.overlayVisible && defaults.focusMode == FocusMode::GameOnly && defaults.culture.decimalSeparator == L'.');
}

void TestTelemetryModel() {
    auto model = std::make_unique<TelemetryModel>();
    CHECK(!model->HasData() && model->TargetPid() == 0);
    CHECK(std::isnan(model->Read(MetricId::CpuLoad)));

    auto s = std::make_unique<ipc::TelemetrySnapshot>();
    s->frame.targetPid = 100;
    s->frame.averageFps = 120;
    s->gpuCount = 1;
    for (int i = 0; i < 5; ++i) {
        s->publishCount = static_cast<std::uint64_t>(i + 1);
        s->cpu.totalLoadPct = static_cast<float>(i * 10);
        model->OnSnapshot(*s, 50);
    }
    CHECK(model->HasData() && model->TargetPid() == 100);
    CHECK_NEAR(model->SamplesPerSecond(), 20.0, 1e-9);
    std::array<float, 8> history{};
    CHECK(model->CopyHistory(MetricId::CpuLoad, history) == 5);
    CHECK(history[0] == 0.0f && history[4] == 40.0f);  // oldest first
    std::array<float, 3> recent{};
    CHECK(model->CopyHistory(MetricId::CpuLoad, recent) == 3 && recent[0] == 20.0f && recent[2] == 40.0f);

    std::array<ipc::FrameRecord, 4> frames{};
    frames[0] = {1, 0, 100, 6.9f, 0.1f, 0};
    frames[1] = {2, 0, 555, 99.0f, 0.1f, 0};  // other process: ignored
    frames[2] = {3, 0, 100, 25.0f, 0.1f, ipc::FrameFlags::Stutter};
    frames[3] = {4, 0, 100, 7.1f, 0.1f, 0};
    const std::uint64_t before = model->FrameVersion();
    model->OnFrames(frames);
    CHECK(model->FrameVersion() != before);
    std::array<float, 16> times{};
    std::array<std::uint8_t, 16> stutter{};
    CHECK(model->CopyFrames(times, stutter) == 3);
    CHECK(times[0] == 6.9f && times[1] == 25.0f && stutter[1] == 1 && stutter[2] == 0);

    s->frame.targetPid = 200;  // new game: frame history restarts
    s->publishCount = 6;
    model->OnSnapshot(*s, 50);
    CHECK(model->CopyFrames(times, stutter) == 0);

    const std::uint64_t snapshotVersion = model->SnapshotVersion();
    model->OnDisconnected();
    CHECK(!model->HasData() && model->SnapshotVersion() != snapshotVersion);
    CHECK(model->CopyHistory(MetricId::CpuLoad, history) == 0);
}

void TestBottleneck() {
    auto s = std::make_unique<ipc::TelemetrySnapshot>();
    BottleneckAnalyzer analyzer;
    CHECK(analyzer.Evaluate(*s).kind == BottleneckKind::NoData);
    s->frame.targetPid = 7;
    s->frame.averageFps = 140;
    s->gpuCount = 1;
    s->gpus[0].loadPct = 98;
    s->cpu.maxCoreLoadPct = 60;
    CHECK(analyzer.Evaluate(*s).kind == BottleneckKind::Gpu);
    analyzer.Reset();
    s->gpus[0].loadPct = 70;
    s->cpu.maxCoreLoadPct = 97;
    CHECK(analyzer.Evaluate(*s).kind == BottleneckKind::Cpu);
    analyzer.Reset();
    s->gpus[0].loadPct = 40;
    s->cpu.maxCoreLoadPct = 35;
    s->frame.frameTimeAvgMs = 6.94f;
    s->frame.frameTimeP99Ms = 7.3f;
    CHECK(analyzer.Evaluate(*s).kind == BottleneckKind::FrameLimited);
    s->frame.frameTimeP99Ms = 14.0f;  // unsteady
    CHECK(analyzer.Evaluate(*s).kind == BottleneckKind::Balanced);
}

std::size_t CountVisible(const std::vector<std::uint32_t>& pixels) {
    std::size_t n = 0;
    for (std::uint32_t p : pixels) {
        if ((p >> 24) != 0) ++n;
    }
    return n;
}

void TestOffscreenRender() {
    const HRESULT co = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    GraphicsDevice device;
    WidgetRenderer renderer;
    const HRESULT created = device.CreateDevice();
    CHECK(SUCCEEDED(created));
    if (FAILED(created) || FAILED(renderer.Bind(device.D2DFactory(), device.DWrite(), device.Context()))) {
        if (SUCCEEDED(co)) CoUninitialize();
        return;
    }
    auto model = std::make_unique<TelemetryModel>();
    auto snapshot = std::make_unique<ipc::TelemetrySnapshot>();
    std::array<ipc::FrameRecord, 512> frames{};
    DemoSource demo;
    for (double t = 0.1; t <= 5.0; t += 0.1) {
        demo.Snapshot(t, *snapshot);
        model->OnSnapshot(*snapshot, DemoSource::kPublishIntervalMs);
        model->OnFrames(std::span<const ipc::FrameRecord>(frames.data(), demo.Frames(t, frames)));
    }
    CHECK(model->HasData());
    std::array<float, 64> ft{};
    std::array<std::uint8_t, 64> flags{};
    CHECK(model->CopyFrames(ft, flags) == 64);

    Layout layout = CreateFallbackLayout();
    // Exercise every widget type.
    Widget bar;
    bar.kind = WidgetKind::ProgressBar;
    bar.metric = MetricId::GpuLoad;
    bar.y = 60;
    bar.width = 200;
    bar.height = 20;
    Widget spark;
    spark.kind = WidgetKind::Sparkline;
    spark.metric = MetricId::CpuLoad;
    spark.y = 30;
    spark.width = 200;
    spark.height = 40;
    Widget neck;
    neck.kind = WidgetKind::Bottleneck;
    neck.y = 70;
    neck.width = 230;
    layout.widgets.push_back(bar);
    layout.widgets.push_back(spark);
    layout.widgets.push_back(neck);
    RuntimeState runtime;
    runtime.severities[static_cast<std::size_t>(MetricId::FpsInstant)] = Severity::Critical;

    std::uint32_t w = 0;
    std::uint32_t h = 0;
    WidgetRenderer::SurfaceSize(layout, 144.0f, w, h);
    CHECK(w == 360 && h == 144);  // 240x96 DIP at 150 %
    std::vector<std::uint32_t> pixels;
    HRESULT hr = device.RenderToPixels(w, h, 144.0f, [&](ID2D1DeviceContext* dc) { renderer.Render(dc, layout, *model, runtime); }, pixels);
    CHECK(SUCCEEDED(hr));
    CHECK(pixels.size() == static_cast<std::size_t>(w) * h);
    // Background panel covers (almost) the whole rounded canvas.
    CHECK(CountVisible(pixels) > static_cast<std::size_t>(w) * h * 9 / 10);

    // Without the panel only glyphs / graphs are drawn.
    layout.theme.showBackground = false;
    hr = device.RenderToPixels(w, h, 144.0f, [&](ID2D1DeviceContext* dc) { renderer.Render(dc, layout, *model, runtime); }, pixels);
    CHECK(SUCCEEDED(hr));
    const std::size_t inked = CountVisible(pixels);
    CHECK(inked > 500 && inked < static_cast<std::size_t>(w) * h / 2);

    // Steady-state render cost (text layouts cached, geometry rebuilt every frame).
    layout.theme.showBackground = true;
    const auto start = std::chrono::steady_clock::now();
    constexpr int kFrames = 120;
    for (int i = 0; i < kFrames; ++i) {
        device.RenderToPixels(w, h, 144.0f, [&](ID2D1DeviceContext* dc) { renderer.Render(dc, layout, *model, runtime); }, pixels);
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count() / kFrames;
    std::printf("    offscreen render + readback: %.3f ms/frame (%ls device)\n", ms, device.IsWarp() ? L"WARP" : L"hardware");
    CHECK(ms < 25.0);

    renderer.ReleaseDeviceResources();
    device.ReleaseDevice();
    if (SUCCEEDED(co)) CoUninitialize();
}


void TestPhase4Runtime() {
    std::uint64_t ticks = 0;
    CHECK(TryParseUtc("1601-01-01T00:00:00Z", ticks) && ticks == 0);
    CHECK(TryParseUtc("2026-11-24T05:18:14.4186628Z", ticks));
    SYSTEMTIME st{};
    FILETIME ft{static_cast<DWORD>(ticks & 0xFFFFFFFF), static_cast<DWORD>(ticks >> 32)};
    CHECK(FileTimeToSystemTime(&ft, &st) && st.wYear == 2026 && st.wMonth == 11 && st.wDay == 24 && st.wHour == 5 && st.wMinute == 18 &&
          st.wSecond == 14 && st.wMilliseconds == 418);
    CHECK(!TryParseUtc("2026-13-01T00:00:00Z", ticks));
    CHECK(!TryParseUtc("not a date", ticks));
    CHECK(UtcNowTicks() > 133000000000000000ULL);  // after 2022

    ValueText elapsed;
    AppendElapsed(elapsed, 0, 75ULL * 10'000'000ULL);
    CHECK(elapsed.View() == L"1:15");
    elapsed.Clear();
    AppendElapsed(elapsed, 0, 3725ULL * 10'000'000ULL);
    CHECK(elapsed.View() == L"1:02:05");

    const char* doc = R"({ "inGame": { "mode": "WhitelistOnly", "allowedProcesses": ["Game.exe", "other.exe"] },
                         "benchmark": { "recording": true, "startedUtc": "2026-11-24T05:00:00Z", "label": "KAYIT" },
                         "notice": { "text": "Profil: X", "severity": "Warning", "expiresUtc": "2999-01-01T00:00:00Z" } })";
    json::Value root;
    CHECK(json::Parse(doc, root));
    RuntimeState state;
    std::vector<std::wstring> warnings;
    CHECK(ParseRuntime(root, state, warnings));
    CHECK(state.inGameMode == InGameMode::WhitelistOnly);
    CHECK(state.InGameAllowed(L"GAME.EXE") && state.InGameAllowed(L"other.exe") && !state.InGameAllowed(L"third.exe"));
    CHECK(state.benchmarkRecording && state.benchmarkStartTicks > 0 && state.recordingLabel == L"KAYIT");
    CHECK(state.noticeText == L"Profil: X" && state.noticeSeverity == Severity::Warning && state.NoticeActive(UtcNowTicks()));
    state.inGameProcesses = {L"*"};
    CHECK(state.InGameAllowed(L"anything.exe"));
    RuntimeState defaults;
    CHECK(defaults.inGameMode == InGameMode::Disabled && !defaults.InGameAllowed(L"game.exe") && !defaults.NoticeActive(UtcNowTicks()));
}

}  // namespace

void RunOverlayTests() {
    zelora::test::Run("Overlay: JSON reader (comments, escapes, limits)", TestJson);
    zelora::test::Run("Overlay: colour parsing", TestColors);
    zelora::test::Run("Overlay: .NET-compatible number formatting", TestNumberFormat);
    zelora::test::Run("Overlay: metric catalog mirror", TestMetricCatalog);
    zelora::test::Run("Overlay: layout contract parsing", TestLayoutParsing);
    zelora::test::Run("Overlay: runtime.json contract parsing", TestRuntimeParsing);
    zelora::test::Run("Overlay: telemetry model histories", TestTelemetryModel);
    zelora::test::Run("Overlay: bottleneck heuristic port", TestBottleneck);
    zelora::test::Run("Overlay: offscreen Direct2D render", TestOffscreenRender);
    zelora::test::Run("Overlay: Phase 4 runtime fields (in-game policy, benchmark, notice)", TestPhase4Runtime);
}
