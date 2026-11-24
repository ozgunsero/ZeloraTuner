// =====================================================================================
//  ZeloraTuner.Overlay - external overlay (mode A): click-through D2D/DirectComposition
//  window that draws the active DesktopHub layout over the focused game.
//
//  Normally started by the DesktopHub (no admin rights needed). Options:
//    --data-dir <dir>        configuration folder (default %APPDATA%\ZeloraTuner)
//    --runtime <file>        runtime state file      (default <data>\runtime.json)
//    --layout <file>         draw this layout instead of the active one
//    --status <file>         status output            (default <data>\overlay-status.json)
//    --parent-pid <pid>      exit when this process exits (the hub passes its own pid)
//    --always                show over any foreground window (not only the game)
//    --demo                  synthetic telemetry instead of the engine
//    --duration-sec <n>      exit after n seconds (tests)
//    --capture <png>         render one frame of the layout with demo data to a PNG and exit
//    --capture-dpi <n>       DPI for --capture (default 96)
//    --capture-seconds <n>   demo history length before the capture (default 12)
//    --dump-catalog <file>   write the metric catalog / string keys as JSON and exit
//  Exit codes: 0 ok, 2 already running, 3 invalid arguments, 4 parent not running,
//              5 window/timer failure, 6 capture failure, 7 file write failure.
// =====================================================================================
#include "OverlayApp.h"

#include <Zelora/Overlay/DemoSource.h>
#include <Zelora/Overlay/GraphicsDevice.h>
#include <Zelora/Overlay/MetricCatalog.h>
#include <Zelora/Overlay/WidgetRenderer.h>

#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>
#include <windows.h>

#include <cwchar>
#include <memory>
#include <string>
#include <vector>

using namespace zelora::overlay;

namespace {

struct CommandLine {
    AppOptions app;
    std::wstring capturePath;
    float captureDpi = 96.0f;
    double captureSeconds = 12.0;
    std::wstring dumpCatalogPath;
    bool valid = true;
};

std::wstring DefaultDataDir() {
    PWSTR roaming = nullptr;
    std::wstring dir;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_RoamingAppData, KF_FLAG_CREATE, nullptr, &roaming))) {
        dir = std::wstring(roaming) + L"\\ZeloraTuner";
    }
    CoTaskMemFree(roaming);
    return dir;
}

bool ParseNumber(const wchar_t* text, double& out) {
    wchar_t* end = nullptr;
    out = std::wcstod(text, &end);
    return end != text && *end == L'\0';
}

CommandLine Parse() {
    CommandLine cl;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argv != nullptr && i < argc; ++i) {
        const std::wstring arg = argv[i];
        const bool hasValue = i + 1 < argc;
        double number = 0;
        if (arg == L"--data-dir" && hasValue) cl.app.dataDir = argv[++i];
        else if (arg == L"--runtime" && hasValue) cl.app.runtimePath = argv[++i];
        else if (arg == L"--layout" && hasValue) cl.app.layoutOverride = argv[++i];
        else if (arg == L"--status" && hasValue) cl.app.statusPath = argv[++i];
        else if (arg == L"--parent-pid" && hasValue && ParseNumber(argv[++i], number) && number > 0) cl.app.parentPid = static_cast<std::uint32_t>(number);
        else if (arg == L"--always") cl.app.forceAlways = true;
        else if (arg == L"--demo") cl.app.demo = true;
        else if (arg == L"--duration-sec" && hasValue && ParseNumber(argv[++i], number) && number > 0) cl.app.durationSec = number;
        else if (arg == L"--capture" && hasValue) cl.capturePath = argv[++i];
        else if (arg == L"--capture-dpi" && hasValue && ParseNumber(argv[++i], number) && number >= 48 && number <= 480) cl.captureDpi = static_cast<float>(number);
        else if (arg == L"--capture-seconds" && hasValue && ParseNumber(argv[++i], number) && number >= 0.2 && number <= 120) cl.captureSeconds = number;
        else if (arg == L"--dump-catalog" && hasValue) cl.dumpCatalogPath = argv[++i];
        else cl.valid = false;
    }
    if (argv != nullptr) {
        LocalFree(argv);
    }
    if (cl.app.dataDir.empty()) cl.app.dataDir = DefaultDataDir();
    while (!cl.app.dataDir.empty() && (cl.app.dataDir.back() == L'\\' || cl.app.dataDir.back() == L'/')) cl.app.dataDir.pop_back();
    if (cl.app.runtimePath.empty()) cl.app.runtimePath = cl.app.dataDir + L"\\runtime.json";
    if (cl.app.statusPath.empty()) cl.app.statusPath = cl.app.dataDir + L"\\overlay-status.json";
    cl.app.logPath = cl.app.dataDir + L"\\overlay.log";
    return cl;
}

