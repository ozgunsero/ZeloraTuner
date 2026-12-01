// =====================================================================================
//  Zelora Pulse - Shared Memory IPC Contract  (v1.0)
//  File: ZeloraSharedMemory.h
//
//  This header is the single source of truth for the binary layout shared between
//  the native telemetry engine (writer) and every consumer (C# DesktopHub, external
//  overlay, render hook, web companion).  Any consumer in any language must follow
//  the layout and protocols documented here.
//
//  Mapping name : Local\ZeloraPulse_Telemetry_v1   (per logon session)
//  Total size   : sizeof(SharedLayout) = 135040 bytes (see static_asserts below)
//
//  +---------------------------+  offset 0
//  | SharedHeader      (256 B) |  magic, version, offsets, heartbeat, capabilities
//  +---------------------------+  offset 256
//  | SnapshotBlock    (3648 B) |  seqlock-protected TelemetrySnapshot (latest state)
//  +---------------------------+  offset 3904
//  | FrameRingHeader    (64 B) |  monotonically increasing writeIndex
//  +---------------------------+  offset 3968
//  | FrameRecord[4096] (128 KB)|  per-slot sequenced, lock-free broadcast ring
//  +---------------------------+  offset 135040
//
//  Versioning rules
//    * versionMajor changes  -> incompatible layout, readers must refuse to attach.
//    * versionMinor changes  -> fields were only appended into reserved space /
//                               the end of a block; old readers keep working.
//    * Readers SHOULD use the offsets published in SharedHeader instead of
//      hard-coded constants (C# side does exactly this).
//
//  Value conventions
//    * float fields hold quiet NaN when a metric is not available on this system.
//    * Timestamps are raw QueryPerformanceCounter ticks (machine-wide, comparable
//      across processes); SharedHeader::qpcFrequency converts them to seconds.
//    * Strings are fixed-size, NUL-terminated UTF-16 arrays.
//
//  Concurrency model
//    * Exactly one writer process (enforced by a named mutex).
//    * Any number of readers, never blocking the writer (wait-free writer).
//    * Snapshot : sequence lock.  Odd sequence = write in progress.
//    * Frames   : SPMC broadcast ring.  Slot sequence == index + 1 when committed.
// =====================================================================================
#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <type_traits>

#if !defined(_M_X64) && !defined(_M_ARM64)
#error "Zelora Pulse shared memory requires a 64-bit target (lock-free 64-bit atomic loads on read-only pages)."
#endif

