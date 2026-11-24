// Memory, disk and network sensors + ICMP latency monitor.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>
#include <icmpapi.h>
#include <psapi.h>

#include "Zelora/Telemetry/Sensors.h"

#include <algorithm>
#include <array>
#include <cmath>

namespace zelora::telemetry {

// ================================================================== memory ==========

bool MemorySensor::Initialize(PdhSession& pdh) {
    pageFaults_ = pdh.Add(L"\\Memory\\Page Faults/sec");
    hardFaults_ = pdh.Add(L"\\Memory\\Pages/sec");
    return true;
}

void MemorySensor::Update(PdhSession& pdh, ipc::MemoryStats& out) {
    out = ipc::MemoryStats{};
    out.loadPct = out.pageFaultsPerSec = out.hardFaultsPerSec = kNaN;

    MEMORYSTATUSEX status{};
    status.dwLength = sizeof(status);
    if (GlobalMemoryStatusEx(&status)) {
        out.physTotalBytes = status.ullTotalPhys;
        out.physUsedBytes = status.ullTotalPhys - status.ullAvailPhys;
        out.loadPct = status.ullTotalPhys > 0
                          ? static_cast<float>(100.0 * static_cast<double>(out.physUsedBytes) / static_cast<double>(status.ullTotalPhys))
                          : kNaN;
        out.sources |= ipc::SourceFlags::Win32;
    }
    PERFORMANCE_INFORMATION perf{};
    if (GetPerformanceInfo(&perf, sizeof(perf))) {
        out.commitUsedBytes = static_cast<std::uint64_t>(perf.CommitTotal) * perf.PageSize;
        out.commitLimitBytes = static_cast<std::uint64_t>(perf.CommitLimit) * perf.PageSize;
    }
    out.pageFaultsPerSec = ToFloatOrNaN(pdh.Value(pageFaults_));
    out.hardFaultsPerSec = ToFloatOrNaN(pdh.Value(hardFaults_));
    if (std::isfinite(out.pageFaultsPerSec)) {
        out.sources |= ipc::SourceFlags::Pdh;
    }
}

// ================================================================== disk ============

bool DiskSensor::Initialize(PdhSession& pdh) {
    read_ = pdh.Add(L"\\PhysicalDisk(_Total)\\Disk Read Bytes/sec");
    write_ = pdh.Add(L"\\PhysicalDisk(_Total)\\Disk Write Bytes/sec");
    idle_ = pdh.Add(L"\\PhysicalDisk(_Total)\\% Idle Time");
    return read_ != nullptr && write_ != nullptr;
}

void DiskSensor::Update(PdhSession& pdh, ipc::DiskStats& out) {
    out = ipc::DiskStats{};
    out.readBytesPerSec = pdh.Value(read_);
    out.writeBytesPerSec = pdh.Value(write_);
    const double idle = pdh.Value(idle_);
    out.activeTimePct = std::isfinite(idle) ? static_cast<float>(std::clamp(100.0 - idle, 0.0, 100.0)) : kNaN;
    if (std::isfinite(out.readBytesPerSec)) {
        out.sources |= ipc::SourceFlags::Pdh;
    }
}

// ================================================================== network =========

bool NetworkSensor::Initialize(PdhSession& pdh) {
    received_ = pdh.Add(L"\\Network Interface(*)\\Bytes Received/sec");
    sent_ = pdh.Add(L"\\Network Interface(*)\\Bytes Sent/sec");
    return received_ != nullptr;
}

void NetworkSensor::Update(PdhSession& pdh, const PingMonitor* ping, ipc::NetworkStats& out) {
    out = ipc::NetworkStats{};
    out.pingMs = out.jitterMs = out.packetLossPct = kNaN;
    double rx = 0.0;
    double tx = 0.0;
    const bool haveRx = pdh.ForEachInstance(received_, [&](std::wstring_view, double v) { rx += v; });
    const bool haveTx = pdh.ForEachInstance(sent_, [&](std::wstring_view, double v) { tx += v; });
    out.rxBytesPerSec = haveRx ? rx : static_cast<double>(kNaN);
    out.txBytesPerSec = haveTx ? tx : static_cast<double>(kNaN);
    if (haveRx || haveTx) {
        out.sources |= ipc::SourceFlags::Pdh;
    }
    if (ping != nullptr && ping->IsRunning()) {
        const PingMonitor::Result r = ping->Latest();
        out.pingMs = r.pingMs;
        out.jitterMs = r.jitterMs;
        out.packetLossPct = r.lossPct;
        CopyName(out.pingTarget, ping->Host());
        out.sources |= ipc::SourceFlags::Icmp;
    }
}

// ================================================================== ping ============

PingMonitor::~PingMonitor() { Stop(); }

bool PingMonitor::Start(std::wstring host, std::uint32_t intervalMs, std::uint32_t timeoutMs) {
    Stop();
    host_ = std::move(host);
    intervalMs_ = std::max<std::uint32_t>(intervalMs, 200);
    timeoutMs_ = std::clamp<std::uint32_t>(timeoutMs, 100, 5000);
    stopEvent_.Reset(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!stopEvent_) {
        return false;
    }
    thread_ = std::thread([this] { Run(); });
    return true;
}

void PingMonitor::Stop() noexcept {
    if (stopEvent_) {
        SetEvent(stopEvent_.Get());
    }
    if (thread_.joinable()) {
        thread_.join();
    }
    stopEvent_.Reset();
}

PingMonitor::Result PingMonitor::Latest() const {
    std::lock_guard lock(mutex_);
    return latest_;
}

void PingMonitor::Run() noexcept {
    SetThreadDescription(GetCurrentThread(), L"Zelora.Ping");
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);

