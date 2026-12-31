#!/bin/bash
# Polaris screen-lock regression (ext-session-lock-v1): disabled/enabled
# gating, native polaris-lock (PAM auth, wrong/correct password, power menu,
# locked IPC restrictions), compositor lock-server isolation via the test
# locker (second-locker rejection, pointer routing, client-death abandonment,
# replacement), gtklock/swaylock fallback when the native client is absent,
# and the no-locker error. Runs headless with isolated HOME/XDG and never
# touches a live session.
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
mkdir -p "$T"/{bin,bin-nonnative,bin-gtk,bin-sway,bin-empty,pam,artifacts}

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

VKEY=""
VKXML="$ROOT/protocols/wlr-virtual-keyboard-unstable-v1.xml"
if [ -f "$VKXML" ] && command -v pkg-config >/dev/null 2>&1; then
	if wayland-scanner client-header "$VKXML" "$T/vk-client.h" 2>/dev/null &&
	   wayland-scanner private-code "$VKXML" "$T/vk-protocol.c" 2>/dev/null; then
		sed 's#wlr-virtual-keyboard-unstable-v1-client-protocol.h#vk-client.h#' \
			"$ROOT/scripts/vkey.c" >"$T/vkey.c"
		if cc -O2 -I"$T" $(pkg-config --cflags wayland-client xkbcommon) "$T/vkey.c" \
			"$T/vk-protocol.c" -o "$T/vkey" \
			$(pkg-config --libs wayland-client xkbcommon) 2>/dev/null; then
			VKEY="$T/vkey"
		fi
	fi
fi
[ -n "$VKEY" ] || skip "virtual keyboard helper unavailable; password checks skipped"

# Test-only PAM module: accepts only the throwaway test string, returns
# PAM_AUTH_ERR otherwise. Never installed; only the temporary conf dir uses it.
cc -shared -fPIC -O2 -Wall -Wextra "$ROOT/tests/pam_locktest.c" \
	-o "$T/pam_locktest.so" -lpam || die "test PAM module build failed"
cat >"$T/pam/polaris-lock-test" <<EOF
auth required $T/pam_locktest.so starlight
account required pam_permit.so
session required pam_permit.so
EOF

# Native polaris-lock wrapper: records the spawn and points PAM at the temp
# test service. The compositor finds it through PATH like any other locker.
cat >"$T/bin/polaris-lock" <<EOF
#!/bin/sh
echo "polaris-lock \$*" >>"$T/native.log"
exec "$BIN/polaris-lock" --pam-service polaris-lock-test --pam-conf-dir "$T/pam" "\$@"
EOF
chmod +x "$T/bin/polaris-lock"

# Fake lockers that record their argv and exit without connecting.
for d in "$T/bin" "$T/bin-nonnative" "$T/bin-sway"; do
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
rm -f "$T/bin-nonnative/polaris-lock" "$T/bin-sway/gtklock"
cp "$T/bin/swaylock" "$T/bin-gtk/" 2>/dev/null || true
rm -f "$T/bin-gtk/swaylock"
cp "$T/bin/gtklock" "$T/bin-gtk/gtklock"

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

