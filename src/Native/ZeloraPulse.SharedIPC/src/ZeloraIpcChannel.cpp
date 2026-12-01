#include "ZeloraIpcChannel.h"

#include <windows.h>
#include <sddl.h>

#include <string>

namespace zelora::ipc {
namespace {

std::int64_t QueryQpcFrequency() noexcept {
    LARGE_INTEGER f{};
    QueryPerformanceFrequency(&f);
    return f.QuadPart;
}

std::uint64_t QueryQpcNow() noexcept {
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<std::uint64_t>(c.QuadPart);
}

ChannelResult FromWin32(DWORD error) noexcept {
    switch (error) {
        case ERROR_FILE_NOT_FOUND: return ChannelResult::NotFound;
        case ERROR_ACCESS_DENIED: return ChannelResult::AccessDenied;
        default: return ChannelResult::Win32Error;
    }
}

// Security descriptor for the mapping:
//   SYSTEM, Administrators and the creating user: full access
//   Authenticated users: read only (overlay / desktop hub may run non-elevated)
//   Mandatory label Low + No-Write-Up: low-integrity readers may read, never write.
class MappingSecurity {
public:
    MappingSecurity() {
        std::wstring userSid = CurrentUserSid();
        std::wstring sddl = L"D:P(A;;GA;;;SY)(A;;GA;;;BA)";
        if (!userSid.empty()) {
            sddl += L"(A;;GA;;;" + userSid + L")";
        }
        sddl += L"(A;;GR;;;AU)S:(ML;;NW;;;LW)";
        if (ConvertStringSecurityDescriptorToSecurityDescriptorW(sddl.c_str(), SDDL_REVISION_1, &descriptor_, nullptr)) {
            attributes_.nLength = sizeof(attributes_);
            attributes_.lpSecurityDescriptor = descriptor_;
            attributes_.bInheritHandle = FALSE;
        }
    }
    ~MappingSecurity() {
        if (descriptor_ != nullptr) {
            LocalFree(descriptor_);
        }
    }
    MappingSecurity(const MappingSecurity&) = delete;
    MappingSecurity& operator=(const MappingSecurity&) = delete;

    SECURITY_ATTRIBUTES* Get() noexcept { return descriptor_ != nullptr ? &attributes_ : nullptr; }

private:
    static std::wstring CurrentUserSid() {
        HANDLE token = nullptr;
        if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
            return {};
        }
        std::wstring result;
        DWORD needed = 0;
        GetTokenInformation(token, TokenUser, nullptr, 0, &needed);
        if (needed > 0) {
            std::string buffer(needed, '\0');
            if (GetTokenInformation(token, TokenUser, buffer.data(), needed, &needed)) {
                const auto* user = reinterpret_cast<const TOKEN_USER*>(buffer.data());
                LPWSTR sidText = nullptr;
                if (ConvertSidToStringSidW(user->User.Sid, &sidText)) {
                    result = sidText;
                    LocalFree(sidText);
                }
            }
        }
        CloseHandle(token);
        return result;
    }

    PSECURITY_DESCRIPTOR descriptor_ = nullptr;
    SECURITY_ATTRIBUTES attributes_{};
};

std::size_t MappedRegionSize(const void* view) noexcept {
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(view, &info, sizeof(info)) != sizeof(info)) {
        return 0;
    }
    return info.RegionSize;
}

}  // namespace

const wchar_t* ToString(ChannelResult result) noexcept {
    switch (result) {
        case ChannelResult::Ok: return L"Ok";
        case ChannelResult::NotFound: return L"NotFound";
        case ChannelResult::AccessDenied: return L"AccessDenied";
        case ChannelResult::AlreadyRunning: return L"AlreadyRunning";
        case ChannelResult::IncompatibleVersion: return L"IncompatibleVersion";
        case ChannelResult::InvalidLayout: return L"InvalidLayout";
        case ChannelResult::Win32Error: return L"Win32Error";
    }
    return L"Unknown";
}

