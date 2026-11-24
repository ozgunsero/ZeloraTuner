#include "Zelora/Overlay/WidgetRenderer.h"

#include <windows.h>

#include <algorithm>
#include <cmath>

namespace zelora::overlay {

using Microsoft::WRL::ComPtr;

namespace {

constexpr std::size_t kMaxFormats = 48;
constexpr std::size_t kMaxLayouts = 256;
constexpr DWRITE_FONT_WEIGHT kSemiBold = DWRITE_FONT_WEIGHT_SEMI_BOLD;
constexpr DWRITE_FONT_WEIGHT kBold = DWRITE_FONT_WEIGHT_BOLD;
constexpr DWRITE_FONT_WEIGHT kNormal = DWRITE_FONT_WEIGHT_NORMAL;

// Palette constants shared with the hub (Palette.cs): track = #2EF8FAFC, graph panel = white @ 0x0C.
constexpr Color kTrack = Rgb(0xF8FAFC, 0x2E / 255.0f);
constexpr Color kGraphPanel = Rgb(0xF8FAFC, 0x0C / 255.0f);

D2D1_COLOR_F ToD2D(Color c) noexcept { return D2D1::ColorF(c.r, c.g, c.b, c.a); }
constexpr Color Faded(Color c, std::uint8_t alpha) noexcept { return WithAlpha(c, alpha / 255.0f); }

bool EqualsIgnoreCase(std::wstring_view a, std::wstring_view b) noexcept {
    return !a.empty() && a.size() == b.size() &&
           CompareStringOrdinal(a.data(), static_cast<int>(a.size()), b.data(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

std::wstring_view Trim(std::wstring_view s) noexcept {
    while (!s.empty() && (s.front() == L' ' || s.front() == L'\t')) s.remove_prefix(1);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'\t')) s.remove_suffix(1);
    return s;
}

float Width(const D2D1_RECT_F& r) noexcept { return r.right - r.left; }
float Height(const D2D1_RECT_F& r) noexcept { return r.bottom - r.top; }

}  // namespace

HRESULT WidgetRenderer::Bind(ID2D1Factory1* factory, IDWriteFactory* dwrite, ID2D1DeviceContext* context) {
    factory_ = factory;
    dwrite_ = dwrite;
    brush_.Reset();
    HRESULT hr = context->CreateSolidColorBrush(D2D1::ColorF(1, 1, 1, 1), &brush_);
    if (FAILED(hr)) {
        return hr;
    }
    if (dashStroke_ == nullptr) {
        const float dashes[] = {4.0f, 3.0f};
        hr = factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT, D2D1_CAP_STYLE_FLAT,
                                                                     D2D1_LINE_JOIN_MITER, 10.0f, D2D1_DASH_STYLE_CUSTOM, 0.0f),
                                         dashes, 2, &dashStroke_);
        if (FAILED(hr)) {
            return hr;
        }
    }
    if (roundStroke_ == nullptr) {
        hr = factory_->CreateStrokeStyle(D2D1::StrokeStyleProperties(D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                                                                     D2D1_LINE_JOIN_ROUND, 10.0f, D2D1_DASH_STYLE_SOLID, 0.0f),
                                         nullptr, 0, &roundStroke_);
    }
    return hr;
}

void WidgetRenderer::ReleaseDeviceResources() noexcept { brush_.Reset(); }

void WidgetRenderer::SurfaceSize(const Layout& layout, float dpi, std::uint32_t& width, std::uint32_t& height) noexcept {
    const double factor = layout.canvas.scale * dpi / 96.0;
    width = static_cast<std::uint32_t>(std::max(1.0, std::ceil(layout.canvas.width * factor)));
    height = static_cast<std::uint32_t>(std::max(1.0, std::ceil(layout.canvas.height * factor)));
}

// ------------------------------------------------------------------ text cache ------