start_polaris() { # tag config_text path
	local tag="$1" cfg="$2" spath="$3"
	local d="$T/$tag"
	mkdir -p "$d"/{home,rt,config/polaris,cache,state,data}
	chmod 700 "$d/rt"
	printf '%s\n' "$cfg" >"$d/config/polaris/config"
	DIR="$d"
	ENVV="HOME=$d/home XDG_RUNTIME_DIR=$d/rt XDG_CONFIG_HOME=$d/config XDG_CACHE_HOME=$d/cache XDG_STATE_HOME=$d/state XDG_DATA_HOME=$d/data PATH=$spath LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_SYSFS=$d/sys POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1 POLARIS_LOG_FILE=$d/p.log"
	env -i $ENVV "$BIN/polaris" --headless >"$DIR/p.log" 2>&1 &
	P=$!
	# polaris-ctl status exits 0 with a cached state when no compositor is
	# running, so readiness must watch the live IPC socket instead.
	local i
	for i in $(seq 1 150); do
		[ -S "$d/rt/polaris/ipc.sock" ] && break
		kill -0 "$P" 2>/dev/null || break
		sleep 0.1
	done
	[ -S "$d/rt/polaris/ipc.sock" ] || die "compositor ($tag) did not start (see $DIR/p.log)"
	sleep 0.3
	WD=$(sed -n 's/.*socket \([^)]*\)).*/\1/p' "$DIR/p.log" | tail -1)
	[ -n "$WD" ] || die "no Wayland socket in $DIR/p.log"
}
stop_polaris() {
	if [ -n "$P" ]; then
		kill "$P" 2>/dev/null
		wait "$P" 2>/dev/null
		P=""
	fi
	sleep 0.2
}

ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$CTL" "$@"; }
probe() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$T/locktest" probe; }
# Helpers live outside the compositor's restricted PATH, so give them a
# normal PATH while keeping the isolated HOME/XDG environment.
vptr() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$VPTR" "$@"; }
vkey() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 20 "$VKEY" "$@"; }
shot() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 10 grim "$1" 2>/dev/null; }
status_json() { ctl status --json 2>/dev/null; }
wait_json() { # substring
	local i
	for i in $(seq 1 100); do
		status_json | grep -q "$1" && return 0
		sleep 0.1
	done
	return 1
}
# Layout coordinates for the native phase are read from polaris-lock itself
# so pointer clicks follow the layout instead of hardcoded positions.
lay() { env -i $ENVV "$TIMEOUT" 5 "$BIN/polaris-lock" --print-layout 1280 720 | sed -n "s/^$1=//p"; }
layxy() { lay "$1" | awk -F, '{printf "%d %d", $1 + 0.5, $2 + 0.5}'; }
wait_log() { # file substring
	local i
	for i in $(seq 1 100); do
		[ -f "$1" ] && grep -q "$2" "$1" && return 0
		sleep 0.1
	done
	return 1
}
wait_gone() { # file substring
	local i
	for i in $(seq 1 100); do
		grep -q "$2" "$1" 2>/dev/null || return 0
		sleep 0.1
	done
	return 1
}
count_log() { grep -c "$2" "$1" 2>/dev/null || true; }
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
[ ! -e "$T/native.log" ] && note "no native locker spawned while disabled" ||
	fail "polaris-lock was spawned while disabled"
[ ! -e "$T/gtklock.log" ] && note "no fallback locker spawned while disabled" ||
	fail "fallback locker was spawned while disabled"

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
# Phase 2: native polaris-lock end to end (headless, temp PAM service)
# ==========================================================================
NATIVE=0
[ -x "$BIN/polaris-lock" ] && NATIVE=1
if [ "$NATIVE" = "1" ] && [ -n "$VKEY" ] && [ -n "$VPTR" ]; then
	printf '== native polaris-lock ==\n'
	rm -f "$T/native.log" "$T/gtklock.log" "$T/swaylock.log"
	start_polaris native "$BASE_CONFIG
