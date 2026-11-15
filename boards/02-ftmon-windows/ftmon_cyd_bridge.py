"""ftmon -> CYD USB-serial bridge (read-only).

Every few seconds: reads ftmon's SQLite store READ-ONLY (latest samples + open incidents),
`ftmon status --json` (every 30 s), live CPU/RAM from Windows APIs, GPU temp/util from
nvidia-smi, and sends one compact JSON line to the ftmon CYD display @ 115200.

Port discovery: scan COM ports, open each with DTR/RTS held low, send one update, and
keep only a port that replies with ACK or an HB heartbeat within a few seconds. Ports
that do not answer are closed and never written to again until the next scan. If no
display is found, rescan every ~10 s. If a locked port stops answering, drop it and
rescan — this avoids talking to a different board that later appears on the same COM
port (e.g. CH340).

Never writes to ftmon's DB/config, never acks incidents.

Run:   pythonw ftmon_cyd_bridge.py          (background)
       python  ftmon_cyd_bridge.py --once   (print one payload and exit)
Stop:  Stop-Process the pythonw running this script (see README.md)
"""
import ctypes, ctypes.wintypes as wt, json, logging, logging.handlers, os, shutil
import sqlite3, subprocess, sys, time

BAUD = 115200
INTERVAL = 3.0
PROBE_WAIT = 4.0
RESCAN_EVERY = 10.0
MISS_LIMIT = 3  # drop the port after this many updates with no ACK/HB
HERE = os.path.dirname(os.path.abspath(__file__))
DB = os.path.expandvars(r"%LOCALAPPDATA%\ftmon\ftmon\ftmon.db")
FTMON = shutil.which("ftmon") or os.path.expandvars(r"%USERPROFILE%\.local\bin\ftmon.exe")
NOWIN = 0x08000000  # CREATE_NO_WINDOW

log = logging.getLogger("bridge")
h = logging.handlers.RotatingFileHandler(os.path.join(HERE, "bridge.log"), maxBytes=512_000, backupCount=1)
h.setFormatter(logging.Formatter("%(asctime)s %(levelname)s %(message)s"))
log.addHandler(h); log.setLevel(logging.INFO)

# ---------- single instance ----------
def single_instance():
    k = ctypes.windll.kernel32
    k.CreateMutexW(None, False, "Local\\ftmon_cyd_bridge")
    if k.GetLastError() == 183:  # ERROR_ALREADY_EXISTS
        log.info("another bridge instance is running; exiting"); sys.exit(0)

# ---------- live Windows CPU / memory ----------
class FT(ctypes.Structure):
    _fields_ = [("lo", wt.DWORD), ("hi", wt.DWORD)]
def _ft(f): return (f.hi << 32) | f.lo
_prev = None
def cpu_live():
    global _prev
    i, k, u = FT(), FT(), FT()
    if not ctypes.windll.kernel32.GetSystemTimes(ctypes.byref(i), ctypes.byref(k), ctypes.byref(u)):
        return None
    cur = (_ft(i), _ft(k), _ft(u))
    if _prev is None:
        _prev = cur; return None
    di, dk, du = (cur[n] - _prev[n] for n in range(3)); _prev = cur
    tot = dk + du
    return round(100.0 * (tot - di) / tot, 1) if tot > 0 else None

class MEMSTAT(ctypes.Structure):
    _fields_ = [("dwLength", wt.DWORD), ("dwMemoryLoad", wt.DWORD), ("ullTotalPhys", ctypes.c_ulonglong),
                ("ullAvailPhys", ctypes.c_ulonglong), ("ullTotalPageFile", ctypes.c_ulonglong),
                ("ullAvailPageFile", ctypes.c_ulonglong), ("ullTotalVirtual", ctypes.c_ulonglong),
                ("ullAvailVirtual", ctypes.c_ulonglong), ("ullAvailExtendedVirtual", ctypes.c_ulonglong)]
def mem_live():
    m = MEMSTAT(); m.dwLength = ctypes.sizeof(m)
    if not ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(m)): return None
    return round(100.0 * (m.ullTotalPhys - m.ullAvailPhys) / m.ullTotalPhys, 1)

# ---------- GPU via nvidia-smi ----------
def gpu():
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=temperature.gpu,utilization.gpu", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=5, creationflags=NOWIN).stdout.strip().splitlines()[0]
        t, u = (float(x) for x in out.split(","))
        return t, u
    except Exception:
        return None, None

