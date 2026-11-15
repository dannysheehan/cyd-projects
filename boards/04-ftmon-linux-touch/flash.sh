#!/bin/bash
# usage: flash.sh <dir-with-bins> [port]
# Expects cyd_ftmon.ino.bootloader.bin, cyd_ftmon.ino.partitions.bin, boot_app0.bin, cyd_ftmon.ino.bin
# (rename the arduino-cli exported files to these names). Stop the bridge service first.
set -e
cd "${1:-$HOME/cyd-ftmon/fw4}"
PORT="${2:-/dev/ttyUSB0}"
PY="${PYTHON:-$HOME/cyd-ftmon/venv/bin/python}"
"$PY" -m esptool --chip esp32 --port "$PORT" -b 921600 write-flash -z \
  0x1000 cyd_ftmon.ino.bootloader.bin 0x8000 cyd_ftmon.ino.partitions.bin 0xe000 boot_app0.bin 0x10000 cyd_ftmon.ino.bin
