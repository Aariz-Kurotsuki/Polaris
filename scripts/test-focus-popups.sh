#!/bin/bash
# Focus regression (U6): focus_popups + entry-based follow focus.
#
# Covers:
#  - focus_policy = follow focuses the window the pointer enters
#  - with focus_popups = on and focus_stealing = high, a new window takes focus
#  - follow focus is entry-based: moving the pointer inside the window it was
#    already over keeps the new popup focused
#  - entering a different window switches focus, re-entering switches back
#  - focus_popups = off keeps the old focus_stealing behaviour
#  - with focus_policy = click, focus_popups = on still focuses a new window
#
# Runs headless with isolated HOME/XDG and never touches a live session.
# Usage: scripts/test-focus-popups.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN=${POLARIS_BUILD_DIR:-$ROOT/build}
CTL="$BIN/polaris-ctl"
[ -x "$BIN/polaris" ] || { echo "SKIP: $BIN/polaris not built"; exit 0; }
[ -x "$CTL" ] || { echo "SKIP: $BIN/polaris-ctl not built"; exit 0; }
command -v jq >/dev/null 2>&1 || { echo "SKIP: jq unavailable"; exit 0; }
command -v wayland-scanner >/dev/null 2>&1 || { echo "SKIP: wayland-scanner unavailable"; exit 0; }
command -v cc >/dev/null 2>&1 || { echo "SKIP: cc unavailable"; exit 0; }
command -v pkg-config >/dev/null 2>&1 || { echo "SKIP: pkg-config unavailable"; exit 0; }
pkg-config --exists wayland-client 2>/dev/null || { echo "SKIP: wayland-client dev files unavailable"; exit 0; }

XDGXML=""
for p in /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml \
	/usr/share/wayland-protocols/xdg-shell.xml; do
	[ -f "$p" ] && { XDGXML=$p; break; }
done
[ -n "$XDGXML" ] || { echo "SKIP: xdg-shell.xml unavailable"; exit 0; }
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

T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-focus.XXXXXX") || { echo "FATAL: mktemp failed"; exit 2; }
mkdir -p "$T"/{home,rt,config/polaris,cache,state} || { echo "FATAL: mkdir failed"; rm -rf "$T"; exit 2; }
chmod 700 "$T/rt"
cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
bar = off
window_animation_ms = 0
CFG
ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state PATH=/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_TEST_POWER_BLOCK=1 POLARIS_LOG_FILE=$T/polaris.log"

# Build the tiny Wayland helpers in the sandbox (not installed, not committed).
wayland-scanner client-header "$XDGXML" "$T/xdg-shell-client-protocol.h" 2>/dev/null || { echo "FATAL: xdg-shell client header failed"; rm -rf "$T"; exit 2; }
wayland-scanner private-code "$XDGXML" "$T/xdg-shell-protocol.c" 2>/dev/null || { echo "FATAL: xdg-shell protocol code failed"; rm -rf "$T"; exit 2; }
cc -O2 -I"$T" $(pkg-config --cflags wayland-client) "$ROOT/scripts/focusclient.c" \
	"$T/xdg-shell-protocol.c" -o "$T/focusclient" $(pkg-config --libs wayland-client) 2>/dev/null ||
	{ echo "FATAL: focusclient build failed"; rm -rf "$T"; exit 2; }
wayland-scanner client-header "$VPXML" "$T/vptr-client.h" 2>/dev/null || { echo "FATAL: vptr client header failed"; rm -rf "$T"; exit 2; }
wayland-scanner private-code "$VPXML" "$T/vptr-protocol.c" 2>/dev/null || { echo "FATAL: vptr protocol code failed"; rm -rf "$T"; exit 2; }
sed 's#wlr-virtual-pointer-unstable-v1-client-protocol.h#vptr-client.h#' "$ROOT/scripts/vptr.c" >"$T/vptr.c" || { echo "FATAL: vptr prepare failed"; rm -rf "$T"; exit 2; }
cc -O2 -I"$T" $(pkg-config --cflags wayland-client) "$T/vptr.c" \
	"$T/vptr-protocol.c" -o "$T/vptr" $(pkg-config --libs wayland-client) 2>/dev/null ||
	{ echo "FATAL: vptr build failed"; rm -rf "$T"; exit 2; }
