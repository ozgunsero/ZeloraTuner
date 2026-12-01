# Zelora Pulse — Mimari (Faz 1–5)

## 1. Çözüm yapısı

```
ZeloraPulse/
├─ ZeloraPulse.sln
├─ build/
│  ├─ ZeloraPulse.Native.props          ortak C++20 / x64 / W4+WX / statik CRT ayarları
│  └─ ZeloraPulse.Managed.props         ortak .NET 10 / x64 / nullable / uyarı = hata ayarları
├─ docs/ARCHITECTURE.md
├─ src/
│  ├─ Native/
│  │  ├─ ZeloraPulse.SharedIPC/         [Faz 1] IPC sözleşmesi (statik lib)
│  │  │  ├─ include/ZeloraSharedMemory.h   bellek haritası + seqlock/ring protokolleri
│  │  │  ├─ include/ZeloraIpcChannel.h     Win32 mapping: TelemetryWriter / TelemetryReader
│  │  │  └─ src/ZeloraIpcChannel.cpp
│  │  ├─ ZeloraPulse.TelemetryCore/     [Faz 1] telemetri motoru (statik lib)
│  │  │  ├─ EtwPresentTracer            ETW gerçek zamanlı oturum (DXGI / D3D9 / DxgKrnl)
│  │  │  ├─ FrameAnalyzer               süreç takibi, hedef seçimi, FPS / %1 / %0.1 / takılma
│  │  │  ├─ SensorHub                   tek PDH sorgusu + sensör iş parçacığı
│  │  │  ├─ CpuSensor / GpuSensor / MemorySensor / DiskSensor / NetworkSensor / PingMonitor
│  │  │  ├─ NvmlGpuBackend              NVIDIA (nvml.dll, dinamik yükleme)
│  │  │  ├─ HwInfoBridge                HWiNFO paylaşımlı bellek köprüsü (sürücü gerektiren sensörler)
│  │  │  └─ TelemetryEngine             kompozisyon kökü, tek IPC yazarı
│  │  ├─ ZeloraPulse.TelemetryHost/     [Faz 1] motoru çalıştıran konsol uygulaması
│  │  ├─ ZeloraPulse.TelemetryConsole/  [Faz 1] bağımsız okuyucu / canlı doğrulama aracı
│  │  ├─ Shared/                        Localization.h (TR/EN/DE), ConsoleOut.h
│  │  ├─ ZeloraPulse.OverlayCore/       [Faz 3] JSON okuyucu, düzen/runtime modeli, metrik kataloğu,
│  │  │                                  veri modeli, D2D/DirectWrite widget çizici (statik lib)
│  │  ├─ ZeloraPulse.Overlay/           [Faz 3] harici overlay (mod A): tıklama geçirgen DirectComposition penceresi
│  │  ├─ ZeloraPulse.RenderHook/        [Faz 4] oyun içi overlay DLL: DXGI kancası (DX11/DX12) + Vulkan katmanı, ImGui
│  │  └─ ZeloraPulse.Injector/          [Faz 4] tek oyuna güvenli yükleme / kaldırma (anti-cheat denetimli)
│  └─ Managed/
│     ├─ ZeloraPulse.Telemetry.Client/  [Faz 2] C# MMF okuyucu (yönetilmeyen tampon, sıfır GC)
│     ├─ ZeloraPulse.Core/              [Faz 2] metrikler, JSON düzen modeli, uyarı motoru, profiller, depolama
│     ├─ ZeloraPulse.Localization/      [Faz 2] Strings(.tr/.de).resx + çalışma anında dil değişimi
│     ├─ ZeloraPulse.DesktopHub/        [Faz 2] WPF (.NET 10) kontrol paneli + düzen tasarımcısı
│     └─ ZeloraPulse.Companion/         [Faz 5] web eşlikçisi: HTTP + WebSocket sunucu, gömülü web arayüzü
├─ third_party/                       [Faz 4] imgui 1.91.9 (MIT), Vulkan-Headers 1.4.309 (Apache-2.0)
├─ tools/
│  ├─ gen_strings.py                    TR/EN/DE metin tablosu → Strings(.tr/.de).resx (tek kaynak)
│  └─ gen_sln.py                        ZeloraPulse.sln üretici
└─ tests/
   ├─ ZeloraPulse.NativeTests/          [Faz 1+3+4] protokol, analiz, sensör, overlay çekirdeği, runtime alanları
   ├─ ZeloraPulse.ManagedTests/         [Faz 2–5] C# katmanı, IPC, overlay sözleşmeleri, uçtan uca kanca, analizör, web sunucu (423 kontrol)
   └─ ZeloraPulse.HookTestApp/          [Faz 4] DX11 / DX12 / Vulkan test "oyunu"
```

Tüm fazların (1–5) projeleri mevcuttur.
UI metinleri `tools/gen_strings.py` içinde tutulur, resx dosyaları buradan üretilir
(`python tools/gen_strings.py src/Managed/ZeloraPulse.Localization`).

Bağımlılık yönü tek yönlüdür: `SharedIPC ← TelemetryCore ← TelemetryHost`; tüketiciler
(Console, DesktopHub, Overlay, Hook, Companion) **yalnızca** `SharedIPC` sözleşmesine bağlıdır,
motora doğrudan bağlanmaz.

## 2. Paylaşımlı bellek haritası (`Local\ZeloraPulse_Telemetry_v1`, v1.0)

| Ofset   | Boyut     | Blok                | Not |
|---------|-----------|---------------------|-----|
| 0       | 256 B     | `SharedHeader`      | magic `ZLRT`, sürüm, tüm ofsetler, heartbeat, yetenek bayrakları, sessionId |
| 256     | 3648 B    | `SnapshotBlock`     | 64 B seqlock sayacı (ayrı cache line) + `TelemetrySnapshot` (3544 B) |
| 3904    | 64 B      | `FrameRingHeader`   | `writeIndex` (ayrı cache line) |
| 3968    | 131072 B  | `FrameRecord[4096]` | 32 B kayıtlar, slot başına sıra numarası |
| —       | 135040 B  | toplam              | tüm boyut/ofsetler `static_assert` ile kilitli |

`TelemetrySnapshot` içeriği: `FrameStats` (224 B) · `CpuStats` (2224 B, 128 mantıksal çekirdek) ·
`GpuStats[4]` (4×208 B) · `MemoryStats` (48 B) · `DiskStats` (24 B) · `NetworkStats` (160 B).

**Protokoller**
- *Snapshot — seqlock:* yazar sayacı tek sayıya çeker → veriyi kopyalar → çift sayıya çeker.
  Okuyucu `s1` (çift) okur, kopyalar, `s2 == s1` ise tutarlıdır; değilse tekrar dener. Yazar asla beklemez.
- *Kare halkası — SPMC broadcast:* slot sırası `index+1` olduğunda kayıt geçerlidir. Her okuyucu kendi imlecini
  tutar; geride kalırsa kaçırılan kayıt sayısını öğrenir, asla bozuk veri okumaz.
- *Yazar yeniden başlarsa:* `sessionId` değişir, okuyucular imleçlerini sıfırlar.
- *Sürümleme:* major = uyumsuz düzen; minor = yalnızca rezerv alana ekleme. Okuyucular başlıktaki ofsetleri kullanır.
- *Değer yok:* `float` alanlar NaN; zaman damgaları ham QPC (`qpcFrequency` başlıkta).
- *Güvenlik:* DACL = SYSTEM/Administrators/oluşturan kullanıcı tam, Authenticated Users salt-okunur;
  bütünlük etiketi Low + No-Write-Up. Tek yazar `Local\ZeloraPulse_Telemetry_v1_WriterLock` mutex'i ile garanti.

