#include "Zelora/Overlay/OverlayModel.h"

#include <windows.h>

#include <cwchar>

#include <algorithm>
#include <cmath>

namespace zelora::overlay {

namespace {

bool EqualsIgnoreCase(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        const char x = a[i] >= 'A' && a[i] <= 'Z' ? static_cast<char>(a[i] + 32) : a[i];
        const char y = b[i] >= 'A' && b[i] <= 'Z' ? static_cast<char>(b[i] + 32) : b[i];
        if (x != y) {
            return false;
        }
    }
    return true;
}

double Number(const json::Value& obj, std::string_view key, double fallback) noexcept {
    const json::Value* v = obj.Find(key);
    if (v == nullptr || !v->IsNumber()) {
        return fallback;
    }
    const double d = v->AsNumber(fallback);
    return std::isfinite(d) ? d : fallback;
}

bool Bool(const json::Value& obj, std::string_view key, bool fallback) noexcept {
    const json::Value* v = obj.Find(key);
    return v != nullptr ? v->AsBool(fallback) : fallback;
}

std::wstring String(const json::Value& obj, std::string_view key, std::wstring fallback = {}) {
    const json::Value* v = obj.Find(key);
    return v != nullptr && v->IsString() ? Utf8ToWide(v->AsString()) : std::move(fallback);
}

std::optional<double> OptionalNumber(const json::Value& obj, std::string_view key) noexcept {
    const json::Value* v = obj.Find(key);
    if (v == nullptr || !v->IsNumber() || !std::isfinite(v->AsNumber(0))) {
        return std::nullopt;
    }
    return v->AsNumber(0);
}

template <typename E, std::size_t N>
E Enum(const json::Value& obj, std::string_view key, const std::array<std::string_view, N>& names, E fallback) noexcept {
    const json::Value* v = obj.Find(key);
    if (v == nullptr) {
        return fallback;
    }
    if (v->IsNumber()) {
        const double d = v->AsNumber(-1);
        return d >= 0 && d < static_cast<double>(N) ? static_cast<E>(static_cast<int>(d)) : fallback;
    }
    for (std::size_t i = 0; i < N; ++i) {
        if (EqualsIgnoreCase(v->AsString(), names[i])) {
            return static_cast<E>(i);
        }
    }
    return fallback;
}

void ColorField(const json::Value& obj, std::string_view key, Color& target) noexcept {
    const json::Value* v = obj.Find(key);
    Color parsed;
    if (v != nullptr && v->IsString() && TryParseColor(v->AsString(), parsed)) {
        target = parsed;
    }
}

int HexDigit(char c) noexcept {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

constexpr std::array<std::string_view, 9> kAnchorNames = {"TopLeft",    "TopCenter",  "TopRight",     "CenterLeft", "Center",
                                                         "CenterRight", "BottomLeft", "BottomCenter", "BottomRight"};
constexpr std::array<std::string_view, 3> kAlignNames = {"Left", "Center", "Right"};
constexpr std::array<std::string_view, 3> kSeverityNames = {"Normal", "Warning", "Critical"};
constexpr std::array<std::string_view, 2> kFocusNames = {"GameOnly", "Always"};
constexpr std::array<std::string_view, 3> kInGameNames = {"Disabled", "WhitelistOnly", "AllowAll"};

bool ParseDigits(std::string_view s, std::size_t pos, std::size_t count, int& out) noexcept {
    if (pos + count > s.size()) return false;
    out = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const char c = s[pos + i];
        if (c < '0' || c > '9') return false;
        out = out * 10 + (c - '0');
    }
    return true;
}
constexpr std::array<std::string_view, 5> kWidgetTypes = {"text", "progressBar", "sparkline", "frameTimeGraph", "bottleneck"};

constexpr std::array<std::string_view, 8> kFixedStringKeys = {
    "Metric_FrameTime",       "Overlay_BottleneckCaption", "Bottleneck_NoData",   "Bottleneck_Gpu",
    "Bottleneck_Cpu",         "Bottleneck_FrameLimited",   "Bottleneck_Balanced", "Bottleneck_Details",
};

double Clamp(double v, double lo, double hi) noexcept { return std::clamp(v, lo, hi); }

void Normalize(Layout& layout) noexcept {
    Canvas& c = layout.canvas;
    c.width = Clamp(c.width, 32, 4096);
    c.height = Clamp(c.height, 16, 4096);
    c.scale = Clamp(c.scale, 0.25, 4.0);
    c.opacity = Clamp(c.opacity, 0.05, 1.0);
    c.offsetX = Clamp(c.offsetX, -8192, 8192);
    c.offsetY = Clamp(c.offsetY, -8192, 8192);
    c.refreshHz = std::clamp(c.refreshHz, 0, 360);
    layout.theme.cornerRadius = Clamp(layout.theme.cornerRadius, 0, 64);
    for (Widget& w : layout.widgets) {
        w.width = Clamp(w.width, 1, c.width);
        w.height = Clamp(w.height, 1, c.height);
        w.x = Clamp(w.x, 0, std::max(0.0, c.width - w.width));
        w.y = Clamp(w.y, 0, std::max(0.0, c.height - w.height));
        w.fontSize = Clamp(w.fontSize, 4, 200);
        w.historyFrames = std::clamp(w.historyFrames, 16, 4096);
        w.historySeconds = Clamp(w.historySeconds, 1, 120);
        w.maxMs = Clamp(w.maxMs, 0, 1000);
    }
}

}  // namespace