lock_enabled = on
lock_quote = Test quote" "$T/bin:/usr/bin:/bin"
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

	OUT=$(ctl lock 2>&1); RC=$?
	if [ "$RC" = "0" ] && wait_log "$T/native.log" 'polaris-lock' &&
	   wait_json '"locked":true' && wait_log "$DIR/p.log" 'lock: engaged session lock'; then
		note "ctl lock launches native polaris-lock and engages the lock"
	else
		fail "native lock did not engage (rc=$RC out=$OUT native=$(cat "$T/native.log" 2>/dev/null))"
	fi
	[ ! -e "$T/gtklock.log" ] && [ ! -e "$T/swaylock.log" ] &&
		note "native locker preferred over gtklock/swaylock" ||
		fail "fallback locker spawned although polaris-lock exists"
	ST=$(ctl status 2>/dev/null)
	printf '%s' "$ST" | grep -q '^lock locked' &&
		note "status text reports lock locked" ||
		fail "status text missing 'lock locked'"
	wait_log "$DIR/p.log" 'lock surface configured' &&
		note "native lock surface configured for the output" ||
		fail "lock surface never configured: $(tail -n 5 "$DIR/p.log")"
	wait_log "$DIR/p.log" 'session locked on 1 output' &&
		note "native client locked the output" ||
		fail "native client did not report locking"

	SEAL_XY=$(layxy seal)
	POWER_XY=$(layxy power)
	MENU0_XY=$(layxy "menu-item-0")
	OK_XY=$(layxy "confirm-ok")
	if [ -n "$SEAL_XY" ] && [ -n "$POWER_XY" ] && [ -n "$MENU0_XY" ] && [ -n "$OK_XY" ]; then
		note "click coordinates come from --print-layout (seal=$SEAL_XY power=$POWER_XY menu=$MENU0_XY ok=$OK_XY)"
	else
		fail "polaris-lock --print-layout did not report click coordinates (seal='$SEAL_XY' power='$POWER_XY' menu='$MENU0_XY' ok='$OK_XY')"
	fi

	# Idle behaviour: the vblank-aligned (30 fps) ambient seal animation plus the 0.5 s stats
	# refresh must stay cheap (only small regions are repainted, so the CPU
	# cost is a few percent of one core at most).
	if wait_log "$DIR/p.log" 'lock surface configured'; then
		sleep 1.0
		CP=$(pgrep -P "$P" -f 'polaris-lock' | head -1)
		if [ -n "$CP" ]; then
			T0=$(awk '{print $14 + $15}' "/proc/$CP/stat" 2>/dev/null)
			sleep 3
			T1=$(awk '{print $14 + $15}' "/proc/$CP/stat" 2>/dev/null)
			RSS=$(awk '/VmRSS/{print $2}' "/proc/$CP/status" 2>/dev/null)
			DT=$(( ${T1:-0} - ${T0:-0} ))
			if [ "$DT" -le 15 ] && [ "${RSS:-999999}" -le 200000 ]; then
				note "idle lock client is light with vblank-paced ambient animation and 0.5 s stats (cpu_ticks_3s=$DT rss_kb=$RSS)"
			else
				fail "idle lock client too heavy (cpu_ticks_3s=$DT rss_kb=$RSS)"
			fi
		else
			skip "native client pid not found for idle sample"
		fi
	fi

	# Second locker rejected while the native lock is active.
	OUT=$(env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$T/locktest" lock --color 000000 --expect-finished 2>&1); RC=$?
	if [ "$RC" = "0" ] && printf '%s' "$OUT" | grep -q 'EVENT finished' &&
	   ! printf '%s' "$OUT" | grep -q 'EVENT locked'; then
		note "second locker rejected with finished"
	else
		fail "second locker not rejected cleanly (rc=$RC): $OUT"
	fi
	wait_json '"locked":true' && note "session remains locked after second attempt" ||
		fail "session unlocked after rejected second locker"

	# Read-only IPC still works; mutations stay blocked.
	for c in "version" "status" "frame-times"; do
		OUT=$(ctl $c 2>&1); RC=$?
		[ "$RC" = "0" ] && note "read-only IPC '$c' allowed while locked" ||
			fail "read-only IPC '$c' failed while locked (rc=$RC): $OUT"
	done
	for c in "windows" "notifications" "clipboard" "subscribe"; do
		expect_locked_ipc_denied "sensitive IPC '$c'" $c
	done
	expect_locked_ipc_denied "tiling" tiling on
	expect_locked_ipc_denied "reload" reload
	expect_locked_ipc_denied "lock" lock
	expect_locked_ipc_denied "focus" focus next
	expect_locked_ipc_denied "workspace switch" workspace 2
	expect_locked_ipc_denied "screenshot" screenshot "$DIR/should-not.png"
	[ ! -e "$DIR/should-not.png" ] && note "no screenshot written while locked" ||
		fail "screenshot file created while locked"
	expect_locked_ipc_denied "unconfirmed power" power suspend

	shot "$T/artifacts/native-locked.png"
	PV=$(pixunlike "$T/artifacts/native-locked.png" 0d1510 24); PRC=$?
	[ "$PRC" = "0" ] && note "native lock surface is rendered ($PV)" ||
		fail "native lock screenshot looks blank/theme-only: $PV"

	# Scrolling (mouse wheel or two-finger swipe) opens the prompt and
	# focuses the password input; Esc hides it again without unlocking.
	PR0=$(count_log "$DIR/p.log" 'password prompt revealed')
	vptr scroll 640 420 -3 >/dev/null 2>&1
	sleep 0.4
	PR1=$(count_log "$DIR/p.log" 'password prompt revealed')
	if [ "$PR1" -gt "$PR0" ]; then
		note "scrolling opens the focused password prompt"
	else
		fail "scroll did not reveal the password prompt"
	fi
	shot "$T/artifacts/native-focus.png"
	PV=$(pixunlike "$T/artifacts/native-focus.png" 0d1510 24); PRC=$?
	[ "$PRC" = "0" ] && note "focused prompt frame is rendered ($PV)" ||
		fail "focused prompt screenshot looks blank/theme-only: $PV"
	vkey key Escape >/dev/null 2>&1
	sleep 0.4
	wait_json '"locked":true' && note "Esc hides the prompt and keeps the session locked" ||
		fail "Esc on the open prompt unlocked the session"

	# Pointer: clicking the seal also reveals the password prompt.
	PR0=$(count_log "$DIR/p.log" 'password prompt revealed')
	vptr click $SEAL_XY >/dev/null 2>&1
	sleep 0.4
	PR1=$(count_log "$DIR/p.log" 'password prompt revealed')
	if [ "$PR1" -gt "$PR0" ]; then
		note "clicking the seal reveals the password prompt"
	else
		fail "seal click did not reveal prompt"
	fi

	# Wrong password is denied and keeps the session locked.
	vkey type wrongpass >/dev/null 2>&1
	vkey key Return >/dev/null 2>&1
	if wait_log "$DIR/p.log" 'authentication failed (attempt 1,'; then
		note "wrong password rejected (generic message, attempt logged)"
	else
		fail "wrong password did not report failure: $(grep 'polaris-lock' "$DIR/p.log" | tail -n 5)"
	fi
	wait_json '"locked":true' && note "session stays locked after wrong password" ||
		fail "session unlocked after wrong password"
	shot "$T/artifacts/native-wrong.png"
	PV=$(pixunlike "$T/artifacts/native-wrong.png" 0d1510 24); PRC=$?
	[ "$PRC" = "0" ] && note "lock screen still rendered after wrong password ($PV)" ||
		fail "lock screen blank after wrong password: $PV"

	# Correct password unlocks; desktop and mutations come back.
	vkey type starlight >/dev/null 2>&1
	vkey key Return >/dev/null 2>&1
	if wait_log "$DIR/p.log" 'authentication succeeded; unlocking session'; then
		note "correct password accepted"
	else
		fail "correct password not accepted: $(grep 'polaris-lock' "$DIR/p.log" | tail -n 5)"
	fi
	wait_json '"locked":false' && note "session unlocked after authentication" ||
		fail "session did not unlock after authentication"
	wait_log "$DIR/p.log" 'lock: session unlocked' &&
		note "compositor reports session unlocked" ||
		fail "compositor did not report unlock"
	wait_log "$DIR/p.log" 'polaris-lock exiting' &&
		note "native lock client exited cleanly" ||
		fail "native lock client did not exit"
	OUT=$(ctl tiling on 2>&1); RC=$?
	[ "$RC" = "0" ] && note "IPC mutations allowed again after unlock" ||
		fail "IPC still restricted after unlock (rc=$RC): $OUT"
	ctl tiling off >/dev/null 2>&1

	# Power menu while locked: pointer opens menu, Suspend, confirm executes.
	ctl lock >/dev/null 2>&1
	if wait_json '"locked":true' && wait_log "$DIR/p.log" 'lock surface configured'; then
		note "native lock re-engaged for power-menu test"
	else
		fail "native lock did not re-engage"
	fi
	sleep 0.4
	vptr click $POWER_XY >/dev/null 2>&1
	sleep 0.3
	vptr click $MENU0_XY >/dev/null 2>&1
	sleep 0.3
	shot "$T/artifacts/native-power-confirm.png"
	vptr click $OK_XY >/dev/null 2>&1
	if wait_log "$DIR/p.log" 'power (test block): suspend requested'; then
		note "confirmed Suspend from the power menu reaches the blocked power action"
	else
		fail "power menu confirm did not request suspend"
	fi
	wait_log "$DIR/p.log" 'power action requested: suspend' &&
		note "lock client reports the confirmed power action" ||
		fail "lock client did not report the power action"
	wait_json '"locked":true' && note "power menu leaves the session locked" ||
		fail "session unlocked from power menu"

	# Enter cancels a confirmation dialog without confirming.
	CT0=$(count_log "$DIR/p.log" 'power (test block): suspend requested')
	vptr click $POWER_XY >/dev/null 2>&1
	sleep 0.3
	vptr click $MENU0_XY >/dev/null 2>&1
	sleep 0.3
	vkey key Return >/dev/null 2>&1
	sleep 0.5
	CT1=$(count_log "$DIR/p.log" 'power (test block): suspend requested')
	if [ "$CT0" = "$CT1" ] && wait_json '"locked":true'; then
		note "Enter cancels the confirmation dialog without acting"
	else
		fail "Enter on confirmation dialog acted or unlocked (before=$CT0 after=$CT1)"
	fi

	# Typing on the seal screen reveals the prompt and unlocks (no click).
	vkey type starlight >/dev/null 2>&1
	vkey key Return >/dev/null 2>&1
	if wait_json '"locked":false' && wait_log "$DIR/p.log" 'lock: session unlocked'; then
		note "typing on the seal screen unlocks after PAM authentication"
	else
		fail "typing on the seal screen did not unlock"
	fi
	wait_log "$DIR/p.log" 'polaris-lock exiting' && sleep 0.2

	# No typed secret may appear in any log.
	SEC=$(grep -c 'starlight\|wrongpass' "$DIR/p.log" "$T/native.log" 2>/dev/null | awk -F: '{s+=$2} END{print s+0}')
	[ "$SEC" = "0" ] && note "typed passwords never appear in logs" ||
		fail "typed password leaked into logs ($SEC matches)"
	stop_polaris
else
	skip "native polaris-lock or virtual input helper unavailable; native phase skipped"
fi

# ==========================================================================
# Phase 3: compositor lock-server isolation via locktest (native absent)
# ==========================================================================
printf '== lock server (test locker, native absent) ==\n'
rm -f "$T/gtklock.log" "$T/swaylock.log" "$T/native.log"
start_polaris server "$BASE_CONFIG
lock_enabled = on" "$T/bin-nonnative"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ]; then
	if wait_log "$T/gtklock.log" 'gtklock -d'; then
		note "without polaris-lock, ctl lock falls back to gtklock -d"
	else
		fail "fake gtklock did not log '-d': $(cat "$T/gtklock.log" 2>/dev/null)"
	fi
else
	fail "ctl lock failed while enabled (rc=$RC): $OUT"
fi
[ ! -e "$T/swaylock.log" ] && note "gtklock preferred over swaylock" ||
	fail "swaylock spawned despite gtklock being present"
[ ! -e "$T/native.log" ] && note "native locker not used when absent from PATH" ||
	fail "native locker invoked from a path without it"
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

for c in "version" "status" "frame-times"; do
	OUT=$(ctl $c 2>&1); RC=$?
	[ "$RC" = "0" ] && note "read-only IPC '$c' allowed while locked" ||
		fail "read-only IPC '$c' failed while locked (rc=$RC): $OUT"
done
for c in "windows" "notifications" "clipboard" "subscribe"; do
	expect_locked_ipc_denied "sensitive IPC '$c'" $c
done
expect_locked_ipc_denied "tiling" tiling on
expect_locked_ipc_denied "reload" reload
expect_locked_ipc_denied "lock" lock
expect_locked_ipc_denied "focus" focus next
expect_locked_ipc_denied "workspace switch" workspace 2
expect_locked_ipc_denied "screenshot" screenshot "$DIR/should-not.png"
[ ! -e "$DIR/should-not.png" ] && note "no screenshot written while locked" ||
	fail "screenshot file created while locked"
expect_locked_ipc_denied "unconfirmed power" power suspend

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
# Phase 4: fallback order without native client, and no-locker error
# ==========================================================================
printf '== fallback lockers ==\n'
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

rm -f "$T/gtklock.log" "$T/swaylock.log"
start_polaris gtkonly "$MIN_CONFIG" "$T/bin-gtk"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ] && wait_log "$T/gtklock.log" 'gtklock -d'; then
	[ ! -e "$T/swaylock.log" ] && note "gtklock path alone spawns gtklock -d" ||
		fail "swaylock spawned although gtklock exists"