## 3. İş parçacığı modeli

```
 ETW tüketici (ABOVE_NORMAL) ──PresentEvent(24 B)──▶ SPSC kuyruk (65536, kilitsiz)
                                                        │
 Analiz iş parçacığı (16 ms tick) ◀─────────────────────┘
   ├─ FrameAnalyzer.OnEvent / Tick (ön plan penceresi → hedef seçimi)
   ├─ hedef karesi ──▶ RingPush (paylaşımlı halka, anında)
   └─ her 100 ms: FillStats + SensorHub.CopyLatest ──▶ SeqlockPublish  + ETW Flush
 Sensör iş parçacığı (BELOW_NORMAL, 500 ms): PdhCollect ×1 → CPU / GPU / RAM / Disk / Ağ, HWiNFO kopyası
 Ping iş parçacığı (BELOW_NORMAL, 1 s): ICMP echo, RFC 3550 jitter
```

Sabit durumda **heap tahsisi yok**: süreç tablosu (64 slot), pencere halkası (16384 kare),
yüzdelik hesap tamponu, PDH dizi tamponu ve HWiNFO kopyası önceden ayrılır.

## 4. Kare analizi

| Kaynak | Olaylar | Kapsam |
|---|---|---|
| Microsoft-Windows-DXGI | Present_Start/Stop 42/43, PresentMPO 55/56 | D3D10/11/12 (+ DXGI interop Vulkan) |
| Microsoft-Windows-D3D9 | Present_Start/Stop 1/2 | D3D9 |
| Microsoft-Windows-DxgKrnl | Flip 168, FlipMPO 252, Present 184 | yerel Vulkan / OpenGL |

- Kare zamanı = ardışık `Present_Start` damgaları arası (PresentMon *MsBetweenPresents*).
- Present API süresi = aynı iş parçacığında Start→Stop.
- DXGI/D3D9 olayı gören süreçte DxgKrnl olayları 2 s yok sayılır (çift sayım yok); DxgKrnl olayları
  0,5 ms içinde birleştirilir.
- Hedef seçimi: ön plan penceresinin sahibi (≥5 FPS) → mevcut hedef (2 s boyunca sunuyorsa) → en hızlı sunan süreç.
  `dwm.exe`, `csrss.exe`, `ZeloraPulse.*` hariç. `--process` / `--pid` ile zorlanabilir.
- 10 s kayan pencere: Ort. FPS, **%1 Low / %0.1 Low = en yavaş %1 / %0,1 karelerin ortalamasından FPS**,
  P99 / P99.9, min/maks; O(n) `nth_element`, tahsissiz.
- Takılma: kare süresi > 2× EWMA tabanı **ve** taban + 4 ms. Sıçramalar tabana kırpılarak eklenir.

## 5. Donanım kaynak matrisi

| Metrik | Birincil | Yedek |
|---|---|---|
| CPU yük (toplam/çekirdek) | PDH `% Processor Utility` | `% Processor Time` |
| CPU efektif frekans | nominal MHz × PDH `% Processor Performance` | — |
| CPU paket sıcaklığı / çekirdek sıcaklıkları / paket gücü | HWiNFO köprüsü | NaN |
| GPU yük | NVML | PDH `GPU Engine` (en yoğun motor) / HWiNFO |
| GPU saat, sıcaklık, güç, güç limiti, fan % | NVML | HWiNFO |
| GPU hotspot / bellek bağlantı sıcaklığı / fan RPM | HWiNFO köprüsü | NaN |
| VRAM kullanımı | PDH `GPU Adapter Memory` (sistem geneli) | NVML |
| RAM, commit | `GlobalMemoryStatusEx`, `GetPerformanceInfo` | — |
| Sayfa hatası / sert hata | PDH `\Memory\Page Faults/sec`, `Pages/sec` | — |
| Disk okuma/yazma/aktif | PDH `PhysicalDisk(_Total)` | — |
| Ağ trafiği | PDH `Network Interface(*)` | — |
| Ping / jitter / kayıp | ICMP (`IcmpSendEcho`) | — |

PDH sayaçları **İngilizce yollarla** eklenir (`PdhAddEnglishCounterW`) → TR/DE Windows'ta da çalışır.

## 6. Ek yük bütçesi (ölçülen)

