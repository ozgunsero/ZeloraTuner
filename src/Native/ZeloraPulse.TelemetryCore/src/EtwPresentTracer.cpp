#include "Zelora/Telemetry/EtwPresentTracer.h"

#include <array>
#include <cstring>

namespace zelora::telemetry {
namespace {

// {CA11C036-0102-4A2D-A6AD-F03CFED5D3C9}
constexpr GUID kDxgiProvider = {0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}};
// {783ACA0A-790E-4D7F-8451-AA850511C6B9}
constexpr GUID kD3D9Provider = {0x783ACA0A, 0x790E, 0x4D7F, {0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9}};
// {802EC45A-1E99-4B83-9920-87C98277BA9D}
constexpr GUID kDxgKrnlProvider = {0x802EC45A, 0x1E99, 0x4B83, {0x99, 0x20, 0x87, 0xC9, 0x82, 0x77, 0xBA, 0x9D}};

namespace DxgiId {
constexpr USHORT PresentStart = 42;
constexpr USHORT PresentStop = 43;
constexpr USHORT PresentMpoStart = 55;
constexpr USHORT PresentMpoStop = 56;
}  // namespace DxgiId
namespace D3D9Id {
constexpr USHORT PresentStart = 1;
constexpr USHORT PresentStop = 2;
}  // namespace D3D9Id
namespace DxgKrnlId {
constexpr USHORT FlipInfo = 168;
constexpr USHORT PresentInfo = 184;
constexpr USHORT FlipMpoInfo = 252;
}  // namespace DxgKrnlId

// DxgKrnl keywords: Base (0x1) carries the flip/present events; the high bit is the
// Microsoft-Windows-DxgKrnl/Performance channel keyword. Keeping the mask narrow matters
// for the kernel provider because it is very verbose under other keywords.
constexpr ULONGLONG kDxgKrnlKeywords = 0x8000000000000001ull;
constexpr ULONGLONG kAllKeywords = 0xFFFFFFFFFFFFFFFFull;

constexpr std::array<USHORT, 4> kDxgiEvents = {DxgiId::PresentStart, DxgiId::PresentStop, DxgiId::PresentMpoStart,
                                               DxgiId::PresentMpoStop};
constexpr std::array<USHORT, 2> kD3D9Events = {D3D9Id::PresentStart, D3D9Id::PresentStop};
constexpr std::array<USHORT, 3> kDxgKrnlEvents = {DxgKrnlId::FlipInfo, DxgKrnlId::PresentInfo, DxgKrnlId::FlipMpoInfo};

constexpr std::size_t kSessionNameBytes = (std::char_traits<wchar_t>::length(EtwPresentTracer::kSessionName) + 1) * sizeof(wchar_t);

}  // namespace

EtwPresentTracer::EtwPresentTracer(Queue& queue) : queue_(queue) {
    properties_.resize(sizeof(EVENT_TRACE_PROPERTIES) + kSessionNameBytes + 16);
}

EtwPresentTracer::~EtwPresentTracer() { Stop(); }

EVENT_TRACE_PROPERTIES* EtwPresentTracer::Properties() noexcept {
    return reinterpret_cast<EVENT_TRACE_PROPERTIES*>(properties_.data());
}

void EtwPresentTracer::ResetProperties() noexcept {
    std::memset(properties_.data(), 0, properties_.size());
    EVENT_TRACE_PROPERTIES* p = Properties();
    p->Wnode.BufferSize = static_cast<ULONG>(properties_.size());
    p->Wnode.Flags = WNODE_FLAG_TRACED_GUID;
    p->Wnode.ClientContext = 1;  // QPC timestamps
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
}

