<picture>
  <source media="(prefers-color-scheme: dark)" srcset="assets/brand/zelora-logo-dark.png">
  <img alt="Zelora Tuner" src="assets/brand/zelora-logo-light.png" width="480">
</picture>

# Zelora Tuner

PC oyunları için performans overlay'i ve telemetri paketi. FPS, kare süresi, %1 / %0.1 low, takılma,
CPU / GPU / bellek / disk / ağ sensörlerini düşük ek yükle (< %1,5 CPU) toplar; harici veya oyun içi
overlay olarak gösterir, benchmark kaydeder ve analiz eder.

*Performance overlay and telemetry suite for PC games (Windows, x64). UI available in Turkish, English and German.*

## Özellikler

- **Telemetri motoru (C++20):** ETW tabanlı kare analizi (DXGI / D3D9 / DxgKrnl), PDH sensörleri, NVIDIA NVML,
  isteğe bağlı HWiNFO köprüsü; veriler paylaşımlı bellek (seqlock + kare halkası) üzerinden yayınlanır.
- **Kontrol paneli (WPF, .NET 10):** canlı pano, sürükle-bırak düzen tasarımcısı, oyun profilleri, uyarı kuralları,
  kısayollar, ayarlar ve Hakkında ekranı; Türkçe / İngilizce / Almanca.
- **Harici overlay (mod A):** tıklama geçirgen Direct2D / DirectComposition penceresi; oyuna hiçbir şey yüklemez.
- **Oyun içi overlay (mod B):** DX11 / DX12 kancası ve Vulkan implicit katmanı (Dear ImGui). Anti-cheat korumalı
  oyunlar engellenir ve otomatik olarak mod A'ya geçilir; anti-cheat atlatma yapılmaz.
- **Benchmark:** Ctrl+Shift+B ile kayıt, CSV/JSON dışa aktarma, PresentMon içe aktarma, yüzdelik eğrisi,
  histogram ve iki koşu karşılaştırması.
- **Web eşlikçisi:** telefondan veya ikinci ekrandan canlı izleme için token korumalı yerel HTTP / WebSocket sunucusu.

## Kurulum

[Releases](https://github.com/ozgunsero/ZeloraTuner/releases) sayfasında iki seçenek vardır:

- **Tek dosya (önerilen):** `ZeloraTuner-<sürüm>-win-x64.exe`. Kurulum ve .NET gerektirmez. Motor, overlay ve
  oyun içi bileşenler exe'nin içindedir; ilk açılışta `%LOCALAPPDATA%\ZeloraTuner\bin` altına çıkarılır ve her
  açılışta SHA-256 ile doğrulanır.
- **Klasör paketi:** `ZeloraTuner-<sürüm>-win-x64.zip`. Bir klasöre açıp `ZeloraTuner.DesktopHub.exe` dosyasını
  çalıştırın; [.NET 10 Desktop Runtime (x64)](https://dotnet.microsoft.com/download/dotnet/10.0) gerekir.

Kare analizi (ETW) için motor yönetici izniyle başlatılır.

### Güncellemeler

Uygulama açılışta ve 6 saatte bir GitHub'daki son sürümü denetler (Ayarlar → Güncellemeler'den kapatılabilir).
Yeni sürüm varsa üstte bir bildirim çıkar; **Güncelle**'ye basınca tek dosya exe indirilir, `SHA256SUMS.txt` ile
doğrulanır, bulunduğu yerde (ör. masaüstünde) aynı adla değiştirilir ve uygulama yeniden açılır. Klasör paketinde
**Güncelle** indirme sayfasını açar.

Gereksinimler: Windows 10 22H2 veya Windows 11, x64.

## Kaynaktan derleme

Gereksinimler: Visual Studio 2026 (C++ masaüstü iş yükü, v145 araç takımı), Windows SDK 10.0.26100, .NET 10 SDK, Python 3.

```powershell
# Çözümü Visual Studio ile açın veya release paketini doğrudan üretin:
powershell -ExecutionPolicy Bypass -File tools\make_release.ps1
```

Paket ve tek dosya exe `release\` klasörüne yazılır (kaynak ağacının dışında, git tarafından yok sayılır).
Yardımcı betikler: `tools\brand\render_brand.ps1` (simge ve logo), `tools\gen_sln.py` (çözüm dosyası), `tools\gen_strings.py` (TR/EN/DE kaynak dosyaları).

Testler: `bin\x64\Release\ZeloraTuner.ManagedTests.exe` (C# katmanı, IPC, overlay, kanca, analizör, web sunucu)
ve `ZeloraTuner.NativeTests.exe` (C++ motoru).

Mimari ayrıntılar: [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md).

## Lisans

Zelora Tuner [Apache License 2.0](LICENSE) ile lisanslanmıştır. Üçüncü parti bileşenler ve lisans metinleri
[THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) ve [`licenses/`](licenses) klasöründedir:
Dear ImGui (MIT), stb (MIT / Public Domain), Vulkan-Headers (Apache-2.0 / MIT), .NET (MIT).
