#!/usr/bin/env python3
"""ftmon -> CYD USB-serial bridge for Linux (read-only).

Every 3 s: reads ftmon's SQLite store READ-ONLY (root disk, load, open incidents),
`ftmon status --json` (every 30 s), live CPU/mem/swap/top processes/temps/fans via psutil,
GPU via nvidia-smi if present, and sends one JSON line to the CYD at 115200.
The display is found by scanning /dev/ttyUSB* and /dev/ttyACM* and keeping only a port
that answers with ACK/HB. Never writes to ftmon's DB/config, never acks incidents.

  python ftmon_cyd_bridge_linux.py          run (systemd: cyd-ftmon-bridge.service)
  python ftmon_cyd_bridge_linux.py --once   print one payload and exit
"""
import fcntl, glob, json, logging, logging.handlers, os, shutil, socket, sqlite3, subprocess, sys, time
import psutil

BAUD = 115200
INTERVAL = 3.0
PROBE_WAIT = 8.0       # board may be showing its 4 s boot screen
MISS_LIMIT = 5
RESCAN_EVERY = 10
HERE = os.path.dirname(os.path.abspath(__file__))
HOME = os.path.expanduser("~")
DB = os.environ.get("FTMON_DB") or os.path.join(os.environ.get("XDG_DATA_HOME", os.path.join(HOME, ".local/share")), "ftmon/ftmon.db")
FTMON = shutil.which("ftmon") or os.path.join(HOME, ".local/bin/ftmon")

log = logging.getLogger("bridge")
_h = logging.handlers.RotatingFileHandler(os.path.join(HERE, "bridge.log"), maxBytes=512_000, backupCount=1)
_h.setFormatter(logging.Formatter("%(asctime)s %(levelname)s %(message)s"))
log.addHandler(_h); log.setLevel(logging.INFO)

def single_instance():
    global _lockf
    _lockf = open(os.path.join(HERE, ".bridge.lock"), "w")
    try:
        fcntl.flock(_lockf, fcntl.LOCK_EX | fcntl.LOCK_NB)
    except OSError:
        log.info("another bridge instance holds the lock; exiting"); sys.exit(0)

# ---------- live metrics ----------
_procs = {}
def top_procs(n=6):
    seen, rows = set(), []
    for p in psutil.process_iter(["pid", "name", "memory_info"]):
        pid = p.info["pid"]; seen.add(pid)
        q = _procs.get(pid)
        if q is None:
            _procs[pid] = p
            try: p.cpu_percent(None)
            except Exception: pass
            continue
        try:
            c = q.cpu_percent(None)
            rss = (p.info["memory_info"].rss if p.info["memory_info"] else 0) // 1048576
            rows.append((p.info["name"] or str(pid), c, rss))
        except Exception:
            pass
    for pid in list(_procs):
        if pid not in seen: del _procs[pid]
    rows.sort(key=lambda r: (r[1], r[2]), reverse=True)
    return [[r[0][:20], round(r[1], 1), int(r[2])] for r in rows[:n]]

def temps():
    """Returns (cpu_package_temp, detail string)."""
    pkg, cores, other = None, [], []
    try:
        st = psutil.sensors_temperatures()
    except Exception:
        st = {}
    for chip in ("coretemp", "k10temp", "zenpower"):
        for t in st.get(chip, []):
            lab = (t.label or "").lower()
            if lab.startswith("package") or lab in ("tctl", "tdie"):
                pkg = t.current if pkg is None else pkg
            elif lab.startswith("core"):
                cores.append(int(round(t.current)))
    if pkg is None and cores: pkg = max(cores)
    if pkg is None:
        for z in glob.glob("/sys/class/thermal/thermal_zone*"):
            try:
                if open(z + "/type").read().strip() in ("x86_pkg_temp", "cpu-thermal", "acpitz"):
                    pkg = int(open(z + "/temp").read()) / 1000; break
            except Exception: pass
    det = ""
    if cores: det = "Cores " + " / ".join(str(c) for c in cores) + " C"
    try:
        fans = psutil.sensors_fans()
        rpms = [int(f.current) for v in fans.values() for f in v]
        if rpms: det += ("   " if det else "") + "Fan " + " / ".join(str(r) for r in rpms) + " rpm"
    except Exception:
        pass
    return (round(pkg, 1) if pkg is not None else None), det