void WidgetRenderer::ResolveFont(const Theme& theme, std::wstring_view language) {
    const wchar_t* locale = language == L"tr" ? L"tr-tr" : language == L"de" ? L"de-de" : L"en-us";
    if (theme.fontFamily == fontInput_ && locale_ == locale) {
        return;
    }
    fontInput_ = theme.fontFamily;
    locale_ = locale;
    fontFamily_ = L"Segoe UI";
    ComPtr<IDWriteFontCollection> fonts;
    if (SUCCEEDED(dwrite_->GetSystemFontCollection(&fonts, FALSE))) {
        std::wstring_view rest = fontInput_;
        while (!rest.empty()) {
            const std::size_t comma = rest.find(L',');
            const std::wstring candidate(Trim(rest.substr(0, comma)));
            rest = comma == std::wstring_view::npos ? std::wstring_view() : rest.substr(comma + 1);
            UINT32 index = 0;
            BOOL exists = FALSE;
            if (!candidate.empty() && SUCCEEDED(fonts->FindFamilyName(candidate.c_str(), &index, &exists)) && exists) {
                fontFamily_ = candidate;
                break;
            }
        }
    }
    layouts_.clear();
    formats_.clear();
}

IDWriteTextFormat* WidgetRenderer::Format(float size, DWRITE_FONT_WEIGHT weight) {
    size = std::max(1.0f, std::round(size * 4.0f) / 4.0f);
    for (FormatEntry& e : formats_) {
        if (e.size == size && e.weight == weight) {
            e.lastUse = useClock_;
            return e.format.Get();
        }
    }
    ComPtr<IDWriteTextFormat> format;
    if (FAILED(dwrite_->CreateTextFormat(fontFamily_.c_str(), nullptr, weight, DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, size,
                                         locale_.c_str(), &format))) {
        return nullptr;
    }
    format->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
    if (formats_.size() >= kMaxFormats) {
        auto victim = std::min_element(formats_.begin(), formats_.end(), [](const FormatEntry& a, const FormatEntry& b) { return a.lastUse < b.lastUse; });
        IDWriteTextFormat* dead = victim->format.Get();
        std::erase_if(layouts_, [dead](const LayoutEntry& l) { return l.format == dead; });
        formats_.erase(victim);
    }
    FormatEntry& entry = formats_.emplace_back();
    entry.family = fontFamily_;
    entry.size = size;
    entry.weight = weight;
    entry.format = format;
    entry.lastUse = useClock_;
    return entry.format.Get();
}

WidgetRenderer::TextRun WidgetRenderer::Text(std::wstring_view text, float size, DWRITE_FONT_WEIGHT weight) {
    ++useClock_;
    IDWriteTextFormat* format = Format(size, weight);
    if (format == nullptr) {
        return {};
    }
    if (text.size() > 127) {
        text = text.substr(0, 127);
    }
    for (LayoutEntry& e : layouts_) {
        if (e.format == format && e.text.View() == text) {
            e.lastUse = useClock_;
            return e.run;
        }
    }
    ComPtr<IDWriteTextLayout> layout;
    if (FAILED(dwrite_->CreateTextLayout(text.data(), static_cast<UINT32>(text.size()), format, 8192.0f, 2048.0f, &layout))) {
        return {};
    }
    DWRITE_TEXT_METRICS metrics{};
    layout->GetMetrics(&metrics);
    DWRITE_LINE_METRICS line{};
    UINT32 lines = 0;
    layout->GetLineMetrics(&line, 1, &lines);

    LayoutEntry* slot = nullptr;
    if (layouts_.size() < kMaxLayouts) {
        slot = &layouts_.emplace_back();
    } else {
        slot = &*std::min_element(layouts_.begin(), layouts_.end(), [](const LayoutEntry& a, const LayoutEntry& b) { return a.lastUse < b.lastUse; });
    }
    slot->text.Assign(text);
    slot->format = format;
    slot->layout = layout;
    slot->lastUse = useClock_;
    slot->run.layout = slot->layout.Get();
    slot->run.width = metrics.width;
    slot->run.widthTrailing = metrics.widthIncludingTrailingWhitespace;
    slot->run.height = metrics.height;
    slot->run.baseline = line.baseline;
    return slot->run;
}

// ------------------------------------------------------------------ primitives ------

void WidgetRenderer::Fill(ID2D1DeviceContext* dc, const D2D1_RECT_F& r, Color c, float radius) {
    brush_->SetColor(ToD2D(c));
    if (radius > 0) {
        dc->FillRoundedRectangle(D2D1::RoundedRect(r, radius, radius), brush_.Get());
    } else {
        dc->FillRectangle(r, brush_.Get());
    }
}

