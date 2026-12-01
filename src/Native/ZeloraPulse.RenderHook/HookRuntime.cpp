#include "HookRuntime.h"

#include <AntiCheat.h>
#include <Zelora/Overlay/GraphicsDevice.h>
#include <Zelora/Overlay/Text.h>

#include <objbase.h>
#include <shlobj.h>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cwchar>

namespace zelora::hook {

using namespace zelora::overlay;

namespace {

constexpr float kNaN = std::numeric_limits<float>::quiet_NaN();
constexpr std::int64_t kPollMs = 100;

std::int64_t Qpc() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

bool Stamp(const std::wstring& path, FILETIME& out) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        out = {};
        return false;
    }
    out = data.ftLastWriteTime;
    return true;
}

bool Same(const FILETIME& a, const FILETIME& b) noexcept { return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime; }

// Snapshot used when the telemetry engine is not running: every sensor is "not available".
void MakeUnavailable(ipc::TelemetrySnapshot& s) noexcept {
    s = {};
    ipc::CpuStats& c = s.cpu;
    c.totalLoadPct = c.maxCoreLoadPct = c.avgEffectiveMhz = c.maxEffectiveMhz = c.baseMhz = kNaN;
    c.packageTempC = c.maxCoreTempC = c.packagePowerW = kNaN;
    for (ipc::GpuStats& g : s.gpus) {
        g.coreClockMhz = g.memClockMhz = g.loadPct = g.memControllerLoadPct = g.tempC = g.hotspotC = kNaN;
        g.memJunctionC = g.powerW = g.powerLimitW = g.fanRpm = g.fanPct = kNaN;
    }
    s.memory.loadPct = s.memory.pageFaultsPerSec = s.memory.hardFaultsPerSec = kNaN;
    s.disk.readBytesPerSec = s.disk.writeBytesPerSec = std::numeric_limits<double>::quiet_NaN();
    s.disk.activeTimePct = kNaN;
    s.network.rxBytesPerSec = s.network.txBytesPerSec = std::numeric_limits<double>::quiet_NaN();
    s.network.pingMs = s.network.jitterMs = s.network.packetLossPct = kNaN;
}

}  // namespace

// ------------------------------------------------------------------ local frame stats

float LocalFrameStats::OnPresent(std::int64_t now, std::int64_t frequency, bool& stutter) noexcept {
    stutter = false;
    if (lastQpc_ == 0) {
        lastQpc_ = now;
        return 0.0f;
    }
    const auto ft = static_cast<float>(static_cast<double>(now - lastQpc_) * 1000.0 / static_cast<double>(frequency));
    lastQpc_ = now;
    if (ft <= 0.0f || ft > 2000.0f) {
        baseline_ = 0;  // paused / loading screen: start a new baseline
        return 0.0f;
    }
    stutter = baseline_ > 0 && ft > 2.0f * baseline_ && ft > baseline_ + 4.0f;
    // Spikes are clipped into the baseline so a hitch does not hide the next one.
    baseline_ = baseline_ <= 0 ? ft : baseline_ + 0.05f * (std::min(ft, baseline_ * 1.5f) - baseline_);
    times_[head_] = ft;
    stamps_[head_] = now;
    stutters_[head_] = stutter ? 1 : 0;
    head_ = (head_ + 1) % kCapacity;
    count_ = std::min(count_ + 1, kCapacity);
    ++total_;
    stutterTotal_ += stutter ? 1 : 0;
    return ft;
}

void LocalFrameStats::OnPresentCallDuration(float ms) noexcept {
    presentApiMs_ = std::isfinite(presentApiMs_) ? presentApiMs_ + 0.05f * (ms - presentApiMs_) : ms;
}

float LocalFrameStats::Fps1s(std::int64_t now, std::int64_t frequency) const noexcept {
    std::size_t n = 0;
    std::size_t index = head_;
    for (std::size_t i = 0; i < count_; ++i) {
        index = (index + kCapacity - 1) % kCapacity;
        if (now - stamps_[index] > frequency) break;
        ++n;
    }
    return static_cast<float>(n);
}

