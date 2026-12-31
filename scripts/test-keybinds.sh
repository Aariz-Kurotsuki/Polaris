#!/bin/bash
# Keybinding regression test (KEYS):
#  - Alt+1..9 reach the focused application (never grabbed as workspaces)
#  - Super+1..9 switch workspaces
#  - Alt+Tab switches windows (previews off and on)
#  - Super+grave cycles windows of the same app
#  - Super+Tab opens the workspace overview
#  - Super+Alt+arrows focus by direction in a tiled workspace
#  - Super+Ctrl+1..9 activate taskbar items (pinned, then unpinned)
#  - keybinds override in config rebinds an action
#
# Runs headless with isolated HOME/XDG and never touches a live session.
# Usage: scripts/test-keybinds.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1,
#        ART_DIR (screenshots; default: temp dir)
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
pkg-config --exists xkbcommon 2>/dev/null || { echo "SKIP: xkbcommon dev files unavailable"; exit 0; }

XDGXML=""
for p in /usr/share/wayland-protocols/stable/xdg-shell/xdg-shell.xml \
	/usr/share/wayland-protocols/xdg-shell.xml; do
	[ -f "$p" ] && { XDGXML=$p; break; }
done
[ -n "$XDGXML" ] || { echo "SKIP: xdg-shell.xml unavailable"; exit 0; }
VKXML=""
for p in "$ROOT/protocols/wlr-virtual-keyboard-unstable-v1.xml" \
	/usr/share/wlr-protocols/unstable/wlr-virtual-keyboard-unstable-v1.xml \
	/usr/share/wlr-protocols/wlr-virtual-keyboard-unstable-v1.xml; do
	[ -f "$p" ] && { VKXML=$p; break; }
done
[ -n "$VKXML" ] || { echo "SKIP: wlr-virtual-keyboard XML unavailable"; exit 0; }

PASS=0
FAIL=0
ok() { printf '  [ok] %s\n' "$*"; PASS=$((PASS + 1)); }
bad() { printf '  FAIL: %s\n' "$*"; FAIL=$((FAIL + 1)); }

T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-keys.XXXXXX") || { echo "FATAL: mktemp failed"; exit 2; }
ART=${ART_DIR:-$T/artifacts}
mkdir -p "$T"/{home,rt,config/polaris,cache,state} "$ART" || { echo "FATAL: mkdir failed"; rm -rf "$T"; exit 2; }
chmod 700 "$T/rt"
ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state PATH=/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_TEST_POWER_BLOCK=1 POLARIS_LOG_FILE=$T/polaris.log"

wayland-scanner client-header "$XDGXML" "$T/xdg-shell-client-protocol.h" 2>/dev/null || { echo "FATAL: xdg-shell header failed"; rm -rf "$T"; exit 2; }
wayland-scanner private-code "$XDGXML" "$T/xdg-shell-protocol.c" 2>/dev/null || { echo "FATAL: xdg-shell code failed"; rm -rf "$T"; exit 2; }
cc -O2 -I"$T" $(pkg-config --cflags wayland-client xkbcommon) "$ROOT/scripts/keyclient.c" \
	"$T/xdg-shell-protocol.c" -o "$T/keyclient" \
	$(pkg-config --libs wayland-client xkbcommon) 2>/dev/null ||
	{ echo "FATAL: keyclient build failed"; rm -rf "$T"; exit 2; }
wayland-scanner client-header "$VKXML" "$T/vk-client.h" 2>/dev/null || { echo "FATAL: vk header failed"; rm -rf "$T"; exit 2; }
wayland-scanner private-code "$VKXML" "$T/vk-protocol.c" 2>/dev/null || { echo "FATAL: vk code failed"; rm -rf "$T"; exit 2; }
sed 's#wlr-virtual-keyboard-unstable-v1-client-protocol.h#vk-client.h#' "$ROOT/scripts/vkey.c" >"$T/vkey.c" || { echo "FATAL: vkey prepare failed"; rm -rf "$T"; exit 2; }
cc -O2 -I"$T" $(pkg-config --cflags wayland-client xkbcommon) "$T/vkey.c" \
	"$T/vk-protocol.c" -o "$T/vkey" \
	$(pkg-config --libs wayland-client xkbcommon) 2>/dev/null ||
	{ echo "FATAL: vkey build failed"; rm -rf "$T"; exit 2; }
