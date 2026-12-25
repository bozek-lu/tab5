# tab5

**A home dashboard for the M5Stack Tab5**: ESP-IDF firmware for its ESP32-P4 (5" 1280×720 touch screen,
ESP32-C6 for Wi-Fi) that turns it into the always-on screen of **homepi**, the Raspberry Pi from
[raspberry-projects](https://github.com/bozek-lu/raspberry-projects).

- **At a glance**: clock and weather (with an Open-Meteo forecast), Pi health, today's catering meals,
  budget, piano songs, and pills for Pandora, Lotto, receipts, the LAN and Claude. Every tile and pill
  opens a details panel; the page scrolls to the full diet menu for today and the next day.
- **Pandora**: the Telegram bot's black cat in pixel art, in every view, with the last thing she said. Her picture follows
  what is going on: umbrella in the rain, siren when something stopped, piano after practice, asleep at night. She blinks and
  looks around. Tap her for everything she sent, photos included. A few times a day she says something only here.
  Panels, Bento tiles, Settings rows, reminders and practice each have a picture of their own.
- **Turns with the device**: landscape or portrait, from the BMI270 motion sensor.
- **Flip to silence**: put it face down and the screen goes off and nobody can talk to it; pick it up to undo both.
- **Reminders**: what you tell Pandora to remind you of covers the screen at its time and chimes, with Done, 10 min and
  1 hour. It can show in Telegram too, or only here.
- **Guest Wi-Fi**: a code on the screen that a phone's camera joins with. It is covered in screenshots and on the web
  page, and closes after 2 minutes. Set `GUEST_SSID` / `GUEST_PASSWORD` in `secrets.h` to share a separate guest network:
  people on the home one can also open homepi's dashboard, budget included.
- **Year in review**: spending by month, shops, piano and more, open in December and January.
- **Piano practice**: plug a USB MIDI piano (Yamaha EZ-310) into the USB-A port and tap Practice. Songs from
  homepi fall onto the keys, the piano lights what to play and the song waits for you; practice time is counted
  and every session saved as a MIDI file.
- **Battery aware**: charge level and estimated time left on the NP-F550 battery.
- **Remote**: `tab5.local` shows the screen live (view-only) and the front camera, at home or through
  homepi over Tailscale; updates go over Wi-Fi with rollback.
- **Walkie-talkie**: hold Talk on the Tab5 to speak to a computer or phone, hold the button on homepi's
  page to speak to the Tab5. The microphone is on only while a finger holds the button.
- **Private camera**: it runs only while someone watches, the screen then turns red with a Lock button,
  and only a finger on the Tab5 can lock or unlock it.

| Landscape | Portrait |
|---|---|
| ![Dashboard in landscape](docs/dashboard-landscape.png) | ![Dashboard in portrait](docs/dashboard-portrait.png) |

| Someone is watching | Camera lock (tap the pill) |
|---|---|
| ![Red camera warning](docs/camera-warning.png) | ![Camera lock panel](docs/camera-lock.png) |

Budget figures are pixelated in these screenshots. The original design sketch is in `docs/home.png`.

## How it works with homepi

The Tab5 shows what the Pi collects, and the Pi shows (and relays) the Tab5:

```mermaid
flowchart LR
    subgraph pi["homepi: Raspberry Pi 4 (raspberry-projects)"]
        status["pi_status.py<br/>/status/*.json"]
        glances["Glances API"]
        songs["Piano song server :8095"]
        homepage["Homepage dashboard"]
        proxy["Tab5 proxy :8097<br/>tailnet :8446"]
        talk["Walkie-talkie relay :8099<br/>https :8447 / :8448"]
        pandora["Pandora Telegram bot"]
    end
    tab5["Tab5 (this firmware)<br/>tab5.local"]
    gh["GitHub Actions<br/>release firmware-latest"]
    phone["Phone / laptop<br/>at home or on Tailscale"]

    status -- "status, weather, budget, diet,<br/>Lotto, receipts, devices" --> tab5
    glances -- "CPU, memory, containers" --> tab5
    songs -- "songs.json" --> tab5
    tab5 -- "status.json: battery, Wi-Fi, camera" --> status
    status -- "tab5.json" --> homepage
    tab5 -- "events.json: camera watched,<br/>battery low, restarts, updates" --> pandora
    pandora -- "notifications.json<br/>(Alerts pill)" --> tab5
    pandora -- "Telegram alerts, /foto, /tab5" --> phone
    pandora -- "POST /update at 03:30<br/>when newer" --> tab5
    gh -- "tab5.bin over HTTPS" --> tab5
    homepage -- "Tab5 tile link" --> phone
    phone -- "view-only screen, live camera" --> proxy
    proxy --> tab5
    phone <-- "voice, WebSocket" --> talk
    talk <-- "voice, TCP" --> tab5
```

- The Pi's `pi_status.py` gathers everything once a minute into small JSON files; the Tab5 only reads
  them (no secrets on the Tab5 apart from Wi-Fi), and polls the Pi's Glances and song server directly.
- The Pi reads the Tab5's `status.json` back for its Homepage **Tab5** tile (battery, Wi-Fi, uptime,
  SD card), so the Tab5 can be checked from anywhere on the tailnet.
