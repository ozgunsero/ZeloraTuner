#include "Zelora/Telemetry/Sensors.h"

#include <dxgi1_6.h>
#include <wrl/client.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace zelora::telemetry {
namespace {

using Microsoft::WRL::ComPtr;

constexpr std::uint32_t kVendorNvidia = 0x10DE;
constexpr std::uint32_t kVendorMicrosoft = 0x1414;

std::uint64_t LuidToU64(const LUID& luid) noexcept {
    return (static_cast<std::uint64_t>(static_cast<std::uint32_t>(luid.HighPart)) << 32) | luid.LowPart;
}

// Parses "...luid_0xHHHHHHHH_0xLLLLLLLL_phys_N..." -> LUID as u64.
bool ParseLuid(std::wstring_view instance, std::uint64_t& luid) noexcept {
    const std::size_t pos = instance.find(L"luid_0x");
    if (pos == std::wstring_view::npos) {
        return false;
    }
    std::uint64_t high = 0;
    std::uint64_t low = 0;
    std::size_t i = pos + 7;
    auto hex = [&](std::uint64_t& v) {
        std::size_t digits = 0;
        while (i < instance.size() && std::iswxdigit(instance[i])) {
            const wchar_t c = instance[i];
            v = v * 16 + static_cast<std::uint64_t>(c <= L'9' ? c - L'0' : (std::towlower(c) - L'a' + 10));
            ++i;
            ++digits;
        }
        return digits > 0;
    };
    if (!hex(high)) {
        return false;
    }
    if (instance.substr(i, 3) != L"_0x") {
        return false;
    }
    i += 3;
    if (!hex(low)) {
        return false;
    }
    luid = (high << 32) | (low & 0xFFFFFFFFull);
    return true;
}

// Engine identity inside the adapter: "phys_<p>_eng_<e>" -> (p << 16) | e.
std::uint32_t ParseEngineKey(std::wstring_view instance) noexcept {
    auto number = [&](std::wstring_view tag) -> std::uint32_t {
        const std::size_t pos = instance.find(tag);
        if (pos == std::wstring_view::npos) {
            return 0;
        }
        std::uint32_t v = 0;
        for (std::size_t i = pos + tag.size(); i < instance.size() && instance[i] >= L'0' && instance[i] <= L'9'; ++i) {
            v = v * 10 + static_cast<std::uint32_t>(instance[i] - L'0');
        }
        return v;
    };
    return (number(L"phys_") << 16) | (number(L"_eng_") & 0xFFFFu);
}

}  // namespace

bool GpuSensor::Initialize(PdhSession& pdh, NvmlGpuBackend* nvml) {
    nvml_ = nvml;
    adapters_.clear();

    ComPtr<IDXGIFactory1> factory;
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) {
        return false;
    }
    ComPtr<IDXGIFactory6> factory6;
    factory.As(&factory6);

    for (UINT i = 0; adapters_.size() < ipc::kMaxGpus; ++i) {
        ComPtr<IDXGIAdapter1> adapter;
        const HRESULT hr = factory6 ? factory6->EnumAdapterByGpuPreference(i, DXGI_GPU_PREFERENCE_HIGH_PERFORMANCE, IID_PPV_ARGS(&adapter))
                                    : factory->EnumAdapters1(i, &adapter);
        if (hr == DXGI_ERROR_NOT_FOUND || FAILED(hr)) {
            break;
        }
        DXGI_ADAPTER_DESC1 desc{};
        if (FAILED(adapter->GetDesc1(&desc)) || (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0 ||
            desc.VendorId == kVendorMicrosoft) {
            continue;
        }
        const std::uint64_t luid = LuidToU64(desc.AdapterLuid);
        if (std::any_of(adapters_.begin(), adapters_.end(), [&](const Adapter& a) { return a.luid == luid; })) {
            continue;
        }
        Adapter a;
        a.name = desc.Description;
        a.narrowName = WideToUtf8(a.name);
        a.vendorId = desc.VendorId;
        a.deviceId = desc.DeviceId;
        a.subSystemId = desc.SubSysId;
        a.luid = luid;
        a.dedicatedBytes = desc.DedicatedVideoMemory;
        adapters_.push_back(std::move(a));
    }

    // Pair NVML devices with DXGI adapters: PCI vendor/device/subsystem first, then name.
    if (nvml_ != nullptr && nvml_->IsAvailable()) {
        const auto& devices = nvml_->Devices();
        std::vector<bool> used(devices.size(), false);
        for (Adapter& a : adapters_) {
            if (a.vendorId != kVendorNvidia) {
                continue;
            }
            for (std::size_t d = 0; d < devices.size() && a.nvmlIndex < 0; ++d) {
                if (!used[d] && devices[d].deviceId == a.deviceId &&
                    (devices[d].subSystemId == 0 || devices[d].subSystemId == a.subSystemId)) {
                    a.nvmlIndex = static_cast<int>(d);
                    used[d] = true;
                }
            }
            for (std::size_t d = 0; d < devices.size() && a.nvmlIndex < 0; ++d) {
                if (!used[d] && EqualsIgnoreCase(devices[d].name, a.name)) {
                    a.nvmlIndex = static_cast<int>(d);
                    used[d] = true;
                }
            }
        }
    }

    dedicatedUsage_ = pdh.Add(L"\\GPU Adapter Memory(*)\\Dedicated Usage");
    // "GPU Engine" has one instance per process x engine: only pay for it when some
    // adapter has no vendor library providing its load.
    const bool needEngineCounter = std::any_of(adapters_.begin(), adapters_.end(), [](const Adapter& a) { return a.nvmlIndex < 0; });
    if (needEngineCounter) {
        engineUtilization_ = pdh.Add(L"\\GPU Engine(*)\\Utilization Percentage");
        engineScratch_.reserve(256);
    }
    return !adapters_.empty();
}