Ryzen 7 5700X3D, RTX 3080 Ti, Release x64, 15 s ölçüm (ETW kapalı, yönetici olmadan):
Host CPU = **%0,044 sistem** (tek çekirdeğin %0,71'i), çalışma kümesi 42 MB, özel bellek 31 MB.

## 7. Bilinen sınırlar (Faz 1)

- ETW kare izleme yönetici hakkı (veya *Performance Log Users*) ister; yoksa motor sensörlerle çalışmaya devam eder.
- CPU sıcaklık/güç ve GPU hotspot için kullanıcı modunda güvenli bir yol yoktur; HWiNFO "Shared Memory Support"
  açıkken köprü otomatik bağlanır (WinRing0 gibi imzasız/güvenlik açıklı sürücü kullanılmaz).
- AMD için yerel ADLX arka ucu ADLX SDK'sı gerektirir; o zamana kadar AMD GPU'larda PDH (yük/VRAM) + HWiNFO kullanılır.
- "Ekrana ulaşma gecikmesi" (MsUntilDisplayed) tam PresentMon durum makinesi gerektirir; Faz 1 Present API süresini verir.

## 8. Derleme ve test

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\Community\MSBuild\Current\Bin\amd64\MSBuild.exe" ZeloraPulse.sln -restore /m /p:Configuration=Release /p:Platform=x64
.\bin\x64\Release\ZeloraPulse.NativeTests.exe            # 278 kontrol, yönetici gerekmez
.\bin\x64\Release\ZeloraPulse.ManagedTests.exe           # 423 kontrol; motoru, overlay'i ve test oyununu kendisi başlatır
.\bin\x64\Release\ZeloraPulse.TelemetryHost.exe          # YÖNETİCİ terminalde (ETW için)
.\bin\x64\Release\ZeloraPulse.TelemetryConsole.exe       # ayrı, normal terminalde
.\bin\x64\Release\ZeloraPulse.DesktopHub.exe             # kontrol paneli, yönetici gerekmez
.\bin\x64\Release\ZeloraPulse.DesktopHub.exe --capture <klasör>   # her sayfayı PNG olarak kaydeder
.\bin\x64\Release\ZeloraPulse.Overlay.exe --demo --always            # overlay'i örnek veriyle masaüstünde gösterir
.\bin\x64\Release\ZeloraPulse.Overlay.exe --capture a.png --capture-dpi 120   # aktif düzeni PNG'ye çizer
```


---

# Faz 2 — Masaüstü Kontrol Paneli (DesktopHub)

## 9. Katmanlar

```
ZeloraPulse.Telemetry.Client   (IPC okuma, WPF'siz)          ← ZeloraPulse.Core (alan mantığı, WPF'siz)
        ▲                                                            ▲
        └──────────── ZeloraPulse.DesktopHub (WPF: görünüm, çizim, Win32 servisleri) ───┘
                                     ▲
                      ZeloraPulse.Localization (resx + Loc)
```

- **Client:** `TelemetryReader` başlıktaki ofsetleri kullanır, seqlock + halka protokollerini C++ ile birebir uygular.
  `TelemetryService` tek bir BelowNormal iş parçacığında (varsayılan 100 ms) okur; anlık görüntü
  `NativeMemory` içinde tutulur, kare grubu `ArrayPool` ile kiralanır → kararlı durumda yönetilen tahsis yok.
  Ayna yapıların boyut/ofsetleri açılışta `LayoutGuard` ile doğrulanır.
- **Core:** 42 metriklik katalog (`MetricId` → çekici + birim + biçim + yerelleştirme anahtarı), metrik geçmişi
  (2 dk × 42 metrik, önceden ayrılmış), darboğaz sezgisi, uyarı motoru, profil yöneticisi, kısayol modeli,
  `System.Text.Json` kaynak üreteçli kalıcılık (`%APPDATA%\ZeloraPulse`).
- **DesktopHub:** MVVM (harici paket yok). `LiveData` UI iş parçacığında 30 Hz kontrol eder, yalnızca yeni
  anlık görüntü geldiğinde uyarıları, darboğazı ve profil geçişini çalıştırır. Motor bağlı değilken
  canlandırılmış örnek veri gösterilir.

## 10. JSON düzen sözleşmesi (`layouts/<id>.json`, schemaVersion 1)

Faz 3 harici overlay ve Faz 4 render hook bu dosyayı doğrudan çizer. Koordinatlar tuvale göre DIP'tir.

```json
{
  "schemaVersion": 1, "id": "detailed", "name": "Detailed",
  "canvas": { "width": 360, "height": 336, "gridSize": 8, "anchor": "TopLeft",
              "offsetX": 16, "offsetY": 16, "opacity": 0.95, "scale": 1, "refreshHz": 0 },
  "theme":  { "background": "#B30F172A", "text": "#F8FAFC", "accent": "#F97316",
              "good": "#22C55E", "info": "#3B82F6", "warning": "#F97316", "critical": "#EF4444", ... },
  "widgets": [
    { "type": "text",           "metric": "FpsInstant", "x": 12, "y": 8, "width": 112, "height": 34, "fontSize": 24 },
    { "type": "progressBar",    "metric": "GpuLoad", "min": 0, "max": 100 },
    { "type": "sparkline",      "metric": "CpuMaxCoreLoad", "historySeconds": 30, "min": 0, "max": 100 },
    { "type": "frameTimeGraph", "historyFrames": 240, "maxMs": 40, "showStutters": true },
    { "type": "bottleneck",     "showDetails": true }
  ]
}
```

- `type` ayırıcıdır (sırası serbest), enum'lar ad olarak yazılır, yorum ve sondaki virgül kabul edilir.
- Yükleme sırasında `LayoutTools.Normalize` kimlikleri tekilleştirir, widget'ları tuvale sığdırır.
- Bir metrikte aktif uyarı varsa widget o metriği tema `warning` / `critical` rengiyle çizer.

## 11. Çalışma durumu sözleşmesi (`runtime.json`)

```json
{ "schemaVersion": 1, "activeProfileId": "competitive", "activeLayoutId": "minimal",
  "activeLayoutPath": "C:\\Users\\...\\ZeloraPulse\\layouts\\minimal.json",
  "overlayVisible": true, "overlayEnabledForProfile": true, "updatedUtc": "..." }
```

Profil değişince, overlay görünürlüğü değişince veya aktif düzen kaydedilince (600 ms gecikmeli) güncellenir.
Faz 3 overlay'i bu dosyayı izleyerek hangi düzeni çizeceğini ve görünür olup olmayacağını öğrenir.

## 12. Hub servisleri

| Servis | Görev |
|---|---|
| Profil yöneticisi | Kare analizi hedefinin exe adı → profil + düzen. Kısayolla elle geçiş, hedef değişince otomatik moda döner. |
| Uyarı motoru | Koşul + süre filtresi + histerezis; turuncu (uyarı) / kırmızı (kritik); `MessageBeep` sesi (1,5 sn sınırlı) + uygulama içi bildirim. |
| Global kısayollar | `RegisterHotKey` (MOD_NOREPEAT): klavye kancası veya enjeksiyon yok, oyun odaktayken çalışır. Değiştiricisiz harf tuşu reddedilir. |
| Motor başlatıcı | `ZeloraPulse.TelemetryHost.exe`'yi UAC ile (runas) başlatır; Hub'ın kendisi yönetici gerektirmez. |
| Tek örnek | `Local\ZeloraPulse_DesktopHub` mutex'i; ikinci açılış mevcut pencereyi öne getirir. |
| Overlay sunucusu (Faz 3) | `ZeloraPulse.Overlay.exe`'yi hub ile başlatır/durdurur, çökmede yeniden başlatır, `overlay-status.json`'ı yerelleştirilmiş durum olarak gösterir. |
| Görünüm | Windows 11 akrilik arka plan (DWM) + yarı saydam koyu katman; Windows 10'da opak gradyan. WPF Fluent (Dark) teması. |

## 13. Ölçülen ek yük (Faz 2)

Motor bağlıyken, Hub penceresi açık ve pano görünürken 15 sn: Hub CPU = **sistemin %0,39'u**.
Telemetri okuma iş parçacığı kararlı durumda bellek ayırmaz. Çizim tarafı (WPF `FormattedText`) bir
miktar kısa ömürlü nesne üretir; oyun içi çizim Faz 3'te yerel D2D'ye taşınır.

---

# Faz 3 — Harici Overlay (Mod A)

## 14. Süreç ve pencere

```
DesktopHub ──başlatır (--parent-pid, --data-dir)──▶ ZeloraPulse.Overlay.exe  (yönetici gerekmez)
   │  runtime.json  (düzen, görünürlük, odak modu, uyarılar, metinler, sayı biçimi)        ▲
   │  layouts/<id>.json                                                                      │ dizin değişiklik bildirimi
   └──◀── overlay-status.json  (durum, Hz, hedef, özel tam ekran)                            │ (40 ms birleştirme)
Local\ZeloraPulse_Telemetry_v1 ──seqlock + kare halkası──▶ TelemetryModel ──▶ WidgetRenderer (D2D)
```

- **Pencere:** `WS_POPUP` + `WS_EX_TOPMOST | TOOLWINDOW | NOACTIVATE | LAYERED | TRANSPARENT | NOREDIRECTIONBITMAP`.
  Katmanlı + saydam stil sayesinde isabet testi pencereyi atlar: tıklamalar ve klavye oyunda kalır, odak çalınmaz,
  Alt+Tab'da ve görev çubuğunda görünmez. Her gösterimde kendini denetler (`WindowFromPoint` merkezde alttaki
  pencereyi döndürmeli) ve sonucu `overlay.log`'a yazar.
- **Çizim yolu:** D3D11 (BGRA) → DXGI *composition* swap chain (premultiplied alfa, flip-sequential, 2 tampon)
  → DirectComposition görseli. GDI / `UpdateLayeredWindow` yok. `SetMaximumFrameLatency(1)`, GPU iş parçacığı önceliği −1.
  Aygıt kaybında (`DEVICE_REMOVED/RESET`, `D2DERR_RECREATE_TARGET`) tüm yığın yeniden kurulur (2 s geri çekilme);
  donanım aygıtı yoksa WARP.
- **Tek örnek:** `Local\ZeloraPulse_Overlay` mutex'i. Hub kapanırken `Local\ZeloraPulse_Overlay_Quit` olayını işaretler;
  overlay ayrıca hub sürecini bekler (`--parent-pid`), hub çökse bile kapanır. Hub, çöken overlay'i dakikada
  en fazla 3 kez yeniden başlatır.
- **DPI:** Per-Monitor V2; yüzey boyutu = `canvas × scale × monitör DPI / 96`.

## 15. Görünürlük ve konumlandırma

| Koşul | Durum (`overlay-status.json`) |
|---|---|
| `overlayVisible=false` (Ctrl+Shift+O), profilde overlay kapalı veya görünür widget yok | `Disabled` |
| Odak modu *GameOnly*, motor yok | `WaitingForEngine` |
| Motor var, kare üreten oyun yok | `WaitingForGame` |
| Ön plan penceresi hedef süreçte değil ya da simge durumunda | `GameNotFocused` → **gizlenir** |
| Aksi halde | `Visible` |

- Ön plan değişimi `SetWinEventHook(EVENT_SYSTEM_FOREGROUND, MINIMIZESTART/END)` ile **anında** algılanır (yoklama yok).
- *GameOnly*: tuval oyunun **istemci alanına** sabitlenir (pencere modunda oyunu izler); istemci alanı çok küçükse monitöre.
  *Always*: ön plan penceresinin monitöründeki çalışma alanına.
- Çapa: 9 konum. Ofsetler sabitlenen kenardan **içe** doğru ölçülür, ortalanan eksende kaydırma olarak uygulanır.
  Tuval monitör dışına taşmaz.
- Özel (exclusive) tam ekran `SHQueryUserNotificationState` ile tespit edilir ve hub'da uyarı olarak gösterilir.
- `overlayHideFromCapture=true` → `SetWindowDisplayAffinity(WDA_EXCLUDEFROMCAPTURE)`: ekran görüntüsü, kayıt ve yayında görünmez.

## 16. Yenileme hızı (60/120/144 adaptif)

- `canvas.refreshHz = 0` → monitör hızına göre kademe: ≥144 Hz → **144**, ≥120 → **120**, aksi halde **60**
  (165 Hz monitörde 144). Elle verilen değer 10…monitör Hz aralığına kırpılır. Monitör değişince yeniden hesaplanır.
- Zamanlama: yüksek çözünürlüklü bekleme zamanlayıcısı (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`), mutlak QPC hedefleri;
  geride kalınırsa kare atlanır, toplu yetişme yapılmaz. `Present(0, 0)`: DWM en son kareyi yırtılmadan birleştirir.