// ================================================================== writer ==========

TelemetryWriter::~TelemetryWriter() { Close(); }

ChannelResult TelemetryWriter::Create(std::uint32_t publishIntervalMs, std::uint32_t* win32Error) {
    Close();
    auto fail = [&](ChannelResult r, DWORD err) {
        if (win32Error != nullptr) {
            *win32Error = err;
        }
        Close();
        return r;
    };

    // 1) Single-writer guarantee.
    HANDLE mutex = CreateMutexW(nullptr, FALSE, kWriterMutexName);
    if (mutex == nullptr) {
        const DWORD err = GetLastError();
        return fail(err == ERROR_ACCESS_DENIED ? ChannelResult::AlreadyRunning : ChannelResult::Win32Error, err);
    }
    writerMutex_ = mutex;
    const DWORD wait = WaitForSingleObject(mutex, 0);
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) {
        return fail(ChannelResult::AlreadyRunning, ERROR_ALREADY_EXISTS);
    }

    // 2) Create the mapping (or attach to one still held open by readers).
    MappingSecurity security;
    HANDLE mapping = CreateFileMappingW(INVALID_HANDLE_VALUE, security.Get(), PAGE_READWRITE, 0,
                                        static_cast<DWORD>(sizeof(SharedLayout)), kTelemetryMappingName);
    if (mapping == nullptr) {
        const DWORD err = GetLastError();
        return fail(FromWin32(err), err);
    }
    mapping_ = mapping;

    void* view = MapViewOfFile(mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    if (view == nullptr) {
        const DWORD err = GetLastError();
        return fail(FromWin32(err), err);
    }
    view_ = static_cast<SharedLayout*>(view);
    if (MappedRegionSize(view_) < sizeof(SharedLayout)) {
        // An older, smaller layout is still held open by a reader.
        return fail(ChannelResult::IncompatibleVersion, ERROR_INVALID_DATA);
    }

    // 3) (Re)initialize. Readers observe Initializing + a new sessionId and resynchronize.
    SharedHeader& h = view_->header;
    std::atomic_ref<std::uint32_t>(h.writerState).store(static_cast<std::uint32_t>(WriterState::Initializing),
                                                        std::memory_order_release);
    std::atomic_ref<std::uint64_t>(view_->snapshot.sequence).store(0, std::memory_order_release);
    std::atomic_ref<std::uint64_t>(view_->ring.writeIndex).store(0, std::memory_order_release);
    for (FrameRecord& slot : view_->slots) {
        std::atomic_ref<std::uint64_t>(slot.sequence).store(0, std::memory_order_relaxed);
    }
    std::memset(&view_->snapshot.data, 0, sizeof(view_->snapshot.data));

    h.versionMajor = kVersionMajor;
    h.versionMinor = kVersionMinor;
    h.headerSize = sizeof(SharedHeader);
    h.totalSize = sizeof(SharedLayout);
    h.snapshotOffset = static_cast<std::uint32_t>(offsetof(SharedLayout, snapshot) + offsetof(SnapshotBlock, data));
    h.snapshotSize = sizeof(TelemetrySnapshot);
    h.snapshotSeqOffset = static_cast<std::uint32_t>(offsetof(SharedLayout, snapshot) + offsetof(SnapshotBlock, sequence));
    h.ringHeaderOffset = static_cast<std::uint32_t>(offsetof(SharedLayout, ring) + offsetof(FrameRingHeader, writeIndex));
    h.ringSlotsOffset = static_cast<std::uint32_t>(offsetof(SharedLayout, slots));
    h.ringCapacity = kFrameRingCapacity;
    h.ringSlotSize = sizeof(FrameRecord);
    h.writerProcessId = GetCurrentProcessId();
    h.qpcFrequency = QueryQpcFrequency();
    h.publishIntervalMs = publishIntervalMs;
    h.reserved0 = 0;
    std::memset(h.reserved, 0, sizeof(h.reserved));
    std::atomic_ref<std::uint32_t>(h.capabilities).store(0, std::memory_order_relaxed);
    std::atomic_ref<std::uint64_t>(h.heartbeat).store(0, std::memory_order_relaxed);
    const std::uint64_t now = QueryQpcNow();
    std::atomic_ref<std::uint64_t>(h.heartbeatQpc).store(now, std::memory_order_relaxed);
    std::atomic_ref<std::uint64_t>(h.sessionId).store(now, std::memory_order_release);
    std::atomic_ref<std::uint32_t>(h.magic).store(kMagic, std::memory_order_release);

    if (win32Error != nullptr) {
        *win32Error = ERROR_SUCCESS;
    }
    return ChannelResult::Ok;
}

