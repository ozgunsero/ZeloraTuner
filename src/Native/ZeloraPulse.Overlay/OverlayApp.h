// =====================================================================================
//  Zelora Pulse - external overlay application loop
//  Single thread: waits on the frame timer, the config-folder change notification, the
//  quit event and (optionally) the hub process. Reads telemetry from shared memory, the
//  active layout + runtime state from JSON, tracks the game window and renders only when
//  something drawable changed.
// =====================================================================================
#pragma once

#include "OverlayLog.h"
#include "OverlayWindow.h"

#include <Zelora/Overlay/DemoSource.h>
#include <Zelora/Overlay/OverlayModel.h>
#include <Zelora/Overlay/TelemetryModel.h>
#include <Zelora/Overlay/WidgetRenderer.h>
#include <ZeloraHookStatus.h>
#include <ZeloraIpcChannel.h>

#include <windows.h>

#include <array>
#include <cstdint>
#include <memory>
#include <string>

namespace zelora::overlay {

inline constexpr wchar_t kOverlayMutexName[] = L"Local\\ZeloraPulse_Overlay";
inline constexpr wchar_t kOverlayQuitEventName[] = L"Local\\ZeloraPulse_Overlay_Quit";

struct AppOptions {
    std::wstring dataDir;       // %APPDATA%\ZeloraPulse
    std::wstring runtimePath;   // <dataDir>\runtime.json
    std::wstring statusPath;    // <dataDir>\overlay-status.json
    std::wstring logPath;       // <dataDir>\overlay.log
    std::wstring layoutOverride;
    std::uint32_t parentPid = 0;
    bool demo = false;
    bool forceAlways = false;
    double durationSec = 0;     // 0 = until quit
};

// Reported in overlay-status.json; the hub maps the names to localized text.
enum class OverlayState : std::uint8_t {
    Starting,
    Visible,
    Disabled,          // hidden by the user (hotkey / profile setting) or empty layout
    WaitingForEngine,  // telemetry engine not running (GameOnly mode)
    WaitingForGame,    // engine running, no presenting game
    GameNotFocused,
    InGameActive,      // the in-game overlay (mode B) draws for the focused game: stay hidden
    GraphicsError,
    Stopped,
};

const wchar_t* ToString(OverlayState state) noexcept;

class OverlayApp {
public:
    explicit OverlayApp(AppOptions options);
    ~OverlayApp();
    OverlayApp(const OverlayApp&) = delete;
    OverlayApp& operator=(const OverlayApp&) = delete;

    int Run(HINSTANCE instance);

private:
    struct Placement {
        bool visible = false;
        OverlayState state = OverlayState::Starting;
        RECT area{};          // screen pixels the canvas is anchored in
        HMONITOR monitor = nullptr;
        bool gameFocused = false;
    };

    static LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    static void CALLBACK WinEventProc(HWINEVENTHOOK hook, DWORD event, HWND hwnd, LONG idObject, LONG idChild, DWORD thread, DWORD time);

    bool InitGraphics();
    bool RecoverGraphics();
    void Tick();
    void PollTelemetry(std::uint64_t nowMs);
    void ReloadConfig(bool force);
    Placement ComputePlacement() const;
    RECT OverlayRect(const Placement& p, float dpi) const;
    void UpdateRefreshRate(HMONITOR monitor);
    void ComputeRenderHz() noexcept;
    float MonitorDpi(HMONITOR monitor) const noexcept;
    void WatchLayoutDirectory(const std::wstring& layoutPath);
    void ArmTimer();
    void WriteStatus(bool force);
    void LogWindowCheck();
    bool PumpMessages();

    AppOptions options_;
    OverlayLog log_;
    OverlayWindow window_;
    GraphicsDevice graphics_;
    WidgetRenderer renderer_;
    ipc::TelemetryReader reader_;
    DemoSource demo_;
    std::unique_ptr<TelemetryModel> model_;
    std::unique_ptr<ipc::TelemetrySnapshot> scratch_;
    std::unique_ptr<std::array<ipc::FrameRecord, ipc::kFrameRingCapacity>> frames_;

    Layout layout_;
    RuntimeState runtime_;
    std::wstring layoutPath_;
    FILETIME runtimeStamp_{};
    FILETIME layoutStamp_{};
    std::uint64_t configVersion_ = 1;
    std::uint64_t reloadDueMs_ = 0;

    HANDLE quitEvent_ = nullptr;
    HANDLE parentProcess_ = nullptr;
    HANDLE timer_ = nullptr;
    HANDLE dataChange_ = nullptr;
    HANDLE layoutChange_ = nullptr;
    std::wstring layoutWatchDir_;
    HWINEVENTHOOK foregroundHook_ = nullptr;
    HWINEVENTHOOK minimizeHook_ = nullptr;

    bool focusDirty_ = true;
    bool quit_ = false;
    std::uint64_t startMs_ = 0;
    std::uint64_t lastOpenAttemptMs_ = 0;
    std::uint64_t lastDemoMs_ = 0;
    std::uint64_t lastPublishCount_ = 0;
    std::uint64_t lastSessionId_ = 0;
    std::uint64_t renderedSnapshotVersion_ = 0;
    std::uint64_t renderedFrameVersion_ = 0;
    std::uint64_t renderedBadgeStamp_ = 0;
    bool needsRender_ = true;
    std::uint64_t tickCount_ = 0;
    std::uint64_t renderCount_ = 0;
    std::int64_t tickQpc_ = 0;
    std::int64_t renderQpc_ = 0;
    std::uint64_t renderedConfigVersion_ = 0;
    std::uint64_t graphicsRetryMs_ = 0;
    std::int64_t qpcFrequency_ = 1;
    std::int64_t nextTickQpc_ = 0;
    std::int64_t tickPeriodQpc_ = 0;
    std::int64_t startQpc_ = 0;

    mutable ipc::HookStatusProbe hookProbe_;
    // Last foreground pid checked against our own executables (the hub must never get the overlay).
    mutable DWORD ownCheckPid_ = 0;
    mutable bool ownCheckResult_ = false;
    HMONITOR refreshMonitor_ = nullptr;
    int monitorHz_ = 60;
    int renderHz_ = 60;
    float dpi_ = 96.0f;
    RECT placedRect_{};
    Placement placement_;
    bool exclusiveFullscreen_ = false;

    // Last written status (to write only on change).
    OverlayState statusState_ = OverlayState::Starting;
    int statusHz_ = -1;
    std::uint32_t statusTarget_ = 0xFFFFFFFF;
    std::wstring statusLayout_;
    bool statusExclusive_ = false;
    bool statusWarp_ = false;
    bool statusDirty_ = true;
};

}  // namespace zelora::overlay