void AppendEscaped(std::string& out, std::string_view text) {
    out.push_back('"');
    for (const char c : text) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    out.push_back('"');
}

int DumpCatalog(const std::wstring& path) {
    std::string json = "{\n  \"metrics\": [\n";
    const auto metrics = AllMetrics();
    for (std::size_t i = 0; i < metrics.size(); ++i) {
        const MetricDefinition& m = metrics[i];
        json += "    {\"id\": ";
        AppendEscaped(json, m.name);
        json += ", \"unit\": ";
        AppendEscaped(json, WideToUtf8(m.unit));
        json += ", \"format\": ";
        AppendEscaped(json, WideToUtf8(m.defaultFormat));
        json += ", \"englishShort\": ";
        AppendEscaped(json, WideToUtf8(m.englishShort));
        json += i + 1 < metrics.size() ? "},\n" : "}\n";
    }
    json += "  ],\n  \"stringKeys\": [";
    const auto keys = OverlayStrings::FixedKeys();
    for (std::size_t i = 0; i < keys.size(); ++i) {
        AppendEscaped(json, keys[i]);
        if (i + 1 < keys.size()) json += ", ";
    }
    json += "]\n}\n";
    return WriteFileAtomic(path, json) == ERROR_SUCCESS ? 0 : 7;
}

int Capture(const CommandLine& cl) {
    GraphicsDevice device;
    WidgetRenderer renderer;
    if (FAILED(device.CreateDevice()) || FAILED(renderer.Bind(device.D2DFactory(), device.DWrite(), device.Context()))) {
        return 6;
    }
    RuntimeState runtime;
    std::wstring error;
    std::vector<std::wstring> warnings;
    LoadRuntimeFile(cl.app.runtimePath, runtime, error, warnings);  // optional: strings / culture / alerts

    std::wstring layoutPath = cl.app.layoutOverride.empty() ? runtime.activeLayoutPath : cl.app.layoutOverride;
    Layout layout;
    if (layoutPath.empty() || !LoadLayoutFile(layoutPath, layout, error, warnings)) {
        layout = CreateFallbackLayout();
    }

    auto model = std::make_unique<TelemetryModel>();
    auto snapshot = std::make_unique<zelora::ipc::TelemetrySnapshot>();
    auto frames = std::make_unique<std::array<zelora::ipc::FrameRecord, 2048>>();
    DemoSource demo;
    for (double t = 0.1; t <= cl.captureSeconds + 1e-9; t += 0.1) {
        demo.Snapshot(t, *snapshot);
        model->OnSnapshot(*snapshot, DemoSource::kPublishIntervalMs);
        const std::size_t n = demo.Frames(t, std::span<zelora::ipc::FrameRecord>(frames->data(), frames->size()));
        model->OnFrames(std::span<const zelora::ipc::FrameRecord>(frames->data(), n));
    }

    std::uint32_t width = 0;
    std::uint32_t height = 0;
    WidgetRenderer::SurfaceSize(layout, cl.captureDpi, width, height);
    std::vector<std::uint32_t> pixels;
    HRESULT hr = device.RenderToPixels(width, height, cl.captureDpi, [&](ID2D1DeviceContext* dc) { renderer.Render(dc, layout, *model, runtime); }, pixels);
    if (SUCCEEDED(hr)) {
        hr = WritePng(cl.capturePath, width, height, pixels);
    }
    return SUCCEEDED(hr) ? 0 : 6;
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const CommandLine cl = Parse();
    if (!cl.valid || cl.app.dataDir.empty()) {
        return 3;
    }
    if (!cl.dumpCatalogPath.empty()) {
        return DumpCatalog(cl.dumpCatalogPath);
    }
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE))) {
        return 6;
    }
    int exitCode = 0;
    if (!cl.capturePath.empty()) {
        exitCode = Capture(cl);
    } else {
        CreateDirectoryW(cl.app.dataDir.c_str(), nullptr);
        HANDLE mutex = CreateMutexW(nullptr, TRUE, kOverlayMutexName);
        if (mutex == nullptr || GetLastError() == ERROR_ALREADY_EXISTS) {
            exitCode = 2;
        } else {
            auto app = std::make_unique<OverlayApp>(cl.app);
            exitCode = app->Run(instance);
            app.reset();
            ReleaseMutex(mutex);
        }
        if (mutex != nullptr) {
            CloseHandle(mutex);
        }
    }
    CoUninitialize();
    return exitCode;
}
