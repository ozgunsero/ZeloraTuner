// =====================================================================================
//  Zelora Pulse - native string table (TR / EN / DE)
//  Used by the native console tools. The C# DesktopHub uses .resx resources with the
//  same keys (StrId names) so translations stay aligned across the product.
// =====================================================================================
#pragma once

#include <windows.h>

#include <array>
#include <cstddef>
#include <string_view>

namespace zelora::loc {

enum class Language : std::size_t { Turkish = 0, English = 1, German = 2 };

enum class StrId : std::size_t {
    AppTitle,
    ConsoleSubtitle,
    HostSubtitle,
    WaitingForEngine,
    EngineRunning,
    EngineStopped,
    EngineStale,
    Heartbeat,
    SectionFrames,
    SectionCpu,
    SectionGpu,
    SectionMemory,
    SectionDisk,
    SectionNetwork,
    SectionSources,
    NoTarget,
    Target,
    Foreground,
    Background,
    Fps,
    Average,
    OnePercentLow,
    PointOnePercentLow,
    FrameTime,
    PresentApi,
    Stutters,
    Window,
    Frames,
    Load,
    MaxCore,
    Clock,
    Temperature,
    Hotspot,
    MemJunction,
    Power,
    Fan,
    Vram,
    Used,
    Commit,
    PageFaults,
    HardFaults,
    Read,
    Write,
    Active,
    Ping,
    Jitter,
    Loss,
    EventsLost,
    RingDropped,
    PressCtrlC,
    EtwUnavailable,
    EtwStarted,
    IpcFailed,
    EngineStarted,
    EngineStopping,
    NotElevatedHint,
    HostStatusLine,
    Count
};

using Row = std::array<std::wstring_view, 3>;  // TR, EN, DE

inline constexpr std::array<Row, static_cast<std::size_t>(StrId::Count)> kTable = {{
    {L"ZELORA PULSE", L"ZELORA PULSE", L"ZELORA PULSE"},
    {L"Telemetri Test Konsolu", L"Telemetry Test Console", L"Telemetrie-Testkonsole"},
    {L"Telemetri Motoru", L"Telemetry Engine", L"Telemetrie-Engine"},
    {L"Telemetri motoru bekleniyor (ZeloraPulse.TelemetryHost.exe çalışıyor mu?)",
     L"Waiting for the telemetry engine (is ZeloraPulse.TelemetryHost.exe running?)",
     L"Warte auf die Telemetrie-Engine (läuft ZeloraPulse.TelemetryHost.exe?)"},
    {L"Motor: Çalışıyor", L"Engine: Running", L"Engine: Läuft"},
    {L"Motor: Durdu", L"Engine: Stopped", L"Engine: Gestoppt"},
    {L"Motor: Yanıt vermiyor", L"Engine: Not responding", L"Engine: Reagiert nicht"},
    {L"Heartbeat", L"Heartbeat", L"Heartbeat"},
    {L"KARE ANALİZİ", L"FRAME ANALYSIS", L"FRAME-ANALYSE"},
    {L"CPU", L"CPU", L"CPU"},
    {L"GPU", L"GPU", L"GPU"},
    {L"BELLEK", L"MEMORY", L"SPEICHER"},
    {L"DİSK", L"DISK", L"DATENTRÄGER"},
    {L"AĞ", L"NETWORK", L"NETZWERK"},
    {L"KAYNAKLAR", L"SOURCES", L"QUELLEN"},
    {L"Kare üreten hedef süreç yok", L"No presenting target process", L"Kein präsentierender Zielprozess"},
    {L"Hedef", L"Target", L"Ziel"},
    {L"ön planda", L"foreground", L"Vordergrund"},
    {L"arka planda", L"background", L"Hintergrund"},
    {L"FPS", L"FPS", L"FPS"},
    {L"Ort", L"Avg", L"Ø"},
    {L"%1 Low", L"1% Low", L"1% Low"},
    {L"%0.1 Low", L"0.1% Low", L"0.1% Low"},
    {L"Kare süresi", L"Frame time", L"Frametime"},
    {L"Present API", L"Present API", L"Present-API"},
    {L"Takılma (pencere/toplam)", L"Stutters (window/total)", L"Ruckler (Fenster/gesamt)"},
    {L"Pencere", L"Window", L"Fenster"},
    {L"kare", L"frames", L"Frames"},
    {L"Yük", L"Load", L"Last"},
    {L"Maks çekirdek", L"Max core", L"Max. Kern"},
    {L"Saat", L"Clock", L"Takt"},
    {L"Sıcaklık", L"Temp", L"Temp."},
    {L"Hotspot", L"Hotspot", L"Hotspot"},
    {L"Bellek bağlantı", L"Mem junction", L"Speicher-Junction"},
    {L"Güç", L"Power", L"Leistung"},
    {L"Fan", L"Fan", L"Lüfter"},
    {L"VRAM", L"VRAM", L"VRAM"},
    {L"Kullanılan", L"Used", L"Belegt"},
    {L"Commit", L"Commit", L"Commit"},
    {L"Sayfa hatası", L"Page faults", L"Seitenfehler"},
    {L"Sert", L"Hard", L"Hart"},
    {L"Okuma", L"Read", L"Lesen"},
    {L"Yazma", L"Write", L"Schreiben"},
    {L"Aktif", L"Active", L"Aktiv"},
    {L"Ping", L"Ping", L"Ping"},
    {L"Jitter", L"Jitter", L"Jitter"},
    {L"Kayıp", L"Loss", L"Verlust"},
    {L"ETW kayıp olay", L"ETW events lost", L"ETW-Ereignisse verloren"},
    {L"Halka kaçırılan", L"Ring dropped", L"Ring verworfen"},
    {L"Çıkmak için Ctrl+C", L"Press Ctrl+C to exit", L"Strg+C zum Beenden"},
    {L"ETW kare izleme başlatılamadı (hata %lu). Yönetici olarak çalıştırın veya 'Performance Log Users' grubuna ekleyin. Sensörler çalışmaya devam ediyor.",
     L"ETW frame tracing could not start (error %lu). Run as administrator or join 'Performance Log Users'. Sensors keep running.",
     L"ETW-Frame-Tracing konnte nicht starten (Fehler %lu). Als Administrator ausführen oder 'Leistungsprotokollbenutzer' beitreten. Sensoren laufen weiter."},
    {L"ETW kare izleme aktif (olay kimliği filtresi: %ls).", L"ETW frame tracing active (event-id filter: %ls).",
     L"ETW-Frame-Tracing aktiv (Event-ID-Filter: %ls)."},
    {L"Paylaşımlı bellek açılamadı: %ls (Win32 %lu).", L"Shared memory could not be created: %ls (Win32 %lu).",
     L"Gemeinsamer Speicher konnte nicht erstellt werden: %ls (Win32 %lu)."},
    {L"Motor başladı. Kanal: %ls", L"Engine started. Channel: %ls", L"Engine gestartet. Kanal: %ls"},
    {L"Motor durduruluyor...", L"Stopping engine...", L"Engine wird gestoppt..."},
    {L"İpucu: Kare analizi için bu aracı yönetici olarak çalıştırın.", L"Hint: run this tool as administrator for frame analysis.",
     L"Hinweis: Für die Frame-Analyse als Administrator ausführen."},
    {L"[durum] hedef PID %lu | %.1f FPS | yayın %llu | kare %llu | kuyruk taşması %llu | ETW kayıp %lu",
     L"[status] target PID %lu | %.1f FPS | published %llu | frames %llu | queue overflow %llu | ETW lost %lu",
     L"[Status] Ziel-PID %lu | %.1f FPS | veröffentlicht %llu | Frames %llu | Queue-Überlauf %llu | ETW verloren %lu"},
}};

inline Language DetectLanguage() noexcept {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_TURKISH: return Language::Turkish;
        case LANG_GERMAN: return Language::German;
        default: return Language::English;
    }
}

inline Language ParseLanguage(std::wstring_view code, Language fallback) noexcept {
    if (code == L"tr" || code == L"TR") return Language::Turkish;
    if (code == L"en" || code == L"EN") return Language::English;
    if (code == L"de" || code == L"DE") return Language::German;
    return fallback;
}

class Strings {
public:
    explicit Strings(Language language) noexcept : language_(language) {}
    std::wstring_view operator()(StrId id) const noexcept {
        return kTable[static_cast<std::size_t>(id)][static_cast<std::size_t>(language_)];
    }
    // Table entries are NUL-terminated literals, so data() is safe for printf-style use.
    const wchar_t* C(StrId id) const noexcept { return (*this)(id).data(); }
    Language Lang() const noexcept { return language_; }

private:
    Language language_;
};

}  // namespace zelora::loc
