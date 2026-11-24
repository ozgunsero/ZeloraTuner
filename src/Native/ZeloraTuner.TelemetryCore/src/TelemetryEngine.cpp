#include "Zelora/Telemetry/TelemetryEngine.h"

#include <cstring>
#include <utility>

namespace zelora::telemetry {

bool ResolveProcessName(std::uint32_t pid, wchar_t* buffer, std::size_t capacity) {
    UniqueHandle process(OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid));
    if (!process) {
        return false;
    }
    wchar_t path[MAX_PATH * 2]{};
    DWORD size = static_cast<DWORD>(std::size(path));
    if (!QueryFullProcessImageNameW(process.Get(), 0, path, &size)) {
        return false;
    }
    std::wstring_view full(path, size);
    const std::size_t slash = full.find_last_of(L"\\/");
    CopyName(buffer, capacity, slash == std::wstring_view::npos ? full : full.substr(slash + 1));
    return true;
}

TelemetryEngine::TelemetryEngine(EngineConfig config)
    : config_(std::move(config)),
      snapshot_(std::make_unique<ipc::TelemetrySnapshot>()),
      sensorSample_(std::make_unique<SensorSample>()) {}

TelemetryEngine::~TelemetryEngine() { Stop(); }

EngineStartReport TelemetryEngine::Start() {
    EngineStartReport report;
    if (running_.load()) {
        report.ipc = ipc::ChannelResult::Ok;
        report.etwStatus = tracer_ && tracer_->IsRunning() ? ERROR_SUCCESS : ERROR_NOT_READY;
        report.sensorsOk = true;
        return report;
    }

    report.ipc = writer_.Create(config_.publishIntervalMs, &report.ipcWin32Error);
    if (report.ipc != ipc::ChannelResult::Ok) {
        return report;
    }

    analyzer_ = std::make_unique<FrameAnalyzer>(
        config_.analyzer, QpcFrequency(), &ResolveProcessName,
        [this](const ipc::FrameRecord& record) {
            writer_.PushFrame(record);
            framesPublished_.fetch_add(1, std::memory_order_relaxed);
        });
    for (const std::wstring& name : config_.excludedProcesses) {
        analyzer_->AddExcludedProcessName(name);
    }
    for (const std::wstring& prefix : config_.excludedPrefixes) {
        analyzer_->AddExcludedProcessPrefix(prefix);
    }
    analyzer_->AddExcludedPid(GetCurrentProcessId());

    sensors_ = std::make_unique<SensorHub>(config_.sensors);
    report.sensorsOk = sensors_->Initialize() && sensors_->Start();

    queue_ = std::make_unique<EtwPresentTracer::Queue>();
    if (config_.enableEtw) {
        tracer_ = std::make_unique<EtwPresentTracer>(*queue_);
        report.etwStatus = tracer_->Start();
        if (report.etwStatus != ERROR_SUCCESS) {
            tracer_.reset();
        }
    }

    stopEvent_.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    running_.store(true);
    capabilities_.store(CurrentCapabilities());
    writer_.SetCapabilities(capabilities_.load());
    PublishSnapshot(QpcNow());
    writer_.SetState(ipc::WriterState::Running);
    analysisThread_ = std::thread([this] { AnalysisLoop(); });
    return report;
}

void TelemetryEngine::Stop() noexcept {
    if (!running_.exchange(false)) {
        return;
    }
    if (stopEvent_) {
        SetEvent(stopEvent_.Get());
    }
    if (analysisThread_.joinable()) {
        analysisThread_.join();
    }
    if (tracer_) {
        tracer_->Stop();
    }
    if (sensors_) {
        sensors_->Stop();
    }
    writer_.SetState(ipc::WriterState::Stopped);
    writer_.Close();
}

std::uint32_t TelemetryEngine::CurrentCapabilities() const noexcept {
    std::uint32_t caps = sensorSample_->sources;
    if (tracer_ && tracer_->IsRunning()) {
        caps |= ipc::SourceFlags::EtwPresent;
        if (tracer_->UsesEventIdFilter()) {
            caps |= ipc::SourceFlags::EtwEventIdFilter;
        }
    }
    return caps;
}

