# Board 3 – ESPHome climate display (1-USB CYD, ST7789V, touch, DHT11)

ESPHome firmware (`cyd-climate`) for a single-USB CYD with a DHT11 temperature/humidity sensor. It talks to Home Assistant over the encrypted ESPHome native API.

## Hardware

* Panel labelled **TPM408-2.8**: driven as **ST7789V**, **RGB** colour order, **inversion ON**, landscape 320x240 (`rotation: 90`). The TFT has no MISO wired, so the controller ID cannot be read (`tools/cyd_probe` was used to check).
* TFT SPI CLK 14 / MOSI 13 / MISO 12 / CS 15 / DC 2, backlight GPIO 21 (dimmable LEDC light).
* Touch XPT2046 on CLK 25 / MOSI 32 / MISO 39 / CS 33. **IRQ 36 is not used** — it has no pull-up and missed taps, so touch is polled every 50 ms.
* **DHT11 on GPIO 27** (DHT22 was tried first and did not decode).

## Screen

* Main page: "Climate", Wi-Fi/HA status, large temperature and RH, a Hist button. Tap anywhere to open history.
* History page: temperature and humidity graphs; tap the left of the bottom bar to switch 1h/24h, anywhere else to go back.
* Colours inverted? Use the **Invert Display** switch in Home Assistant.

## Build / flash

```bash
cp secrets.yaml.example secrets.yaml   # fill in; git-ignored
esphome compile cyd-climate.yaml
python -m esptool --port COM3 write-flash 0x0 .esphome/build/cyd-climate/build/firmware.factory.bin
# later updates: esphome run cyd-climate.yaml (OTA)
```

## Home Assistant entities (device "CYD Climate")

* `sensor.cyd_climate_temperature`, `sensor.cyd_climate_humidity`
* `light.cyd_climate_display_backlight`
* `switch.cyd_climate_invert_display`

DHT11 resolution is about 1 °C / 1 % RH.
