#include "Zelora/Telemetry/SensorHub.h"

#include <cstring>
#include <utility>

namespace zelora::telemetry {

SensorHub::SensorHub(SensorConfig config) : config_(std::move(config)) {}

SensorHub::~SensorHub() { Stop(); }

bool SensorHub::Initialize() {
    if (!pdh_.Open()) {
        return false;
    }
    staticSources_ = ipc::SourceFlags::Pdh | ipc::SourceFlags::Win32;
    if (config_.enableNvml && nvml_.Initialize()) {
        staticSources_ |= ipc::SourceFlags::Nvml;
    }
    cpu_.Initialize(pdh_);
    if (gpu_.Initialize(pdh_, config_.enableNvml ? &nvml_ : nullptr)) {
        staticSources_ |= ipc::SourceFlags::Dxgi;
    }
    memory_.Initialize(pdh_);
    disk_.Initialize(pdh_);
    network_.Initialize(pdh_);
    if (config_.enablePing && !config_.pingHost.empty() && ping_.Start(config_.pingHost, config_.pingIntervalMs, config_.pingTimeoutMs)) {
        staticSources_ |= ipc::SourceFlags::Icmp;
    }
    // Rate counters need two collections; prime once so the first published sample is valid.
    pdh_.Collect();
    Sleep(100);
    SampleNow();
    return true;
}

void SensorHub::SampleNow() {
    const std::uint64_t now = QpcNow();
    pdh_.Collect();
    if (config_.enableHwInfo) {
        hwinfo_.Refresh(now);
    }
    cpu_.Update(pdh_, hwinfo_, working_.cpu);
    gpu_.Update(pdh_, hwinfo_, working_.gpus, working_.gpuCount);
    working_.primaryGpuIndex = 0;  // DXGI high-performance order: index 0 is the primary GPU
    memory_.Update(pdh_, working_.memory);
    disk_.Update(pdh_, working_.disk);
    network_.Update(pdh_, ping_.IsRunning() ? &ping_ : nullptr, working_.network);
    working_.sources = staticSources_ | (hwinfo_.IsActive() ? ipc::SourceFlags::HwInfo : 0u);
    working_.sampleQpc = now;

    std::lock_guard lock(mutex_);
    std::memcpy(&latest_, &working_, sizeof(SensorSample));
}

void SensorHub::CopyLatest(SensorSample& out) const {
    std::lock_guard lock(mutex_);
    std::memcpy(&out, &latest_, sizeof(SensorSample));
}

bool SensorHub::Start() {
    if (thread_.joinable()) {
        return true;
    }
    stopEvent_.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!stopEvent_) {
        return false;
    }
    thread_ = std::thread([this] { Run(); });
    return true;
}

void SensorHub::Run() noexcept {
    SetThreadDescription(GetCurrentThread(), L"Zelora.Sensors");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
    while (WaitForSingleObject(stopEvent_.Get(), config_.intervalMs) == WAIT_TIMEOUT) {
        SampleNow();
    }
}

void SensorHub::Stop() noexcept {
    if (stopEvent_) {
        SetEvent(stopEvent_.Get());
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    stopEvent_.Reset();
    ping_.Stop();
}

}  // namespace zelora::telemetry