void TelemetryEngine::PublishSnapshot(std::uint64_t nowQpc) {
    ipc::TelemetrySnapshot& s = *snapshot_;
    sensors_->CopyLatest(*sensorSample_);
    analyzer_->FillStats(nowQpc, s.frame);

    if (tracer_) {
        tracer_->Flush();
    }
    if (tracer_ && nowQpc >= nextLostQueryQpc_) {
        lastEventsLost_ = tracer_->QueryEventsLost();
        nextLostQueryQpc_ = nowQpc + static_cast<std::uint64_t>(QpcFrequency());
    }
    s.frame.etwEventsLost = lastEventsLost_;

    s.publishCount = publishCount_.load(std::memory_order_relaxed) + 1;
    s.timestampQpc = nowQpc;
    s.unixTimeMs = UnixTimeMs();
    s.gpuCount = sensorSample_->gpuCount;
    s.primaryGpuIndex = sensorSample_->primaryGpuIndex;
    std::memcpy(&s.cpu, &sensorSample_->cpu, sizeof(s.cpu));
    std::memcpy(&s.gpus, &sensorSample_->gpus, sizeof(s.gpus));
    std::memcpy(&s.memory, &sensorSample_->memory, sizeof(s.memory));
    std::memcpy(&s.disk, &sensorSample_->disk, sizeof(s.disk));
    std::memcpy(&s.network, &sensorSample_->network, sizeof(s.network));
    writer_.Publish(s);

    const std::uint32_t caps = CurrentCapabilities();
    if (caps != capabilities_.load(std::memory_order_relaxed)) {
        capabilities_.store(caps, std::memory_order_relaxed);
        writer_.SetCapabilities(caps);
    }
    publishCount_.store(s.publishCount, std::memory_order_relaxed);
    statusTargetPid_.store(s.frame.targetPid, std::memory_order_relaxed);
    statusInstantFps_.store(s.frame.instantFps, std::memory_order_relaxed);
    statusEventsLost_.store(lastEventsLost_, std::memory_order_relaxed);
}

void TelemetryEngine::AnalysisLoop() noexcept {
    SetThreadDescription(GetCurrentThread(), L"Zelora.Analysis");
    const std::uint64_t publishInterval = static_cast<std::uint64_t>(QpcFrequency()) * config_.publishIntervalMs / 1000;
    std::uint64_t nextPublish = QpcNow() + publishInterval;

    while (WaitForSingleObject(stopEvent_.Get(), config_.analysisTickMs) == WAIT_TIMEOUT) {
        queue_->Drain([this](const PresentEvent& ev) { analyzer_->OnEvent(ev); });

        const std::uint64_t now = QpcNow();
        DWORD foregroundPid = 0;
        if (HWND foreground = GetForegroundWindow()) {
            GetWindowThreadProcessId(foreground, &foregroundPid);
        }
        analyzer_->Tick(now, foregroundPid);

        if (now >= nextPublish) {
            PublishSnapshot(now);
            nextPublish += publishInterval;
            if (nextPublish <= now) {
                nextPublish = now + publishInterval;  // we fell behind (system suspend etc.)
            }
        }
        writer_.Heartbeat(now);
    }
}

EngineStatus TelemetryEngine::Status() const noexcept {
    EngineStatus status;
    status.running = running_.load();
    status.etwRunning = tracer_ && tracer_->IsRunning();
    status.targetPid = statusTargetPid_.load(std::memory_order_relaxed);
    status.instantFps = statusInstantFps_.load(std::memory_order_relaxed);
    status.publishCount = publishCount_.load(std::memory_order_relaxed);
    status.framesPublished = framesPublished_.load(std::memory_order_relaxed);
    status.queueOverflows = tracer_ ? tracer_->QueueOverflows() : 0;
    status.etwEventsLost = statusEventsLost_.load(std::memory_order_relaxed);
    status.capabilities = capabilities_.load(std::memory_order_relaxed);
    return status;
}

}  // namespace zelora::telemetry
