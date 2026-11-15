# Tools

* `mon.py` – minimal serial monitor: `python mon.py <seconds> [port] [--noreset]` (pulses RTS to reset the board unless `--noreset`). Stop any bridge first.
* `cyd_probe/` – Arduino sketch that tries to read the LCD controller ID on several CYD pin sets and scans GPIOs for a DHT11/DHT22 (used to identify board 3). Needs the `DHT sensor library`.
* `host_probe.sh` – Linux host survey used for board 4: groups/dialout, serial devices, ftmon install and paths, sensors/hwmon, Python venv support.