- The Pi's `tab5-proxy` publishes the Tab5's own page on the tailnet only
  (`https://homepi.<tailnet>.ts.net:8446`); at home the Homepage tile links straight to `tab5.local`.
- **Events and alerts.** The Tab5 numbers everything worth knowing (camera watched and by whom, camera
  locked/unlocked, battery below 20%, crash restarts, updates) and keeps them on its SD card
  (`/sdcard/tab5/events.jsonl`, also the last 64 in memory): `GET /events.json?after=N`. Pandora, the
  Pi's Telegram bot, reads them every minute, so nothing is lost while either one was away. It sends
  the important ones to Telegram and lists the last 24 hours in `notifications.json` (with ongoing Pi
  trouble such as stopped containers), which the Tab5 shows as an **Alerts** pill (only when there is
  something) and panel. Pandora also says when the Tab5 has been offline for 10 minutes.
- **Reminders.** homepi lists the reminders that have a time in `reminders.json` ahead of time, and the Tab5 rings by its own
  clock, so they come on time also while the Pi is down. The chime repeats every minute for five minutes (silent with
  Do not disturb or face down); the card stays until someone answers here or in Telegram. Done and Snooze go back as events,
  which homepi reads within 5 seconds while something rings. When the list changes homepi calls `POST /refresh`, which only
  makes the Tab5 read that file again. Anyone on the LAN can read the file, like the rest of `/status/`.
- **Photos.** Pandora's `/foto` takes a photo with the Tab5's camera (refused while it is locked on the
  device), with a button to keep it in the cat album. Its own photos do not raise an alert; the Tab5
  believes the name "Pandora" only from homepi's address, so nobody else can borrow it.
- **Without homepi.** The Tab5 keeps the last data of every tile (every 10 minutes) and all piano songs on its SD card.
  When the Pi or the Wi-Fi is down, also after a restart, it shows that data with its age ("offline · 18:42") and
  practice still works. The data file includes the budget and is not encrypted; the web server does not hand it out.
- **Updates.** GitHub Actions builds every push to `main` and publishes it as the release
  `firmware-latest`. At 03:30 Pandora compares it with what runs (`/status.json` `version`, the short
  commit) and, if it is newer, asks the Tab5 to install it (`POST /update`): the Tab5 downloads it
  itself over HTTPS from that one fixed address, so the request cannot point it anywhere else.
  `/tab5` in Telegram shows the state and offers the update; `/tab5 update` installs it now.

## Data sources (all on the LAN)

| Tile | URL |
|---|---|
| status, weather, Claude, Pandora | `http://<homepi>/status/status.json` |
| budget | `/status/finance.json` |
| Lotto, receipts, devices | `/status/lotto.json`, `/status/receipts.json`, `/status/devices.json` |
| CPU, memory | Glances `http://<homepi>:61208/api/4/quicklook` |
| containers | Glances `http://<homepi>:61208/api/4/containers` |
| piano songs | `http://<homepi>:8095/songs.json` |
| year in review | `/status/year.json` (written by `year_review.py` in raspberry-projects) |
| reminders with a time | `/status/reminders.json` (written by `reminders.py` in raspberry-projects) |
| diet | `/status/diet.json` (written by `pi_status.py` in raspberry-projects) |
| forecast | `https://api.open-meteo.com` (city-level coordinates), every 30 min |

The Pi side lives in `bozek-lu/raspberry-projects`. Host, refresh interval, time zone and night
brightness are in `firmware/main/config.h`.

Pandora's messages come from `:8100/messages.json` on homepi, which answers only the Tab5: they include receipts and the
balance. Her panels show the balance as `***` until a message is opened. Her pictures are drawn by `scripts/pandora_art.py`,
which also makes the bot's stickers and the icons of homepi's dashboard.

## Wi-Fi

Copy `firmware/main/secrets.example.h` to `firmware/main/secrets.h` (git-ignored) and fill in
`WIFI_SSID` and `WIFI_PASSWORD` (and `OTA_TOKEN`, below), `HOMEPI_HOST` (homepi's LAN IP; empty means
`homepi.local`) and `HOME_LATITUDE` / `HOME_LONGITUDE` (forecast location; empty means no forecast). These stay
out of the repo. Without it the dashboard still runs and shows
"Wi-Fi not set up".