void WidgetRenderer::Draw(ID2D1DeviceContext* dc, TextRun run, float x, float y, Color c) {
    if (!run) {
        return;
    }
    if (!theme_->showBackground) {
        // Without a panel behind it, a soft shadow keeps text readable over bright scenes.
        brush_->SetColor(D2D1::ColorF(0, 0, 0, 0.6f * c.a));
        dc->DrawTextLayout(D2D1::Point2F(x + 1.0f, y + 1.0f), run.layout, brush_.Get());
    }
    brush_->SetColor(ToD2D(c));
    dc->DrawTextLayout(D2D1::Point2F(x, y), run.layout, brush_.Get());
}

Severity WidgetRenderer::SeverityOf(MetricId id) const noexcept {
    return model_->HasData() ? runtime_->severities[static_cast<std::size_t>(id)] : Severity::Normal;
}

const Color* WidgetRenderer::SeverityColor(MetricId id) const noexcept {
    switch (SeverityOf(id)) {
        case Severity::Critical: return &colors_.critical;
        case Severity::Warning: return &colors_.warning;
        default: return nullptr;
    }
}

std::wstring_view WidgetRenderer::LabelOf(const Widget& w) const noexcept {
    return w.label.empty() ? runtime_->strings.MetricShort(w.metric) : std::wstring_view(w.label);
}

void WidgetRenderer::FormatValue(ValueText& out, float value, std::wstring_view format) const noexcept {
    AppendNumber(out, value, format, runtime_->culture);
}

// ------------------------------------------------------------------ render ----------

void WidgetRenderer::Render(ID2D1DeviceContext* dc, const Layout& layout, const TelemetryModel& model, const RuntimeState& runtime) {
    if (brush_ == nullptr || dwrite_ == nullptr) {
        return;
    }
    const Theme& theme = layout.theme;
    theme_ = &theme;
    model_ = &model;
    runtime_ = &runtime;
    colors_ = {theme.text, theme.muted, theme.accent, theme.good, theme.info, theme.warning, theme.critical};
    ResolveFont(theme, runtime.language);

    D2D1_MATRIX_3X2_F previous{};
    dc->GetTransform(&previous);
    const auto scale = static_cast<float>(layout.canvas.scale);
    dc->SetTransform(D2D1::Matrix3x2F::Scale(scale, scale) * previous);

    const auto opacity = static_cast<float>(layout.canvas.opacity);
    const bool layer = opacity < 0.999f;
    if (layer) {
        dc->PushLayer(D2D1::LayerParameters1(D2D1::InfiniteRect(), nullptr, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE, D2D1::IdentityMatrix(), opacity,
                                             nullptr, D2D1_LAYER_OPTIONS1_NONE),
                      nullptr);
    }

    const auto cw = static_cast<float>(layout.canvas.width);
    const auto ch = static_cast<float>(layout.canvas.height);
    if (theme.showBackground) {
        const auto radius = static_cast<float>(theme.cornerRadius);
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, cw - 0.5f, ch - 0.5f), radius, radius);
        brush_->SetColor(ToD2D(theme.background));
        dc->FillRoundedRectangle(rr, brush_.Get());
        brush_->SetColor(ToD2D(theme.border));
        dc->DrawRoundedRectangle(rr, brush_.Get(), 1.0f);
    }

    for (const Widget& w : layout.widgets) {
        if (!w.visible) {
            continue;
        }
        const auto x = static_cast<float>(w.x);
        const auto y = static_cast<float>(w.y);
        const D2D1_RECT_F r = D2D1::RectF(x, y, x + static_cast<float>(std::max(1.0, w.width)), y + static_cast<float>(std::max(1.0, w.height)));
        dc->PushAxisAlignedClip(r, D2D1_ANTIALIAS_MODE_ALIASED);
        switch (w.kind) {
            case WidgetKind::Text: DrawTextWidget(dc, w, r); break;
            case WidgetKind::ProgressBar: DrawProgress(dc, w, r); break;
            case WidgetKind::Sparkline: DrawSparkline(dc, w, r); break;
            case WidgetKind::FrameTimeGraph: DrawFrameGraph(dc, w, r); break;
            case WidgetKind::Bottleneck: DrawBottleneck(dc, w, r); break;
        }
        dc->PopAxisAlignedClip();
    }

    DrawBadges(dc, cw, ch);

    if (layer) {
        dc->PopLayer();
    }
    dc->SetTransform(previous);
}

