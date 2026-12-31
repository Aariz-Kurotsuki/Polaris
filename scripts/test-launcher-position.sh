#!/bin/bash
# Polaris Nova launcher placement regression: the start menu must open centred
# over the actual start button (reported by the bar), clamp to the work
# area/output border when the icon is near any edge, and stay above/below the
# bar in every bar_visibility mode. Quick Settings must also clear the bar in
# those modes. Runs fully headless with isolated HOME/XDG and never touches a
# live session.
#
# Usage: scripts/test-launcher-position.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1 (keep temp dir)
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${POLARIS_BUILD_DIR:-$ROOT/build}"
CTL="$BIN/polaris-ctl"

fail_count=0
note() { printf '  [ok] %s\n' "$*"; }
fail() { printf '  FAIL: %s\n' "$*"; fail_count=$((fail_count + 1)); }
die() { printf 'FATAL: %s\n' "$*" >&2; exit 2; }

[ -x "$BIN/polaris" ] || die "missing $BIN/polaris (run make first)"
[ -x "$CTL" ] || die "missing $CTL (run make first)"
[ -x "$BIN/polaris-bar" ] || die "missing $BIN/polaris-bar (run make first)"
[ -x "$BIN/polaris-launcher" ] || die "missing $BIN/polaris-launcher (run make first)"

T=$(mktemp -d /tmp/polaris-launchpos.XXXXXX) || die "mktemp failed"
mkdir -p "$T"/{home,rt,config/polaris,cache,state,data/applications,artifacts,bin,sys/class/backlight/fake}
chmod 700 "$T/rt"
cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
theme = black
palette = moss
glass = off
bar = on
bar_position = bottom
bar_height = 45
ui_scale = 1.0
start_menu_style = nova
bar_arrangement = left:workspaces;center:start,apps;right:showdesk,tray,quick,notifications,mesh,clock
window_animation_ms = 0
tiling = off
CFG

# Fake audio backend so the bar probe never touches real PipeWire/Pulse.
cat >"$T/bin/wpctl" <<EOF
#!/bin/sh
if [ "\$1" = get-volume ]; then echo "Volume: 0.40"; fi
exit 0
EOF
chmod +x "$T/bin/wpctl"
echo 1000 >"$T/sys/class/backlight/fake/max_brightness"
echo 600 >"$T/sys/class/backlight/fake/brightness"

ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state XDG_DATA_HOME=$T/data PATH=$T/bin:/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_LOG_FILE=$T/p.log POLARIS_SYSFS=$T/sys POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1"
PIDS=""
cleanup() {
	for p in $PIDS; do kill "$p" 2>/dev/null; done
	sleep 0.3
	for p in $PIDS; do kill -9 "$p" 2>/dev/null; done
	wait 2>/dev/null
	if [ "${KEEP:-0}" = "1" ] || [ "$fail_count" != "0" ]; then
		printf 'kept: %s\n' "$T"
	else
		rm -rf "$T"
	fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

env -i $ENVV "$BIN/polaris" --headless >"$T/p.log" 2>&1 &
P=$!
PIDS="$PIDS $P"
for _ in $(seq 1 60); do
	env -i $ENVV "$CTL" status >/dev/null 2>&1 && break
	sleep 0.1
done
env -i $ENVV "$CTL" status >/dev/null 2>&1 || die "compositor did not start (see $T/p.log)"
WD=$(sed -n 's/.*socket \([^)]*\)).*/\1/p' "$T/p.log" | tail -1)
[ -n "$WD" ] || die "no Wayland socket in log"

ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 3 "$CTL" "$@" 2>/dev/null; }
status() { ctl status; }
anchor_line() { status | sed -n 's/^bar-start //p' | head -1; }
wait_anchor() { # wait for a numeric bar-start different from $1
	local prev="$1" line
	for _ in $(seq 1 80); do
		line=$(anchor_line)
		case "$line" in
			""|none) ;;
			*) if [ "$line" != "$prev" ]; then printf '%s\n' "$line"; return 0; fi ;;
		esac
		sleep 0.1
	done
	return 1
}
wait_launcher() {
	for _ in $(seq 1 40); do
		status | grep -q "^launcher $1" && return 0
		sleep 0.1
	done
	return 1
}
launcher_rect() {
	local out
	for _ in $(seq 1 40); do
		out=$(ctl rect polaris-launcher | sed -n 's/^x \(-*[0-9]*\) y \(-*[0-9]*\) w \(-*[0-9]*\) h \(-*[0-9]*\)$/\1 \2 \3 \4/p' | head -1)
		if [ -n "$out" ]; then printf '%s\n' "$out"; return 0; fi
		sleep 0.1
	done
	return 1
}
open_menu() {
	ctl launcher menu >/dev/null
	wait_launcher open || { fail "start menu did not open"; return 1; }
	# Let the first configure settle.
	for _ in $(seq 1 20); do
		R=$(launcher_rect) && break
		sleep 0.1
	done
	[ -n "${R:-}" ] || { fail "launcher rect unavailable"; return 1; }
	set -- $R
	MX=$1; MY=$2; MW=$3; MH=$4
	return 0
}
close_menu() {
	ctl launcher close >/dev/null 2>&1
	wait_launcher closed || fail "start menu did not close"
	R=""
}

