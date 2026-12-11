# tab5

Firmware for an M5Stack Tab5 (ESP32-P4, 5" 1280×720 touch screen, ESP32-C6 for Wi-Fi).

Right now it is a **home dashboard** for homepi, the Raspberry Pi: clock and weather (with an
Open-Meteo forecast), Pi health, today's catering meals, budget, piano songs, and summary pills for
Claude, Pandora, Lotto, receipts and the LAN. Every tile and pill opens a details panel when tapped;
the page scrolls (full diet menu for today and the next day at the bottom) and turns with the
device (landscape 1280×720 or portrait 720×1280, from the BMI270 motion sensor).

![design](docs/home.png)

## Data sources (all on the LAN)

| Tile | URL |
|---|---|
| status, weather, Claude, Pandora | `http://<homepi>/status/status.json` |
| budget | `/status/finance.json` |
| Lotto, receipts, devices | `/status/lotto.json`, `/status/receipts.json`, `/status/devices.json` |
| CPU, memory | Glances `http://<homepi>:61208/api/4/quicklook` |
| containers | Glances `http://<homepi>:61208/api/4/containers` |
| piano songs | `http://<homepi>:8095/songs.json` |
| diet | `/status/diet.json` (written by `pi_status.py` in raspberry-projects) |
| forecast | `https://api.open-meteo.com` (city-level coordinates), every 30 min |

The Pi side lives in `bozek-lu/raspberry-projects`. Host, refresh interval, time zone and night
brightness are in `firmware/main/config.h`.

## Wi-Fi

Copy `firmware/main/secrets.example.h` to `firmware/main/secrets.h` (git-ignored) and fill in
`WIFI_SSID` and `WIFI_PASSWORD`. Without it the dashboard still runs and shows "Wi-Fi not set up".

The P4 has no radio of its own: `esp_wifi_remote` + `esp_hosted` forward the normal `esp_wifi` API to
the C6 over SDIO. The C6 ships with esp_hosted slave firmware 1.4.1, so the host side is pinned to
esp_hosted 1.4.x; moving to esp_hosted 2.x needs the C6 firmware updated first.

## Battery

The NP-F550 pack (2S Li-ion, 2000 mAh) is read from the INA226 at I2C 0x41 (5 mOhm shunt). The header pill
shows the charge and the estimated time left (or to full); the estimate uses about a minute of average
current, so it settles after a minute. The firmware turns charging on (expander 0x44, P7), which the BSP
does not. Never create the esp_io_expander driver for 0x44: it resets the chip and cuts the Wi-Fi chip's power.

Away from home, homepi passes this page through to the tailnet (`https://homepi.<tailnet>.ts.net:8446`)
and shows a Tab5 tile on its dashboard.

## Updating over Wi-Fi and remote access

The Tab5 answers as **`tab5.local`** (mDNS; also its DHCP host name), so the address survives IP
changes. It runs a small web server on port 80 (LAN only):

| | |
|---|---|
| `GET /` | in a browser: control page with a live view (click to tap, wheel or drag to scroll) and the live camera; otherwise text: version, uptime, memory, Wi-Fi, rotation, battery, SD |
| `GET /status.json` | the same as JSON (homepi reads it for its Tab5 tile) |
| `GET /screenshot.jpg` | the screen as JPEG from the P4's hardware encoder (`?q=` quality) |
| `GET /log` | recent log lines |
| `GET /screenshot` | the screen as BMP (half size; `?full=1` for full) |
| `POST /sd/format` | format an unreadable SD card as FAT32 on the next boot (`X-Token`) |
| `POST /tap?x=&y=` | simulated tap in screen coordinates |
| `POST /scroll?y=` | scroll the dashboard to a position; `?dy=` scrolls by that much (the open details panel, else the dashboard) |
| `POST /rotate?deg=` | `0`, `90`, `180`, `270` or `auto` |
| `GET /sd/...` | files on the microSD card (FAT32; exFAT is not supported); a folder lists `name<TAB>size` |
| `GET /camera.jpg` | one photo from the front camera (403 while locked on the Tab5) |
| `GET /camera.mjpg` | live camera, MJPEG at about 7–10 fps (`?q=` quality); one viewer at a time |
| `POST /ota` | new firmware in the body, header `X-Token: <OTA_TOKEN>` |

### Live camera

The front camera (SC202CS, 1280×720) runs only while someone watches, from home (`tab5.local`) or
through Tailscale (homepi's Tab5 tile, `https://homepi.<tailnet>.ts.net:8446`; from home that tile
links straight to `tab5.local`). No key: only the LAN and the tailnet reach it.

- While anyone watches, the Tab5 screen turns **red** ("Camera is on", who is watching) with a
  **Lock camera** button.
- Locked, the header shows **Camera locked**; tapping it offers *Unlock camera* or *Keep locked*
  (also under the battery pill → *Camera*). Only a finger on the Tab5 changes it: `/tap` presses are
  ignored there, and the lock survives restarts (NVS). The web page says when it is locked.
- The picture follows how the Tab5 is held: each frame is turned to match the screen rotation by the
  P4's PPA before JPEG encoding (`CAMERA_UPRIGHT_ROT` in `config.h`).

Espressif's colour tuning for this sensor makes the picture green indoors on this chip revision
(the white-balance gains push its colour matrix past the ISP's limit), so `firmware/camera/sc202cs.json`
uses a neutral colour matrix; white balance and exposure still run.

After `idf.py build`, send it with:

```powershell
python scripts/ota.py
```

`OTA_TOKEN` lives in `secrets.h` (without it `/ota` is off). The flash has two app slots: a new
build that does not get online within 2 minutes restarts, and the bootloader goes back to the old one.

## Build and flash over USB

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
