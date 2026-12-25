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

Prefer updating over Wi-Fi: `python scripts/ota.py` (host `tab5.local`; reads OTA_TOKEN from secrets.h,
never prints it). Check results remotely: `GET /log`, `GET /screenshot` (BMP, half size),
`POST /scroll?dy=`, `POST /rotate?deg=`; see README. There is no remote tapping (the page is
view-only by the user's choice): check panels by asking the user to tap, or by forcing rotation and scrolling. USB (`idf.py -p COM3 flash`)
is only needed when the partition table changes or OTA is broken. `idf.py monitor` needs a real
terminal; from a tool, read COM3 with pyserial from the ESP-IDF Python (115200; RTS pulse resets).
After creating secrets.h for the first time run `idf.py reconfigure` (ccache and __has_include).

CI (`.github/workflows/firmware.yml`) builds every push that touches `firmware/` and publishes pushes to
`main` as the release `firmware-latest`, which homepi installs at night: run a local build before pushing,
since a broken push reaches the device (a build that cannot get online rolls back by itself).

## Layout

- `firmware/main/main.c`: display start (BSP, buffers in PSRAM), Wi-Fi, refresh task, OTA rollback check
- `wifi.c`: station mode through the ESP32-C6 (`esp_wifi_remote` + `esp_hosted` 1.4.x over SDIO);
  functions are `tab5_wifi_*` because esp_hosted already exports `wifi_start`
- `homepi.c`: fetches every source into whole cJSON documents (`homepi_docs_t`), strips emoji
- `ui.c`: four dashboard views over the same data, switched by pills at the bottom, in Settings or `POST /view`:
  Bento (tiles), Term (btop-style boxes in IBM Plex Mono with recolour codes: pi, tab5, clock, next, home; bar
  graphs from `stats.c`) and Words (sentences in one span group, coloured parts open details) and Pandora (her picture large, clock, her words). The header and the
  bottom pills take each view's look (`pill()` and `build_header()` follow `s_view`; Term docks a tmux-style bar on
  the bottom edge). Details panels open with a hero (`detail_hero()`: big figure, meters, graph). Settings (gear /
  "homepi" in the header, NVS key `ui/set`, touch only; new fields go at the end of `s_set`, older blobs load as a
  prefix): view, text size (Normal, or Living room: `s_set.big`, a large layout of each view, `build_bento_big()`,
  `build_term_big()`, shorter Words), colours (`g_pal`, `ui_kit.h`), diet shown or hidden, rotation lock, brightness, night hours, screen
  off, Talk. Also rotation, camera lock panel and red warning. `build()` and `ui_init()` run on the main task's
  3.5 KB stack: keep big buffers static and fill heavy views with `lv_async_call()`
- `stats.c`: the Tab5's own numbers (processor load from FreeRTOS run-time counters, chip temperature, RAM, Wi-Fi)
  and history for the bar graphs: 36 one-minute slots for the Term graphs (internet latency, which homepi measures with
  10 pings a minute into status.json `internet_ms`/`internet_ms_max`/`internet_loss`, ui.c `internet_update()`; the
  router's UPnP traffic counters miss accelerated traffic, don't use them; and Tab5 processor; both scaled to their peak), 36 ten-minute slots (6 hours) for the details graphs (Pi processor, Tab5
  battery). The Term home box also shows the latest device that came or left (devices.json `events`) and the newest
  bank transaction (finance.json `last_tx_*`). Asks the C6 for the
  signal only while connected: asking earlier made esp_hosted free a buffer twice
- `remote.c`: web server (info, log, screenshot, camera, scroll, rotate, OTA); `orient.c`: BMI270 orientation
- `sdcard.c`: microSD mount after Wi-Fi (shares the SD host with the C6: card slot 0, C6 slot 1)
- `offline.c`: what works without homepi, on the card. `/sdcard/tab5/last.dat` (JSON, all sources but Glances load and network, every
  10 min) is read in `card_start()` (main.c), at the latest 20 s after the start without Wi-Fi; `docs.saved[]` marks a source that
  has not come in since. It has the budget: `/sd/` refuses it, keep the name 8.3 (a long name has a second, short one). `/sdcard/songs/`
  mirrors `songs.json`; `index.json` there says which version. `tutor.c` takes the card's copy first. Never sync from an empty list