wait_anchor "__initial__" >/dev/null || die "bar never reported its start button (see $T/p.log)"
read -r OX OW OH < <(status | sed -n 's/^output [^ ]* \([0-9]*\)x\([0-9]*\) scale .*/0 \1 \2/p' | head -1)
[ -n "${OW:-}" ] && [ -n "${OH:-}" ] || die "could not read output size"
BH=$(status | sed -n 's/^bar .* height \([0-9]*\) pid .*/\1/p' | head -1)
[ -n "$BH" ] || die "could not read bar height"
note "headless output ${OW}x${OH}, bar height $BH, start button reported"

inside_output() {
	[ "$MX" -ge 0 ] && [ "$MY" -ge 0 ] &&
		[ $((MX + MW)) -le "$OW" ] && [ $((MY + MH)) -le "$OH" ]
}
check_size() {
	[ "$MW" = 640 ] && [ "$MH" = 440 ] || fail "$1: expected 640x440, got ${MW}x${MH}"
}
check_clamped() { # name expected_x expected_y
	if [ "$MX" = "$2" ] && [ "$MY" = "$3" ] && inside_output; then
		note "$1: menu at ${MX},${MY} ${MW}x${MH} (clamped/anchor exact)"
	else
		fail "$1: expected ${2},${3}, got ${MX},${MY} ${MW}x${MH} in ${OW}x${OH}"
	fi
}

# --- bottom bar, centred start/apps cluster (live-like layout) -------------
read -r SX SY SW SH <<<"$(anchor_line)"
[ "$SX" -gt $((OW / 4)) ] && [ "$SX" -lt $((3 * OW / 4)) ] &&
	note "centred arrangement reports start button at ${SX},${SY} ${SW}x${SH}" ||
	fail "centred arrangement start button not near centre: ${SX},${SY} ${SW}x${SH}"
open_menu || true
if [ -n "${R:-}" ]; then
	check_size "bottom centred"
	EX=$((SX + SW / 2 - 320))
	[ "$EX" -lt 0 ] && EX=0
	[ "$EX" -gt $((OW - 640)) ] && EX=$((OW - 640))
	EY=$((OH - BH - 440 - 8))
	check_clamped "bottom centred" "$EX" "$EY"
	CX=$((MX + MW / 2)); SCX=$((SX + SW / 2))
	[ $((CX - SCX)) -le 1 ] && [ $((SCX - CX)) -le 1 ] &&
		note "bottom centred: menu centre aligns with start icon" ||
		fail "bottom centred: menu centre $CX vs start centre $SCX"
