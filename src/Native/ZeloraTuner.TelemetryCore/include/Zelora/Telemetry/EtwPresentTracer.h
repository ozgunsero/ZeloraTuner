#pragma once

#include "Zelora/Telemetry/PresentEvent.h"
#include "Zelora/Telemetry/SpscQueue.h"
#include "Zelora/Telemetry/Win32Util.h"

#include <evntrace.h>
#include <evntcons.h>

#include <atomic>
#include <cstdint>
#include <span>
#include <thread>
#include <vector>

namespace zelora::telemetry {

// Real-time ETW session that captures present calls of every process
// (PresentMon-style "MsBetweenPresents" analysis):
//   * Microsoft-Windows-DXGI    : Present_Start/Stop (42/43), PresentMPO_Start/Stop (55/56)
//   * Microsoft-Windows-D3D9    : Present_Start/Stop (1/2)
//   * Microsoft-Windows-DxgKrnl : Flip_Info (168), FlipMPO_Info (252), Present_Info (184)
//     -> covers native Vulkan / OpenGL titles that do not go through DXGI.
// The callback only decodes the event header (no TDH) and pushes 24-byte records into a
// lock-free queue, keeping the consumer thread cost negligible.
// Requires administrator rights or membership in "Performance Log Users".
class EtwPresentTracer {
public:
    using Queue = SpscQueue<PresentEvent, 65536>;

    explicit EtwPresentTracer(Queue& queue);
    ~EtwPresentTracer();
    EtwPresentTracer(const EtwPresentTracer&) = delete;
    EtwPresentTracer& operator=(const EtwPresentTracer&) = delete;

    // Returns ERROR_SUCCESS or the Win32 error of the failing step.
    ULONG Start();
    void Stop() noexcept;

    bool IsRunning() const noexcept { return running_.load(std::memory_order_acquire); }
    bool UsesEventIdFilter() const noexcept { return eventIdFilter_; }
    std::uint64_t QueueOverflows() const noexcept { return overflows_.load(std::memory_order_relaxed); }
    // Events + real-time buffers lost by the session (ControlTrace query, cheap syscall).
    std::uint32_t QueryEventsLost() noexcept;
    // Hands partially filled buffers to the consumer now (bounds delivery latency).
    void Flush() noexcept;

    static constexpr const wchar_t* kSessionName = L"ZeloraTuner_PresentTrace";

private:
    static void WINAPI OnEventRecord(PEVENT_RECORD record);
    ULONG EnableProvider(const GUID& provider, UCHAR level, ULONGLONG anyKeyword, std::span<const USHORT> eventIds);
    void ConsumeLoop() noexcept;
    EVENT_TRACE_PROPERTIES* Properties() noexcept;
    void ResetProperties() noexcept;

    Queue& queue_;
    TRACEHANDLE session_ = 0;
    TRACEHANDLE trace_ = INVALID_PROCESSTRACE_HANDLE;
    std::thread consumer_;
    std::vector<std::uint8_t> properties_;
    std::atomic<bool> running_{false};
    std::atomic<std::uint64_t> overflows_{0};
    bool eventIdFilter_ = true;
};

}  // namespace zelora::telemetry
