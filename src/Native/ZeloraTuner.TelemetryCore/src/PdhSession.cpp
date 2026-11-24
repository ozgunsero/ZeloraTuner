#include "Zelora/Telemetry/PdhSession.h"

#include <pdhmsg.h>

namespace zelora::telemetry {

PdhSession::~PdhSession() { Close(); }

bool PdhSession::Open() {
    if (query_ != nullptr) {
        return true;
    }
    return PdhOpenQueryW(nullptr, 0, &query_) == ERROR_SUCCESS;
}

void PdhSession::Close() noexcept {
    if (query_ != nullptr) {
        PdhCloseQuery(query_);
        query_ = nullptr;
    }
}

PDH_HCOUNTER PdhSession::Add(const wchar_t* englishPath) {
    if (query_ == nullptr) {
        return nullptr;
    }
    PDH_HCOUNTER counter = nullptr;
    if (PdhAddEnglishCounterW(query_, englishPath, 0, &counter) != ERROR_SUCCESS) {
        return nullptr;
    }
    return counter;
}

bool PdhSession::Collect() noexcept {
    return query_ != nullptr && PdhCollectQueryData(query_) == ERROR_SUCCESS;
}

double PdhSession::Value(PDH_HCOUNTER counter) noexcept {
    if (counter == nullptr) {
        return static_cast<double>(kNaN);
    }
    PDH_FMT_COUNTERVALUE value{};
    if (PdhGetFormattedCounterValue(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, nullptr, &value) != ERROR_SUCCESS) {
        return static_cast<double>(kNaN);
    }
    if (value.CStatus != PDH_CSTATUS_VALID_DATA && value.CStatus != PDH_CSTATUS_NEW_DATA) {
        return static_cast<double>(kNaN);
    }
    return value.doubleValue;
}

}  // namespace zelora::telemetry