void TelemetryWriter::Close() noexcept {
    if (view_ != nullptr) {
        std::atomic_ref<std::uint32_t>(view_->header.writerState)
            .store(static_cast<std::uint32_t>(WriterState::Stopped), std::memory_order_release);
        UnmapViewOfFile(view_);
        view_ = nullptr;
    }
    if (mapping_ != nullptr) {
        CloseHandle(mapping_);
        mapping_ = nullptr;
    }
    if (writerMutex_ != nullptr) {
        ReleaseMutex(writerMutex_);
        CloseHandle(writerMutex_);
        writerMutex_ = nullptr;
    }
}

void TelemetryWriter::SetState(WriterState state) noexcept {
    if (view_ != nullptr) {
        std::atomic_ref<std::uint32_t>(view_->header.writerState)
            .store(static_cast<std::uint32_t>(state), std::memory_order_release);
    }
}

void TelemetryWriter::SetCapabilities(std::uint32_t sourceFlags) noexcept {
    if (view_ != nullptr) {
        std::atomic_ref<std::uint32_t>(view_->header.capabilities).store(sourceFlags, std::memory_order_release);
    }
}

void TelemetryWriter::Publish(const TelemetrySnapshot& snapshot) noexcept {
    if (view_ != nullptr) {
        SeqlockPublish(view_->snapshot, snapshot);
    }
}

void TelemetryWriter::PushFrame(const FrameRecord& record) noexcept {
    if (view_ != nullptr) {
        RingPush(view_->ring, view_->slots, record);
    }
}

void TelemetryWriter::Heartbeat(std::uint64_t nowQpc) noexcept {
    if (view_ != nullptr) {
        std::atomic_ref<std::uint64_t>(view_->header.heartbeatQpc).store(nowQpc, std::memory_order_relaxed);
        std::atomic_ref<std::uint64_t>(view_->header.heartbeat).fetch_add(1, std::memory_order_release);
    }
}

// ================================================================== reader ==========

TelemetryReader::~TelemetryReader() { Close(); }

ChannelResult TelemetryReader::Open(std::uint32_t* win32Error) {
    Close();
    auto fail = [&](ChannelResult r, DWORD err) {
        if (win32Error != nullptr) {
            *win32Error = err;
        }
        Close();
        return r;
    };

    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, kTelemetryMappingName);
    if (mapping == nullptr) {
        const DWORD err = GetLastError();
        return fail(FromWin32(err), err);
    }
    mapping_ = mapping;
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr) {
        const DWORD err = GetLastError();
        return fail(FromWin32(err), err);
    }
    view_ = static_cast<const SharedLayout*>(view);

    if (MappedRegionSize(view_) < sizeof(SharedHeader)) {
        return fail(ChannelResult::InvalidLayout, ERROR_INVALID_DATA);
    }
    const SharedHeader& h = view_->header;
    if (detail::LoadAcquire32(h.magic) != kMagic) {
        return fail(ChannelResult::InvalidLayout, ERROR_INVALID_DATA);
    }
    if (h.versionMajor != kVersionMajor || h.totalSize < sizeof(SharedLayout) ||
        MappedRegionSize(view_) < sizeof(SharedLayout)) {
        return fail(ChannelResult::IncompatibleVersion, ERROR_REVISION_MISMATCH);
    }
    if (h.snapshotSize < sizeof(TelemetrySnapshot) ||
        h.snapshotOffset != offsetof(SharedLayout, snapshot) + offsetof(SnapshotBlock, data) ||
        h.ringSlotsOffset != offsetof(SharedLayout, slots) || h.ringCapacity != kFrameRingCapacity ||
        h.ringSlotSize != sizeof(FrameRecord)) {
        return fail(ChannelResult::InvalidLayout, ERROR_INVALID_DATA);
    }
    SyncSession();
    SeekToLatest();
    if (win32Error != nullptr) {
        *win32Error = ERROR_SUCCESS;
    }
    return ChannelResult::Ok;
}