void GpuSensor::Update(PdhSession& pdh, const HwInfoBridge& hwinfo, ipc::GpuStats (&out)[ipc::kMaxGpus], std::uint32_t& count) {
    count = static_cast<std::uint32_t>(adapters_.size());
    for (std::size_t i = 0; i < ipc::kMaxGpus; ++i) {
        ipc::GpuStats& g = out[i];
        g = ipc::GpuStats{};
        g.coreClockMhz = g.memClockMhz = g.loadPct = g.memControllerLoadPct = kNaN;
        g.tempC = g.hotspotC = g.memJunctionC = g.powerW = g.powerLimitW = g.fanRpm = g.fanPct = kNaN;
        if (i >= adapters_.size()) {
            continue;
        }
        const Adapter& a = adapters_[i];
        CopyName(g.name, a.name);
        g.vendorId = a.vendorId;
        g.deviceId = a.deviceId;
        g.adapterLuid = a.luid;
        g.vramTotalBytes = a.dedicatedBytes;
        g.sources = ipc::SourceFlags::Dxgi;
    }

    // System-wide dedicated VRAM usage per adapter (sums all "phys_N" of a linked adapter).
    pdh.ForEachInstance(dedicatedUsage_, [&](std::wstring_view instance, double value) {
        std::uint64_t luid = 0;
        if (!ParseLuid(instance, luid)) {
            return;
        }
        for (std::size_t i = 0; i < adapters_.size(); ++i) {
            if (adapters_[i].luid == luid) {
                out[i].vramUsedBytes += static_cast<std::uint64_t>(value);
                out[i].sources |= ipc::SourceFlags::Pdh;
            }
        }
    });

    // Vendor-neutral load: per engine, sum every process; adapter load = busiest engine.
    if (engineUtilization_ != nullptr) {
        engineScratch_.clear();
        pdh.ForEachInstance(engineUtilization_, [&](std::wstring_view instance, double value) {
            std::uint64_t luid = 0;
            if (!ParseLuid(instance, luid)) {
                return;
            }
            const std::uint32_t key = ParseEngineKey(instance);
            for (EngineLoad& e : engineScratch_) {
                if (e.luid == luid && e.engineKey == key) {
                    e.load += value;
                    return;
                }
            }
            engineScratch_.push_back(EngineLoad{luid, key, value});
        });
        for (std::size_t i = 0; i < adapters_.size(); ++i) {
            if (adapters_[i].nvmlIndex >= 0) {
                continue;
            }
            double busiest = -1.0;
            for (const EngineLoad& e : engineScratch_) {
                if (e.luid == adapters_[i].luid) {
                    busiest = std::max(busiest, e.load);
                }
            }
            if (busiest >= 0.0) {
                out[i].loadPct = static_cast<float>(std::min(busiest, 100.0));
                out[i].sources |= ipc::SourceFlags::Pdh;
            }
        }
    }

    for (std::size_t i = 0; i < adapters_.size(); ++i) {
        const Adapter& a = adapters_[i];
        ipc::GpuStats& g = out[i];
        if (a.nvmlIndex >= 0 && nvml_ != nullptr) {
            nvml_->Sample(static_cast<std::size_t>(a.nvmlIndex), g);
        }
        if (!hwinfo.IsActive()) {
            continue;
        }
        // HWiNFO GPU sensors are named "GPU [#n]: <adapter name>: ..."; match on the adapter name.
        std::string_view filter = a.narrowName;
        using T = HwInfoBridge::ReadingType;
        if (std::isnan(hwinfo.Find(T::Temp, {"GPU Temperature"}, filter)) && adapters_.size() == 1) {
            filter = "GPU";
        }
        auto fill = [&](float& field, double value) {
            if (std::isnan(field) && std::isfinite(value)) {
                field = static_cast<float>(value);
                g.sources |= ipc::SourceFlags::HwInfo;
            }
        };
        fill(g.tempC, hwinfo.Find(T::Temp, {"GPU Temperature"}, filter));
        fill(g.hotspotC, hwinfo.Find(T::Temp, {"GPU Hot Spot Temperature", "GPU Hotspot Temperature", "GPU Temperature (Hot Spot)"}, filter));
        fill(g.memJunctionC, hwinfo.Find(T::Temp, {"GPU Memory Junction Temperature", "GPU Memory Temperature"}, filter));
        fill(g.fanRpm, hwinfo.FindPrefix(T::Fan, "GPU Fan", filter));
        fill(g.powerW, hwinfo.Find(T::Power, {"GPU Power", "Total Board Power (TBP)", "Total Graphics Power (TGP)", "GPU ASIC Power"}, filter));
        fill(g.coreClockMhz, hwinfo.Find(T::Clock, {"GPU Clock"}, filter));
        fill(g.memClockMhz, hwinfo.Find(T::Clock, {"GPU Memory Clock"}, filter));
        fill(g.loadPct, hwinfo.Find(T::Usage, {"GPU Core Load", "GPU Utilization"}, filter));
        fill(g.memControllerLoadPct, hwinfo.Find(T::Usage, {"GPU Memory Controller Load"}, filter));
    }
}

}  // namespace zelora::telemetry
