#include "ImGuiOverlay.h"

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <string>

namespace zelora::hook {

using namespace zelora::overlay;

namespace {

constexpr Color kTrack = Rgb(0xF8FAFC, 0x2E / 255.0f);
constexpr Color kGraphPanel = Rgb(0xF8FAFC, 0x0C / 255.0f);
constexpr Color Faded(Color c, std::uint8_t alpha) noexcept { return WithAlpha(c, alpha / 255.0f); }

// Latin + Latin-1 + Latin Extended-A (Turkish, German), dashes / bullets, arrows.
constexpr ImWchar kGlyphRanges[] = {0x0020, 0x017F, 0x2010, 0x2027, 0x2190, 0x2193, 0};

bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    return !a.empty() && a.size() == b.size() &&
           CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::string FontPath(const wchar_t* file) {
    wchar_t windows[MAX_PATH] = {};
    GetWindowsDirectoryW(windows, MAX_PATH);
    const std::wstring path = std::wstring(windows) + L"\\Fonts\\" + file;
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        return {};
    }
    return WideToUtf8(path);
}

}  // namespace

bool ImGuiOverlay::CreateContext() {
    if (context_ != nullptr) {
        return true;
    }
    IMGUI_CHECKVERSION();
    context_ = ImGui::CreateContext();
    if (context_ == nullptr) {
        return false;
    }
    ImGui::SetCurrentContext(context_);
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.LogFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NoMouse | ImGuiConfigFlags_NoMouseCursorChange | ImGuiConfigFlags_NoKeyboard;
    io.Fonts->TexDesiredWidth = 2048;

    const std::array<const wchar_t*, 3> files = {L"segoeui.ttf", L"seguisb.ttf", L"segoeuib.ttf"};
    for (std::size_t weight = 0; weight < 3; ++weight) {
        const std::string path = FontPath(files[weight]);
        for (std::size_t s = 0; s < kBakedSizes.size(); ++s) {
            ImFontConfig config;
            config.OversampleH = 2;
            config.OversampleV = 1;
            config.PixelSnapH = false;
            ImFont* font = path.empty() ? nullptr : io.Fonts->AddFontFromFileTTF(path.c_str(), kBakedSizes[s], &config, kGlyphRanges);
            if (font == nullptr) {
                ImFontConfig fallback;
                fallback.SizePixels = kBakedSizes[s];
                font = io.Fonts->AddFontDefault(&fallback);
            }
            fonts_[weight][s] = font;
        }
    }
    return true;
}

void ImGuiOverlay::DestroyContext() noexcept {
    if (context_ != nullptr) {
        ImGui::DestroyContext(context_);
        context_ = nullptr;
        fonts_ = {};
    }
}

ImU32 ImGuiOverlay::Col(Color c, float alpha) const noexcept {
    const float a = (alpha >= 0 ? alpha : c.a) * opacity_;
    auto byte = [](float v) { return static_cast<ImU32>(std::clamp(v, 0.0f, 1.0f) * 255.0f + 0.5f); };
    return IM_COL32(byte(c.r), byte(c.g), byte(c.b), byte(a));
}

ImGuiOverlay::Run ImGuiOverlay::Text(std::wstring_view text, float sizeDip, Weight weight) {
    Run run;
    if (text.empty()) {
        return run;
    }
    const float px = std::max(1.0f, sizeDip * scale_);
    const std::size_t sizeIndex = px <= kBakedSizes[0] * 1.15f ? 0 : 1;
    run.font = fonts_[weight][sizeIndex];
    run.size = px;
    // UTF-8 into the per-build arena (no heap allocation).
    char* dst = arena_.data() + arenaUsed_;
    const int capacity = static_cast<int>(arena_.size() - arenaUsed_);
    const int bytes = capacity > 0 ? WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), dst, capacity, nullptr, nullptr) : 0;
    if (bytes <= 0) {
        return {};
    }
    arenaUsed_ += static_cast<std::size_t>(bytes);
    run.text = dst;
    run.end = dst + bytes;
    const ImVec2 size = run.font->CalcTextSizeA(px, std::numeric_limits<float>::max(), 0.0f, run.text, run.end);
    run.width = size.x / scale_;
    run.height = px / scale_;
    run.baseline = run.font->Ascent * (px / run.font->FontSize) / scale_;
    return run;
}

