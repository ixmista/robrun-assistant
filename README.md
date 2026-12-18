# ROBRUN ASSISTANT

Native Windows in-game overlay companion for **ROB RUN** (Steam AppID `4262460`), built in C++20 with DirectX 11, Dear ImGui, SQLite, Windows WinRT OCR, and `miniaudio`.

Free, open-source, portable, and localized in **English** and **Türkçe** with live in-app switching.

---

## Features (v2.0.0)

| Module | Capabilities |
| :--- | :--- |
| **In-Game `INSERT` Floating Overlay** | Single borderless transparent topmost DirectX 11 overlay that automatically snaps to ROB RUN's client bounds (or the primary monitor work area before the game launches). Press **`INSERT`** anytime to open/close the compact floating studio menu (`ESC` also closes it). When closed, the window immediately restores 100% click-through (`WS_EX_TRANSPARENT | WS_EX_NOACTIVATE`) and returns focus to ROB RUN. Includes a Windows System Tray icon for quick toggling and clean exit. |
| **Heists & Blueprints (28)** | Visual heist breakdown with real item icons: exact **Drill / Mini-Drill** counts, **USB Hacking Device** counts & tiers, required **Keys / ID Cards**, **Security** warnings, open duration, barter chains, guaranteed & possible loot strips, **"Pin to HUD"** checklist, and **"Show on Map"** jump. |
| **Pinned Heist HUD Checklist** | While playing with the menu closed, pinned heists remain visible in a compact semi-transparent corner card showing real mini-icons of required Drills, USBs, Keys, open timer, and security level at a glance. |
| **Items, Weapons & Collections** | Compact visual icon catalog with real D3D11 item textures (`assets/icons/`), `$/slot` sorting, Key-to-Map jumps, side-by-side Weapon DPS/TTK comparison (46 weapons), and clickable visual Collection Table crate progress (34 sets: Basic $50k / Rare $150k / Unique $500k). |
| **Interactive Tactical Map (`Alt+M`)** | Zoomable and pannable map (`Looty Bay`, `Sales Center`, `Lenny's Motel`, `Prison`) loading real map textures from `assets/maps/` (with procedural topographic fallback), 7 filter layers, heist requirement hover cards, persistent SQLite custom pins (right-click), corner mini-map, and optional 2nd-monitor pop-out window. |
| **External Inventory Scanner (`Alt+F`)** | Read-only DXGI Desktop Duplication (`IDXGIOutputDuplication` with `BitBlt` fallback) paired with native Windows WinRT `Windows.Media.Ocr` (EN/TR) and perceptual icon hashing (`dHash`). Highlights inventory slots (`CollectionNeeded`, `HighValueSlot`, `HeistBarter`, `LowValueDrop`), displays `$/slot` badges, and outputs concise `Drop X -> Keep Y (+$delta)` advice. |
| **Live Telemetry, Timers & Calculators** | Non-locking read-only tailer for `%USERPROFILE%\AppData\LocalLow\Kefir\ROB RUN\Player.log` tracking zone, server region, ping, KO/Dead/Prison states, automatic Prison countdown & run history, synthesized `miniaudio` studio chimes, and Grow Room / Chemical Lab / Jail / Clan calculators. |
| **Optional Replay Buffer (`F9`)** | **Disabled by default** (zero background processes, zero CPU/GPU overhead). When enabled in Settings, detects hardware H.264 encoders (`h264_amf`, `h264_nvenc`, `h264_qsv`, fallback `libx264`) via FFmpeg and saves rolling replay clips into `clips/`. |

---

## Default Hotkeys

| Hotkey | Action |
| :--- | :--- |
| `INSERT` | Toggle compact in-game floating studio menu (`ESC` closes when open) |
| `Alt+F` | Trigger manual external inventory scan |
| `Alt+M` | Toggle interactive in-game Tactical Map overlay |
| `Alt+G` | Show or hide click-through HUD overlay |
| `F9` | Save replay buffer clip (only when FFmpeg recorder is enabled in Settings) |

All hotkeys can be customized in **Settings**.

---

## Anti-Cheat Safety & Transparency

ROBRUN ASSISTANT is 100% external, read-only, and transparent for Easy Anti-Cheat / EOS / Unity IL2CPP environments:

- **No process memory access:** Zero calls to process inspection, memory reading/writing, remote thread creation, or DLL injection APIs.
- **No graphics API hooking:** Never intercepts DirectX, DXGI, or game rendering calls. The HUD runs as a separate Win32 layered topmost transparent window (`WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST | WS_EX_NOACTIVATE`) aligned to ROB RUN's client bounds via standard `FindWindow` / `GetClientRect` / `DwmGetWindowAttribute`.
- **Standard OS capture & logs only:** Inventory scanning uses standard Windows Desktop Duplication (`IDXGIOutputDuplication`) / GDI screen capture and Windows WinRT OCR. Live telemetry reads only Unity's plaintext `Player.log` with read-only non-locking share flags.
- **Zero hidden background services:** No kernel drivers, no telemetry reporting, and zero FFmpeg processes when replay recording is disabled.

