#!/bin/bash
# Polaris screen-lock regression (ext-session-lock-v1): disabled/enabled
# gating, locker spawn, full-screen coverage, second-locker rejection, locked
# IPC restrictions, pointer routing, unlock restore, client-death abandonment
# and replacement. Runs headless with isolated HOME/XDG and never touches a
# live session.
#
# Usage: scripts/test-lock.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1 (keep temp dir)
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${POLARIS_BUILD_DIR:-$ROOT/build}"
CTL="$BIN/polaris-ctl"

fail_count=0
note() { printf '  [ok] %s\n' "$*"; }
skip() { printf '  [skip] %s\n' "$*"; }
fail() { printf '  FAIL: %s\n' "$*"; fail_count=$((fail_count + 1)); }
die() { printf 'FATAL: %s\n' "$*" >&2; exit 2; }

[ -x "$BIN/polaris" ] || die "missing $BIN/polaris (run make first)"
[ -x "$CTL" ] || die "missing $CTL (run make first)"
command -v wayland-scanner >/dev/null 2>&1 || die "missing wayland-scanner"
command -v cc >/dev/null 2>&1 || die "missing cc"
command -v grim >/dev/null 2>&1 || skip "grim unavailable; screenshot checks skipped"
command -v python3 >/dev/null 2>&1 || die "missing python3 (needed for pixel checks)"

TIMEOUT=$(command -v timeout || true)
[ -n "$TIMEOUT" ] || die "missing timeout"

T=$(mktemp -d /tmp/polaris-lock.XXXXXX) || die "mktemp failed"
mkdir -p "$T"/{bin,bin-sway,bin-empty,artifacts}

# --- build helpers ----------------------------------------------------------
XML=/usr/share/wayland-protocols/staging/ext-session-lock/ext-session-lock-v1.xml
[ -f "$XML" ] || die "missing $XML"
wayland-scanner client-header "$XML" "$T/esl-client.h" || die "scanner header failed"
wayland-scanner private-code "$XML" "$T/esl-protocol.c" || die "scanner code failed"
sed 's#ext-session-lock-v1-client-protocol.h#esl-client.h#' "$ROOT/scripts/locktest.c" >"$T/locktest.c"
cc -O2 -Wall -Wextra -I"$T" $(pkg-config --cflags wayland-client) \
	"$T/locktest.c" "$T/esl-protocol.c" -o "$T/locktest" \
	$(pkg-config --libs wayland-client) || die "locktest build failed"

VPTR=""
VPXML=/usr/share/wlr-protocols/unstable/wlr-virtual-pointer-unstable-v1.xml
if [ -f "$VPXML" ] && command -v pkg-config >/dev/null 2>&1; then
	if wayland-scanner client-header "$VPXML" "$T/vptr-client.h" 2>/dev/null &&
	   wayland-scanner private-code "$VPXML" "$T/vptr-protocol.c" 2>/dev/null; then
		sed 's#wlr-virtual-pointer-unstable-v1-client-protocol.h#vptr-client.h#' \
			"$ROOT/scripts/vptr.c" >"$T/vptr.c"
		if cc -O2 -I"$T" $(pkg-config --cflags wayland-client) "$T/vptr.c" \
			"$T/vptr-protocol.c" -o "$T/vptr" \
			$(pkg-config --libs wayland-client) 2>/dev/null; then
			VPTR="$T/vptr"
		fi
	fi
fi
[ -n "$VPTR" ] || skip "virtual pointer helper unavailable; pointer checks skipped"

# Fake lockers that record their argv and exit without connecting.
for d in "$T/bin" "$T/bin-sway"; do
	cat >"$d/gtklock" <<EOF
#!/bin/sh
echo "gtklock \$*" >>"$T/gtklock.log"
exit 0
EOF
	cat >"$d/swaylock" <<EOF
#!/bin/sh
echo "swaylock \$*" >>"$T/swaylock.log"
exit 0
EOF
	chmod +x "$d/gtklock" "$d/swaylock"
done
rm -f "$T/bin-sway/gtklock"