void ImGuiOverlay::Draw(const Run& run, float xDip, float yDip, Color color) {
    if (!run) {
        return;
    }
    if (layout_->theme.TextShadow()) {
        // Same soft 1 px shadow as the other renderers when no panel is drawn behind the text.
        dl_->AddText(run.font, run.size, P(xDip + 1.0f / scale_, yDip + 1.0f / scale_), Col(Rgb(0), 0.6f * color.a), run.text, run.end);
    }
    dl_->AddText(run.font, run.size, P(xDip, yDip), Col(color), run.text, run.end);
}

void ImGuiOverlay::FillRect(float x0, float y0, float x1, float y1, Color c, float radiusDip) {
    dl_->AddRectFilled(P(x0, y0), P(x1, y1), Col(c), radiusDip * scale_);
}

const Color* ImGuiOverlay::SeverityColor(MetricId id) const noexcept {
    if (!model_->HasData()) {
        return nullptr;
    }
    switch (runtime_->severities[static_cast<std::size_t>(id)]) {
        case Severity::Critical: return &layout_->theme.critical;
        case Severity::Warning: return &layout_->theme.warning;
        default: return nullptr;
    }
}

std::wstring_view ImGuiOverlay::LabelOf(const Widget& w) const noexcept {
    return w.label.empty() ? runtime_->strings.MetricShort(w.metric) : std::wstring_view(w.label);
}

// ------------------------------------------------------------------ build -----------

ImDrawData* ImGuiOverlay::Build(const Layout& layout, const TelemetryModel& model, const RuntimeState& runtime, std::uint32_t width,
                                std::uint32_t height, float uiScale, float deltaSeconds) {
    ImGui::SetCurrentContext(context_);
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(static_cast<float>(width), static_cast<float>(height));
    io.DeltaTime = std::max(deltaSeconds, 1.0f / 1000.0f);
    ImGui::NewFrame();

    layout_ = &layout;
    model_ = &model;
    runtime_ = &runtime;
    arenaUsed_ = 0;
    scale_ = static_cast<float>(layout.canvas.scale) * std::max(0.25f, uiScale);
    opacity_ = static_cast<float>(layout.canvas.opacity);

    // Anchor inside the back buffer; offsets point inward from the anchored edges.
    const float cw = static_cast<float>(layout.canvas.width);
    const float ch = static_cast<float>(layout.canvas.height);
    const float pw = cw * scale_;
    const float ph = ch * scale_;
    const float ox = static_cast<float>(layout.canvas.offsetX) * scale_;
    const float oy = static_cast<float>(layout.canvas.offsetY) * scale_;
    const int anchor = static_cast<int>(layout.canvas.anchor);
    const int column = anchor % 3;
    const int row = anchor / 3;
    const auto fw = static_cast<float>(width);
    const auto fh = static_cast<float>(height);
    originX_ = column == 0 ? ox : column == 1 ? (fw - pw) / 2.0f + ox : fw - pw - ox;
    originY_ = row == 0 ? oy : row == 1 ? (fh - ph) / 2.0f + oy : fh - ph - oy;
    originX_ = std::floor(std::clamp(originX_, 0.0f, std::max(0.0f, fw - pw)));
    originY_ = std::floor(std::clamp(originY_, 0.0f, std::max(0.0f, fh - ph)));

    dl_ = ImGui::GetForegroundDrawList();
    const Theme& theme = layout.theme;
    if (const float strength = theme.BackgroundStrength(); strength > 0.0f) {
        const float r = static_cast<float>(theme.cornerRadius) * scale_;
        dl_->AddRectFilled(P(0, 0), P(cw, ch), Col(WithAlpha(theme.background, theme.background.a * strength)), r);
        dl_->AddRect(P(0, 0), P(cw, ch), Col(WithAlpha(theme.border, theme.border.a * strength)), r, 0, 1.0f);
    }
    for (const Widget& w : layout.widgets) {
        if (!w.visible) {
            continue;
        }
        const auto x = static_cast<float>(w.x);
        const auto y = static_cast<float>(w.y);
        const auto wd = static_cast<float>(std::max(1.0, w.width));
        const auto h = static_cast<float>(std::max(1.0, w.height));
        dl_->PushClipRect(P(x, y), P(x + wd, y + h), true);
        switch (w.kind) {
            case WidgetKind::Text: DrawTextWidget(w, x, y, wd, h); break;
            case WidgetKind::ProgressBar: DrawProgress(w, x, y, wd, h); break;
            case WidgetKind::Sparkline: DrawSparkline(w, x, y, wd, h); break;
            case WidgetKind::FrameTimeGraph: DrawFrameGraph(w, x, y, wd, h); break;
            case WidgetKind::Bottleneck: DrawBottleneck(w, x, y, wd, h); break;
        }
        dl_->PopClipRect();
    }
    DrawBadges(cw, ch);
    ImGui::Render();
    return ImGui::GetDrawData();
}