void LocalFrameStats::Fill(ipc::FrameStats& f, std::int64_t now, std::int64_t frequency, std::uint32_t pid, const wchar_t* exeName) noexcept {
    f = {};
    f.targetPid = pid;
    f.api = ipc::GraphicsApi::Dxgi;
    wcsncpy_s(f.processName, exeName, _TRUNCATE);
    f.totalFrames = total_;
    f.stutterCountTotal = stutterTotal_;
    f.presentApiMs = presentApiMs_;
    f.flags = ipc::FrameFlags::ForegroundTarget;
    const std::int64_t window = frequency * 10;
    const std::int64_t instantWindow = frequency / 2;
    std::size_t n = 0;
    std::size_t instant = 0;
    std::uint32_t stutters = 0;
    double sum = 0;
    float minFt = std::numeric_limits<float>::max();
    float maxFt = 0;
    std::int64_t oldest = now;
    std::size_t index = head_;
    for (std::size_t i = 0; i < count_; ++i) {
        index = (index + kCapacity - 1) % kCapacity;
        const std::int64_t age = now - stamps_[index];
        if (age > window) break;
        if (age <= instantWindow) ++instant;
        const float ft = times_[index];
        scratch_[n++] = ft;
        sum += ft;
        minFt = std::min(minFt, ft);
        maxFt = std::max(maxFt, ft);
        stutters += stutters_[index];
        oldest = stamps_[index];
    }
    if (n == 0) {
        f.instantFps = f.averageFps = f.onePercentLowFps = f.pointOnePercentLowFps = kNaN;
        f.frameTimeMs = f.frameTimeAvgMs = f.frameTimeP99Ms = f.frameTimeP999Ms = f.frameTimeMinMs = f.frameTimeMaxMs = kNaN;
        return;
    }
    f.frameTimeMs = times_[(head_ + kCapacity - 1) % kCapacity];
    const double avg = sum / static_cast<double>(n);
    f.frameTimeAvgMs = static_cast<float>(avg);
    f.averageFps = static_cast<float>(1000.0 / avg);
    f.instantFps = static_cast<float>(instant) * 2.0f;
    f.frameTimeMinMs = minFt;
    f.frameTimeMaxMs = maxFt;
    f.windowFrameCount = static_cast<std::uint32_t>(n);
    f.windowSeconds = static_cast<float>(static_cast<double>(now - oldest) / static_cast<double>(frequency));
    f.stutterCountWindow = stutters;

    // Lows: mean of the slowest 1 % / 0.1 % frames (same definition as the engine).
    auto worstMean = [&](std::size_t k) {
        float* begin = scratch_.data();
        std::nth_element(begin, begin + (n - k), begin + n);
        double total = 0;
        for (std::size_t i = n - k; i < n; ++i) total += begin[i];
        return total / static_cast<double>(k);
    };
    auto percentile = [&](double p) {
        auto rank = static_cast<std::size_t>(std::ceil(p * static_cast<double>(n)));
        rank = std::clamp<std::size_t>(rank, 1, n) - 1;
        std::nth_element(scratch_.data(), scratch_.data() + rank, scratch_.data() + n);
        return scratch_[rank];
    };
    f.frameTimeP99Ms = percentile(0.99);
    f.frameTimeP999Ms = percentile(0.999);
    f.onePercentLowFps = static_cast<float>(1000.0 / worstMean(std::max<std::size_t>(1, n / 100)));
    f.pointOnePercentLowFps = static_cast<float>(1000.0 / worstMean(std::max<std::size_t>(1, n / 1000)));
}

// ------------------------------------------------------------------ runtime ---------

HookRuntime& HookRuntime::Get() noexcept {
    static HookRuntime instance;
    return instance;
}