BASE_CONFIG='session_restore = off
xwayland = off
theme = black
palette = moss
glass = off
bar = on
bar_position = bottom
window_animation_ms = 0
tiling = off
notifications_timeout = 30'

P=""
LOCKPIDS=""
ENVV=""
WD=""
DIR=""
cleanup() {
	for p in $LOCKPIDS; do kill "$p" 2>/dev/null; done
	if [ -n "$P" ]; then kill "$P" 2>/dev/null; fi
	sleep 0.3
	for p in $LOCKPIDS; do kill -9 "$p" 2>/dev/null; done
	if [ -n "$P" ]; then kill -9 "$P" 2>/dev/null; fi
	wait 2>/dev/null
	if [ "${KEEP:-0}" = "1" ] || [ "$fail_count" != "0" ]; then
		printf 'kept: %s\n' "$T"
	else
		rm -rf "$T"
	fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

start_polaris() { # tag config_text compositor_path
	local tag="$1" cfg="$2" spath="$3"
	local d="$T/$tag"
	mkdir -p "$d"/{home,rt,config/polaris,cache,state,data}
	chmod 700 "$d/rt"
	printf '%s\n' "$cfg" >"$d/config/polaris/config"
	DIR="$d"
	ENVV="HOME=$d/home XDG_RUNTIME_DIR=$d/rt XDG_CONFIG_HOME=$d/config XDG_CACHE_HOME=$d/cache XDG_STATE_HOME=$d/state XDG_DATA_HOME=$d/data PATH=$spath LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_SYSFS=$d/sys POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1"
	env -i $ENVV "$BIN/polaris" --headless >"$DIR/p.log" 2>&1 &
	P=$!
	for _ in $(seq 1 60); do
		env -i $ENVV "$CTL" status >/dev/null 2>&1 && break
		sleep 0.1
	done
	if ! env -i $ENVV "$CTL" status >/dev/null 2>&1; then
		die "compositor ($tag) did not start (see $DIR/p.log)"
	fi
	WD=$(sed -n 's/.*socket \([^)]*\)).*/\1/p' "$DIR/p.log" | tail -1)
	[ -n "$WD" ] || die "no Wayland socket in $DIR/p.log"
}
stop_polaris() {
	if [ -n "$P" ]; then
		kill "$P" 2>/dev/null
		wait "$P" 2>/dev/null
		P=""
	fi
}

ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 3 "$CTL" "$@"; }
probe() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$T/locktest" probe; }
vptr() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$VPTR" "$@"; }
shot() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 10 grim "$1" 2>/dev/null; }
status_json() { ctl --json status 2>/dev/null; }
wait_json() { # substring
	local i
	for i in $(seq 1 60); do
		status_json | grep -q "$1" && return 0
		sleep 0.1
	done
	return 1
}
wait_log() { # file substring
	local i
	for i in $(seq 1 60); do
		[ -f "$1" ] && grep -q "$2" "$1" && return 0
		sleep 0.1
	done
	return 1
}
pixcheck() { # file RRGGBB [tol]
	python3 - "$1" "$2" "${3:-3}" <<'PY'
import sys
from PIL import Image
path, hexv = sys.argv[1], sys.argv[2].lstrip('#')
tol = int(sys.argv[3])
want = tuple(int(hexv[i:i+2], 16) for i in (0, 2, 4))
im = Image.open(path).convert('RGB')
r, g, b = im.getpixel((im.width // 2, im.height // 2))
ok = all(abs(a - c) <= tol for a, c in zip((r, g, b), want))
print(f"{r},{g},{b} at {im.width}x{im.height}")
sys.exit(0 if ok else 1)
PY
}
pixunlike() { # file RRGGBB [tol]
	python3 - "$1" "$2" "${3:-3}" <<'PY'
import sys
from PIL import Image
path, hexv = sys.argv[1], sys.argv[2].lstrip('#')
tol = int(sys.argv[3])
bad = tuple(int(hexv[i:i+2], 16) for i in (0, 2, 4))
im = Image.open(path).convert('RGB')
r, g, b = im.getpixel((im.width // 2, im.height // 2))
ok = not all(abs(a - c) <= tol for a, c in zip((r, g, b), bad))
print(f"{r},{g},{b} at {im.width}x{im.height}")
sys.exit(0 if ok else 1)
PY
}
start_locker() { # logfile args...
	local log="$1"; shift
	env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 60 "$T/locktest" lock "$@" >"$log" 2>&1 &
	LP=$!
	LOCKPIDS="$LOCKPIDS $LP"
}

expect_locked_ipc_denied() { # description command...
	local desc="$1"; shift
	local out rc
	out=$(ctl "$@" 2>&1)
	rc=$?
	if [ "$rc" != "0" ] && printf '%s' "$out" | grep -q 'session is locked'; then
		note "$desc rejected while locked"
	else
		fail "$desc should be rejected while locked (rc=$rc): $out"
	fi
}

# ==========================================================================
# Phase 1: lock_enabled off (default)
# ==========================================================================
printf '== disabled ==\n'
start_polaris disabled "$BASE_CONFIG" "$T/bin:/usr/local/bin:/usr/bin:/bin"
PR=$(probe)
case "$PR" in
	*manager=0*) note "ext-session-lock manager not advertised when disabled" ;;
	*) fail "manager global present while disabled: $PR" ;;
esac
SJ=$(status_json)
case "$SJ" in
	*'"lock_enabled":false'*'"locked":false'*) note "status JSON reports lock disabled" ;;
	*) fail "unexpected status JSON while disabled: $SJ" ;;
