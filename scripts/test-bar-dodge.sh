#!/bin/bash
# Taskbar visibility regression (DODGE):
#  - bar_visibility = dodge hides the bar after bar_hide_delay_ms when a window
#    overlaps it on the same workspace, and brings it back when clear
#  - bar_hide_delay_ms = 0 hides immediately
#  - bar_visibility = autohide reveals from the screen-edge strip and hides
#    again after bar_hide_delay_ms once the pointer leaves
#
# Runs headless with isolated HOME/XDG and never touches a live session.
# Usage: scripts/test-bar-dodge.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1,
#        ART_DIR (screenshot dir; default: temp dir)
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
command -v cc >/dev/null 2>&1 || die "missing cc"
command -v wayland-scanner >/dev/null 2>&1 || die "missing wayland-scanner"
command -v pkg-config >/dev/null 2>&1 || die "missing pkg-config"
pkg-config --exists wayland-client 2>/dev/null || die "wayland-client dev files unavailable"

XDGXML=""
for p in "$ROOT/protocols/xdg-shell.xml" \
	/usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml \
	/usr/share/wayland-protocols/xdg-shell.xml; do
	[ -f "$p" ] && { XDGXML=$p; break; }
done
[ -n "$XDGXML" ] || die "xdg-shell.xml unavailable"
VPXML=""
for p in "$ROOT/protocols/wlr-virtual-pointer-unstable-v1.xml" \
	/usr/share/wlr-protocols/unstable/wlr-virtual-pointer-unstable-v1.xml; do
	[ -f "$p" ] && { VPXML=$p; break; }
done

T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-dodge.XXXXXX") || die "mktemp failed"
ART=${ART_DIR:-$T/artifacts}
mkdir -p "$T"/{home,rt,config/polaris,cache,state,data/applications,bin,sys/class/backlight/fake} "$ART" || die "mkdir failed"
chmod 700 "$T/rt"
cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
theme = black
palette = moss
glass = off
bar = on
bar_position = top
bar_height = 45
ui_scale = 1.0
bar_visibility = dodge
bar_hide_delay_ms = 250
animations = on
window_animation_ms = 0
tiling = off
lock_enabled = off
CFG

# Fake audio backend so the bar probe never touches real PipeWire/Pulse.
cat >"$T/bin/wpctl" <<'EOF'
#!/bin/sh
if [ "$1" = get-volume ]; then echo "Volume: 0.40"; fi
exit 0
EOF
chmod +x "$T/bin/wpctl"
echo 1000 >"$T/sys/class/backlight/fake/max_brightness"
echo 600 >"$T/sys/class/backlight/fake/brightness"

wayland-scanner client-header "$XDGXML" "$T/xdg-shell-client-protocol.h" 2>/dev/null || die "xdg header failed"
wayland-scanner private-code "$XDGXML" "$T/xdg-shell-protocol.c" 2>/dev/null || die "xdg code failed"
cc -O2 -I"$T" $(pkg-config --cflags wayland-client xkbcommon) "$ROOT/scripts/keyclient.c" \
	"$T/xdg-shell-protocol.c" -o "$T/keyclient" \
	$(pkg-config --libs wayland-client xkbcommon) 2>/dev/null || die "keyclient build failed"
VPTR=""
if [ -n "$VPXML" ]; then
	wayland-scanner client-header "$VPXML" "$T/vptr-client.h" 2>/dev/null &&
	wayland-scanner private-code "$VPXML" "$T/vptr-protocol.c" 2>/dev/null &&
	sed 's#wlr-virtual-pointer-unstable-v1-client-protocol.h#vptr-client.h#' \
		"$ROOT/scripts/vptr.c" >"$T/vptr.c" &&
	cc -O2 -I"$T" $(pkg-config --cflags wayland-client) "$T/vptr.c" \
		"$T/vptr-protocol.c" -o "$T/vptr" \
		$(pkg-config --libs wayland-client) 2>/dev/null && VPTR="$T/vptr"
fi

ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state XDG_DATA_HOME=$T/data PATH=$T/bin:/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_LOG_FILE=$T/p.log POLARIS_SYSFS=$T/sys POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1"
PIDS=""
CP=""
WD=""
cleanup() {
	for p in $PIDS; do kill "$p" 2>/dev/null; done
	[ -n "${CP:-}" ] && kill "$CP" 2>/dev/null
	sleep 0.3
	for p in $PIDS; do kill -9 "$p" 2>/dev/null; done
	[ -n "${CP:-}" ] && kill -9 "$CP" 2>/dev/null
	wait 2>/dev/null
	if [ "${KEEP:-0}" = "1" ] || [ "$fail_count" != "0" ]; then
		printf 'kept: %s\n' "$T"
	else
		rm -rf "$T"
	fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 3 "$CTL" "$@" 2>/dev/null; }
