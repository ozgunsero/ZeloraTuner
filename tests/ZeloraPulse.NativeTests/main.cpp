// =====================================================================================
//  ZeloraPulse.NativeTests - self-contained test runner for the native core (Phase 1 engine,
//  Phase 3 overlay core).
//  No admin rights required. Exit code = number of failed checks.
// =====================================================================================
#include "TestHarness.h"

#include <ConsoleOut.h>
#include <ZeloraIpcChannel.h>
#include <Zelora/Telemetry/FrameAnalyzer.h>
#include <Zelora/Telemetry/SensorHub.h>
#include <Zelora/Telemetry/SpscQueue.h>

#include <atomic>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <thread>
#include <vector>

using namespace zelora;
using namespace zelora::telemetry;
using namespace zelora::test;

namespace {

// ------------------------------------------------------------------ IPC protocol -----

void TestSeqlockNeverTears() {
    auto layout = std::make_unique<ipc::SharedLayout>();
    std::atomic<bool> done{false};
    constexpr std::uint64_t kPublishes = 200000;

    std::thread writer([&] {
        auto s = std::make_unique<ipc::TelemetrySnapshot>();
        for (std::uint64_t i = 1; i <= kPublishes; ++i) {
            s->publishCount = i;
            s->frame.totalFrames = i;
            s->cpu.logicalCount = static_cast<std::uint32_t>(i);
            s->network.rxBytesPerSec = static_cast<double>(i);
            ipc::SeqlockPublish(layout->snapshot, *s);
        }
        done.store(true);
    });

    auto out = std::make_unique<ipc::TelemetrySnapshot>();
    std::uint64_t reads = 0;
    std::uint64_t torn = 0;
    std::uint64_t last = 0;
    bool monotonic = true;
    while (!done.load()) {
        if (ipc::SeqlockTryRead(layout->snapshot, *out)) {
            ++reads;
            const std::uint64_t i = out->publishCount;
            if (out->frame.totalFrames != i || out->cpu.logicalCount != static_cast<std::uint32_t>(i) ||
                out->network.rxBytesPerSec != static_cast<double>(i)) {
                ++torn;
            }
            monotonic = monotonic && i >= last;
            last = i;
        }
    }
    writer.join();
    CHECK(ipc::SeqlockTryRead(layout->snapshot, *out));
    CHECK(out->publishCount == kPublishes);
    CHECK(reads > 0);
    CHECK(torn == 0);
    CHECK(monotonic);
    std::printf("    seqlock: %llu consistent reads, %llu torn\n", static_cast<unsigned long long>(reads), static_cast<unsigned long long>(torn));
}

void TestRingOverwriteSemantics() {
    auto layout = std::make_unique<ipc::SharedLayout>();
    constexpr std::uint64_t kPushes = 10000;
    for (std::uint64_t i = 0; i < kPushes; ++i) {
        ipc::RingPush(layout->ring, layout->slots, ipc::FrameRecord{0, i, 42, static_cast<float>(i), 0.0f, 0});
    }
    CHECK(ipc::RingWriteIndex(layout->ring) == kPushes);
    ipc::FrameRecord r{};
    CHECK(!ipc::RingTryRead(layout->slots, 0, r));                              // overwritten
    CHECK(!ipc::RingTryRead(layout->slots, kPushes - ipc::kFrameRingCapacity - 1, r));
    CHECK(ipc::RingTryRead(layout->slots, kPushes - ipc::kFrameRingCapacity, r)); // oldest retained
    CHECK(r.presentQpc == kPushes - ipc::kFrameRingCapacity);
    CHECK(ipc::RingTryRead(layout->slots, kPushes - 1, r));
    CHECK(r.presentQpc == kPushes - 1 && r.processId == 42);
    CHECK(!ipc::RingTryRead(layout->slots, kPushes, r));                        // not written yet
}

void TestRingConcurrentReader() {
    auto layout = std::make_unique<ipc::SharedLayout>();
    constexpr std::uint64_t kPushes = 1'000'000;
    std::atomic<bool> done{false};
    std::thread writer([&] {
        for (std::uint64_t i = 0; i < kPushes; ++i) {
            ipc::RingPush(layout->ring, layout->slots, ipc::FrameRecord{0, i, 7, static_cast<float>(i & 1023), 0.0f, 0});
        }
        done.store(true);
    });
    std::uint64_t cursor = 0;
    std::uint64_t read = 0;
    std::uint64_t corrupt = 0;
    std::uint64_t dropped = 0;
    while (!done.load() || cursor < ipc::RingWriteIndex(layout->ring)) {
        const std::uint64_t head = ipc::RingWriteIndex(layout->ring);
        if (head - cursor > ipc::kFrameRingCapacity) {
            dropped += head - ipc::kFrameRingCapacity - cursor;
            cursor = head - ipc::kFrameRingCapacity;
        }
        while (cursor < head) {
            ipc::FrameRecord r{};
            if (ipc::RingTryRead(layout->slots, cursor, r)) {
                ++read;
                if (r.presentQpc != cursor || r.frameTimeMs != static_cast<float>(cursor & 1023)) {
                    ++corrupt;
                }
            } else {
                ++dropped;
            }
            ++cursor;
        }
    }
    writer.join();
    CHECK(corrupt == 0);
    CHECK(read + dropped == kPushes);
    std::printf("    ring: %llu read, %llu dropped by lagging reader, %llu corrupt\n", static_cast<unsigned long long>(read),
                static_cast<unsigned long long>(dropped), static_cast<unsigned long long>(corrupt));
}

void TestNamedChannelEndToEnd() {
    ipc::TelemetryWriter writer;
    const ipc::ChannelResult created = writer.Create(100);
    if (created == ipc::ChannelResult::AlreadyRunning) {
        std::printf("    skipped: a telemetry engine is already running\n");
        return;
    }
    CHECK(created == ipc::ChannelResult::Ok);
    writer.SetState(ipc::WriterState::Running);
    writer.SetCapabilities(ipc::SourceFlags::Pdh | ipc::SourceFlags::Dxgi);

    ipc::TelemetryReader reader;
    CHECK(reader.Open() == ipc::ChannelResult::Ok);
    CHECK(reader.Header().magic == ipc::kMagic);
    CHECK(reader.Header().totalSize == sizeof(ipc::SharedLayout));
    CHECK(reader.Capabilities() == (ipc::SourceFlags::Pdh | ipc::SourceFlags::Dxgi));

    auto snapshot = std::make_unique<ipc::TelemetrySnapshot>();
    auto out = std::make_unique<ipc::TelemetrySnapshot>();
    CHECK(!reader.ReadSnapshot(*out, 2));  // nothing published yet
    snapshot->publishCount = 77;
    snapshot->frame.targetPid = 1234;
    CopyName(snapshot->frame.processName, L"game.exe");
    writer.Publish(*snapshot);
    writer.Heartbeat(QpcNow());
    CHECK(reader.ReadSnapshot(*out));
    CHECK(out->publishCount == 77 && out->frame.targetPid == 1234);
    CHECK(std::wstring_view(out->frame.processName) == L"game.exe");
    CHECK(reader.IsWriterAlive(1000));

    for (std::uint64_t i = 0; i < 10; ++i) {
        writer.PushFrame(ipc::FrameRecord{0, 1000 + i, 1234, 6.9f, 0.1f, 0});
    }
    std::array<ipc::FrameRecord, 64> frames{};
    std::uint64_t dropped = 0;
    const std::size_t n = reader.ReadFrames(frames, dropped);
    CHECK(n == 10 && dropped == 0);
    CHECK(frames[0].presentQpc == 1000 && frames[9].presentQpc == 1009);
    CHECK(reader.ReadFrames(frames, dropped) == 0);

    // Writer restart: reader resynchronizes on the new session id.
    writer.Close();
    CHECK(reader.State() == ipc::WriterState::Stopped);
    CHECK(writer.Create(100) == ipc::ChannelResult::Ok);
    writer.SetState(ipc::WriterState::Running);
    writer.PushFrame(ipc::FrameRecord{0, 5, 1234, 7.0f, 0.1f, 0});
    CHECK(reader.ReadFrames(frames, dropped) == 1 && frames[0].presentQpc == 5);
    writer.Close();
}

// ------------------------------------------------------------------ frame analysis ---

constexpr std::int64_t kFreq = 10'000'000;  // 100 ns ticks, like most Windows systems
std::uint64_t Ms(double ms) { return static_cast<std::uint64_t>(ms * kFreq / 1000.0); }

struct AnalyzerHarness {
    std::vector<ipc::FrameRecord> sunk;
    std::unique_ptr<FrameAnalyzer> analyzer;
    std::uint64_t lastTick = 0;

