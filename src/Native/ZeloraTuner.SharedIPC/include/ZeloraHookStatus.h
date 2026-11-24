// =====================================================================================
//  Zelora Tuner - in-game render hook status contract (v1.0)
//  One small mapping per hooked game process:  Local\ZeloraTuner_Hook_<pid>
//  Writer : ZeloraTuner.RenderHook.dll inside the game (DX11 / DX12 hook or Vulkan layer).
//  Readers: DesktopHub (status UI), external overlay (hides itself while the in-game overlay
//           draws for the same process), tests.
//  Fields are informational; `heartbeatQpc` / `state` are written atomically, the rest may be
//  observed mid-update (readers never act on a torn value beyond one refresh).
//  Unload request: the hub signals the named event Local\ZeloraTuner_HookUnload_<pid>.
// =====================================================================================
#pragma once

#include <windows.h>

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cwchar>

namespace zelora::ipc {

inline constexpr wchar_t kHookStatusPrefix[] = L"Local\\ZeloraTuner_Hook_";
inline constexpr wchar_t kHookUnloadPrefix[] = L"Local\\ZeloraTuner_HookUnload_";
inline constexpr std::uint32_t kHookMagic = 0x4B4F4F48u;  // "HOOK"
inline constexpr std::uint16_t kHookVersionMajor = 1;
inline constexpr std::uint16_t kHookVersionMinor = 0;

enum class HookApi : std::uint32_t {
    None = 0,
    D3D11 = 1,
    D3D12 = 2,
    Vulkan = 3,
};

enum class HookState : std::uint32_t {
    Loading = 0,    // DLL loaded, hooks being installed
    Waiting = 1,    // hooks installed, no frame presented yet
    Drawing = 2,    // overlay is drawn into the game's frames
    Hidden = 3,     // presenting, overlay hidden (hotkey / profile / empty layout)
    Failed = 4,     // hook could not be installed or the backend failed; message explains
    Unloading = 5,  // unload requested, hooks removed
};

#pragma pack(push, 8)
struct HookStatus {
    std::uint32_t magic;
    std::uint16_t versionMajor;
    std::uint16_t versionMinor;
    std::uint32_t processId;
    std::uint32_t api;             // HookApi
    std::uint32_t state;           // HookState (atomic)
    std::int32_t  lastError;       // HRESULT / VkResult of the last failure
    std::uint32_t width;           // back buffer size
    std::uint32_t height;
    std::uint32_t format;          // DXGI_FORMAT or VkFormat
    std::uint32_t reserved0;
    std::uint64_t presents;        // frames presented by the game since load
    std::uint64_t overlayFrames;   // frames the overlay was drawn into
    std::uint64_t heartbeatQpc;    // atomic, updated on every present (and every second when idle)
    std::int64_t  qpcFrequency;
    float         drawCpuUsAvg;    // mean CPU cost of the overlay per frame (microseconds)
    float         gameFps;         // in-process present rate (1 s window)
    wchar_t       message[96];     // last error / mode description (NUL-terminated)
};
#pragma pack(pop)

static_assert(sizeof(HookStatus) == 272, "HookStatus layout is part of the hub contract.");
static_assert(offsetof(HookStatus, presents) == 40, "HookStatus layout is part of the hub contract.");
static_assert(offsetof(HookStatus, message) == 80, "HookStatus layout is part of the hub contract.");

// "Local\ZeloraTuner_Hook_<pid>" into `out` (capacity >= 64).
inline void HookObjectName(const wchar_t* prefix, std::uint32_t pid, wchar_t* out, std::size_t capacity) noexcept {
    std::swprintf(out, capacity, L"%ls%u", prefix, pid);
}

// Read-only view of one process' hook status (keeps the mapping open while the pid is unchanged).
class HookStatusProbe {
public:
    HookStatusProbe() = default;
    ~HookStatusProbe() { Close(); }
    HookStatusProbe(const HookStatusProbe&) = delete;
    HookStatusProbe& operator=(const HookStatusProbe&) = delete;

    // True when the in-game overlay of `pid` drew a frame within `maxAgeMs`.
    bool IsDrawing(std::uint32_t pid, std::uint32_t maxAgeMs) noexcept {
        const HookStatus* s = View(pid);
        if (s == nullptr) {
            return false;
        }
        const auto state = std::atomic_ref<std::uint32_t>(const_cast<std::uint32_t&>(s->state)).load(std::memory_order_acquire);
        const auto beat = std::atomic_ref<std::uint64_t>(const_cast<std::uint64_t&>(s->heartbeatQpc)).load(std::memory_order_acquire);
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const std::int64_t freq = s->qpcFrequency > 0 ? s->qpcFrequency : 1;
        const auto ageMs = static_cast<std::uint64_t>((now.QuadPart - static_cast<std::int64_t>(beat)) * 1000 / freq);
        return state == static_cast<std::uint32_t>(HookState::Drawing) && ageMs <= maxAgeMs;
    }

    // Mapped status for `pid` or nullptr (no hook in that process). Re-opening is rate limited.
    const HookStatus* View(std::uint32_t pid) noexcept {
        if (pid == 0) {
            return nullptr;
        }
        if (pid != pid_) {
            Close();
            pid_ = pid;
            nextTryMs_ = 0;
        }
        if (view_ == nullptr) {
            const std::uint64_t now = GetTickCount64();
            if (now < nextTryMs_) {
                return nullptr;
            }
            nextTryMs_ = now + 500;
            wchar_t name[64];
            HookObjectName(kHookStatusPrefix, pid, name, 64);
            mapping_ = OpenFileMappingW(FILE_MAP_READ, FALSE, name);
            if (mapping_ == nullptr) {
                return nullptr;
            }
            view_ = static_cast<const HookStatus*>(MapViewOfFile(mapping_, FILE_MAP_READ, 0, 0, sizeof(HookStatus)));
            if (view_ == nullptr || view_->magic != kHookMagic || view_->versionMajor != kHookVersionMajor) {
                Close();
                pid_ = pid;
                return nullptr;
            }
        }
        return view_;
    }

    void Close() noexcept {
        if (view_ != nullptr) {
            UnmapViewOfFile(view_);
            view_ = nullptr;
        }
        if (mapping_ != nullptr) {
            CloseHandle(mapping_);
            mapping_ = nullptr;
        }
        pid_ = 0;
    }

private:
    HANDLE mapping_ = nullptr;
    const HookStatus* view_ = nullptr;
    std::uint32_t pid_ = 0;
    std::uint64_t nextTryMs_ = 0;
};

}  // namespace zelora::ipc