namespace zelora::ipc {

static_assert(sizeof(wchar_t) == 2, "UTF-16 wchar_t expected (Windows).");
static_assert(std::atomic_ref<std::uint64_t>::is_always_lock_free, "64-bit atomics must be lock-free.");
static_assert(std::atomic_ref<std::uint32_t>::is_always_lock_free, "32-bit atomics must be lock-free.");

// ------------------------------------------------------------------ identity ---------
inline constexpr wchar_t kTelemetryMappingName[] = L"Local\\ZeloraPulse_Telemetry_v1";
inline constexpr wchar_t kWriterMutexName[]      = L"Local\\ZeloraPulse_Telemetry_v1_WriterLock";

inline constexpr std::uint32_t kMagic        = 0x54524C5Au;  // bytes "ZLRT"
inline constexpr std::uint16_t kVersionMajor = 1;
inline constexpr std::uint16_t kVersionMinor = 0;

// ------------------------------------------------------------------ limits -----------
inline constexpr std::uint32_t kMaxLogicalCpus    = 128;
inline constexpr std::uint32_t kMaxGpus           = 4;
inline constexpr std::uint32_t kNameChars         = 64;
inline constexpr std::uint32_t kFrameRingCapacity = 4096;  // ~4 s at 1000 FPS, ~28 s at 144 FPS
static_assert((kFrameRingCapacity & (kFrameRingCapacity - 1)) == 0, "Ring capacity must be a power of two.");

inline constexpr float kNotAvailable = std::numeric_limits<float>::quiet_NaN();

// ------------------------------------------------------------------ enums ------------
enum class GraphicsApi : std::uint32_t {
    Unknown       = 0,
    Dxgi          = 1,  // D3D10/11/12 (and Vulkan/OpenGL titles presenting through DXGI interop)
    D3D9          = 2,
    KernelPresent = 3,  // Detected from DxgKrnl only: native Vulkan / OpenGL / other
};

enum class WriterState : std::uint32_t {
    Stopped      = 0,
    Initializing = 1,
    Running      = 2,
};

// Bit flags describing which back-end produced data (SharedHeader::capabilities and
// the per-block `sources` fields use the same bits).
namespace SourceFlags {
inline constexpr std::uint32_t EtwPresent       = 1u << 0;  // ETW present tracing session active
inline constexpr std::uint32_t EtwEventIdFilter = 1u << 1;  // provider-side event-id filtering active
inline constexpr std::uint32_t Pdh              = 1u << 2;  // Windows performance counters
inline constexpr std::uint32_t Dxgi             = 1u << 3;  // DXGI adapter enumeration
inline constexpr std::uint32_t Nvml             = 1u << 4;  // NVIDIA Management Library
inline constexpr std::uint32_t HwInfo           = 1u << 5;  // HWiNFO shared-memory sensor bridge
inline constexpr std::uint32_t Icmp             = 1u << 6;  // ICMP latency probe
inline constexpr std::uint32_t Win32            = 1u << 7;  // plain Win32 APIs (memory status etc.)
}  // namespace SourceFlags

namespace FrameFlags {
inline constexpr std::uint32_t Stutter          = 1u << 0;  // frame time spiked above the rolling baseline
inline constexpr std::uint32_t TargetChanged    = 1u << 1;  // first frame after switching target process
inline constexpr std::uint32_t ForegroundTarget = 1u << 2;  // target owns the foreground window
}  // namespace FrameFlags

#pragma pack(push, 8)
#if defined(_MSC_VER)
#pragma warning(push)
#pragma warning(disable : 4324)  // padding introduced by alignas(64) is intentional (cache-line isolation)
#endif

// ------------------------------------------------------------------ data blocks ------
struct FrameStats {
    std::uint32_t targetPid;              // 0 = no presenting target detected
    GraphicsApi   api;
    wchar_t       processName[kNameChars];
    std::uint64_t totalFrames;            // frames since this target was acquired
    std::uint64_t lastPresentQpc;
    float         instantFps;             // frames within the last ~500 ms
    float         averageFps;             // over the analysis window
    float         onePercentLowFps;       // 1000 / mean of the slowest 1 % frame times
    float         pointOnePercentLowFps;  // 1000 / mean of the slowest 0.1 % frame times
    float         frameTimeMs;            // most recent frame
    float         frameTimeAvgMs;
    float         frameTimeP99Ms;
    float         frameTimeP999Ms;
    float         frameTimeMinMs;
    float         frameTimeMaxMs;
    float         presentApiMs;           // mean CPU time spent inside Present() (DXGI / D3D9 only)
    float         windowSeconds;          // time span actually covered by the window
    std::uint32_t windowFrameCount;
    std::uint32_t stutterCountWindow;
    std::uint64_t stutterCountTotal;
    std::uint32_t flags;                  // FrameFlags (ForegroundTarget)
    std::uint32_t etwEventsLost;          // events + buffers lost by the ETW session
};

struct CpuCoreSample {
    float loadPct;
    float effectiveMhz;
    float tempC;
    float reserved;
};

struct CpuStats {
    wchar_t       name[kNameChars];
    std::uint32_t logicalCount;
    std::uint32_t physicalCount;
    float         totalLoadPct;
    float         maxCoreLoadPct;
    std::uint32_t maxCoreLoadIndex;
    float         avgEffectiveMhz;
    float         maxEffectiveMhz;
    float         baseMhz;
    float         packageTempC;
    float         maxCoreTempC;
    float         packagePowerW;
    std::uint32_t sources;
    CpuCoreSample cores[kMaxLogicalCpus];  // indexed by logical processor
};

struct GpuStats {
    wchar_t       name[kNameChars];
    std::uint32_t vendorId;
    std::uint32_t deviceId;
    std::uint64_t adapterLuid;            // (HighPart << 32) | LowPart
    std::uint64_t vramUsedBytes;
    std::uint64_t vramTotalBytes;
    float         coreClockMhz;
    float         memClockMhz;
    float         loadPct;
    float         memControllerLoadPct;
    float         tempC;
    float         hotspotC;
    float         memJunctionC;
    float         powerW;
    float         powerLimitW;
    float         fanRpm;
    float         fanPct;
    std::uint32_t sources;
};

struct MemoryStats {
    std::uint64_t physUsedBytes;
    std::uint64_t physTotalBytes;
    std::uint64_t commitUsedBytes;
    std::uint64_t commitLimitBytes;
    float         loadPct;
    float         pageFaultsPerSec;       // soft + hard
    float         hardFaultsPerSec;       // pages read from / written to disk
    std::uint32_t sources;
};

struct DiskStats {
    double        readBytesPerSec;
    double        writeBytesPerSec;
    float         activeTimePct;
    std::uint32_t sources;
};

struct NetworkStats {
    double        rxBytesPerSec;
    double        txBytesPerSec;
    float         pingMs;
    float         jitterMs;
    float         packetLossPct;
    std::uint32_t sources;
    wchar_t       pingTarget[kNameChars];
};

struct TelemetrySnapshot {
    std::uint64_t publishCount;
    std::uint64_t timestampQpc;
    std::int64_t  unixTimeMs;
    std::uint32_t gpuCount;
    std::uint32_t primaryGpuIndex;
    FrameStats    frame;
    CpuStats      cpu;
    GpuStats      gpus[kMaxGpus];
    MemoryStats   memory;
    DiskStats     disk;
    NetworkStats  network;
};

struct FrameRecord {
    std::uint64_t sequence;     // protocol field: index + 1 once committed (0 = being written)
    std::uint64_t presentQpc;
    std::uint32_t processId;
    float         frameTimeMs;
    float         presentApiMs;
    std::uint32_t flags;        // FrameFlags
};

// ------------------------------------------------------------------ control blocks ---
struct alignas(64) SharedHeader {
    std::uint32_t magic;
    std::uint16_t versionMajor;
    std::uint16_t versionMinor;
    std::uint32_t headerSize;
    std::uint32_t totalSize;
    std::uint32_t snapshotOffset;      // offset of SnapshotBlock::data
    std::uint32_t snapshotSize;        // sizeof(TelemetrySnapshot)
    std::uint32_t snapshotSeqOffset;   // offset of SnapshotBlock::sequence
    std::uint32_t ringHeaderOffset;    // offset of FrameRingHeader::writeIndex
    std::uint32_t ringSlotsOffset;
    std::uint32_t ringCapacity;
    std::uint32_t ringSlotSize;
    std::uint32_t writerProcessId;
    std::uint32_t writerState;         // atomic, WriterState
    std::uint32_t capabilities;        // atomic, SourceFlags
    std::int64_t  qpcFrequency;
    std::uint64_t sessionId;           // atomic, changes whenever a writer (re)initializes
    std::uint64_t heartbeat;           // atomic, incremented by every writer tick
    std::uint64_t heartbeatQpc;        // atomic
    std::uint32_t publishIntervalMs;
    std::uint32_t reserved0;
    std::uint8_t  reserved[160];
};

struct alignas(64) SnapshotBlock {
    std::uint64_t     sequence;        // seqlock counter (odd = writing)
    std::uint8_t      pad[56];
    TelemetrySnapshot data;
};

struct alignas(64) FrameRingHeader {
    std::uint64_t writeIndex;          // number of records ever pushed in this session
    std::uint8_t  pad[56];
};

struct SharedLayout {
    SharedHeader    header;
    SnapshotBlock   snapshot;
    FrameRingHeader ring;
    FrameRecord     slots[kFrameRingCapacity];
};

#if defined(_MSC_VER)
#pragma warning(pop)
#endif
#pragma pack(pop)

// ------------------------------------------------------------------ layout lock ------
// These assertions freeze the v1 binary contract. The C# mirror structs assert the
// same numbers at start-up. Changing any of them requires a major version bump.
static_assert(std::is_standard_layout_v<SharedLayout> && std::is_trivially_copyable_v<TelemetrySnapshot>);
static_assert(sizeof(FrameStats) == 224);
static_assert(sizeof(CpuCoreSample) == 16);
static_assert(sizeof(CpuStats) == 2224);
static_assert(sizeof(GpuStats) == 208);
static_assert(sizeof(MemoryStats) == 48);
static_assert(sizeof(DiskStats) == 24);
static_assert(sizeof(NetworkStats) == 160);
static_assert(sizeof(TelemetrySnapshot) == 3544);
static_assert(sizeof(FrameRecord) == 32);
static_assert(sizeof(SharedHeader) == 256);
static_assert(sizeof(SnapshotBlock) == 3648);
static_assert(sizeof(FrameRingHeader) == 64);
static_assert(offsetof(SharedLayout, snapshot) == 256);
static_assert(offsetof(SharedLayout, ring) == 3904);
static_assert(offsetof(SharedLayout, slots) == 3968);
static_assert(sizeof(SharedLayout) == 135040);
static_assert(offsetof(TelemetrySnapshot, frame) == 32);
static_assert(offsetof(TelemetrySnapshot, cpu) == 256);
static_assert(offsetof(TelemetrySnapshot, gpus) == 2480);
static_assert(offsetof(TelemetrySnapshot, memory) == 3312);
static_assert(offsetof(TelemetrySnapshot, disk) == 3360);
static_assert(offsetof(TelemetrySnapshot, network) == 3384);

// ------------------------------------------------------------------ protocols --------
namespace detail {
// Readers map the section read-only; atomic loads of naturally aligned 64-bit values are
// plain loads on x64/ARM64, so viewing them through atomic_ref is safe on such pages.
inline std::uint64_t LoadAcquire(const std::uint64_t& v) noexcept {
    return std::atomic_ref<std::uint64_t>(const_cast<std::uint64_t&>(v)).load(std::memory_order_acquire);
}
inline std::uint64_t LoadRelaxed(const std::uint64_t& v) noexcept {
    return std::atomic_ref<std::uint64_t>(const_cast<std::uint64_t&>(v)).load(std::memory_order_relaxed);
}
inline std::uint32_t LoadAcquire32(const std::uint32_t& v) noexcept {
    return std::atomic_ref<std::uint32_t>(const_cast<std::uint32_t&>(v)).load(std::memory_order_acquire);
}
}  // namespace detail

// Writer side of the snapshot seqlock. Wait-free; must only be called by the single writer.
inline void SeqlockPublish(SnapshotBlock& block, const TelemetrySnapshot& snapshot) noexcept {
    std::atomic_ref<std::uint64_t> seq(block.sequence);
    const std::uint64_t start = seq.load(std::memory_order_relaxed) & ~std::uint64_t{1};
    seq.store(start + 1, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    std::memcpy(&block.data, &snapshot, sizeof(TelemetrySnapshot));
    seq.store(start + 2, std::memory_order_release);
}

// Reader side of the snapshot seqlock. Returns false if no snapshot was published yet or
// the writer was mid-update (caller retries).
inline bool SeqlockTryRead(const SnapshotBlock& block, TelemetrySnapshot& out) noexcept {
    const std::uint64_t s1 = detail::LoadAcquire(block.sequence);
    if (s1 == 0 || (s1 & 1u) != 0) {
        return false;
    }
    std::memcpy(&out, &block.data, sizeof(TelemetrySnapshot));
    std::atomic_thread_fence(std::memory_order_acquire);
    return detail::LoadRelaxed(block.sequence) == s1;
}

// Writer side of the frame ring. Wait-free; overwrites the oldest record when full.
inline void RingPush(FrameRingHeader& ring, FrameRecord* slots, const FrameRecord& record) noexcept {
    std::atomic_ref<std::uint64_t> writeIndex(ring.writeIndex);
    const std::uint64_t index = writeIndex.load(std::memory_order_relaxed);
    FrameRecord& slot = slots[index & (kFrameRingCapacity - 1)];
    std::atomic_ref<std::uint64_t> slotSeq(slot.sequence);
    slotSeq.store(0, std::memory_order_relaxed);
    std::atomic_thread_fence(std::memory_order_release);
    slot.presentQpc   = record.presentQpc;
    slot.processId    = record.processId;
    slot.frameTimeMs  = record.frameTimeMs;
    slot.presentApiMs = record.presentApiMs;
    slot.flags        = record.flags;
    slotSeq.store(index + 1, std::memory_order_release);
    writeIndex.store(index + 1, std::memory_order_release);
}

// Reader side of the frame ring: copies record `index` if it is still intact.
inline bool RingTryRead(const FrameRecord* slots, std::uint64_t index, FrameRecord& out) noexcept {
    const FrameRecord& slot = slots[index & (kFrameRingCapacity - 1)];
    const std::uint64_t expected = index + 1;
    if (detail::LoadAcquire(slot.sequence) != expected) {
        return false;
    }
    std::memcpy(&out, &slot, sizeof(FrameRecord));
    std::atomic_thread_fence(std::memory_order_acquire);
    return detail::LoadRelaxed(slot.sequence) == expected;
}

inline std::uint64_t RingWriteIndex(const FrameRingHeader& ring) noexcept {
    return detail::LoadAcquire(ring.writeIndex);
}

}  // namespace zelora::ipc