std::wstring HookRuntime::ResolveDataDir() {
    wchar_t buffer[MAX_PATH * 2] = {};
    const DWORD n = GetEnvironmentVariableW(L"ZELORA_DATA_DIR", buffer, static_cast<DWORD>(std::size(buffer)));
    if (n > 0 && n < std::size(buffer)) {
        std::wstring dir(buffer);
        while (!dir.empty() && (dir.back() == L'\\' || dir.back() == L'/')) dir.pop_back();
        return dir;
    }
    PWSTR roaming = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, 0, nullptr, &roaming))) {
        dir = std::wstring(roaming) + L"\\ZeloraPulse";
    }
    CoTaskMemFree(roaming);
    return dir;
}

std::wstring HookRuntime::ExeName() {
    wchar_t path[MAX_PATH * 2] = {};
    GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    return anticheat::FileNameOf(path);
}

bool HookRuntime::ProcessAllowedByRuntime(const std::wstring& dataDir, std::wstring& reason) {
    RuntimeState runtime;
    std::wstring error;
    std::vector<std::wstring> warnings;
    if (!LoadRuntimeFile(dataDir + L"\\runtime.json", runtime, error, warnings)) {
        reason = L"runtime.json unavailable";
        return false;
    }
    if (runtime.inGameMode == InGameMode::Disabled) {
        reason = L"in-game overlay disabled";
        return false;
    }
    if (!runtime.InGameAllowed(ExeName())) {
        reason = L"process not allowed by the hub";
        return false;
    }
    return true;
}

bool HookRuntime::Start(HMODULE module, HostKind kind, std::wstring& reason) {
    std::scoped_lock lock(startLock_);
    if (started_.load()) {
        return true;
    }
    kind_ = kind;
    module_ = module;
    pid_ = GetCurrentProcessId();
    exeName_ = ExeName();
    dataDir_ = ResolveDataDir();
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    qpcFrequency_ = f.QuadPart > 0 ? f.QuadPart : 1;

    // Status mapping first, so the hub can show why a hook refused to run.
    wchar_t name[64];
    ipc::HookObjectName(ipc::kHookStatusPrefix, pid_, name, 64);
    statusMapping_ = CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE, 0, sizeof(ipc::HookStatus), name);
    if (statusMapping_ != nullptr) {
        status_ = static_cast<ipc::HookStatus*>(MapViewOfFile(statusMapping_, FILE_MAP_WRITE, 0, 0, sizeof(ipc::HookStatus)));
    }
    if (status_ != nullptr) {
        *status_ = {};
        status_->versionMajor = ipc::kHookVersionMajor;
        status_->versionMinor = ipc::kHookVersionMinor;
        status_->processId = pid_;
        status_->qpcFrequency = qpcFrequency_;
        std::atomic_ref<std::uint32_t>(status_->magic).store(ipc::kHookMagic, std::memory_order_release);
    }
    CreateDirectoryW((dataDir_ + L"\\logs").c_str(), nullptr);
    const std::wstring logPath = dataDir_ + L"\\logs\\hook-" + exeName_ + L".log";
    logFile_ = CreateFileW(logPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_DELETE, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (logFile_ == INVALID_HANDLE_VALUE) {
        logFile_ = nullptr;
    }
    Log(L"Zelora Pulse render hook (%ls) in %ls, pid %u, data '%ls'", kind == HostKind::VulkanLayer ? L"Vulkan layer" : L"DXGI hook",
        exeName_.c_str(), pid_, dataDir_.c_str());

    std::wstring detail;
    const anticheat::Verdict verdict = anticheat::CheckCurrentProcess(detail);
    if (verdict != anticheat::Verdict::Clear) {
        reason = L"anti-cheat protection detected (" + detail + L"): in-game overlay disabled, external overlay is used";
        SetState(ipc::HookState::Failed, 0, reason.c_str());
        Log(L"%ls", reason.c_str());
        return false;
    }

    model_ = std::make_unique<TelemetryModel>();
    snapshot_ = std::make_unique<ipc::TelemetrySnapshot>();
    wchar_t capture[MAX_PATH * 2] = {};
    if (GetEnvironmentVariableW(L"ZELORA_HOOK_CAPTURE", capture, static_cast<DWORD>(std::size(capture))) > 0) {
        capturePath_ = capture;
    }
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    captureEvent_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    if (kind == HostKind::Injected) {
        ipc::HookObjectName(ipc::kHookUnloadPrefix, pid_, name, 64);
        unloadEvent_ = CreateEventW(nullptr, TRUE, FALSE, name);
    }
    ReloadConfig(true);
    configThread_ = CreateThread(nullptr, 0, ConfigThreadMain, this, 0, nullptr);
    if (configThread_ == nullptr || stopEvent_ == nullptr) {
        reason = L"cannot start the configuration thread";
        SetState(ipc::HookState::Failed, static_cast<std::int32_t>(GetLastError()), reason.c_str());
        return false;
    }
    SetThreadDescription(configThread_, L"Zelora.HookConfig");
    SetState(ipc::HookState::Waiting, 0, L"waiting for the first frame");
    started_.store(true, std::memory_order_release);
    return true;
}

