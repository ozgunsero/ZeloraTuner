// =====================================================================================
//  Zelora Pulse - Shared memory channel (Win32 mapping management)
//  Writer: owned by the telemetry engine.  Reader: console tool, tests, future native
//  consumers (external overlay / render hook).  C# consumers re-implement the reader
//  over System.IO.MemoryMappedFiles using the same protocol.
// =====================================================================================
#pragma once

#include "ZeloraSharedMemory.h"

#include <cstdint>
#include <span>

namespace zelora::ipc {

enum class ChannelResult : std::uint32_t {
    Ok = 0,
    NotFound,             // no writer has created the mapping yet
    AccessDenied,
    AlreadyRunning,       // another writer owns the writer lock
    IncompatibleVersion,  // major version / size mismatch
    InvalidLayout,        // magic or offsets do not match this build
    Win32Error,
};

const wchar_t* ToString(ChannelResult result) noexcept;

class TelemetryWriter {
public:
    TelemetryWriter() = default;
    ~TelemetryWriter();
    TelemetryWriter(const TelemetryWriter&) = delete;
    TelemetryWriter& operator=(const TelemetryWriter&) = delete;

    // Creates (or takes over) the mapping. `win32Error` receives GetLastError() on failure.
    ChannelResult Create(std::uint32_t publishIntervalMs, std::uint32_t* win32Error = nullptr);
    void Close() noexcept;
    bool IsOpen() const noexcept { return view_ != nullptr; }

    void SetState(WriterState state) noexcept;
    void SetCapabilities(std::uint32_t sourceFlags) noexcept;
    void Publish(const TelemetrySnapshot& snapshot) noexcept;
    void PushFrame(const FrameRecord& record) noexcept;
    void Heartbeat(std::uint64_t nowQpc) noexcept;

private:
    void* writerMutex_ = nullptr;
    void* mapping_ = nullptr;
    SharedLayout* view_ = nullptr;
};

class TelemetryReader {
public:
    TelemetryReader() = default;
    ~TelemetryReader();
    TelemetryReader(const TelemetryReader&) = delete;
    TelemetryReader& operator=(const TelemetryReader&) = delete;

    ChannelResult Open(std::uint32_t* win32Error = nullptr);
    void Close() noexcept;
    bool IsOpen() const noexcept { return view_ != nullptr; }

    const SharedHeader& Header() const noexcept { return view_->header; }
    WriterState State() const noexcept;
    std::uint32_t Capabilities() const noexcept;
    // Milliseconds since the writer's last heartbeat (UINT32_MAX if never).
    std::uint32_t HeartbeatAgeMs() const noexcept;
    bool IsWriterAlive(std::uint32_t staleAfterMs = 2000) const noexcept;

    // Copies the latest snapshot. Retries while the writer is mid-update.
    bool ReadSnapshot(TelemetrySnapshot& out, int maxRetries = 64) const noexcept;

    // Copies frame records published since the previous call (oldest first).
    // `dropped` receives the number of records that were overwritten before they could be read.
    std::size_t ReadFrames(std::span<FrameRecord> out, std::uint64_t& dropped) noexcept;
    // Skips history so that the next ReadFrames only returns new frames.
    void SeekToLatest() noexcept;

private:
    bool SyncSession() noexcept;

    void* mapping_ = nullptr;
    const SharedLayout* view_ = nullptr;
    std::uint64_t cursor_ = 0;
    std::uint64_t sessionId_ = 0;
};

}  // namespace zelora::ipc
