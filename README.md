# esp32-mozart-remote

A small touch remote for Bang & Olufsen speakers and streamers, running on a cheap ESP32 board with a
1.47" screen. It shows what is playing and controls playback, volume and presets. It talks directly
to the product over your own network: no cloud, no account and no server.

![The remote on top of a Beosound A5, showing the song that is playing](docs/remote.jpg)

| Playing | Left alone while music plays |
|---|---|
| ![Song, artist and progress next to large play and next buttons](docs/playing-landscape.png) | ![The song's title passing by in very large letters](docs/screensaver.png) |

This is a hobby project, not made or endorsed by Bang & Olufsen.

## What you need

**The board:** [Waveshare ESP32-C6-Touch-LCD-1.47](https://www.waveshare.com/esp32-c6-touch-lcd-1.47.htm).
It must be the *Touch* version; the ESP32-C6-LCD-1.47 has no touch panel and won't work.

**A B&O product on the Mozart platform**, which B&O introduced in 2020:

| Product | Status |
|---|---|
| Beoconnect Core | Tested |
| Beosound A5 | Tested |
| Beosound 2 (3rd gen), Beosound A9 (5th gen), Beosound Balance, Beosound Emerge, Beosound Level, Beosound Theatre, Beolab 8, Beolab 28 | Same platform, so they should work, but not tested |

Older products (ASE platform, about 2014-2020) use another API and don't work.

**A 2.4 GHz Wi-Fi network** that the product is also on, and **a USB-C cable** for installing and power.

## Getting started

### 1. Install the tools

You need [ESP-IDF](https://docs.espressif.com/projects/esp-idf/en/v5.5.5/esp32c6/get-started/) 5.5.
Only Linux has been tried; the steps for macOS and Windows follow Espressif's instructions. Neither
ESP-IDF nor this project may be in a folder with spaces in its path.

**Linux and macOS**

On a Mac, first run `brew install cmake ninja dfu-util` ([Homebrew](https://brew.sh)). Then on both:

    git clone -b v5.5.5 --recursive https://github.com/espressif/esp-idf.git ~/esp/esp-idf
    ~/esp/esp-idf/install.sh esp32c6

ESP-IDF 5.5 doesn't work with Python 3.14. If that is what your system has (Arch, for example), put
an older one first in PATH, both when installing and before every build. With
[uv](https://docs.astral.sh/uv/):

    uv python install 3.13
    export PATH="$(dirname $(uv python find 3.13)):$PATH"

On Linux your user must be allowed to use the serial port: join the group `uucp` (Arch) or `dialout`
(Debian, Ubuntu), then log out and in again.

**Windows**

Run Espressif's [ESP-IDF Tools Installer](https://dl.espressif.com/dl/esp-idf/) and choose version 5.5.
It brings its own Python and Git. Keep this project in a short path such as `C:\esp32-mozart-remote`,
as long paths can break the build.

### 2. Download, build and install

Download the project:

    git clone https://github.com/jonasstrandstedt/esp32-mozart-remote.git

Connect the board with USB. On Linux and macOS, open a terminal in the project folder and run:

    . ~/esp/esp-idf/export.sh
    idf.py -p PORT flash

On Windows, open "ESP-IDF Command Prompt" from the Start menu, go to the project folder and run only
the second line. Replace `PORT` with the board's port:

| System | Port | How to find it |
|---|---|---|
| Linux | `/dev/ttyACM0` | `ls /dev/ttyACM*` |
| macOS | `/dev/cu.usbmodem` and a number | `ls /dev/cu.usbmodem*` |
| Windows | `COM3` or another number | Device Manager, under "Ports (COM & LPT)" |

This replaces whatever is on the board. If the board isn't found, hold BOOT while plugging it in.
Later updates can use `app-flash` instead of `flash`. Both keep the Wi-Fi and other choices.
If the project is in a synced folder such as Dropbox, keep the build elsewhere with
`-B ~/.cache/esp32-mozart-remote/build`.

### 3. Connect it to your Wi-Fi

The remote shows a QR code. Scan it with a phone to join the remote's own network, and choose your
Wi-Fi on the page that opens (or open 192.168.4.1).

### 4. Choose a product

With a single product on the network the remote just uses it. With several it asks once and remembers.

## Using it

There are three pages. One swipe turns one page, however far or fast. Held upright (portrait) they lie
side by side; held sideways (landscape) they lie above each other, so you swipe up and down.

| Left / top | Middle (shown first) | Right / bottom |
|---|---|---|
| ![Large previous, play and next buttons next to a volume bar](docs/controls.png) | ![Song, artist, moving bars, and play and next buttons](docs/playing.png) | ![Four presets](docs/presets.png) |
| Large buttons and the volume | The song, play/pause and next | The product's four presets |

- **Volume:** drag along the long side of the screen: up and down in portrait, right (louder) and left
  in landscape. It works on every page, also on the buttons. It moves relative to your finger, so a
  touch never jumps to a loud level. If the product is muted, the middle page says so, and changing
  the volume unmutes it.
- **Change product or accent color, or turn cover art off:** hold a finger on the song for a second. Tap
  the current product (the one with a dot) to close the list.

  ![Two products to choose from, above six accent colors and a button for cover art](docs/devices.png)

- **Play on more products:** hold a finger on the play button for a second, and tap Link. If the music
  is paused, it starts. With several products, swipe to the next one; the large dot is the one you
  see, and linked ones have the accent color. While products are linked, the middle page shows "+" and
  the other product's name instead of the source.

  ![A linked product with a large Unlink button, a Done button and its volume](docs/linking.png)

- **Volume of linked products:** dragging on the three normal pages turns them all up or down by the
  same number of steps. Dragging on a product's own Link page changes only that one. When the product
  you control plays along with another, pause and volume change only the one you control.

- **Portrait or landscape:** the picture turns with the remote; lying flat keeps the last one.
- **Screen off and on:** press the BOOT button. It then stays dark, also when music plays or the remote
  is moved, until you press BOOT again or touch the screen.
- **Turn off completely:** hold BOOT for a second. The RST button turns it on again. While off it
  can't be found over USB either, so press RST before installing a new version.
- **Change Wi-Fi:** hold BOOT for 5 seconds. The old network is kept until you save a new one; press
  BOOT to cancel.

When nobody uses it, the screen dims after a minute. After two minutes:

- **While music plays** the cover, title and artist stand still for ten seconds, then the song passes by
  once in very large letters, to be read from across the room (easiest in landscape), and so on. A new
  song starts with its cover alone, which then glides aside for the title and artist. Lift or touch the
  remote to get the controls back.
- **With nothing playing** the screen is black. Moving the remote shows a faint "Some music?" for ten
  seconds, and a touch opens the presets. The middle page comes back when music starts.

The product only sends an address for the cover, so the remote fetches it from the music service on the
internet. This is the only thing it uses the internet for, and only for the screensaver. Turn "Cover
art" off in the same list as the accent colors if you don't want that. Songs without a cover show larger
text instead.

The touch that wakes the remote does nothing else. The times and light levels are at the top of
`main/main.c`, and those of the screensaver at the top of `main/ui.c`.

In the dark the screen sleeps too, Wi-Fi naps between messages and the processor slows down. The
remote stays connected, so music started elsewhere still wakes it.

With several access points, it moves to a clearly stronger one by itself when the signal is weak and
nobody is using it.

The moving bars are only decoration, as the product doesn't send any sound data.

## If something doesn't work

- **"Searching…" doesn't go away:** check that the product is on and on the same network as the
  remote. Guest networks and "client isolation" keep them apart. The remote uses mDNS
  (`_beocore._tcp`), HTTP on port 80 and WebSocket on port 9339.
- **It loses the connection:** the latest problems are kept on the remote and written to its log at
  every start, with cause and signal strength: `idf.py -p PORT monitor`.
- **The picture turns the wrong way:** swap or negate `ACCEL_RIGHT` / `ACCEL_UP` in `main/board.c`.

## Preview on a PC

`tools/preview` draws the screens and checks the touch actions without hardware. It uses
libraries that the first build of the remote downloads, so do that first, and run this in a terminal
where ESP-IDF is set up. On Linux and macOS, with a C compiler installed:

    cmake -S tools/preview -B /tmp/esp32-mozart-remote-preview && cmake --build /tmp/esp32-mozart-remote-preview -j
    mkdir -p /tmp/esp32-mozart-remote-shots && cd tools/preview && /tmp/esp32-mozart-remote-preview/preview /tmp/esp32-mozart-remote-shots events.txt presets.json

On Windows (not tried), with Visual Studio's C++ tools installed:

    cmake -S tools\preview -B %TEMP%\esp32-mozart-remote-preview
    cmake --build %TEMP%\esp32-mozart-remote-preview --config Release
    mkdir %TEMP%\esp32-mozart-remote-shots
    cd tools\preview
    %TEMP%\esp32-mozart-remote-preview\Release\preview.exe %TEMP%\esp32-mozart-remote-shots events.txt presets.json

The pictures of the screens in `docs` come from it, with another song in `events.txt`.

## Code

| File | What |
|---|---|
| `main/core.c` | Finding the product, notifications (WebSocket), commands (HTTP) |
| `main/player.c` | Reads the product's JSON into `player_t` |
| `main/ui.c` | The screens (LVGL) |
| `main/cover.c`, `main/picture.c` | Fetching covers; reading JPEGs |
| `main/wifi.c`, `main/portal.c` | Joining Wi-Fi; the setup page |
| `main/history.c` | The latest connection problems, kept in flash and logged at start |
| `main/board.c` | Pins, display, touch, accelerometer, backlight |
| `components/esp_lcd_jd9853` | Waveshare's display driver (Apache-2.0) |

## License

[MIT](LICENSE), except for two parts made by others:

- `components/esp_lcd_jd9853`, the display driver from Waveshare's demo: [Apache License 2.0](components/esp_lcd_jd9853/LICENSE).
- `main/fonts`, converted from Montserrat with `lv_font_conv` to include å, ä, ö and other Latin
  letters: [SIL Open Font License 1.1](main/fonts/OFL.txt).