// ------------------------------------------------------------------ widgets ---------

void ImGuiOverlay::DrawTextWidget(const Widget& w, float x, float y, float wd, float h) {
    const MetricDefinition& def = GetMetric(w.metric);
    const float value = model_->Read(w.metric);
    const Color* severity = SeverityColor(w.metric);
    const Color valueColor = severity != nullptr ? *severity : w.color.value_or(layout_->theme.text);
    ValueText valueText;
    AppendNumber(valueText, value, w.format.empty() ? def.defaultFormat : std::wstring_view(w.format), runtime_->culture);

    const auto fs = static_cast<float>(w.fontSize);
    const std::wstring_view labelText = LabelOf(w);
    const Run label = w.showLabel ? Text(labelText, fs * 0.72f, SemiBold) : Run{};
    const Run val = Text(valueText.View(), fs, Bold);
    const bool unitInLabel = w.showLabel && EqualsIgnoreCase(labelText, def.unit);
    const Run unit = w.showUnit && !unitInLabel && !def.unit.empty() && std::isfinite(value) ? Text(def.unit, fs * 0.62f, Normal) : Run{};

    const float gap = fs * 0.4f;
    const float total = (label ? label.width + gap : 0.0f) + val.width + (unit ? unit.width + 3.0f : 0.0f);
    float cx = x + 2.0f;
    if (w.align == TextAlign::Center) {
        cx = x + (wd - total) / 2.0f;
    } else if (w.align == TextAlign::Right) {
        cx = x + wd - total - 2.0f;
    }
    const float baseline = y + (h - val.height) / 2.0f + val.baseline;
    if (label) {
        Draw(label, cx, baseline - label.baseline, layout_->theme.muted);
        cx += label.width + gap;
    }
    Draw(val, cx, baseline - val.baseline, valueColor);
    cx += val.width + 3.0f;
    if (unit) {
        Draw(unit, cx, baseline - unit.baseline, layout_->theme.muted);
    }
}

void ImGuiOverlay::DrawProgress(const Widget& w, float x, float y, float wd, float h) {
    const MetricDefinition& def = GetMetric(w.metric);
    const float value = model_->Read(w.metric);
    const float radius = std::min(h / 2.0f, std::max(3.0f, static_cast<float>(layout_->theme.cornerRadius) * 0.6f));
    FillRect(x, y, x + wd, y + h, kTrack, radius);
    const double span = w.barMax - w.barMin;
    if (std::isfinite(value) && span > 0) {
        const double fraction = std::clamp((value - w.barMin) / span, 0.0, 1.0);
        if (fraction > 0) {
            const Color* severity = SeverityColor(w.metric);
            const Color bar = severity != nullptr ? *severity : w.color.value_or(layout_->theme.accent);
            FillRect(x, y, x + std::max(radius * 2.0f, static_cast<float>(wd * fraction)), y + h, Faded(bar, 0xD9), radius);
        }
    }
    const float fs = std::min(static_cast<float>(w.fontSize), h * 0.72f);
    if (w.showLabel) {
        const Run label = Text(LabelOf(w), fs * 0.85f, SemiBold);
        Draw(label, x + 8.0f, y + (h - label.height) / 2.0f, layout_->theme.text);
    }
    if (w.showValue) {
        ValueText text;
        AppendNumber(text, value, w.format.empty() ? def.defaultFormat : std::wstring_view(w.format), runtime_->culture);
        if (std::isfinite(value) && !def.unit.empty()) {
            text.Append(L' ');
            text.Append(def.unit);
        }
        const Run val = Text(text.View(), fs, Bold);
        Draw(val, x + wd - val.width - 8.0f, y + (h - val.height) / 2.0f, layout_->theme.text);
    }
}

