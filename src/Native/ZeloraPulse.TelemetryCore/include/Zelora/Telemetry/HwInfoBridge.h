#pragma once

#include "Zelora/Telemetry/Win32Util.h"

#include <cstdint>
#include <initializer_list>
#include <string_view>
#include <vector>

namespace zelora::telemetry {

// Optional bridge to the HWiNFO "Shared Memory Support" interface (Global\HWiNFO_SENS_SM2).
// HWiNFO ships a signed kernel driver, so it can read MSR / SMU / I2C sensors that a
// user-mode process cannot: CPU package temperature & power, GPU hotspot / memory
// junction temperatures, fan RPM, and full AMD GPU telemetry.
// The bridge copies the shared region into a private buffer once per sensor tick
// (single memcpy, no allocations after warm-up) and answers label queries from the copy.
class HwInfoBridge {
public:
    enum class ReadingType : std::uint32_t { None = 0, Temp = 1, Volt = 2, Fan = 3, Current = 4, Power = 5, Clock = 6, Usage = 7, Other = 8 };

    struct Reading {
        ReadingType type;
        std::uint32_t sensorIndex;
        std::string_view sensorName;  // views into the private copy, valid until next Refresh()
        std::string_view label;       // original (English) label
        std::string_view unit;
        double value;
    };

    HwInfoBridge() = default;
    ~HwInfoBridge();
    HwInfoBridge(const HwInfoBridge&) = delete;
    HwInfoBridge& operator=(const HwInfoBridge&) = delete;

    // Re-reads the shared memory. Attempts to (re)attach at most every 5 s when absent.
    bool Refresh(std::uint64_t nowQpc);
    bool IsActive() const noexcept { return active_; }
    std::size_t ReadingCount() const noexcept { return readings_.size(); }
    const std::vector<Reading>& Readings() const noexcept { return readings_; }

    // First reading of `type` whose label equals one of `labels` (case-insensitive, in priority
    // order) and whose sensor name contains `sensorFilter` (empty = any). NaN if none.
    double Find(ReadingType type, std::initializer_list<std::string_view> labels, std::string_view sensorFilter = {}) const;
    // Value of the first reading of `type` whose label starts with `prefix`.
    double FindPrefix(ReadingType type, std::string_view prefix, std::string_view sensorFilter = {}) const;
    // Per-core temperatures labelled "Core N", "P-core N" or "E-core N" (Intel DTS), in order.
    void CoreTemperatures(std::vector<float>& out) const;

private:
    bool Attach();
    void Detach() noexcept;

    void* mapping_ = nullptr;
    const std::uint8_t* view_ = nullptr;
    std::size_t viewSize_ = 0;
    void* mutex_ = nullptr;
    bool active_ = false;
    std::uint64_t lastAttachAttemptQpc_ = 0;
    std::vector<std::uint8_t> copy_;
    std::vector<Reading> readings_;
};

}  // namespace zelora::telemetry
