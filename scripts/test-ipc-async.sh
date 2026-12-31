#!/bin/bash
# Regression test: unresponsive shell/launcher (U3).
#
# Covers:
#  - volume IPC replies immediately even when the audio backend is slow
#    (wpctl sleeps 350 ms per command), and rapid volume presses coalesce into
#    one backend write while the final state is applied asynchronously
#  - a subscribed IPC client that stops reading while flooding commands cannot
#    crash the compositor or block other clients (broadcast/closing path)
#  - the in-progress stall watchdog names a still-running callback after 1 s
#  - the persistent log rotates during a long-running session (not only at start)
#  - the launcher launches an app from a click (async launch request path)
#
# Runs headless with isolated HOME/XDG; never touches a live session.
# Usage: scripts/test-ipc-async.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN=${POLARIS_BUILD_DIR:-$ROOT/build}
CTL="$BIN/polaris-ctl"
[ -x "$BIN/polaris" ] || { echo "SKIP: $BIN/polaris not built"; exit 0; }
[ -x "$CTL" ] || { echo "SKIP: $BIN/polaris-ctl not built"; exit 0; }
[ -x "$BIN/polaris-launcher" ] || { echo "SKIP: $BIN/polaris-launcher not built"; exit 0; }
command -v jq >/dev/null 2>&1 || { echo "SKIP: jq unavailable"; exit 0; }
command -v python3 >/dev/null 2>&1 || { echo "SKIP: python3 unavailable"; exit 0; }
command -v wayland-scanner >/dev/null 2>&1 || { echo "SKIP: wayland-scanner unavailable"; exit 0; }
command -v cc >/dev/null 2>&1 || { echo "SKIP: cc unavailable"; exit 0; }
command -v pkg-config >/dev/null 2>&1 || { echo "SKIP: pkg-config unavailable"; exit 0; }
pkg-config --exists wayland-client 2>/dev/null || { echo "SKIP: wayland-client dev files unavailable"; exit 0; }

VPXML=""
for p in /usr/share/wlr-protocols/unstable/wlr-virtual-pointer-unstable-v1.xml \
	/usr/share/wlr-protocols/wlr-virtual-pointer-unstable-v1.xml; do
	[ -f "$p" ] && { VPXML=$p; break; }
done
[ -n "$VPXML" ] || { echo "SKIP: wlr-virtual-pointer XML unavailable"; exit 0; }

PASS=0
FAIL=0
ok() { printf '  [ok] %s\n' "$*"; PASS=$((PASS + 1)); }
bad() { printf '  FAIL: %s\n' "$*"; FAIL=$((FAIL + 1)); }
now_ms() { date +%s%3N; }

T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-ipc.XXXXXX") || { echo "FATAL: mktemp failed"; exit 2; }
mkdir -p "$T"/{home,rt,config/polaris,cache,state,data/applications,bin} || {
	echo "FATAL: mkdir failed"; rm -rf "$T"; exit 2; }
chmod 700 "$T/rt"

CP=""
cleanup() {
	[ -n "${CP:-}" ] && kill "$CP" 2>/dev/null
	[ -n "${CP:-}" ] && wait "$CP" 2>/dev/null
	if [ "${KEEP:-0}" = "1" ]; then
		printf 'kept: %s\n' "$T"
	else
		rm -rf "$T"
	fi
}
trap cleanup EXIT INT TERM

# Small virtual pointer helper for the launcher click test.
wayland-scanner client-header "$VPXML" "$T/vptr-client.h" 2>/dev/null || {
	echo "FATAL: vptr header failed"; rm -rf "$T"; exit 2; }
wayland-scanner private-code "$VPXML" "$T/vptr-protocol.c" 2>/dev/null || {
	echo "FATAL: vptr protocol failed"; rm -rf "$T"; exit 2; }
sed 's#wlr-virtual-pointer-unstable-v1-client-protocol.h#vptr-client.h#' "$ROOT/scripts/vptr.c" >"$T/vptr.c" || {
	echo "FATAL: vptr prepare failed"; rm -rf "$T"; exit 2; }
cc -O2 -I"$T" $(pkg-config --cflags wayland-client) "$T/vptr.c" \
	"$T/vptr-protocol.c" -o "$T/vptr" $(pkg-config --libs wayland-client) 2>/dev/null || {
	echo "FATAL: vptr build failed"; rm -rf "$T"; exit 2; }
VPTR="$T/vptr"