void ImGuiOverlay::DrawSparkline(const Widget& w, float x, float y, float wd, float h) {
    const MetricDefinition& def = GetMetric(w.metric);
    float header = 0;
    if (w.showLabel || w.showValue) {
        const float fs = static_cast<float>(w.fontSize) * 0.8f;
        header = fs * 1.45f;
        if (w.showLabel) {
            Draw(Text(LabelOf(w), fs, SemiBold), x + 2.0f, y, layout_->theme.muted);
        }
        if (w.showValue) {
            const float current = model_->Read(w.metric);
            ValueText text;
            AppendNumber(text, current, def.defaultFormat, runtime_->culture);
            if (std::isfinite(current)) {
                text.Append(L' ');
                text.Append(def.unit);
            }
            const Run val = Text(text.View(), fs, Bold);
            const Color* severity = SeverityColor(w.metric);
            Draw(val, x + wd - val.width - 2.0f, y, severity != nullptr ? *severity : layout_->theme.text);
        }
    }
    const float gy0 = y + header;
    const float gy1 = gy0 + std::max(4.0f, h - header);
    const auto wanted = static_cast<std::size_t>(
        std::clamp(w.historySeconds * model_->SamplesPerSecond(), 2.0, static_cast<double>(TelemetryModel::kHistoryCapacity)));
    const std::size_t n = model_->CopyHistory(w.metric, std::span<float>(samples_.data(), wanted));
    if (n < 2) {
        return;
    }
    double min = std::numeric_limits<double>::max();
    double max = std::numeric_limits<double>::lowest();
    for (std::size_t i = 0; i < n; ++i) {
        if (std::isfinite(samples_[i])) {
            min = std::min(min, static_cast<double>(samples_[i]));
            max = std::max(max, static_cast<double>(samples_[i]));
        }
    }
    if (min > max) {
        min = 0;
        max = 1;
    }
    const double pad = std::max((max - min) * 0.15, std::fabs(max) * 0.02 + 0.5);
    DrawSeries(n, wanted, x, gy0, x + wd, gy1, w.rangeMin.value_or(std::max(0.0, min - pad)), w.rangeMax.value_or(max + pad),
               w.color.value_or(layout_->theme.info), w.fill);
}

void ImGuiOverlay::DrawFrameGraph(const Widget& w, float x, float y, float wd, float h) {
    float header = 0;
    if (w.showLabel) {
        const float fs = static_cast<float>(w.fontSize) * 0.8f;
        header = fs * 1.45f;
        Draw(Text(w.label.empty() ? runtime_->strings.FrameTimeLabel() : std::wstring_view(w.label), fs, SemiBold), x + 2.0f, y,
             layout_->theme.muted);
        const float ft = model_->Read(MetricId::FrameTime);
        ValueText text;
        AppendNumber(text, ft, L"0.00", runtime_->culture);
        if (std::isfinite(ft)) {
            text.Append(L" ms");
        }
        const Run val = Text(text.View(), fs, Bold);
        const Color* severity = SeverityColor(MetricId::FrameTime);
        Draw(val, x + wd - val.width - 2.0f, y, severity != nullptr ? *severity : layout_->theme.text);
    }
    const float gy0 = y + header;
    const float gy1 = gy0 + std::max(4.0f, h - header);
    FillRect(x, gy0, x + wd, gy1, kGraphPanel, 4.0f);

    const auto wanted = static_cast<std::size_t>(std::clamp(w.historyFrames, 16, static_cast<int>(TelemetryModel::kFrameCapacity)));
    const std::size_t n = model_->CopyFrames(std::span<float>(samples_.data(), wanted), std::span<std::uint8_t>(flags_.data(), wanted));
    double maxMs = w.maxMs;
    if (maxMs <= 0) {
        float peak = 0;
        for (std::size_t i = 0; i < n; ++i) {
            if (std::isfinite(samples_[i])) peak = std::max(peak, samples_[i]);
        }
        maxMs = std::max(20.0, peak * 1.15);
    }
    if (w.showReferenceLines) {
        ReferenceLine(x, gy0, x + wd, gy1, maxMs, 1000.0 / 60.0, L"60");
        ReferenceLine(x, gy0, x + wd, gy1, maxMs, 1000.0 / 30.0, L"30");
    }
    if (n < 2) {
        return;
    }
    DrawSeries(n, wanted, x, gy0, x + wd, gy1, 0.0, maxMs, w.color.value_or(layout_->theme.good), true);
    if (w.showStutters) {
        const float step = wd / static_cast<float>(wanted - 1);
        const float x0 = x + wd - static_cast<float>(n - 1) * step;
        const ImU32 color = Col(layout_->theme.warning);
        for (std::size_t i = 0; i < n; ++i) {
            if (flags_[i] != 0) {
                const float px = x0 + static_cast<float>(i) * step;
                const float py = gy1 - static_cast<float>(std::clamp(samples_[i] / maxMs, 0.0, 1.0)) * (gy1 - gy0);
                dl_->AddLine(P(px, gy1), P(px, py), color, 1.5f * scale_);
                dl_->AddCircleFilled(P(px, py), 2.2f * scale_, color, 12);
            }
        }
    }
}

