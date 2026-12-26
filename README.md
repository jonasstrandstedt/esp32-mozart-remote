# Beomote

A small touch remote for B&O Mozart products such as the Beoconnect Core, on a Waveshare ESP32-C6-Touch-LCD-1.47.
It talks straight to the product, here called the Core (Mozart API), so BeoNet doesn't need to be running.

- **Player page (the first one shown):** source, title, artist, progress, play/pause and next. Long
  titles scroll by. The moving bars are only decoration; the Core doesn't send sound data.
- **Swipe right:** a page with large previous, play/pause and next buttons.
- **Volume:** drag up or down anywhere on those two pages, also on the buttons. It moves relative to your
  finger, so a touch never jumps to a loud level. The level is only shown while you
  drag. If the Core is muted, the player says so, and changing the volume unmutes it.
- **Swipe left:** the Core's four presets.
- **Hold a finger on the song** (or on the searching screen) to choose another device.
- One swipe turns one page, however far or fast.
- **Portrait or landscape:** the picture turns with the remote; lying flat keeps the last one. If it
  turns the wrong way, swap or negate `ACCEL_RIGHT` / `ACCEL_UP` in `main/board.c`.
- After a minute the screen dims, and after two it goes dark, unless music is playing. Lifting the remote brightens it. A touch
  while dimmed works as usual; in the dark it only wakes the screen.
- Woken from the dark with nothing playing, it shows the presets, ready for an easy start. The player
  comes back when music plays.
- In the dark with nothing playing, a faint animation shows every other minute.

## Setup

With no Wi-Fi saved, the remote opens its own network and shows a QR code. Scan it with a phone and
choose your Wi-Fi (2.4 GHz). To change Wi-Fi later, hold BOOT for 3 seconds while it is running.

Products are found with mDNS (`_beocore._tcp`). If there are several, the remote asks which one to
control the first time and remembers it by host name, so a new IP address is fine.
The remote and the Core must be on the same network.

## Build and flash

ESP-IDF 5.5, installed with Python 3.13 (Arch's own Python is newer, so put 3.13 first in PATH).
Your user must be in the `uucp` group. Keep the build folder outside Dropbox:

    export PATH="$(dirname $(uv python find 3.13)):$PATH"
    . ~/esp/esp-idf/export.sh
    idf.py -B ~/.cache/beomote/build -p /dev/ttyACM0 flash monitor

## Preview on a PC

`tools/preview` draws the screens and checks the touch actions without hardware:

    cmake -S tools/preview -B /tmp/beomote-preview && cmake --build /tmp/beomote-preview -j
    mkdir -p /tmp/beomote-shots && cd tools/preview && /tmp/beomote-preview/preview /tmp/beomote-shots events.txt presets.json

## Code

| File | What |
|---|---|
| `main/core.c` | Finding the Core, notifications (WebSocket), commands (HTTP) |
| `main/player.c` | Reads the Core's JSON into `player_t` |
| `main/ui.c` | The screens (LVGL) |
| `main/wifi.c`, `main/portal.c` | Joining Wi-Fi; the setup page |
| `main/history.c` | The latest connection problems, kept in flash and logged at start |
| `main/board.c` | Pins, display, touch, accelerometer, backlight |
| `components/esp_lcd_jd9853` | Waveshare's display driver (Apache-2.0) |

The text font is Montserrat (OFL), converted with `lv_font_conv` to include å, ä, ö and other
Latin letters.
