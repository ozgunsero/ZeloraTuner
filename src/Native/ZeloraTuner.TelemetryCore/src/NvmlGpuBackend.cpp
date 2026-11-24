#include "Zelora/Telemetry/NvmlGpuBackend.h"

#include <array>
#include <cstring>

namespace zelora::telemetry {
namespace {

constexpr int kNvmlSuccess = 0;
constexpr int kTemperatureGpu = 0;   // NVML_TEMPERATURE_GPU
constexpr int kClockGraphics = 0;    // NVML_CLOCK_GRAPHICS
constexpr int kClockMemory = 2;      // NVML_CLOCK_MEM

// nvmlPciInfo_t (v3): busIdLegacy[16], domain, bus, device, pciDeviceId, pciSubSystemId, busId[32].
// Read into an oversized buffer so a future struct growth can never overflow it.
constexpr std::size_t kPciDeviceIdOffset = 16 + 3 * sizeof(unsigned int);
constexpr std::size_t kPciSubSystemOffset = kPciDeviceIdOffset + sizeof(unsigned int);

HMODULE LoadNvml() {
    if (HMODULE m = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
        return m;
    }
    wchar_t programFiles[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"ProgramW6432", programFiles, MAX_PATH);
    if (n == 0 || n >= MAX_PATH) {
        return nullptr;
    }
    std::wstring path = programFiles;
    path += L"\\NVIDIA Corporation\\NVSMI\\nvml.dll";
    return LoadLibraryExW(path.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
}

}  // namespace

NvmlGpuBackend::~NvmlGpuBackend() { Shutdown(); }

template <typename Fn>
bool NvmlGpuBackend::Resolve(Fn& fn, const char* name) noexcept {
    fn = reinterpret_cast<Fn>(reinterpret_cast<void*>(GetProcAddress(module_, name)));
    return fn != nullptr;
}

bool NvmlGpuBackend::Initialize() {
    if (initialized_) {
        return true;
    }
    module_ = LoadNvml();
    if (module_ == nullptr) {
        return false;
    }
    const bool required = Resolve(init_, "nvmlInit_v2") && Resolve(shutdown_, "nvmlShutdown") &&
                          Resolve(getCount_, "nvmlDeviceGetCount_v2") &&
                          Resolve(getHandle_, "nvmlDeviceGetHandleByIndex_v2") && Resolve(getName_, "nvmlDeviceGetName");
    if (!required || init_() != kNvmlSuccess) {
        FreeLibrary(module_);
        module_ = nullptr;
        return false;
    }
    // Optional entry points: missing ones simply leave their metric NaN.
    Resolve(getPciInfo_, "nvmlDeviceGetPciInfo_v3");
    Resolve(getTemperature_, "nvmlDeviceGetTemperature");
    Resolve(getClockInfo_, "nvmlDeviceGetClockInfo");
    Resolve(getUtilization_, "nvmlDeviceGetUtilizationRates");
    Resolve(getMemoryInfo_, "nvmlDeviceGetMemoryInfo");
    Resolve(getPowerUsage_, "nvmlDeviceGetPowerUsage");
    Resolve(getPowerLimit_, "nvmlDeviceGetEnforcedPowerLimit");
    Resolve(getFanSpeed_, "nvmlDeviceGetFanSpeed");

    unsigned int count = 0;
    if (getCount_(&count) != kNvmlSuccess) {
        count = 0;
    }
    for (unsigned int i = 0; i < count && i < ipc::kMaxGpus * 2; ++i) {
        NvmlDevice device = nullptr;
        if (getHandle_(i, &device) != kNvmlSuccess) {
            continue;
        }
        DeviceIdentity id;
        std::array<char, 96> name{};
        if (getName_(device, name.data(), static_cast<unsigned int>(name.size())) == kNvmlSuccess) {
            id.name = Utf8ToWide(name.data());
        }
        if (getPciInfo_ != nullptr) {
            alignas(8) std::array<std::uint8_t, 256> pci{};
            if (getPciInfo_(device, pci.data()) == kNvmlSuccess) {
                unsigned int pciDeviceId = 0;
                unsigned int subSystem = 0;
                std::memcpy(&pciDeviceId, pci.data() + kPciDeviceIdOffset, sizeof(pciDeviceId));
                std::memcpy(&subSystem, pci.data() + kPciSubSystemOffset, sizeof(subSystem));
                id.vendorId = pciDeviceId & 0xFFFFu;
                id.deviceId = pciDeviceId >> 16;
                id.subSystemId = subSystem;
            }
        }
        devices_.push_back(device);
        identities_.push_back(std::move(id));
    }
    initialized_ = true;
    return true;
}

void NvmlGpuBackend::Shutdown() noexcept {
    if (initialized_ && shutdown_ != nullptr) {
        shutdown_();
    }
    initialized_ = false;
    devices_.clear();
    identities_.clear();
    if (module_ != nullptr) {
        FreeLibrary(module_);
        module_ = nullptr;
    }
}

bool NvmlGpuBackend::Sample(std::size_t deviceIndex, ipc::GpuStats& gpu) const {
    if (!initialized_ || deviceIndex >= devices_.size()) {
        return false;
    }
    NvmlDevice device = devices_[deviceIndex];
    unsigned int v = 0;
    bool any = false;
    if (getClockInfo_ != nullptr && getClockInfo_(device, kClockGraphics, &v) == kNvmlSuccess) {
        gpu.coreClockMhz = static_cast<float>(v);
        any = true;
    }
    if (getClockInfo_ != nullptr && getClockInfo_(device, kClockMemory, &v) == kNvmlSuccess) {
        gpu.memClockMhz = static_cast<float>(v);
        any = true;
    }
    NvmlUtilization util{};
    if (getUtilization_ != nullptr && getUtilization_(device, &util) == kNvmlSuccess) {
        gpu.loadPct = static_cast<float>(util.gpu);
        gpu.memControllerLoadPct = static_cast<float>(util.memory);
        any = true;
    }
    if (getTemperature_ != nullptr && getTemperature_(device, kTemperatureGpu, &v) == kNvmlSuccess) {
        gpu.tempC = static_cast<float>(v);
        any = true;
    }
    if (getPowerUsage_ != nullptr && getPowerUsage_(device, &v) == kNvmlSuccess) {
        gpu.powerW = static_cast<float>(v) / 1000.0f;
        any = true;
    }
    if (getPowerLimit_ != nullptr && getPowerLimit_(device, &v) == kNvmlSuccess) {
        gpu.powerLimitW = static_cast<float>(v) / 1000.0f;
    }
    if (getFanSpeed_ != nullptr && getFanSpeed_(device, &v) == kNvmlSuccess) {
        gpu.fanPct = static_cast<float>(v);
    }
    NvmlMemory memory{};
    if (gpu.vramUsedBytes == 0 && getMemoryInfo_ != nullptr && getMemoryInfo_(device, &memory) == kNvmlSuccess) {
        gpu.vramUsedBytes = memory.used;
        if (gpu.vramTotalBytes == 0) {
            gpu.vramTotalBytes = memory.total;
        }
    }
    if (any) {
        gpu.sources |= ipc::SourceFlags::Nvml;
    }
    return any;
}

}  // namespace zelora::telemetry
