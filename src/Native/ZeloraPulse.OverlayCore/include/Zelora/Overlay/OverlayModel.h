// =====================================================================================
//  Zelora Pulse - overlay contracts (native side)
//  layouts/<id>.json  -> Layout        (schemaVersion 1, written by the DesktopHub designer)
//  runtime.json       -> RuntimeState  (active layout, visibility, alerts, strings, culture)
//  Field names, enum names and defaults mirror ZeloraPulse.Core (C#); unknown keys are
//  ignored so newer hubs stay compatible with this renderer.
// =====================================================================================
#pragma once

#include "Zelora/Overlay/Json.h"
#include "Zelora/Overlay/MetricCatalog.h"
#include "Zelora/Overlay/Text.h"

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace zelora::overlay {

struct Color {
    float r = 0, g = 0, b = 0, a = 0;  // straight (non-premultiplied) alpha, 0..1
};

// "#RGB", "#ARGB", "#RRGGBB" or "#AARRGGBB" (same rules as WPF / the hub's BrushCache).
bool TryParseColor(std::string_view text, Color& out) noexcept;
constexpr Color Rgb(std::uint32_t rgb, float alpha = 1.0f) noexcept {
    return {((rgb >> 16) & 0xFF) / 255.0f, ((rgb >> 8) & 0xFF) / 255.0f, (rgb & 0xFF) / 255.0f, alpha};
}
constexpr Color WithAlpha(Color c, float alpha) noexcept { return {c.r, c.g, c.b, alpha}; }

enum class WidgetKind : std::uint8_t { Text, ProgressBar, Sparkline, FrameTimeGraph, Bottleneck };
enum class Anchor : std::uint8_t { TopLeft, TopCenter, TopRight, CenterLeft, Center, CenterRight, BottomLeft, BottomCenter, BottomRight };
enum class TextAlign : std::uint8_t { Left, Center, Right };
enum class Severity : std::uint8_t { Normal = 0, Warning = 1, Critical = 2 };
enum class FocusMode : std::uint8_t { GameOnly, Always };
// In-game overlay (mode B) policy published by the hub.
enum class InGameMode : std::uint8_t { Disabled, WhitelistOnly, AllowAll };

// ISO-8601 UTC ("2026-11-24T05:18:14.4186628Z") -> FILETIME ticks (100 ns since 1601). False on bad input.
bool TryParseUtc(std::string_view text, std::uint64_t& fileTimeTicks) noexcept;
std::uint64_t UtcNowTicks() noexcept;

struct Canvas {
    double width = 360;
    double height = 220;
    double gridSize = 8;
    Anchor anchor = Anchor::TopLeft;
    double offsetX = 16;
    double offsetY = 16;
    double opacity = 0.95;
    double scale = 1.0;
    int refreshHz = 0;  // 0 = follow the monitor (60/120/144 adaptive)
};

struct Theme {
    Color background = Rgb(0x0F172A, 0xB3 / 255.0f);
    Color panel = Rgb(0x1E293B, 0x66 / 255.0f);
    Color border = Rgb(0xF8FAFC, 0x33 / 255.0f);
    Color text = Rgb(0xF8FAFC);
    Color muted = Rgb(0x94A3B8);
    Color accent = Rgb(0xF97316);
    Color good = Rgb(0x22C55E);
    Color info = Rgb(0x3B82F6);
    Color warning = Rgb(0xF97316);
    Color critical = Rgb(0xEF4444);
    std::wstring fontFamily = L"Segoe UI Variable Display, Segoe UI";
    double cornerRadius = 10;
    bool showBackground = true;
    float backgroundOpacity = 1.0f;  // 0 … 1, multiplies the background / border alpha

    // Effective background strength (0 when the panel is switched off).
    float BackgroundStrength() const noexcept { return showBackground ? backgroundOpacity : 0.0f; }
    // Text gets a soft 1 px shadow when the panel behind it is off or faint (same rule as the hub preview).
    bool TextShadow() const noexcept { return BackgroundStrength() < 0.35f; }
};

struct Widget {
    WidgetKind kind = WidgetKind::Text;
    std::wstring id;
    double x = 0, y = 0, width = 160, height = 24;
    std::wstring label;  // empty = localized metric short name
    bool showLabel = true;
    double fontSize = 13;
    std::optional<Color> color;
    bool visible = true;

    MetricId metric = MetricId::FpsInstant;  // text / progressBar / sparkline
    std::wstring format;                     // empty = metric default
    bool showUnit = true;                    // text
    TextAlign align = TextAlign::Left;       // text
    double barMin = 0, barMax = 100;         // progressBar
    bool showValue = true;                   // progressBar / sparkline
    double historySeconds = 30;              // sparkline
    std::optional<double> rangeMin, rangeMax;
    bool fill = true;
    int historyFrames = 240;                 // frameTimeGraph
    double maxMs = 40;
    bool showStutters = true;
    bool showReferenceLines = true;
    bool showDetails = true;                 // bottleneck
};

struct Layout {
    int schemaVersion = 1;
    std::wstring id;
    std::wstring name;
    Canvas canvas;
    Theme theme;
    std::vector<Widget> widgets;

    bool HasVisibleWidgets() const noexcept;
    bool NeedsFrameRate() const noexcept;  // true when a frame-time graph is visible
};

// Built-in layout used when no layout file can be read (FPS + frame time).
Layout CreateFallbackLayout();

bool ParseLayout(const json::Value& root, Layout& out, std::vector<std::wstring>& warnings);
bool LoadLayoutFile(const std::wstring& path, Layout& out, std::wstring& error, std::vector<std::wstring>& warnings);

// ------------------------------------------------------------------ localized text ---
enum class BottleneckKind : std::uint8_t { NoData, Gpu, Cpu, FrameLimited, Balanced, Count };

// Overlay strings come from runtime.json ("strings", resolved by the hub from its resx
// tables in the active language). English defaults are built in for standalone use.
class OverlayStrings {
public:
    OverlayStrings();
    void ResetToDefaults();
    // Accepts the resx keys "MetricShort_<id>", "Metric_FrameTime", "Overlay_BottleneckCaption",
    // "Bottleneck_<kind>" and "Bottleneck_Details". Unknown keys are ignored.
    bool Set(std::string_view key, std::wstring value);

    std::wstring_view MetricShort(MetricId id) const noexcept { return metricShort_[static_cast<std::size_t>(id)]; }
    std::wstring_view FrameTimeLabel() const noexcept { return frameTime_; }
    std::wstring_view BottleneckCaption() const noexcept { return bottleneckCaption_; }
    std::wstring_view Bottleneck(BottleneckKind kind) const noexcept { return bottleneck_[static_cast<std::size_t>(kind)]; }
    std::wstring_view BottleneckDetails() const noexcept { return bottleneckDetails_; }

    static std::span<const std::string_view> FixedKeys() noexcept;

private:
    std::array<std::wstring, kMetricCount> metricShort_;
    std::wstring frameTime_;
    std::wstring bottleneckCaption_;
    std::array<std::wstring, static_cast<std::size_t>(BottleneckKind::Count)> bottleneck_;
    std::wstring bottleneckDetails_;
};

// ------------------------------------------------------------------ runtime.json -----
struct RuntimeState {
    int schemaVersion = 1;
    std::wstring activeProfileId;
    std::wstring activeLayoutId;
    std::wstring activeLayoutPath;
    bool overlayVisible = true;
    bool overlayEnabledForProfile = true;
    FocusMode focusMode = FocusMode::GameOnly;
    bool hideFromCapture = false;
    std::uint32_t hubProcessId = 0;
    std::wstring language = L"en";
    NumberCulture culture;
    std::array<Severity, kMetricCount> severities{};
    OverlayStrings strings;

    // Phase 4 additions (all optional in the file).
    InGameMode inGameMode = InGameMode::Disabled;
    std::vector<std::wstring> inGameProcesses;  // lower-case executable names the in-game overlay may draw in
    bool benchmarkRecording = false;
    std::uint64_t benchmarkStartTicks = 0;      // FILETIME ticks (UTC)
    std::wstring noticeText;                    // short in-game notification (hotkey feedback)
    Severity noticeSeverity = Severity::Normal;
    std::uint64_t noticeExpiresTicks = 0;
    std::wstring recordingLabel = L"REC";

    bool NoticeActive(std::uint64_t nowTicks) const noexcept { return !noticeText.empty() && nowTicks < noticeExpiresTicks; }
    // True when `exeName` (any case) is listed in inGameProcesses or the list contains "*".
    bool InGameAllowed(std::wstring_view exeName) const noexcept;
};

// Elapsed recording time as "m:ss" (or "h:mm:ss").
void AppendElapsed(ValueText& out, std::uint64_t startTicks, std::uint64_t nowTicks) noexcept;

bool ParseRuntime(const json::Value& root, RuntimeState& out, std::vector<std::wstring>& warnings);
bool LoadRuntimeFile(const std::wstring& path, RuntimeState& out, std::wstring& error, std::vector<std::wstring>& warnings);

}  // namespace zelora::overlay
