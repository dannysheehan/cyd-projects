# Board 2 – ftmon status display for Windows (1-USB CYD, ILI9341, no touch)

Shows [ftmon](https://github.com/dannysheehan/ftmon) status for the PC it is plugged into, over USB serial.

## Screen

* Header: `ftmon`, status pill (OK / STALE / NO DATA), date and time from the PC.
* Banner: red/amber "N ALERTS" with the top two incident titles, or green "All clear".
* Tiles with green/amber/red bars: **CPU** (with load), **MEMORY**, **DISK C:**, **GPU TEMP** (with utilisation).
* Footer: top process by CPU and "CPU temp n/a" (Windows has no CPU temperature without LibreHardwareMonitor).
* "Waiting for ftmon..." if no update for 15 s.

BOOT button: tap = invert colours, hold > 1.2 s = rotate 180° (saved).

## Hardware

* 1-USB CYD (ESP32-2432S028 style), **ILI9341** → `ILI9341_2_DRIVER`, no inversion, backlight GPIO 21.
* Boot log prints `PANELID ...`; this board answered RDDST (`09=80630000`) with an all-zero RDDID, consistent with ILI9341.

## Build / flash

```bash
arduino-cli compile --fqbn esp32:esp32:esp32 \
  --build-property "compiler.cpp.extra_flags=-DCYD_BOARD2" --build-property "compiler.c.extra_flags=-DCYD_BOARD2" \
  --build-path build_board2 --export-binaries cyd_ftmon
```

Then flash bootloader / partitions / boot_app0 / app with esptool (top-level README).

## Bridge (`ftmon_cyd_bridge.py`)

Requirements: Python 3.12, `pip install --user pyserial`, ftmon installed (`ftmon` on PATH or `%USERPROFILE%\.local\bin\ftmon.exe`), optional `nvidia-smi`.

```powershell
python ftmon_cyd_bridge.py --once      # print one payload
pythonw ftmon_cyd_bridge.py            # run in the background (log: bridge.log next to the script)
```

* Scans COM ports with DTR/RTS low and locks onto the one that answers `ACK`/`HB` (set `CYD_PORT=COM3` to restrict it).
* Single instance (named mutex `Local\ftmon_cyd_bridge`).
* Reads ftmon's DB read-only; never writes to ftmon.

### Start at logon (no admin)

Create a shortcut in the Startup folder (`shell:startup`):

```powershell
$pyw = (Get-Command pythonw).Source
$lnk = "$env:APPDATA\Microsoft\Windows\Start Menu\Programs\Startup\ftmon CYD bridge.lnk"
$s = (New-Object -ComObject WScript.Shell).CreateShortcut($lnk)
$s.TargetPath = $pyw; $s.Arguments = '"C:\path\to\ftmon_cyd_bridge.py"'; $s.WorkingDirectory = 'C:\path\to'; $s.Save()
```

Stop it:

```powershell
Get-CimInstance Win32_Process -Filter "Name='pythonw.exe'" | ? CommandLine -match 'ftmon_cyd_bridge' | % { Stop-Process -Id $_.ProcessId }
```

Only one program can hold the COM port: stop the bridge before flashing or opening a serial monitor.
