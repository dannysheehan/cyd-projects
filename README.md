# CYD projects

Firmware and host tools for four "Cheap Yellow Display" boards (ESP32-2432S028-style ESP32 dev boards with a 2.8" 320x240 SPI TFT). Each board does a different job:

| # | Folder | What it does | Panel / driver | Touch | Link to host |
|---|--------|--------------|----------------|-------|--------------|
| 1 | [`boards/01-ha-remote`](boards/01-ha-remote) | Home Assistant remote: live sensor cards + toggle buttons for lights/switches/scenes | ST7789, 2-USB board (USB-C + micro-USB) | XPT2046 | Wi-Fi, HA REST API |
| 2 | [`boards/02-ftmon-windows`](boards/02-ftmon-windows) | [ftmon](https://github.com/dannysheehan/ftmon) status display for a Windows PC (CPU, memory, disk, GPU temp, incidents) | ILI9341 (`ILI9341_2_DRIVER`), 1-USB board | none | USB serial, Python bridge |
| 3 | [`boards/03-esphome-climate`](boards/03-esphome-climate) | ESPHome climate display (DHT11 temperature/humidity + history graphs) | ST7789V (TPM408-2.8 panel) | XPT2046 (polled) | Wi-Fi, ESPHome native API |
| 4 | [`boards/04-ftmon-linux-touch`](boards/04-ftmon-linux-touch) | ftmon status display for a Linux host, 3 pages, tap to cycle (overview / top processes / alerts) | ST7789 (default; ILI9341 build available) | XPT2046 (polled) | USB serial, Python bridge + systemd |

All boards are ESP32-D0WD-V3, 4 MB flash, CH340 USB-serial.

## Repository layout

```
boards/01-ha-remote/          Arduino sketch + secrets.h.example
boards/02-ftmon-windows/      Arduino sketch + Windows bridge (ftmon_cyd_bridge.py)
boards/03-esphome-climate/    ESPHome YAML + secrets.yaml.example
boards/04-ftmon-linux-touch/  Arduino sketch + Linux bridge, systemd unit, install.sh, flash.sh
tft_espi/                     TFT_eSPI User_Setup.h selector + cyd_setups/*.h (one per board)
tools/                        mon.py (serial monitor), cyd_probe (LCD-ID / DHT pin probe), host_probe.sh
```

## Hardware notes

Common CYD pins (all four boards):

| Function | Pins |
|----------|------|
| TFT SPI (HSPI) | SCLK 14, MOSI 13, MISO 12, CS 15, DC 2, RST tied to EN (-1) |
| Backlight | GPIO 21 (active high). Some variants use GPIO 27; the ftmon firmwares drive both high |
| Touch XPT2046 (separate SPI, VSPI) | CLK 25, MOSI 32, MISO 39, CS 33, IRQ 36 |
| BOOT button | GPIO 0 (used by the ftmon firmwares: tap = invert colours, hold > 1.2 s = rotate 180°, saved in NVS) |

Panel / colour quirks we hit:

* **"Almost all white" screen** = wrong driver or wrong inversion. The 2-USB board (1) needs the ST7789 driver, BGR order, with inversion toggled at runtime (tap the colour test on boot; saved in NVS).
* **Board 2** answers the ILI9341 status read, but its RDDID is all zeros and `0xD3` reads 0xFF in 4-wire SPI; `ILI9341_2_DRIVER`, no inversion, is correct.
* **Boards 3 and 4** have no TFT MISO wired, so the controller ID cannot be read (all 0x00 with a pull-down, 0xFF with a pull-up). Board 3 (TPM408-2.8) is ST7789V, **RGB** order, **inversion ON**, landscape. Board 4 uses the same default, with BOOT-button inversion/rotation as a fallback and an ILI9341 setup ready if the picture is garbled.
* **Touch IRQ (GPIO 36)** has no internal pull-up and missed taps on board 3, so boards 3 and 4 poll the XPT2046 instead (any-tap page change, 2-sample debounce, 350 ms lockout).
* The ftmon firmwares bit-bang `RDDID (0x04)`, `0xD3` and `RDDST (0x09)` before TFT init and log `PANELID ... guess=...` over serial, and show colour bands + driver name for ~4-5 s at boot so you can verify colours.

## Toolchain

* **arduino-cli** with **ESP32 Arduino core 2.0.17** (`esp32:esp32:esp32`). 2.0.17 is pinned because **TFT_eSPI 2.5.43** (the latest release) does not build/run correctly on ESP32 core 3.x (the 3.x SPI/HAL changes break TFT_eSPI's direct register access), so we stay on the last 2.x core.
* Libraries: TFT_eSPI 2.5.43, XPT2046_Touchscreen, ArduinoJson 7.x.
* ESPHome (board 3 only).

### TFT_eSPI setup selector

TFT_eSPI is configured at compile time. Instead of editing `User_Setup.h` per board:

1. Copy `tft_espi/User_Setup.h` over `<Arduino>/libraries/TFT_eSPI/User_Setup.h` (keep a copy of the original).
2. Copy `tft_espi/cyd_setups/` to `<Arduino>/libraries/TFT_eSPI/cyd_setups/`.
3. Pick the board with a `-D` define on **both** the C and C++ compile:

| Define | Setup file | Board |
|--------|-----------|-------|
| *(none)* | `board1_st7789_2usb.h` | 1 – HA remote |
| `CYD_BOARD2` | `board2_ili9341_1usb.h` | 2 – ftmon Windows |
| `CYD_BOARD4` | `board4_st7789_1usb_touch.h` | 4 – ftmon Linux (default) |
| `CYD_BOARD4_ILI9341` | `board4_ili9341_1usb_touch.h` | 4 – fallback if the ST7789 picture is garbled |

### Build

```bash
arduino-cli core install esp32:esp32@2.0.17
arduino-cli lib install "TFT_eSPI@2.5.43" XPT2046_Touchscreen ArduinoJson

# board 1 (needs boards/01-ha-remote/cyd_ha_remote/secrets.h)
arduino-cli compile --fqbn esp32:esp32:esp32 --build-path build_board1 --export-binaries boards/01-ha-remote/cyd_ha_remote

# board 2
arduino-cli compile --fqbn esp32:esp32:esp32 \
  --build-property "compiler.cpp.extra_flags=-DCYD_BOARD2" --build-property "compiler.c.extra_flags=-DCYD_BOARD2" \
  --build-path build_board2 --export-binaries boards/02-ftmon-windows/cyd_ftmon

# board 4
arduino-cli compile --fqbn esp32:esp32:esp32 \
  --build-property "compiler.cpp.extra_flags=-DCYD_BOARD4" --build-property "compiler.c.extra_flags=-DCYD_BOARD4" \
  --build-path build_board4 --export-binaries boards/04-ftmon-linux-touch/cyd_ftmon_touch
```

Use a separate `--build-path` per board so cached TFT_eSPI objects from one setup are not reused for another.

### Flash (esptool ≥ 5)

`--export-binaries` writes `<sketch>/build/esp32.esp32.esp32/`. `boot_app0.bin` comes from the core: `~/.arduino15/packages/esp32/hardware/esp32/2.0.17/tools/partitions/boot_app0.bin`.

```bash
python -m esptool --chip esp32 --port COM3 -b 921600 write-flash -z \
  0x1000 <sketch>.ino.bootloader.bin 0x8000 <sketch>.ino.partitions.bin 0xe000 boot_app0.bin 0x10000 <sketch>.ino.bin
```

Back up a board first: `python -m esptool --port COM3 -b 921600 read-flash 0 0x400000 backup_4MB.bin` (backups are git-ignored).
Read chip/MAC: `python -m esptool --port COM3 chip-id`.

## ftmon display protocol (boards 2 and 4)

USB serial, 115200 8N1. The host bridge sends **one compact JSON object per line** every ~3 s, for example (board 4):

```json
{"t":"10:58","d":"Sun 15 Nov","h":"myhost","st":"ok","cpu":4.4,"ct":59.0,"mem":35.2,"sw":0.0,"nc":4,
 "dl":"/","dsk":4.0,"l1":0.13,"l5":0.25,"l15":0.26,"inc":1,"ncrit":1,"sev":3,"ack":0,
 "it":[[3,"ppbd.exe sustained RSS growth...","12m"]],"pr":[["firefox",0.8,609]],"up":"71d 19h",
 "x":["Cores 59 / 53 C   Fan 0 rpm","GPU: none","RAM 2.5/7.1 GB   ftmon ok"]}
```

Board 2 uses the same idea with `gt`/`gu` (GPU temp/util), `top`, `ld` and `it` as a list of strings.

The board replies:

* `ACK <n> ...` after every update it parsed,
* `HB up=<s> rx=<n> err=<n> ...` every 10 s,
* `ERR parse` / `ERR overflow` on bad input,
* `BOOT ...`, `PANELID ...`, `READY ...` at start-up, and `TOUCH ...` (board 4) / `BTN ...` on input.

Commands: `{"cmd":"invert"}`, `{"cmd":"flip"}`, `{"cmd":"info"}` (board 2), `{"cmd":"next"}` (board 4).

The bridges **scan** serial ports (COMx on Windows, `/dev/ttyUSB*`/`/dev/ttyACM*` on Linux), open each with **DTR and RTS held low** (so the CH340 auto-reset circuit is not triggered on Windows; on Linux opening the tty still pulses the reset once, so the bridge waits up to 8 s), send one update, and only keep a port that answers with `ACK`/`HB`. A port that stops answering is dropped and the scan repeats. This keeps them from writing to other CYDs (e.g. the ESPHome board) on the same machine. If no reply arrives for 15 s the display shows *Waiting for ftmon...*.

### Metric sources

Everything is **read-only**: the bridges never modify ftmon config, monitors or its database and never acknowledge incidents.

| Metric | Windows bridge (board 2) | Linux bridge (board 4) |
|--------|-------------------------|------------------------|
| CPU %, memory % | Windows API (`GetSystemTimes`, `GlobalMemoryStatusEx`), falls back to ftmon `load/system` | psutil |
| Disk % | ftmon `disk` monitor (system drive) | ftmon `disk` monitor `/` (psutil fallback) |
| Load | ftmon `load1` | ftmon `load1/5/15` (`os.getloadavg` fallback) |
| Top process | ftmon `hog` monitor | psutil (top 6 by CPU, RSS) |
| CPU temperature | not available on Windows without LibreHardwareMonitor | psutil `coretemp`/`k10temp` (thermal_zone fallback), plus fans |
| GPU | `nvidia-smi` | `nvidia-smi` if present |
| Incidents | ftmon SQLite `incidents` (open/acked) + latest `notifications.body` as title | same |
| ftmon health | `ftmon status --json` every 30 s + age of the newest sample | same |

ftmon's SQLite DB is opened with `file:...?mode=ro`. Locations: Windows `%LOCALAPPDATA%\ftmon\ftmon\ftmon.db`, Linux `~/.local/share/ftmon/ftmon.db` (see `ftmon paths`).

## Home Assistant (boards 1 and 3)

* Board 1 polls `GET /api/states/<entity>` and calls `POST /api/services/<domain>/<service>` with a long-lived access token (`Authorization: Bearer ...` from `secrets.h`). Home Assistant is found via mDNS (`homeassistant.local`) with a fallback IP. Edit the `btns[]` table and the `E_TEMP`/`E_HUM`/`E_DOOR` sensor IDs in the sketch to match your own entities (any `switch.*`, `light.*` or `scene.*`, and any numeric `sensor.*`).
* Board 3 is an ESPHome device; HA adopts it through the ESPHome integration and gets temperature, humidity, a display-backlight light and an invert-display switch.

## Secrets

Nothing secret is committed. Copy `secrets.h.example` → `secrets.h` (board 1) and `secrets.yaml.example` → `secrets.yaml` (board 3); both are git-ignored, as are firmware images and flash backups.

## License

MIT, see [LICENSE](LICENSE).

## AI-assisted maintenance

The maintainer uses AI tools to help maintain this project, including its
documentation. The maintainer decides which changes to merge and remains
responsible for the project.