ULONG EtwPresentTracer::Start() {
    if (IsRunning()) {
        return ERROR_SUCCESS;
    }

    auto configure = [this] {
        ResetProperties();
        EVENT_TRACE_PROPERTIES* p = Properties();
        // Present events are low-frequency (hundreds/s): one shared buffer keeps them in
        // timestamp order and avoids per-CPU buffers that would delay delivery.
        p->LogFileMode = EVENT_TRACE_REAL_TIME_MODE | EVENT_TRACE_NO_PER_PROCESSOR_BUFFERING;
        p->FlushTimer = 1;     // seconds (backstop); the engine calls Flush() every publish tick
        p->BufferSize = 16;    // KB
        p->MinimumBuffers = 8;
        p->MaximumBuffers = 64;
        return p;
    };

    ULONG status = StartTraceW(&session_, kSessionName, configure());
    if (status == ERROR_ALREADY_EXISTS) {
        // Stale session from a crashed run: stop it and retry once.
        ResetProperties();
        ControlTraceW(0, kSessionName, Properties(), EVENT_TRACE_CONTROL_STOP);
        status = StartTraceW(&session_, kSessionName, configure());
    }
    if (status != ERROR_SUCCESS) {
        session_ = 0;
        return status;
    }

    eventIdFilter_ = true;
    ULONG enableStatus = EnableProvider(kDxgiProvider, TRACE_LEVEL_VERBOSE, kAllKeywords, kDxgiEvents);
    if (enableStatus == ERROR_SUCCESS) {
        enableStatus = EnableProvider(kD3D9Provider, TRACE_LEVEL_VERBOSE, kAllKeywords, kD3D9Events);
    }
    if (enableStatus == ERROR_SUCCESS) {
        enableStatus = EnableProvider(kDxgKrnlProvider, TRACE_LEVEL_INFORMATION, kDxgKrnlKeywords, kDxgKrnlEvents);
    }
    if (enableStatus != ERROR_SUCCESS) {
        Stop();
        return enableStatus;
    }

    EVENT_TRACE_LOGFILEW logfile{};
    logfile.LoggerName = const_cast<LPWSTR>(kSessionName);
    logfile.ProcessTraceMode =
        PROCESS_TRACE_MODE_REAL_TIME | PROCESS_TRACE_MODE_EVENT_RECORD | PROCESS_TRACE_MODE_RAW_TIMESTAMP;
    logfile.EventRecordCallback = &EtwPresentTracer::OnEventRecord;
    logfile.Context = this;
    trace_ = OpenTraceW(&logfile);
    if (trace_ == INVALID_PROCESSTRACE_HANDLE) {
        const ULONG err = GetLastError();
        Stop();
        return err != ERROR_SUCCESS ? err : ERROR_GEN_FAILURE;
    }

    running_.store(true, std::memory_order_release);
    consumer_ = std::thread([this] { ConsumeLoop(); });
    return ERROR_SUCCESS;
}

ULONG EtwPresentTracer::EnableProvider(const GUID& provider, UCHAR level, ULONGLONG anyKeyword,
                                       std::span<const USHORT> eventIds) {
    if (eventIdFilter_ && !eventIds.empty()) {
        std::vector<std::uint8_t> filterBuffer(offsetof(EVENT_FILTER_EVENT_ID, Events) + eventIds.size() * sizeof(USHORT));
        auto* filter = reinterpret_cast<EVENT_FILTER_EVENT_ID*>(filterBuffer.data());
        filter->FilterIn = TRUE;
        filter->Reserved = 0;
        filter->Count = static_cast<USHORT>(eventIds.size());
        std::memcpy(filter->Events, eventIds.data(), eventIds.size() * sizeof(USHORT));

        EVENT_FILTER_DESCRIPTOR descriptor{};
        descriptor.Ptr = reinterpret_cast<ULONGLONG>(filter);
        descriptor.Size = static_cast<ULONG>(filterBuffer.size());
        descriptor.Type = EVENT_FILTER_TYPE_EVENT_ID;

        ENABLE_TRACE_PARAMETERS parameters{};
        parameters.Version = ENABLE_TRACE_PARAMETERS_VERSION_2;
        parameters.EnableFilterDesc = &descriptor;
        parameters.FilterDescCount = 1;

        const ULONG status = EnableTraceEx2(session_, &provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER, level, anyKeyword, 0,
                                            0, &parameters);
        if (status == ERROR_SUCCESS) {
            return status;
        }
        if (status != ERROR_NOT_SUPPORTED && status != ERROR_INVALID_PARAMETER) {
            return status;
        }
        // Older OS: fall back to callback-side filtering for every provider.
        eventIdFilter_ = false;
    }
    return EnableTraceEx2(session_, &provider, EVENT_CONTROL_CODE_ENABLE_PROVIDER, level, anyKeyword, 0, 0, nullptr);
}

