#include "Zelora/Telemetry/Sensors.h"

#include <powerbase.h>

#include <algorithm>
#include <cmath>
#include <cwchar>

namespace zelora::telemetry {
namespace {

// winnt.h does not declare this structure; layout documented for CallNtPowerInformation.
struct ProcessorPowerInformation {
    ULONG Number;
    ULONG MaxMhz;
    ULONG CurrentMhz;
    ULONG MhzLimit;
    ULONG MaxIdleState;
    ULONG CurrentIdleState;
};

std::wstring ReadProcessorName() {
    wchar_t buffer[128]{};
    DWORD bytes = sizeof(buffer);
    if (RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"ProcessorNameString",
                     RRF_RT_REG_SZ, nullptr, buffer, &bytes) != ERROR_SUCCESS) {
        return L"CPU";
    }
    std::wstring name(buffer);
    const auto first = name.find_first_not_of(L' ');
    const auto last = name.find_last_not_of(L' ');
    return first == std::wstring::npos ? L"CPU" : name.substr(first, last - first + 1);
}

}  // namespace

bool CpuSensor::Initialize(PdhSession& pdh) {
    name_ = ReadProcessorName();

    const WORD groups = GetActiveProcessorGroupCount();
    std::uint32_t total = 0;
    groupOffsets_.clear();
    for (WORD g = 0; g < groups; ++g) {
        groupOffsets_.push_back(total);
        total += GetActiveProcessorCount(g);
    }
    logicalCount_ = std::min<std::uint32_t>(total, ipc::kMaxLogicalCpus);
    logicalToCore_.assign(ipc::kMaxLogicalCpus, UINT32_MAX);

    DWORD length = 0;
    GetLogicalProcessorInformationEx(RelationProcessorCore, nullptr, &length);
    std::vector<std::uint8_t> buffer(length);
    physicalCount_ = 0;
    if (length > 0 && GetLogicalProcessorInformationEx(
                          RelationProcessorCore, reinterpret_cast<PSYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX>(buffer.data()), &length)) {
        for (DWORD offset = 0; offset < length;) {
            const auto* info = reinterpret_cast<const SYSTEM_LOGICAL_PROCESSOR_INFORMATION_EX*>(buffer.data() + offset);
            for (WORD gm = 0; gm < info->Processor.GroupCount; ++gm) {
                const GROUP_AFFINITY& affinity = info->Processor.GroupMask[gm];
                if (affinity.Group >= groupOffsets_.size()) {
                    continue;
                }
                for (unsigned bit = 0; bit < 64; ++bit) {
                    if ((affinity.Mask >> bit) & 1ull) {
                        const std::uint32_t logical = groupOffsets_[affinity.Group] + bit;
                        if (logical < ipc::kMaxLogicalCpus) {
                            logicalToCore_[logical] = physicalCount_;
                        }
                    }
                }
            }
            ++physicalCount_;
            offset += info->Size;
        }
    }

    nominalMhz_.assign(ipc::kMaxLogicalCpus, kNaN);
    std::vector<ProcessorPowerInformation> power(total > 0 ? total : 1);
    if (CallNtPowerInformation(ProcessorInformation, nullptr, 0, power.data(),
                               static_cast<ULONG>(power.size() * sizeof(ProcessorPowerInformation))) == 0) {
        for (std::size_t i = 0; i < power.size() && i < ipc::kMaxLogicalCpus; ++i) {
            nominalMhz_[i] = power[i].MaxMhz > 0 ? static_cast<float>(power[i].MaxMhz) : kNaN;
        }
    }

    utility_ = pdh.Add(L"\\Processor Information(*)\\% Processor Utility");
    if (utility_ == nullptr) {
        utility_ = pdh.Add(L"\\Processor Information(*)\\% Processor Time");  // pre-Windows 8 fallback
    }
    performance_ = pdh.Add(L"\\Processor Information(*)\\% Processor Performance");
    return utility_ != nullptr;
}

std::uint32_t CpuSensor::LogicalIndex(std::wstring_view instance) const noexcept {
    // Instances are "<group>,<number>", plus "<group>,_Total" and "_Total".
    const std::size_t comma = instance.find(L',');
    if (comma == std::wstring_view::npos || comma + 1 >= instance.size() || instance[comma + 1] == L'_') {
        return UINT32_MAX;
    }
    std::uint32_t group = 0;
    std::uint32_t number = 0;
    for (std::size_t i = 0; i < comma; ++i) {
        if (instance[i] < L'0' || instance[i] > L'9') return UINT32_MAX;
        group = group * 10 + static_cast<std::uint32_t>(instance[i] - L'0');
    }
    for (std::size_t i = comma + 1; i < instance.size(); ++i) {
        if (instance[i] < L'0' || instance[i] > L'9') return UINT32_MAX;
        number = number * 10 + static_cast<std::uint32_t>(instance[i] - L'0');
    }
    if (group >= groupOffsets_.size()) {
        return UINT32_MAX;
    }
    const std::uint32_t index = groupOffsets_[group] + number;
    return index < logicalCount_ ? index : UINT32_MAX;
}