void HookRuntime::Shutdown() noexcept {
    stopping_.store(true, std::memory_order_release);
    if (stopEvent_ != nullptr) {
        SetEvent(stopEvent_);
    }
    if (configThread_ != nullptr) {
        WaitForSingleObject(configThread_, 3000);
        CloseHandle(configThread_);
        configThread_ = nullptr;
    }
    SetState(ipc::HookState::Unloading, 0, L"unloaded");
    Log(L"render hook unloaded");
    reader_.Close();
    for (HANDLE* h : {&stopEvent_, &captureEvent_, &unloadEvent_, &logFile_}) {
        if (*h != nullptr) {
            CloseHandle(*h);
            *h = nullptr;
        }
    }
    if (status_ != nullptr) {
        UnmapViewOfFile(status_);
        status_ = nullptr;
    }
    if (statusMapping_ != nullptr) {
        CloseHandle(statusMapping_);
        statusMapping_ = nullptr;
    }
    started_.store(false, std::memory_order_release);
}

// ------------------------------------------------------------------ status / log ----

void HookRuntime::SetApi(ipc::HookApi api, std::uint32_t width, std::uint32_t height, std::uint32_t format) noexcept {
    if (status_ != nullptr) {
        status_->api = static_cast<std::uint32_t>(api);
        status_->width = width;
        status_->height = height;
        status_->format = format;
    }
}

void HookRuntime::SetState(ipc::HookState state, std::int32_t error, const wchar_t* message) noexcept {
    if (status_ == nullptr) {
        return;
    }
    const auto previous = static_cast<ipc::HookState>(std::atomic_ref<std::uint32_t>(status_->state).load(std::memory_order_relaxed));
    if (error != 0) {
        status_->lastError = error;
    }
    if (message != nullptr) {
        wcsncpy_s(status_->message, message, _TRUNCATE);
    }
    std::atomic_ref<std::uint32_t>(status_->state).store(static_cast<std::uint32_t>(state), std::memory_order_release);
    if (previous != state && state != ipc::HookState::Drawing && state != ipc::HookState::Hidden) {
        Log(L"state -> %u%ls%ls", static_cast<unsigned>(state), message != nullptr ? L": " : L"", message != nullptr ? message : L"");
    }
}

void HookRuntime::Log(const wchar_t* format, ...) noexcept {
    if (logFile_ == nullptr) {
        return;
    }
    wchar_t message[768];
    va_list args;
    va_start(args, format);
    std::vswprintf(message, std::size(message), format, args);
    va_end(args);
    SYSTEMTIME t{};
    GetLocalTime(&t);
    wchar_t line[900];
    const int n = std::swprintf(line, std::size(line), L"%02u:%02u:%02u.%03u  %ls\r\n", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds, message);
    char utf8[2700];
    const int bytes = n > 0 ? WideCharToMultiByte(CP_UTF8, 0, line, n, utf8, sizeof(utf8), nullptr, nullptr) : 0;
    if (bytes > 0) {
        std::scoped_lock lock(logLock_);
        DWORD written = 0;
        WriteFile(logFile_, utf8, static_cast<DWORD>(bytes), &written, nullptr);
    }
}