// ------------------------------------------------------------------ widgets ---------

void WidgetRenderer::DrawTextWidget(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r) {
    const MetricDefinition& def = GetMetric(w.metric);
    const float value = model_->Read(w.metric);
    const Color* severity = SeverityColor(w.metric);
    const Color valueColor = severity != nullptr ? *severity : w.color.value_or(colors_.text);
    ValueText valueText;
    FormatValue(valueText, value, w.format.empty() ? def.defaultFormat : std::wstring_view(w.format));

    const auto fs = static_cast<float>(w.fontSize);
    const std::wstring_view labelText = LabelOf(w);
    const TextRun label = w.showLabel ? Text(labelText, fs * 0.72f, kSemiBold) : TextRun{};
    const TextRun val = Text(valueText.View(), fs, kBold);
    // "FPS 140 FPS" -> "FPS 140": skip the unit when the caption already says it.
    const bool unitInLabel = w.showLabel && EqualsIgnoreCase(labelText, def.unit);
    const TextRun unit = w.showUnit && !unitInLabel && !def.unit.empty() && std::isfinite(value) ? Text(def.unit, fs * 0.62f, kNormal) : TextRun{};

    const float gap = fs * 0.4f;
    const float total = (label ? label.widthTrailing + gap : 0.0f) + val.widthTrailing + (unit ? unit.widthTrailing + 3.0f : 0.0f);
    float x = r.left + 2.0f;
    if (w.align == TextAlign::Center) {
        x = r.left + (Width(r) - total) / 2.0f;
    } else if (w.align == TextAlign::Right) {
        x = r.right - total - 2.0f;
    }
    const float baseline = r.top + (Height(r) - val.height) / 2.0f + val.baseline;
    if (label) {
        Draw(dc, label, x, baseline - label.baseline, colors_.muted);
        x += label.widthTrailing + gap;
    }
    Draw(dc, val, x, baseline - val.baseline, valueColor);
    x += val.widthTrailing + 3.0f;
    if (unit) {
        Draw(dc, unit, x, baseline - unit.baseline, colors_.muted);
    }
}

void WidgetRenderer::DrawProgress(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r) {
    const MetricDefinition& def = GetMetric(w.metric);
    const float value = model_->Read(w.metric);
    const float radius = std::min(Height(r) / 2.0f, std::max(3.0f, static_cast<float>(theme_->cornerRadius) * 0.6f));
    Fill(dc, r, kTrack, radius);
    const double span = w.barMax - w.barMin;
    if (std::isfinite(value) && span > 0) {
        const double fraction = std::clamp((value - w.barMin) / span, 0.0, 1.0);
        if (fraction > 0) {
            const Color* severity = SeverityColor(w.metric);
            const Color bar = severity != nullptr ? *severity : w.color.value_or(colors_.accent);
            const float width = std::max(radius * 2.0f, static_cast<float>(Width(r) * fraction));
            Fill(dc, D2D1::RectF(r.left, r.top, r.left + width, r.bottom), Faded(bar, 0xD9), radius);
        }
    }
    const float fs = std::min(static_cast<float>(w.fontSize), Height(r) * 0.72f);
    if (w.showLabel) {
        const TextRun label = Text(LabelOf(w), fs * 0.85f, kSemiBold);
        Draw(dc, label, r.left + 8.0f, r.top + (Height(r) - label.height) / 2.0f, colors_.text);
    }
    if (w.showValue) {
        ValueText text;
        FormatValue(text, value, w.format.empty() ? def.defaultFormat : std::wstring_view(w.format));
        if (std::isfinite(value) && !def.unit.empty()) {
            text.Append(L' ');
            text.Append(def.unit);
        }
        const TextRun val = Text(text.View(), fs, kBold);
        Draw(dc, val, r.right - val.width - 8.0f, r.top + (Height(r) - val.height) / 2.0f, colors_.text);
    }
}