KEYCLIENT="$T/keyclient"
VKEY="$T/vkey"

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
focus_new_windows = on
focus_stealing = high
focus_rise_delay_ms = 0
workspace_overview = on
alt_tab_previews = off
pinned = alpha.desktop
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
		sleep 0.25
	fi
}
ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$CTL" "$@"; }
vkey() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" timeout 15 "$VKEY" "$@"; }
state() { ctl status --json 2>/dev/null | tail -1; }
focused() { state | jq -r '.focused'; }
workspace() { state | jq -r '.workspace'; }
win_field() { state | jq -r --argjson id "$1" --arg f "$2" '.windows[]?|select(.id==$id)|.[$f]'; }
wait_focused() {
	local i
	for i in $(seq 1 80); do
		[ "$(focused)" = "$1" ] && return 0
		sleep 0.05
	done
	return 1
}
wait_ws() {
	local i
	for i in $(seq 1 80); do
		[ "$(workspace)" = "$1" ] && return 0
		sleep 0.05
	done
	return 1
}
wait_min() { # id expected(true/false)
	local i
	for i in $(seq 1 80); do
		[ "$(win_field "$1" minimized)" = "$2" ] && return 0
		sleep 0.05
	done
	return 1
}
WID=""
spawn_win() { # APP TITLE LOG
	WID=""
	env -i $ENVV WAYLAND_DISPLAY="$WD" "$KEYCLIENT" "$1" "$2" "$3" >/dev/null 2>&1 &
	PIDS="$PIDS $!"
	local i id
	for i in $(seq 1 100); do
		id=$(state | jq -r --arg t "$2" '.windows[]?|select(.title==$t)|.id' | head -1)
		if [ -n "$id" ] && [ "$id" != "null" ]; then WID=$id; return 0; fi
		sleep 0.05
	done
	return 1
}
emit_keys_clean() { # file
	[ -f "$1" ] || return 0
	grep -Ev '^(Shift_L|Control_L|Alt_L|Super_L) ' "$1" | grep -E "$2" || true
}