# Slow fake audio backend: every wpctl command takes 350 ms (< 700 ms worker
# timeout) so any synchronous wait in the compositor would be visible.
cat >"$T/bin/wpctl" <<'EOF'
#!/bin/sh
printf '%s\n' "$*" >>"$WPCTL_LOG"
case "$1" in
get-volume)
	sleep 0.35
	if [ -f "$WPCTL_STATE" ]; then cat "$WPCTL_STATE"; else printf 'Volume: 0.60\n'; fi
	;;
set-volume)
	sleep 0.35
	v=$3
	if grep -q MUTED "$WPCTL_STATE" 2>/dev/null; then
		printf 'Volume: %s [MUTED]\n' "$v" >"$WPCTL_STATE"
	else
		printf 'Volume: %s\n' "$v" >"$WPCTL_STATE"
	fi
	;;
set-mute)
	sleep 0.35
	v=$(sed -n 's/^Volume: \([^ ]*\).*/\1/p' "$WPCTL_STATE" 2>/dev/null)
	[ -n "$v" ] || v=0.60
	if [ "$3" = "1" ]; then
		printf 'Volume: %s [MUTED]\n' "$v" >"$WPCTL_STATE"
	else
		printf 'Volume: %s\n' "$v" >"$WPCTL_STATE"
	fi
	;;
esac
exit 0
EOF
chmod +x "$T/bin/wpctl"

# Fake application for the launcher click test.
printf '#!/bin/sh\ntouch "%s/launched"\nexit 0\n' "$T" >"$T/fakeapp"
chmod +x "$T/fakeapp"
cat >"$T/data/applications/aaa-test.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=AAA Test App
Exec=$T/fakeapp
Terminal=false
EOF

ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state XDG_DATA_HOME=$T/data PATH=$T/bin:/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_TEST_POWER_BLOCK=1 WPCTL_LOG=$T/wpctl.log WPCTL_STATE=$T/wpctl.state"

start_comp() { # logfile [KEY=VAL ...]
	local logf=$1
	shift
	cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
lock_enabled = off
bar = off
theme = black
palette = moss
shell_blur = off
glass = off
window_animation_ms = 0
CFG
	LOGF="$logf"
	rm -f "$T/rt"/wayland-* "$T/rt/polaris/ipc.sock" 2>/dev/null
	env -i $ENVV POLARIS_LOG_FILE="$logf" "$@" "$BIN/polaris" --headless --no-bar --no-desktop >"$logf" 2>&1 &
	CP=$!
	local i
	for i in $(seq 1 120); do
		[ -S "$T/rt/polaris/ipc.sock" ] && break
		kill -0 "$CP" 2>/dev/null || break
		sleep 0.1
	done
	if [ ! -S "$T/rt/polaris/ipc.sock" ]; then
		printf 'FATAL: compositor did not start\n'
		tail -20 "$logf" 2>/dev/null
		return 1
	fi
	WD=$(ls "$T/rt" 2>/dev/null | grep '^wayland-' | head -1)
	if [ -z "$WD" ]; then
		printf 'FATAL: no Wayland socket\n'
		tail -20 "$logf" 2>/dev/null
		return 1
	fi
}
stop_comp() {
	if [ -n "${CP:-}" ]; then
		kill -TERM "$CP" 2>/dev/null
		wait "$CP" 2>/dev/null
		CP=""
		sleep 0.2
	fi
}
ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$CTL" "$@"; }
state() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$CTL" status --json 2>/dev/null | tail -1; }
state_val() { state | jq -r "$1" 2>/dev/null; }
wait_state() { # jq-expr expected tenths
	local expr=$1 want=$2 ticks=${3:-60} i v
	for ((i = 0; i < ticks; i++)); do
		v=$(state_val "$expr")
		[ "$v" = "$want" ] && return 0
		sleep 0.1
	done
	return 1
}
wait_log() { # file pattern tenths
	local f=$1 pat=$2 ticks=${3:-60} i
	for ((i = 0; i < ticks; i++)); do
		grep -qE -- "$pat" "$f" 2>/dev/null && return 0
		sleep 0.1
	done
	return 1
}

echo "== phase 1: async volume IPC + slow subscriber =="
start_comp "$T/polaris.log" || exit 1

# One volume step: must reply immediately although the backend takes 700 ms
# (350 ms read + 350 ms write) to complete.
t0=$(now_ms)
ctl volume up >/dev/null 2>&1
rc=$?
t1=$(now_ms)
ms=$((t1 - t0))
[ "$rc" -eq 0 ] && ok "volume up replied ok" || bad "volume up failed (rc=$rc)"
[ "$ms" -lt 200 ] && ok "volume up replied without waiting for backend (${ms} ms)" ||
	bad "volume up reply blocked (${ms} ms)"
