#pragma once

#include "Zelora/Telemetry/Win32Util.h"

#include <pdh.h>
#include <pdhmsg.h>

#include <cstdint>
#include <string_view>
#include <vector>

namespace zelora::telemetry {

// One PDH query shared by every sensor: a single PdhCollectQueryData per sensor tick.
// Counters are added by their English path so the engine works on TR/DE/... Windows.
class PdhSession {
public:
    PdhSession() = default;
    ~PdhSession();
    PdhSession(const PdhSession&) = delete;
    PdhSession& operator=(const PdhSession&) = delete;

    bool Open();
    void Close() noexcept;
    bool IsOpen() const noexcept { return query_ != nullptr; }

    // Returns nullptr when the counter does not exist on this system.
    PDH_HCOUNTER Add(const wchar_t* englishPath);
    bool Collect() noexcept;

    // Single-instance counter. Returns NaN when unavailable / not yet valid.
    double Value(PDH_HCOUNTER counter) noexcept;

    // Wildcard counter: calls fn(std::wstring_view instanceName, double value) per valid instance.
    template <typename Fn>
    bool ForEachInstance(PDH_HCOUNTER counter, Fn&& fn) {
        if (counter == nullptr) {
            return false;
        }
        DWORD bytes = static_cast<DWORD>(arrayBuffer_.size());
        DWORD count = 0;
        PDH_STATUS status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count,
                                                         reinterpret_cast<PPDH_FMT_COUNTERVALUE_ITEM_W>(arrayBuffer_.data()));
        if (status == static_cast<PDH_STATUS>(PDH_MORE_DATA)) {
            arrayBuffer_.resize(static_cast<std::size_t>(bytes) + 4096);  // grows rarely, then reused
            bytes = static_cast<DWORD>(arrayBuffer_.size());
            status = PdhGetFormattedCounterArrayW(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, &bytes, &count,
                                                  reinterpret_cast<PPDH_FMT_COUNTERVALUE_ITEM_W>(arrayBuffer_.data()));
        }
        if (status != ERROR_SUCCESS) {
            return false;
        }
        const auto* items = reinterpret_cast<const PDH_FMT_COUNTERVALUE_ITEM_W*>(arrayBuffer_.data());
        for (DWORD i = 0; i < count; ++i) {
            const auto cs = items[i].FmtValue.CStatus;
            if (cs == PDH_CSTATUS_VALID_DATA || cs == PDH_CSTATUS_NEW_DATA) {
                fn(std::wstring_view(items[i].szName), items[i].FmtValue.doubleValue);
            }
        }
        return true;
    }

private:
    PDH_HQUERY query_ = nullptr;
    std::vector<std::uint8_t> arrayBuffer_ = std::vector<std::uint8_t>(64 * 1024);
};

}  // namespace zelora::telemetry