def gpu():
    if not shutil.which("nvidia-smi"): return None
    try:
        out = subprocess.run(["nvidia-smi", "--query-gpu=temperature.gpu,utilization.gpu", "--format=csv,noheader,nounits"],
                             capture_output=True, text=True, timeout=5).stdout.strip().splitlines()[0]
        t, u = (float(x) for x in out.split(","))
        return f"GPU {t:.0f} C  {u:.0f}%"
    except Exception:
        return None

_status = {"ts": 0, "val": None}
def ftmon_status():
    if time.time() - _status["ts"] < 30: return _status["val"]
    _status["ts"] = time.time()
    try:
        r = subprocess.run([FTMON, "status", "--json"], capture_output=True, text=True, timeout=20)
        _status["val"] = json.loads(r.stdout)
    except Exception as e:
        log.warning("ftmon status failed: %s", e); _status["val"] = None
    return _status["val"]

def age_str(sec):
    sec = max(0, int(sec))
    if sec < 3600: return f"{sec // 60}m"
    if sec < 86400: return f"{sec // 3600}h"
    return f"{sec // 86400}d"

def db_read():
    c = sqlite3.connect(f"file:{DB}?mode=ro", uri=True, timeout=3)
    try:
        def latest(mon, ent, metric):
            r = c.execute("""select x.value, x.ts from series s join samples x on x.series_id=s.id
                             where s.monitor=? and s.entity_id=? and s.metric=? order by x.ts desc limit 1""", (mon, ent, metric)).fetchone()
            return r if r else (None, None)
        out = {}
        _, out["sample_ts"] = latest("load", "system", "cpu_pct")
        out["dsk"], _ = latest("disk", "/", "used_pct")
        for k, m in (("l1", "load1"), ("l5", "load5"), ("l15", "load15")):
            v, _ = latest("load", "system", m); out[k] = round(v, 2) if v is not None else None
        inc = c.execute("""select id, monitor, entity_id, state, severity, opened_ts from incidents
                           where state in ('open','acked') order by severity desc, last_change_ts desc""").fetchall()
        opn = [i for i in inc if i[3] == "open"]
        out["inc"] = len(opn); out["ack"] = len(inc) - len(opn)
        out["sev"] = max((i[4] for i in opn), default=0)
        out["ncrit"] = sum(1 for i in opn if i[4] >= 3)
        has_notif = c.execute("select 1 from sqlite_master where name='notifications'").fetchone()
        items = []
        for iid, mon, ent, _, sev, opened in opn[:6]:
            n = c.execute("select body from notifications where incident_id=? order by id desc limit 1", (iid,)).fetchone() if has_notif else None
            t = (n[0] if n and n[0] else f"{mon}: {ent.split(':')[0] or ent}").replace("\n", " ")
            t = t if len(t) <= 36 else t[:33].rstrip() + "..."
            items.append([sev, t, age_str(time.time() - (opened or time.time()))])
        out["it"] = items
        return out
    finally:
        c.close()

def short_host():
    h = socket.gethostname().split(".")[0]
    while len(h) > 19 and "-" in h:
        h = h.split("-", 1)[1]   # e.g. user-Inspiron-3521 -> Inspiron-3521
    return h[:19]

def payload():
    p = {"t": time.strftime("%H:%M"), "d": time.strftime("%a %d %b"), "h": short_host()}
    try:
        f = db_read()
    except Exception as e:
        log.warning("db read failed: %s", e); f = {}
    st = ftmon_status()
    age = time.time() - f["sample_ts"] if f.get("sample_ts") else 1e9
    if age < 180: p["st"] = "ok" if (st is None or st.get("status") == "ok") else str(st.get("status", "?"))[:8]
    elif f: p["st"] = "stale"
    else: p["st"] = "down"
    p["cpu"] = round(psutil.cpu_percent(None), 1)
    vm = psutil.virtual_memory(); p["mem"] = round(vm.percent, 1)
    p["sw"] = round(psutil.swap_memory().percent, 1)
    p["nc"] = psutil.cpu_count()
    if f.get("dsk") is None:
        try: f["dsk"] = psutil.disk_usage("/").percent
        except Exception: pass
    p["dl"] = "/"
    if f.get("l1") is None:
        f["l1"], f["l5"], f["l15"] = (round(x, 2) for x in os.getloadavg())
    for k in ("dsk", "l1", "l5", "l15", "inc", "ack", "sev", "ncrit", "it"):
        if f.get(k) is not None: p[k] = f[k]
    ct, det = temps()
    if ct is not None: p["ct"] = ct
    up = int(time.time() - psutil.boot_time())
    p["up"] = f"{up // 86400}d {up % 86400 // 3600}h" if up >= 86400 else f"{up // 3600}h {up % 3600 // 60}m"
    x = []
    if det: x.append(det)
    g = gpu(); x.append(g if g else "GPU: none (no nvidia-smi)")
    x.append(f"RAM {vm.used / 2**30:.1f}/{vm.total / 2**30:.1f} GB   ftmon {p['st']}")
    p["x"] = x
    p["pr"] = top_procs()
    return {k: v for k, v in p.items() if v is not None}