bool TryParseColor(std::string_view text, Color& out) noexcept {
    while (!text.empty() && (text.front() == ' ' || text.front() == '\t')) text.remove_prefix(1);
    while (!text.empty() && (text.back() == ' ' || text.back() == '\t')) text.remove_suffix(1);
    if (text.size() < 4 || text[0] != '#') {
        return false;
    }
    text.remove_prefix(1);
    int digits[8];
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (i >= 8 || (digits[i] = HexDigit(text[i])) < 0) {
            return false;
        }
    }
    auto pair = [&](int i) { return static_cast<float>(digits[i] * 16 + digits[i + 1]) / 255.0f; };
    auto single = [&](int i) { return static_cast<float>(digits[i] * 17) / 255.0f; };
    switch (text.size()) {
        case 3: out = {single(0), single(1), single(2), 1.0f}; return true;
        case 4: out = {single(1), single(2), single(3), single(0)}; return true;
        case 6: out = {pair(0), pair(2), pair(4), 1.0f}; return true;
        case 8: out = {pair(2), pair(4), pair(6), pair(0)}; return true;
        default: return false;
    }
}

bool TryParseUtc(std::string_view s, std::uint64_t& ticks) noexcept {
    // YYYY-MM-DDTHH:MM:SS[.fffffff][Z|+00:00]
    int year = 0, month = 0, day = 0, hour = 0, minute = 0, second = 0;
    if (s.size() < 19 || s[4] != '-' || s[7] != '-' || (s[10] != 'T' && s[10] != ' ') || s[13] != ':' || s[16] != ':' ||
        !ParseDigits(s, 0, 4, year) || !ParseDigits(s, 5, 2, month) || !ParseDigits(s, 8, 2, day) || !ParseDigits(s, 11, 2, hour) ||
        !ParseDigits(s, 14, 2, minute) || !ParseDigits(s, 17, 2, second)) {
        return false;
    }
    std::uint64_t fraction = 0;  // 100 ns units
    std::size_t pos = 19;
    if (pos < s.size() && s[pos] == '.') {
        ++pos;
        int digits = 0;
        while (pos < s.size() && s[pos] >= '0' && s[pos] <= '9') {
            if (digits < 7) {
                fraction = fraction * 10 + static_cast<std::uint64_t>(s[pos] - '0');
                ++digits;
            }
            ++pos;
        }
        while (digits++ < 7) fraction *= 10;
    }
    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 || minute > 59 || second > 60) {
        return false;
    }
    // Days since 1601-01-01 (proleptic Gregorian).
    auto daysFromCivil = [](int y, int m, int d) {
        y -= m <= 2 ? 1 : 0;
        const int era = (y >= 0 ? y : y - 399) / 400;
        const int yoe = y - era * 400;
        const int doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
        const int doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
        return static_cast<std::int64_t>(era) * 146097 + doe - 719468;  // days since 1970-01-01
    };
    const std::int64_t days1970 = daysFromCivil(year, month, day);
    constexpr std::int64_t kDays1601To1970 = 134774;
    const std::int64_t seconds = (days1970 + kDays1601To1970) * 86400 + hour * 3600 + minute * 60 + second;
    if (seconds < 0) {
        return false;
    }
    ticks = static_cast<std::uint64_t>(seconds) * 10'000'000ULL + fraction;
    return true;
}

