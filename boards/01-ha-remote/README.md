# Board 1 – Home Assistant remote (2-USB CYD, ST7789)

Touch remote for Home Assistant: two cards at the top (a temperature/humidity sensor and a "last activity" sensor) and five buttons (switch / light / scene) that light up green when the entity is on.

## Hardware

* CYD with **two USB ports** (USB-C + micro-USB). Panel is **ST7789**, BGR order — the classic ILI9341 setup gives an almost-white screen on this board.
* TFT on HSPI (14/13/12/15/2), backlight GPIO 21, XPT2046 touch on 25/32/39/33 (IRQ 36), calibration `TS_MINX/MAXX/MINY/MAXY` in the sketch.
* Wi-Fi is **2.4 GHz only**.

## Setup

1. `cp cyd_ha_remote/secrets.h.example cyd_ha_remote/secrets.h` and fill in `WIFI_SSID`, `WIFI_PASS`, `HA_TOKEN` (HA profile → Security → Long-lived access tokens). `secrets.h` is git-ignored.
2. Edit the config block: `HA_MDNS_HOST` (default `homeassistant` → `homeassistant.local`), `HA_FALLBACK_IP` (example value, used if mDNS fails), the `btns[]` table (entity id, two label lines, kind, x/y/w/h) and `E_TEMP` / `E_HUM` / `E_DOOR`.
3. Install the TFT_eSPI selector from `../../tft_espi` and build **without** a board define (board 1 is the default):

```bash
arduino-cli compile --fqbn esp32:esp32:esp32 --build-path build_board1 --export-binaries cyd_ha_remote
```

4. Flash with esptool (see the top-level README).

## Colours

For 5 s after boot the screen shows RED / GREEN / BLUE / WHITE / BLACK bands. If they look like a photo negative, tap the screen; the inversion choice is saved in NVS (each tap extends the window).

## How it talks to HA

* `GET /api/states/<entity>` every ~4 s (round-robin), `POST /api/services/{switch|light}/toggle` or `scene/turn_on` on tap.
* Token sent as `Authorization: Bearer <token>`; it is never printed to serial.
