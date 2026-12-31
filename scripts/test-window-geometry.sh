#!/bin/bash
# Polaris Settings/Clock window geometry regression: both windows are
# resizable and maximizable, scale their content to fit the window, remember
# their normal size across restarts, keep that size when maximized, and honor
# their minimum legibility size. Runs fully headless with isolated HOME/XDG
# and never touches a live session.
#
# Usage: scripts/test-window-geometry.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1 (keep temp dir)
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${POLARIS_BUILD_DIR:-$ROOT/build}"
CTL="$BIN/polaris-ctl"

fail_count=0
note() { printf '  [ok] %s\n' "$*"; }
fail() { printf '  FAIL: %s\n' "$*"; fail_count=$((fail_count + 1)); }
die() { printf 'FATAL: %s\n' "$*" >&2; exit 2; }

if [ "${POLARIS_GEOM_INNER:-}" != 1 ]; then
	[ -x "$BIN/polaris" ] || die "missing $BIN/polaris (run make first)"
	[ -x "$CTL" ] || die "missing $CTL (run make first)"
	[ -x "$BIN/polaris-settings" ] || die "missing $BIN/polaris-settings (run make first)"
	[ -x "$BIN/polaris-clock" ] || die "missing $BIN/polaris-clock (run make first)"
	[ -x "$BIN/polaris-bar" ] || die "missing $BIN/polaris-bar (run make first)"
	T=$(mktemp -d /tmp/polaris-geom.XXXXXX) || die "mktemp failed"
	mkdir -p "$T"/{home,rt,config/polaris,cache,state,data/applications,bin,sys/class/backlight/fake}
	chmod 700 "$T/rt"
	cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
theme = black
palette = deepred
shell_theme = black
shell_palette = deepblack
glass = off
bar = on
bar_position = top
bar_height = 45
bar_visibility = always
ui_scale = 1.00
output_scale = 1.0
window_animation_ms = 0
tiling = off
CFG
	cat >"$T/bin/wpctl" <<'EOF'
#!/bin/sh
if [ "$1" = get-volume ]; then echo "Volume: 0.40"; fi
exit 0
EOF
	chmod +x "$T/bin/wpctl"
	echo 1000 >"$T/sys/class/backlight/fake/max_brightness"
	echo 600 >"$T/sys/class/backlight/fake/brightness"
	export POLARIS_GEOM_INNER=1 POLARIS_GEOM_T="$T"
	exec env -u DBUS_SESSION_BUS_ADDRESS -u WAYLAND_DISPLAY -u DISPLAY -u XDG_DATA_DIRS \
		XDG_RUNTIME_DIR="$T/rt" "$0" "$@"
fi

T=$POLARIS_GEOM_T
export HOME="$T/home" XDG_RUNTIME_DIR="$T/rt" XDG_CONFIG_HOME="$T/config"
export XDG_CACHE_HOME="$T/cache" XDG_STATE_HOME="$T/state" XDG_DATA_HOME="$T/data"
export PATH="$T/bin:/usr/local/bin:/usr/bin:/bin" LANG=C.UTF-8
export XDG_DATA_DIRS="/usr/local/share:/usr/share"
export XDG_CURRENT_DESKTOP=Polaris XDG_SESSION_DESKTOP=polaris
export XDG_SESSION_TYPE=wayland DESKTOP_SESSION=polaris
unset WAYLAND_DISPLAY DISPLAY
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman
export WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1
export POLARIS_LOG_FILE="$T/p.log" POLARIS_SYSFS="$T/sys"
export POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1

PIDS=""
cleanup() {
	for p in $PIDS; do kill "$p" 2>/dev/null; done
	wait 2>/dev/null
	if [ "${KEEP:-0}" = 1 ]; then echo "  kept $T"; else rm -rf "$T"; fi
}
trap cleanup EXIT INT TERM