A build with `secrets.h` also stores these in NVS; a build without it (GitHub's, installed with
`POST /update`) reads them from there. So the first time, install a local build (USB or `ota.py`); after
that GitHub's builds keep the Tab5 online.

The P4 has no radio of its own: `esp_wifi_remote` + `esp_hosted` forward the normal `esp_wifi` API to
the C6 over SDIO. The C6 ships with esp_hosted slave firmware 1.4.1, so the host side is pinned to
esp_hosted 1.4.x; moving to esp_hosted 2.x needs the C6 firmware updated first.

## Battery

The NP-F550 pack (2S Li-ion, 2000 mAh) is read from the INA226 at I2C 0x41 (5 mOhm shunt). The header pill
shows the charge and the estimated time left (or to full). The charge is counted from the current
(coulomb counting, saved across restarts), not read off the voltage, which sags under load and fell much
faster than the real drain; the voltage only gives the starting point, corrects the count near empty, and a
finished charge sets 100%. Time left uses a 7-minute average. Tapping the pill shows the draw measured for
each screen brightness, with and without the camera (also `status.json` `battery.loads`).

Settings > **Battery charging** chooses between "Keep at 75-80%" (the default, `CHARGE_LIMIT` in `config.h`) and "To
full". With the limit, charging stops at 80% and starts again only at 75% or below; in between the Tab5 runs from USB.
A pack held there never gets full, which is what otherwise corrects the count, so while charging is paused the count is
kept within 3% of what the resting voltage says. `status.json` has `battery.limit` and `battery.paused`.

To last longer Wi-Fi uses maximum power save (wakes every third beacon, so a request can take up to about
3 s), except while the camera or the walkie-talkie is in use (`power.c`). On battery the backlight also
goes off after 10 minutes without a touch (`SCREEN_OFF_SECONDS` in `config.h`); tap the screen to bring it back (that tap
presses nothing). It stays on while charging, while the camera is watched, during talk and in piano practice. Measured on
2026-12-13: 189 mA (10 h) at 80% brightness, 147 mA (13 h) at 15%, 93 mA (20 h) with the light off.

The processor runs at 360 MHz while the screen is lit: at 180 MHz the display did not get its picture from memory in time and
went to one plain colour. With the light off it runs at 180 MHz. The firmware turns charging on (expander 0x44, P7), which the BSP
does not. Never create the esp_io_expander driver for 0x44: it resets the chip and cuts the Wi-Fi chip's power.

Away from home, homepi passes this page through to the tailnet (`https://homepi.<tailnet>.ts.net:8446`)
and shows a Tab5 tile on its dashboard.

## Updating over Wi-Fi and remote access

The Tab5 answers as **`tab5.local`** (mDNS; also its DHCP host name), so the address survives IP
changes. It runs a small web server on port 80 (LAN only):

| | |
|---|---|
| `GET /` | in a browser: a view-only page with the live screen (wheel or drag scrolls it) and the live camera; otherwise text: version, uptime, memory, Wi-Fi, rotation, battery, SD |
| `GET /status.json` | the same as JSON (homepi reads it for its Tab5 tile) |
| `GET /screenshot.jpg` | the screen as JPEG from the P4's hardware encoder (`?q=` quality) |
| `GET /log` | recent log lines |
| `GET /crash` | the newest crash report: how the last crash or watchdog restart happened, panic output with backtrace, the last ~12 KB of log before it, memory and the recent starts. All reports: `/sd/tab5/crashes/<event number>.txt` (newest 30) |
| `POST /crash/test?kind=` | crash on purpose to check the reports (`X-Token`): `panic`, `spin` (interrupt watchdog) or `hang` (interrupts off: hardware watchdog) |
| `GET /screenshot` | the screen as BMP (half size; `?full=1` for full) |
| `POST /sd/format` | format an unreadable SD card as FAT32 on the next boot (`X-Token`) |
| `POST /scroll?y=` | scroll the dashboard to a position; `?dy=` scrolls by that much (the open details panel, else the dashboard) |
| `POST /rotate?deg=` | `0`, `90`, `180`, `270` or `auto` |
| `POST /view?name=` | dashboard view: `bento`, `term`, `words` or `pandora`; `size=big` or `size=normal` switches the Living room text size (the same as the switch on the screen) |
| `GET /sd/...` | files on the microSD card (FAT32; exFAT is not supported); a folder lists `name<TAB>size` |
| `GET /camera.jpg` | one 1600×1200 photo from the front camera (`?q=` quality, default 92; 403 while locked) |
| `GET /camera.mjpg` | live camera, MJPEG at about 5–6 fps (`?q=` quality); one viewer at a time |
| `GET /events.json?after=N` | events newer than N (`{"last", "events": [{"seq", "time", "uptime", "type", "text"}]}`) |
| `POST /talk/connect` | join the walkie-talkie on homepi now (homepi sends it when someone opens the page); it cannot turn the microphone on |
| `POST /update` | install the latest GitHub release (`firmware-latest`) and restart; no key, it can only fetch that build; once per 5 minutes |
| `POST /ota` | new firmware in the body, header `X-Token: <OTA_TOKEN>` |

