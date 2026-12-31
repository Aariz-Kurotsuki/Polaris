#!/bin/bash
# Polaris UI regression: notification popups/panel, DND, dismiss/clear, Quick
# Settings probes and sliders, recent apps and start-menu styles. Runs headless
# with isolated HOME/XDG, fake audio/sysfs, and never touches a live session,
# real audio, brightness, network or power.
#
# Usage: scripts/test-ui.sh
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
[ -x "$BIN/polaris-panel" ] || die "missing $BIN/polaris-panel (run make first)"
[ -x "$BIN/polaris-launcher" ] || die "missing $BIN/polaris-launcher (run make first)"

T=$(mktemp -d /tmp/polaris-ui.XXXXXX) || die "mktemp failed"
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
window_animation_ms = 0
tiling = off
notifications_timeout = 30
CFG

# Fake audio backend that records every call; never touches PipeWire/Pulse.
cat >"$T/bin/wpctl" <<EOF
#!/bin/sh
echo "wpctl \$*" >>"$T/audio.log"
if [ "\$1" = get-volume ]; then echo "Volume: 0.40"; fi
exit 0
EOF
chmod +x "$T/bin/wpctl"
echo 1000 >"$T/sys/class/backlight/fake/max_brightness"
echo 600 >"$T/sys/class/backlight/fake/brightness"

# Fake desktop entry for recent-apps recording.
cat >"$T/data/applications/ui-test.desktop" <<'DESK'
[Desktop Entry]
Type=Application
Name=UI Test
Exec=true
Terminal=false
DESK

# Optional virtual pointer helper for real click/drag coverage.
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
[ -n "$VPTR" ] || skip "virtual pointer helper unavailable; click/drag checks skipped"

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
ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 3 "$CTL" "$@"; }
vptr() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 5 "$VPTR" "$@"; }
shot() { env -i $ENVV WAYLAND_DISPLAY="$WD" timeout 10 grim "$T/artifacts/$1.png" 2>/dev/null; }
panel_open() { ctl status 2>/dev/null | grep -q "panel open mode $1"; }
wait_panel() { # mode
	local i
	for i in $(seq 1 30); do
		panel_open "$1" && return 0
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

sleep 0.6
# --- blur default ---------------------------------------------------------
if ctl status | grep -q '^blur mode cached'; then
	note "blur defaults to cached"
else
	fail "blur default is not cached"
fi

# --- notifications: popup data, panel, DND, dismiss, clear ----------------
ctl notify $'Build done\tAll tests passed' >/dev/null
ctl notify $'Second alert\tAnother message body' >/dev/null
sleep 0.4
J=$(ctl notifications --json)
case "$J" in
	*'"title":"Build done"'*'"title":"Second alert"'*) note "notifications stored and shown" ;;
	*) fail "notification JSON missing entries: $J" ;;
esac
[ -n "$VPTR" ] && shot popup

ctl panel close >/dev/null 2>&1
ctl panel notifications >/dev/null
if wait_panel notifications; then
	note "notifications panel opens"
else
	fail "notifications panel did not open"
fi
[ -n "$VPTR" ] && sleep 0.5 && shot notif-panel

DND=$(ctl notifications-dnd | head -1)
[ "$DND" = "off" ] && note "DND starts off" || fail "DND expected off, got: $DND"
ctl set-config notifications_dnd on >/dev/null
DND=$(ctl notifications-dnd | head -1)
[ "$DND" = "on" ] && note "DND toggles on" || fail "DND expected on, got: $DND"
ctl set-config notifications_dnd off >/dev/null
DND=$(ctl notifications-dnd | head -1)
[ "$DND" = "off" ] && note "DND toggles off" || fail "DND expected off, got: $DND"

ctl notifications-dismiss 1 >/dev/null
J=$(ctl notifications --json)
case "$J" in
	*'"id":1,'*) fail "dismiss kept notification 1: $J" ;;
	*'"id":2,'*) note "dismiss removes one notification" ;;
	*) fail "dismiss result unexpected: $J" ;;
esac
ctl notifications-clear >/dev/null
J=$(ctl notifications --json)
[ "$J" = "[]" ] && note "clear removes all notifications" || fail "clear expected [], got: $J"
ctl panel close >/dev/null 2>&1