esac
ST=$(ctl status 2>/dev/null)
printf '%s' "$ST" | grep -q '^lock disabled' &&
	note "status text reports lock disabled" ||
	fail "status text missing 'lock disabled'"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" != "0" ] && printf '%s' "$OUT" | grep -q 'screen lock is disabled'; then
	note "lock request refused while disabled"
else
	fail "lock request should be refused while disabled (rc=$RC): $OUT"
fi
[ ! -e "$T/gtklock.log" ] && note "no locker spawned while disabled" ||
	fail "fake gtklock was spawned while disabled"

# Enabling via config write + reload must not create the manager mid-session.
OUT=$(ctl set-config lock_enabled on 2>&1); RC=$?
if [ "$RC" = "0" ]; then
	sleep 0.3
	PR=$(probe)
	SJ=$(status_json)
	if printf '%s' "$PR" | grep -q 'manager=0' &&
	   printf '%s' "$SJ" | grep -q '"lock_enabled":false' &&
	   grep -q 'takes effect after Polaris is restarted' "$DIR/p.log"; then
		note "reload with lock_enabled on warns and does not enable mid-session"
	else
		fail "reload enabled lock manager mid-session (probe=$PR status=$SJ)"
	fi
else
	fail "set-config lock_enabled on failed (rc=$RC): $OUT"
fi
stop_polaris

# ==========================================================================
# Phase 2: lock_enabled on — spawn, lock, coverage, isolation, unlock, abandon
# ==========================================================================
printf '== enabled ==\n'
start_polaris enabled "$BASE_CONFIG
lock_enabled = on" "$T/bin:/usr/local/bin:/usr/bin:/bin"
PR=$(probe)
case "$PR" in
	*manager=1*) note "ext-session-lock manager advertised when enabled" ;;
	*) fail "manager global missing while enabled: $PR" ;;
esac
SJ=$(status_json)
case "$SJ" in
	*'"lock_enabled":true'*'"locked":false'*) note "status JSON reports unlocked and enabled" ;;
	*) fail "unexpected status JSON while enabled: $SJ" ;;
esac
ST=$(ctl status 2>/dev/null)
printf '%s' "$ST" | grep -q '^lock unlocked' &&
	note "status text reports lock unlocked" ||
	fail "status text missing 'lock unlocked'"

