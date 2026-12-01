#pragma once

#include "Zelora/Telemetry/HwInfoBridge.h"
#include "Zelora/Telemetry/NvmlGpuBackend.h"
#include "Zelora/Telemetry/PdhSession.h"
#include "Zelora/Telemetry/Sensors.h"

#include <ZeloraSharedMemory.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace zelora::telemetry {

struct SensorConfig {
    std::uint32_t intervalMs = 500;
    bool enableNvml = true;
    bool enableHwInfo = true;
    bool enablePing = true;
    std::wstring pingHost = L"1.1.1.1";
    std::uint32_t pingIntervalMs = 1000;
    std::uint32_t pingTimeoutMs = 1000;
};

// Hardware sample published by the sensor thread and consumed by the publisher.
struct SensorSample {
    ipc::CpuStats cpu;
    ipc::GpuStats gpus[ipc::kMaxGpus];
    std::uint32_t gpuCount;
    std::uint32_t primaryGpuIndex;
    ipc::MemoryStats memory;
    ipc::DiskStats disk;
    ipc::NetworkStats network;
    std::uint32_t sources;     // SourceFlags of every active back-end
    std::uint64_t sampleQpc;
};

// Owns every hardware back-end and samples them on one low-priority thread.
// All counters share one PDH query (one collect per tick).
class SensorHub {
public:
    explicit SensorHub(SensorConfig config);
    ~SensorHub();
    SensorHub(const SensorHub&) = delete;
    SensorHub& operator=(const SensorHub&) = delete;

    bool Initialize();          // synchronous setup + first sample
    bool Start();               // starts the sampling thread
    void Stop() noexcept;

    // Single synchronous sample (used by Initialize and by tests).
    void SampleNow();
    // Copies the latest sample. Short critical section (~6 KB memcpy).
    void CopyLatest(SensorSample& out) const;

private:
    void Run() noexcept;

    SensorConfig config_;
    PdhSession pdh_;
    HwInfoBridge hwinfo_;
    NvmlGpuBackend nvml_;
    CpuSensor cpu_;
    GpuSensor gpu_;
    MemorySensor memory_;
    DiskSensor disk_;
    NetworkSensor network_;
    PingMonitor ping_;
    std::uint32_t staticSources_ = 0;

    SensorSample working_{};
    mutable std::mutex mutex_;
    SensorSample latest_{};

    UniqueHandle stopEvent_;
    std::thread thread_;
};

}  // namespace zelora::telemetry
