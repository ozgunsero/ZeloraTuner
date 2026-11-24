#include "OverlayWindow.h"

#include <algorithm>

namespace zelora::overlay {

namespace {
constexpr DWORD kExStyle = WS_EX_TOPMOST | WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOREDIRECTIONBITMAP;
}

OverlayWindow::~OverlayWindow() {
    DetachGraphics();
    if (hwnd_ != nullptr) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
}

bool OverlayWindow::Create(HINSTANCE instance, WNDPROC proc, void* userData) {
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = proc;
    wc.hInstance = instance;
    wc.hCursor = nullptr;
    wc.lpszClassName = kClassName;
    if (RegisterClassExW(&wc) == 0 && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
        return false;
    }
    hwnd_ = CreateWindowExW(kExStyle, kClassName, L"Zelora Tuner Overlay", WS_POPUP, 0, 0, 1, 1, nullptr, nullptr, instance, userData);
    if (hwnd_ == nullptr) {
        return false;
    }
    // Layered + transparent = the window is skipped by hit-testing (clicks reach the game).
    // Alpha 255 keeps the DirectComposition content fully opaque where it is drawn.
    SetLayeredWindowAttributes(hwnd_, 0, 255, LWA_ALPHA);
    return true;
}

HRESULT OverlayWindow::AttachGraphics(GraphicsDevice& device) {
    DetachGraphics();
    const UINT w = std::max<std::uint32_t>(width_, 1);
    const UINT h = std::max<std::uint32_t>(height_, 1);
    DXGI_SWAP_CHAIN_DESC1 desc{};
    desc.Width = w;
    desc.Height = h;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 2;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;
    HRESULT hr = device.DxgiFactory()->CreateSwapChainForComposition(device.D3D(), &desc, nullptr, &swapChain_);
    if (FAILED(hr)) {
        return hr;
    }
    width_ = w;
    height_ = h;
    if (FAILED(hr = DCompositionCreateDevice(device.Dxgi(), IID_PPV_ARGS(&dcomp_)))) return hr;
    if (FAILED(hr = dcomp_->CreateTargetForHwnd(hwnd_, TRUE, &target_))) return hr;
    if (FAILED(hr = dcomp_->CreateVisual(&visual_))) return hr;
    if (FAILED(hr = visual_->SetContent(swapChain_.Get()))) return hr;
    if (FAILED(hr = target_->SetRoot(visual_.Get()))) return hr;
    return dcomp_->Commit();
}

void OverlayWindow::DetachGraphics() noexcept {
    backBuffer_.Reset();
    visual_.Reset();
    target_.Reset();
    dcomp_.Reset();
    swapChain_.Reset();
    targetDpi_ = 0;
}

HRESULT OverlayWindow::Place(const RECT& r) {
    const auto w = static_cast<std::uint32_t>(std::max<LONG>(1, r.right - r.left));
    const auto h = static_cast<std::uint32_t>(std::max<LONG>(1, r.bottom - r.top));
    if (swapChain_ != nullptr && (w != width_ || h != height_)) {
        backBuffer_.Reset();
        const HRESULT hr = swapChain_->ResizeBuffers(0, w, h, DXGI_FORMAT_UNKNOWN, 0);
        if (FAILED(hr)) {
            return hr;
        }
    }
    width_ = w;
    height_ = h;
    if (!EqualRect(&rect_, &r)) {
        rect_ = r;
        SetWindowPos(hwnd_, HWND_TOPMOST, r.left, r.top, static_cast<int>(w), static_cast<int>(h), SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
    return S_OK;
}

HRESULT OverlayWindow::EnsureTarget(ID2D1DeviceContext* dc, float dpi) {
    if (backBuffer_ != nullptr && targetDpi_ == dpi) {
        return S_OK;
    }
    backBuffer_.Reset();
    ComPtr<IDXGISurface> surface;
    HRESULT hr = swapChain_->GetBuffer(0, IID_PPV_ARGS(&surface));
    if (FAILED(hr)) {
        return hr;
    }
    const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                                                                  D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), dpi, dpi);
    hr = dc->CreateBitmapFromDxgiSurface(surface.Get(), &props, &backBuffer_);
    if (SUCCEEDED(hr)) {
        targetDpi_ = dpi;
    }
    return hr;
}

PresentResult OverlayWindow::Render(ID2D1DeviceContext* dc, float dpi, const std::function<void(ID2D1DeviceContext*)>& draw) {
    if (swapChain_ == nullptr) {
        return PresentResult::Failed;
    }
    HRESULT hr = EnsureTarget(dc, dpi);
    if (FAILED(hr)) {
        return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ? PresentResult::DeviceLost : PresentResult::Failed;
    }
    dc->SetTarget(backBuffer_.Get());
    dc->SetDpi(dpi, dpi);
    dc->BeginDraw();
    dc->Clear(D2D1::ColorF(0, 0, 0, 0));
    dc->SetTransform(D2D1::Matrix3x2F::Identity());
    draw(dc);
    hr = dc->EndDraw();
    dc->SetTarget(nullptr);
    if (hr == D2DERR_RECREATE_TARGET) {
        return PresentResult::DeviceLost;
    }
    if (FAILED(hr)) {
        return PresentResult::Failed;
    }
    // Sync interval 0: the overlay paces itself; DWM composes the latest frame without tearing.
    hr = swapChain_->Present(0, 0);
    if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET) {
        return PresentResult::DeviceLost;
    }
    return FAILED(hr) ? PresentResult::Failed : PresentResult::Ok;
}

void OverlayWindow::Show() noexcept {
    if (!shown_) {
        shown_ = true;
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW);
    }
}

void OverlayWindow::Hide() noexcept {
    if (shown_) {
        shown_ = false;
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void OverlayWindow::BringToTop() noexcept {
    if (shown_) {
        SetWindowPos(hwnd_, HWND_TOPMOST, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
    }
}

void OverlayWindow::SetExcludedFromCapture(bool excluded) noexcept {
    if (excluded != captureExcluded_) {
        captureExcluded_ = excluded;
        SetWindowDisplayAffinity(hwnd_, excluded ? WDA_EXCLUDEFROMCAPTURE : WDA_NONE);
    }
}

}  // namespace zelora::overlay
