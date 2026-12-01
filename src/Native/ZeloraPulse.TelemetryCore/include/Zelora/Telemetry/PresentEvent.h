#pragma once

#include <cstdint>

namespace zelora::telemetry {

enum class PresentEventKind : std::uint8_t {
    DxgiPresentStart,
    DxgiPresentStop,
    D3D9PresentStart,
    D3D9PresentStop,
    KernelFlip,          // Microsoft-Windows-DxgKrnl Flip_Info
    KernelFlipMpo,       // Microsoft-Windows-DxgKrnl FlipMultiPlaneOverlay_Info
    KernelPresent,       // Microsoft-Windows-DxgKrnl Present_Info (blit / D3DKMTPresent)
};

// Compact event produced by the ETW callback; 24 bytes, trivially copyable.
struct PresentEvent {
    std::uint64_t qpc;   // raw QPC timestamp from the ETW header
    std::uint32_t pid;
    std::uint32_t tid;
    PresentEventKind kind;
};

}  // namespace zelora::telemetry