void ImGuiOverlay::DrawBottleneck(const Widget& w, float x, float y, float wd, float h) {
    (void)wd;
    const BottleneckResult& result = model_->Bottleneck();
    const Theme& t = layout_->theme;
    Color chip = t.muted;
    switch (result.kind) {
        case BottleneckKind::Gpu: chip = t.info; break;
        case BottleneckKind::Cpu: chip = t.accent; break;
        case BottleneckKind::FrameLimited:
        case BottleneckKind::Balanced: chip = t.good; break;
        default: break;
    }
    const auto fs = static_cast<float>(w.fontSize);
    float cx = x + 2.0f;
    if (w.showLabel) {
        const Run caption = Text(w.label.empty() ? runtime_->strings.BottleneckCaption() : std::wstring_view(w.label), fs * 0.72f, SemiBold);
        Draw(caption, cx, y + (h - caption.height) / 2.0f, t.muted);
        cx += caption.width + 8.0f;
    }
    const Run kind = Text(runtime_->strings.Bottleneck(result.kind), fs * 0.9f, Bold);
    const float chipHeight = std::min(h - 4.0f, kind.height + 6.0f);
    const float top = y + (h - chipHeight) / 2.0f;
    const float right = cx + kind.width + 18.0f;
    dl_->AddRectFilled(P(cx, top), P(right, top + chipHeight), Col(Faded(chip, 0x4D)), chipHeight / 2.0f * scale_);
    dl_->AddRect(P(cx, top), P(right, top + chipHeight), Col(chip), chipHeight / 2.0f * scale_, 0, 1.0f);
    Draw(kind, cx + 9.0f, top + (chipHeight - kind.height) / 2.0f, t.text);
    if (w.showDetails && result.kind != BottleneckKind::NoData) {
        ValueText gpu;
        AppendNumber(gpu, result.gpuLoad, L"0", runtime_->culture);
        gpu.Append(L'%');
        ValueText cpu;
        AppendNumber(cpu, result.cpuMaxCoreLoad, L"0", runtime_->culture);
        cpu.Append(L'%');
        ValueText details;
        AppendFormat2(details, runtime_->strings.BottleneckDetails(), gpu.View(), cpu.View());
        const Run d = Text(details.View(), fs * 0.72f, Normal);
        Draw(d, right + 8.0f, y + (h - d.height) / 2.0f, t.muted);
    }
}

// ------------------------------------------------------------------ helpers ---------