bar_hidden() { ctl status | awk '/^bar-output /{print $7; exit}'; }
wait_mapped() {
	local i
	for i in $(seq 1 100); do
		ctl status | grep -q '^bar-output .* mapped ' && return 0
		sleep 0.05
	done
	return 1
}
wait_hidden() { # value tries
	local i
	for i in $(seq 1 "${2:-40}"); do
		[ "$(bar_hidden)" = "$1" ] && return 0
		sleep 0.05
	done
	return 1
}
start_comp() { # extra config lines...
	local kv
	for kv in "$@"; do printf '%s\n' "$kv" >>"$T/config/polaris/config"; done
	rm -f "$T/rt"/wayland-* "$T/rt/polaris/ipc.sock" 2>/dev/null
	: >"$T/p.log"
	env -i $ENVV "$BIN/polaris" --headless >"$T/p.log" 2>&1 &
	CP=$!
	PIDS="$PIDS $CP"
	local i
	for i in $(seq 1 100); do
		[ -S "$T/rt/polaris/ipc.sock" ] && [ -S "$T/rt/wayland-0" ] && break
		kill -0 "$CP" 2>/dev/null || break
		sleep 0.05
	done
	if [ ! -S "$T/rt/polaris/ipc.sock" ] || [ ! -S "$T/rt/wayland-0" ]; then
		tail -20 "$T/p.log" >&2
		die "compositor did not start"
	fi
	WD="wayland-0"
}
stop_comp() {
	if [ -n "${CP:-}" ]; then
		kill "$CP" 2>/dev/null
		wait "$CP" 2>/dev/null
		CP=""
		sleep 0.25
	fi
}

# ================= scenario 1: dodge =================
if start_comp; then
	wait_mapped || fail "dodge: bar did not map"
	if wait_hidden 0 60 && [ "$(bar_hidden)" = "0" ]; then
		note "dodge: bar starts visible with no overlapping window"
	else
		fail "dodge: bar did not start visible (hidden='$(bar_hidden)')"
	fi

	env -i $ENVV WAYLAND_DISPLAY="$WD" "$T/keyclient" alpha DodgeWindow "$T/k.log" >/dev/null 2>&1 &
	WCLIENT1=$!
	PIDS="$PIDS $!"
	WID=""
	for _ in $(seq 1 80); do
		WID=$(ctl windows | awk '/DodgeWindow/{print $1; exit}')
		[ -n "$WID" ] && break
		sleep 0.05
	done
	if [ -z "$WID" ]; then
		fail "dodge: test window did not map"
	else
		ctl move "$WID" 100 8 >/dev/null
		if wait_hidden 1 60; then
			note "dodge: overlapping window hides the bar after bar_hide_delay_ms"
		else
			fail "dodge: bar stayed visible (hidden='$(bar_hidden)') while a window overlapped it"
		fi
		ctl screenshot "$ART/bar-dodge.png" >/dev/null 2>&1 || true
		ctl move "$WID" 100 400 >/dev/null
		if wait_hidden 0 60; then
			note "dodge: bar returns after the window moves clear"
		else
			fail "dodge: bar did not return when clear (hidden='$(bar_hidden)')"
		fi
		sleep 0.4
		[ "$(bar_hidden)" = "0" ] && note "dodge: bar stays visible with no overlap" ||
			fail "dodge: bar hid again without an overlapping window"

		ctl set-config bar_hide_delay_ms 0 >/dev/null
		sleep 0.15
		ctl move "$WID" 100 8 >/dev/null
		if wait_hidden 1 20; then
			note "dodge: bar_hide_delay_ms = 0 hides as soon as the window overlaps"
		else
			fail "dodge: delay 0 did not hide immediately (hidden='$(bar_hidden)')"
		fi
		ctl move "$WID" 100 400 >/dev/null
		wait_hidden 0 40 && note "dodge: bar returns with delay 0" ||
			fail "dodge: bar did not return with delay 0 (hidden='$(bar_hidden)')"
		# close the overlapping window: bar must come back
		ctl set-config bar_hide_delay_ms 250 >/dev/null; sleep 0.15
		ctl move "$WID" 100 8 >/dev/null
		wait_hidden 1 60 || fail "dodge(close): bar did not hide again (hidden='$(bar_hidden)')"
		# keyclient ignores xdg close; killing it exercises destroy/unmap
		kill "$WCLIENT1" 2>/dev/null || true
		for _ in $(seq 1 40); do ctl windows | grep -q DodgeWindow || break; sleep 0.05; done
		if wait_hidden 0 60; then note "dodge: bar returns after the overlapping window closes"; else fail "dodge: bar stayed hidden after window close (hidden='$(bar_hidden)')"; fi
		# workspace switch: overlapping window on ws2 hides bar there
		env -i $ENVV WAYLAND_DISPLAY="$WD" "$T/keyclient" alpha DodgeWindow2 "$T/k2.log" >/dev/null 2>&1 &
		WCLIENT2=$!
		PIDS="$PIDS $!"
		WID2=""
		for _ in $(seq 1 80); do WID2=$(ctl windows | awk '/DodgeWindow2/{print $1; exit}'); [ -n "$WID2" ] && break; sleep 0.05; done
		if [ -n "$WID2" ]; then
			ctl movetoworkspace "$WID2" 2 >/dev/null; sleep 0.2
			ctl workspace 2 >/dev/null; sleep 0.2
			ctl move "$WID2" 100 8 >/dev/null
			wait_hidden 1 60 && note "dodge: overlapping window hides bar on ws2" || fail "dodge(ws): bar visible overlapping on ws2 (hidden='$(bar_hidden)')"
			ctl workspace 1 >/dev/null; sleep 0.2
			if wait_hidden 0 60; then note "dodge: bar returns switching away from overlapping window"; else fail "dodge: bar stayed hidden after workspace switch away (hidden='$(bar_hidden)')"; fi
			ctl workspace 2 >/dev/null; sleep 0.2
			if wait_hidden 1 60; then note "dodge: bar hides switching to overlapping workspace"; else fail "dodge: bar stayed visible switching to overlapping ws (hidden='$(bar_hidden)')"; fi
			ctl movetoworkspace "$WID2" 1 >/dev/null; sleep 0.2
			if wait_hidden 0 60; then note "dodge: bar returns after overlapping window moves workspace"; else fail "dodge: bar stayed hidden after move-to-workspace (hidden='$(bar_hidden)')"; fi
		else fail "dodge(ws): second test window did not map"; fi
		kill "${WCLIENT2:-}" 2>/dev/null || true

	fi
