// =====================================================================================
//  ZeloraPulse.TelemetryConsole - live validation tool for the shared memory channel.
//  Runs as an independent, non-elevated reader process: it proves the IPC contract
//  (seqlock snapshot + lock-free frame ring) end to end.
//
//  Usage: ZeloraPulse.TelemetryConsole.exe [--lang tr|en|de] [--interval MS] [--once] [--wait-sec N]
//    --once      print one plain-text snapshot (no ANSI) and exit; exit code 0 = data read
//    --wait-sec  with --once: how long to wait for the engine (default 10)
// =====================================================================================
#include <ConsoleOut.h>
#include <Localization.h>
#include <ZeloraIpcChannel.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cwchar>
#include <memory>
#include <string>
#include <string_view>

using namespace zelora;
using loc::StrId;

namespace {

HANDLE g_stopEvent = nullptr;

BOOL WINAPI OnConsoleCtrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT) {
        SetEvent(g_stopEvent);
        return TRUE;
    }
    return FALSE;
}

// Palette (Zelora design language): orange F97316, blue 3B82F6, green 22C55E, white F8FAFC.
struct Palette {
    bool enabled;
    const wchar_t* orange() const { return enabled ? L"\x1b[38;2;249;115;22m" : L""; }
    const wchar_t* blue() const { return enabled ? L"\x1b[38;2;59;130;246m" : L""; }
    const wchar_t* green() const { return enabled ? L"\x1b[38;2;34;197;94m" : L""; }
    const wchar_t* white() const { return enabled ? L"\x1b[38;2;248;250;252m" : L""; }
    const wchar_t* dim() const { return enabled ? L"\x1b[38;2;100;116;139m" : L""; }
    const wchar_t* bold() const { return enabled ? L"\x1b[1m" : L""; }
    const wchar_t* reset() const { return enabled ? L"\x1b[0m" : L""; }
    const wchar_t* eol() const { return enabled ? L"\x1b[K\n" : L"\n"; }
};

std::wstring Num(float v, int decimals, std::wstring_view unit = {}) {
    if (!std::isfinite(v)) {
        return L"—";
    }
    std::wstring out = con::Format(L"%.*f", decimals, static_cast<double>(v));
    if (!unit.empty()) {
        out += L' ';
        out += unit;
    }
    return out;
}

std::wstring Bytes(double v, bool perSecond = false) {
    if (!std::isfinite(v)) {
        return L"—";
    }
    const wchar_t* units[] = {L"B", L"KB", L"MB", L"GB", L"TB"};
    int u = 0;
    while (v >= 1024.0 && u < 4) {
        v /= 1024.0;
        ++u;
    }
    return con::Format(L"%.1f %ls%ls", v, units[u], perSecond ? L"/s" : L"");
}

const wchar_t* ApiName(ipc::GraphicsApi api) {
    switch (api) {
        case ipc::GraphicsApi::Dxgi: return L"DXGI (D3D10/11/12)";
        case ipc::GraphicsApi::D3D9: return L"D3D9";
        case ipc::GraphicsApi::KernelPresent: return L"DxgKrnl (Vulkan/OpenGL)";
        default: return L"?";
    }
}

class Dashboard {
public:
    Dashboard(const loc::Strings& s, bool ansi) : s_(s), p_{ansi} {}