void EtwPresentTracer::ConsumeLoop() noexcept {
    SetThreadDescription(GetCurrentThread(), L"Zelora.EtwConsumer");
    // Delivery thread must not starve: events are buffered by the kernel anyway,
    // but a responsive consumer reduces "real-time buffers lost".
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    TRACEHANDLE handle = trace_;
    ProcessTrace(&handle, 1, nullptr, nullptr);
    running_.store(false, std::memory_order_release);
}

void WINAPI EtwPresentTracer::OnEventRecord(PEVENT_RECORD record) {
    auto* self = static_cast<EtwPresentTracer*>(record->UserContext);
    const EVENT_HEADER& header = record->EventHeader;
    const USHORT id = header.EventDescriptor.Id;

    PresentEventKind kind;
    if (IsEqualGUID(header.ProviderId, kDxgiProvider)) {
        switch (id) {
            case DxgiId::PresentStart:
            case DxgiId::PresentMpoStart: kind = PresentEventKind::DxgiPresentStart; break;
            case DxgiId::PresentStop:
            case DxgiId::PresentMpoStop: kind = PresentEventKind::DxgiPresentStop; break;
            default: return;
        }
    } else if (IsEqualGUID(header.ProviderId, kDxgKrnlProvider)) {
        switch (id) {
            case DxgKrnlId::FlipInfo: kind = PresentEventKind::KernelFlip; break;
            case DxgKrnlId::FlipMpoInfo: kind = PresentEventKind::KernelFlipMpo; break;
            case DxgKrnlId::PresentInfo: kind = PresentEventKind::KernelPresent; break;
            default: return;
        }
    } else if (IsEqualGUID(header.ProviderId, kD3D9Provider)) {
        switch (id) {
            case D3D9Id::PresentStart: kind = PresentEventKind::D3D9PresentStart; break;
            case D3D9Id::PresentStop: kind = PresentEventKind::D3D9PresentStop; break;
            default: return;
        }
    } else {
        return;
    }

    const PresentEvent ev{static_cast<std::uint64_t>(header.TimeStamp.QuadPart), header.ProcessId, header.ThreadId, kind};
    if (!self->queue_.TryPush(ev)) {
        self->overflows_.fetch_add(1, std::memory_order_relaxed);
    }
}

std::uint32_t EtwPresentTracer::QueryEventsLost() noexcept {
    if (session_ == 0) {
        return 0;
    }
    std::array<std::uint8_t, sizeof(EVENT_TRACE_PROPERTIES) + 1024> buffer{};
    auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buffer.data());
    p->Wnode.BufferSize = static_cast<ULONG>(buffer.size());
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    p->LogFileNameOffset = sizeof(EVENT_TRACE_PROPERTIES) + 512;
    if (ControlTraceW(session_, nullptr, p, EVENT_TRACE_CONTROL_QUERY) != ERROR_SUCCESS) {
        return 0;
    }
    return p->EventsLost + p->RealTimeBuffersLost;
}

void EtwPresentTracer::Flush() noexcept {
    if (session_ == 0) {
        return;
    }
    std::array<std::uint8_t, sizeof(EVENT_TRACE_PROPERTIES) + 1024> buffer{};
    auto* p = reinterpret_cast<EVENT_TRACE_PROPERTIES*>(buffer.data());
    p->Wnode.BufferSize = static_cast<ULONG>(buffer.size());
    p->LoggerNameOffset = sizeof(EVENT_TRACE_PROPERTIES);
    p->LogFileNameOffset = sizeof(EVENT_TRACE_PROPERTIES) + 512;
    ControlTraceW(session_, nullptr, p, EVENT_TRACE_CONTROL_FLUSH);
}

void EtwPresentTracer::Stop() noexcept {
    if (session_ != 0) {
        ResetProperties();
        ControlTraceW(session_, nullptr, Properties(), EVENT_TRACE_CONTROL_STOP);
        session_ = 0;
    }
    if (trace_ != INVALID_PROCESSTRACE_HANDLE) {
        CloseTrace(trace_);
        trace_ = INVALID_PROCESSTRACE_HANDLE;
    }
    if (consumer_.joinable()) {
        consumer_.join();
    }
    running_.store(false, std::memory_order_release);
}

}  // namespace zelora::telemetry
