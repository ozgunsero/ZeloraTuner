#include "OverlayApp.h"

#include <Zelora/Overlay/Text.h>

#include <shellapi.h>
#include <shellscalingapi.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace zelora::overlay {

namespace {

OverlayApp* g_app = nullptr;  // one app per process; used by the WinEvent callback

std::uint64_t NowMs() noexcept { return GetTickCount64(); }

std::int64_t NowQpc() noexcept {
    LARGE_INTEGER t{};
    QueryPerformanceCounter(&t);
    return t.QuadPart;
}

bool FileStamp(const std::wstring& path, FILETIME& out) noexcept {
    WIN32_FILE_ATTRIBUTE_DATA data{};
    if (path.empty() || !GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        out = {};
        return false;
    }
    out = data.ftLastWriteTime;
    return true;
}

bool SameStamp(const FILETIME& a, const FILETIME& b) noexcept {
    return a.dwLowDateTime == b.dwLowDateTime && a.dwHighDateTime == b.dwHighDateTime;
}

std::wstring DirectoryOf(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

bool SameDirectory(const std::wstring& a, const std::wstring& b) noexcept {
    return a.size() == b.size() && CompareStringOrdinal(a.c_str(), static_cast<int>(a.size()), b.c_str(), static_cast<int>(b.size()), TRUE) == CSTR_EQUAL;
}

void AppendJsonString(std::string& out, std::wstring_view text) {
    out.push_back('"');
    for (const char c : WideToUtf8(text)) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char buffer[8];
                    std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(c));
                    out += buffer;
                } else {
                    out.push_back(c);
                }
        }
    }
    out.push_back('"');
}

}  // namespace

const wchar_t* ToString(OverlayState state) noexcept {
    switch (state) {
        case OverlayState::Starting: return L"Starting";
        case OverlayState::Visible: return L"Visible";
        case OverlayState::Disabled: return L"Disabled";
        case OverlayState::WaitingForEngine: return L"WaitingForEngine";
        case OverlayState::WaitingForGame: return L"WaitingForGame";
        case OverlayState::GameNotFocused: return L"GameNotFocused";
        case OverlayState::InGameActive: return L"InGameActive";
        case OverlayState::GraphicsError: return L"GraphicsError";
        case OverlayState::Stopped: return L"Stopped";
    }
    return L"Unknown";
}

OverlayApp::OverlayApp(AppOptions options)
    : options_(std::move(options)),
      model_(std::make_unique<TelemetryModel>()),
      scratch_(std::make_unique<ipc::TelemetrySnapshot>()),
      frames_(std::make_unique<std::array<ipc::FrameRecord, ipc::kFrameRingCapacity>>()) {}

OverlayApp::~OverlayApp() {
    if (foregroundHook_ != nullptr) UnhookWinEvent(foregroundHook_);
    if (minimizeHook_ != nullptr) UnhookWinEvent(minimizeHook_);
    if (dataChange_ != nullptr) FindCloseChangeNotification(dataChange_);
    if (layoutChange_ != nullptr) FindCloseChangeNotification(layoutChange_);
    if (timer_ != nullptr) CloseHandle(timer_);
    if (parentProcess_ != nullptr) CloseHandle(parentProcess_);
    if (quitEvent_ != nullptr) CloseHandle(quitEvent_);
    if (g_app == this) g_app = nullptr;
}

// ------------------------------------------------------------------ window procs ----

LRESULT CALLBACK OverlayApp::WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        const auto* cs = reinterpret_cast<const CREATESTRUCTW*>(lp);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
    }
    auto* app = reinterpret_cast<OverlayApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCHITTEST: return HTTRANSPARENT;
        case WM_MOUSEACTIVATE: return MA_NOACTIVATE;
        case WM_DISPLAYCHANGE:
        case WM_DPICHANGED:
        case WM_SETTINGCHANGE:
            if (app != nullptr) {
                app->refreshMonitor_ = nullptr;  // re-query refresh rate and DPI
                app->placedRect_ = {};
                app->focusDirty_ = true;
            }
            return msg == WM_DPICHANGED ? 0 : DefWindowProcW(hwnd, msg, wp, lp);
        case WM_CLOSE:
            if (app != nullptr) app->quit_ = true;
            return 0;
        case WM_ENDSESSION:
            if (wp != 0 && app != nullptr) app->quit_ = true;
            return 0;
        default: return DefWindowProcW(hwnd, msg, wp, lp);
    }
}

