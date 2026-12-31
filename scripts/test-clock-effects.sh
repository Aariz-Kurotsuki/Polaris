#!/bin/bash
# Polaris Clock effects regression: live config reload without restart,
# optional seconds (ticking stops when hidden seconds are off) and no repaints
# or CPU use while the window is suspended (minimized). Runs fully headless
# with isolated HOME/XDG and never touches a live session.
#
# Usage: scripts/test-clock-effects.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1 (keep temp dir)
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${POLARIS_BUILD_DIR:-$ROOT/build}"
CTL="$BIN/polaris-ctl"

fail_count=0
note() { printf '  [ok] %s\n' "$*"; }
fail() { printf '  FAIL: %s\n' "$*"; fail_count=$((fail_count + 1)); }
die() { printf 'FATAL: %s\n' "$*" >&2; exit 2; }

if [ "${POLARIS_CLKFX_INNER:-}" != 1 ]; then
	[ -x "$BIN/polaris" ] || die "missing $BIN/polaris (run make first)"
	[ -x "$CTL" ] || die "missing $CTL (run make first)"
	[ -x "$BIN/polaris-clock" ] || die "missing $BIN/polaris-clock (run make first)"
	T=$(mktemp -d /tmp/polaris-clkfx.XXXXXX) || die "mktemp failed"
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
animations = on
reduced_motion = off
clock_seconds = on
CFG
	cat >"$T/bin/wpctl" <<'EOF'
#!/bin/sh
if [ "$1" = get-volume ]; then echo "Volume: 0.40"; fi
exit 0
EOF
	chmod +x "$T/bin/wpctl"
	echo 1000 >"$T/sys/class/backlight/fake/max_brightness"
	echo 600 >"$T/sys/class/backlight/fake/brightness"
	export POLARIS_CLKFX_INNER=1 POLARIS_CLKFX_T="$T"
	exec env -u DBUS_SESSION_BUS_ADDRESS -u WAYLAND_DISPLAY -u DISPLAY -u XDG_DATA_DIRS \
		XDG_RUNTIME_DIR="$T/rt" "$0" "$@"
fi

T=$POLARIS_CLKFX_T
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

top_time() { # top-level "time" in clock.json (first match)
	grep -o '"time":"[0-9:]*"' "$T/cache/polaris/clock.json" 2>/dev/null |
		head -1 | cut -d'"' -f4
}
cpu_ticks() { awk '{print $14+$15}' "/proc/$1/stat" 2>/dev/null || echo 0; }
rewrite_config() { # sed expression
	sed "$1" "$T/config/polaris/config" >"$T/config/polaris/config.new" &&
		mv "$T/config/polaris/config.new" "$T/config/polaris/config"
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

"$BIN/polaris-clock" >"$T/clk.log" 2>&1 &
C=$!
PIDS="$PIDS $C"
CID=""
for _ in $(seq 1 40); do
	CID=$("$CTL" windows 2>/dev/null | awk '/polaris-clock/{print $1; exit}')
	[ -n "$CID" ] && break
	sleep 0.1
done
[ -n "$CID" ] || fail "clock window did not map"

# 1. Seconds on: clock.json time ticks at least once within 2 s.
t0=$(top_time)
ticked=0
for _ in $(seq 1 20); do
	t1=$(top_time)
	if [ -n "$t1" ] && [ "$t1" != "$t0" ]; then ticked=1; break; fi
	sleep 0.1
done
if [ "$ticked" = 1 ]; then
	note "seconds on: clock publishes every second"
else
	fail "seconds on: clock.json did not tick"
fi

# 2. Live reload to clock_seconds = off stops second publishes without a restart.
rewrite_config 's/^clock_seconds = on/clock_seconds = off/'
sleep 0.6
t0=$(top_time)
sleep 2.1
t1=$(top_time)
if [ -n "$t0" ] && [ "$t0" = "$t1" ]; then
	note "seconds off (live reload): no per-second tick, no restart needed"
else
	fail "seconds off: clock still ticked ($t0 -> $t1)"
fi
if kill -0 "$C" 2>/dev/null; then
	note "clock survived live config reload"
else
	fail "clock exited after config reload"
fi

# 3. Suspended (minimized): no CPU ticks and the window is reported minimized.
"$CTL" minimize "$CID" >/dev/null 2>&1
sleep 0.5
state=$("$CTL" windows 2>/dev/null | awk -v id="$CID" '$1==id {print $3; exit}')
if [ "$state" = "minimized" ]; then
	note "clock window minimized"
else
	fail "clock window not reported minimized (got '$state')"
fi
a=$(cpu_ticks "$C")
sleep 2.5
b=$(cpu_ticks "$C")
used=$((b - a))
if [ "$used" -le 1 ]; then
	note "suspended clock uses no CPU ($used ticks over 2.5 s)"
else
	fail "suspended clock used CPU ($used ticks over 2.5 s)"
fi
"$CTL" restore "$CID" >/dev/null 2>&1
sleep 0.4
state=$("$CTL" windows 2>/dev/null | awk -v id="$CID" '$1==id {print $3; exit}')
if [ "$state" = "floating" ]; then
	note "clock restored from minimize"
else
	fail "clock did not restore (state '$state')"
fi

if [ "$fail_count" -eq 0 ]; then echo "ALL CLOCK EFFECT CHECKS PASSED"; else echo "$fail_count CLOCK EFFECT CHECK(S) FAILED"; fi
exit "$fail_count"