FC="$T/focusclient"
VPTR="$T/vptr"

PIDS=""
CP=""
RUNS=0
cleanup() {
	for p in $PIDS; do kill "$p" 2>/dev/null; done
	wait 2>/dev/null
	[ -n "${CP:-}" ] && kill "$CP" 2>/dev/null
	if [ "${KEEP:-0}" = "1" ]; then
		printf 'kept: %s\n' "$T"
	else
		rm -rf "$T"
	fi
}
trap cleanup EXIT

start_comp() { # extra config lines...
	cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
bar = off
window_animation_ms = 0
tiling = off
focus_new_windows = on
focus_stealing = high
focus_rise_delay_ms = 0
CFG
	for kv in "$@"; do printf '%s\n' "$kv" >>"$T/config/polaris/config"; done
	LOGF="$T/polaris.log"
	rm -f "$T/rt"/wayland-* "$T/rt/polaris/ipc.sock" 2>/dev/null
	env -i $ENVV "$BIN/polaris" --headless --no-bar --no-desktop >"$LOGF" 2>&1 &
	CP=$!
	PIDS="$PIDS $CP"
	local i
	for i in $(seq 1 120); do
		[ -S "$T/rt/polaris/ipc.sock" ] && break
		kill -0 "$CP" 2>/dev/null || break
		sleep 0.1
	done
	if [ ! -S "$T/rt/polaris/ipc.sock" ]; then
		printf 'FATAL: compositor did not start\n'
		tail -20 "$LOGF" 2>/dev/null
		return 1
	fi
	WD=$(ls "$T/rt" 2>/dev/null | grep '^wayland-' | head -1)
	if [ -z "$WD" ]; then
		printf 'FATAL: no Wayland socket\n'
		tail -20 "$LOGF" 2>/dev/null
		return 1
	fi
}
stop_comp() {
	if [ -n "${CP:-}" ]; then
		kill -TERM "$CP" 2>/dev/null
		wait "$CP" 2>/dev/null
		RUNS=$((RUNS + 1))
		cp "$T/polaris.log" "$T/run-$RUNS.log" 2>/dev/null
		CP=""
		sleep 0.2
	fi
}
ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$CTL" "$@"; }
state() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$CTL" status --json 2>/dev/null | tail -1; }
focused() { state | jq -r '.focused'; }
win_json() { state | jq -c --argjson id "$1" '.windows[]?|select(.id==$id)'; }
spawn_win() { # varname expected-count
	env -i $ENVV WAYLAND_DISPLAY="$WD" "$FC" >/dev/null 2>&1 &
	local p=$!
	PIDS="$PIDS $p"
	eval "$1=$p"
	local i n
	for i in $(seq 1 100); do
		n=$(state 2>/dev/null | jq -r '.windows | length' 2>/dev/null)
		[ -n "$n" ] && [ "$n" -ge "$2" ] && return 0
		sleep 0.05
	done
	return 1
}
wait_id() { # zero-based index in id-sorted windows -> window id
	local i id
	for i in $(seq 1 80); do
		id=$(state | jq -r --argjson n "$1" '.windows | sort_by(.id) | .[$n].id // empty')
		[ -n "$id" ] && { echo "$id"; return 0; }
		sleep 0.05
	done
	return 1
}
geom() { # id -> "x y w h"
	local j
	j=$(win_json "$1")
	echo "$j" | jq -r '"\(.x) \(.y) \(.width) \(.height)"'
}
# The pointer hit point must be inside the client's own 64x64 buffer, so use
# an offset relative to the window's top-left corner rather than its center.
vptr() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 5 "$VPTR" "$@"; }