void WidgetRenderer::DrawSparkline(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r) {
    const MetricDefinition& def = GetMetric(w.metric);
    float header = 0;
    if (w.showLabel || w.showValue) {
        const float fs = static_cast<float>(w.fontSize) * 0.8f;
        header = fs * 1.45f;
        if (w.showLabel) {
            Draw(dc, Text(LabelOf(w), fs, kSemiBold), r.left + 2.0f, r.top, colors_.muted);
        }
        if (w.showValue) {
            const float current = model_->Read(w.metric);
            ValueText text;
            FormatValue(text, current, def.defaultFormat);
            if (std::isfinite(current)) {
                text.Append(L' ');
                text.Append(def.unit);
            }
            const TextRun val = Text(text.View(), fs, kBold);
            const Color* severity = SeverityColor(w.metric);
            Draw(dc, val, r.right - val.width - 2.0f, r.top, severity != nullptr ? *severity : colors_.text);
        }
    }
    const D2D1_RECT_F graph = D2D1::RectF(r.left, r.top + header, r.right, r.top + header + std::max(4.0f, Height(r) - header));
    const auto wanted = static_cast<std::size_t>(std::clamp(w.historySeconds * model_->SamplesPerSecond(), 2.0,
                                                            static_cast<double>(TelemetryModel::kHistoryCapacity)));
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
    const double lo = w.rangeMin.value_or(std::max(0.0, min - pad));
    const double hi = w.rangeMax.value_or(max + pad);
    DrawSeries(dc, n, wanted, graph, lo, hi, w.color.value_or(colors_.info), w.fill);
}

void WidgetRenderer::DrawFrameGraph(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r) {
    float header = 0;
    if (w.showLabel) {
        const float fs = static_cast<float>(w.fontSize) * 0.8f;
        header = fs * 1.45f;
        const std::wstring_view label = w.label.empty() ? runtime_->strings.FrameTimeLabel() : std::wstring_view(w.label);
        Draw(dc, Text(label, fs, kSemiBold), r.left + 2.0f, r.top, colors_.muted);
        const float ft = model_->Read(MetricId::FrameTime);
        ValueText text;
        FormatValue(text, ft, L"0.00");
        if (std::isfinite(ft)) {
            text.Append(L" ms");
        }
        const TextRun val = Text(text.View(), fs, kBold);
        const Color* severity = SeverityColor(MetricId::FrameTime);
        Draw(dc, val, r.right - val.width - 2.0f, r.top, severity != nullptr ? *severity : colors_.text);
    }
    const D2D1_RECT_F graph = D2D1::RectF(r.left, r.top + header, r.right, r.top + header + std::max(4.0f, Height(r) - header));
    Fill(dc, graph, kGraphPanel, 4.0f);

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
        ReferenceLine(dc, graph, maxMs, 1000.0 / 60.0, L"60");
        ReferenceLine(dc, graph, maxMs, 1000.0 / 30.0, L"30");
    }
    if (n < 2) {
        return;
    }
    DrawSeries(dc, n, wanted, graph, 0.0, maxMs, w.color.value_or(colors_.good), true);
    if (w.showStutters) {
        const float step = Width(graph) / static_cast<float>(wanted - 1);
        const float x0 = graph.right - static_cast<float>(n - 1) * step;
        brush_->SetColor(ToD2D(colors_.warning));
        for (std::size_t i = 0; i < n; ++i) {
            if (flags_[i] != 0) {
                const float x = x0 + static_cast<float>(i) * step;
                const float y = graph.bottom - static_cast<float>(std::clamp(samples_[i] / maxMs, 0.0, 1.0)) * Height(graph);
                dc->DrawLine(D2D1::Point2F(x, graph.bottom), D2D1::Point2F(x, y), brush_.Get(), 1.5f);
                dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(x, y), 2.2f, 2.2f), brush_.Get());
            }
        }
    }
}