# --- Quick Settings: probes, IPC sliders, volume/brightness ---------------
ctl panel quicksettings >/dev/null
if wait_panel quicksettings; then
	note "quick settings panel opens"
else
	fail "quick settings panel did not open"
fi
# Let the panel surface commit its first frame before probing/dragging.
sleep 0.5
# Panel's own wpctl probe must run (bar also probes, so require >= 2 calls).
for _ in $(seq 1 40); do
	[ "$(grep -c 'wpctl get-volume' "$T/audio.log" 2>/dev/null)" -ge 2 ] && break
	sleep 0.1
done
if [ "$(grep -c 'wpctl get-volume' "$T/audio.log" 2>/dev/null)" -ge 2 ]; then
	note "panel probes audio volume"
else
	fail "panel did not probe wpctl (log: $(cat "$T/audio.log" 2>/dev/null))"
fi
[ -n "$VPTR" ] && shot qs-panel

ctl volume set 70 >/dev/null
ctl status | grep -q 'volume 70%' && note "volume IPC set works" || fail "volume set did not report 70%"
ctl brightness set 40 >/dev/null
BR=$(cat "$T/sys/class/backlight/fake/brightness" 2>/dev/null)
[ "$BR" = "400" ] && note "brightness IPC writes sysfs" || fail "brightness expected 400, got: $BR"

if [ -n "$VPTR" ]; then
	sleep 0.3
	vptr drag 1068 345 1164 345
	sleep 0.5
	VOL=$(ctl status | sed -n 's/^volume \([0-9]*\)%.*/\1/p' | head -1)
	if [ -n "$VOL" ] && [ "$VOL" -ge 70 ] && [ "$VOL" -le 90 ]; then
		note "volume slider drag works (${VOL}%)"
	else
		fail "volume slider drag expected 70-90%, got: ${VOL:-unset}"
	fi
	vptr drag 1116 374 1044 374
	sleep 0.5
	BR=$(cat "$T/sys/class/backlight/fake/brightness" 2>/dev/null)
	if [ -n "$BR" ] && [ "$BR" -ge 250 ] && [ "$BR" -le 350 ]; then
		note "brightness slider drag works ($BR/1000)"
	else
		fail "brightness slider drag expected ~300, got: ${BR:-unset}"
	fi
	shot qs-after
fi
ctl panel close >/dev/null 2>&1

# --- recent apps recording ------------------------------------------------
ctl spawn-desktop ui-test >/dev/null 2>&1
for _ in $(seq 1 30); do
	grep -q '^ui-test.desktop$' "$T/state/polaris/recent-apps" 2>/dev/null && break
	sleep 0.1
done
if grep -q '^ui-test.desktop$' "$T/state/polaris/recent-apps" 2>/dev/null; then
	note "desktop launch recorded in recent apps"
else
	fail "recent apps did not record ui-test.desktop"
fi

# --- start menu styles (Nova anchored, Orbit centred) ---------------------
wait_launcher() { # open|closed
	local i
	for i in $(seq 1 30); do
		ctl status 2>/dev/null | grep -q "^launcher $1" && return 0
		sleep 0.1
	done
	return 1
}
ctl launcher menu >/dev/null
if wait_launcher open; then
	note "start menu opens"
else
	fail "start menu did not open"
fi
sleep 0.5
[ -n "$VPTR" ] && shot menu-auto
ctl launcher close >/dev/null
wait_launcher closed
ctl set-config start_menu_style orbit >/dev/null
ctl launcher menu >/dev/null
if wait_launcher open; then
	note "Orbit style menu opens"
else
	fail "Orbit style menu did not open"
fi
sleep 0.5
[ -n "$VPTR" ] && shot menu-orbit
if [ -n "$VPTR" ]; then
	# Right-click is Nova-only: an Orbit row click must be ignored.
	BEFORE=$(ctl pinned 2>/dev/null)
	vptr click 640 284 273
	sleep 0.3
	shot menu-orbit-rclick
	AFTER=$(ctl pinned 2>/dev/null)
	if ctl status 2>/dev/null | grep -q '^launcher open' && [ "$BEFORE" = "$AFTER" ]; then
		note "Orbit ignores application right-click"
	else
		fail "Orbit right-click changed state (before=$BEFORE after=$AFTER)"
	fi
