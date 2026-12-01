#include "Zelora/Telemetry/HwInfoBridge.h"

#include <cctype>
#include <cstring>
#include <ctime>

namespace zelora::telemetry {
namespace {

constexpr wchar_t kMappingName[] = L"Global\\HWiNFO_SENS_SM2";
constexpr wchar_t kMutexName[] = L"Global\\HWiNFO_SM2_MUTEX";
constexpr std::uint32_t kSignatureDead = 0x44414544u;  // "DEAD"

#pragma pack(push, 1)
struct HwInfoHeader {
    std::uint32_t signature;
    std::uint32_t version;
    std::uint32_t revision;
    std::int64_t pollTime;
    std::uint32_t sensorSectionOffset;
    std::uint32_t sensorElementSize;
    std::uint32_t sensorElementCount;
    std::uint32_t readingSectionOffset;
    std::uint32_t readingElementSize;
    std::uint32_t readingElementCount;
};
#pragma pack(pop)
static_assert(sizeof(HwInfoHeader) == 44);

// Reading element layout (packed): type u32 @0, sensorIndex u32 @4, readingId u32 @8,
// labelOrig char[128] @12, labelUser char[128] @140, unit char[16] @268, value double @284.
constexpr std::size_t kReadingType = 0;
constexpr std::size_t kReadingSensorIndex = 4;
constexpr std::size_t kReadingLabel = 12;
constexpr std::size_t kReadingUnit = 268;
constexpr std::size_t kReadingValue = 284;
constexpr std::size_t kReadingMinSize = 316;
// Sensor element: id u32 @0, instance u32 @4, nameOrig char[128] @8.
constexpr std::size_t kSensorName = 8;
constexpr std::size_t kSensorMinSize = 136;
constexpr std::size_t kLabelLength = 128;
constexpr std::size_t kUnitLength = 16;

std::string_view FixedString(const std::uint8_t* p, std::size_t maxLength) {
    const auto* s = reinterpret_cast<const char*>(p);
    std::size_t n = 0;
    while (n < maxLength && s[n] != '\0') {
        ++n;
    }
    return {s, n};
}

bool IEquals(std::string_view a, std::string_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
            return false;
        }
    }
    return true;
}

bool IStartsWith(std::string_view text, std::string_view prefix) {
    return text.size() >= prefix.size() && IEquals(text.substr(0, prefix.size()), prefix);
}

bool IContains(std::string_view text, std::string_view needle) {
    if (needle.empty()) {
        return true;
    }
    if (needle.size() > text.size()) {
        return false;
    }
    for (std::size_t i = 0; i + needle.size() <= text.size(); ++i) {
        if (IEquals(text.substr(i, needle.size()), needle)) {
            return true;
        }
    }
    return false;
}

// "Core 3", "P-core 3", "E-core 12" -> true (whole label is prefix + digits).
bool IsPerCoreLabel(std::string_view label) {
    for (std::string_view prefix : {std::string_view("Core "), std::string_view("P-core "), std::string_view("E-core ")}) {
        if (IStartsWith(label, prefix) && label.size() > prefix.size()) {
            bool digits = true;
            for (char c : label.substr(prefix.size())) {
                digits = digits && std::isdigit(static_cast<unsigned char>(c)) != 0;
            }
            if (digits) {
                return true;
            }
        }
    }
    return false;
}

}  // namespace

HwInfoBridge::~HwInfoBridge() { Detach(); }

bool HwInfoBridge::Attach() {
    HANDLE mapping = OpenFileMappingW(FILE_MAP_READ, FALSE, kMappingName);
    if (mapping == nullptr) {
        return false;
    }
    const void* view = MapViewOfFile(mapping, FILE_MAP_READ, 0, 0, 0);
    if (view == nullptr) {
        CloseHandle(mapping);
        return false;
    }
    MEMORY_BASIC_INFORMATION info{};
    if (VirtualQuery(view, &info, sizeof(info)) != sizeof(info) || info.RegionSize < sizeof(HwInfoHeader)) {
        UnmapViewOfFile(view);
        CloseHandle(mapping);
        return false;
    }
    mapping_ = mapping;
    view_ = static_cast<const std::uint8_t*>(view);
    viewSize_ = info.RegionSize;
    mutex_ = OpenMutexW(SYNCHRONIZE, FALSE, kMutexName);
    return true;
}

void HwInfoBridge::Detach() noexcept {
    if (view_ != nullptr) {
        UnmapViewOfFile(view_);
        view_ = nullptr;
    }
    if (mapping_ != nullptr) {
        CloseHandle(mapping_);
        mapping_ = nullptr;
    }
    if (mutex_ != nullptr) {
        CloseHandle(mutex_);
        mutex_ = nullptr;
    }
    viewSize_ = 0;
    active_ = false;
    readings_.clear();
}

