#pragma once

#include "Zelora/Telemetry/EtwPresentTracer.h"
#include "Zelora/Telemetry/FrameAnalyzer.h"
#include "Zelora/Telemetry/SensorHub.h"

#include <ZeloraIpcChannel.h>

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace zelora::telemetry {

struct EngineConfig {
    std::uint32_t publishIntervalMs = 100;   // snapshot rate (10 Hz)
    std::uint32_t analysisTickMs = 16;       // ETW queue drain / frame ring latency
    bool enableEtw = true;
    AnalyzerConfig analyzer;
    SensorConfig sensors;
    std::vector<std::wstring> excludedProcesses = {L"dwm.exe", L"csrss.exe"};
    std::vector<std::wstring> excludedPrefixes = {L"ZeloraPulse."};
};

struct EngineStartReport {
    ipc::ChannelResult ipc = ipc::ChannelResult::Win32Error;
    std::uint32_t ipcWin32Error = 0;
    ULONG etwStatus = ERROR_NOT_READY;   // ERROR_SUCCESS when present tracing is live
    bool sensorsOk = false;
    bool Ok() const noexcept { return ipc == ipc::ChannelResult::Ok; }
};

struct EngineStatus {
    bool running = false;
    bool etwRunning = false;
    std::uint32_t targetPid = 0;
    float instantFps = 0.0f;
    std::uint64_t publishCount = 0;
    std::uint64_t framesPublished = 0;
    std::uint64_t queueOverflows = 0;
    std::uint32_t etwEventsLost = 0;
    std::uint32_t capabilities = 0;
};

// Composition root of the native telemetry service:
//   ETW consumer thread -> SPSC queue -> analysis thread (FrameAnalyzer + publisher)
//   sensor thread (PDH / DXGI / NVML / HWiNFO) -> latest sample (mutex, 10 Hz copy)
//   ping thread (ICMP)
// The analysis thread is the single writer of the shared memory channel.
class TelemetryEngine {
public:
    explicit TelemetryEngine(EngineConfig config);
    ~TelemetryEngine();
    TelemetryEngine(const TelemetryEngine&) = delete;
    TelemetryEngine& operator=(const TelemetryEngine&) = delete;

    EngineStartReport Start();
    void Stop() noexcept;
    EngineStatus Status() const noexcept;

private:
    void AnalysisLoop() noexcept;
    void PublishSnapshot(std::uint64_t nowQpc);
    std::uint32_t CurrentCapabilities() const noexcept;

    EngineConfig config_;
    ipc::TelemetryWriter writer_;
    std::unique_ptr<EtwPresentTracer::Queue> queue_;
    std::unique_ptr<EtwPresentTracer> tracer_;
    std::unique_ptr<FrameAnalyzer> analyzer_;
    std::unique_ptr<SensorHub> sensors_;

    std::unique_ptr<ipc::TelemetrySnapshot> snapshot_;
    std::unique_ptr<SensorSample> sensorSample_;
    std::uint32_t lastEventsLost_ = 0;
    std::uint64_t nextLostQueryQpc_ = 0;

    UniqueHandle stopEvent_;
    std::thread analysisThread_;

    std::atomic<bool> running_{false};
    std::atomic<std::uint32_t> statusTargetPid_{0};
    std::atomic<float> statusInstantFps_{0.0f};
    std::atomic<std::uint64_t> publishCount_{0};
    std::atomic<std::uint64_t> framesPublished_{0};
    std::atomic<std::uint32_t> statusEventsLost_{0};
    std::atomic<std::uint32_t> capabilities_{0};
};

// Resolves a PID to its executable file name ("game.exe").
bool ResolveProcessName(std::uint32_t pid, wchar_t* buffer, std::size_t capacity);

}  // namespace zelora::telemetry
