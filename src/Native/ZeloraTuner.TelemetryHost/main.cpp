// =====================================================================================
//  ZeloraTuner.TelemetryHost - runs the native telemetry engine (shared memory writer).
//
//  Usage: ZeloraTuner.TelemetryHost.exe [options]
//    --lang tr|en|de        UI language (default: Windows UI language)
//    --publish-ms N         snapshot publish interval (default 100)
//    --sensor-ms N          hardware sampling interval (default 500)
//    --window-sec N         frame statistics window (default 10)
//    --process NAME.exe     force the frame-analysis target by executable name
//    --pid N                force the frame-analysis target by PID
//    --ping-host HOST|off   ICMP latency probe target (default 1.1.1.1)
//    --no-etw / --no-nvml / --no-hwinfo   disable a back-end
//    --duration-sec N       exit automatically after N seconds (automation / CI)
//    --quiet                no periodic status lines
// =====================================================================================
#include <ConsoleOut.h>
#include <Localization.h>
#include <Zelora/Telemetry/TelemetryEngine.h>

#include <cwchar>
#include <string>
#include <string_view>

using namespace zelora;

namespace {

HANDLE g_stopEvent = nullptr;

BOOL WINAPI OnConsoleCtrl(DWORD type) {
    if (type == CTRL_C_EVENT || type == CTRL_BREAK_EVENT || type == CTRL_CLOSE_EVENT || type == CTRL_SHUTDOWN_EVENT ||
        type == CTRL_LOGOFF_EVENT) {
        if (g_stopEvent != nullptr) {
            SetEvent(g_stopEvent);
        }
        return TRUE;
    }
    return FALSE;
}

std::uint32_t ParseU32(const wchar_t* text, std::uint32_t fallback) {
    if (text == nullptr) {
        return fallback;
    }
    wchar_t* end = nullptr;
    const unsigned long v = std::wcstoul(text, &end, 10);
    return end != text ? static_cast<std::uint32_t>(v) : fallback;
}

}  // namespace

int wmain(int argc, wchar_t** argv) {
    telemetry::EngineConfig config;
    loc::Language language = loc::DetectLanguage();
    std::uint32_t durationSec = 0;
    bool quiet = false;

    for (int i = 1; i < argc; ++i) {
        const std::wstring_view arg = argv[i];
        const wchar_t* next = i + 1 < argc ? argv[i + 1] : nullptr;
        if (arg == L"--lang" && next) { language = loc::ParseLanguage(next, language); ++i; }
        else if (arg == L"--publish-ms" && next) { config.publishIntervalMs = std::max<std::uint32_t>(16, ParseU32(next, 100)); ++i; }
        else if (arg == L"--sensor-ms" && next) { config.sensors.intervalMs = std::max<std::uint32_t>(100, ParseU32(next, 500)); ++i; }
        else if (arg == L"--window-sec" && next) { config.analyzer.windowSeconds = std::max<std::uint32_t>(1, ParseU32(next, 10)); ++i; }
        else if (arg == L"--process" && next) { config.analyzer.forcedProcessName = next; ++i; }
        else if (arg == L"--pid" && next) { config.analyzer.forcedPid = ParseU32(next, 0); ++i; }
        else if (arg == L"--ping-host" && next) {
            if (std::wstring_view(next) == L"off") config.sensors.enablePing = false; else config.sensors.pingHost = next;
            ++i;
        }
        else if (arg == L"--no-etw") { config.enableEtw = false; }
        else if (arg == L"--no-nvml") { config.sensors.enableNvml = false; }
        else if (arg == L"--no-hwinfo") { config.sensors.enableHwInfo = false; }
        else if (arg == L"--duration-sec" && next) { durationSec = ParseU32(next, 0); ++i; }
        else if (arg == L"--quiet") { quiet = true; }
    }

    const loc::Strings s(language);
    g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    SetConsoleCtrlHandler(&OnConsoleCtrl, TRUE);

    con::Print(L"%ls · %ls\n", s.C(loc::StrId::AppTitle), s.C(loc::StrId::HostSubtitle));
    if (!con::IsProcessElevated()) {
        con::Print(L"%ls\n", s.C(loc::StrId::NotElevatedHint));
    }

    telemetry::TelemetryEngine engine(config);
    const telemetry::EngineStartReport report = engine.Start();
    if (!report.Ok()) {
        con::Print(s.C(loc::StrId::IpcFailed), ipc::ToString(report.ipc), static_cast<unsigned long>(report.ipcWin32Error));
        con::Print(L"\n");
        return 2;
    }
    con::Print(s.C(loc::StrId::EngineStarted), ipc::kTelemetryMappingName);
    con::Print(L"\n");
    if (report.etwStatus == ERROR_SUCCESS) {
        const bool filtered = (engine.Status().capabilities & ipc::SourceFlags::EtwEventIdFilter) != 0;
        con::Print(s.C(loc::StrId::EtwStarted), filtered ? L"on" : L"off");
    } else {
        con::Print(s.C(loc::StrId::EtwUnavailable), static_cast<unsigned long>(report.etwStatus));
    }
    con::Print(L"\n%ls\n", s.C(loc::StrId::PressCtrlC));

    const ULONGLONG startTick = GetTickCount64();
    for (;;) {
        const DWORD wait = WaitForSingleObject(g_stopEvent, 5000);
        if (wait == WAIT_OBJECT_0) {
            break;
        }
        if (durationSec > 0 && GetTickCount64() - startTick >= durationSec * 1000ull) {
            break;
        }
        if (!quiet) {
            const telemetry::EngineStatus st = engine.Status();
            con::Print(s.C(loc::StrId::HostStatusLine), static_cast<unsigned long>(st.targetPid),
                       std::isfinite(st.instantFps) ? st.instantFps : 0.0, static_cast<unsigned long long>(st.publishCount),
                       static_cast<unsigned long long>(st.framesPublished), static_cast<unsigned long long>(st.queueOverflows),
                       static_cast<unsigned long>(st.etwEventsLost));
            con::Print(L"\n");
        }
    }

    con::Print(L"%ls\n", s.C(loc::StrId::EngineStopping));
    engine.Stop();
    CloseHandle(g_stopEvent);
    return 0;
}