void CALLBACK OverlayApp::WinEventProc(HWINEVENTHOOK, DWORD, HWND, LONG, LONG, DWORD, DWORD) {
    if (g_app != nullptr) {
        g_app->focusDirty_ = true;
    }
}

// ------------------------------------------------------------------ lifecycle -------

int OverlayApp::Run(HINSTANCE instance) {
    g_app = this;
    startMs_ = NowMs();
    log_.Open(options_.logPath);
    log_.Write(L"Zelora Tuner overlay (mode A, external) pid %lu, data '%ls'%ls%ls", GetCurrentProcessId(), options_.dataDir.c_str(),
               options_.demo ? L", demo data" : L"", options_.forceAlways ? L", always visible" : L"");

    LARGE_INTEGER frequency{};
    QueryPerformanceFrequency(&frequency);
    qpcFrequency_ = frequency.QuadPart > 0 ? frequency.QuadPart : 1;
    startQpc_ = NowQpc();

    quitEvent_ = CreateEventW(nullptr, TRUE, FALSE, kOverlayQuitEventName);
    if (quitEvent_ != nullptr) {
        ResetEvent(quitEvent_);
    }
    if (options_.parentPid != 0) {
        parentProcess_ = OpenProcess(SYNCHRONIZE, FALSE, options_.parentPid);
        if (parentProcess_ == nullptr) {
            log_.Write(L"parent process %lu is not running; exiting", options_.parentPid);
            return 4;
        }
    }
    timer_ = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    if (timer_ == nullptr) {
        timer_ = CreateWaitableTimerExW(nullptr, nullptr, 0, TIMER_ALL_ACCESS);
    }
    if (timer_ == nullptr || !window_.Create(instance, WindowProc, this)) {
        log_.Write(L"window or timer creation failed (Win32 %lu)", GetLastError());
        return 5;
    }
    ReloadConfig(true);
    if (!InitGraphics()) {
        graphicsRetryMs_ = NowMs() + 2000;
    }
    dataChange_ = FindFirstChangeNotificationW(options_.dataDir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    if (dataChange_ == INVALID_HANDLE_VALUE) {
        dataChange_ = nullptr;
        log_.Write(L"cannot watch '%ls' (Win32 %lu); configuration changes need a restart", options_.dataDir.c_str(), GetLastError());
    }
    WatchLayoutDirectory(layoutPath_);
    foregroundHook_ = SetWinEventHook(EVENT_SYSTEM_FOREGROUND, EVENT_SYSTEM_FOREGROUND, nullptr, WinEventProc, 0, 0,
                                      WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);
    minimizeHook_ = SetWinEventHook(EVENT_SYSTEM_MINIMIZESTART, EVENT_SYSTEM_MINIMIZEEND, nullptr, WinEventProc, 0, 0,
                                    WINEVENT_OUTOFCONTEXT | WINEVENT_SKIPOWNPROCESS);

    nextTickQpc_ = NowQpc();
    tickPeriodQpc_ = qpcFrequency_ / 4;
    WriteStatus(true);

    while (!quit_) {
        ArmTimer();
        HANDLE handles[5];
        DWORD count = 0;
        const DWORD quitIndex = quitEvent_ != nullptr ? count : MAXDWORD;
        if (quitEvent_ != nullptr) handles[count++] = quitEvent_;
        const DWORD timerIndex = count;
        handles[count++] = timer_;
        const DWORD parentIndex = parentProcess_ != nullptr ? count : MAXDWORD;
        if (parentProcess_ != nullptr) handles[count++] = parentProcess_;
        const DWORD dataIndex = dataChange_ != nullptr ? count : MAXDWORD;
        if (dataChange_ != nullptr) handles[count++] = dataChange_;
        const DWORD layoutIndex = layoutChange_ != nullptr ? count : MAXDWORD;
        if (layoutChange_ != nullptr) handles[count++] = layoutChange_;

        const DWORD r = MsgWaitForMultipleObjectsEx(count, handles, INFINITE, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
        if (r == WAIT_OBJECT_0 + count) {
            if (!PumpMessages()) {
                quit_ = true;
            }
        } else if (r < WAIT_OBJECT_0 + count) {
            const DWORD index = r - WAIT_OBJECT_0;
            if (index == quitIndex) {
                log_.Write(L"quit requested by the hub");
                quit_ = true;
            } else if (index == timerIndex) {
                Tick();
                const std::int64_t now = NowQpc();
                nextTickQpc_ += tickPeriodQpc_;
                if (nextTickQpc_ <= now) {
                    nextTickQpc_ = now + tickPeriodQpc_;  // fell behind (system busy): skip, never burst
                }
            } else if (index == parentIndex) {
                log_.Write(L"hub process exited; closing overlay");
                quit_ = true;
            } else if (index == dataIndex || index == layoutIndex) {
                FindNextChangeNotification(handles[index]);
                reloadDueMs_ = NowMs() + 40;  // coalesce the temp-file write + rename of an atomic save
                if (nextTickQpc_ - NowQpc() > qpcFrequency_ / 20) {
                    nextTickQpc_ = NowQpc() + qpcFrequency_ / 20;
                }
            }
        } else {
            log_.Write(L"wait failed (Win32 %lu)", GetLastError());
            quit_ = true;
        }
        if (focusDirty_ && !quit_) {
            Tick();  // foreground change: show / hide immediately, not at the next frame
        }
        if (options_.durationSec > 0 && static_cast<double>(NowMs() - startMs_) >= options_.durationSec * 1000.0) {
            quit_ = true;
        }
    }

    window_.Hide();
    placement_.state = OverlayState::Stopped;
    statusDirty_ = true;
    WriteStatus(true);
    const double seconds = static_cast<double>(NowMs() - startMs_) / 1000.0;
    const double f = static_cast<double>(qpcFrequency_);
    log_.Write(L"overlay stopped after %.1f s: %llu ticks, %llu frames rendered (%.1f/s); main thread busy %.3f ms/tick, render+present %.3f ms/frame",
               seconds, tickCount_, renderCount_, seconds > 0 ? static_cast<double>(renderCount_) / seconds : 0.0,
               tickCount_ > 0 ? 1000.0 * static_cast<double>(tickQpc_) / f / static_cast<double>(tickCount_) : 0.0,
               renderCount_ > 0 ? 1000.0 * static_cast<double>(renderQpc_) / f / static_cast<double>(renderCount_) : 0.0);
    return 0;
}

bool OverlayApp::PumpMessages() {
    MSG msg;
    while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            return false;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return true;
}

// ------------------------------------------------------------------ graphics --------

bool OverlayApp::InitGraphics() {
    HRESULT hr = graphics_.CreateDevice();
    if (SUCCEEDED(hr)) hr = renderer_.Bind(graphics_.D2DFactory(), graphics_.DWrite(), graphics_.Context());
    if (SUCCEEDED(hr)) hr = window_.AttachGraphics(graphics_);
    if (FAILED(hr)) {
        log_.Write(L"graphics initialisation failed (HRESULT 0x%08lX)", static_cast<unsigned long>(hr));
        window_.DetachGraphics();
        renderer_.ReleaseDeviceResources();
        graphics_.ReleaseDevice();
        return false;
    }
    log_.Write(L"graphics ready (%ls device, DirectComposition swap chain)", graphics_.IsWarp() ? L"WARP software" : L"hardware");
    needsRender_ = true;
    placedRect_ = {};
    statusDirty_ = true;
    return true;
}

bool OverlayApp::RecoverGraphics() {
    const std::uint64_t now = NowMs();
    if (now < graphicsRetryMs_) {
        return false;
    }
    window_.Hide();
    window_.DetachGraphics();
    renderer_.ReleaseDeviceResources();
    graphics_.ReleaseDevice();
    if (InitGraphics()) {
        return true;
    }
    graphicsRetryMs_ = now + 2000;
    return false;
}

// ------------------------------------------------------------------ configuration ---

void OverlayApp::WatchLayoutDirectory(const std::wstring& layoutPath) {
    const std::wstring dir = DirectoryOf(layoutPath);
    if (dir.empty() || SameDirectory(dir, options_.dataDir) || SameDirectory(dir, layoutWatchDir_)) {
        if (dir.empty() || SameDirectory(dir, options_.dataDir)) {
            if (layoutChange_ != nullptr) {
                FindCloseChangeNotification(layoutChange_);
                layoutChange_ = nullptr;
            }
            layoutWatchDir_.clear();
        }
        return;
    }
    if (layoutChange_ != nullptr) {
        FindCloseChangeNotification(layoutChange_);
        layoutChange_ = nullptr;
    }
    layoutWatchDir_ = dir;
    HANDLE h = FindFirstChangeNotificationW(dir.c_str(), FALSE, FILE_NOTIFY_CHANGE_LAST_WRITE | FILE_NOTIFY_CHANGE_FILE_NAME);
    if (h == INVALID_HANDLE_VALUE) {
        log_.Write(L"cannot watch layout folder '%ls' (Win32 %lu)", dir.c_str(), GetLastError());
        layoutWatchDir_.clear();
        return;
    }
    layoutChange_ = h;
}

void OverlayApp::ReloadConfig(bool force) {
    const std::uint64_t configBefore = configVersion_;
    FILETIME stamp{};
    const bool hasRuntime = FileStamp(options_.runtimePath, stamp);
    const bool runtimeChanged = force || !SameStamp(stamp, runtimeStamp_);
    if (runtimeChanged) {
        runtimeStamp_ = stamp;
        if (hasRuntime) {
            RuntimeState state;
            std::wstring error;
            std::vector<std::wstring> warnings;
            if (LoadRuntimeFile(options_.runtimePath, state, error, warnings)) {
                runtime_ = std::move(state);
            } else {
                log_.Write(L"runtime state not applied: %ls", error.c_str());
                runtimeStamp_ = {};  // retry on the next change notification
            }
            for (const std::wstring& w : warnings) log_.Write(L"%ls", w.c_str());
        } else {
            runtime_ = RuntimeState{};
            log_.Write(L"'%ls' not found: defaults (visible, game-only)", options_.runtimePath.c_str());
        }
        ++configVersion_;
    }

    std::wstring path = options_.layoutOverride;
    if (path.empty()) path = runtime_.activeLayoutPath;
    if (path.empty() && !runtime_.activeLayoutId.empty()) path = options_.dataDir + L"\\layouts\\" + runtime_.activeLayoutId + L".json";
    FILETIME layoutStamp{};
    const bool hasLayout = FileStamp(path, layoutStamp);
    if (force || path != layoutPath_ || !SameStamp(layoutStamp, layoutStamp_)) {
        layoutPath_ = path;
        layoutStamp_ = layoutStamp;
        bool loaded = false;
        if (hasLayout) {
            Layout layout;
            std::wstring error;
            std::vector<std::wstring> warnings;
            if (LoadLayoutFile(path, layout, error, warnings)) {
                layout_ = std::move(layout);
                loaded = true;
                log_.Write(L"layout '%ls' loaded (%zu widgets, %.0fx%.0f, refresh %d)", layout_.id.c_str(), layout_.widgets.size(),
                           layout_.canvas.width, layout_.canvas.height, layout_.canvas.refreshHz);
            } else {
                log_.Write(L"layout not applied: %ls", error.c_str());
                layoutStamp_ = {};
            }
            for (const std::wstring& w : warnings) log_.Write(L"%ls", w.c_str());
        }
        if (!loaded && layout_.widgets.empty()) {
            layout_ = CreateFallbackLayout();
            log_.Write(L"using the built-in layout ('%ls' unavailable)", path.empty() ? L"no active layout" : path.c_str());
        }
        WatchLayoutDirectory(layoutPath_);
        ++configVersion_;
    }
    if (window_.Handle() != nullptr) {
        window_.SetExcludedFromCapture(runtime_.hideFromCapture);
    }
    if (configVersion_ != configBefore) {
        placedRect_ = {};  // canvas size / anchor may have changed
        ComputeRenderHz();
    }
}

// ------------------------------------------------------------------ telemetry -------

void OverlayApp::PollTelemetry(std::uint64_t nowMs) {
    std::span<ipc::FrameRecord> frames(frames_->data(), frames_->size());
    if (options_.demo) {
        // QPC time: GetTickCount64 advances in ~15.6 ms steps, which would batch the demo frames.
        const double t = static_cast<double>(NowQpc() - startQpc_) / static_cast<double>(qpcFrequency_);
        if (nowMs - lastDemoMs_ >= DemoSource::kPublishIntervalMs) {
            lastDemoMs_ = nowMs;
            demo_.Snapshot(t, *scratch_);
            model_->OnSnapshot(*scratch_, DemoSource::kPublishIntervalMs);
        }
        const std::size_t n = demo_.Frames(t, frames);
        model_->OnFrames(frames.first(n));
        return;
    }
    if (!reader_.IsOpen()) {
        if (nowMs - lastOpenAttemptMs_ >= 1000) {
            lastOpenAttemptMs_ = nowMs;
            if (reader_.Open() == ipc::ChannelResult::Ok) {
                log_.Write(L"connected to the telemetry engine (pid %lu)", reader_.Header().writerProcessId);
            }
        }
        if (!reader_.IsOpen()) {
            model_->OnDisconnected();
            return;
        }
    }
    const bool alive = reader_.IsWriterAlive(2500) && reader_.State() == ipc::WriterState::Running;
    if (!alive) {
        if (model_->HasData()) {
            log_.Write(L"telemetry engine stopped or not responding");
        }
        model_->OnDisconnected();
        lastPublishCount_ = 0;
        return;
    }
    if (reader_.ReadSnapshot(*scratch_) && (scratch_->publishCount != lastPublishCount_ || !model_->HasData())) {
        lastPublishCount_ = scratch_->publishCount;
        model_->OnSnapshot(*scratch_, reader_.Header().publishIntervalMs);
    }
    std::uint64_t dropped = 0;
    const std::size_t n = reader_.ReadFrames(frames, dropped);
    if (n > 0) {
        model_->OnFrames(frames.first(n));
    }
}

// ------------------------------------------------------------------ placement -------

OverlayApp::Placement OverlayApp::ComputePlacement() const {
    Placement p;
    HWND fg = GetForegroundWindow();
    DWORD fgPid = 0;
    if (fg != nullptr) {
        GetWindowThreadProcessId(fg, &fgPid);
    }
    const bool fgUsable = fg != nullptr && fg != window_.Handle() && !IsIconic(fg);
    const std::uint32_t target = model_->TargetPid();
    p.gameFocused = target != 0 && fgUsable && fgPid == target;

    if (!runtime_.overlayVisible || !runtime_.overlayEnabledForProfile || !layout_.HasVisibleWidgets()) {
        p.state = OverlayState::Disabled;
        return p;
    }
    const FocusMode mode = options_.forceAlways ? FocusMode::Always : runtime_.focusMode;
    if (mode == FocusMode::GameOnly) {
        if (!model_->HasData()) {
            p.state = OverlayState::WaitingForEngine;
            return p;
        }
        if (target == 0) {
            p.state = OverlayState::WaitingForGame;
            return p;
        }
        if (!p.gameFocused) {
            p.state = OverlayState::GameNotFocused;
            return p;
        }
    }
    if (fgUsable && hookProbe_.IsDrawing(fgPid, 1500)) {
        p.state = OverlayState::InGameActive;  // never draw the same layout twice
        return p;
    }
    p.visible = true;
    p.state = OverlayState::Visible;
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (p.gameFocused) {
        p.monitor = MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST);
        GetMonitorInfoW(p.monitor, &mi);
        RECT client{};
        GetClientRect(fg, &client);
        MapWindowPoints(fg, nullptr, reinterpret_cast<POINT*>(&client), 2);
        // Tiny or degenerate client areas (launchers, splash screens): use the monitor.
        p.area = (client.right - client.left >= 160 && client.bottom - client.top >= 120) ? client : mi.rcMonitor;
    } else {
        p.monitor = fgUsable ? MonitorFromWindow(fg, MONITOR_DEFAULTTONEAREST) : MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
        GetMonitorInfoW(p.monitor, &mi);
        p.area = mi.rcWork;
    }
    return p;
}

RECT OverlayApp::OverlayRect(const Placement& p, float dpi) const {
    std::uint32_t w = 0;
    std::uint32_t h = 0;
    WidgetRenderer::SurfaceSize(layout_, dpi, w, h);
    const double factor = layout_.canvas.scale * dpi / 96.0;
    const auto ox = static_cast<LONG>(std::lround(layout_.canvas.offsetX * factor));
    const auto oy = static_cast<LONG>(std::lround(layout_.canvas.offsetY * factor));
    const int anchor = static_cast<int>(layout_.canvas.anchor);
    const int column = anchor % 3;
    const int row = anchor / 3;
    const LONG areaW = p.area.right - p.area.left;
    const LONG areaH = p.area.bottom - p.area.top;
    const auto lw = static_cast<LONG>(w);
    const auto lh = static_cast<LONG>(h);
    // Offsets point inward from the anchored edges; on centred axes they shift the canvas.
    LONG x = column == 0 ? p.area.left + ox : column == 1 ? p.area.left + (areaW - lw) / 2 + ox : p.area.right - lw - ox;
    LONG y = row == 0 ? p.area.top + oy : row == 1 ? p.area.top + (areaH - lh) / 2 + oy : p.area.bottom - lh - oy;

    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (p.monitor != nullptr && GetMonitorInfoW(p.monitor, &mi)) {
        const RECT& m = mi.rcMonitor;
        if (lw <= m.right - m.left) x = std::clamp(x, m.left, m.right - lw);
        if (lh <= m.bottom - m.top) y = std::clamp(y, m.top, m.bottom - lh);
    }
    return RECT{x, y, x + lw, y + lh};
}

float OverlayApp::MonitorDpi(HMONITOR monitor) const noexcept {
    UINT dx = 96;
    UINT dy = 96;
    if (monitor == nullptr || FAILED(GetDpiForMonitor(monitor, MDT_EFFECTIVE_DPI, &dx, &dy)) || dx == 0) {
        return 96.0f;
    }
    return static_cast<float>(dx);
}

void OverlayApp::UpdateRefreshRate(HMONITOR monitor) {
    refreshMonitor_ = monitor;
    int hz = 60;
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    if (monitor != nullptr && GetMonitorInfoW(monitor, &mi)) {
        DEVMODEW mode{};
        mode.dmSize = sizeof(mode);
        if (EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1) {
            hz = static_cast<int>(mode.dmDisplayFrequency);
        }
    }
    if (hz != monitorHz_) {
        log_.Write(L"monitor refresh %d Hz", hz);
    }
    monitorHz_ = hz;
    ComputeRenderHz();
}

void OverlayApp::ComputeRenderHz() noexcept {
    int hz = layout_.canvas.refreshHz;
    if (hz <= 0) {
        // Adaptive: follow the display but never beyond 144 Hz (60 / 120 / 144 tiers).
        hz = monitorHz_ >= 144 ? 144 : monitorHz_ >= 120 ? 120 : monitorHz_ >= 60 ? 60 : std::max(30, monitorHz_);
    } else {
        hz = std::clamp(hz, 10, std::max(10, monitorHz_));
    }
    if (hz != renderHz_) {
        statusDirty_ = true;
    }
    renderHz_ = hz;
}

// ------------------------------------------------------------------ frame -----------

void OverlayApp::ArmTimer() {
    const std::int64_t now = NowQpc();
    std::int64_t due100ns = (nextTickQpc_ - now) * 10'000'000 / qpcFrequency_;
    if (due100ns < 1) {
        due100ns = 1;
    }
    LARGE_INTEGER due{};
    due.QuadPart = -due100ns;
    SetWaitableTimer(timer_, &due, 0, nullptr, nullptr, FALSE);
}

void OverlayApp::Tick() {
    ++tickCount_;
    const std::int64_t tickStart = NowQpc();
    const std::uint64_t nowMs = NowMs();
    if (reloadDueMs_ != 0 && nowMs >= reloadDueMs_) {
        reloadDueMs_ = 0;
        ReloadConfig(false);
    }
    PollTelemetry(nowMs);

    const bool focusChanged = focusDirty_;
    focusDirty_ = false;
    Placement p = ComputePlacement();
    if (p.monitor != nullptr && p.monitor != refreshMonitor_) {
        UpdateRefreshRate(p.monitor);
    }
    if (focusChanged || p.gameFocused != placement_.gameFocused) {
        QUERY_USER_NOTIFICATION_STATE qs{};
        exclusiveFullscreen_ = p.gameFocused && SUCCEEDED(SHQueryUserNotificationState(&qs)) && qs == QUNS_RUNNING_D3D_FULL_SCREEN;
    }

    if (!p.visible) {
        window_.Hide();
    } else if (!window_.HasGraphics() && !RecoverGraphics()) {
        p.state = OverlayState::GraphicsError;
        p.visible = false;
    } else {
        const float dpi = MonitorDpi(p.monitor);
        const RECT rect = OverlayRect(p, dpi);
        bool ok = true;
        if (!EqualRect(&rect, &placedRect_) || dpi != dpi_) {
            if (FAILED(window_.Place(rect))) {
                ok = RecoverGraphics() && SUCCEEDED(window_.Place(rect));
            }
            placedRect_ = rect;
            dpi_ = dpi;
            needsRender_ = true;
        }
        const bool framesMatter = layout_.NeedsFrameRate();
        const std::uint64_t utcNow = UtcNowTicks();
        const std::uint64_t badgeStamp = (runtime_.benchmarkRecording ? (utcNow / 5'000'000ULL) + 1 : 0) * 2 + (runtime_.NoticeActive(utcNow) ? 1 : 0);
        const bool badgesChanged = badgeStamp != renderedBadgeStamp_;
        const bool dirty = needsRender_ || badgesChanged || !window_.IsShown() || configVersion_ != renderedConfigVersion_ ||
                           model_->SnapshotVersion() != renderedSnapshotVersion_ ||
                           (framesMatter && model_->FrameVersion() != renderedFrameVersion_);
        if (ok && dirty) {
            const std::int64_t renderStart = NowQpc();
            const PresentResult result = window_.Render(graphics_.Context(), dpi_, [this](ID2D1DeviceContext* dc) {
                renderer_.Render(dc, layout_, *model_, runtime_);
            });
            renderQpc_ += NowQpc() - renderStart;
            if (result == PresentResult::Ok) {
                ++renderCount_;
                needsRender_ = false;
                renderedConfigVersion_ = configVersion_;
                renderedSnapshotVersion_ = model_->SnapshotVersion();
                renderedFrameVersion_ = model_->FrameVersion();
                renderedBadgeStamp_ = badgeStamp;
            } else {
                log_.Write(L"present failed (%ls); recreating the device", result == PresentResult::DeviceLost ? L"device lost" : L"error");
                ok = false;
                if (RecoverGraphics()) {
                    placedRect_ = {};
                }
            }
        }
        if (ok && !needsRender_) {
            if (!window_.IsShown()) {
                window_.Show();
                LogWindowCheck();
            } else if (focusChanged) {
                window_.BringToTop();  // another top-most window may have come up with the game
            }
        } else if (!ok) {
            p.state = OverlayState::GraphicsError;
            window_.Hide();
        }
    }
    placement_ = p;

    // Visible: tick at the render rate (frame graph) or 30 Hz (snapshot-only layouts, which
    // change at the engine publish rate). Hidden: 4 Hz to notice the game coming back.
    const int tickHz = !p.visible ? 4 : (layout_.NeedsFrameRate() ? renderHz_ : std::min(renderHz_, 30));
    const std::int64_t period = qpcFrequency_ / tickHz;
    if (period != tickPeriodQpc_) {
        tickPeriodQpc_ = period;
        const std::int64_t now = NowQpc();
        if (nextTickQpc_ - now > period) {
            nextTickQpc_ = now + period;
        }
    }
    WriteStatus(false);
    tickQpc_ += NowQpc() - tickStart;
}

// ------------------------------------------------------------------ diagnostics -----

void OverlayApp::LogWindowCheck() {
    // Self-check on every show: the window must be visible, top-most and skipped by
    // hit-testing (a click at its centre must land on the window below it).
    HWND hwnd = window_.Handle();
    RECT r{};
    GetWindowRect(hwnd, &r);
    const POINT centre{(r.left + r.right) / 2, (r.top + r.bottom) / 2};
    const HWND hit = WindowFromPoint(centre);
    const auto ex = static_cast<DWORD>(GetWindowLongPtrW(hwnd, GWL_EXSTYLE));
    log_.Write(L"shown at %ld,%ld %ldx%ld (dpi %.0f, %d Hz) visible=%d topmost=%d click-through=%d", r.left, r.top, r.right - r.left,
               r.bottom - r.top, dpi_, renderHz_, IsWindowVisible(hwnd) ? 1 : 0, (ex & WS_EX_TOPMOST) != 0 ? 1 : 0, hit != hwnd ? 1 : 0);
}

// ------------------------------------------------------------------ status ----------

void OverlayApp::WriteStatus(bool force) {
    const OverlayState state = placement_.state;
    const std::uint32_t target = model_->TargetPid();
    const bool exclusive = exclusiveFullscreen_ && placement_.visible;
    const bool warp = graphics_.IsWarp();
    if (!force && !statusDirty_ && state == statusState_ && renderHz_ == statusHz_ && target == statusTarget_ && layout_.id == statusLayout_ &&
        exclusive == statusExclusive_ && warp == statusWarp_) {
        return;
    }
    if (state != statusState_) {
        log_.Write(L"state %ls -> %ls", ToString(statusState_), ToString(state));
    }
    SYSTEMTIME utc{};
    GetSystemTime(&utc);
    char time[40];
    std::snprintf(time, sizeof(time), "%04u-%02u-%02uT%02u:%02u:%02u.%03uZ", utc.wYear, utc.wMonth, utc.wDay, utc.wHour, utc.wMinute, utc.wSecond,
                  utc.wMilliseconds);
    std::string json = "{\n  \"schemaVersion\": 1,\n  \"processId\": " + std::to_string(GetCurrentProcessId()) + ",\n  \"state\": ";
    AppendJsonString(json, ToString(state));
    json += ",\n  \"refreshHz\": " + std::to_string(renderHz_) + ",\n  \"monitorHz\": " + std::to_string(monitorHz_) + ",\n  \"layoutId\": ";
    AppendJsonString(json, layout_.id);
    json += ",\n  \"targetProcessId\": " + std::to_string(target);
    json += ",\n  \"exclusiveFullscreen\": " + std::string(exclusive ? "true" : "false");
    json += ",\n  \"softwareRendering\": " + std::string(warp ? "true" : "false");
    json += ",\n  \"updatedUtc\": \"" + std::string(time) + "\"\n}\n";
    if (WriteFileAtomic(options_.statusPath, json) != ERROR_SUCCESS) {
        statusDirty_ = true;  // the hub may be reading it; retry on the next tick
        return;
    }
    statusDirty_ = false;
    statusState_ = state;
    statusHz_ = renderHz_;
    statusTarget_ = target;
    statusLayout_ = layout_.id;
    statusExclusive_ = exclusive;
    statusWarp_ = warp;
}

}  // namespace zelora::overlay