void ImGuiOverlay::DrawSeries(std::size_t count, std::size_t slots, float x0, float y0, float x1, float y1, double min, double max, Color color,
                              bool fill) {
    double range = max - min;
    if (range <= 0) {
        range = 1;
    }
    const float step = (x1 - x0) / static_cast<float>(std::max<std::size_t>(1, slots - 1));
    const float start = x1 - static_cast<float>(count - 1) * step;
    const float h = y1 - y0;
    const ImU32 line = Col(color);
    const ImU32 area = Col(Faded(color, 0x33));
    const ImVec2 bottomLeft = P(0, y1);

    // Contiguous finite runs become one polyline (+ quads for the filled area).
    std::size_t runStart = 0;
    std::size_t points = 0;
    auto flush = [&]() {
        if (points >= 2) {
            if (fill) {
                const ImDrawListFlags saved = dl_->Flags;
                dl_->Flags &= ~ImDrawListFlags_AntiAliasedFill;  // adjacent quads without seams
                for (std::size_t i = runStart; i + 1 < runStart + points; ++i) {
                    const ImVec2 a = points_[i];
                    const ImVec2 b = points_[i + 1];
                    dl_->AddQuadFilled(a, b, ImVec2(b.x, bottomLeft.y), ImVec2(a.x, bottomLeft.y), area);
                }
                dl_->Flags = saved;
            }
            dl_->AddPolyline(points_.data() + runStart, static_cast<int>(points), line, ImDrawFlags_None, 1.6f * scale_);
        }
        points = 0;
    };
    for (std::size_t i = 0; i < count; ++i) {
        const float v = samples_[i];
        if (!std::isfinite(v)) {
            flush();
            continue;
        }
        if (points == 0) {
            runStart = i;
        }
        const float px = start + static_cast<float>(i) * step;
        const float py = y1 - static_cast<float>(std::clamp((v - min) / range, 0.0, 1.0)) * h;
        points_[runStart + points] = P(px, py);
        ++points;
    }
    flush();
}

void ImGuiOverlay::ReferenceLine(float gx0, float gy0, float gx1, float gy1, double maxMs, double ms, std::wstring_view label) {
    if (ms >= maxMs) {
        return;
    }
    const float y = gy1 - static_cast<float>(ms / maxMs) * (gy1 - gy0);
    const ImU32 color = Col(Faded(layout_->theme.muted, 0x66));
    for (float x = gx0; x < gx1; x += 7.0f) {
        dl_->AddLine(P(x, y), P(std::min(x + 4.0f, gx1), y), color, 1.0f);
    }
    const Run text = Text(label, 9.0f, Normal);
    Draw(text, gx0 + 3.0f, y - text.height, Faded(layout_->theme.muted, 0xAA));
}

void ImGuiOverlay::DrawBadges(float canvasWidth, float canvasHeight) {
    const std::uint64_t now = UtcNowTicks();
    const Theme& t = layout_->theme;
    if (runtime_->benchmarkRecording) {
        ValueText text;
        text.Append(runtime_->recordingLabel);
        text.Append(L' ');
        AppendElapsed(text, runtime_->benchmarkStartTicks, now);
        const Run run = Text(text.View(), 11.0f, Bold);
        const float h = run.height + 6.0f;
        const float w = run.width + 26.0f;
        const float left = canvasWidth - w - 6.0f;
        dl_->AddRectFilled(P(left, 6.0f), P(canvasWidth - 6.0f, 6.0f + h), Col(Faded(t.critical, 0xD9)), h / 2.0f * scale_);
        if ((now / 5'000'000ULL) % 2 == 0) {
            dl_->AddCircleFilled(P(left + 10.0f, 6.0f + h / 2.0f), 3.5f * scale_, Col(Rgb(0xFFFFFF)), 12);
        }
        Draw(run, left + 18.0f, 9.0f, Rgb(0xFFFFFF));
    }
    if (runtime_->NoticeActive(now)) {
        const Run run = Text(runtime_->noticeText, 12.0f, SemiBold);
        const float h = run.height + 8.0f;
        const float w = std::min(canvasWidth - 12.0f, run.width + 24.0f);
        const float x = (canvasWidth - w) / 2.0f;
        const float top = canvasHeight - h - 6.0f;
        const Color edge = runtime_->noticeSeverity == Severity::Critical  ? t.critical
                           : runtime_->noticeSeverity == Severity::Warning ? t.warning
                                                                           : t.accent;
        dl_->AddRectFilled(P(x, top), P(x + w, top + h), Col(Rgb(0x0F172A, 0xF0 / 255.0f)), h / 2.0f * scale_);
        dl_->AddRect(P(x, top), P(x + w, top + h), Col(edge), h / 2.0f * scale_, 0, 1.5f);
        dl_->PushClipRect(P(x, top), P(x + w, top + h), true);
        Draw(run, x + 12.0f, top + 4.0f, t.text);
        dl_->PopClipRect();
    }
}

}  // namespace zelora::hook
