#!/bin/bash
set +e
echo "== groups"; id -nG
sudo -n usermod -aG dialout "$USER" && echo "added dialout"
ls -l /dev/ttyUSB0
echo "== dmesg"; sudo -n dmesg | grep -iE 'ch34|ttyUSB' | tail -5
echo "== ftmon"; ls -l ~/.local/bin/ftmon* 2>&1; command -v ftmon; ls ~/.local/share/uv/tools 2>/dev/null; pipx list 2>/dev/null | head
F=$(command -v ftmon || ls ~/.local/bin/ftmon 2>/dev/null); echo "F=$F"
[ -n "$F" ] && { $F version; $F status --json; $F paths; $F incidents --json | head -c 1500; echo; }
pgrep -af ftmon | head
systemctl --user list-units --all 2>/dev/null | grep -i ftmon; systemctl list-units --all | grep -i ftmon
echo "== sensors"; command -v sensors; sensors -j 2>&1 | head -60
for z in /sys/class/thermal/thermal_zone*; do echo "$z $(cat $z/type) $(cat $z/temp)"; done
ls /sys/class/hwmon/; for h in /sys/class/hwmon/hwmon*; do echo "$h $(cat $h/name)"; done
command -v nvidia-smi
echo "== python"; python3 --version; python3 -c "import venv,ensurepip;print('venv ok')" 2>&1; dpkg -l python3-venv python3.14-venv 2>/dev/null | tail -2
echo "== os"; lsb_release -ds; uname -r; nproc; free -m | head -2; df -h / | tail -1
loginctl show-user "$USER" -p Linger