fi
close_menu

# --- bottom bar, start at far left: clamp to left screen border ------------
ARRL="left:start;center:workspaces,showdesk,apps,tray,quick,notifications,mesh,clock;right:"
OLD=$(anchor_line)
ctl set-config bar_arrangement "$ARRL" >/dev/null
wait_anchor "$OLD" >/dev/null || fail "bar did not report left start button"
read -r SX SY SW SH <<<"$(anchor_line)"
[ "$SX" -lt $((OW / 4)) ] && note "left arrangement reports start button at ${SX},${SY}" ||
	fail "left arrangement start button not near left: ${SX},${SY}"
open_menu || true
if [ -n "${R:-}" ]; then
	check_size "bottom left edge"
	[ "$MX" = 0 ] && inside_output &&
		note "bottom left edge: menu collides with left border (x=0)" ||
		fail "bottom left edge: expected x=0 inside output, got ${MX},${MY} ${MW}x${MH}"
	EY=$((OH - BH - 440 - 8))
	[ "$MY" = "$EY" ] && note "bottom left edge: menu sits above bar" ||
		fail "bottom left edge: expected y=$EY, got $MY"
fi
close_menu

# --- bottom bar, start at far right: clamp to right screen border ----------
ARRR="left:workspaces,showdesk,apps,tray,quick,notifications,mesh,clock;center:;right:start"
OLD=$(anchor_line)
ctl set-config bar_arrangement "$ARRR" >/dev/null
wait_anchor "$OLD" >/dev/null || fail "bar did not report right start button"
read -r SX SY SW SH <<<"$(anchor_line)"
[ "$SX" -gt $((3 * OW / 4)) ] && note "right arrangement reports start button at ${SX},${SY}" ||
	fail "right arrangement start button not near right: ${SX},${SY}"
open_menu || true
if [ -n "${R:-}" ]; then
	check_size "bottom right edge"
	[ $((MX + MW)) = "$OW" ] && inside_output &&
		note "bottom right edge: menu collides with right border (right=$OW)" ||
		fail "bottom right edge: expected right=$OW inside output, got ${MX},${MY} ${MW}x${MH}"
	EY=$((OH - BH - 440 - 8))
	[ "$MY" = "$EY" ] && note "bottom right edge: menu sits above bar" ||
		fail "bottom right edge: expected y=$EY, got $MY"
fi
close_menu

# --- top bar, start at far right: below bar and clamped to right border ----
OLD=$(anchor_line)
ctl set-config bar_position top >/dev/null
wait_anchor "$OLD" >/dev/null || fail "bar did not report top start button"
read -r SX SY SW SH <<<"$(anchor_line)"
[ "$SY" -lt $((OH / 4)) ] && note "top bar reports start button at ${SX},${SY}" ||
	fail "top bar start button not near top: ${SX},${SY}"
open_menu || true
if [ -n "${R:-}" ]; then
	check_size "top right edge"
	[ $((MX + MW)) = "$OW" ] && inside_output &&
		note "top right edge: menu collides with right border" ||
		fail "top right edge: expected right=$OW inside output, got ${MX},${MY} ${MW}x${MH}"
	EY=$((BH + 8))
	[ "$MY" = "$EY" ] && note "top right edge: menu sits below bar" ||
		fail "top right edge: expected y=$EY, got $MY"
fi
close_menu

# --- left vertical bar, start at top: clamp to top border ------------------
ctl set-config bar_position left >/dev/null
ctl set-config bar_arrangement "$ARRL" >/dev/null
for _ in $(seq 1 80); do
	read -r SX SY SW SH <<<"$(anchor_line)"
	[ -n "${SY:-}" ] && [ "$SY" -lt $((OH / 4)) ] && break
	sleep 0.1
done
[ -n "${SY:-}" ] && [ "$SY" -lt $((OH / 4)) ] &&
	note "left bar reports start button near top (${SX},${SY})" ||
	fail "left bar start button not near top: ${SX:-?},${SY:-?}"