std::uint64_t UtcNowTicks() noexcept {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    return (static_cast<std::uint64_t>(ft.dwHighDateTime) << 32) | ft.dwLowDateTime;
}

void AppendElapsed(ValueText& out, std::uint64_t startTicks, std::uint64_t nowTicks) noexcept {
    const std::uint64_t total = nowTicks > startTicks ? (nowTicks - startTicks) / 10'000'000ULL : 0;
    const auto h = static_cast<unsigned>(total / 3600);
    const auto m = static_cast<unsigned>((total / 60) % 60);
    const auto sec = static_cast<unsigned>(total % 60);
    wchar_t buffer[24];
    if (h > 0) {
        std::swprintf(buffer, 24, L"%u:%02u:%02u", h, m, sec);
    } else {
        std::swprintf(buffer, 24, L"%u:%02u", m, sec);
    }
    out.Append(buffer);
}

bool RuntimeState::InGameAllowed(std::wstring_view exeName) const noexcept {
    for (const std::wstring& allowed : inGameProcesses) {
        if (allowed == L"*") {
            return true;  // "all games" mode; anti-cheat checks still apply in the hook
        }
        if (allowed.size() == exeName.size() &&
            CompareStringOrdinal(allowed.c_str(), static_cast<int>(allowed.size()), exeName.data(), static_cast<int>(exeName.size()), TRUE) ==
                CSTR_EQUAL) {
            return true;
        }
    }
    return false;
}

bool Layout::HasVisibleWidgets() const noexcept {
    return std::any_of(widgets.begin(), widgets.end(), [](const Widget& w) { return w.visible; });
}

bool Layout::NeedsFrameRate() const noexcept {
    return std::any_of(widgets.begin(), widgets.end(), [](const Widget& w) { return w.visible && w.kind == WidgetKind::FrameTimeGraph; });
}

Layout CreateFallbackLayout() {
    Layout layout;
    layout.id = L"builtin";
    layout.name = L"Built-in";
    layout.canvas.width = 240;
    layout.canvas.height = 96;
    Widget fps;
    fps.kind = WidgetKind::Text;
    fps.id = L"fps";
    fps.metric = MetricId::FpsInstant;
    fps.x = 12;
    fps.y = 8;
    fps.width = 112;
    fps.height = 34;
    fps.fontSize = 24;
    fps.color = layout.theme.good;
    Widget ft;
    ft.kind = WidgetKind::Text;
    ft.id = L"ft";
    ft.metric = MetricId::FrameTime;
    ft.x = 128;
    ft.y = 8;
    ft.width = 100;
    ft.height = 34;
    ft.fontSize = 13;
    Widget graph;
    graph.kind = WidgetKind::FrameTimeGraph;
    graph.id = L"graph";
    graph.x = 12;
    graph.y = 46;
    graph.width = 216;
    graph.height = 42;
    graph.showLabel = false;
    layout.widgets = {fps, ft, graph};
    return layout;
}

