#!/bin/bash
# Polaris regression: opt-in Clipboard button in Quick Settings.
# Headless, isolated HOME/XDG, temp runtime dir; never touches a live session.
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
[ -x "$BIN/polaris-panel" ] || die "missing $BIN/polaris-panel (run make first)"
[ -x "$BIN/polaris-clip" ] || die "missing $BIN/polaris-clip (run make first)"

T=$(mktemp -d /tmp/polaris-qsclip.XXXXXX) || die "mktemp failed"
mkdir -p "$T"/{home,rt,config/polaris,cache,state,data,bin}
chmod 700 "$T/rt"
cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
theme = black
palette = moss
glass = off
bar_position = bottom
window_animation_ms = 0
tiling = off
ui_scale = 1.00
CFG
printf '#!/bin/sh\nexit 0\n' >"$T/bin/wpctl"
chmod +x "$T/bin/wpctl"

VPTR=""
XML=/usr/share/wlr-protocols/unstable/wlr-virtual-pointer-unstable-v1.xml
if command -v wayland-scanner >/dev/null 2>&1 && command -v cc >/dev/null 2>&1 &&
   command -v pkg-config >/dev/null 2>&1 && [ -f "$XML" ]; then
	if wayland-scanner client-header "$XML" "$T/vptr-client.h" 2>/dev/null &&
	   wayland-scanner private-code "$XML" "$T/vptr-protocol.c" 2>/dev/null; then
		cp "$ROOT/scripts/vptr.c" "$T/vptr.c"
		sed -i 's#wlr-virtual-pointer-unstable-v1-client-protocol.h#vptr-client.h#' "$T/vptr.c"
		if cc -O2 -I"$T" $(pkg-config --cflags wayland-client) "$T/vptr.c" \
			"$T/vptr-protocol.c" -o "$T/vptr" $(pkg-config --libs wayland-client) 2>/dev/null; then
			VPTR="$T/vptr"
		fi
	fi
fi
[ -n "$VPTR" ] || skip "virtual pointer helper unavailable; click checks skipped"

ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state XDG_DATA_HOME=$T/data PATH=$T/bin:/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_LOG_FILE=$T/p.log POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1"
P=""
cleanup() {
	[ -n "$P" ] && kill "$P" 2>/dev/null
	sleep 0.3
	[ -n "$P" ] && kill -9 "$P" 2>/dev/null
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
for _ in $(seq 1 60); do
	env -i $ENVV "$CTL" status >/dev/null 2>&1 && break
	sleep 0.1
done
env -i $ENVV "$CTL" status >/dev/null 2>&1 || die "compositor did not start (see $T/p.log)"
WD=$(sed -n 's/.*socket \([^)]*\)).*/\1/p' "$T/p.log" | tail -1)
[ -n "$WD" ] || die "no Wayland socket in log"
ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 3 "$CTL" "$@"; }
vptr() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 5 "$VPTR" "$@"; }
panel_open() { ctl status 2>/dev/null | grep -q 'panel open mode quicksettings'; }
wait_panel() { # mode (default quicksettings)
	local want="${1:-quicksettings}"
	local i
	for i in $(seq 1 40); do
		ctl status 2>/dev/null | grep -q "panel open mode $want" && return 0
		sleep 0.1
	done
	return 1
}
wait_no_panel() { # wait for this test's panel child to exit
	local i
	for i in $(seq 1 50); do
		pgrep -P "$P" -x polaris-panel >/dev/null 2>&1 || return 0
		sleep 0.1
	done
	return 1
}
wait_no_clip() { # wait for this test's clipboard panel child to exit
	local i
	for i in $(seq 1 50); do
		pgrep -P "$P" -x polaris-clip >/dev/null 2>&1 || return 0
		sleep 0.1
	done
	return 1
}
panel_rect() {
	ctl rect polaris-panel 2>/dev/null | awk '$1=="x"{print $2, $4, $6, $8}'
}

# 1. Default: opted out; panel keeps its original height and has no Clipboard row.
ctl panel quicksettings >/dev/null
wait_panel || fail "quick settings panel did not open"
sleep 0.3
for _ in $(seq 1 30); do
	read PX PY PW PH < <(panel_rect)
	[ -n "${PH:-}" ] && [ "$PH" != "0" ] && break
	sleep 0.1
done
[ -n "${PH:-}" ] && [ "$PH" != "0" ] || die "could not read panel rect"
[ "$PW" = "380" ] && note "panel width is 380" || fail "unexpected panel width $PW"
[ "$PH" = "574" ] && note "default panel height is 574 (opt-in off, includes media card slot)" || fail "default panel height expected 574, got $PH"
ctl panel close >/dev/null 2>&1
wait_no_panel || true