fi
ctl launcher close >/dev/null
wait_launcher closed
ctl set-config start_menu_style nova >/dev/null
ctl launcher menu >/dev/null
if wait_launcher open; then
	note "Nova style menu opens"
else
	fail "Nova style menu did not open"
fi
sleep 0.5
[ -n "$VPTR" ] && shot menu-nova
if [ -n "$VPTR" ]; then
	# Right-click the recent UI Test row (497,325) and pin via row 2.
	vptr click 497 325 273
	sleep 0.3
	shot menu-nova-ctx
	vptr click 546 379
	sleep 0.4
	PINNED=$(ctl pinned 2>/dev/null)
	case "$PINNED" in
		*ui-test.desktop*) note "Nova context menu pins app to taskbar" ;;
		*) fail "Nova context pin failed: $PINNED" ;;
	esac
	shot menu-nova-pinned
	# Unpin the same recent row through the context menu.
	vptr click 497 325 273
	sleep 0.3
	vptr click 546 379
	sleep 0.4
	PINNED=$(ctl pinned 2>/dev/null)
	case "$PINNED" in
		*ui-test.desktop*) fail "Nova context unpin kept app: $PINNED" ;;
		*) note "Nova context menu unpins app from taskbar" ;;
	esac
	# Drag the first all-apps row (497,383) onto the taskbar (600,695).
	( vptr drag 497 383 600 695 ) &
	VJ=$!
	sleep 0.12
	shot menu-nova-drag
	wait "$VJ"
	sleep 0.4
	PINNED=$(ctl pinned 2>/dev/null)
	case "$PINNED" in
		*nm-connection-editor.desktop*) note "Nova drag to taskbar pins app" ;;
		*) fail "Nova drag pin failed: $PINNED" ;;
	esac
	if wait_launcher closed; then
		note "drag-to-pin closes start menu"
	else
		fail "start menu stayed open after drag-to-pin"
	fi
	shot taskbar-pinned
fi
ctl launcher close >/dev/null 2>&1
wait_launcher closed
if [ -n "$VPTR" ]; then
	# A plain click on the Nova recent row still launches the app.
	ctl launcher menu >/dev/null
	wait_launcher open || fail "Nova menu did not reopen for click test"
	sleep 0.5
	vptr click 497 325
	sleep 0.4
	if wait_launcher closed; then
		note "Nova plain click launches app"
	else
		fail "Nova plain click did not launch app"
		ctl launcher close >/dev/null 2>&1
		wait_launcher closed
	fi
fi

# --- virtual pointer: bell click, DND click, dismiss/clear clicks ---------
if [ -n "$VPTR" ]; then
	ctl notifications-clear >/dev/null 2>&1
	ctl notify $'Build done\tAll tests passed' >/dev/null
	ctl notify $'Second alert\tAnother message body' >/dev/null
	sleep 0.5
	vptr click 1072 697
	if wait_panel notifications; then
		note "bell click opens notifications panel"
	else
		fail "bell click did not open notifications panel"
	fi
	sleep 0.4
	vptr click 999 434
	sleep 0.4
	[ "$(ctl notifications-dnd | head -1)" = "on" ] && note "DND click toggles on" || fail "DND click did not toggle on"
	vptr click 999 434
	sleep 0.4
	[ "$(ctl notifications-dnd | head -1)" = "off" ] && note "DND click toggles off" || fail "DND click did not toggle off"
	vptr click 1234 503
	sleep 0.5
	J=$(ctl notifications --json)
	case "$J" in
		*'Build done'*) fail "card X did not dismiss first notification: $J" ;;
		*'Second alert'*) note "card dismiss removes first notification" ;;
		*) fail "card dismiss unexpected: $J" ;;
	esac
	vptr click 1082 629
	sleep 0.5
	J=$(ctl notifications --json)
	[ "$J" = "[]" ] && note "Clear all click empties notifications" || fail "Clear all click left: $J"
	ctl panel close >/dev/null 2>&1
	wait_no_panel || true
	sleep 0.2
	vptr click 1250 697
	if wait_panel quicksettings; then
		note "quick settings button opens panel"
		ctl panel close >/dev/null 2>&1
		wait_no_panel || true
		sleep 0.2
	else
		fail "quick settings button did not open panel"
	fi
	vptr click 1151 697
	if wait_panel clipboard && ctl rect polaris-clip >/dev/null 2>&1; then
		note "clipboard bar button opens the docked clipboard panel"
		if ctl windows 2>/dev/null | grep -q 'polaris-clip'; then
			fail "docked clipboard panel appears as a normal window"
		else
			note "docked clipboard panel is not listed as a window"
		fi
		vptr click 1151 697
		CLOSED=0
		for _ in $(seq 1 40); do
			if ctl status 2>/dev/null | grep -q '^panel closed'; then CLOSED=1; break; fi
			sleep 0.1
		done
		if [ "$CLOSED" = 1 ]; then
			note "clipboard bar button toggles the docked panel closed"
		else
			fail "second clipboard bar click did not close the panel"
			ctl panel close >/dev/null 2>&1
		fi
		sleep 0.2
	else
		fail "clipboard bar button did not open the docked clipboard panel"
		ctl panel close >/dev/null 2>&1
	fi