    void AddFrames(const ipc::FrameRecord* records, std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            history_[historyNext_] = records[i];
            historyNext_ = (historyNext_ + 1) % history_.size();
            historyCount_ = std::min(historyCount_ + 1, history_.size());
        }
    }

    std::wstring Render(const ipc::TelemetryReader& reader, const ipc::TelemetrySnapshot& t, std::uint64_t ringDropped) const {
        std::wstring o;
        o.reserve(8192);
        if (p_.enabled) {
            o += L"\x1b[H";
        }
        const std::uint32_t age = reader.HeartbeatAgeMs();
        const bool alive = reader.IsWriterAlive();
        o += con::Format(L"%ls%ls %ls%ls · %ls   %ls[%ls | PID %lu | %ls %.1f s | #%llu]%ls", p_.bold(), p_.orange(), s_.C(StrId::AppTitle),
                         p_.reset(), s_.C(StrId::ConsoleSubtitle), alive ? p_.green() : p_.orange(),
                         alive ? s_.C(StrId::EngineRunning) : s_.C(StrId::EngineStale),
                         static_cast<unsigned long>(reader.Header().writerProcessId), s_.C(StrId::Heartbeat),
                         age == UINT32_MAX ? 0.0 : age / 1000.0, static_cast<unsigned long long>(t.publishCount), p_.reset());
        o += p_.eol();
        o += p_.dim();
        o += L" ───────────────────────────────────────────────────────────────────────────────";
        o += p_.reset();
        o += p_.eol();

        RenderFrames(o, t.frame);
        RenderCpu(o, t.cpu);
        for (std::uint32_t g = 0; g < t.gpuCount && g < ipc::kMaxGpus; ++g) {
            RenderGpu(o, g, t.gpus[g]);
        }
        RenderSystem(o, t);

        const std::uint32_t caps = reader.Capabilities();
        auto flag = [&](std::uint32_t bit, const wchar_t* name) {
            o += con::Format(L"%ls%ls %ls%ls  ", (caps & bit) ? p_.green() : p_.dim(), name, (caps & bit) ? L"✓" : L"✗", p_.reset());
        };
        o += con::Format(L" %ls%ls%ls  ", p_.blue(), s_.C(StrId::SectionSources), p_.reset());
        flag(ipc::SourceFlags::EtwPresent, L"ETW");
        flag(ipc::SourceFlags::EtwEventIdFilter, L"ETW-Filter");
        flag(ipc::SourceFlags::Pdh, L"PDH");
        flag(ipc::SourceFlags::Dxgi, L"DXGI");
        flag(ipc::SourceFlags::Nvml, L"NVML");
        flag(ipc::SourceFlags::HwInfo, L"HWiNFO");
        flag(ipc::SourceFlags::Icmp, L"ICMP");
        o += p_.eol();
        o += con::Format(L" %ls: %lu   %ls: %llu", s_.C(StrId::EventsLost), static_cast<unsigned long>(t.frame.etwEventsLost),
                         s_.C(StrId::RingDropped), static_cast<unsigned long long>(ringDropped));
        o += p_.eol();
        if (p_.enabled) {
            o += con::Format(L" %ls%ls%ls", p_.dim(), s_.C(StrId::PressCtrlC), p_.reset());
            o += p_.eol();
            o += L"\x1b[J";
        }
        return o;
    }