---

## Data Attribution

Game item, weapon, heist, shipment, collection, icon, and map reference data is sourced from MetaForge:

- **Data powered by [metaforge.app](https://metaforge.app)**

Use **Sync Data** inside Settings (or run `tools/harvest_robrun_data.py`) to refresh the local SQLite database from MetaForge.

---

## Building from Source (Windows x64)

### Requirements

- Windows 10/11 (x64)
- Visual Studio 2022 or Visual Studio 2022 Build Tools (Desktop development with C++ and Windows 10/11 SDK)
- CMake 3.20+
- Ninja
- Optional: FFmpeg in `PATH` (only if you enable the opt-in replay buffer in Settings)

### Configure, Build, and Verify

Run from a **x64 Native Tools Command Prompt for VS 2022** (or after calling `vcvars64.bat`):

```bat
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
build\RobRunAssistant.exe --self-test | more
```

The `build/` output directory is a self-contained portable package containing `RobRunAssistant.exe`, `assets/`, and `data/`.

### Creating a Portable Release Archive

```powershell
powershell -ExecutionPolicy Bypass -File tools\package_release.ps1
```

This generates `dist\RobRunAssistant-v2.0.0-win64.zip`.

---

## Türkçe Özet

**ROBRUN ASSISTANT**, **ROB RUN** (Steam AppID `4262460`) için C++20, DirectX 11, Dear ImGui, SQLite ve Windows WinRT OCR ile geliştirilmiş ücretsiz, açık kaynaklı ve taşınabilir bir oyun içi yardımcı katmandır.

### Temel Özellikler (v2.0.0)

- **Tek Katmanlı Oyun İçi `INSERT` Menüsü:** Ayrı ağır bir masaüstü penceresi yerine doğrudan ROB RUN penceresine hizalanan tek bir şeffaf DirectX 11 katmanı açılır. **`INSERT`** tuşuyla kompakt yüzen menü anında açılır/kapanır (`ESC` ile de kapatılabilir); menü kapandığında pencere anında tıklama-geçirgen moda dönüp odağı oyuna geri verir. Sağ alt sistem tepsisi (System Tray) simgesiyle her zaman kontrol edilebilir.
- **Soygun Planları ve Gereksinimler (28):** Her lokasyon için gerçek eşya ikonlarıyla kaç **Matkap (Drill)**, kaç **USB Hack Cihazı**, hangi **Anahtar / Kart**, güvenlik seviyesi, açma süresi, takas (barter) zinciri, garanti/olası ganimet ve **"HUD'a Sabitle"** kontrol listesi.
- **Görsel Eşya, Silah ve Koleksiyon Kataloğu:** `assets/icons/` altındaki gerçek eşya dokularıyla 482+ eşya (`$/slot` sıralamalı), 46 silah için 2–3'lü DPS/TTK karşılaştırması ve 34 Koleksiyon seti takibi.
- **Etkileşimli Taktik Harita (`Alt+M`):** `assets/maps/` gerçek harita görselleriyle `Looty Bay`, `Sales Center`, `Lenny's Motel` ve `Prison` haritaları, katman filtreleri, sağ tıkla kalıcı özel işaret ekleme, köşe mini-harita ve ikinci monitör penceresi desteği.
- **Harici Envanter Tarayıcı (`Alt+F`):** Windows DXGI ekran yakalama, yerel WinRT OCR (İngilizce + Türkçe) ve ikon `dHash` eşleştirmesiyle envanterdeki eşyaları önceliklendirir ve "Bırak -> Tut (+$fark)" önerisi verir.
- **Canlı Takip ve Araçlar:** `Player.log` salt-okunur takibi (bölge, ping, KO/Ölüm, otomatik hapis sayacı, koşu geçmişi) ile Grow Room, Kimya Laboratuvarı, Hapis ve Klan İşletmesi hesaplayıcıları.
- **Anti-Cheat Güvenliği:** Bellek okuma/yazma, DLL enjeksiyonu veya grafik API hook işlemi kesinlikle içermez. İsteğe bağlı FFmpeg klip kaydı (`F9`) varsayılan olarak **kapalıdır**.

### Veri Kaynağı

Oyun içi eşya, silah, soygun, koleksiyon, ikon ve harita verileri **metaforge.app** kaynaklarından sağlanmaktadır.

---

## License

Licensed under the [MIT License](LICENSE).