fi

# --- screenshot: PNG, thumbnail notification, flash/shrink animation -------
ctl notifications-clear >/dev/null 2>&1
rm -f "$T/artifacts/ctl-shot.png"
if ctl screenshot "$T/artifacts/ctl-shot.png" >/dev/null 2>&1 &&
   [ -s "$T/artifacts/ctl-shot.png" ]; then
	note "ctl screenshot writes a PNG"
else
	fail "ctl screenshot did not write $T/artifacts/ctl-shot.png"
fi
sleep 0.2
J=$(ctl notifications --json)
case "$J" in
	*'"title":"Screenshot saved"'*"$T/artifacts/ctl-shot.png"*)
		note "screenshot notification has title, path and preview" ;;
	*) fail "screenshot notification missing: $J" ;;
esac
[ -n "$VPTR" ] && shot screenshot-anim
sleep 0.7
[ -n "$VPTR" ] && shot screenshot-notif

# DND: still saves and queues the notification, but no popup/animation.
ctl set-config notifications_dnd on >/dev/null
ctl notifications-clear >/dev/null 2>&1
rm -f "$T/artifacts/ctl-shot-dnd.png"
if ctl screenshot "$T/artifacts/ctl-shot-dnd.png" >/dev/null 2>&1 &&
   [ -s "$T/artifacts/ctl-shot-dnd.png" ]; then
	note "screenshot while DND saves PNG"
else
	fail "screenshot while DND failed"
fi
J=$(ctl notifications --json)
case "$J" in
	*'"title":"Screenshot saved"'*) note "DND screenshot still stored" ;;
	*) fail "DND screenshot notification missing: $J" ;;
esac
ctl set-config notifications_dnd off >/dev/null
ctl notifications-clear >/dev/null 2>&1

# Area screenshot via virtual-pointer drag; checks crop file + notification.
if [ -n "$VPTR" ]; then
	rm -f "$T/artifacts/ctl-area-shot.png"
	ctl screenshot-area "$T/artifacts/ctl-area-shot.png" >/dev/null 2>&1
	sleep 0.3
	vptr drag 100 100 500 400
	for _ in $(seq 1 40); do
		[ -s "$T/artifacts/ctl-area-shot.png" ] && break
		sleep 0.1
	done
	if [ -s "$T/artifacts/ctl-area-shot.png" ]; then
		note "area screenshot drag writes a PNG"
	else
		fail "area screenshot drag did not write a PNG"
	fi
	sleep 0.2
	J=$(ctl notifications --json)
	case "$J" in
		*'"title":"Area screenshot saved"'*"$T/artifacts/ctl-area-shot.png"*)
			note "area screenshot notification has title, path and preview" ;;
		*) fail "area screenshot notification missing: $J" ;;
	esac
	shot area-anim
	sleep 0.7
	shot area-notif
fi

if [ "$fail_count" = "0" ]; then
	printf 'ALL UI CHECKS PASSED\n'
	exit 0
fi
printf '%d UI CHECK(S) FAILED\n' "$fail_count"
exit 1