# ================= scenario 1: defaults =================
if start_comp "tiling = on"; then
	spawn_win alpha A1 "$T/a1.keys" || bad "A1 did not map"; A1=$WID
	spawn_win alpha A2 "$T/a2.keys" || bad "A2 did not map"; A2=$WID
	spawn_win beta B1 "$T/b1.keys" || bad "B1 did not map"; B1=$WID
	sleep 0.3
	if [ -z "$A1" ] || [ -z "$A2" ] || [ -z "$B1" ]; then
		bad "window ids missing (A1='$A1' A2='$A2' B1='$B1')"
	else
		# ---- Alt+1..9 reaches the application ----
		ctl focus "$A1" >/dev/null 2>&1
		wait_focused "$A1" || bad "could not focus A1"
		: >"$T/a1.keys"
		for k in 1 2 3 4 5 6 7 8 9; do
			vkey combo alt "$k" >/dev/null 2>&1
		done
		sleep 0.25
		missing=""
		for k in 1 2 3 4 5 6 7 8 9; do
			grep -q "^$k press$" "$T/a1.keys" || missing="$missing $k"
		done
		if [ -z "$missing" ] && [ "$(workspace)" = "1" ] && [ "$(focused)" = "$A1" ]; then
			ok "Alt+1..9 are delivered to the focused app and do not switch workspaces"
		else
			bad "Alt digits: missing='$missing' ws=$(workspace) focused=$(focused) (A1=$A1)"
		fi

		# ---- Super+1..9 switches workspaces ----
		vkey combo super 2 >/dev/null 2>&1
		wait_ws 2 && ok "Super+2 switches to workspace 2" || bad "Super+2 did not switch workspace (ws=$(workspace))"
		vkey combo super 9 >/dev/null 2>&1
		wait_ws 9 && ok "Super+9 switches to workspace 9" || bad "Super+9 did not switch workspace (ws=$(workspace))"
		vkey combo super 1 >/dev/null 2>&1
		wait_ws 1 && ok "Super+1 switches back to workspace 1" || bad "Super+1 did not switch workspace (ws=$(workspace))"
		ctl focus "$A1" >/dev/null 2>&1
		wait_focused "$A1" || true

		# ---- Alt+Tab switches windows (previews off) ----
		: >"$T/a1.keys"; : >"$T/a2.keys"; : >"$T/b1.keys"
		prev=$(focused)
		vkey combo alt Tab >/dev/null 2>&1
		sleep 0.3
		now=$(focused)
		if [ "$now" != "$prev" ] && [ "$now" != "-1" ] && [ -n "$now" ]; then
			ok "Alt+Tab switches windows (previews off): $prev -> $now"
		else
			bad "Alt+Tab did not switch windows (focused stayed $prev)"
		fi
		vkey combo alt Tab >/dev/null 2>&1
		sleep 0.3
		now2=$(focused)
		[ "$now2" != "$now" ] && ok "Alt+Tab cycles again: $now -> $now2" || bad "Alt+Tab did not cycle (stayed $now)"
		if cat "$T/a1.keys" "$T/a2.keys" "$T/b1.keys" | grep -q '^Tab '; then
			bad "Alt+Tab leaked the Tab key to a client"
		else
			ok "Alt+Tab is consumed by the compositor"
		fi

		# ---- Super+grave cycles windows of the same app ----
		ctl focus "$A1" >/dev/null 2>&1
		wait_focused "$A1" || bad "could not focus A1 before same-app"
		vkey combo super grave >/dev/null 2>&1
		wait_focused "$A2" && ok "Super+grave cycles to the other alpha window" ||
			bad "Super+grave expected A2 ($A2), got $(focused)"
		vkey combo super grave >/dev/null 2>&1
		wait_focused "$A1" && ok "Super+grave cycles back to the first alpha window" ||
			bad "Super+grave expected A1 ($A1), got $(focused)"

		# ---- Super+Tab opens overview ----
		vkey combo super Tab >/dev/null 2>&1
		sleep 0.35
		ext=$(ctl extras status 2>/dev/null | tr -d '\r')
		case "$ext" in
			*"extras overview"*) ok "Super+Tab opens the workspace overview ($ext)" ;;
			*) bad "Super+Tab did not open overview (status: '$ext')" ;;
		esac
		ctl screenshot "$ART/keybind-overview.png" >/dev/null 2>&1 || true
		vkey key Escape >/dev/null 2>&1
		sleep 0.3
		ctl extras status 2>/dev/null | grep -q 'extras closed' &&
			ok "Escape closes the overview" || bad "overview stayed open after Escape"

		# ---- Super+Alt+arrows focus by direction ----
		LEFT_ID=$(state | jq -r '.windows[] | "\(.x) \(.id)"' | sort -n | head -1 | awk '{print $2}')
		LEFT_X=$(win_field "$LEFT_ID" x)
		if [ -n "$LEFT_ID" ] && [ -n "$LEFT_X" ]; then
			ctl focus "$LEFT_ID" >/dev/null 2>&1
			wait_focused "$LEFT_ID" || bad "could not focus left window"
			vkey combo super,alt Right >/dev/null 2>&1
			sleep 0.3
			NEW_ID=$(focused)
			NEW_X=$(win_field "$NEW_ID" x)
			if [ "$NEW_ID" != "$LEFT_ID" ] && [ -n "$NEW_X" ] && [ "$NEW_X" -gt "$LEFT_X" ]; then
				ok "Super+Alt+Right focuses a tile to the right ($LEFT_ID -> $NEW_ID)"
			else
				bad "Super+Alt+Right: focused=$NEW_ID x='$NEW_X' (left $LEFT_ID x=$LEFT_X)"
			fi
			vkey combo super,alt Left >/dev/null 2>&1
			wait_focused "$LEFT_ID" && ok "Super+Alt+Left focuses the tile to the left" ||
				bad "Super+Alt+Left expected left $LEFT_ID, got $(focused)"
		else
			bad "could not determine tiled window geometry (left='$LEFT_ID' x='$LEFT_X')"
		fi

		# ---- Super+Ctrl+1..9 taskbar app ----
		ctl focus "$A1" >/dev/null 2>&1
		wait_focused "$A1" || bad "could not focus A1 before taskbar test"
		vkey combo super,ctrl 1 >/dev/null 2>&1
		wait_min "$A1" true && ok "Super+Ctrl+1 minimizes the active pinned taskbar app" ||
			bad "Super+Ctrl+1 did not minimize active A1 (min=$(win_field "$A1" minimized))"
		vkey combo super,ctrl 1 >/dev/null 2>&1
		wait_focused "$A2" && ok "Super+Ctrl+1 focuses another window of the pinned app" ||
			bad "Super+Ctrl+1 expected A2 ($A2), got $(focused)"
		vkey combo super,ctrl 2 >/dev/null 2>&1
		wait_focused "$B1" && ok "Super+Ctrl+2 focuses the first unpinned taskbar window" ||
			bad "Super+Ctrl+2 expected B1 ($B1), got $(focused)"
		: >"$T/b1.keys"
		ctl focus "$B1" >/dev/null 2>&1
		wait_focused "$B1" || true
		vkey combo super,ctrl 9 >/dev/null 2>&1
		sleep 0.25
		if [ "$(focused)" = "$B1" ] && [ "$(workspace)" = "1" ] && ! grep -q '^9 ' "$T/b1.keys"; then
			ok "Super+Ctrl+9 (no ninth taskbar item) is consumed without effect"
		else
			bad "out-of-range taskbar binding leaked or acted (focused=$(focused) ws=$(workspace) log=$(tr '\n' ' ' <"$T/b1.keys"))"
		fi
		ctl screenshot "$ART/keybind-windows.png" >/dev/null 2>&1 || true
	fi
