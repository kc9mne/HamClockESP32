# ShackClock

A greyline world clock and ham-radio dashboard for the **Elecrow CrowPanel Advanced 5" ESP32-P4**
(800x480 touch display), written with ESP-IDF and LVGL. It's an independent project inspired by
the idea of a shack clock; it isn't affiliated with, or derived from, any other clock software.

![The clock page: UTC and local time, greyline map with PSK, DX, POTA and ISS layers, band conditions, PSKReporter summary and space weather](docs/images/clock.jpg)

Swipe left and right between pages:

| Page | What it shows |
|---|---|
| **Clock** | UTC and local time, live day/night (greyline) map, sun position, your station, sunrise/sunset, moon phase, next pass of your tracked satellite. Map layers you can toggle: PSKReporter spots, DX cluster spots, POTA activators, satellites (the tracked one with ground track and footprint). Tap the map to set a DX point (it snaps to a nearby DX or POTA spot): short- and long-path great circles, bearings, distances and its sunrise/sunset. Panels for N0NBH band conditions (with an on-board estimate as fallback), PSKReporter summary and NOAA space weather. |
| **DX spots** | Latest DX cluster spots with country, distance and spotter. |
| **On the air** | POTA, SOTA, WWFF, IOTA and WWBOTA activators on the air now (last hour), or planned activations coming up, filterable by program, with distance to each reference. |
| **Satellites** | ~95 amateur satellites with their next pass over you; pick up to 12 for the map and one to track. |
| **Space weather** | Kp (3 days), solar flux (30 days), X-ray (6 h), solar wind and Bz (24 h). |
| **Band plan** | US band plan by mode, licence-class shading, tap a band for common frequencies by mode (checked against the selected class). |
| **Beacons** | Which NCDXF/IARU beacon is transmitting on each band right now. |
| **Contests** | Running and upcoming contests from the WA7BNM contest calendar. |
| **Radar** | NWS radar loop: nearest NEXRAD site, its regional mosaic, or the whole continental US. |
| **Settings** | Local time zone, 12- or 24-hour clock, km or miles, brightness, and dimming at night (after civil dusk at your grid). |

### More pages

| | |
|---|---|
| ![DX cluster spots page](docs/images/dx-spots.jpg) | ![NCDXF/IARU beacons page](docs/images/beacons.jpg) |
| **DX spots**: country, distance, spotter, comment | **Beacons**: who's on each beacon frequency right now |
| ![US band plan with Tech privileges selected](docs/images/bandplan.jpg) | ![Band popup checked against Tech privileges](docs/images/bandplan-popup.jpg) |
| **Band plan**: licence-class shading (Tech shown) | **Tap a band**: frequencies by mode, checked against your class |
| ![Contest calendar page](docs/images/contests.jpg) | |
| **Contests**: running now in green, then upcoming | |

Touch controls: tap the callsign to change call/grid, the Wi-Fi icon to pick a network, the
cloud/satellite icon to switch time source (NTP or GPS), and the PSK panel for its settings.

## Hardware

- Elecrow CrowPanel Advanced ESP32-P4 HMI display (ESP32-P4 rev 1.x, 32 MB PSRAM, 16 MB flash;
  Wi-Fi through the on-board ESP32-C6):
  - **5"** (800x480 RGB panel): the main, fully tested board.
  - **7" and 10.1"** (1024x600 MIPI-DSI panel, EK79007): one shared firmware with a full-screen
    layout, tested on the 10.1". The 7" uses the same pins in Elecrow's examples but hasn't been tried.
- Optional: a serial NMEA GPS module (e.g. u-blox NEO-6M/M8N or ATGM336H) on the **UART1**
  connector: board RX = IO48 to GPS TX, board TX = IO47 to GPS RX, 3.3 V, GND, 9600 baud.
  On the 5", set the DIP switch beside it to **1 (UART1)**; the 10.1" has no such switch. In GPS mode the clock and grid square come from
  the receiver, so the clock works without internet.

## Installing on a new board