void HookRuntime::Heartbeat(std::int64_t nowQpc) noexcept {
    if (status_ != nullptr) {
        std::atomic_ref<std::uint64_t>(status_->heartbeatQpc).store(static_cast<std::uint64_t>(nowQpc), std::memory_order_release);
    }
}

// ------------------------------------------------------------------ config thread ---

DWORD WINAPI HookRuntime::ConfigThreadMain(void* self) {
    static_cast<HookRuntime*>(self)->ConfigThread();
    return 0;
}

void HookRuntime::ConfigThread() {
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    HANDLE dataChange = FindFirstChangeNotificationW(dataDir_.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    const std::wstring layoutsDir = dataDir_ + L"\\layouts";
    HANDLE layoutChange = FindFirstChangeNotificationW(layoutsDir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    if (dataChange == INVALID_HANDLE_VALUE) dataChange = nullptr;
    if (layoutChange == INVALID_HANDLE_VALUE) layoutChange = nullptr;

    for (;;) {
        HANDLE handles[4];
        DWORD count = 0;
        handles[count++] = stopEvent_;
        handles[count++] = captureEvent_;
        const DWORD dataIndex = dataChange != nullptr ? count : MAXDWORD;
        if (dataChange != nullptr) handles[count++] = dataChange;
        const DWORD layoutIndex = layoutChange != nullptr ? count : MAXDWORD;
        if (layoutChange != nullptr) handles[count++] = layoutChange;
        const DWORD r = WaitForMultipleObjects(count, handles, FALSE, 2000);
        if (r == WAIT_OBJECT_0) {
            break;
        }
        if (r == WAIT_OBJECT_0 + 1) {
            std::unique_ptr<PendingCapture> capture;
            {
                std::scoped_lock lock(captureLock_);
                capture = std::move(pendingCapture_);
            }
            if (capture != nullptr) {
                const HRESULT hr = WritePng(capturePath_, capture->width, capture->height, capture->bgra);
                Log(L"capture %ls (%ux%u): 0x%08lX", capturePath_.c_str(), capture->width, capture->height, static_cast<unsigned long>(hr));
            }
        } else if (r != WAIT_TIMEOUT && r < WAIT_OBJECT_0 + count) {
            const DWORD index = r - WAIT_OBJECT_0;
            if (index == dataIndex || index == layoutIndex) {
                FindNextChangeNotification(handles[index]);
                Sleep(40);  // coalesce the hub's temp-file write + rename
                ReloadConfig(false);
            }
        } else if (r == WAIT_TIMEOUT) {
            ReloadConfig(false);  // cheap stamp check; covers folders created after start
        }
    }
    if (dataChange != nullptr) FindCloseChangeNotification(dataChange);
    if (layoutChange != nullptr) FindCloseChangeNotification(layoutChange);
    if (SUCCEEDED(com)) CoUninitialize();
}

bool HookRuntime::ReloadConfig(bool force) {
    const std::wstring runtimePath = dataDir_ + L"\\runtime.json";
    FILETIME runtimeStamp{};
    Stamp(runtimePath, runtimeStamp);
    std::shared_ptr<const HookConfig> current;
    {
        std::scoped_lock lock(configLock_);
        current = pendingConfig_;
    }
    auto next = std::make_shared<HookConfig>();
    bool changed = force || current == nullptr;
    if (current != nullptr) {
        *next = *current;
    }
    if (changed || !Same(runtimeStamp, runtimeStamp_)) {
        std::wstring error;
        std::vector<std::wstring> warnings;
        RuntimeState runtime;
        if (LoadRuntimeFile(runtimePath, runtime, error, warnings)) {
            next->runtime = std::move(runtime);
            runtimeStamp_ = runtimeStamp;
            changed = true;
        } else if (force) {
            Log(L"runtime state unavailable (%ls): defaults", error.c_str());
            runtimeStamp_ = runtimeStamp;
        }
    }
    std::wstring layoutPath = next->runtime.activeLayoutPath;
    if (layoutPath.empty() && !next->runtime.activeLayoutId.empty()) {
        layoutPath = dataDir_ + L"\\layouts\\" + next->runtime.activeLayoutId + L".json";
    }
    FILETIME layoutStamp{};
    const bool hasLayout = Stamp(layoutPath, layoutStamp);
    if (changed || layoutPath != layoutPath_ || !Same(layoutStamp, layoutStamp_)) {
        layoutPath_ = layoutPath;
        layoutStamp_ = layoutStamp;
        Layout layout;
        std::wstring error;
        std::vector<std::wstring> warnings;
        if (hasLayout && LoadLayoutFile(layoutPath, layout, error, warnings)) {
            next->layout = std::move(layout);
            Log(L"layout '%ls' (%zu widgets)", next->layout.id.c_str(), next->layout.widgets.size());
        } else if (next->layout.widgets.empty()) {
            next->layout = CreateFallbackLayout();
            Log(L"built-in layout (%ls)", hasLayout ? error.c_str() : L"no active layout file");
        }
        changed = true;
    }
    if (!changed) {
        return false;
    }
    next->version = configVersion_.load(std::memory_order_relaxed) + 1;
    {
        std::scoped_lock lock(configLock_);
        pendingConfig_ = std::move(next);
    }
    configVersion_.fetch_add(1, std::memory_order_release);
    return true;
}

// ------------------------------------------------------------------ render thread ---

void HookRuntime::OnPresent() noexcept {
    const std::int64_t now = Qpc();
    bool stutter = false;
    const float ft = stats_.OnPresent(now, qpcFrequency_, stutter);
    if (ft > 0.0f) {
        if (pendingFrameCount_ == pendingFrames_.size()) {
            pendingFrameCount_ = 0;  // render path not running (hidden): keep only recent frames
        }
        ipc::FrameRecord& r = pendingFrames_[pendingFrameCount_++];
        r = {};
        r.processId = pid_;
        r.frameTimeMs = ft;
        r.flags = stutter ? ipc::FrameFlags::Stutter : 0u;
    }
    if (status_ != nullptr) {
        ++status_->presents;
        if ((status_->presents & 31) == 0) {
            status_->gameFps = stats_.Fps1s(now, qpcFrequency_);
        }
    }
    Heartbeat(now);
}

void HookRuntime::PollTelemetry(std::int64_t now) {
    if (lastPollQpc_ != 0 && now - lastPollQpc_ < qpcFrequency_ * kPollMs / 1000) {
        return;
    }
    lastPollQpc_ = now;
    bool engine = false;
    if (!reader_.IsOpen() && now - lastOpenQpc_ >= qpcFrequency_ * 2) {
        lastOpenQpc_ = now;
        reader_.Open();
    }
    if (reader_.IsOpen() && reader_.IsWriterAlive(2500) && reader_.State() == ipc::WriterState::Running) {
        engine = reader_.ReadSnapshot(*snapshot_);
    }
    if (!engine) {
        MakeUnavailable(*snapshot_);
        ++snapshot_->publishCount;
    }
    // Frame statistics always come from this process' own presents: exact for the game the
    // overlay is drawn into, and available without the engine or admin rights.
    stats_.Fill(snapshot_->frame, now, qpcFrequency_, pid_, exeName_.c_str());
    if (kind_ == HostKind::VulkanLayer) {
        snapshot_->frame.api = ipc::GraphicsApi::KernelPresent;
    }
    model_->OnSnapshot(*snapshot_, static_cast<std::uint32_t>(kPollMs));
}

ImDrawData* HookRuntime::PrepareOverlay(std::uint32_t width, std::uint32_t height, HWND window, void (*backendNewFrame)()) {
    const std::uint64_t version = configVersion_.load(std::memory_order_acquire);
    if (config_ == nullptr || config_->version != version) {
        std::scoped_lock lock(configLock_);
        config_ = pendingConfig_;
    }
    if (config_ == nullptr || !overlay_.HasContext()) {
        return nullptr;
    }
    const RuntimeState& runtime = config_->runtime;
    const Layout& layout = config_->layout;
    if (!runtime.overlayVisible || !runtime.overlayEnabledForProfile || runtime.inGameMode == InGameMode::Disabled || !layout.HasVisibleWidgets()) {
        SetState(ipc::HookState::Hidden, 0, L"overlay hidden");
        return nullptr;
    }
    const std::int64_t now = Qpc();
    PollTelemetry(now);
    if (pendingFrameCount_ > 0) {
        model_->OnFrames(std::span<const ipc::FrameRecord>(pendingFrames_.data(), pendingFrameCount_));
        pendingFrameCount_ = 0;
    }

    float uiScale = 1.0f;
    if (window != nullptr) {
        const UINT dpi = GetDpiForWindow(window);
        RECT client{};
        GetClientRect(window, &client);
        const LONG clientWidth = client.right - client.left;
        uiScale = (dpi > 0 ? static_cast<float>(dpi) / 96.0f : 1.0f) *
                  (clientWidth > 0 ? static_cast<float>(width) / static_cast<float>(clientWidth) : 1.0f);
    }
    const std::uint64_t utc = UtcNowTicks();
    const std::uint64_t badge = (runtime.benchmarkRecording ? (utc / 5'000'000ULL) + 1 : 0) * 2 + (runtime.NoticeActive(utc) ? 1 : 0);
    const int hz = layout.canvas.refreshHz > 0 ? std::clamp(layout.canvas.refreshHz, 10, 240) : 144;
    const bool frameDue = layout.NeedsFrameRate() && model_->FrameVersion() != builtFrameVersion_ && now - lastBuildQpc_ >= qpcFrequency_ / hz;
    const bool rebuild = !hasDrawData_ || version != builtConfigVersion_ || model_->SnapshotVersion() != builtSnapshotVersion_ || frameDue ||
                         width != builtWidth_ || height != builtHeight_ || std::fabs(uiScale - builtScale_) > 0.001f || badge != builtBadgeStamp_;
    ImGui::SetCurrentContext(overlay_.Context());
    if (rebuild) {
        backendNewFrame();
        const float delta = lastBuildQpc_ == 0 ? 1.0f / 60.0f : static_cast<float>(static_cast<double>(now - lastBuildQpc_) / static_cast<double>(qpcFrequency_));
        overlay_.Build(layout, *model_, runtime, width, height, uiScale, delta);
        lastBuildQpc_ = now;
        builtConfigVersion_ = version;
        builtSnapshotVersion_ = model_->SnapshotVersion();
        builtFrameVersion_ = model_->FrameVersion();
        builtWidth_ = width;
        builtHeight_ = height;
        builtScale_ = uiScale;
        builtBadgeStamp_ = badge;
        hasDrawData_ = true;
    }
    return ImGui::GetDrawData();
}

void HookRuntime::InvalidateDrawData() noexcept { hasDrawData_ = false; }

void HookRuntime::OnOverlayDrawn(std::int64_t startQpc) noexcept {
    const double us = static_cast<double>(Qpc() - startQpc) * 1'000'000.0 / static_cast<double>(qpcFrequency_);
    drawUsAvg_ = drawUsAvg_ <= 0 ? us : drawUsAvg_ + 0.02 * (us - drawUsAvg_);
    drawnFrames_.fetch_add(1, std::memory_order_relaxed);
    if (status_ != nullptr) {
        ++status_->overlayFrames;
        status_->drawCpuUsAvg = static_cast<float>(drawUsAvg_);
    }
    SetState(ipc::HookState::Drawing);
}

bool HookRuntime::CaptureDue() const noexcept {
    return !capturePath_.empty() && !captureDone_.load(std::memory_order_acquire) && drawnFrames_.load(std::memory_order_relaxed) >= 90;
}

void HookRuntime::SubmitCapture(PendingCapture capture) {
    {
        std::scoped_lock lock(captureLock_);
        pendingCapture_ = std::make_unique<PendingCapture>(std::move(capture));
    }
    captureDone_.store(true, std::memory_order_release);
    SetEvent(captureEvent_);
}

}  // namespace zelora::hook