else
	fail "gtklock fallback failed (rc=$RC): $OUT"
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

# ==========================================================================
# Phase 5: locker supervision (crash respawn, fallback locker, retry exhaustion)
# ==========================================================================
printf '== locker supervision ==\n'

# A dying native locker is respawned automatically while the session stays locked.
start_polaris supervision "$MIN_CONFIG" "$T/bin"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ] && wait_json '"locked":true' && wait_log "$DIR/p.log" 'session locked on'; then
	LPID=$(sed -n 's/.*lock: launched .* (pid \([0-9]*\)).*/\1/p' "$DIR/p.log" | tail -1)
	[ -n "$LPID" ] || fail "could not find native locker pid in log"
	kill -9 "$LPID" 2>/dev/null
	if wait_log "$DIR/p.log" 'launching locker (attempt 1/3)' &&
	   wait_log "$DIR/p.log" 'replaced abandoned session lock'; then
		NPID=$(sed -n 's/.*lock: launched .* (pid \([0-9]*\)).*/\1/p' "$DIR/p.log" | tail -1)
		if [ -n "$NPID" ] && [ "$NPID" != "$LPID" ] && kill -0 "$NPID" 2>/dev/null; then
			note "killed locker respawned automatically (pid $LPID -> $NPID)"
		else
			fail "replacement locker pid invalid ($LPID -> $NPID)"
		fi
	else
		fail "locker recovery logs missing: $(grep -c 'locker:' "$DIR/p.log")"
	fi
	wait_json '"locked":true' && note "session stayed locked through locker crash and recovery" ||
		fail "session unlocked during locker recovery"
	sleep 0.3
	shot "$T/artifacts/supervision.png"
	PV=$(pixunlike "$T/artifacts/supervision.png" 380808 6); PRC=$?
	[ "$PRC" = "0" ] && note "recovered locker shows lock UI, not fallback red ($PV)" ||
		fail "recovered locker still on fallback red: $PV"
	kill "$NPID" 2>/dev/null