- **Yalnızca değişince çizilir:** anlık görüntü sürümü (motor yayın hızı, ~10 Hz), kare sürümü (yalnızca düzende kare
  süresi grafiği varsa), düzen/runtime sürümü, konum/DPI. Kare grafiği yoksa tick hızı 30 Hz ile sınırlı; gizliyken 4 Hz.

## 17. Çizim (WidgetRenderer)

- WPF `WidgetPainter` ile aynı görsel kurallar (oranlar, renk/alfa değerleri, uyarı renkleri). Arka plansız düzenlerde
  iki tarafta da 1 px gölge. Tuval opaklığı D2D katmanıyla uygulanır.
- DirectWrite metin düzenleri içerik + biçim anahtarıyla önbelleklenir (LRU 256); değer metinleri sabit boyutlu yığın
  tamponlarında (`FixedText`) üretilir → kararlı durumda metin için heap tahsisi yok. Seri yol geometrisi her çizimde kurulur.
- Sayı biçimi .NET biçimleriyle uyumludur (`0.0`, `#,##0`, `N1`, `F2`, `P`, `D3`, tırnaklı sabitler, sıfırdan uzağa
  yuvarlama); ondalık/grup ayırıcı hub kültüründen gelir (TR/DE'de `7,24`).
- Font listesi (`"Segoe UI Variable Display, Segoe UI"`) sistem koleksiyonunda sırayla aranır; metin yerel ayarı dile göre
  (`tr-tr`, `de-de`, `en-us`).

## 18. `runtime.json` (Faz 3 ekleri, geriye uyumlu)

```json
{ "schemaVersion": 1, "activeLayoutId": "detailed", "activeLayoutPath": "...\\layouts\\detailed.json",
  "overlayVisible": true, "overlayEnabledForProfile": true,
  "overlayFocusMode": "GameOnly", "overlayHideFromCapture": false, "hubProcessId": 1234,
  "language": "tr", "numberFormat": { "decimalSeparator": ",", "groupSeparator": "." },
  "alerts":  [ { "metric": "GpuHotspot", "severity": "Critical" } ],
  "strings": { "MetricShort_FpsAverage": "ORT", "Overlay_BottleneckCaption": "DARBOĞAZ", "Bottleneck_Gpu": "GPU sınırlı" } }
```

- **Tek metin kaynağı:** overlay metinleri hub'ın resx tablolarından etkin dilde çözülüp yazılır; yerel tarafta yalnızca
  İngilizce yedek vardır. C# testi, yerel katalogu (`--dump-catalog`) ad, birim, biçim ve İngilizce etiket bazında
  C# kataloğuyla karşılaştırır.
- Uyarı geçişlerinde ve motor bağlantısı koptuğunda dosya **beklemeden** yazılır (diğer değişikliklerde 600 ms birleştirme).
  Ölçülen uçtan uca gecikme (dosya yazımından overlay'in yeni duruma geçmesine): **~60 ms**.
- Okuma `FILE_SHARE_READ|WRITE|DELETE` ile yapılır; hub'ın atomik değiştirmesini (geçici dosya + taşıma) engellemez.

## 19. Ölçülen ek yük (Faz 3)

Döngü sayacı tabanlı ölçüm (`QueryProcessCycleTime`). Windows'un 15,6 ms tıkla örneklenen iş parçacığı süreleri,
144 Hz'de uyanan bir süreçte aynı testte %8 ile %28 arasında oynadığı için kullanılmadı. RTX 3080 Ti, 165 Hz monitör:

| Senaryo | Çizim/s | CPU (sistemin) | Ana iş parçacığı |
|---|---|---|---|
| Gerçek motor, "detailed" düzen (18 widget) | 9,3 | **%0,125** | — |
| Örnek veri, "detailed", kare grafiği 144 Hz | 127 | **%0,91** | 0,65 ms/kare |
| Örnek veri, yalnız kare grafiği | 127 | %0,56 | 0,33 ms/kare |
| Gizli (oyun arka planda) | 0 | ~%0 (4 Hz kontrol) | 0,03 ms/tick |

Çalışma kümesi ~50 MB (D3D/D2D sürücü yığını). Ekran dışı çizim + geri okuma: 0,56 ms/kare.

## 20. Bilinen sınırlar (Faz 3)

- Harici pencere **özel tam ekran** oyunların üstünde görünmeyebilir (tespit edilip hub'da bildirilir); kenarlıksız pencere
  ve pencere modu desteklenir. Oyun içi çizim Faz 4'ün konusudur.
- Widget'lar JSON sırasıyla çizilir; çakışan widget'larda üstteki, listede sonra gelendir.
- Gösterilen GPU metrikleri birincil GPU'ya aittir (hub kataloğuyla aynı kural).

---

# Faz 4 — Oyun İçi Overlay (Mod B), Anti-Cheat Koruması, Benchmark Kaydı

## 21. Bileşenler

```
DesktopHub ── InGameOverlayService ──(ilke: mod + profil + engel listeleri)──▶ ZeloraPulse.Injector.exe --pid --dll
     │                                                                              │ anti-cheat / 32-bit / AppContainer /
     │                                                                              │ erişim denetimi → ret (kod 20–23)
     │                                                                              ▼
     │                                                     oyun süreci: ZeloraPulse.RenderHook.dll (DX11 / DX12)
     │  HKCU\Software\Khronos\Vulkan\ImplicitLayers ──▶ Vulkan oyunları: aynı DLL, VK_LAYER_ZELORA_overlay
     │
     ├─ runtime.json  (inGame.allowedProcesses, benchmark rozeti, oyun içi bildirim) ──▶ kanca + harici overlay
     └─◀ Local\ZeloraPulse_Hook_<pid>  (HookStatus, 272 B: API, durum, kare sayıları, CPU maliyeti, mesaj)
```

| Proje | Görev |
|---|---|
| `ZeloraPulse.RenderHook` (DLL) | ImGui çizici (`ImGuiOverlay`), DXGI vtable kancası (`DxgiHook`), DX11/DX12 arka uçları, Vulkan katmanı, yapılandırma iş parçacığı, durum eşlemesi. Statik bağımlılık yalnızca `USER32`/`KERNEL32`; DirectX DLL'leri gecikmeli yüklenir. |
| `ZeloraPulse.Injector` | Tek bir oyuna yükleme / kaldırma; her adım öncesi güvenlik denetimi; tek satır JSON sonuç. |
| `ZeloraPulse.HookTestApp` (test) | 640×360 DX11 / DX12 / Vulkan "oyun"; uçtan uca testlerde kullanılır. |
| `third_party/imgui` 1.91.9 (MIT), `third_party/vulkan` 1.4.309 (Apache-2.0) | Kaynak olarak derlenir; yalnızca gereken dosyalar. |

## 22. Kanca mekanizması

- **DX11 / DX12:** Hiçbir kod baytı değiştirilmez. Geçici swap chain'lerden alınan paylaşılan `IDXGISwapChain` vtable'ında
  `Present`, `Present1`, `ResizeBuffers` ve `ResizeBuffers1` girişleri değiştirilir. D3D12 swap chain'i sunduğu kuyruğu vermediği için
  `ID3D12CommandQueue::ExecuteCommandLists` de kancalanır ve oyunun son kullandığı **direct** kuyruk kullanılır.
- **Vulkan:** Resmi yükleyici katmanı (`vkNegotiateLoaderLayerInterfaceVersion`, arayüz v2). `vkQueuePresentKHR` içinde tek bir
  render pass (LOAD/STORE, `PRESENT_SRC → PRESENT_SRC`) kaydedilir. Oyunun semaforları beklenir; sunum yalnızca katmanın semaforunu bekler.
  Katmanda oluşturulan komut tamponlarına yükleyici dağıtım verisi atanır (`vkSetDeviceLoaderData`).
- **Arka tampona kalıcı referans yok:** RTV/descriptor her karede yeniden yazılır. Bu sayede oyunun `ResizeBuffers` çağrısı ve
  swap chain kapatması hep başarılı olur. DX12'de yeniden boyutlandırmadan önce GPU'nun overlay komutlarını bitirmesi beklenir.
- **Durum koruma:** ImGui DX11 arka ucu boru hattı durumunu kendisi yedekler; render hedefleri ayrıca yedeklenip geri yüklenir.
  DX12/Vulkan'da overlay kendi komut listesiyle çalışır.
- **Birincil swap chain:** Birden çok swap chain sunan oyunlarda (başlatıcı, video) çizim, bir saniyedir boşta olmayan tek swap chain'e yapılır.
- **Kaldırma:** Hub `Local\ZeloraPulse_HookUnload_<pid>` olayını işaretler. Kanca vtable'ı geri yükler, devam eden çağrıların bitmesini
  bekler, kaynakları bırakır ve `FreeLibraryAndExitThread` ile süreçten tamamen çıkar. Başka bir araç bizden sonra kancalamışsa
  geri yükleme o aracın zincirini kıracağı için DLL yüklü ama devre dışı kalır.

## 23. Anti-cheat ilkesi (kara / beyaz liste → mod A'ya düşme)

Zelora anti-cheat yazılımını atlatmaya, ondan gizlenmeye ya da onunla gizlice birlikte çalışmaya **çalışmaz**. Kural basittir:
anti-cheat izi varsa oyuna hiçbir şey yüklenmez ve harici overlay (mod A, oyun sürecine dokunmaz) kullanılır.

| Katman | Denetim |
|---|---|
| Hub (`HookPolicy`) | Mod: *Kapalı* / *Yalnızca izinli profiller* (varsayılan) / *Tüm oyunlar*. Yerleşik engel listesi (34 anti-cheat'li oyun), kullanıcı engel listesi. |
| Enjektör (yazmadan önce) | Aynı exe listesi; anti-cheat klasörleri (`EasyAntiCheat`, `BattlEye`, `EAAntiCheat`…) exe yanında / bir üstte; yüklü modüller (`EasyAntiCheat*.dll`, `BEClient*.dll`…); modül listesi okunamıyorsa (korumalı süreç) ret. Ayrıca 32-bit, AppContainer (Store/Game Pass), yönetici olarak çalışan oyun → ret. |
| DLL / Vulkan katmanı | Başlarken aynı süreç içi denetim; iz bulursa durum `Failed` yazar ve kendini kaldırır. Vulkan katmanı yalnızca hub'ın izin listesindeki exe'lerde etkinleşir; diğer tüm uygulamalarda sonraki katmanın fonksiyon işaretçilerini döndürür (çağrı başına ek yük yok). |

- Liste eşliği testle korunur: `ZeloraPulse.Injector.exe --list-blocked` çıktısı C# listesiyle birebir karşılaştırılır.
- Motor yönetici değilken (ETW yok) hub yalnızca **ön plandaki ve bir profilde açıkça izin verilmiş** exe'ye yükleme yapar; *Tüm oyunlar*
  modu ETW ile algılanan hedef gerektirir.
- Vulkan katmanı kaydı kullanıcı başınadır (HKCU), varsayılan kapalıdır ve kapatılınca silinir; açıkken yükleyici DLL'i tüm Vulkan
  uygulamalarına yükler (ayarlar ekranında açıkça yazar).

## 24. Oyun içi çizim

- `ImGuiOverlay`, D2D ve WPF çizicileriyle aynı kurallarla çizer; yalnızca ön plan çizim listesini kullanır (ImGui penceresi ve girdi yok,
  `ImGuiConfigFlags_NoMouse | NoKeyboard`). Segoe UI normal / yarı kalın / kalın, 18 ve 40 px temel boyutlar; Latin, Latin Genişletilmiş-A
  (Türkçe/Almanca), tire/madde, ok glifleri.
- Konum: tuval arka tampona çapalanır. Ölçek `pencere DPI / 96 × (arka tampon genişliği / istemci genişliği)` olur; böylece DPI farkında
  olmayan ve iç çözünürlüğü farklı oyunlarda da fiziksel boyut mod A ile aynıdır.
- **Kare ölçümü oyunun içinden:** FPS, %1/%0.1 Low, P99, takılma ve kare süresi grafiği kancanın kendi `Present` aralıklarından hesaplanır.
  Motor veya yönetici izni gerekmez; tanımlar motorla aynıdır. Sensörler motordan okunur, motor yoksa "—".
- Çizim verisi yalnızca değişince yeniden kurulur (anlık görüntü ~10 Hz; kare grafiği en çok 144 Hz). Ara karelerde aynı `ImDrawData`
  yeniden gönderilir.
- Harici overlay, ön plandaki süreçte kanca `Drawing` durumundaysa kendini gizler (`InGameActive`); aynı düzen iki kez çizilmez.
- HDR sınırı: scRGB (FP16) doğru görünür; HDR10 (PQ, R10G10B10A2) arka tamponlarda renkler SDR değerleriyle yazıldığından soluk/parlak görünebilir.

## 25. Oyun içi kısayollar ve bildirimler

Global kısayollar (`RegisterHotKey`) oyun odaktayken de çalışır; Faz 4 ile **Ctrl+Shift+B = benchmark başlat/durdur** eklendi.
Oyun içindeyken hub penceresi görünmediği için overlay değişikliği, profil değişimi, ses kapatma ve benchmark başlama/bitme
olayları `runtime.json` → `notice` ile her iki overlay'de 2,5 sn'lik bildirim olarak gösterilir. Kayıt sürerken tuvalin sağ üstünde
yanıp sönen **KAYIT m:ss** rozeti görünür.

## 26. Benchmark kaydı

- Başlat/durdur: kısayol veya Ayarlar → Benchmark. İsteğe bağlı otomatik durdurma (varsayılan 60 sn; 0 = kısayolla).
- Kaynak: motorun kare halkası (hedef PID) + anlık görüntüler. Kare kaydı için motor yönetici olarak çalışmalıdır; aksi halde özet
  bir uyarıyla yazılır.
- Çıktı (`%APPDATA%\ZeloraPulse\benchmarks\`), Faz 5 analizörünün girdisi:
  - `<yyyyMMdd-HHmmss>_<oyun>_frames.csv`: `Frame,TimeMs,MsBetweenPresents,MsInPresentAPI,Stutter`
  - `<…>_sensors.csv`: `TimeMs,CpuLoadPct,CpuMaxCoreLoadPct,GpuLoadPct,GpuTempC,GpuHotspotC,CpuPackageTempC,GpuPowerW,VramUsedGB`
  - `<…>.json`: oyun, profil, CPU/GPU adı, süre, kare sayısı, Ort/%1/%0.1 FPS, ortalama/P99/P99.9/min/maks kare süresi, takılma,
    sensör ortalama/maksimumları (sensör yoksa −1).

## 27. Ölçülen ek yük ve doğrulama (Faz 4)

Uçtan uca testler (640×360 test oyunu, RTX 3080 Ti):

| API | Yol | Overlay CPU (kare başına) | Doğrulama |
|---|---|---|---|
| DX11 | Enjektör → çiz → kaldır | ~0,07 ms | durum `Drawing`, yakalanan karede overlay pikselleri, tuval dışı pikseller değişmemiş, DLL süreçten çıktı |
| DX12 | Enjektör → çiz → kaldır | ~0,21 ms | aynı |
| Vulkan | Katman (VK_ADD_LAYER_PATH) | ~0,39 ms | aynı (yakalama `TRANSFER_SRC` swap chain ile) |

Hata ayıklama yakalaması: `ZELORA_HOOK_CAPTURE=<png>` ortam değişkeni ile kanca 90. çizilen kareyi PNG'ye yazar. Test veri klasörü
`ZELORA_DATA_DIR` ile değiştirilebilir.

## 28. Bilinen sınırlar (Faz 4)

- Gerçek bir ticari oyunda denenmedi (test oyunu ve kendi süreçlerimizle doğrulandı).
- Desteklenmeyen: D3D9, D3D10, OpenGL, 32-bit oyunlar, AppContainer (Store / Game Pass) ve yönetici olarak çalışan oyunlar → mod A.
- HDR10 arka tamponlarda renkler (bkz. §24).
- Vulkan katmanı yalnızca katman açıldıktan sonra başlatılan oyunlarda devreye girer.

---

# Faz 5 — Benchmark Analizörü ve Yerel Ağ Web Eşlikçisi

## 29. Benchmark analizörü

| Parça | Görev |
|---|---|
| `Core/Benchmarks/BenchmarkLibrary` | `benchmarks\` klasörünü listeler (yalnızca JSON özetleri, hızlı), bir kaydı tam yükler (kare + sensör CSV), siler, tüm kayıtları tek tablo CSV olarak dışa aktarır. **PresentMon içe aktarma:** 1.x (`MsBetweenPresents`, `TimeInSeconds`) ve 2.x (`FrameTime`, `CPUStartTime`) sütunları; tırnaklı hücreler; birden çok uygulama varsa en çok kareli olan seçilir; takılma motorla aynı kuralla işaretlenir. |
| `Core/Benchmarks/BenchmarkAnalyzer` | Yüzdelik eğrisi, kare süresi dağılımı (taşma kutulu), min/ort/maks zarfına indirgeme (milyonlarca kare → ekran genişliği), 1 sn FPS zaman çizelgesi, takılma indeksleri, iki kayıt karşılaştırması. |
| Hub → **Benchmark Analizi** sayfası | Kayıt listesi; özet kartları; taban kayda göre karşılaştırma tablosu (iyileşme yeşil, kötüleşme kırmızı, ±%1 nötr); kare süresi zarfı + takılma işaretleri, yüzdelik eğrisi, dağılım ve sensör grafikleri (`SeriesChart`, DrawingContext). İçe aktarma, dışa aktarma, klasörü açma, silme (onaylı). Büyük CSV'ler arka planda yüklenir. |

Karşılaştırma metrikleri: Ort. FPS, %1 / %0.1 Low, ortalama / P99 / P99.9 kare süresi, takılma/dk; sensörler (GPU/CPU yükü, GPU sıcaklığı / hotspot, GPU gücü) yalnızca iki kayıtta da varsa gösterilir.

## 30. Web eşlikçisi (`ZeloraPulse.Companion`)

Harici paket kullanmayan HTTP/1.1 + WebSocket (RFC 6455) sunucusu. Arayüz derlemeye gömülüdür; sunucu diskten dosya okumaz.

| Uç | Belirteç | İçerik |
|---|---|---|
| `GET /`, `/app.js`, `/app.css`, `/icon.svg` | — | Tek sayfalık arayüz (veri içermez) |
| `GET /api/meta` | ✓ | dil, TR/EN/DE metinleri, metrik kataloğu, kontrol izni |
| `GET /api/benchmarks`, `/api/benchmarks/{id}` | ✓ | özetler / grafik serileri (500 noktalık zarf, yüzdelik, FPS) |
| `POST /api/action` | ✓ + kontrol izni | `ToggleOverlay`, `ToggleBenchmark`, `NextProfile`, `PreviousProfile`, `MuteAlerts` |
| `GET /ws?t=…` | ✓ | canlı yayın, yalnızca istemci bağlıyken ~10 Hz: 42 metrik, uyarı seviyeleri, son 240 kare, oyun/API/profil, benchmark durumu, darboğaz |

**Güvenlik**
- Varsayılan **kapalı**. Açıkken varsayılan yalnızca bu bilgisayar (127.0.0.1); "yerel ağ" seçilirse tüm IPv4 arayüzleri.
- 192 bit rastgele belirteç; sabit zamanlı karşılaştırma. Bağlantıda belirteç URL **parçasında** (`#t=`) taşınır, yani sunucu günlüklerine ve Referer'a gitmez. Sayfa belirteci saklayıp adres çubuğundan siler. "Yeni belirteç" tüm cihazların erişimini kaldırır.
- Adres başına dakikada 10 hatalı denemede 5 dk engel (doğru belirteçle bile 429).
- Tarayıcıdan gelen başka kaynaklı (Origin) istekler ve WebSocket'ler reddedilir; CORS yoktur.
- Başlık ≤ 16 KB, gövde ≤ 4 KB, 10 sn okuma süresi; chunked gövde yok; en çok 16 WebSocket istemcisi; istemci çerçevesi ≤ 4 KB ve maskeli olmalı.
- CSP `default-src 'self'`, `X-Frame-Options: DENY`, `no-store`, `nosniff`, `no-referrer`.
- Uzaktan kontrol varsayılan kapalı (403).
- Bağlantı şifrelenmez (HTTP); ayarlar ekranı yalnızca güvenilir ağlarda kullanılmasını söyler.
- Yavaş istemci hub'ı bekletmez: istemci başına yalnızca en son mesaj kuyrukta tutulur.

**Arayüz:** koyu cam tema, telefon uyumlu. Sekmeler:
- *Canlı:* ana kutucuklar, kare süresi grafiği, darboğaz, oyun içi durum, kategori bazlı tüm metrikler, izin varsa kontrol düğmeleri.
- *Kayıtlar:* liste, özet, kare süresi zarfı, yüzdelik eğrisi, FPS grafiği.

Dil ve sayı biçimi hub'dan gelir; belirteç ekranı tarayıcı diline göre TR/EN/DE gösterilir. Bağlantı koparsa üstel geri çekilmeyle yeniden bağlanır.

Hub: Ayarlar → *Web eşlikçisi* kartı (aç/kapat, yerel ağ, kontrol izni, port, durum ve bağlı cihaz sayısı, belirteçli bağlantılar + kopyala, yeni belirteç). `--data-dir <klasör>` seçeneği hub'ı ayrı bir yapılandırma klasörüyle başlatır (test / taşınabilir kullanım).

## 31. Doğrulama (Faz 5)

- C# testleri (423 kontrol):
  - analiz fonksiyonları;
  - kayıt yükleme / silme;
  - PresentMon 1.x ve 2.x içe aktarma, hatalı CSV'nin reddi;
  - sunucu: belirteçsiz 401, yanlış belirteç, başka kaynak 403, yol aşımı, güvensiz kayıt kimliği, kontrol kapalıyken 403, bilinmeyen eylem 400, büyük gövde reddi, 10 hatada 429;
  - WebSocket: belirteçsiz ret, el sıkışma, 70 KB'lık 64-bit uzunluklu çerçeve, kapatma el sıkışması;
  - benchmark API serileri.
- Uygulama içi tarayıcıda canlı deneme (yönetici olmayan motor + `--data-dir` ile hub): canlı değerler akıyor, kayıt grafikleri çiziliyor, uzaktan "overlay gizle" hub'da uygulanıp WebSocket ile geri yansıyor, konsol hatası yok.

## 32. Hakkında ekranı, lisanslar ve release paketi

- **Lisans:** proje Apache License 2.0 ile lisanslanır (`LICENSE`, `NOTICE`). Üçüncü parti bileşenler
  `THIRD_PARTY_NOTICES.md` dosyasında tablo ve tam metin olarak, ayrıca `licenses/` klasöründe tek tek bulunur:
  Dear ImGui (MIT), stb (MIT / Public Domain, ImGui içindeki kopyalar), Vulkan-Headers (Apache-2.0 / MIT, yalnızca
  derleme zamanı), .NET (MIT, ayrıca kurulur).
- **Hakkında sayfası** (`AboutViewModel`, `AboutView`, `HubPage.About`): sürüm, derleme (git commit kısaltması,
  `AssemblyInformationalVersion` içinden), .NET çalışma zamanı, işletim sistemi, IPC sürümü, kurulum ve veri klasörleri;
  "Bilgileri kopyala" ve proje sayfası bağlantısı; Apache 2.0 özeti ve tam metin; bileşen listesinden seçilen
  bileşenin lisans metni. Lisans metinleri DesktopHub derlemesine gömülüdür (`Licenses.*` kaynakları), böylece
  dosyalar silinse bile sayfa çalışır; aynı dosyalar çıktı klasörüne de kopyalanır. Metinler TR/EN/DE (`About_*`).
- **Release:** `tools/make_release.ps1` yalnızca dağıtılan projeleri Release | x64 derler ve `release/` klasörüne
  (kaynak ağacının dışında, `.gitignore` içinde) çalışmaya hazır klasör, zip, sembol zip'i ve `SHA256SUMS.txt` yazar.
  Test uygulamaları, `.lib` / `.exp` ve PDB dosyaları ana pakete girmez.

![Hakkında](screenshots/about/about.png)

## 33. Marka kimliği ve tek dosya exe

- **Simge ve logo** (`assets/brand/`, 0.7.0): antrasit köşeli kare üzerinde ince bir ölçüm ızgarası ve neon mavi →
  turuncu degrade bir nabız (kalp atışı) çizgisi; çizginin ucunda turuncu "canlı" nokta. 32 px ve altı için ızgara ve
  parlama kalkar, çizgi kalınlaşır (`zelora-pulse-icon-small.svg`). `tools/brand/render_brand.ps1` geometriyi ve
  renkleri tek yerde tutar; WPF ile PNG'leri (16–1024 px), PNG girdili `zelora-pulse.ico` dosyasını, koyu/açık logo
  kilitlerini ("ZELORA PULSE · FPS · FRAME TIME · OVERLAY") ve SVG ana dosyalarını üretir. Harici araç gerekmez.
- **Kullanım:** DesktopHub `ApplicationIcon` ve pencere simgesi; başlık çubuğu ve Hakkında sayfasındaki vektör işaret
  (`Theme.xaml` içindeki `LogoMark` / `LogoMarkSmall` DrawingImage); yerel exe'ler `src/Native/Shared/ZeloraIcon.rc` ile; web eşlikçisi
  `wwwroot/icon.svg`.
- **Tek dosya exe** (`-p:ZeloraSingleFile=true`, `make_release.ps1` tarafından): self-contained, sıkıştırılmış .NET
  tek dosya yayını. Release yerel dosyaları (`TelemetryHost`, `TelemetryConsole`, `Overlay`, `Injector`,
  `RenderHook.dll`, Vulkan manifest, lisanslar) `Payload/…` kaynakları olarak gömülür. `NativePayload`, yerel dosyalar
  exe'nin yanında yoksa bunları `%LOCALAPPDATA%\ZeloraPulse\bin\<içerik özeti>` klasörüne çıkarır, her açılışta SHA-256
  ile doğrular (değişmiş dosya yeniden yazılır) ve eski özet klasörlerini siler. Motor, overlay, injector ve Vulkan
  katmanı yolları bu klasörden çözülür; klasör paketi (zip) yan yana dosyalarla aynen çalışmaya devam eder.
  Yayın, çalışma zamanı paketlerini varsayılan olarak yalnızca yerel NuGet önbelleğinden geri yükler (`-OnlineRestore`
  ile nuget.org'a izin verilir).

## 34. GitHub üzerinden güncelleme

- **Kaynak:** `https://api.github.com/repos/ozgunsero/ZeloraPulse/releases/latest` (kimlik doğrulamasız, genel
  depo). Taslak ve ön sürümler sunulmaz. `User-Agent: ZeloraPulse-Updater/<sürüm>` dışında hiçbir kullanıcı
  bilgisi gönderilmez. Testler için `ZELORA_UPDATE_API` ortam değişkeni API kökünü değiştirir.
- **Core** (`ZeloraPulse.Core/Updates`):
  - `UpdateFeed`: sürüm ayrıştırma (`v1.2.3`, `+hash` yok sayılır, `-beta` reddedilir), sürüm JSON'u →
    `ReleaseInfo`. Etiketle aynı sürümdeki `ZeloraPulse-<sürüm>-win-x64.exe` varlığı ve `SHA256SUMS.txt` seçilir.
  - `UpdateInstaller.DownloadAsync`: `%LOCALAPPDATA%\ZeloraPulse\updates` altına `.part` olarak indirir; boyut
    ve SHA-256 tutmazsa ya da sağlama listesi yoksa kurmaz. Yalnızca HTTPS kabul edilir (test için loopback HTTP).
  - `UpdateInstaller.Install`: çalışan exe yeniden adlandırılabilir ama üzerine yazılamaz. Bu yüzden mevcut dosya
    `<ad>.exe.old` yapılır ve yeni dosya özgün yola kopyalanır; hata olursa eski dosya geri konur.
- **Hub** (`UpdateService`):
  - `AutoCheckUpdates` açıksa ilk denetim 5 sn sonra, sonra 6 saatte bir yapılır.
  - Yeni sürüm bulunursa ana pencerede bildirim şeridi çıkar (Güncelle / Sürüm notları / Daha sonra); Ayarlar'da
    bir "Güncellemeler" kartı vardır. Kurulum her zaman kullanıcı onayıyla başlar.
  - Onaydan sonra indirme, doğrulama ve değiştirme yapılır. Yeni exe aynı argümanlarla ve
    `--after-update <eski pid>` ile başlatılır. Yeni süreç, eski süreç kapanana kadar (en çok 20 sn) bekler, sonra
    tek örnek kilidini alır, `.old` yedeğini ve indirmeleri siler ve "güncellendi" bildirimini gösterir.
  - Klasör paketi (zip) dosya dosya değiştirilemez; orada Güncelle sürüm sayfasını açar. Exe yazılamayan bir
    klasördeyse (ör. Program Files) kullanıcıya exe'yi taşıması söylenir.
- **Doğrulama:** ManagedTests yerel bir sahte sürüm sunucusuyla 19 kontrol çalıştırır:
  - ayrıştırma ve indirme;
  - kurcalanmış dosyanın, eksik sağlama listesinin ve düz HTTP'nin reddi;
  - çalışan (paylaşımlı açık) dosyanın değiştirilmesi ve temizlik.

  Uçtan uca deneme de yapıldı: masaüstündeki exe, bildirim şeridinden UI Automation ile güncellendi, aynı yolda
  yeni sürümle değişti ve kendiliğinden yeniden açıldı.

## 35. Zelora Pulse (0.7.0): yeni ad, temalar, düzen dizme

- **Yeniden adlandırma:** projeler, ad alanları, exe/DLL adları, paylaşımlı bellek / olay adları, veri klasörleri ve
  GitHub deposu `ZeloraTuner` → `ZeloraPulse`. `LegacyMigration` (Core) ilk açılışta `%APPDATA%\ZeloraTuner` içeriğini
  yeni klasöre bir kez kopyalar (önce `.migrating` klasörüne, sonra taşıma; yeni klasör varsa dokunmaz) ve
  `%LOCALAPPDATA%\ZeloraTuner`'ı siler. Eski Vulkan katmanı kaydı (`ZeloraTuner.VulkanLayer.json`) temizlenir.
  `make_release.ps1`, eski güncelleyiciler için tek dosya exe'yi `ZeloraTuner-<sürüm>-win-x64.exe` adıyla da yayınlar.
- **Kendi pencerelerimiz hedef değil:** `src/Native/Shared/ZeloraProcess.h`, bir sürecin Zelora'ya ait olup olmadığını
  dosya adı önekine (`ZeloraPulse*`, `ZeloraTuner*`) ya da sürüm kaynağındaki `ProductName` alanına ("Zelora Pulse" /
  "Zelora Tuner") bakarak anlar. Motor (`FrameAnalyzer::SetExclusionPredicate`) bu süreçleri kare analizi hedefi
  seçmez; harici overlay öndeki pencere hub'a aitse `GameNotFocused` durumunda gizli kalır (mod "her zaman" olsa bile);
  oyun içi kanca hub sürecine hiç bağlanmaz.
- **Tasarım sistemi** (ui-ux-pro-max: "Real-Time Monitoring" stili, yoğun pano): anlamsal fırça anahtarları
  (`TextBrush`, `MutedBrush`, `AccentBrush`, `OnAccentBrush`, `InfoBrush`, `SuccessBrush`, `WarningBrush`,
  `CriticalBrush`, `FocusBrush`, yüzey fırçaları, `AccentGradientBrush`, `ScrimBrush`), görünür odak halkası
  (`FocusRing`), 150 ms / 100 ms üzerine gelme geçişleri, en küçük metin 12 px, canlı sayılarda tabular rakamlar,
  birincil düğmelerde ≥ 4.5:1 kontrastlı `OnAccent` metni.
- **Temalar** (`ThemeService`): Pulse, Nebula, Glacier, Aurora, Crimson; her biri `Night` ve `Day` renk setiyle.
  `AppSettings.Theme` + `AppSettings.Appearance` (`System` / `Day` / `Night`, varsayılan `Night` = antrasit). Stiller
  kullandıkları fırçaları dondurduğu için tema değişiminde aynı anahtarlara yeni (dondurulmuş) fırçalar
  `Application.Resources`'a yazılır; görünümler bu anahtarları `DynamicResource` ile kullanır. Dönüştürücü parametreleri
  anahtar adıdır (`ConverterParameter=TextBrush`) ve sayfa tema değişiminde yeniden kurulur. Fluent denetimleri
  `ThemeMode` (açık/koyu) ve `SystemColors.AccentColor*` anahtarlarıyla temayı izler; başlık çubuğu
  `DWMWA_USE_IMMERSIVE_DARK_MODE` ile. `--theme <id>` / `--appearance <mod>` kaydetmeden önizleme sağlar;
  `tools/capture_themes.ps1` Ayarlar'daki tema kartları için 10 ekran görüntüsünü (`Assets/Themes/<tema>-<night|day>.png`)
  üretir.
- **Hakkında:** üç sekme (Hakkında, Apache 2.0 Lisansı, Üçüncü parti bileşenler). Üçüncü parti lisanslar tablo
  satırlarıdır; satıra tıklamak `DialogService` üzerinden tüm pencereyi karartan bir modal açar (Esc, Kapat veya arka
  plana tıklama kapatır; odak modal içinde döner).
- **Düzen dizme:** `LayoutTools.Arrange(layout, Vertical | Horizontal)` widget'ları okuma sırasıyla tek sütuna ya da
  1840 DIP'yi aşınca alt satıra geçen satırlara dizer ve tuvali sığdırır (tek geri alma adımı). Yeni hazır düzen
  "Bar" (yatay şerit, üst orta). `AppSettings.SeededLayouts` sonradan eklenen hazır düzenlerin bir kez eklenmesini,
  silinenlerin geri gelmemesini sağlar.
- **Arka plan yoğunluğu:** `LayoutTheme.BackgroundOpacity` (0–1, JSON `backgroundOpacity`) arka plan ve çerçeve
  alfasını çarpar; tasarımcıda %0–100 kaydırıcı (%0 = `showBackground: false`). WPF önizlemesi, D2D harici overlay ve
  ImGui oyun içi overlay aynı kuralı uygular; yoğunluk %35'in altındaysa yazılara 1 px gölge eklenir.

![Pano, gece](screenshots/v0.7/night/0_Dashboard.png)