void CpuSensor::Update(PdhSession& pdh, const HwInfoBridge& hwinfo, ipc::CpuStats& out) {
    CopyName(out.name, name_);
    out.logicalCount = logicalCount_;
    out.physicalCount = physicalCount_;
    out.totalLoadPct = out.maxCoreLoadPct = kNaN;
    out.avgEffectiveMhz = out.maxEffectiveMhz = out.baseMhz = kNaN;
    out.packageTempC = out.maxCoreTempC = out.packagePowerW = kNaN;
    out.maxCoreLoadIndex = 0;
    out.sources = 0;
    for (ipc::CpuCoreSample& core : out.cores) {
        core = ipc::CpuCoreSample{kNaN, kNaN, kNaN, 0.0f};
    }

    bool pdhData = false;
    pdh.ForEachInstance(utility_, [&](std::wstring_view instance, double value) {
        const float v = static_cast<float>(std::clamp(value, 0.0, 100.0));
        if (instance == L"_Total") {
            out.totalLoadPct = v;
            pdhData = true;
            return;
        }
        if (const std::uint32_t i = LogicalIndex(instance); i != UINT32_MAX) {
            out.cores[i].loadPct = v;
            pdhData = true;
        }
    });
    pdh.ForEachInstance(performance_, [&](std::wstring_view instance, double value) {
        if (const std::uint32_t i = LogicalIndex(instance); i != UINT32_MAX && std::isfinite(nominalMhz_[i])) {
            out.cores[i].effectiveMhz = static_cast<float>(nominalMhz_[i] * value / 100.0);
        }
    });

    double freqSum = 0.0;
    std::uint32_t freqCount = 0;
    float nominalMax = 0.0f;
    for (std::uint32_t i = 0; i < logicalCount_; ++i) {
        const ipc::CpuCoreSample& c = out.cores[i];
        if (std::isfinite(c.loadPct) && (!std::isfinite(out.maxCoreLoadPct) || c.loadPct > out.maxCoreLoadPct)) {
            out.maxCoreLoadPct = c.loadPct;
            out.maxCoreLoadIndex = i;
        }
        if (std::isfinite(c.effectiveMhz)) {
            freqSum += c.effectiveMhz;
            ++freqCount;
            if (!std::isfinite(out.maxEffectiveMhz) || c.effectiveMhz > out.maxEffectiveMhz) {
                out.maxEffectiveMhz = c.effectiveMhz;
            }
        }
        if (std::isfinite(nominalMhz_[i])) {
            nominalMax = std::max(nominalMax, nominalMhz_[i]);
        }
    }
    if (freqCount > 0) {
        out.avgEffectiveMhz = static_cast<float>(freqSum / freqCount);
    }
    if (nominalMax > 0.0f) {
        out.baseMhz = nominalMax;
    }
    if (pdhData) {
        out.sources |= ipc::SourceFlags::Pdh;
    }

    if (hwinfo.IsActive()) {
        using T = HwInfoBridge::ReadingType;
        out.packageTempC = ToFloatOrNaN(hwinfo.Find(T::Temp, {"CPU Package", "CPU (Tctl/Tdie)", "CPU Die (average)"}, "CPU"));
        out.maxCoreTempC = ToFloatOrNaN(hwinfo.Find(T::Temp, {"Core Max", "CPU (Tctl/Tdie)"}, "CPU"));
        out.packagePowerW = ToFloatOrNaN(hwinfo.Find(T::Power, {"CPU Package Power", "CPU PPT", "CPU Package Power (SMU)"}, "CPU"));
        hwinfo.CoreTemperatures(coreTemps_);
        float coreMax = kNaN;
        for (std::uint32_t i = 0; i < logicalCount_; ++i) {
            const std::uint32_t core = logicalToCore_[i];
            if (core < coreTemps_.size()) {
                out.cores[i].tempC = coreTemps_[core];
                if (!std::isfinite(coreMax) || coreTemps_[core] > coreMax) {
                    coreMax = coreTemps_[core];
                }
            }
        }
        if (!std::isfinite(out.maxCoreTempC)) {
            out.maxCoreTempC = coreMax;
        }
        if (std::isfinite(out.packageTempC) || std::isfinite(out.packagePowerW) || std::isfinite(out.maxCoreTempC)) {
            out.sources |= ipc::SourceFlags::HwInfo;
        }
    }
}

}  // namespace zelora::telemetry