void WidgetRenderer::DrawBottleneck(ID2D1DeviceContext* dc, const Widget& w, const D2D1_RECT_F& r) {
    const BottleneckResult& result = model_->Bottleneck();
    Color chip = colors_.muted;
    switch (result.kind) {
        case BottleneckKind::Gpu: chip = colors_.info; break;
        case BottleneckKind::Cpu: chip = colors_.accent; break;
        case BottleneckKind::FrameLimited:
        case BottleneckKind::Balanced: chip = colors_.good; break;
        default: break;
    }
    const auto fs = static_cast<float>(w.fontSize);
    float x = r.left + 2.0f;
    if (w.showLabel) {
        const std::wstring_view label = w.label.empty() ? runtime_->strings.BottleneckCaption() : std::wstring_view(w.label);
        const TextRun caption = Text(label, fs * 0.72f, kSemiBold);
        Draw(dc, caption, x, r.top + (Height(r) - caption.height) / 2.0f, colors_.muted);
        x += caption.width + 8.0f;
    }
    const TextRun kind = Text(runtime_->strings.Bottleneck(result.kind), fs * 0.9f, kBold);
    const float chipHeight = std::min(Height(r) - 4.0f, kind.height + 6.0f);
    const D2D1_RECT_F chipRect = D2D1::RectF(x, r.top + (Height(r) - chipHeight) / 2.0f, x + kind.width + 18.0f,
                                             r.top + (Height(r) - chipHeight) / 2.0f + chipHeight);
    const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(chipRect, chipHeight / 2.0f, chipHeight / 2.0f);
    brush_->SetColor(ToD2D(Faded(chip, 0x4D)));
    dc->FillRoundedRectangle(rr, brush_.Get());
    brush_->SetColor(ToD2D(chip));
    dc->DrawRoundedRectangle(rr, brush_.Get(), 1.0f);
    Draw(dc, kind, chipRect.left + 9.0f, chipRect.top + (chipHeight - kind.height) / 2.0f, colors_.text);

    if (w.showDetails && result.kind != BottleneckKind::NoData) {
        ValueText gpu;
        FormatValue(gpu, result.gpuLoad, L"0");
        gpu.Append(L'%');
        ValueText cpu;
        FormatValue(cpu, result.cpuMaxCoreLoad, L"0");
        cpu.Append(L'%');
        ValueText details;
        AppendFormat2(details, runtime_->strings.BottleneckDetails(), gpu.View(), cpu.View());
        const TextRun d = Text(details.View(), fs * 0.72f, kNormal);
        Draw(dc, d, chipRect.right + 8.0f, r.top + (Height(r) - d.height) / 2.0f, colors_.muted);
    }
}

// ------------------------------------------------------------------ helpers ---------

void WidgetRenderer::DrawSeries(ID2D1DeviceContext* dc, std::size_t count, std::size_t slots, const D2D1_RECT_F& area, double min, double max,
                                Color color, bool fill) {
    double range = max - min;
    if (range <= 0) {
        range = 1;
    }
    const float step = Width(area) / static_cast<float>(std::max<std::size_t>(1, slots - 1));
    const float x0 = area.right - static_cast<float>(count - 1) * step;
    const float h = Height(area);

    ComPtr<ID2D1PathGeometry> line;
    ComPtr<ID2D1GeometrySink> sink;
    if (FAILED(factory_->CreatePathGeometry(&line)) || FAILED(line->Open(&sink))) {
        return;
    }
    ComPtr<ID2D1PathGeometry> region;
    ComPtr<ID2D1GeometrySink> regionSink;
    if (fill && (FAILED(factory_->CreatePathGeometry(&region)) || FAILED(region->Open(&regionSink)))) {
        region.Reset();
        regionSink.Reset();
    }

    bool open = false;
    float lastX = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const float v = samples_[i];
        if (!std::isfinite(v)) {
            if (open) {
                sink->EndFigure(D2D1_FIGURE_END_OPEN);
                if (regionSink) {
                    regionSink->AddLine(D2D1::Point2F(lastX, area.bottom));
                    regionSink->EndFigure(D2D1_FIGURE_END_CLOSED);
                }
            }
            open = false;
            continue;
        }
        const float x = x0 + static_cast<float>(i) * step;
        const float y = area.bottom - static_cast<float>(std::clamp((v - min) / range, 0.0, 1.0)) * h;
        const D2D1_POINT_2F p = D2D1::Point2F(x, y);
        if (!open) {
            sink->BeginFigure(p, D2D1_FIGURE_BEGIN_HOLLOW);
            if (regionSink) {
                regionSink->BeginFigure(D2D1::Point2F(x, area.bottom), D2D1_FIGURE_BEGIN_FILLED);
                regionSink->AddLine(p);
            }
            open = true;
        } else {
            sink->AddLine(p);
            if (regionSink) {
                regionSink->AddLine(p);
            }
        }
        lastX = x;
    }
    if (open) {
        sink->EndFigure(D2D1_FIGURE_END_OPEN);
        if (regionSink) {
            regionSink->AddLine(D2D1::Point2F(lastX, area.bottom));
            regionSink->EndFigure(D2D1_FIGURE_END_CLOSED);
        }
    }
    sink->Close();
    if (regionSink) {
        regionSink->Close();
        brush_->SetColor(ToD2D(Faded(color, 0x33)));
        dc->FillGeometry(region.Get(), brush_.Get());
    }
    brush_->SetColor(ToD2D(color));
    dc->DrawGeometry(line.Get(), brush_.Get(), 1.6f, roundStroke_.Get());
}