open_menu || true
if [ -n "${R:-}" ]; then
	check_size "left bar top edge"
	EX=$((BH + 8)); EY=0
	check_clamped "left bar top edge" "$EX" "$EY"
fi
close_menu

# --- right vertical bar, start at bottom: clamp to bottom border -----------
ctl set-config bar_position right >/dev/null
ctl set-config bar_arrangement "$ARRR" >/dev/null
for _ in $(seq 1 80); do
	read -r SX SY SW SH <<<"$(anchor_line)"
	[ -n "${SY:-}" ] && [ "$SY" -gt $((3 * OH / 4)) ] && break
	sleep 0.1
done
[ -n "${SY:-}" ] && [ "$SY" -gt $((3 * OH / 4)) ] &&
	note "right bar reports start button near bottom (${SX},${SY})" ||
	fail "right bar start button not near bottom: ${SX:-?},${SY:-?}"
open_menu || true
if [ -n "${R:-}" ]; then
	check_size "right bar bottom edge"
	EX=$((OW - BH - 640 - 8)); EY=$((OH - 440))
	check_clamped "right bar bottom edge" "$EX" "$EY"
fi
close_menu

# --- overlays clear the bar in every bar_visibility mode -------------------
# Auto-hide/Dodge/Windows go below do not reserve the bar for normal windows,
# but compositor overlays (Nova menu, Quick Settings, notifications, OSD,
# menus, confirm card, desktop icons) must still use the bar-free area.
OLD=$(anchor_line)
ctl set-config bar_position bottom >/dev/null
ctl set-config bar_arrangement "$ARRL" >/dev/null
ctl set-config bar_hide_delay_ms 0 >/dev/null
wait_anchor "$OLD" >/dev/null || fail "bar did not return to the bottom edge"
for MODE in always below dodge autohide; do
	ctl set-config bar_visibility "$MODE" >/dev/null
	sleep 0.3
	open_menu || true
	if [ -n "${R:-}" ]; then
		EY=$((OH - BH - 440 - 8))
		if [ "$MY" = "$EY" ] && inside_output; then
			note "$MODE: Nova menu sits above the bar (${MX},${MY} ${MW}x${MH})"
		else
			fail "$MODE: Nova menu expected y=$EY above bar, got ${MX},${MY} ${MW}x${MH}"
		fi
	fi
	close_menu
	ctl panel quicksettings >/dev/null
	for _ in $(seq 1 40); do
		status | grep -q '^panel open mode quicksettings' && break
		sleep 0.1
	done
	PX=""; PY=""; PW=""; PH=""
	for _ in $(seq 1 30); do
		read -r PX PY PW PH < <(ctl rect polaris-panel | awk '$1=="x"{print $2, $4, $6, $8}')
		[ -n "${PH:-}" ] && [ "$PH" != "0" ] && break
		sleep 0.1
	done
	if [ -n "${PH:-}" ] && [ "$PH" != "0" ]; then
		if [ $((PY + PH)) -le $((OH - BH)) ] && [ "$PY" -ge 0 ] && [ $((PX + PW)) -le "$OW" ]; then
			note "$MODE: Quick Settings clears the bar (${PX},${PY} ${PW}x${PH})"
		else
			fail "$MODE: Quick Settings overlaps the bar: ${PX},${PY} ${PW}x${PH} in ${OW}x${OH}, bar height $BH"
		fi
	else
		fail "$MODE: Quick Settings rect unavailable"
	fi
	ctl panel close >/dev/null 2>&1
	for _ in $(seq 1 40); do
		status | grep -q '^panel closed' && break
		sleep 0.1
	done
done

if [ "$fail_count" = 0 ]; then
	echo "LAUNCHER POSITION TEST PASSED"
	exit 0
fi
echo "LAUNCHER POSITION TEST FAILED ($fail_count)"
exit 1
