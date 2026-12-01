// =====================================================================================
//  Zelora Pulse - native layout renderer (Direct2D + DirectWrite)
//  Draws a JSON layout with the same visual rules as the DesktopHub WidgetPainter (WPF) so
//  the designer preview and the in-game overlay look identical. Units are canvas DIPs; the
//  canvas scale and opacity are applied here, the monitor DPI by the device context.
//  Steady state is allocation-free except for the series path geometries and text layouts
//  whose text changed (cached, LRU-bounded).
// =====================================================================================
#pragma once

#include "Zelora/Overlay/OverlayModel.h"
#include "Zelora/Overlay/TelemetryModel.h"
#include "Zelora/Overlay/Text.h"

#include <d2d1_1.h>
#include <dwrite.h>
#include <wrl/client.h>

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace zelora::overlay {

class WidgetRenderer {
public:
    // Binds the device-independent factories (once) and the device context (after every
    // device (re)creation).
    HRESULT Bind(ID2D1Factory1* factory, IDWriteFactory* dwrite, ID2D1DeviceContext* context);
    void ReleaseDeviceResources() noexcept;

    // Pixel size of the overlay surface for a canvas at the given DPI.
    static void SurfaceSize(const Layout& layout, float dpi, std::uint32_t& width, std::uint32_t& height) noexcept;

    void Render(ID2D1DeviceContext* dc, const Layout& layout, const TelemetryModel& model, const RuntimeState& runtime);

private:
    struct TextRun {
        IDWriteTextLayout* layout = nullptr;
        float width = 0;          // ink-free advance width (trailing whitespace excluded)
        float widthTrailing = 0;  // including trailing whitespace
        float height = 0;
        float baseline = 0;
        explicit operator bool() const noexcept { return layout != nullptr; }
    };

    struct FormatEntry {
        std::wstring family;
        float size = 0;
        DWRITE_FONT_WEIGHT weight = DWRITE_FONT_WEIGHT_NORMAL;
        Microsoft::WRL::ComPtr<IDWriteTextFormat> format;
        std::uint64_t lastUse = 0;
    };

    struct LayoutEntry {
        FixedText<128> text;
        IDWriteTextFormat* format = nullptr;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        TextRun run;
        std::uint64_t lastUse = 0;
    };

    struct Colors {
        Color text, muted, accent, good, info, warning, critical;
    };

    TextRun Text(std::wstring_view text, float size, DWRITE_FONT_WEIGHT weight);
    IDWriteTextFormat* Format(float size, DWRITE_FONT_WEIGHT weight);
    void ResolveFont(const Theme& theme, std::wstring_view language);

    void Fill(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, Color c, float radius = 0);
    void Draw(ID2D1DeviceContext* dc, TextRun run, float x, float y, Color c);

    void DrawTextWidget(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r);
    void DrawProgress(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r);
    void DrawSparkline(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r);
    void DrawFrameGraph(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r);
    void DrawBottleneck(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r);
    void DrawSeries(ID2D1DeviceContext* dc, std::size_t count, std::size_t slots, const D2D1_RECT_F& area, double min, double max, Color color,
                    bool fill);
    void ReferenceLine(ID2D1DeviceContext* dc, const D2D1_RECT_F& graph, double maxMs, double ms, std::wstring_view label);
    // Benchmark "REC m:ss" pill (top-right) and the hotkey notice pill (bottom-centre).
    void DrawBadges(ID2D1DeviceContext* dc, float canvasWidth, float canvasHeight);

    Severity SeverityOf(MetricId id) const noexcept;
    const Color* SeverityColor(MetricId id) const noexcept;
    std::wstring_view LabelOf(const Widget& w) const noexcept;
    void FormatValue(ValueText& out, float value, std::wstring_view format) const noexcept;

    Microsoft::WRL::ComPtr<ID2D1Factory1> factory_;
    Microsoft::WRL::ComPtr<IDWriteFactory> dwrite_;
    Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> brush_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> dashStroke_;
    Microsoft::WRL::ComPtr<ID2D1StrokeStyle> roundStroke_;

    std::vector<FormatEntry> formats_;
    std::vector<LayoutEntry> layouts_;
    std::wstring fontInput_;
    std::wstring fontFamily_ = L"Segoe UI";
    std::wstring locale_ = L"en-us";
    std::uint64_t useClock_ = 0;

    // Per-render inputs.
    const Theme* theme_ = nullptr;
    const TelemetryModel* model_ = nullptr;
    const RuntimeState* runtime_ = nullptr;
    Colors colors_{};

    std::array<float, TelemetryModel::kFrameCapacity> samples_{};
    std::array<std::uint8_t, TelemetryModel::kFrameCapacity> flags_{};
};

}  // namespace zelora::overlay
