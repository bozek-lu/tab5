# Third-party code

## M5MusicTab5

https://github.com/Fangbrbr/M5MusicTab5 (commit 79e752b, 2026-11-14), MIT License,
Copyright (c) 2026 Fangbrbr. Full licence text: `firmware/components/usb_midi_host/LICENSE-M5MusicTab5`.

| Here | From | Changes |
| --- | --- | --- |
| `firmware/components/usb_midi_host/` | `components/service_usb_host/service_usb_host.c` | MIDI only (HID removed), MIDI OUT endpoint and send API, callback API, own client task, unplug handling. Copied from `bozek-lu/piano-tutor`. |

Fonts and their licences are in `firmware/main/fonts/`.