- `camera.c`: front camera through esp_video (V4L2), opened only while watched, turned with the PPA to the screen
  rotation; lock in NVS, changed only by the touch screen (`real_touch()` in ui.c); `jpegenc.c`: shared hardware JPEG encoder
  (screenshots and camera). Tuning file: `firmware/camera/sc202cs.json` (neutral colour matrix, see README)
- `creds.c`: private settings from secrets.h (Wi-Fi, OTA key, homepi address, forecast location), kept in NVS for builds without it (GitHub's releases)
- `events.c`: numbered events (NVS seq, SD `/sdcard/tab5/events.jsonl`, last 64 in PSRAM) for `GET /events.json`;
  homepi turns them into Telegram alerts and `notifications.json` (Alerts pill, `SRC_ALERTS`)
- `crash.c`: crash reports. Log lines, panic output (via `--wrap` of `esp_panic_handler` / `uart_hal_write_txfifo`) and a 2 s
  heartbeat (uptime, memory) live in LP RAM (`RTC_NOINIT_ATTR`, uncached, survives every reset but power-on); the next start
  writes `/sdcard/tab5/crashes/<event seq>.txt` and serves `GET /crash`. Change `MAGIC` when `keep_t` changes. Decode
  backtraces with `riscv32-esp-elf-addr2line -pfiaC -e <ELF of that build>` (frame pointers on; the bootloader log is set
  to warnings so the bootloader still fits its 24 KB)
- `remote.c` `POST /update`: installs the `firmware-latest` GitHub release (`FIRMWARE_URL`) with esp_https_ota
- `power.c`: Wi-Fi max power save, off while the camera or talk is in use. Processor at 360 MHz while the screen is
  lit: at 180 the display underruns ("can't fetch data from external memory fast enough" on serial) and the panel goes to one
  colour. With the backlight off it runs at 180; go back to 360 before switching the light on (`screen_dark()` in ui.c)
- Face down (`orient_face_down()`, sign of z in `IMU_FACE_DOWN_Z`; ui.c `face_down_update()`): `talk_set_quiet()` and the
  backlight off, also on power, and touches ignored. Not saved, and separate from the Do not disturb setting. The camera
  warning and practice keep the screen on. `status.json` has `face_down` and `accel_z`
- Guest Wi-Fi code (ui.c `detail_guest()`, `creds_guest_*`): every screenshot goes through `ui_snapshot()`, which covers the code
  so the password never leaves over the network. Opened by a pill, in Term from the Wi-Fi pill's panel. Do not call `lv_snapshot_take()` elsewhere, and never log the code
- Reminders (`reminder.c`, `SRC_REMINDERS`): a card on the top layer under the camera warning, looked at twice a second by `reminders_tick()`.
  A reminder is known by id and time: answers stay in NVS (`remind/answers`) because homepi's file lists it until homepi has read the event
  (`reminder_done "<id>"`, `reminder_snooze "<id> <minutes>"`). The list from the SD card counts only while homepi is offline. `POST /refresh`
  wakes the homepi task (`wait_or_poke()`), also during practice. Never log the words of a reminder: `/log` is open to the LAN
- Pandora: `face.c` draws the picture from `pandora_art.h` (generated: edit `scripts/pandora_art.py`, then
  `python scripts/pandora_art.py header firmware/main/pandora_art.h`; the letters are the colours in `color_of()`) and animates
  eyes and mouth over it, redrawing only changed dots. `cat_mood()` in ui.c picks the picture, homepi the one for a new
  message, `cat_spot()` puts her in a view. `pandora.c`: `SRC_PANDORA` (homepi `:8100`, only for the Tab5's address), her details
  panel, unread count (NVS `pandora/seen`), photos and older pages in a task with its stack in PSRAM (no flash writes there).
  Smaller pictures that stay (`face_small()`): `DETAIL_ART` beside panel titles, `SETTING[].art`, Bento tiles, messages (homepi names
  the picture in `art`, `face_art()`), reminder card, practice, camera warning. One of them at a time blinks. The Tab5's web page has one pasted in (`uri`).
  Never log her words, and keep `cover_balance()` on everything shown without a tap: screenshots are open to the LAN
- Year in review (`detail_year()`, `SRC_YEAR`): homepi sends the sections and rows; the pill shows while `available` is true
- Screen off (ui.c `screen_off_update()`): on battery the backlight goes off after the time in Settings (default `SCREEN_OFF_SECONDS`) without a touch, never
  while the camera is watched (the red warning must be seen), during talk or practice. The tap that wakes it presses nothing
- `talk.c`: walkie-talkie with a browser through homepi (TCP :8099 to raspberry-projects `server/tab5/talk.py`, opened on
  `POST /talk/connect` or when Talk is pressed). Half duplex, ES8388 out / ES7210 in at 16 kHz. `talk_press()` is the only thing
  that opens the microphones and only `real_touch()` in ui.c may call it: keep it that way
- `piano.c`: USB MIDI piano on the USB-A port (`components/usb_midi_host`, from piano-tutor), sessions recorded as MIDI on
  the SD card. Runs in a task with its stack in PSRAM: it must not write to flash (NVS). 5 V through `battery_usb_power()`,
  never `bsp_usb_host_start()` / `bsp_feature_enable()`: they create the 0x44 expander driver (see `battery.c`)
- `song.c`: MIDI file -> notes with hands; `tutor.c`: lights the next keys and waits for them, in its own task above the
  screen's priority. Keep the rules the same as the iPad tutor (`raspberry-projects` `server/piano/tutor/index.html`).
  Never send MIDI from `on_midi()`: it runs in the USB task that has to finish the sending, so it would wait for itself
- Buttons near the top edge: taps register up to 30 px below a 44 px button (measured 2026-12-12: 42 of 64 missed), so
  the practice screen gives them tall see-through zones (`zone_button()`), placed on the root because LVGL does not look
  for children outside their parent
- cJSON allocates from PSRAM (`json_malloc()` in `main.c`): its small pieces would otherwise fill internal memory
- `practice.c`: practice screen over the dashboard, redrawn by `practice_rebuild()` after a rotation; the keyboard is one
  custom-drawn object (61 objects took about 30 KB of internal memory). `ui_kit.h`: colours and helpers shared with `ui.c`
- `battery.c`: coulomb-counted charge (NVS), draw per brightness/camera; INA226 battery reading, charging on (raw I2C to expander 0x44; never the driver, it resets the chip and powers off the C6)
- `web/index.html`: the page served at `/` to browsers (relative links: homepi proxies it under the tailnet)
- `fonts.c`: Tiny TTF fonts; IBM Plex Mono (OFL, `fonts/IBMPlexMono-*`) is made on first use of Term (`fonts_mono_init()`),
  the Living room sizes on first use of that size (`fonts_big_init()`)
- `lv_psram.c`: LVGL allocates from PSRAM (`--wrap=lv_malloc_core` in CMakeLists.txt). Its small allocations (objects,
  styles, an entry per glyph and kerning pair in every font) went to internal RAM and took 100 KB of it; with two
  more font sizes the lowest free internal RAM fell to 16 KB. Keep new LVGL memory out of `heap_caps_malloc(...INTERNAL)`
- `config.h`: non-secret settings; `secrets.h` (ignored) holds Wi-Fi, the OTA key, homepi's address and the forecast location

## Rules

- LVGL stops for good (`while(1)`, then "The screen froze, restarting") when it gets a NULL object: practice.c clears `w` when it
  closes, so its old root must be deleted first, never left on the screen.
- Internal RAM is scarce (Wi-Fi/SDIO need it): keep big buffers in PSRAM. It once ran out during a
  screenshot and killed networking; `GET /` shows free internal RAM.
- The PPA (screen rotation) can hang for good on a block that is not a whole number of 16 x 16 tiles while the camera
  keeps memory busy, and LVGL then waits forever. `whole_blocks()` in ui.c rounds every redrawn area: keep it, and give
  the PPA only sizes that divide by 16. Use the PPA and the JPEG encoder only while holding the LVGL lock.
  `screen_watch_task` in main.c restarts if the screen hangs anyway.
- Internal (DMA) memory is tight with camera + talk + screenshots: big buffers go to PSRAM, queues stay short. Serial
  shows "no room for ..." for every failed allocation, and free/largest block every 30 s.
- LVGL rotates touch points itself (`lv_display_rotate_point`); do not transform them again.
- Hold the LVGL lock (`bsp_display_lock`) around every `lv_*` call outside LVGL timers/events.
- Montserrat has no emoji: `homepi.c` strips emoji and symbols from the Pi's strings.
- Never commit `secrets.h`, flash dumps (`*.bin`) or tokens. The repo is meant to be public-safe:
  no people's names, account holder names, home location (not even city level), Tailscale names or LAN
  addresses (same rule as raspberry-projects; docs write `homepi.<tailnet>.ts.net` and `<homepi>`).
- Keep esp_hosted on 1.4.x unless the C6 slave firmware is updated (it shipped with 1.4.1).