No tools needed: open **https://kc9mne.github.io/HamClockESP32/** in Chrome, Edge or Firefox 151+ on a computer,
plug the board's UART USB-C port in, click the **Install** button for your screen size and pick the serial port (USB-SERIAL CH340;
Windows and macOS may need the CH340 driver). Say yes to erasing for a new board. After it
restarts, tap the Wi-Fi icon to join your network, tap the callsign to set yours and your grid,
and set the time zone on the Settings page. Later updates install over Wi-Fi from Settings.

The installer is `web/`, published to GitHub Pages by `.github/workflows/pages.yml` after each release, with the release's
images. It works with ESP32-P4 chips before revision v3.0, which is what these boards have.

## Building

1. Install [ESP-IDF v5.5.4](https://docs.espressif.com/projects/esp-idf/en/v5.5.4/esp32p4/get-started/).
2. Optionally create `main/secrets.h` from `main/secrets.example.h` with your Wi-Fi details
   (you can also pick a network on the touch screen; it's saved on the board).
3. Optionally set your callsign, grid and time zone defaults in `main/config.h` (also changeable
   on the touch screen).
4. Build and flash:

   ```bash
   . ~/esp/esp-idf-v5.5.4/export.sh
   idf.py set-target esp32p4
   idf.py build
   idf.py -p /dev/ttyUSB0 flash monitor
   ```

   That builds the 5" firmware. For the 7"/10.1" boards, build into its own folder with their
   settings on top:

   ```bash
   idf.py -B build-1024 -D SDKCONFIG=build-1024/sdkconfig \
     -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.1024" build
   idf.py -B build-1024 -D SDKCONFIG=build-1024/sdkconfig -p /dev/ttyUSB0 flash monitor
   ```

   Use the board's **UART** USB-C port. The project targets ESP32-P4 silicon revision v1.x
   (`CONFIG_ESP32P4_SELECTS_REV_LESS_V3`); change that in `sdkconfig.defaults.esp32p4` for v3 chips.

After changing `main/secrets.h`, touch `main/net.c` so the build notices.

## Updates over Wi-Fi

On the clock, **Settings > Firmware > Check for update** looks at this repository's latest
GitHub release, and offers **Install** if it is newer than the version running. The clock
downloads its board's image from the release (`shackclock.bin` for the 5",
`shackclock-1024x600.bin` for the 7"/10.1"), restarts into it, and keeps it once it has run for
a minute; if the new version crashes before then, the clock goes back to the previous one.
It also checks once a day on its own, but only installs when you tap Install. Wi-Fi settings,
callsign and preferences are kept.

To publish a release, push a version tag; the GitHub Actions workflow in
`.github/workflows/release.yml` builds the firmware and attaches it:

```bash
git tag v1.1.0
git push origin v1.1.0
```

Each release also has `shackclock-full.bin` (and `shackclock-full-1024x600.bin`), a complete image for flashing a **new** board with
esptool instead of the browser installer (`esptool.py --chip esp32p4 write_flash 0x0
shackclock-full.bin`). Don't use it on a board that's already set up: it clears the saved Wi-Fi
and settings. Forks can point the
clock at their own releases with `FW_REPO` in `main/config.h`.

## Generated data

These tables in `main/` are generated by scripts in `tools/` from public data:

| File | Script | Source |
|---|---|---|
| `map_data.c` | `gen_map.py` | Natural Earth 1:50m land and lakes (public domain) |
| `cty_data.c` | `gen_cty.py` | AD1C's cty.dat from country-files.com |
| `nexrad_data.c` | `gen_nexrad.py` | api.weather.gov radar station list |
| `icons.c` | `gen_icons.py` | drawn by the script |

## Data sources

NOAA SWPC (space weather), hamqsl.com / N0NBH (band conditions), PSKReporter MQTT feed
(mqtt.pskreporter.info), DX cluster nodes (dxc.ve7cc.net and fallbacks), api.pota.app, Spothole (spothole.app: POTA/SOTA/WWFF/IOTA/WWBOTA spots and alerts), AMSAT
(satellite elements, every 12 hours), WA7BNM contest calendar, NWS radar
(radar.weather.gov). Please be kind to these free services.

## Credits

ShackClock is by **KC9MNE** 🐯 and **KO7TER** 🦦. Their tiger and otter appear on the Settings page
(drawn by `tools/gen_icons.py`).

## License

MIT, see [LICENSE](LICENSE). The bundled Espressif components are Apache-2.0.
