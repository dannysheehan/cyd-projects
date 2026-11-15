#!/bin/bash
# Install the Linux ftmon -> CYD bridge for the current user as a systemd system service.
# Run from this folder as the user who runs ftmon (needs passwordless or interactive sudo).
set -e
SRC="$(cd "$(dirname "$0")" && pwd)"
DEST="$HOME/cyd-ftmon"
mkdir -p "$DEST"
cp "$SRC/ftmon_cyd_bridge_linux.py" "$SRC/flash.sh" "$DEST/"
cp "$SRC/../../tools/mon.py" "$DEST/" 2>/dev/null || true
if [ ! -d "$DEST/venv" ]; then
  if command -v uv >/dev/null; then uv venv -q "$DEST/venv"; else python3 -m venv "$DEST/venv"; fi
fi
if command -v uv >/dev/null; then uv pip install -q --python "$DEST/venv/bin/python" pyserial psutil esptool
else "$DEST/venv/bin/pip" install -q pyserial psutil esptool; fi
sudo usermod -aG dialout "$USER"
sed -e "s|@USER@|$USER|g" -e "s|@HOME@|$HOME|g" -e "s|@UID@|$(id -u)|g" "$SRC/cyd-ftmon-bridge.service" \
  | sudo tee /etc/systemd/system/cyd-ftmon-bridge.service >/dev/null
sudo systemctl daemon-reload
sudo systemctl enable cyd-ftmon-bridge.service
sudo systemctl restart cyd-ftmon-bridge.service
sleep 20
systemctl is-active cyd-ftmon-bridge.service
tail -n 8 "$DEST/bridge.log" || true