    WSADATA wsa{};
    const bool wsaOk = WSAStartup(MAKEWORD(2, 2), &wsa) == 0;
    HANDLE icmp = IcmpCreateFile();

    constexpr std::size_t kHistory = 30;
    std::array<bool, kHistory> outcomes{};
    std::size_t outcomeCount = 0;
    std::size_t outcomeNext = 0;
    double jitter = std::nan("");
    double lastRtt = std::nan("");
    IPAddr address = 0;
    std::uint64_t nextResolveQpc = 0;
    std::array<char, 32> payload{};
    payload.fill('Z');
    std::array<std::uint8_t, sizeof(ICMP_ECHO_REPLY) + 32 + 8 + 64> reply{};

    while (WaitForSingleObject(stopEvent_.Get(), 0) == WAIT_TIMEOUT) {
        const std::uint64_t now = QpcNow();
        if (address == 0 && now >= nextResolveQpc && wsaOk) {
            ADDRINFOW hints{};
            hints.ai_family = AF_INET;
            ADDRINFOW* result = nullptr;
            if (GetAddrInfoW(host_.c_str(), nullptr, &hints, &result) == 0 && result != nullptr) {
                address = reinterpret_cast<const sockaddr_in*>(result->ai_addr)->sin_addr.S_un.S_addr;
                FreeAddrInfoW(result);
            } else {
                nextResolveQpc = now + static_cast<std::uint64_t>(QpcFrequency()) * 30;
            }
        }

        bool success = false;
        double rtt = std::nan("");
        if (icmp != INVALID_HANDLE_VALUE && address != 0) {
            const DWORD replies = IcmpSendEcho(icmp, address, payload.data(), static_cast<WORD>(payload.size()), nullptr,
                                               reply.data(), static_cast<DWORD>(reply.size()), timeoutMs_);
            if (replies > 0) {
                const auto* echo = reinterpret_cast<const ICMP_ECHO_REPLY*>(reply.data());
                if (echo->Status == IP_SUCCESS) {
                    success = true;
                    rtt = static_cast<double>(echo->RoundTripTime);
                }
            }
        }

        outcomes[outcomeNext] = success;
        outcomeNext = (outcomeNext + 1) % kHistory;
        outcomeCount = std::min(outcomeCount + 1, kHistory);
        if (success) {
            if (std::isfinite(lastRtt)) {
                const double d = std::fabs(rtt - lastRtt);
                jitter = std::isfinite(jitter) ? jitter + (d - jitter) / 16.0 : d;
            }
            lastRtt = rtt;
        }
        const auto lost = std::count(outcomes.begin(), outcomes.begin() + static_cast<std::ptrdiff_t>(outcomeCount), false);
        {
            std::lock_guard lock(mutex_);
            latest_.pingMs = success ? static_cast<float>(rtt) : (address == 0 ? kNaN : latest_.pingMs);
            latest_.jitterMs = ToFloatOrNaN(jitter);
            latest_.lossPct = address != 0 ? static_cast<float>(100.0 * static_cast<double>(lost) / static_cast<double>(outcomeCount)) : kNaN;
        }
        WaitForSingleObject(stopEvent_.Get(), intervalMs_);
    }

    if (icmp != INVALID_HANDLE_VALUE) {
        IcmpCloseHandle(icmp);
    }
    if (wsaOk) {
        WSACleanup();
    }
}

}  // namespace zelora::telemetry
