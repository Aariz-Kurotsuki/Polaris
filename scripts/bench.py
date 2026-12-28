import os, sys, time, subprocess, socket, shutil, re, statistics

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.environ.get("BIN", ROOT + "/build")
T = os.environ.get("BENCH_DIR", "/tmp/polaris-bench")
OUT = None
if "--out" in sys.argv:
    OUT = sys.argv[sys.argv.index("--out") + 1]
_lines = []
_lines = []
def report(*a):
    line = " ".join(str(x) for x in a)
    print(line, flush=True)
    _lines.append(line)
shutil.rmtree(T, ignore_errors=True)
for d in ("home", "run", "config", "state", "cache"):
    os.makedirs(f"{T}/{d}", exist_ok=True)
os.chmod(f"{T}/run", 0o700)
ENV = dict(os.environ)
ENV.update(HOME=f"{T}/home", XDG_RUNTIME_DIR=f"{T}/run", XDG_CONFIG_HOME=f"{T}/config",
           XDG_STATE_HOME=f"{T}/state", XDG_CACHE_HOME=f"{T}/cache", PATH="/usr/bin:/bin")
ENV.pop("WAYLAND_DISPLAY", None); ENV.pop("DISPLAY", None)
ENV.pop("DBUS_SESSION_BUS_ADDRESS", None)
SOCK = f"{T}/run/polaris/ipc.sock"
CTL = BIN + "/polaris-ctl"

def ipc(cmd):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.settimeout(3)
    s.connect(SOCK)
    s.sendall((cmd + "\n").encode())
    out = b""
    while True:
        try:
            b = s.recv(65536)
        except socket.timeout:
            break
        if not b: break
        out += b
        if out.endswith(b"ok\n") or out.startswith(b"err "):
            break
    s.close()
    return out.decode(errors="replace")

def try_ipc(cmd):
    try:
        return ipc(cmd)
    except Exception:
        return ""

def pss(pid):
    try:
        with open(f"/proc/{pid}/smaps_rollup") as f:
            for line in f:
                if line.startswith("Pss:"):
                    return int(line.split()[1])
    except Exception:
        pass
    return 0

def pids():
    out = subprocess.run(["pgrep", "-f", f"^{BIN}/polaris"], capture_output=True, text=True).stdout.split()
    res = {}
    for p in out:
        try:
            cmd = open(f"/proc/{p}/cmdline", "rb").read().replace(b"\0", b" ").decode()
        except Exception:
            continue
        if f"{BIN}/polaris" in cmd and T in open(f"/proc/{p}/environ", "rb").read().decode(errors="ignore"):
            for name in ("polaris", "polaris-bar", "polaris-launcher", "polaris-desktop"):
                if cmd.split()[0] == f"{BIN}/{name}":
                    res.setdefault(name, []).append(int(p))
    return res

def cpu_ticks(pid):
    try:
        f = open(f"/proc/{pid}/stat").read().split()
        return int(f[13]) + int(f[14])
    except Exception:
        return 0

# compile short-lived cycle client (exits after ~40ms)
src = open(ROOT + "/scripts/wltest.c").read().replace("for (int i = 0; i < 200; i++) { wl_display_dispatch_pending(dp); usleep(20000); }",
                                                    "for (int i = 0; i < 2; i++) { wl_display_dispatch_pending(dp); usleep(20000); }")
open(f"{T}/cycle.c", "w").write(src)
subprocess.run(["cc", "-D_GNU_SOURCE", f"-I{ROOT}/build/generated", "-o", f"{T}/cycle", f"{T}/cycle.c",
                f"{ROOT}/build/generated/xdg-shell-protocol.c", "-lwayland-client"], check=True,
               env=dict(ENV, PKG_CONFIG_PATH=os.environ.get("PKG_CONFIG_PATH", "")))