# 2. Enable the option through the real config write path; panel grows one row.
ctl set-config quicksettings_clipboard on >/dev/null
grep -q '^quicksettings_clipboard[[:space:]]*=[[:space:]]*on' "$T/config/polaris/config" \
	&& note "set-config persists quicksettings_clipboard = on" \
	|| fail "quicksettings_clipboard was not written to config"
ctl panel quicksettings >/dev/null
wait_panel || fail "quick settings panel did not reopen"
sleep 0.3
for _ in $(seq 1 30); do
	read PX PY PW PH2 < <(panel_rect)
	[ "$PH2" = "624" ] && break
	sleep 0.1
done
[ "$PH2" = "624" ] && note "enabled panel height is 624 (extra Clipboard row)" || fail "enabled panel height expected 624, got $PH2"

# 3. Click the Clipboard button (row 2, left column): should close the Quick
#    Settings panel and open the docked clipboard panel in the same slot.
if [ -n "$VPTR" ]; then
	CX=$((PX + 18 + (380 - 36 - 8) / 4))
	CY=$((PY + 308 + 42 + 8 + 21))
	vptr click "$CX" "$CY" >/dev/null 2>&1 || true
	wait_no_panel && note "clicking Clipboard closes the panel" || fail "panel stayed open after Clipboard click"
	wait_panel clipboard || fail "docked clipboard panel did not open"
	sleep 0.3
	read CX2 CY2 CW CH < <(ctl rect polaris-clip 2>/dev/null | awk '$1=="x"{print $2, $4, $6, $8}')
	[ -n "${CW:-}" ] && [ -n "${CH:-}" ] || fail "clipboard panel rect unavailable"
	[ "${CW:-0}" = "420" ] && [ "${CH:-0}" = "480" ] \
		&& note "clipboard panel keeps its 420x480 card size" \
		|| fail "unexpected clipboard panel size ${CW:-?}x${CH:-?}"
	if [ "$((CX2 + CW))" = "$((PX + PW))" ] && [ "$((CY2 + CH))" = "$((PY + PH2))" ]; then
		note "clipboard panel is anchored bottom-right above the bar like Quick Settings"
	else
		fail "clipboard panel not anchored like Quick Settings (clip ${CX2},${CY2} ${CW}x${CH} vs panel ${PX},${PY} ${PW}x${PH2})"
	fi
	if ctl windows 2>/dev/null | grep -q 'polaris-clip'; then
		fail "docked clipboard panel appears as a normal window"
	else
		note "docked clipboard panel is excluded from the window list"
	fi
	ctl status 2>/dev/null | grep -q 'panel open mode clipboard' \
		&& note "status reports the clipboard panel mode" \
		|| fail "status missing panel open mode clipboard"
	# 4. IPC reuses the same panel/process instead of stacking copies.
	CPIDS=$(pgrep -P "$P" -x polaris-clip 2>/dev/null | tr '\n' ' ')
	ctl clipboard-show >/dev/null 2>&1
	ctl clipboard-show >/dev/null 2>&1
	sleep 0.3
	CPIDS2=$(pgrep -P "$P" -x polaris-clip 2>/dev/null | tr '\n' ' ')
	CPN=$(printf '%s\n' $CPIDS2 | grep -c .)
	if [ -n "$CPIDS" ] && [ "$CPIDS" = "$CPIDS2" ] && [ "$CPN" = "1" ]; then
		note "clipboard-show reuses the open panel"
	else
		fail "expected one unchanged clipboard process, found '${CPIDS}' -> '${CPIDS2}'"
	fi
	# 4b. Clicking outside the docked panel closes it.
	vptr click 100 100 >/dev/null 2>&1 || true
	wait_no_clip || fail "outside click did not close the docked clipboard panel"
	ctl status 2>/dev/null | grep -q 'panel closed' \
		&& note "outside click closes the docked clipboard panel" \
		|| fail "panel not closed after outside click"
fi

# 6. Turn the option off again: panel returns to the compact height.
ctl set-config quicksettings_clipboard off >/dev/null
if panel_open; then ctl panel close >/dev/null 2>&1; wait_no_panel || true; fi
ctl panel quicksettings >/dev/null
wait_panel || fail "quick settings panel did not reopen after disabling"
for _ in $(seq 1 30); do
	read PX PY PW PH3 < <(panel_rect)
	[ -n "${PH3:-}" ] && [ "$PH3" != "0" ] && break
	sleep 0.1
done
[ "$PH3" = "574" ] && note "disabling restores panel height 574" || fail "disabled panel height expected 574, got $PH3"

if [ "$fail_count" = "0" ]; then
	printf 'ALL QUICK SETTINGS CLIPBOARD CHECKS PASSED\n'
else
	printf '%d check(s) failed\n' "$fail_count"
fi
exit "$fail_count"