### Piano practice

Connect the piano's USB TO HOST port to the Tab5's **USB-A** port (USB-A to USB-B cable), tap **Practice** on the
piano tile and play. The sound comes from the piano; the Tab5 shows the keys about 45 ms after they are pressed
(measured with simulated notes, up to the end of drawing).

- A session starts with the first note and ends after 2 minutes without one, or with Close. Sessions of 10 notes
  or more go to the SD card: `/sdcard/piano/<date>_<time>.mid` and one line in `sessions.jsonl`
  (both under `GET /sd/piano/`). A running session is saved every minute.
- The screen shows this session, today, the last 7 days and the latest sessions.
- **Songs** (homepi's song server, newest first, copied to `/sdcard/songs/` within half a minute; songs removed on
  homepi are removed there too): tap one, choose both hands, right or left. The keys to play next
  light up on the piano and on screen (right hand blue, left orange); the song goes on once all of them were pressed,
  not necessarily together. Right keys turn green, wrong ones red; **Go back** repeats the last 8 steps. The rules
  (hands, chords within 60 ms, folding into 61 keys) are those of the iPad tutor in raspberry-projects.
- Notes sent to the EZ-310's light channels (Functions 042/043, channels 1 and 2) light the keys but also sound, so
  the Tab5 sets these channels to volume 0, and back to 100 when the screen closes.
- **Test lights** lights a C major scale on each light channel.
- Fetching for the dashboard pauses during practice. After 15 minutes without a note or a tap it comes back by itself.
- The USB-A port has power only while the practice screen is open, so it costs the battery nothing otherwise.

Checked with the real EZ-310 (USB 0499:1710): connection, playing, recording, key lights. Design sketches and plan
(tempo, play along, loops, sheet music): `bozek-lu/piano-tutor`.

### Walkie-talkie

Tap the **Talk** pill and hold the big button to speak; let go to listen. On the other end is homepi's
page (Homepage tile "Talk to the Tab5", in a browser on the LAN or the tailnet, see raspberry-projects).
When someone talks from there, the Tab5 plays it at once, after a short chime, and opens the Talk panel.

- One person talks at a time, so the speaker never feeds the microphones and no echo cancelling is needed.
- The microphones run only while a finger holds Talk on this screen. Nothing on the network can open them.
- **Do not disturb** on the panel refuses incoming speech; the page then says so. It and the volume survive restarts.
- If nobody has the page open when you press Talk, the panel says so and Pandora sends a Telegram message.
- Sound is 16 kHz mono PCM (256 kbit/s). Wi-Fi power save is off while someone talks and for 10 s after.
- The link to homepi (`HOMEPI_TALK_PORT`) exists only while a page is open, so it costs no battery otherwise.

### Live camera

The front camera (SC202CS, 1600×1200) runs only while someone watches, from home (`tab5.local`) or
through Tailscale (homepi's Tab5 tile, `https://homepi.<tailnet>.ts.net:8446`; from home that tile
links straight to `tab5.local`). No key: only the LAN and the tailnet reach it.

- While anyone watches, the Tab5 screen turns **red** ("Camera is on", who is watching) with a
  **Lock camera** button.
- The header always shows **Camera unlocked** (amber) or **Camera locked** (green): tap it to lock
  in advance, or unlock. Only a finger on the Tab5 changes it (the web page is view-only and cannot
  tap anything), and the lock survives restarts (NVS). The web page says when it is locked.
- The picture follows how the Tab5 is held: each frame is turned to match the screen rotation by the
  P4's PPA before JPEG encoding (`CAMERA_UPRIGHT_ROT` in `config.h`).

The sensor runs at its full 1600×1200 (RAW10): `/camera.jpg` gives a 2 MP photo (quality 92, about
0.5 MB, good enough for a receipt), the live view runs at about 5–6 fps.

Espressif's colour tuning for this sensor makes the picture green indoors on this chip revision
(the white-balance gains push its colour matrix past the ISP's ±4 limit), so `firmware/camera/sc202cs.json`
uses a milder matrix (40% of Espressif's 5000 K one) and a little more saturation.

After `idf.py build`, send it with:

```powershell
python scripts/ota.py
```

`OTA_TOKEN` lives in `secrets.h` (without it `/ota` is off). The flash has two app slots: a new
build that does not get online within 2 minutes restarts, and the bootloader goes back to the old one.
The version is the short commit (`-dirty` with uncommitted changes), the same in local and GitHub builds.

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
