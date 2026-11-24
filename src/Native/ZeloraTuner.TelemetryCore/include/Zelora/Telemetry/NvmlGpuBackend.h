#pragma once

#include "Zelora/Telemetry/Win32Util.h"

#include <ZeloraSharedMemory.h>

#include <cstdint>
#include <string>
#include <vector>

namespace zelora::telemetry {

// NVIDIA back-end over NVML (nvml.dll, installed with every NVIDIA driver).
// Loaded dynamically from System32 / NVSMI only: no SDK or import library needed,
// and no DLL search-order exposure. Supplies clocks, load, temperature, power,
// power limit and fan duty for each NVIDIA adapter.
class NvmlGpuBackend {
public:
    struct DeviceIdentity {
        std::uint32_t vendorId = 0;
        std::uint32_t deviceId = 0;
        std::uint32_t subSystemId = 0;
        std::wstring name;
    };

    NvmlGpuBackend() = default;
    ~NvmlGpuBackend();
    NvmlGpuBackend(const NvmlGpuBackend&) = delete;
    NvmlGpuBackend& operator=(const NvmlGpuBackend&) = delete;

    bool Initialize();
    void Shutdown() noexcept;
    bool IsAvailable() const noexcept { return initialized_; }

    const std::vector<DeviceIdentity>& Devices() const noexcept { return identities_; }

    // Fills the NVML-backed fields of `gpu` (others untouched). Returns false on failure.
    bool Sample(std::size_t deviceIndex, ipc::GpuStats& gpu) const;

private:
    using NvmlReturn = int;
    using NvmlDevice = void*;
    struct NvmlUtilization { unsigned int gpu; unsigned int memory; };
    struct NvmlMemory { unsigned long long total; unsigned long long free; unsigned long long used; };

    using FnInit = NvmlReturn (*)();
    using FnShutdown = NvmlReturn (*)();
    using FnGetCount = NvmlReturn (*)(unsigned int*);
    using FnGetHandle = NvmlReturn (*)(unsigned int, NvmlDevice*);
    using FnGetName = NvmlReturn (*)(NvmlDevice, char*, unsigned int);
    using FnGetPciInfo = NvmlReturn (*)(NvmlDevice, void*);
    using FnGetTemperature = NvmlReturn (*)(NvmlDevice, int, unsigned int*);
    using FnGetClockInfo = NvmlReturn (*)(NvmlDevice, int, unsigned int*);
    using FnGetUtilization = NvmlReturn (*)(NvmlDevice, NvmlUtilization*);
    using FnGetMemoryInfo = NvmlReturn (*)(NvmlDevice, NvmlMemory*);
    using FnGetUInt = NvmlReturn (*)(NvmlDevice, unsigned int*);

    template <typename Fn>
    bool Resolve(Fn& fn, const char* name) noexcept;

    HMODULE module_ = nullptr;
    bool initialized_ = false;
    FnInit init_ = nullptr;
    FnShutdown shutdown_ = nullptr;
    FnGetCount getCount_ = nullptr;
    FnGetHandle getHandle_ = nullptr;
    FnGetName getName_ = nullptr;
    FnGetPciInfo getPciInfo_ = nullptr;
    FnGetTemperature getTemperature_ = nullptr;
    FnGetClockInfo getClockInfo_ = nullptr;
    FnGetUtilization getUtilization_ = nullptr;
    FnGetMemoryInfo getMemoryInfo_ = nullptr;
    FnGetUInt getPowerUsage_ = nullptr;
    FnGetUInt getPowerLimit_ = nullptr;
    FnGetUInt getFanSpeed_ = nullptr;

    std::vector<NvmlDevice> devices_;
    std::vector<DeviceIdentity> identities_;
};

}  // namespace zelora::telemetry