else
	fail "supervision setup failed (rc=$RC): $OUT"
fi
stop_polaris

# When the native locker keeps failing, the final retry uses gtklock/swaylock.
mkdir -p "$T/bin-failnative" "$T/bin-failfallback"
cat >"$T/bin-failnative/polaris-lock" <<'EOF'
#!/bin/sh
exit 1
EOF
chmod +x "$T/bin-failnative/polaris-lock"
cp "$T/bin-failnative/polaris-lock" "$T/bin-failfallback/polaris-lock"
cat >"$T/bin-failfallback/gtklock" <<EOF
#!/bin/sh
echo "gtklock \$*" >>"$T/gtklock.log"
exec "$T/locktest" lock
EOF
chmod +x "$T/bin-failfallback/gtklock"
rm -f "$T/gtklock.log"

start_polaris fallbacklock "$MIN_CONFIG" "$T/bin-failfallback"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ] && wait_log "$DIR/p.log" 'final.*fallback locker\|fallback locker' &&
   wait_log "$T/gtklock.log" '^gtklock'; then
	wait_json '"locked":true' && note "final retry fell back to gtklock after native failures" ||
		fail "fallback locker did not engage session lock"
	wait_log "$DIR/p.log" 'engaged session lock' && note "fallback locker locked the session" ||
		fail "fallback locker did not engage the session lock"