fi
stop_comp

# ================= scenario 2: Alt+Tab previews on =================
if start_comp "tiling = on" "alt_tab_previews = on"; then
	spawn_win alpha PA "$T/pa.keys" || bad "PA did not map"; PA=$WID
	spawn_win beta PB "$T/pb.keys" || bad "PB did not map"; PB=$WID
	sleep 0.3
	if [ -n "$PA" ] && [ -n "$PB" ]; then
		ctl focus "$PA" >/dev/null 2>&1
		wait_focused "$PA" || true
		vkey combo alt Tab >/dev/null 2>&1
		sleep 0.4
		now=$(focused)
		ext=$(ctl extras status 2>/dev/null | tr -d '\r')
		if [ "$now" = "$PB" ] && [ "$ext" = "extras closed" ]; then
			ok "Alt+Tab with previews opens and commits the switcher on Alt release"
		else
			bad "Alt+Tab previews: focused=$now (want $PB) extras='$ext'"
		fi
	else
		bad "preview scenario windows missing"
	fi
fi
stop_comp

# ================= scenario 3: config rebind =================
if start_comp "tiling = off" "keybinds = taskbar-1=Super+Ctrl+9"; then
	spawn_win alpha RA "$T/ra.keys" || bad "RA did not map"; RA=$WID
	sleep 0.25
	if [ -n "$RA" ]; then
		ctl focus "$RA" >/dev/null 2>&1
		wait_focused "$RA" || true
		: >"$T/ra.keys"
		vkey combo super,ctrl 1 >/dev/null 2>&1
		sleep 0.3
		if [ "$(win_field "$RA" minimized)" = "false" ] && grep -q '^1 press$' "$T/ra.keys"; then
			ok "rebinding taskbar-1 frees its old chord Super+Ctrl+1 for the app"
		else
			bad "old chord Super+Ctrl+1 still acted after rebind (min=$(win_field "$RA" minimized))"
		fi
		vkey combo super,ctrl 9 >/dev/null 2>&1
		wait_min "$RA" true && ok "rebound taskbar-1=Super+Ctrl+9 activates the pinned app" ||
			bad "rebound chord Super+Ctrl+9 did not minimize RA"
	fi
fi
stop_comp

printf 'PASS=%d FAIL=%d\n' "$PASS" "$FAIL"
[ "$FAIL" -eq 0 ] && [ "$PASS" -gt 0 ]