# 1. start compositor with bar; measure first bar frame
t0 = time.monotonic()
logf = open(f"{T}/log.txt", "w")
proc = subprocess.Popen([f"{BIN}/polaris", "--headless"], env=ENV, stdout=logf, stderr=subprocess.STDOUT)
for _ in range(4000):
    if os.path.exists(SOCK) and "mapped" in try_ipc("status"):
        break
    time.sleep(0.005)
# confirm bar mapped specifically
bar_t = None
for _ in range(400):
    st = try_ipc("status")
    if "bar mapped" in st:
        bar_t = time.monotonic() - t0
        break
    time.sleep(0.005)
report(f"first_bar_frame_ms {bar_t*1000 if bar_t else -1:.1f}")

# 2. launcher visible latency (5 runs)
lat = []
for i in range(5):
    a = time.monotonic()
    try_ipc("launcher open")
    d = None
    for _ in range(500):
        st = try_ipc("status")
        if "launcher open" in st:
            d = time.monotonic() - a
            break
        time.sleep(0.001)
    lat.append(d if d is not None else 9)
    time.sleep(0.3)
    try_ipc("launcher close")
    time.sleep(0.25)
report("launcher_visible_ms", " ".join(f"{x*1000:.1f}" for x in lat), "median", f"{statistics.median(lat)*1000:.1f}")

# 3. PSS with compositor + bar + launcher open
try_ipc("launcher open"); time.sleep(0.4)
pr = pids()
rows = []
for name, ps in pr.items():
    for p in ps:
        v = pss(p)
        rows.append((name, p, v))
total = sum(r[2] for r in rows)
report("pss_kb_with_launcher", total, rows)
p_before = total
try_ipc("launcher close"); time.sleep(0.4)

# 4. idle CPU over 30s (compositor + bar + desktop; launcher closed)
time.sleep(1.0)
pr = pids()
ids = [(n, p) for n, ps in pr.items() if n != "polaris-launcher" for p in ps]
start = {p: cpu_ticks(p) for _, p in ids}
t_a = time.monotonic()
time.sleep(30.0)
dt = time.monotonic() - t_a
hz = os.sysconf("SC_CLK_TCK")
used = 0
for n, p in ids:
    d = cpu_ticks(p) - start.get(p, 0)
    used += d
    print(f"idle_cpu_{n}_pct {d/hz/dt*100:.3f}")
report(f"idle_cpu_total_pct {used/hz/dt*100:.3f} over {dt:.1f}s")

# 5. 500 open/close cycles
envc = dict(ENV, WAYLAND_DISPLAY="wayland-0")
ok = 0
t_c = time.monotonic()
for i in range(500):
    try:
        cp = subprocess.Popen([f"{T}/cycle"], env=envc, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        cp.wait(timeout=3)
        ok += 1
    except Exception as e:
        print("cycle error", i, e)
        try: cp.kill()
        except Exception: pass
# wait for compositor to process last unmaps
time.sleep(1.0)
pr = pids()
rows2 = []
for name, ps in pr.items():
    for p in ps:
        rows2.append((name, p, pss(p)))
report(f"cycles_client_exits {ok} cycles_seconds {time.monotonic()-t_c:.1f}")
report("pss_kb_after_cycles", sum(r[2] for r in rows2), rows2)
st = try_ipc("status")
report("windows_after_cycles_none", "none" in st.split("output")[-1] or " 0 " not in st, "alive", proc.poll() is None)

# quit
try_ipc("quit")
try:
    rc = proc.wait(timeout=8)
except Exception:
    proc.kill(); rc = -99
logf.close()
report("compositor_rc", rc)
log = open(f"{T}/log.txt").read()
bad = [l for l in log.splitlines() if re.search(r"AddressSanitizer|runtime error|Segmentation|Assertion .* failed", l) and not re.search(r"wayland|xcb", l)]
report("sanitizer_or_crash_lines", len(bad))
for l in bad[:5]: print("  ", l)
if OUT:
    with open(OUT, "w") as f:
        f.write("# bench " + time.strftime("%Y-%m-%d %H:%M:%S") + " bin=" + BIN + "\n")
        f.write("\n".join(_lines) + "\n")
    print("saved", OUT)
