# Board 4 – ftmon status display for Linux (1-USB CYD with touch)

Shows [ftmon](https://github.com/dannysheehan/ftmon) status for the Linux host it is plugged into, over USB serial, with three touch pages.

## Pages (tap anywhere to go to the next one)

1. **Overview** – header (host, ftmon OK/STALE pill, page dots, time), alert banner (red "N CRITICAL" + top title, amber warnings, green "All clear"), and six tiles with bars: CPU %, **CPU temp**, memory %, disk `/`, load (1m, with 5m/15m), swap %.
2. **Top processes** – top 6 by CPU with RSS MB; uptime, per-core temperatures, fan rpm, GPU (if `nvidia-smi`), RAM used/total, ftmon state.
3. **Alerts** – up to 6 open incidents with CRIT/WARN tag, title and age; acked count.

Touch is polled (no IRQ), debounced (2 samples, 350 ms lockout); each tap is logged as `TOUCH x= y= z= -> page n` and counted in the `HB ... taps=` heartbeat.
BOOT button: tap = invert colours, hold > 1.2 s = rotate 180° (saved in NVS).

## Hardware

* 1-USB CYD, XPT2046 touch on CLK 25 / MOSI 32 / MISO 39 / CS 33.
* TFT MISO is not wired (PANELID reads all zeros with a pull-down), so the panel can't be identified. Default build is **ST7789, RGB, inversion ON** (same as board 3). If the picture is garbled, build with `-DCYD_BOARD4_ILI9341` instead.

## Build

```bash
arduino-cli compile --fqbn esp32:esp32:esp32 \
  --build-property "compiler.cpp.extra_flags=-DCYD_BOARD4" --build-property "compiler.c.extra_flags=-DCYD_BOARD4" \
  --build-path build_board4 --export-binaries cyd_ftmon_touch
```

Copy the four images to the host as `cyd_ftmon.ino.bootloader.bin`, `cyd_ftmon.ino.partitions.bin`, `boot_app0.bin`, `cyd_ftmon.ino.bin` in one folder and run `flash.sh <folder> [/dev/ttyUSB0]` (stop the bridge service first).

## Bridge + service

```bash
./install.sh     # copies the bridge to ~/cyd-ftmon, makes a venv (pyserial, psutil, esptool),
                 # adds you to dialout, installs/enables cyd-ftmon-bridge.service (system unit, runs as you)
```

* The unit is a **system** service with `User=` and `SupplementaryGroups=dialout`, so it works immediately after the group change (a lingering user manager would not pick up the new group until it restarts). It starts at boot and restarts on failure.
* Data: ftmon SQLite read-only (`~/.local/share/ftmon/ftmon.db`), `ftmon status --json` every 30 s, psutil for CPU/mem/swap/processes/temperatures/fans, `nvidia-smi` if present.
* Ports: scans `/dev/ttyUSB*` and `/dev/ttyACM*` (or `CYD_PORT=/dev/ttyUSB0`), DTR/RTS low, keeps only a port that answers `ACK`/`HB`. On Linux opening the tty resets the ESP32 once, so the probe waits 8 s.

```bash
systemctl status cyd-ftmon-bridge
tail -f ~/cyd-ftmon/bridge.log
sudo systemctl stop|start|restart cyd-ftmon-bridge
~/cyd-ftmon/venv/bin/python ~/cyd-ftmon/ftmon_cyd_bridge_linux.py --once
```
