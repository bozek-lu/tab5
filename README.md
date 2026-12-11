# tab5

Firmware for an M5Stack Tab5 (ESP32-P4, 5" 1280×720 touch screen, ESP32-C6 for Wi-Fi).

Right now it is a **home dashboard** for homepi, the Raspberry Pi: clock and weather, Pi health,
Claude usage, budget, piano songs, and the Pandora/Lotto/receipts/LAN summaries. It reads the JSON
files the Pi already writes for its Homepage dashboard, so the Pi needs no changes.

![design](docs/home.png)

## Data sources (all on the LAN)

| Tile | URL |
|---|---|
| status, weather, Claude, Pandora | `http://<homepi>/status/status.json` |
| budget | `/status/finance.json` |
| Lotto, receipts, devices | `/status/lotto.json`, `/status/receipts.json`, `/status/devices.json` |
| CPU, memory | Glances `http://<homepi>:61208/api/4/quicklook` |
| piano songs | `http://<homepi>:8095/songs.json` |

The Pi side lives in `bozek-lu/raspberry-projects`. Host, refresh interval, time zone and night
brightness are in `firmware/main/config.h`.

## Wi-Fi

Copy `firmware/main/secrets.example.h` to `firmware/main/secrets.h` (git-ignored) and fill in
`WIFI_SSID` and `WIFI_PASSWORD`. Without it the dashboard still runs and shows "Wi-Fi not set up".

The P4 has no radio of its own: `esp_wifi_remote` + `esp_hosted` forward the normal `esp_wifi` API to
the C6 over SDIO. The C6 ships with esp_hosted slave firmware 1.4.1, so the host side is pinned to
esp_hosted 1.4.x; moving to esp_hosted 2.x needs the C6 firmware updated first.

## Build and flash

ESP-IDF **v5.5.5** (same as CI). On Windows, in PowerShell:

```powershell
. C:\Espressif\tools\Microsoft.v5.5.5.PowerShell_profile.ps1
cd firmware
idf.py build
idf.py -p COM3 flash monitor
```

Flash and read logs through the Tab5's **USB-C** port.

## Fonts

Text is rendered from TrueType on the device (LVGL Tiny TTF), so Polish letters work at any size:
Montserrat Medium (SIL OFL) and DejaVu Sans for weather symbols (DejaVu/Bitstream Vera licence).
Both come from LVGL's `scripts/built_in_font`; licences are next to the fonts in `firmware/main/fonts/`.

## Restoring the factory firmware

A full 16 MB backup of the original flash was taken on 2026-12-11 (kept outside the repo, it is
device-specific). Restore with:

```powershell
esptool.py --chip esp32p4 -p COM3 write_flash 0 tab5-factory-16MB.bin
```

M5Burner also has the factory "Tab5 User Demo".