    explicit AnalyzerHarness(AnalyzerConfig config = {}) {
        analyzer = std::make_unique<FrameAnalyzer>(
            std::move(config), kFreq,
            [](std::uint32_t pid, wchar_t* buffer, std::size_t capacity) {
                const wchar_t* name = pid == 1000   ? L"game.exe"
                                      : pid == 2000 ? L"vulkan_game.exe"
                                      : pid == 3002 ? L"dwm.exe"
                                                    : L"app.exe";
                CopyName(buffer, capacity, name);
                return true;
            },
            [this](const ipc::FrameRecord& r) { sunk.push_back(r); });
        analyzer->AddExcludedProcessName(L"dwm.exe");
    }

    void Event(std::uint64_t qpc, std::uint32_t pid, PresentEventKind kind, std::uint32_t foreground) {
        while (lastTick + Ms(16) <= qpc) {
            lastTick += Ms(16);
            analyzer->Tick(lastTick, foreground);
        }
        analyzer->OnEvent(PresentEvent{qpc, pid, pid + 1, kind});
    }
};

void TestDxgiStatistics() {
    AnalyzerConfig cfg;
    cfg.windowSeconds = 30.0;
    AnalyzerHarness h(cfg);
    std::uint64_t t = Ms(1000);
    h.lastTick = t;
    for (int k = 0; k < 1000; ++k) {
        const double ft = (k % 100 == 50) ? 50.0 : 10.0;
        t += Ms(ft);
        h.Event(t, 1000, PresentEventKind::DxgiPresentStart, 1000);
        h.Event(t + Ms(0.2), 1000, PresentEventKind::DxgiPresentStop, 1000);
        // Kernel events of a DXGI process must not create extra frames.
        h.Event(t + Ms(0.5), 1000, PresentEventKind::KernelFlip, 1000);
    }
    h.analyzer->Tick(t + Ms(1), 1000);
    ipc::FrameStats s{};
    h.analyzer->FillStats(t + Ms(1), s);

    const double n = s.windowFrameCount;
    std::printf("    window=%u frames, avg=%.2f fps, 1%%=%.2f, 0.1%%=%.2f, p99=%.2f ms, api=%.3f ms, stutters=%u, instant=%.1f\n",
                s.windowFrameCount, s.averageFps, s.onePercentLowFps, s.pointOnePercentLowFps, s.frameTimeP99Ms, s.presentApiMs,
                s.stutterCountWindow, s.instantFps);
    CHECK(s.targetPid == 1000);
    CHECK(s.api == ipc::GraphicsApi::Dxgi);
    CHECK(std::wstring_view(s.processName) == L"game.exe");
    CHECK((s.flags & ipc::FrameFlags::ForegroundTarget) != 0);
    CHECK(n > 950 && n < 1000);                 // a few frames pass before auto-selection
    CHECK(h.sunk.size() == s.windowFrameCount);  // every target frame reached the ring sink
    const double expectedAvgFt = ((n - 10) * 10.0 + 10 * 50.0) / n;
    CHECK_NEAR(s.frameTimeAvgMs, expectedAvgFt, 0.01);
    CHECK_NEAR(s.averageFps, 1000.0 / expectedAvgFt, 0.1);
    CHECK_NEAR(s.onePercentLowFps, 20.0, 0.01);
    CHECK_NEAR(s.pointOnePercentLowFps, 20.0, 0.01);
    CHECK_NEAR(s.frameTimeMinMs, 10.0, 0.01);
    CHECK_NEAR(s.frameTimeMaxMs, 50.0, 0.01);
    CHECK_NEAR(s.presentApiMs, 0.2, 0.001);
    CHECK(s.stutterCountWindow == 10);
    CHECK(s.stutterCountTotal == 10);
    CHECK(s.instantFps > 60.0f && s.instantFps < 101.0f);
}

void TestKernelPathAndCoalescing() {
    AnalyzerHarness h;
    std::uint64_t t = Ms(1000);
    h.lastTick = t;
    for (int k = 0; k < 300; ++k) {  // 5 s at 60 Hz
        t += Ms(1000.0 / 60.0);
        h.Event(t, 2000, PresentEventKind::KernelFlip, 2000);
        h.Event(t + Ms(0.1), 2000, PresentEventKind::KernelFlipMpo, 2000);  // same present, coalesced
    }
    ipc::FrameStats s{};
    h.analyzer->Tick(t + Ms(1), 2000);
    h.analyzer->FillStats(t + Ms(1), s);
    std::printf("    vulkan: avg=%.2f fps over %u frames, api=%u\n", s.averageFps, s.windowFrameCount, static_cast<unsigned>(s.api));
    CHECK(s.targetPid == 2000);
    CHECK(s.api == ipc::GraphicsApi::KernelPresent);
    CHECK_NEAR(s.averageFps, 60.0, 0.05);
    CHECK(std::isnan(s.presentApiMs));
    CHECK(s.stutterCountWindow == 0);
}

void TestTargetSelection() {
    AnalyzerHarness h;
    std::uint64_t t = Ms(1000);
    h.lastTick = t;
    std::uint32_t foreground = 3000;
    auto run = [&](double seconds, bool aPresents) {
        const std::uint64_t end = t + Ms(seconds * 1000.0);
        std::uint64_t nextA = t, nextB = t, nextDwm = t;
        while (t < end) {
            t += Ms(1.0);
            if (aPresents && t >= nextA) { h.Event(t, 3000, PresentEventKind::DxgiPresentStart, foreground); nextA = t + Ms(1000.0 / 60); }
            if (t >= nextB) { h.Event(t, 3001, PresentEventKind::DxgiPresentStart, foreground); nextB = t + Ms(1000.0 / 144); }
            if (t >= nextDwm) { h.Event(t, 3002, PresentEventKind::KernelFlip, foreground); nextDwm = t + Ms(1.0); }
        }
    };
    run(2.0, true);
    CHECK(h.analyzer->TargetPid() == 3000);   // foreground wins over the faster background app
    foreground = 0;                            // desktop focused: keep the presenting target
    run(1.0, true);
    CHECK(h.analyzer->TargetPid() == 3000);
    run(3.0, false);                           // A stops presenting -> busiest process (never dwm.exe)
    CHECK(h.analyzer->TargetPid() == 3001);
}

void TestSpscQueue() {
    auto q = std::make_unique<SpscQueue<PresentEvent, 1024>>();
    constexpr std::uint64_t kItems = 2'000'000;
    std::thread producer([&] {
        for (std::uint64_t i = 0; i < kItems;) {
            if (q->TryPush(PresentEvent{i, 1, 1, PresentEventKind::KernelFlip})) {
                ++i;
            }
        }
    });
    std::uint64_t expected = 0;
    bool ordered = true;
    while (expected < kItems) {
        q->Drain([&](const PresentEvent& e) {
            ordered = ordered && e.qpc == expected;
            ++expected;
        });
    }
    producer.join();
    CHECK(ordered);
    CHECK(expected == kItems);
}

// ------------------------------------------------------------------ live sensors -----

void TestSensorHubSmoke() {
    SensorConfig cfg;
    cfg.enablePing = false;
    SensorHub hub(cfg);
    CHECK(hub.Initialize());
    Sleep(600);
    hub.SampleNow();
    auto sample = std::make_unique<SensorSample>();
    hub.CopyLatest(*sample);
    CHECK(sample->cpu.logicalCount > 0);
    CHECK(sample->cpu.physicalCount > 0);
    CHECK(std::isfinite(sample->cpu.totalLoadPct));
    CHECK(sample->memory.physTotalBytes > 0);
    CHECK((sample->sources & ipc::SourceFlags::Pdh) != 0);
    con::Print(L"    CPU  %ls | %u C / %u T | load %.1f%% | avg %.0f MHz (base %.0f) | pkg %.1f C\n", sample->cpu.name,
               sample->cpu.physicalCount, sample->cpu.logicalCount, sample->cpu.totalLoadPct, sample->cpu.avgEffectiveMhz,
               sample->cpu.baseMhz, sample->cpu.packageTempC);
    for (std::uint32_t g = 0; g < sample->gpuCount; ++g) {
        const ipc::GpuStats& gpu = sample->gpus[g];
        con::Print(L"    GPU%u %ls | load %.0f%% | core %.0f MHz | %.0f C | %.1f W | VRAM %.2f/%.2f GB | src 0x%02X\n", g, gpu.name,
                   gpu.loadPct, gpu.coreClockMhz, gpu.tempC, gpu.powerW, gpu.vramUsedBytes / 1073741824.0,
                   gpu.vramTotalBytes / 1073741824.0, gpu.sources);
    }
    con::Print(L"    RAM  %.2f / %.2f GB | faults %.0f/s | disk R %.0f W %.0f B/s | net rx %.0f B/s | sources 0x%02X\n",
               sample->memory.physUsedBytes / 1073741824.0, sample->memory.physTotalBytes / 1073741824.0, sample->memory.pageFaultsPerSec,
               sample->disk.readBytesPerSec, sample->disk.writeBytesPerSec, sample->network.rxBytesPerSec, sample->sources);
    hub.Stop();
}

}  // namespace

int wmain() {
    Run("IPC: seqlock snapshot never tears", TestSeqlockNeverTears);
    Run("IPC: ring overwrite semantics", TestRingOverwriteSemantics);
    Run("IPC: ring with concurrent reader", TestRingConcurrentReader);
    Run("IPC: named channel end-to-end", TestNamedChannelEndToEnd);
    Run("Core: SPSC queue ordering", TestSpscQueue);
    Run("Frames: DXGI statistics, lows, stutter, dedupe", TestDxgiStatistics);
    Run("Frames: DxgKrnl path (Vulkan/OpenGL) coalescing", TestKernelPathAndCoalescing);
    Run("Frames: automatic target selection", TestTargetSelection);
    Run("Sensors: live hardware smoke test", TestSensorHubSmoke);
    RunOverlayTests();
    std::printf("\n%d checks, %d failed\n", g_checks, g_failures);
    return g_failures;
}