# ---------- 1: entry-based follow focus + focus_popups on ----------
if start_comp "focus_policy = follow" "focus_popups = on"; then
	spawn_win PA 1 || bad "A did not map"
	A=$(wait_id 0) || A=""
	spawn_win PB 2 || bad "B did not map"
	B=$(wait_id 1) || B=""
	if [ -z "$A" ] || [ -z "$B" ]; then
		bad "window ids missing (A='$A' B='$B')"
	else
		ctl resize "$A" 200 150 >/dev/null 2>&1
		ctl move "$A" 50 100 >/dev/null 2>&1
		ctl resize "$B" 200 150 >/dev/null 2>&1
		ctl move "$B" 400 100 >/dev/null 2>&1
		sleep 0.3
		read -r AX AY AW AH <<<"$(geom "$A")"
		read -r BX BY BW BH <<<"$(geom "$B")"
		ACX=$((AX + 20)); ACY=$((AY + 50))
		BCX=$((BX + 20)); BCY=$((BY + 50))
		vptr move "$ACX" "$ACY" >/dev/null 2>&1
		sleep 0.25
		[ "$(focused)" = "$A" ] && ok "follow: pointer entering A focused A" ||
			bad "follow: expected A ($A) focused, got $(focused)"
		spawn_win PC 3 || bad "C did not map"
		C=$(wait_id 2) || C=""
		if [ -z "$C" ]; then
			bad "window id for C missing"
		else
			ctl resize "$C" 200 150 >/dev/null 2>&1
			ctl move "$C" 750 100 >/dev/null 2>&1
			sleep 0.3
			[ "$(focused)" = "$C" ] && ok "focus_popups=on: new window C took focus with focus_stealing=high (was $A)" ||
				bad "focus_popups=on: expected C ($C) focused, got $(focused)"
			vptr move $((ACX + 6)) "$ACY" >/dev/null 2>&1
			sleep 0.25
			vptr move $((ACX - 6)) "$ACY" >/dev/null 2>&1
			sleep 0.25
			[ "$(focused)" = "$C" ] && ok "follow entry-based: moving pointer inside A kept focus on popup C" ||
				bad "follow entry-based: focus left C ($C) -> $(focused) while pointer stayed on A"
			vptr move "$BCX" "$BCY" >/dev/null 2>&1
			sleep 0.25
			[ "$(focused)" = "$B" ] && ok "follow entry-based: entering B switched focus to B" ||
				bad "follow entry-based: expected B ($B) focused after entering B, got $(focused)"
			vptr move "$ACX" "$ACY" >/dev/null 2>&1
			sleep 0.25
			[ "$(focused)" = "$A" ] && ok "follow entry-based: re-entering A switched focus to A" ||
				bad "follow entry-based: expected A ($A) focused after re-entering A, got $(focused)"
		fi
	fi
fi
stop_comp

# ---------- 2: focus_popups=off keeps old stealing behaviour ----------
if start_comp "focus_policy = click" "focus_popups = off"; then
	spawn_win PA 1 || bad "A did not map"
	A=$(wait_id 0) || A=""
	spawn_win PB 2 || bad "B did not map"
	B=$(wait_id 1) || B=""
	sleep 0.25
	if [ -n "$A" ] && [ -n "$B" ]; then
		[ "$(focused)" = "$A" ] && ok "focus_popups=off: B did not steal focus from A with focus_stealing=high" ||
			bad "focus_popups=off: expected A ($A) focused, got $(focused)"
	else
		bad "window ids missing (A='$A' B='$B')"
	fi
fi
stop_comp

# ---------- 3: focus_popups=on with click policy: new window takes focus ----------
if start_comp "focus_policy = click" "focus_popups = on"; then
	spawn_win PA 1 || bad "A did not map"
	A=$(wait_id 0) || A=""
	spawn_win PB 2 || bad "B did not map"
	B=$(wait_id 1) || B=""
	sleep 0.25
	if [ -n "$A" ] && [ -n "$B" ]; then
		[ "$(focused)" = "$B" ] && ok "focus_popups=on: new normal window B took focus with focus_stealing=high" ||
			bad "focus_popups=on: expected B ($B) focused, got $(focused)"
	else
		bad "window ids missing (A='$A' B='$B')"
	fi
fi
stop_comp

printf 'PASS=%d FAIL=%d\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ] && [ "$PASS" -gt 0 ]