# tab5: notes for coding agents

Firmware for the user's M5Stack Tab5 (ESP32-P4). General-purpose: today it is the homepi home dashboard;
more screens (for example the piano tutor from `bozek-lu/piano-tutor`) are meant to join it here as one
firmware, since the device can only run one at a time. Start with `README.md`.

## Building

ESP-IDF v5.5.5 for `esp32p4`, installed with Espressif's EIM on Windows
(activate: `. C:\Espressif\tools\Microsoft.v5.5.5.PowerShell_profile.ps1`; macOS: `. ~/esp/esp-idf-v5.5.5/export.sh`).

```bash
cd firmware
idf.py build
idf.py -p COM3 flash monitor   # Tab5 USB-C; COM3 on the user's Windows PC
```

`idf.py monitor` needs a real terminal. To read logs from a tool, open the port with pyserial
(115200; an RTS pulse resets the chip). CI (`.github/workflows/firmware.yml`) builds every push that
touches `firmware/`; run a local build before pushing.

## Layout

- `firmware/main/main.c`: display start (BSP, rotated to 1280x720 landscape), Wi-Fi, refresh task
- `wifi.c`: station mode through the ESP32-C6 (`esp_wifi_remote` + `esp_hosted` 1.4.x over SDIO);
  functions are `tab5_wifi_*` because esp_hosted already exports `wifi_start`
- `homepi.c`: fetches and parses the Pi's JSON files into `homepi_data_t`
- `ui_home.c`: the LVGL screen, after `docs/home.png`; `fonts.c`: Tiny TTF fonts
- `config.h`: non-secret settings; `secrets.h` (ignored) holds Wi-Fi

## Rules

- Hold the LVGL lock (`bsp_display_lock`) around every `lv_*` call outside LVGL timers/events.
- Montserrat has no emoji: `homepi.c` strips emoji and symbols from the Pi's strings.
- Never commit `secrets.h`, flash dumps (`*.bin`) or tokens. The repo is meant to be public-safe:
  no people's names, account holder names or exact home coordinates (same rule as raspberry-projects).
- Keep esp_hosted on 1.4.x unless the C6 slave firmware is updated (it shipped with 1.4.1).