bool ParseLayout(const json::Value& root, Layout& out, std::vector<std::wstring>& warnings) {
    if (!root.IsObject()) {
        warnings.emplace_back(L"layout: root is not an object");
        return false;
    }
    Layout layout;
    layout.schemaVersion = static_cast<int>(Number(root, "schemaVersion", 1));
    if (layout.schemaVersion > 1) {
        warnings.emplace_back(L"layout: newer schemaVersion " + std::to_wstring(layout.schemaVersion) + L", reading known fields only");
    }
    layout.id = String(root, "id");
    layout.name = String(root, "name", layout.id);

    if (const json::Value* c = root.Find("canvas"); c != nullptr && c->IsObject()) {
        Canvas& canvas = layout.canvas;
        canvas.width = Number(*c, "width", canvas.width);
        canvas.height = Number(*c, "height", canvas.height);
        canvas.gridSize = Number(*c, "gridSize", canvas.gridSize);
        canvas.anchor = Enum(*c, "anchor", kAnchorNames, canvas.anchor);
        canvas.offsetX = Number(*c, "offsetX", canvas.offsetX);
        canvas.offsetY = Number(*c, "offsetY", canvas.offsetY);
        canvas.opacity = Number(*c, "opacity", canvas.opacity);
        canvas.scale = Number(*c, "scale", canvas.scale);
        canvas.refreshHz = static_cast<int>(Number(*c, "refreshHz", canvas.refreshHz));
    }
    if (const json::Value* t = root.Find("theme"); t != nullptr && t->IsObject()) {
        Theme& theme = layout.theme;
        ColorField(*t, "background", theme.background);
        ColorField(*t, "panel", theme.panel);
        ColorField(*t, "border", theme.border);
        ColorField(*t, "text", theme.text);
        ColorField(*t, "muted", theme.muted);
        ColorField(*t, "accent", theme.accent);
        ColorField(*t, "good", theme.good);
        ColorField(*t, "info", theme.info);
        ColorField(*t, "warning", theme.warning);
        ColorField(*t, "critical", theme.critical);
        theme.fontFamily = String(*t, "fontFamily", theme.fontFamily);
        theme.cornerRadius = Number(*t, "cornerRadius", theme.cornerRadius);
        theme.showBackground = Bool(*t, "showBackground", theme.showBackground);
    }

    if (const json::Value* list = root.Find("widgets"); list != nullptr && list->IsArray()) {
        for (const json::Value& item : list->Items()) {
            if (!item.IsObject()) {
                continue;
            }
            const json::Value* type = item.Find("type");
            int kind = -1;
            for (std::size_t i = 0; type != nullptr && i < kWidgetTypes.size(); ++i) {
                if (EqualsIgnoreCase(type->AsString(), kWidgetTypes[i])) {
                    kind = static_cast<int>(i);
                }
            }
            if (kind < 0) {
                warnings.emplace_back(L"layout: skipped widget with unknown type '" +
                                      Utf8ToWide(type != nullptr ? type->AsString() : std::string()) + L"'");
                continue;
            }
            Widget w;
            w.kind = static_cast<WidgetKind>(kind);
            w.id = String(item, "id");
            w.x = Number(item, "x", w.x);
            w.y = Number(item, "y", w.y);
            w.width = Number(item, "width", w.width);
            w.height = Number(item, "height", w.height);
            w.label = String(item, "label");
            w.showLabel = Bool(item, "showLabel", w.showLabel);
            w.fontSize = Number(item, "fontSize", w.fontSize);
            w.visible = Bool(item, "visible", w.visible);
            if (const json::Value* color = item.Find("color"); color != nullptr && color->IsString()) {
                Color parsed;
                if (TryParseColor(color->AsString(), parsed)) {
                    w.color = parsed;
                }
            }
            switch (w.kind) {
                case WidgetKind::Text: w.metric = MetricId::FpsInstant; break;
                case WidgetKind::ProgressBar: w.metric = MetricId::GpuLoad; break;
                case WidgetKind::Sparkline: w.metric = MetricId::CpuLoad; break;
                case WidgetKind::FrameTimeGraph: w.metric = MetricId::FrameTime; break;
                case WidgetKind::Bottleneck: break;
            }
            if (w.kind == WidgetKind::Text || w.kind == WidgetKind::ProgressBar || w.kind == WidgetKind::Sparkline) {
                if (const json::Value* m = item.Find("metric"); m != nullptr) {
                    MetricId id{};
                    if (m->IsString() && TryParseMetric(m->AsString(), id)) {
                        w.metric = id;
                    } else if (m->IsNumber() && m->AsNumber(-1) >= 0 && m->AsNumber(-1) < static_cast<double>(kMetricCount)) {
                        w.metric = static_cast<MetricId>(static_cast<int>(m->AsNumber(0)));
                    } else {
                        warnings.emplace_back(L"layout: skipped widget '" + w.id + L"' with unknown metric '" + Utf8ToWide(m->AsString()) + L"'");
                        continue;
                    }
                }
            }
            w.format = String(item, "format");
            w.showUnit = Bool(item, "showUnit", w.showUnit);
            w.align = Enum(item, "align", kAlignNames, w.align);
            if (w.kind == WidgetKind::ProgressBar) {
                w.barMin = Number(item, "min", w.barMin);
                w.barMax = Number(item, "max", w.barMax);
            } else if (w.kind == WidgetKind::Sparkline) {
                w.rangeMin = OptionalNumber(item, "min");
                w.rangeMax = OptionalNumber(item, "max");
            }
            w.showValue = Bool(item, "showValue", w.showValue);
            w.historySeconds = Number(item, "historySeconds", w.historySeconds);
            w.fill = Bool(item, "fill", w.fill);
            w.historyFrames = static_cast<int>(Number(item, "historyFrames", w.historyFrames));
            w.maxMs = Number(item, "maxMs", w.maxMs);
            w.showStutters = Bool(item, "showStutters", w.showStutters);
            w.showReferenceLines = Bool(item, "showReferenceLines", w.showReferenceLines);
            w.showDetails = Bool(item, "showDetails", w.showDetails);
            layout.widgets.push_back(std::move(w));
        }
    }
    Normalize(layout);
    out = std::move(layout);
    return true;
}