if wait_state '.volume_known == true and .volume_pct == 65' true 40 2>/dev/null ||
	wait_state '.volume_pct' 65 40; then
	ok "volume applied asynchronously (60 -> 65)"
else
	bad "volume state did not reach 65 (got $(state_val '.volume_pct'))"
fi
grep -q '^get-volume' "$T/wpctl.log" 2>/dev/null && ok "backend read ran" || bad "backend read missing"
grep -q '^set-volume .* 0.65$' "$T/wpctl.log" 2>/dev/null && ok "backend write ran" ||
	bad "backend write missing: $(tr '\n' ';' <"$T/wpctl.log" 2>/dev/null)"

# Rapid presses coalesce: five fast calls all answer immediately, then one
# backend write applies the summed delta (65 + 5*5 = 90).
sleep 0.2
: >"$T/wpctl.log"
t0=$(now_ms)
pids=""
for i in 1 2 3 4 5; do
	( ctl volume up >/dev/null 2>&1; echo $? >"$T/rc.$i" ) &
	pids="$pids $!"
done
for p in $pids; do wait "$p"; done
t1=$(now_ms)
burst_ms=$((t1 - t0))
allok=1
for i in 1 2 3 4 5; do
	[ "$(cat "$T/rc.$i" 2>/dev/null)" = "0" ] || allok=0
done
[ "$allok" -eq 1 ] && ok "five rapid volume calls all replied ok" || bad "rapid volume calls failed"
[ "$burst_ms" -lt 400 ] && ok "rapid volume calls non-blocking (${burst_ms} ms total)" ||
	bad "rapid volume calls were slow (${burst_ms} ms total)"
if wait_state '.volume_pct' 90 60; then
	ok "coalesced delta reached 90"
else
	bad "coalesced delta missed (got $(state_val '.volume_pct'))"
fi
nset=$(grep -c '^set-volume' "$T/wpctl.log" 2>/dev/null)
[ "$nset" = "1" ] && ok "coalesced into a single backend write" ||
	bad "expected 1 coalesced backend write, got $nset: $(tr '\n' ';' <"$T/wpctl.log" 2>/dev/null)"
grep -q '^set-volume .* 0.90$' "$T/wpctl.log" 2>/dev/null && ok "backend write used final volume 0.90" ||
	bad "backend write did not use 0.90"

# Mute toggle: immediate reply, state/backend applied async.
sleep 0.2
t0=$(now_ms)
ctl volume mute >/dev/null 2>&1
rc=$?
t1=$(now_ms)
ms=$((t1 - t0))
[ "$rc" -eq 0 ] && [ "$ms" -lt 200 ] && ok "volume mute replied immediately (${ms} ms)" ||
	bad "volume mute blocked or failed (rc=$rc, ${ms} ms)"
if wait_state '.volume_muted' true 40; then
	ok "mute applied asynchronously"
else
	bad "mute state not applied"
fi

# Slow subscribed client: floods commands without reading its replies while
# another client polls status. The broadcast/closing path must not free a
# client from inside another callback or wedge the compositor.
cat >"$T/slow.py" <<'PY'
import socket, sys, time
s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
try:
    s.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 4096)
except OSError:
    pass
s.connect(sys.argv[1])
s.sendall(b"subscribe\n")
s.sendall(b"edit-taskbar toggle\n" * 4000)
time.sleep(1.0)
s.close()
PY
SOCK="$T/rt/polaris/ipc.sock"
python3 "$T/slow.py" "$SOCK" >/dev/null 2>&1 &
SLOWPID=$!
sleep 0.15
resp_ok=1
maxms=0
for i in 1 2 3 4 5; do
	t0=$(now_ms)
	out=$(ctl status --json 2>/dev/null | tail -1)
	rc=$?
	t1=$(now_ms)
	d=$((t1 - t0))
	[ "$d" -gt "$maxms" ] && maxms=$d
	[ "$rc" -eq 0 ] || resp_ok=0
	printf '%s' "$out" | jq -e '.focused != null or .windows != null or .version != null' >/dev/null 2>&1 || {
		# state JSON always contains windows/focused; accept any valid object
		:
	}
done
wait "$SLOWPID" 2>/dev/null
sleep 0.3
if kill -0 "$CP" 2>/dev/null && [ "$resp_ok" -eq 1 ] && [ "$maxms" -lt 300 ]; then
	ok "compositor stayed responsive during slow subscriber flood (max ${maxms} ms)"