# IPC lock spawns gtklock -d when available.
rm -f "$T/gtklock.log" "$T/swaylock.log"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ]; then
	if wait_log "$T/gtklock.log" 'gtklock -d'; then
		note "ctl lock spawns gtklock -d"
	else
		fail "fake gtklock did not log '-d': $(cat "$T/gtklock.log" 2>/dev/null)"
	fi
else
	fail "ctl lock failed while enabled (rc=$RC): $OUT"
fi
[ ! -e "$T/swaylock.log" ] && note "gtklock preferred over swaylock" ||
	fail "swaylock spawned despite gtklock being present"
wait_json '"locked":false' || fail "fake locker unexpectedly changed lock state"

LOCK1="$DIR/lock1.log"
start_locker "$LOCK1" --color 30f060
if wait_json '"locked":true' && wait_log "$LOCK1" 'EVENT configure'; then
	note "lock client engaged session lock"
else
	fail "session did not lock (log: $(cat "$LOCK1" 2>/dev/null))"
fi
sleep 0.3
shot "$T/artifacts/locked.png"
PV=$(pixcheck "$T/artifacts/locked.png" 30f060 3); PRC=$?
[ "$PRC" = "0" ] && note "lock surface covers output ($PV)" ||
	fail "locked screenshot not lock color: $PV"
ST=$(ctl status 2>/dev/null)
printf '%s' "$ST" | grep -q '^lock locked' &&
	note "status text reports lock locked" ||
	fail "status text missing 'lock locked'"