void WidgetRenderer::DrawBadges(ID2D1DeviceContext* dc, float canvasWidth, float canvasHeight) {
    const std::uint64_t now = UtcNowTicks();
    if (runtime_->benchmarkRecording) {
        ValueText text;
        text.Append(runtime_->recordingLabel);
        text.Append(L' ');
        AppendElapsed(text, runtime_->benchmarkStartTicks, now);
        const TextRun run = Text(text.View(), 11.0f, kBold);
        const float h = run.height + 6.0f;
        const float w = run.width + 26.0f;
        const D2D1_RECT_F pill = D2D1::RectF(canvasWidth - w - 6.0f, 6.0f, canvasWidth - 6.0f, 6.0f + h);
        Fill(dc, pill, Faded(colors_.critical, 0xD9), h / 2.0f);
        brush_->SetColor(D2D1::ColorF(1, 1, 1, 1));
        // Blinking record dot (1 Hz) so a frozen frame is obvious.
        if ((now / 5'000'000ULL) % 2 == 0) {
            dc->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pill.left + 10.0f, pill.top + h / 2.0f), 3.5f, 3.5f), brush_.Get());
        }
        Draw(dc, run, pill.left + 18.0f, pill.top + 3.0f, Rgb(0xFFFFFF));
    }
    if (runtime_->NoticeActive(now)) {
        const TextRun run = Text(runtime_->noticeText, 12.0f, kSemiBold);
        const float h = run.height + 8.0f;
        const float w = std::min(canvasWidth - 12.0f, run.width + 24.0f);
        const float x = (canvasWidth - w) / 2.0f;
        const D2D1_RECT_F pill = D2D1::RectF(x, canvasHeight - h - 6.0f, x + w, canvasHeight - 6.0f);
        const Color edge = runtime_->noticeSeverity == Severity::Critical ? colors_.critical
                           : runtime_->noticeSeverity == Severity::Warning ? colors_.warning
                                                                           : colors_.accent;
        const D2D1_ROUNDED_RECT rr = D2D1::RoundedRect(pill, h / 2.0f, h / 2.0f);
        brush_->SetColor(ToD2D(Rgb(0x0F172A, 0xF0 / 255.0f)));
        dc->FillRoundedRectangle(rr, brush_.Get());
        brush_->SetColor(ToD2D(edge));
        dc->DrawRoundedRectangle(rr, brush_.Get(), 1.5f);
        dc->PushAxisAlignedClip(pill, D2D1_ANTIALIAS_MODE_ALIASED);
        Draw(dc, run, x + 12.0f, pill.top + 4.0f, colors_.text);
        dc->PopAxisAlignedClip();
    }
}

void WidgetRenderer::ReferenceLine(ID2D1DeviceContext* dc, const D2D1_RECT_F& graph, double maxMs, double ms, std::wstring_view label) {
    if (ms >= maxMs) {
        return;
    }
    const float y = graph.bottom - static_cast<float>(ms / maxMs) * Height(graph);
    brush_->SetColor(ToD2D(Faded(colors_.muted, 0x66)));
    dc->DrawLine(D2D1::Point2F(graph.left, y), D2D1::Point2F(graph.right, y), brush_.Get(), 1.0f, dashStroke_.Get());
    const TextRun text = Text(label, 9.0f, kNormal);
    Draw(dc, text, graph.left + 3.0f, y - text.height, Faded(colors_.muted, 0xAA));
}

}  // namespace zelora::overlay