private:
    void Section(std::wstring& o, StrId id) const {
        o += con::Format(L" %ls%ls%ls%ls", p_.bold(), p_.blue(), s_.C(id), p_.reset());
    }

    void RenderFrames(std::wstring& o, const ipc::FrameStats& f) const {
        Section(o, StrId::SectionFrames);
        if (f.targetPid == 0) {
            o += con::Format(L"   %ls%ls%ls", p_.dim(), s_.C(StrId::NoTarget), p_.reset());
            o += p_.eol();
            o += p_.eol();
            return;
        }
        o += con::Format(L"   %ls: %ls%ls%ls (PID %lu, %ls, %ls)", s_.C(StrId::Target), p_.white(), f.processName, p_.reset(),
                         static_cast<unsigned long>(f.targetPid), ApiName(f.api),
                         (f.flags & ipc::FrameFlags::ForegroundTarget) ? s_.C(StrId::Foreground) : s_.C(StrId::Background));
        o += p_.eol();
        o += con::Format(L"   %ls%ls%ls %ls   %ls %ls   %ls %ls%ls%ls   %ls %ls%ls%ls", p_.green(), p_.bold(), Num(f.instantFps, 1).c_str(),
                         p_.reset(), s_.C(StrId::Fps), s_.C(StrId::Average), Num(f.averageFps, 1).c_str(),
                         s_.C(StrId::OnePercentLow), p_.orange(), Num(f.onePercentLowFps, 1).c_str(), p_.reset(),
                         s_.C(StrId::PointOnePercentLow), p_.orange(), Num(f.pointOnePercentLowFps, 1).c_str(), p_.reset());
        o += p_.eol();
        o += con::Format(L"   %ls: %ls  %ls %ls  P99 %ls  P99.9 %ls  min/max %ls / %ls", s_.C(StrId::FrameTime),
                         Num(f.frameTimeMs, 2, L"ms").c_str(), s_.C(StrId::Average), Num(f.frameTimeAvgMs, 2).c_str(),
                         Num(f.frameTimeP99Ms, 2).c_str(), Num(f.frameTimeP999Ms, 2).c_str(), Num(f.frameTimeMinMs, 2).c_str(),
                         Num(f.frameTimeMaxMs, 2).c_str());
        o += p_.eol();
        o += con::Format(L"   %ls: %ls   %ls: %lu / %llu   %ls: %ls (%lu %ls)", s_.C(StrId::PresentApi), Num(f.presentApiMs, 3, L"ms").c_str(),
                         s_.C(StrId::Stutters), static_cast<unsigned long>(f.stutterCountWindow),
                         static_cast<unsigned long long>(f.stutterCountTotal), s_.C(StrId::Window), Num(f.windowSeconds, 1, L"s").c_str(),
                         static_cast<unsigned long>(f.windowFrameCount), s_.C(StrId::Frames));
        o += p_.eol();
        RenderSparkline(o, f.targetPid);
        o += p_.eol();
    }

    void RenderSparkline(std::wstring& o, std::uint32_t pid) const {
        static constexpr wchar_t kBlocks[] = L"▁▂▃▄▅▆▇█";
        float maxFt = 0.0f;
        for (std::size_t i = 0; i < historyCount_; ++i) {
            if (history_[i].processId == pid) {
                maxFt = std::max(maxFt, history_[i].frameTimeMs);
            }
        }
        o += L"   ";
        if (maxFt <= 0.0f) {
            o += p_.dim();
            o += L"(frame ring: —)";
            o += p_.reset();
            o += p_.eol();
            return;
        }
        const std::size_t start = (historyNext_ + history_.size() - historyCount_) % history_.size();
        for (std::size_t i = 0; i < historyCount_; ++i) {
            const ipc::FrameRecord& r = history_[(start + i) % history_.size()];
            if (r.processId != pid) {
                continue;
            }
            const int level = std::clamp(static_cast<int>(r.frameTimeMs / maxFt * 7.0f + 0.5f), 0, 7);
            const bool stutter = (r.flags & ipc::FrameFlags::Stutter) != 0;
            o += stutter ? p_.orange() : p_.green();
            o += kBlocks[level];
        }
        o += con::Format(L"%ls %ls max %.1f ms", p_.reset(), p_.dim(), static_cast<double>(maxFt));
        o += p_.reset();
        o += p_.eol();
    }

    void RenderCpu(std::wstring& o, const ipc::CpuStats& c) const {
        Section(o, StrId::SectionCpu);
        o += con::Format(L"   %ls%ls%ls  (%lu C / %lu T)", p_.white(), c.name, p_.reset(), static_cast<unsigned long>(c.physicalCount),
                         static_cast<unsigned long>(c.logicalCount));
        o += p_.eol();
        o += con::Format(L"   %ls %ls  %ls %ls (#%lu)  %ls %ls / %ls MHz  %ls %ls  %ls %ls", s_.C(StrId::Load), Num(c.totalLoadPct, 1, L"%").c_str(),
                         s_.C(StrId::MaxCore), Num(c.maxCoreLoadPct, 1, L"%").c_str(), static_cast<unsigned long>(c.maxCoreLoadIndex),
                         s_.C(StrId::Clock), Num(c.avgEffectiveMhz, 0).c_str(), Num(c.maxEffectiveMhz, 0).c_str(), s_.C(StrId::Temperature),
                         Num(c.packageTempC, 1, L"°C").c_str(), s_.C(StrId::Power), Num(c.packagePowerW, 1, L"W").c_str());
        o += p_.eol();
        const std::uint32_t shown = std::min<std::uint32_t>(c.logicalCount, 32);
        for (std::uint32_t i = 0; i < shown; ++i) {
            if (i % 8 == 0) {
                o += L"   ";
            }
            const ipc::CpuCoreSample& core = c.cores[i];
            const bool hot = std::isfinite(core.loadPct) && core.loadPct >= 90.0f;
            o += con::Format(L"%ls#%02lu %5ls %4ls%ls  ", hot ? p_.orange() : p_.dim(), static_cast<unsigned long>(i),
                             Num(core.loadPct, 0, L"%").c_str(),
                             std::isfinite(core.effectiveMhz) ? con::Format(L"%.1fG", core.effectiveMhz / 1000.0).c_str() : L"—",
                             p_.reset());
            if (i % 8 == 7 || i + 1 == shown) {
                o += p_.eol();
            }
        }
    }

    void RenderGpu(std::wstring& o, std::uint32_t index, const ipc::GpuStats& g) const {
        o += con::Format(L" %ls%ls%ls%lu%ls   %ls%ls%ls", p_.bold(), p_.blue(), s_.C(StrId::SectionGpu), static_cast<unsigned long>(index),
                         p_.reset(), p_.white(), g.name, p_.reset());
        o += p_.eol();
        const bool hotspotWarn = std::isfinite(g.hotspotC) && g.hotspotC > 85.0f;
        o += con::Format(L"   %ls %ls  %ls %ls / %ls MHz  %ls %ls  %ls %ls%ls%ls  %ls %ls", s_.C(StrId::Load), Num(g.loadPct, 0, L"%").c_str(),
                         s_.C(StrId::Clock), Num(g.coreClockMhz, 0).c_str(), Num(g.memClockMhz, 0).c_str(), s_.C(StrId::Temperature),
                         Num(g.tempC, 0, L"°C").c_str(), s_.C(StrId::Hotspot), hotspotWarn ? p_.orange() : L"", Num(g.hotspotC, 0, L"°C").c_str(),
                         p_.reset(), s_.C(StrId::MemJunction), Num(g.memJunctionC, 0, L"°C").c_str());
        o += p_.eol();
        o += con::Format(L"   %ls %ls / %ls  %ls %ls / %ls  %ls %ls (%ls)", s_.C(StrId::Vram), Bytes(static_cast<double>(g.vramUsedBytes)).c_str(),
                         Bytes(static_cast<double>(g.vramTotalBytes)).c_str(), s_.C(StrId::Power), Num(g.powerW, 1, L"W").c_str(),
                         Num(g.powerLimitW, 0, L"W").c_str(), s_.C(StrId::Fan), Num(g.fanRpm, 0, L"RPM").c_str(), Num(g.fanPct, 0, L"%").c_str());
        o += p_.eol();
    }

    void RenderSystem(std::wstring& o, const ipc::TelemetrySnapshot& t) const {
        const ipc::MemoryStats& m = t.memory;
        Section(o, StrId::SectionMemory);
        o += con::Format(L"   %ls %ls / %ls (%ls)  %ls %ls / %ls  %ls %ls/s  %ls %ls/s", s_.C(StrId::Used),
                         Bytes(static_cast<double>(m.physUsedBytes)).c_str(), Bytes(static_cast<double>(m.physTotalBytes)).c_str(),
                         Num(m.loadPct, 1, L"%").c_str(), s_.C(StrId::Commit), Bytes(static_cast<double>(m.commitUsedBytes)).c_str(),
                         Bytes(static_cast<double>(m.commitLimitBytes)).c_str(), s_.C(StrId::PageFaults), Num(m.pageFaultsPerSec, 0).c_str(),
                         s_.C(StrId::HardFaults), Num(m.hardFaultsPerSec, 0).c_str());
        o += p_.eol();
        Section(o, StrId::SectionDisk);
        o += con::Format(L"   %ls %ls  %ls %ls  %ls %ls", s_.C(StrId::Read), Bytes(t.disk.readBytesPerSec, true).c_str(), s_.C(StrId::Write),
                         Bytes(t.disk.writeBytesPerSec, true).c_str(), s_.C(StrId::Active), Num(t.disk.activeTimePct, 1, L"%").c_str());
        o += p_.eol();
        const ipc::NetworkStats& n = t.network;
        Section(o, StrId::SectionNetwork);
        o += con::Format(L"   %ls %ls  %ls %ls  %ls %ls  ↓ %ls  ↑ %ls  (%ls)", s_.C(StrId::Ping), Num(n.pingMs, 0, L"ms").c_str(), s_.C(StrId::Jitter),
                         Num(n.jitterMs, 1, L"ms").c_str(), s_.C(StrId::Loss), Num(n.packetLossPct, 0, L"%").c_str(),
                         Bytes(n.rxBytesPerSec, true).c_str(), Bytes(n.txBytesPerSec, true).c_str(), n.pingTarget[0] ? n.pingTarget : L"—");
        o += p_.eol();
    }

    const loc::Strings& s_;
    Palette p_;
    std::array<ipc::FrameRecord, 100> history_{};
    std::size_t historyNext_ = 0;
    std::size_t historyCount_ = 0;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    loc::Language language = loc::DetectLanguage();
    DWORD intervalMs = 500;
    bool once = false;
    DWORD waitSec = 10;
    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        const wchar_t* next = i + 1 < argc ? argv[i + 1] : nullptr;
        if (arg == L"--lang" && next) { language = loc::ParseLanguage(next, language); ++i; }
        else if (arg == L"--interval" && next) { intervalMs = std::max<DWORD>(50, std::wcstoul(next, nullptr, 10)); ++i; }
        else if (arg == L"--once") { once = true; }
        else if (arg == L"--wait-sec" && next) { waitSec = std::wcstoul(next, nullptr, 10); ++i; }
    }

    const loc::Strings s(language);
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(&OnConsoleCtrl, TRUE);
    const bool ansi = !once && con::EnableVirtualTerminal();
    if (ansi) {
        con::Write(L"\x1b[?25l\x1b[2J");  // hide cursor, clear screen
    }

    ipc::TelemetryReader reader;
    auto snapshot = std::make_unique<ipc::TelemetrySnapshot>();
    std::array<ipc::FrameRecord, 1024> frames{};
    Dashboard dashboard(s, ansi);
    std::uint64_t ringDroppedTotal = 0;
    const ULONGLONG startTick = GetTickCount64();
    bool printedWaiting = false;
    int exitCode = 0;

    while (WaitForSingleObject(g_stopEvent, 0) == WAIT_TIMEOUT) {
        if (!reader.IsOpen()) {
            if (reader.Open() != ipc::ChannelResult::Ok || reader.State() != ipc::WriterState::Running) {
                reader.Close();
                if (!printedWaiting) {
                    con::Print(L"%ls\n", s.C(StrId::WaitingForEngine));
                    printedWaiting = true;
                }
                if (once && GetTickCount64() - startTick > waitSec * 1000ull) {
                    exitCode = 1;
                    break;
                }
                WaitForSingleObject(g_stopEvent, 500);
                continue;
            }
            if (ansi) {
                con::Write(L"\x1b[2J");
            }
        }

        std::uint64_t dropped = 0;
        std::size_t n;
        while ((n = reader.ReadFrames(frames, dropped)) > 0 || dropped > 0) {
            dashboard.AddFrames(frames.data(), n);
            ringDroppedTotal += dropped;
            if (n < frames.size()) {
                break;
            }
        }

        if (reader.ReadSnapshot(*snapshot)) {
            if (once) {
                // Give the engine one more sensor tick so rate counters are populated.
                if (snapshot->publishCount < 3) {
                    WaitForSingleObject(g_stopEvent, 300);
                    continue;
                }
                con::Write(dashboard.Render(reader, *snapshot, ringDroppedTotal));
                break;
            }
            con::Write(dashboard.Render(reader, *snapshot, ringDroppedTotal));
        }
        if (reader.State() == ipc::WriterState::Stopped) {
            reader.Close();
            printedWaiting = false;
        }
        WaitForSingleObject(g_stopEvent, intervalMs);
    }

    if (ansi) {
        con::Write(L"\x1b[0m\x1b[?25h\n");
    }
    CloseHandle(g_stopEvent);
    return exitCode;
}