OUT=$(env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$T/locktest" lock --color 000000 --expect-finished 2>&1); RC=$?
if [ "$RC" = "0" ] && printf '%s' "$OUT" | grep -q 'EVENT finished' &&
   ! printf '%s' "$OUT" | grep -q 'EVENT locked'; then
	note "second locker rejected with finished"
else
	fail "second locker not rejected cleanly (rc=$RC): $OUT"
fi
wait_json '"locked":true' && note "session remains locked after second attempt" ||
	fail "session unlocked after rejected second locker"

# Read-only IPC still works.
for c in "version" "windows" "pinned" "notifications"; do
	OUT=$(ctl $c 2>&1); RC=$?
	[ "$RC" = "0" ] && note "read-only IPC '$c' allowed while locked" ||
		fail "read-only IPC '$c' failed while locked (rc=$RC): $OUT"
done
expect_locked_ipc_denied "tiling" tiling on
expect_locked_ipc_denied "reload" reload
expect_locked_ipc_denied "lock" lock
expect_locked_ipc_denied "focus" focus next
expect_locked_ipc_denied "workspace switch" workspace 2
expect_locked_ipc_denied "screenshot" screenshot "$DIR/should-not.png"
[ ! -e "$DIR/should-not.png" ] && note "no screenshot written while locked" ||
	fail "screenshot file created while locked"

if [ -n "$VPTR" ]; then
	vptr click 640 360 >/dev/null 2>&1
	sleep 0.3
	if grep -q 'EVENT ptr-enter' "$LOCK1" && grep -q 'EVENT ptr-button' "$LOCK1"; then
		note "pointer events routed to lock surface"
	else
		fail "lock surface did not receive pointer events: $(cat "$LOCK1")"
	fi
fi

kill -USR1 "$LP" 2>/dev/null
if wait_json '"locked":false' && wait_log "$LOCK1" 'EVENT unlocked'; then
	note "lock client unlocked session"
else
	fail "session did not unlock (log: $(cat "$LOCK1" 2>/dev/null))"
fi
wait "$LP" 2>/dev/null
sleep 0.3
shot "$T/artifacts/unlocked.png"
PV=$(pixunlike "$T/artifacts/unlocked.png" 30f060 3); PRC=$?
[ "$PRC" = "0" ] && note "desktop restored after unlock ($PV)" ||
	fail "unlocked screenshot still lock color: $PV"
OUT=$(ctl tiling on 2>&1); RC=$?
[ "$RC" = "0" ] && note "IPC mutations allowed again after unlock" ||
	fail "IPC still restricted after unlock (rc=$RC): $OUT"
ctl tiling off >/dev/null 2>&1

# Abandon: client dies while locked.
LOCK3="$DIR/lock3.log"
start_locker "$LOCK3" --color 2040ff
if wait_json '"locked":true' && wait_log "$LOCK3" 'EVENT configure'; then
	note "second lock session engaged"
else
	fail "abandon setup did not lock"
fi
sleep 0.3
shot "$T/artifacts/abandon-before.png"
PV=$(pixcheck "$T/artifacts/abandon-before.png" 2040ff 3); PRC=$?
[ "$PRC" = "0" ] && note "abandon test lock surface visible ($PV)" ||
	fail "abandon test lock color missing: $PV"
kill -9 "$LP" 2>/dev/null
wait "$LP" 2>/dev/null
sleep 0.5
wait_json '"locked":true' && note "session stays locked after locker death" ||
	fail "session unlocked after locker death"
sleep 0.4
wait_json '"locked":true' || fail "lock lifted shortly after locker death"
shot "$T/artifacts/abandon-after.png"
PV=$(pixcheck "$T/artifacts/abandon-after.png" 380808 4); PRC=$?
[ "$PRC" = "0" ] && note "abandoned lock shows dark red backdrop ($PV)" ||
	fail "abandoned lock backdrop not dark red: $PV"
expect_locked_ipc_denied "tiling during abandoned lock" tiling on

# Replacement locker takes over an abandoned lock.
LOCK4="$DIR/lock4.log"
start_locker "$LOCK4" --color 30f060
if wait_json '"locked":true' && wait_log "$LOCK4" 'EVENT configure'; then
	note "replacement locker took over abandoned session"
else
	fail "replacement locker failed (log: $(cat "$LOCK4" 2>/dev/null))"
fi
sleep 0.3
shot "$T/artifacts/replaced.png"
PV=$(pixcheck "$T/artifacts/replaced.png" 30f060 3); PRC=$?
[ "$PRC" = "0" ] && note "replacement lock surface covers output ($PV)" ||
	fail "replacement lock color missing: $PV"
kill -USR1 "$LP" 2>/dev/null
if wait_json '"locked":false'; then
	note "replacement locker unlocked session"
else
	fail "replacement locker did not unlock"
fi
wait "$LP" 2>/dev/null
sleep 0.3
shot "$T/artifacts/after-replace.png"
PV=$(pixunlike "$T/artifacts/after-replace.png" 30f060 3); PRC=$?
[ "$PRC" = "0" ] && note "desktop restored after replacement unlock ($PV)" ||
	fail "desktop still lock color after replacement unlock: $PV"
stop_polaris

# ==========================================================================
# Phase 3: swaylock fallback and no-locker error
# ==========================================================================
printf '== swaylock fallback ==\n'
MIN_CONFIG='session_restore = off
xwayland = off
theme = black
palette = moss
glass = off
bar = off
window_animation_ms = 0
tiling = off
lock_enabled = on'
rm -f "$T/gtklock.log" "$T/swaylock.log"
start_polaris sway "$MIN_CONFIG" "$T/bin-sway"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ] && wait_log "$T/swaylock.log" '^swaylock'; then
	if grep -q -- '-d' "$T/swaylock.log"; then
		fail "swaylock spawned with gtklock-only -d flag: $(cat "$T/swaylock.log")"
	else
		note "ctl lock falls back to swaylock without -d"
	fi
else
	fail "swaylock fallback failed (rc=$RC): $OUT"
fi
stop_polaris

printf '== no locker ==\n'
start_polaris nolocker "$MIN_CONFIG" "$T/bin-empty"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" != "0" ] && printf '%s' "$OUT" | grep -q 'cannot start locker'; then
	note "missing locker reported clearly"
else
	fail "missing locker should return cannot start locker (rc=$RC): $OUT"
fi
wait_json '"locked":false' || fail "missing locker changed lock state"
stop_polaris

if [ "$fail_count" = "0" ]; then
	printf 'All lock tests passed.\n'
	exit 0
else
	printf '%d lock test(s) failed.\n' "$fail_count"
	exit 1
fi