win_geom() { # app_id -> WxH (outer frame)
	"$CTL" windows 2>/dev/null | awk -v a="$1" '$0 ~ a { split($5, p, "+"); print p[1]; exit }'
}
win_id() {
	"$CTL" windows 2>/dev/null | awk -v a="$1" '$0 ~ a { print $1; exit }'
}
wait_geom() { # app_id expected
	local i g
	for i in $(seq 1 60); do
		g=$(win_geom "$1")
		[ "$g" = "$2" ] && return 0
		sleep 0.1
	done
	echo "    got $(win_geom "$1" 2>/dev/null) expected $2"
	return 1
}

"$BIN/polaris" --headless >"$T/p.log" 2>&1 &
PIDS="$PIDS $!"
for _ in $(seq 1 120); do
	[ -S "$T/rt/wayland-0" ] && [ -S "$T/rt/polaris/ipc.sock" ] && break
	sleep 0.05
done
[ -S "$T/rt/wayland-0" ] || die "polaris did not create a Wayland socket"
[ -S "$T/rt/polaris/ipc.sock" ] || die "polaris did not create its IPC socket"
sleep 0.8

"$BIN/polaris-settings" >"$T/set.log" 2>&1 &
S=$!
PIDS="$PIDS $S"
"$BIN/polaris-clock" >"$T/clk.log" 2>&1 &
C=$!
PIDS="$PIDS $C"

if wait_geom polaris-settings 760x584; then
	note "settings default frame includes the title bar (760x584)"
else
	fail "settings default frame"
fi
if wait_geom polaris-clock 480x494; then
	note "clock default frame includes the title bar (480x494)"
else
	fail "clock default frame"
fi

SID=$(win_id polaris-settings)
CID=$(win_id polaris-clock)
"$CTL" resize "$SID" 960 600 >/dev/null 2>&1
"$CTL" resize "$CID" 900 600 >/dev/null 2>&1
if wait_geom polaris-settings 960x600 && wait_geom polaris-clock 900x600; then
	note "settings and clock resized"
else
	fail "resize did not reach the requested size"
fi
sleep 0.7
if [ "$(cat "$T/state/polaris/settings.window" 2>/dev/null)" = "960 576" ] &&
		[ "$(cat "$T/state/polaris/clock.window" 2>/dev/null)" = "900 576" ]; then
	note "normal content sizes remembered"
else
	fail "remembered size files wrong"
fi

"$CTL" maximize "$SID" on >/dev/null 2>&1
"$CTL" maximize "$CID" on >/dev/null 2>&1
if wait_geom polaris-settings 1280x675 && wait_geom polaris-clock 1280x675; then
	note "settings and clock maximized to the work area"
else
	fail "maximize did not fill the work area"
fi
sleep 0.7
if [ "$(cat "$T/state/polaris/settings.window" 2>/dev/null)" = "960 576" ] &&
		[ "$(cat "$T/state/polaris/clock.window" 2>/dev/null)" = "900 576" ]; then
	note "maximizing does not overwrite the remembered size"
else
	fail "maximize overwrote the remembered normal size"
fi

kill "$S" "$C" 2>/dev/null
wait "$S" "$C" 2>/dev/null
"$BIN/polaris-settings" >"$T/set2.log" 2>&1 &
S2=$!
PIDS="$PIDS $S2"
"$BIN/polaris-clock" >"$T/clk2.log" 2>&1 &
C2=$!
PIDS="$PIDS $C2"
if wait_geom polaris-settings 960x600 && wait_geom polaris-clock 900x600; then
	note "window sizes restored after restart"
else
	fail "sizes not restored after restart"
fi

SID=$(win_id polaris-settings)
CID=$(win_id polaris-clock)
"$CTL" resize "$SID" 200 150 >/dev/null 2>&1
"$CTL" resize "$CID" 100 90 >/dev/null 2>&1
if wait_geom polaris-settings 418x332 && wait_geom polaris-clock 264x283; then
	note "minimum legibility sizes enforced"
else
	fail "minimum sizes not enforced"
fi

if [ "$fail_count" -eq 0 ]; then echo "ALL WINDOW GEOMETRY CHECKS PASSED"; else echo "$fail_count WINDOW GEOMETRY CHECK(S) FAILED"; fi
exit "$fail_count"
