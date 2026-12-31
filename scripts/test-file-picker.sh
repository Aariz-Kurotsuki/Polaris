#!/bin/bash
# Polaris file-picker (XDG portal) regression: under an isolated headless
# Polaris session with a private D-Bus and runtime directory, a portal
# FileChooser.OpenFile request must activate the installed ATEX backend with
# the session environment Polaris publishes (WAYLAND_DISPLAY and the private
# XDG_RUNTIME_DIR) and its chooser window must map in Polaris. Skips cleanly
# when the portal or the ATEX backend is not installed. Never touches a live
# session.
#
# Usage: scripts/test-file-picker.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1 (keep temp dir)
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${POLARIS_BUILD_DIR:-$ROOT/build}"
CTL="$BIN/polaris-ctl"

fail_count=0
note() { printf '  [ok] %s\n' "$*"; }
fail() { printf '  FAIL: %s\n' "$*"; fail_count=$((fail_count + 1)); }
die() { printf 'FATAL: %s\n' "$*" >&2; exit 2; }

if [ "${POLARIS_PICKER_INNER:-}" != 1 ]; then
	[ -x "$BIN/polaris" ] || die "missing $BIN/polaris (run make first)"
	[ -x "$CTL" ] || die "missing $CTL (run make first)"
	[ -x "$BIN/polaris-bar" ] || die "missing $BIN/polaris-bar (run make first)"
	command -v dbus-run-session >/dev/null 2>&1 || { echo "SKIP: dbus-run-session not installed"; exit 0; }
	command -v gdbus >/dev/null 2>&1 || { echo "SKIP: gdbus not installed"; exit 0; }
	portal_bin=
	for p in /usr/lib/xdg-desktop-portal /usr/libexec/xdg-desktop-portal; do
		[ -x "$p" ] && portal_bin=$p && break
	done
	[ -n "$portal_bin" ] || command -v xdg-desktop-portal >/dev/null 2>&1 || { echo "SKIP: xdg-desktop-portal not installed"; exit 0; }
	command -v atex-ui >/dev/null 2>&1 || [ -x /usr/local/bin/atex-ui ] || { echo "SKIP: atex-ui not installed"; exit 0; }
	atex_found=0
	for d in "${XDG_DATA_HOME:-$HOME/.local/share}" /usr/local/share /usr/share; do
		for s in "$d/dbus-1/services/org.freedesktop.impl.portal.desktop.atex.service" \
			"$d/xdg-desktop-portal/portals/atex.portal"; do
			[ -e "$s" ] && atex_found=1 && break 2
		done
	done
	[ "$atex_found" = 1 ] || { echo "SKIP: ATEX portal backend not installed"; exit 0; }

	T=$(mktemp -d /tmp/polaris-picker.XXXXXX) || die "mktemp failed"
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
	export POLARIS_PICKER_INNER=1 POLARIS_PICKER_T="$T"
	exec env -u DBUS_SESSION_BUS_ADDRESS -u WAYLAND_DISPLAY -u DISPLAY -u XDG_DATA_DIRS \
		XDG_RUNTIME_DIR="$T/rt" dbus-run-session -- "$0" "$@"
fi

T=$POLARIS_PICKER_T
BEFORE_ATEX=$(pgrep -x atex-ui 2>/dev/null | tr '\n' ' ')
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
	# Only kill ATEX processes activated on this test's private session bus.
	for pid in $(pgrep -x atex-ui 2>/dev/null); do
		case " $BEFORE_ATEX " in *" $pid "*) continue ;; esac
		if tr '\0' '\n' <"/proc/$pid/environ" 2>/dev/null | grep -qxF "DBUS_SESSION_BUS_ADDRESS=$DBUS_SESSION_BUS_ADDRESS"; then
			kill "$pid" 2>/dev/null
		fi
	done
	wait 2>/dev/null
	if [ "${KEEP:-0}" = 1 ]; then echo "  kept $T"; else rm -rf "$T"; fi
}
trap cleanup EXIT INT TERM

"$BIN/polaris" --headless >"$T/p.log" 2>&1 &
PIDS="$PIDS $!"
for _ in $(seq 1 120); do
	[ -S "$T/rt/wayland-0" ] && [ -S "$T/rt/polaris/ipc.sock" ] && break
	sleep 0.05
done
[ -S "$T/rt/wayland-0" ] || die "polaris did not create a Wayland socket"
[ -S "$T/rt/polaris/ipc.sock" ] || die "polaris did not create its IPC socket"
sleep 0.8

if ! gdbus call --session --dest org.freedesktop.portal.Desktop \
	--object-path /org/freedesktop/portal/desktop \
	--method org.freedesktop.portal.FileChooser.OpenFile "" "Pick a file" "{}" \
	>"$T/gdbus.out" 2>"$T/gdbus.err"; then
	cat "$T/gdbus.err" >&2
	fail "portal FileChooser.OpenFile request failed"
	exit 1
fi
note "portal FileChooser.OpenFile accepted"

found_env=0
for _ in $(seq 1 60); do
	for pid in $(pgrep -x atex-ui 2>/dev/null); do
		case " $BEFORE_ATEX " in *" $pid "*) continue ;; esac
		envs=$(tr '\0' '\n' <"/proc/$pid/environ" 2>/dev/null)
		if echo "$envs" | grep -qxF "WAYLAND_DISPLAY=wayland-0" &&
			echo "$envs" | grep -qxF "XDG_RUNTIME_DIR=$T/rt"; then
			found_env=1
			break
		fi
	done
	[ "$found_env" = 1 ] && break
	sleep 0.1
done
if [ "$found_env" = 1 ]; then
	note "portal backend received WAYLAND_DISPLAY and private XDG_RUNTIME_DIR"
else
	fail "portal backend did not receive Polaris session environment"
fi

mapped=0
status=
for _ in $(seq 1 60); do
	status=$("$CTL" status 2>/dev/null)
	if echo "$status" | grep -q 'atex-chooser'; then mapped=1; break; fi
	sleep 0.1
done
if [ "$mapped" = 1 ]; then
	note "ATEX chooser mapped: $(echo "$status" | grep 'atex-chooser' | head -1 | sed 's/^[[:space:]]*//')"
	if echo "$status" | grep -q '^focused [0-9]'; then
		note "chooser is focused"
	else
		fail "chooser did not take focus"
	fi
	"$CTL" screenshot "$T/chooser.png" >/dev/null 2>&1
	if [ -s "$T/chooser.png" ]; then
		note "screenshot captured ($(stat -c %s "$T/chooser.png") bytes)"
	else
		fail "screenshot failed"
	fi
else
	fail "ATEX chooser window did not map in Polaris"
	tail -15 "$T/p.log" | sed 's/^/    /'
fi

if [ "$fail_count" -eq 0 ]; then echo "ALL FILE PICKER CHECKS PASSED"; else echo "$fail_count FILE PICKER CHECK(S) FAILED"; fi
exit "$fail_count"