fi
stop_comp

# ================= scenario 2: autohide =================
if [ -n "$VPTR" ]; then
	sed -i 's/^bar_visibility = dodge$/bar_visibility = autohide/; s/^bar_hide_delay_ms = 0$/bar_hide_delay_ms = 250/' \
		"$T/config/polaris/config"
	if start_comp; then
		wait_mapped || fail "autohide: bar did not map"
		[ "$(bar_hidden)" = "1" ] && note "autohide: bar starts hidden" ||
			fail "autohide: bar did not start hidden (hidden='$(bar_hidden)')"
		sleep 0.2
		env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 5 "$VPTR" move 200 1 >/dev/null 2>&1
		if wait_hidden 0 60; then
			note "autohide: pointer in the top edge strip reveals the bar"
		else
			fail "autohide: bar did not reveal from edge strip (hidden='$(bar_hidden)')"
		fi
		sleep 0.3
		env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 5 "$VPTR" move 600 500 >/dev/null 2>&1
		if wait_hidden 1 80; then
			note "autohide: bar hides after bar_hide_delay_ms once the pointer leaves"
		else
			fail "autohide: bar stayed visible after pointer left (hidden='$(bar_hidden)')"
		fi
		# opening the launcher (Nova, as with Super) must reveal and keep the bar
		ctl launcher menu >/dev/null 2>&1 || ctl launcher >/dev/null 2>&1 || true
		sleep 0.5
		if wait_hidden 0 60; then note "autohide: opening launcher (Super/Nova) reveals the bar"; else fail "autohide: bar stayed hidden with launcher open (hidden='$(bar_hidden)')"; fi
		env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 5 "$VPTR" move 600 500 >/dev/null 2>&1
		sleep 0.6
		[ "$(bar_hidden)" = "0" ] && note "autohide: bar stays visible while launcher is open" || fail "autohide: bar hid under open launcher (hidden='$(bar_hidden)')"
		ctl launcher close >/dev/null 2>&1 || true
		sleep 0.3
		env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 5 "$VPTR" move 600 500 >/dev/null 2>&1
		if wait_hidden 1 80; then note "autohide: bar hides again after launcher closes and pointer leaves"; else fail "autohide: bar stayed visible after launcher close (hidden='$(bar_hidden)')"; fi

	fi
	stop_comp
else
	note "autohide scenario skipped (wlr-virtual-pointer XML unavailable)"
fi

if [ "$fail_count" = 0 ]; then
	echo "BAR DODGE TEST PASSED"
	exit 0
fi
echo "BAR DODGE TEST FAILED ($fail_count)"
exit 1
