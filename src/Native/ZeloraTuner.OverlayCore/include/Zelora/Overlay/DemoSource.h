// =====================================================================================
//  Zelora Tuner - synthetic telemetry for `--demo` / `--capture` (no engine required).
//  Deterministic for a given time so captures and tests are reproducible.
// =====================================================================================
#pragma once

#include <ZeloraSharedMemory.h>

#include <cstddef>
#include <cstdint>
#include <span>

namespace zelora::overlay {

class DemoSource {
public:
    static constexpr std::uint32_t kPublishIntervalMs = 100;
    static constexpr std::uint32_t kDemoPid = 0x7E1A;

    // Fills a complete snapshot for time `t` (seconds since start).
    void Snapshot(double t, ipc::TelemetrySnapshot& out) noexcept;
    // Frames presented in (previousT, t]; returns the count written.
    std::size_t Frames(double t, std::span<ipc::FrameRecord> out) noexcept;

private:
    double frameClock_ = 0.0;
    std::uint64_t frameIndex_ = 0;
    std::uint64_t publishCount_ = 0;
};

}  // namespace zelora::overlay
