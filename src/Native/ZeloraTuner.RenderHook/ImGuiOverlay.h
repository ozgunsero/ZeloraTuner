// =====================================================================================
//  Zelora Tuner - in-game layout renderer (Dear ImGui draw lists)
//  Same visual rules as the D2D WidgetRenderer (external overlay) and the WPF WidgetPainter
//  (designer preview). Draws only into the foreground draw list: no ImGui windows, no input
//  handling, so the game keeps every keystroke and click.
// =====================================================================================
#pragma once

#include <Zelora/Overlay/OverlayModel.h>
#include <Zelora/Overlay/TelemetryModel.h>
#include <Zelora/Overlay/Text.h>

#include <imgui.h>

#include <array>
#include <cstdint>
#include <string_view>

namespace zelora::hook {

class ImGuiOverlay {
public:
    // Creates the ImGui context and the font atlas (Segoe UI regular / semibold / bold).
    bool CreateContext();
    void DestroyContext() noexcept;
    bool HasContext() const noexcept { return context_ != nullptr; }
    ImGuiContext* Context() const noexcept { return context_; }

    // Placement + scale of the canvas inside a back buffer of `width` x `height` pixels.
    // `uiScale` = window DPI / 96 x (back buffer width / client width).
    // Must be called between the backend's NewFrame and drawing; ends with ImGui::Render().
    ImDrawData* Build(const overlay::Layout& layout, const overlay::TelemetryModel& model, const overlay::RuntimeState& runtime,
                      std::uint32_t width, std::uint32_t height, float uiScale, float deltaSeconds);

private:
    struct Run {
        const char* text = nullptr;
        const char* end = nullptr;
        ImFont* font = nullptr;
        float size = 0;    // pixels
        float width = 0;   // pixels
        float height = 0;
        float baseline = 0;
        explicit operator bool() const noexcept { return text != nullptr && text != end; }
    };
    enum Weight { Normal = 0, SemiBold = 1, Bold = 2 };

    Run Text(std::wstring_view text, float sizeDip, Weight weight);
    void Draw(const Run& run, float xDip, float yDip, overlay::Color color);
    ImVec2 P(float xDip, float yDip) const noexcept { return {originX_ + xDip * scale_, originY_ + yDip * scale_}; }
    ImU32 Col(overlay::Color c, float alpha = -1.0f) const noexcept;
    void FillRect(float x0, float y0, float x1, float y1, overlay::Color c, float radiusDip = 0);

    void DrawTextWidget(const overlay::Widget& w, float x, float y, float wd, float h);
    void DrawProgress(const overlay::Widget& w, float x, float y, float wd, float h);
    void DrawSparkline(const overlay::Widget& w, float x, float y, float wd, float h);
    void DrawFrameGraph(const overlay::Widget& w, float x, float y, float wd, float h);
    void DrawBottleneck(const overlay::Widget& w, float x, float y, float wd, float h);
    void DrawSeries(std::size_t count, std::size_t slots, float x0, float y0, float x1, float y1, double min, double max, overlay::Color color,
                    bool fill);
    void ReferenceLine(float gx0, float gy0, float gx1, float gy1, double maxMs, double ms, std::wstring_view label);
    void DrawBadges(float canvasWidth, float canvasHeight);

    const overlay::Color* SeverityColor(overlay::MetricId id) const noexcept;
    std::wstring_view LabelOf(const overlay::Widget& w) const noexcept;

    ImGuiContext* context_ = nullptr;
    std::array<std::array<ImFont*, 2>, 3> fonts_{};
    static constexpr std::array<float, 2> kBakedSizes = {18.0f, 40.0f};

    // Per-build state.
    ImDrawList* dl_ = nullptr;
    const overlay::Layout* layout_ = nullptr;
    const overlay::TelemetryModel* model_ = nullptr;
    const overlay::RuntimeState* runtime_ = nullptr;
    float originX_ = 0;
    float originY_ = 0;
    float scale_ = 1;
    float opacity_ = 1;
    std::array<char, 16384> arena_{};
    std::size_t arenaUsed_ = 0;
    std::array<float, overlay::TelemetryModel::kFrameCapacity> samples_{};
    std::array<std::uint8_t, overlay::TelemetryModel::kFrameCapacity> flags_{};
    std::array<ImVec2, overlay::TelemetryModel::kFrameCapacity> points_{};
};

}  // namespace zelora::hook