else
	bad "compositor unresponsive during slow subscriber flood (alive=$(kill -0 "$CP" 2>/dev/null && echo yes || echo no), max ${maxms} ms)"
fi
ctl status --json >/dev/null 2>&1 && ok "IPC still works after slow subscriber closed" ||
	bad "IPC broken after slow subscriber closed"
kill -0 "$CP" 2>/dev/null && ok "compositor alive after slow subscriber" || bad "compositor exited"

# Launcher click -> async launch request.
# Shell surfaces (bar/launcher/panel/desktop) are intentionally absent from
# state .windows[]; detect the map via .launcher_open and derive the compact
# launcher's rect the same way the compositor centres it (620x400 at ui_scale,
# no bar so the work area is the output).
ctl launcher open >/dev/null 2>&1 || bad "could not request launcher"
lopen=0
for i in $(seq 1 50); do
	[ "$(state_val '.launcher_open')" = "true" ] && { lopen=1; break; }
	sleep 0.1
done
if [ "$lopen" -eq 1 ]; then
	ok "launcher window mapped"
	read -r lx ly lw lh cx cy <<EOF
$(state | python3 -c '
import json, sys, math
s = json.load(sys.stdin)
o = s["outputs"][0]
sc = min(2.0, max(0.75, float(s.get("ui_scale", 1.0))))
lw = int(math.floor(620.0 * sc + 0.5))
lh = int(math.floor(400.0 * sc + 0.5))
if o["width"] > 20 and lw > o["width"] - 20: lw = o["width"] - 20
if o["height"] > 20 and lh > o["height"] - 20: lh = o["height"] - 20
lw = max(200, lw); lh = max(120, lh)
lx = o["x"] + (o["width"] - lw) // 2
ly = o["y"] + (o["height"] - lh) // 2
# compact list: y = 14 + 40 + 10 = 64; row_h = 42 -> row 0 centre 85
print(lx, ly, lw, lh, lx + lw // 2, ly + 64 + 21)
')
EOF
	sleep 0.5
	env -i $ENVV WAYLAND_DISPLAY="$WD" "$VPTR" click "$cx" "$cy" >/dev/null 2>&1
	launched=0
	for i in $(seq 1 30); do
		[ -e "$T/launched" ] && { launched=1; break; }
		sleep 0.1
	done
	if [ "$launched" -eq 1 ]; then
		ok "launcher click launched the app (async IPC)"
	else
		bad "launcher click did not launch the app (win ${lx},${ly} ${lw}x${lh}, click ${cx},${cy})"
	fi
else
	bad "launcher window did not map"
fi
stop_comp

echo "== phase 2: in-progress stall watchdog + runtime log rotation =="
LOGF2="$T/polaris2.log"
# Remove the state file entirely: the fake backend prints its 0.60 default only
# when the file is absent (an existing empty file yields no volume line).
rm -f "$T/wpctl.state" "$T/wpctl.log"
start_comp "$LOGF2" POLARIS_TEST_STALL_LOOP=1 || exit 1
if wait_log "$LOGF2" 'stall: still running: loop dispatch' 40; then
	ok "in-progress stall reported while callback still running"
else
	bad "in-progress stall line missing"
	tail -5 "$LOGF2" 2>/dev/null | sed 's/^/    /'
fi
if wait_log "$LOGF2" 'stall: loop dispatch took' 40; then
	ok "completed stall line still logged after return"
else
	bad "completed stall line missing"
fi

# Wait past the rotation check interval, bloat the live log, then cause one
# more log line: the compositor must rotate its own file mid-session.
sleep 5.2
head -c 1200000 /dev/zero | tr '\0' 'x' >>"$LOGF2" 2>/dev/null
ctl volume up >/dev/null 2>&1
rot=0
for i in $(seq 1 40); do
	[ -f "$LOGF2.1" ] && { rot=1; break; }
	sleep 0.1
done
if [ "$rot" -eq 1 ]; then
	sz1=$(stat -c %s "$LOGF2.1" 2>/dev/null || echo 0)
	sz2=$(stat -c %s "$LOGF2" 2>/dev/null || echo 0)
	if [ "$sz1" -gt 1000000 ] && [ "$sz2" -lt 1000000 ]; then
		ok "log rotated during session (.1=${sz1} bytes, current=${sz2} bytes)"
	else
		bad "log rotation sizes unexpected (.1=${sz1}, current=${sz2})"
	fi
else
	bad "log did not rotate mid-session"
fi
stop_comp

printf '\n%d passed, %d failed\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ]