def encode_line():
    return (json.dumps(payload(), separators=(",", ":")) + "\n").encode()

def is_ftmon_reply(t):
    t = t.strip(); return t.startswith("ACK") or t.startswith("HB")

# ---------- serial ----------
def candidate_ports():
    forced = os.environ.get("CYD_PORT")
    ports = sorted(glob.glob("/dev/ttyUSB*") + glob.glob("/dev/ttyACM*"))
    return [p for p in ports if not forced or p == forced]

def open_raw(port):
    import serial
    s = serial.Serial()
    s.port, s.baudrate, s.timeout, s.write_timeout = port, BAUD, 0.2, 2
    s.dtr = False; s.rts = False   # set before open: don't trigger the CH340 auto-reset
    s.exclusive = True
    s.open()
    return s

def close_quiet(s):
    try:
        if s: s.close()
    except Exception: pass

def read_replies(ser, buf, window):
    replies, saw, end = [], False, time.time() + window
    while time.time() < end:
        chunk = ser.read(512)
        if chunk: buf += chunk
        while b"\n" in buf:
            raw, buf = buf.split(b"\n", 1)
            t = raw.decode("utf-8", "replace").strip()
            if t:
                replies.append(t); saw = saw or is_ftmon_reply(t)
        time.sleep(0.05)
    return buf, replies, saw

def find_display():
    ports = candidate_ports()
    if not ports:
        log.info("no /dev/ttyUSB*/ttyACM* ports"); return None, None
    for port in ports:
        ser = None
        try:
            ser = open_raw(port); time.sleep(0.15); ser.reset_input_buffer()
            ser.write(encode_line()); ser.flush()
            _, replies, saw = read_replies(ser, b"", PROBE_WAIT)
            if saw:
                log.info("probe %s: ftmon display (%s)", port, "; ".join(r[:80] for r in replies[:4])); return ser, port
            log.info("probe %s: not ftmon (%s)", port, "; ".join(r[:80] for r in replies[:4]) or "no reply")
        except Exception as e:
            log.info("probe %s failed: %s", port, e)
        close_quiet(ser)
    return None, None

def main():
    if "--once" in sys.argv:
        psutil.cpu_percent(None); top_procs(); time.sleep(1); print(json.dumps(payload(), indent=1)); return
    single_instance()
    log.info("bridge start db=%s ftmon=%s", DB, FTMON)
    psutil.cpu_percent(None); top_procs()
    ser, port, buf, sent, acks, misses = None, None, b"", 0, 0, 0
    while True:
        try:
            if ser is None:
                ser, port = find_display()
                if ser is None:
                    time.sleep(RESCAN_EVERY); continue
                log.info("locked onto %s", port); buf, sent, acks, misses = b"", 0, 0, 0
            ser.write(encode_line()); sent += 1
            buf, replies, saw = read_replies(ser, buf, INTERVAL)
            for t in replies:
                if t.startswith("ACK "): acks += 1
                else: log.info("board: %s", t[:200])
            if saw: misses = 0
            else:
                misses += 1; log.warning("%s: no ACK/HB (%d/%d)", port, misses, MISS_LIMIT)
                if misses >= MISS_LIMIT:
                    log.warning("%s stopped answering; rescanning", port); close_quiet(ser); ser = None; continue
            if sent % 100 == 1: log.info("port=%s sent=%d acks=%d", port, sent, acks)
        except Exception as e:
            log.warning("serial error on %s: %s (rescan in 5s)", port, e)
            close_quiet(ser); ser, port = None, None; time.sleep(5)

if __name__ == "__main__":
    main()
