// =====================================================================================
//  Zelora Tuner - external overlay window (mode A)
//  A top-most, click-through, non-activating popup whose content is a premultiplied-alpha
//  DXGI swap chain presented through DirectComposition (no redirection bitmap, no GDI).
//  The game keeps focus and input; the window never appears in Alt+Tab or the taskbar.
// =====================================================================================
#pragma once

#include <Zelora/Overlay/GraphicsDevice.h>

#include <dcomp.h>
#include <windows.h>

#include <cstdint>
#include <functional>

namespace zelora::overlay {

enum class PresentResult { Ok, DeviceLost, Failed };

class OverlayWindow {
public:
    static constexpr wchar_t kClassName[] = L"ZeloraTunerOverlayWindow";

    OverlayWindow() = default;
    ~OverlayWindow();
    OverlayWindow(const OverlayWindow&) = delete;
    OverlayWindow& operator=(const OverlayWindow&) = delete;

    bool Create(HINSTANCE instance, WNDPROC proc, void* userData);
    HWND Handle() const noexcept { return hwnd_; }

    HRESULT AttachGraphics(GraphicsDevice& device);
    void DetachGraphics() noexcept;
    bool HasGraphics() const noexcept { return swapChain_ != nullptr; }

    // Moves / resizes the window (screen pixels) and the swap chain to match.
    HRESULT Place(const RECT& screenRect);
    PresentResult Render(ID2D1DeviceContext* dc, float dpi, const std::function<void(ID2D1DeviceContext*)>& draw);

    void Show() noexcept;
    void Hide() noexcept;
    bool IsShown() const noexcept { return shown_; }
    void BringToTop() noexcept;
    // WDA_EXCLUDEFROMCAPTURE: hidden from screenshots, recordings and streams.
    void SetExcludedFromCapture(bool excluded) noexcept;

private:
    HRESULT EnsureTarget(ID2D1DeviceContext* dc, float dpi);

    HWND hwnd_ = nullptr;
    ComPtr<IDXGISwapChain1> swapChain_;
    ComPtr<IDCompositionDevice> dcomp_;
    ComPtr<IDCompositionTarget> target_;
    ComPtr<IDCompositionVisual> visual_;
    ComPtr<ID2D1Bitmap1> backBuffer_;
    RECT rect_{};
    std::uint32_t width_ = 0;
    std::uint32_t height_ = 0;
    float targetDpi_ = 0;
    bool shown_ = false;
    bool captureExcluded_ = false;
};

}  // namespace zelora::overlay