bool LoadLayoutFile(const std::wstring& path, Layout& out, std::wstring& error, std::vector<std::wstring>& warnings) {
    std::string bytes;
    if (const std::uint32_t code = ReadFileShared(path, bytes); code != 0) {
        error = L"cannot read " + path + L" (Win32 " + std::to_wstring(code) + L")";
        return false;
    }
    json::Value root;
    json::ParseError parseError;
    if (!json::Parse(bytes, root, &parseError)) {
        error = L"invalid JSON in " + path + L" at byte " + std::to_wstring(parseError.offset) + L": " + Utf8ToWide(parseError.message);
        return false;
    }
    if (!ParseLayout(root, out, warnings)) {
        error = L"not a layout: " + path;
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ strings ----------

OverlayStrings::OverlayStrings() { ResetToDefaults(); }

void OverlayStrings::ResetToDefaults() {
    for (const MetricDefinition& def : AllMetrics()) {
        metricShort_[static_cast<std::size_t>(def.id)] = std::wstring(def.englishShort);
    }
    frameTime_ = L"Frame time";
    bottleneckCaption_ = L"BOTTLENECK";
    bottleneck_ = {L"No data", L"GPU bound", L"CPU bound", L"FPS cap / V-Sync", L"Balanced"};
    bottleneckDetails_ = L"GPU {0} · CPU core {1}";
}

std::span<const std::string_view> OverlayStrings::FixedKeys() noexcept { return kFixedStringKeys; }

bool OverlayStrings::Set(std::string_view key, std::wstring value) {
    constexpr std::string_view kMetricPrefix = "MetricShort_";
    if (key.substr(0, kMetricPrefix.size()) == kMetricPrefix) {
        MetricId id{};
        if (TryParseMetric(key.substr(kMetricPrefix.size()), id)) {
            metricShort_[static_cast<std::size_t>(id)] = std::move(value);
            return true;
        }
        return false;
    }
    if (key == kFixedStringKeys[0]) {
        frameTime_ = std::move(value);
    } else if (key == kFixedStringKeys[1]) {
        bottleneckCaption_ = std::move(value);
    } else if (key == kFixedStringKeys[7]) {
        bottleneckDetails_ = std::move(value);
    } else {
        for (std::size_t i = 0; i < bottleneck_.size(); ++i) {
            if (key == kFixedStringKeys[2 + i]) {
                bottleneck_[i] = std::move(value);
                return true;
            }
        }
        return false;
    }
    return true;
}

// ------------------------------------------------------------------ runtime.json -----

bool ParseRuntime(const json::Value& root, RuntimeState& out, std::vector<std::wstring>& warnings) {
    if (!root.IsObject()) {
        warnings.emplace_back(L"runtime: root is not an object");
        return false;
    }
    RuntimeState state;
    state.schemaVersion = static_cast<int>(Number(root, "schemaVersion", 1));
    state.activeProfileId = String(root, "activeProfileId");
    state.activeLayoutId = String(root, "activeLayoutId");
    state.activeLayoutPath = String(root, "activeLayoutPath");
    state.overlayVisible = Bool(root, "overlayVisible", true);
    state.overlayEnabledForProfile = Bool(root, "overlayEnabledForProfile", true);
    state.focusMode = Enum(root, "overlayFocusMode", kFocusNames, FocusMode::GameOnly);
    state.hideFromCapture = Bool(root, "overlayHideFromCapture", false);
    const double hubPid = Number(root, "hubProcessId", 0);
    state.hubProcessId = hubPid > 0 && hubPid < 4294967295.0 ? static_cast<std::uint32_t>(hubPid) : 0;
    state.language = String(root, "language", L"en");

    if (const json::Value* nf = root.Find("numberFormat"); nf != nullptr && nf->IsObject()) {
        const std::wstring dec = String(*nf, "decimalSeparator");
        const std::wstring grp = String(*nf, "groupSeparator");
        if (!dec.empty()) state.culture.decimalSeparator = dec[0];
        if (!grp.empty()) state.culture.groupSeparator = grp[0];
    }
    if (const json::Value* alerts = root.Find("alerts"); alerts != nullptr && alerts->IsArray()) {
        for (const json::Value& a : alerts->Items()) {
            MetricId id{};
            const json::Value* m = a.Find("metric");
            if (m == nullptr || !TryParseMetric(m->AsString(), id)) {
                warnings.emplace_back(L"runtime: alert with unknown metric ignored");
                continue;
            }
            const Severity severity = Enum(a, "severity", kSeverityNames, Severity::Normal);
            Severity& slot = state.severities[static_cast<std::size_t>(id)];
            slot = std::max(slot, severity);
        }
    }
    if (const json::Value* inGame = root.Find("inGame"); inGame != nullptr && inGame->IsObject()) {
        state.inGameMode = Enum(*inGame, "mode", kInGameNames, InGameMode::Disabled);
        if (const json::Value* list = inGame->Find("allowedProcesses"); list != nullptr && list->IsArray()) {
            for (const json::Value& item : list->Items()) {
                if (item.IsString() && !item.AsString().empty()) {
                    state.inGameProcesses.push_back(Utf8ToWide(item.AsString()));
                }
            }
        }
    }
    if (const json::Value* bench = root.Find("benchmark"); bench != nullptr && bench->IsObject()) {
        state.benchmarkRecording = Bool(*bench, "recording", false);
        if (const json::Value* start = bench->Find("startedUtc"); start != nullptr && start->IsString()) {
            TryParseUtc(start->AsString(), state.benchmarkStartTicks);
        }
        state.recordingLabel = String(*bench, "label", state.recordingLabel);
    }
    if (const json::Value* notice = root.Find("notice"); notice != nullptr && notice->IsObject()) {
        state.noticeText = String(*notice, "text");
        state.noticeSeverity = Enum(*notice, "severity", kSeverityNames, Severity::Normal);
        if (const json::Value* expires = notice->Find("expiresUtc"); expires != nullptr && expires->IsString()) {
            TryParseUtc(expires->AsString(), state.noticeExpiresTicks);
        }
    }
    if (const json::Value* strings = root.Find("strings"); strings != nullptr && strings->IsObject()) {
        for (const json::Member& m : strings->Members()) {
            if (m.value.IsString() && !m.value.AsString().empty()) {
                state.strings.Set(m.key, Utf8ToWide(m.value.AsString()));
            }
        }
    }
    out = std::move(state);
    return true;
}

bool LoadRuntimeFile(const std::wstring& path, RuntimeState& out, std::wstring& error, std::vector<std::wstring>& warnings) {
    std::string bytes;
    if (const std::uint32_t code = ReadFileShared(path, bytes); code != 0) {
        error = L"cannot read " + path + L" (Win32 " + std::to_wstring(code) + L")";
        return false;
    }
    json::Value root;
    json::ParseError parseError;
    if (!json::Parse(bytes, root, &parseError)) {
        error = L"invalid JSON in " + path + L" at byte " + std::to_wstring(parseError.offset) + L": " + Utf8ToWide(parseError.message);
        return false;
    }
    if (!ParseRuntime(root, out, warnings)) {
        error = L"not a runtime state: " + path;
        return false;
    }
    return true;
}

}  // namespace zelora::overlay