void TelemetryReader::Close() noexcept {
    if (view_ != nullptr) {
        UnmapViewOfFile(view_);
        view_ = nullptr;
    }
    if (mapping_ != nullptr) {
        CloseHandle(mapping_);
        mapping_ = nullptr;
    }
    cursor_ = 0;
    sessionId_ = 0;
}

WriterState TelemetryReader::State() const noexcept {
    return static_cast<WriterState>(detail::LoadAcquire32(view_->header.writerState));
}

std::uint32_t TelemetryReader::Capabilities() const noexcept {
    return detail::LoadAcquire32(view_->header.capabilities);
}

std::uint32_t TelemetryReader::HeartbeatAgeMs() const noexcept {
    const std::uint64_t last = detail::LoadAcquire(view_->header.heartbeatQpc);
    const std::int64_t freq = view_->header.qpcFrequency;
    if (last == 0 || freq <= 0) {
        return UINT32_MAX;
    }
    const std::uint64_t now = QueryQpcNow();
    if (now <= last) {
        return 0;
    }
    const std::uint64_t ms = (now - last) * 1000ull / static_cast<std::uint64_t>(freq);
    return ms > UINT32_MAX ? UINT32_MAX : static_cast<std::uint32_t>(ms);
}

bool TelemetryReader::IsWriterAlive(std::uint32_t staleAfterMs) const noexcept {
    return view_ != nullptr && State() == WriterState::Running && HeartbeatAgeMs() <= staleAfterMs;
}

bool TelemetryReader::ReadSnapshot(TelemetrySnapshot& out, int maxRetries) const noexcept {
    if (view_ == nullptr) {
        return false;
    }
    for (int attempt = 0; attempt < maxRetries; ++attempt) {
        if (SeqlockTryRead(view_->snapshot, out)) {
            return true;
        }
        YieldProcessor();
    }
    return false;
}

bool TelemetryReader::SyncSession() noexcept {
    const std::uint64_t session = detail::LoadAcquire(view_->header.sessionId);
    if (session != sessionId_) {
        sessionId_ = session;
        cursor_ = 0;
        return true;
    }
    return false;
}

void TelemetryReader::SeekToLatest() noexcept {
    if (view_ != nullptr) {
        cursor_ = RingWriteIndex(view_->ring);
    }
}

std::size_t TelemetryReader::ReadFrames(std::span<FrameRecord> out, std::uint64_t& dropped) noexcept {
    dropped = 0;
    if (view_ == nullptr || out.empty()) {
        return 0;
    }
    SyncSession();
    const std::uint64_t head = RingWriteIndex(view_->ring);
    if (cursor_ > head) {
        cursor_ = head;  // writer restarted without changing session (defensive)
    }
    if (head - cursor_ > kFrameRingCapacity) {
        const std::uint64_t oldest = head - kFrameRingCapacity;
        dropped += oldest - cursor_;
        cursor_ = oldest;
    }
    std::size_t count = 0;
    while (cursor_ < head && count < out.size()) {
        if (RingTryRead(view_->slots, cursor_, out[count])) {
            ++count;
        } else {
            ++dropped;  // overwritten while we were reading it
        }
        ++cursor_;
    }
    return count;
}

}  // namespace zelora::ipc