# ---------- ftmon status (CLI, every 30 s) ----------
_status = {"ts": 0, "val": None}
def ftmon_status():
    if time.time() - _status["ts"] < 30: return _status["val"]
    _status["ts"] = time.time()
    try:
        r = subprocess.run([FTMON, "status", "--json"], capture_output=True, text=True, timeout=15, creationflags=NOWIN)
        _status["val"] = json.loads(r.stdout)
    except Exception as e:
        log.warning("ftmon status failed: %s", e); _status["val"] = None
    return _status["val"]

# ---------- ftmon DB (read-only) ----------
def db_read():
    c = sqlite3.connect(f"file:{DB}?mode=ro", uri=True, timeout=3)
    try:
        def latest(mon, ent, metric):
            r = c.execute("""select x.value, x.ts from series s join samples x on x.series_id=s.id
                             where s.monitor=? and s.entity_id=? and s.metric=? order by x.ts desc limit 1""",
                          (mon, ent, metric)).fetchone()
            return r if r else (None, None)
        out = {}
        cpu, ts = latest("load", "system", "cpu_pct"); out["cpu"] = cpu; out["sample_ts"] = ts
        used, _ = latest("load", "system", "mem_used_bytes"); tot, _ = latest("load", "system", "mem_total_bytes")
        out["mem"] = round(100 * used / tot, 1) if used and tot else None
        out["ld"], _ = latest("load", "system", "load1")
        sysd = os.environ.get("SystemDrive", "C:") + "\\"
        rows = c.execute("""select s.entity_id, x.value from series s join samples x on x.series_id=s.id
                            where s.monitor='disk' and s.metric='used_pct'
                              and x.ts=(select max(ts) from samples where series_id=s.id)""").fetchall()
        d = dict(rows)
        if sysd in d: out["dl"], out["dsk"] = sysd.rstrip("\\"), d[sysd]
        elif d: k = max(d, key=d.get); out["dl"], out["dsk"] = k.rstrip("\\")[:5], d[k]
        r = c.execute("""select s.entity_id, x.value from series s join samples x on x.series_id=s.id
                         where s.monitor='hog' and s.metric='cpu_pct'
                           and x.ts=(select max(x2.ts) from samples x2 join series s2 on s2.id=x2.series_id
                                     where s2.monitor='hog' and s2.metric='cpu_pct')
                         order by x.value desc limit 1""").fetchone()
        if r and r[0].split(":")[0]:
            out["top"] = f"{r[0].split(':')[0][:24]} {r[1]:.0f}%"
        inc = c.execute("""select id, monitor, entity_id, state, severity from incidents
                           where state in ('open','acked') order by severity desc, last_change_ts desc""").fetchall()
        opn = [i for i in inc if i[3] == "open"]
        out["inc"] = len(opn); out["ack"] = len(inc) - len(opn)
        out["sev"] = max((i[4] for i in opn), default=0)
        titles = []
        for iid, mon, ent, _, sev in opn[:3]:
            n = c.execute("select body from notifications where incident_id=? order by id desc limit 1", (iid,)).fetchone()
            t = (n[0] if n and n[0] else f"{mon}: {ent.split(':')[0] or ent}").replace("\n", " ")
            t = ("! " if sev >= 3 else "") + t
            titles.append(t if len(t) <= 44 else t[:41].rstrip() + "...")
        out["it"] = titles
        return out
    finally:
        c.close()

def payload():
    p = {"t": time.strftime("%H:%M"), "d": time.strftime("%a %d %b")}
    try:
        f = db_read()
    except Exception as e:
        log.warning("db read failed: %s", e); f = {}
    st = ftmon_status()
    age = time.time() - f["sample_ts"] if f.get("sample_ts") else 1e9
    if st and st.get("status") == "ok" and age < 180: p["st"] = "ok"
    elif age < 180: p["st"] = "ok" if st is None else str(st.get("status", "?"))[:8]
    elif f: p["st"] = "stale"
    else: p["st"] = "down"
    lc, lm = cpu_live(), mem_live()
    p["cpu"] = lc if lc is not None else f.get("cpu")
    p["mem"] = lm if lm is not None else f.get("mem")
    for k in ("dsk", "dl", "ld", "top", "inc", "ack", "sev", "it"):
        if f.get(k) is not None: p[k] = f[k]
    if isinstance(p.get("ld"), float): p["ld"] = round(p["ld"], 2)
    gt, gu = gpu()
    if gt is not None: p["gt"], p["gu"] = gt, gu
    p["ctxt"] = "CPU temp n/a"
    return {k: v for k, v in p.items() if v is not None}

