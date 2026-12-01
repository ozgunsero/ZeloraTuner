#pragma once

#include "Zelora/Telemetry/HwInfoBridge.h"
#include "Zelora/Telemetry/NvmlGpuBackend.h"
#include "Zelora/Telemetry/PdhSession.h"
#include "Zelora/Telemetry/Win32Util.h"

#include <ZeloraSharedMemory.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace zelora::telemetry {

// ------------------------------------------------------------------ CPU --------------
// Load: "% Processor Utility" (same source as Task Manager, frequency-aware).
// Effective clock: nominal MHz x "% Processor Performance" / 100.
// Temperatures / package power: HWiNFO bridge (user mode cannot read MSRs safely).
class CpuSensor {
public:
    bool Initialize(PdhSession& pdh);
    void Update(PdhSession& pdh, const HwInfoBridge& hwinfo, ipc::CpuStats& out);

private:
    std::uint32_t LogicalIndex(std::wstring_view instance) const noexcept;

    PDH_HCOUNTER utility_ = nullptr;
    PDH_HCOUNTER performance_ = nullptr;
    std::wstring name_;
    std::uint32_t logicalCount_ = 0;
    std::uint32_t physicalCount_ = 0;
    std::vector<std::uint32_t> groupOffsets_;
    std::vector<float> nominalMhz_;
    std::vector<std::uint32_t> logicalToCore_;
    std::vector<float> coreTemps_;
};

// ------------------------------------------------------------------ GPU --------------
// Adapters from DXGI (high-performance order), VRAM usage from "GPU Adapter Memory"
// (system-wide, vendor-neutral), vendor metrics from NVML, PDH "GPU Engine" load as the
// vendor-neutral fallback, and HWiNFO for hotspot / memory junction / fan RPM / AMD.
class GpuSensor {
public:
    bool Initialize(PdhSession& pdh, NvmlGpuBackend* nvml);
    void Update(PdhSession& pdh, const HwInfoBridge& hwinfo, ipc::GpuStats (&out)[ipc::kMaxGpus], std::uint32_t& count);
    std::uint32_t AdapterCount() const noexcept { return static_cast<std::uint32_t>(adapters_.size()); }

private:
    struct Adapter {
        std::wstring name;
        std::string narrowName;
        std::uint32_t vendorId = 0;
        std::uint32_t deviceId = 0;
        std::uint32_t subSystemId = 0;
        std::uint64_t luid = 0;
        std::uint64_t dedicatedBytes = 0;
        int nvmlIndex = -1;
    };
    struct EngineLoad {
        std::uint64_t luid;
        std::uint32_t engineKey;
        double load;
    };

    std::vector<Adapter> adapters_;
    NvmlGpuBackend* nvml_ = nullptr;
    PDH_HCOUNTER dedicatedUsage_ = nullptr;
    PDH_HCOUNTER engineUtilization_ = nullptr;
    std::vector<EngineLoad> engineScratch_;
};

// ------------------------------------------------------------------ memory -----------
class MemorySensor {
public:
    bool Initialize(PdhSession& pdh);
    void Update(PdhSession& pdh, ipc::MemoryStats& out);

private:
    PDH_HCOUNTER pageFaults_ = nullptr;
    PDH_HCOUNTER hardFaults_ = nullptr;
};

// ------------------------------------------------------------------ disk -------------
class DiskSensor {
public:
    bool Initialize(PdhSession& pdh);
    void Update(PdhSession& pdh, ipc::DiskStats& out);

private:
    PDH_HCOUNTER read_ = nullptr;
    PDH_HCOUNTER write_ = nullptr;
    PDH_HCOUNTER idle_ = nullptr;
};

// ------------------------------------------------------------------ network ----------
// ICMP echo probe on its own thread (blocking API, 1 probe / interval).
// Jitter follows RFC 3550: J += (|D| - J) / 16.
class PingMonitor {
public:
    struct Result {
        float pingMs = kNaN;
        float jitterMs = kNaN;
        float lossPct = kNaN;
    };

    PingMonitor() = default;
    ~PingMonitor();
    PingMonitor(const PingMonitor&) = delete;
    PingMonitor& operator=(const PingMonitor&) = delete;

    bool Start(std::wstring host, std::uint32_t intervalMs, std::uint32_t timeoutMs);
    void Stop() noexcept;
    bool IsRunning() const noexcept { return thread_.joinable(); }
    Result Latest() const;
    const std::wstring& Host() const noexcept { return host_; }

private:
    void Run() noexcept;

    std::wstring host_;
    std::uint32_t intervalMs_ = 1000;
    std::uint32_t timeoutMs_ = 1000;
    UniqueHandle stopEvent_;
    std::thread thread_;
    mutable std::mutex mutex_;
    Result latest_;
};

class NetworkSensor {
public:
    bool Initialize(PdhSession& pdh);
    void Update(PdhSession& pdh, const PingMonitor* ping, ipc::NetworkStats& out);

private:
    PDH_HCOUNTER received_ = nullptr;
    PDH_HCOUNTER sent_ = nullptr;
};

}  // namespace zelora::telemetry