bool HwInfoBridge::Refresh(std::uint64_t nowQpc) {
    if (view_ == nullptr) {
        const std::uint64_t retry = static_cast<std::uint64_t>(QpcFrequency()) * 5;
        if (lastAttachAttemptQpc_ != 0 && nowQpc - lastAttachAttemptQpc_ < retry) {
            return false;
        }
        lastAttachAttemptQpc_ = nowQpc;
        if (!Attach()) {
            return false;
        }
    }

    HwInfoHeader header{};
    std::memcpy(&header, view_, sizeof(header));
    const bool stale = header.pollTime > 0 && _time64(nullptr) - header.pollTime > 10;
    if (header.signature == kSignatureDead || stale || header.readingElementSize < kReadingMinSize ||
        header.sensorElementSize < kSensorMinSize) {
        // HWiNFO closed or shared memory support switched off: detach and retry later.
        Detach();
        lastAttachAttemptQpc_ = nowQpc;
        return false;
    }
    const std::uint64_t sensorEnd = header.sensorSectionOffset + static_cast<std::uint64_t>(header.sensorElementSize) * header.sensorElementCount;
    const std::uint64_t readingEnd = header.readingSectionOffset + static_cast<std::uint64_t>(header.readingElementSize) * header.readingElementCount;
    const std::uint64_t total = sensorEnd > readingEnd ? sensorEnd : readingEnd;
    if (total > viewSize_ || total > 64ull * 1024 * 1024) {
        Detach();
        lastAttachAttemptQpc_ = nowQpc;
        return false;
    }

    copy_.resize(static_cast<std::size_t>(total));
    const bool locked = mutex_ != nullptr && WaitForSingleObject(mutex_, 10) == WAIT_OBJECT_0;
    std::memcpy(copy_.data(), view_, copy_.size());
    if (locked) {
        ReleaseMutex(mutex_);
    }

    readings_.clear();
    for (std::uint32_t i = 0; i < header.readingElementCount; ++i) {
        const std::uint8_t* r = copy_.data() + header.readingSectionOffset + static_cast<std::size_t>(i) * header.readingElementSize;
        Reading reading{};
        std::uint32_t type = 0;
        std::memcpy(&type, r + kReadingType, sizeof(type));
        std::memcpy(&reading.sensorIndex, r + kReadingSensorIndex, sizeof(reading.sensorIndex));
        std::memcpy(&reading.value, r + kReadingValue, sizeof(reading.value));
        reading.type = static_cast<ReadingType>(type);
        reading.label = FixedString(r + kReadingLabel, kLabelLength);
        reading.unit = FixedString(r + kReadingUnit, kUnitLength);
        if (reading.sensorIndex < header.sensorElementCount) {
            const std::uint8_t* s = copy_.data() + header.sensorSectionOffset +
                                    static_cast<std::size_t>(reading.sensorIndex) * header.sensorElementSize;
            reading.sensorName = FixedString(s + kSensorName, kLabelLength);
        }
        if (reading.type == ReadingType::Temp && !reading.unit.empty() && reading.unit.back() == 'F') {
            reading.value = (reading.value - 32.0) * 5.0 / 9.0;  // user configured Fahrenheit
        }
        readings_.push_back(reading);
    }
    active_ = true;
    return true;
}

double HwInfoBridge::Find(ReadingType type, std::initializer_list<std::string_view> labels, std::string_view sensorFilter) const {
    for (std::string_view wanted : labels) {
        for (const Reading& r : readings_) {
            if (r.type == type && IEquals(r.label, wanted) && IContains(r.sensorName, sensorFilter)) {
                return r.value;
            }
        }
    }
    return static_cast<double>(kNaN);
}

double HwInfoBridge::FindPrefix(ReadingType type, std::string_view prefix, std::string_view sensorFilter) const {
    for (const Reading& r : readings_) {
        if (r.type == type && IStartsWith(r.label, prefix) && IContains(r.sensorName, sensorFilter)) {
            return r.value;
        }
    }
    return static_cast<double>(kNaN);
}

void HwInfoBridge::CoreTemperatures(std::vector<float>& out) const {
    out.clear();
    for (const Reading& r : readings_) {
        if (r.type == ReadingType::Temp && IStartsWith(r.sensorName, "CPU") && IsPerCoreLabel(r.label)) {
            out.push_back(static_cast<float>(r.value));
        }
    }
}

}  // namespace zelora::telemetry