else
	fail "fallback locker path failed (rc=$RC): $(tail -5 "$DIR/p.log" 2>/dev/null | tr '\n' ' ')"
fi
stop_polaris

# Without any alternative locker, retries stop and the dark red backdrop stays.
start_polaris failnative "$MIN_CONFIG" "$T/bin-failnative"
OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ]; then
	if wait_log "$DIR/p.log" 'locker could not be started after 3 retries'; then
		note "retry exhaustion logged clearly"
	else
		fail "retry exhaustion not logged: $(tail -6 "$DIR/p.log" 2>/dev/null | tr '\n' ' ')"
	fi
	wait_log "$DIR/p.log" 'exited with status 1' && note "locker exit reason logged" ||
		fail "locker exit status not logged"
	wait_json '"locked":true' && note "session stays locked after retry exhaustion" ||
		fail "session unlocked after retry exhaustion"
	sleep 0.2
	shot "$T/artifacts/exhausted.png"
	PV=$(pixcheck "$T/artifacts/exhausted.png" 380808 4); PRC=$?
	[ "$PRC" = "0" ] && note "exhausted recovery keeps dark red locked backdrop ($PV)" ||
		fail "exhausted recovery backdrop not dark red: $PV"
else
	fail "lock request failed unexpectedly (rc=$RC): $OUT"
fi
stop_polaris

if [ "$fail_count" = "0" ]; then
	printf 'All lock tests passed.\n'
	exit 0
else
	printf '%d lock test(s) failed.\n' "$fail_count"
	exit 1
fi