def encode_line():
    return (json.dumps(payload(), separators=(",", ":")) + "\n").encode()

def is_ftmon_reply(text):
    t = text.strip()
    return t.startswith("ACK") or t.startswith("HB")

# ---------- serial port scan ----------
def list_candidate_ports():
    try:
        import serial.tools.list_ports
    except Exception as e:
        log.warning("list_ports failed: %s", e)
        return []
    forced = os.environ.get("CYD_PORT")
    out = []
    for p in serial.tools.list_ports.comports():
        desc = f"{p.description or ''} {p.hwid or ''}"
        if "bluetooth" in desc.lower() or "standard serial over bluetooth" in desc.lower():
            continue
        if forced and p.device.upper() != forced.upper():
            # CYD_PORT, if set, still means "prefer/limit to this port" for debugging,
            # but we still require ACK/HB before keeping it.
            continue
        out.append(p.device)
    return out

def open_raw(port):
    import serial
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.write_timeout = port, BAUD, 0.2, 2
    s.dtr = False
    s.rts = False  # set BEFORE open so the CH340 auto-reset circuit isn't triggered
    s.open()
    return s

def close_quiet(ser):
    if not ser:
        return
    try:
        ser.close()
    except Exception:
        pass

def read_replies(ser, buf, window):
    """Read for `window` seconds. Return (buf, replies, saw_ftmon)."""
    replies = []
    saw = False
    deadline = time.time() + window
    while time.time() < deadline:
        try:
            chunk = ser.read(512)
        except Exception:
            raise
        if chunk:
            buf += chunk
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            t = raw.decode("utf-8", "replace").strip()
            if not t:
                continue
            replies.append(t)
            if is_ftmon_reply(t):
                saw = True
        time.sleep(0.05)
    return buf, replies, saw

def probe_port(port, line):
    """Send one update. Return an open serial if ACK/HB arrives, else close and return None."""
    ser = None
    try:
        ser = open_raw(port)
        time.sleep(0.15)
        try:
            ser.reset_input_buffer()
        except Exception:
            pass
        ser.write(line)
        ser.flush()
        _, replies, saw = read_replies(ser, b"", PROBE_WAIT)
        if saw:
            log.info("probe %s: ftmon display (%s)", port, "; ".join(r[:80] for r in replies[:4]))
            return ser
        preview = "; ".join(r[:80] for r in replies[:4]) if replies else "no reply"
        log.info("probe %s: not ftmon (%s) — closing, will not write again until next scan", port, preview)
        close_quiet(ser)
        return None
    except Exception as e:
        log.info("probe %s failed: %s", port, e)
        close_quiet(ser)
        return None

def find_display(line):
    ports = list_candidate_ports()
    if not ports:
        log.info("no COM ports to scan")
        return None, None
    log.info("scanning ports: %s", ", ".join(ports))
    for port in ports:
        ser = probe_port(port, line)
        if ser is not None:
            return ser, port
    return None, None

# ---------- main loop ----------
def main():
    if "--once" in sys.argv:
        cpu_live(); time.sleep(1); print(json.dumps(payload())); return
    single_instance()
    log.info("bridge start (auto-scan for ftmon ACK/HB) db=%s ftmon=%s", DB, FTMON)
    cpu_live()
    ser, port, buf, sent, acks, misses = None, None, b"", 0, 0, 0
    while True:
        try:
            if ser is None:
                ser, port = find_display(encode_line())
                if ser is None:
                    time.sleep(RESCAN_EVERY)
                    continue
                log.info("locked onto %s", port)
                buf, sent, acks, misses = b"", 0, 0, 0

            line = encode_line()
            ser.write(line); sent += 1
            buf, replies, saw = read_replies(ser, buf, INTERVAL)
            for t in replies:
                if t.startswith("ACK"):
                    acks += 1
                elif t:
                    log.info("board: %s", t[:200])
            if saw:
                misses = 0
            else:
                misses += 1
                log.warning("%s: no ACK/HB after update (%d/%d)", port, misses, MISS_LIMIT)
                if misses >= MISS_LIMIT:
                    log.warning("%s stopped answering — releasing and rescanning", port)
                    close_quiet(ser)
                    ser, port = None, None
                    time.sleep(1)
                    continue
            if sent % 100 == 1:
                log.info("port=%s sent=%d acks=%d", port, sent, acks)
        except Exception as e:
            log.warning("serial error on %s: %s (rescan in 5s)", port, e)
            close_quiet(ser)
            ser, port = None, None
            time.sleep(5)

if __name__ == "__main__":
    main()
