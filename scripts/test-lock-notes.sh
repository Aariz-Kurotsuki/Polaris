#!/bin/bash
# Polaris lock-screen inline notes editor regression: double-click a notes
# custom card, type, cancel with Esc, save with Ctrl+Enter, multi-line text,
# and click-outside save. Runs headless with isolated HOME/XDG; never touches
# a live session.
#
# Usage: scripts/test-lock-notes.sh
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
[ -x "$BIN/polaris-lock" ] || die "missing $BIN/polaris-lock (run make first)"
[ -x "$CTL" ] || die "missing $CTL (run make first)"
command -v wayland-scanner >/dev/null 2>&1 || die "missing wayland-scanner"
command -v cc >/dev/null 2>&1 || die "missing cc"
command -v grim >/dev/null 2>&1 || skip "grim unavailable; screenshot checks skipped"
command -v python3 >/dev/null 2>&1 || die "missing python3 (needed for checks)"
python3 -c 'import PIL' 2>/dev/null || die "PIL is required for pixel checks"
TIMEOUT=$(command -v timeout || true)
[ -n "$TIMEOUT" ] || die "missing timeout"

T=$(mktemp -d /tmp/polaris-locknotes.XXXXXX) || die "mktemp failed"
mkdir -p "$T"/{bin,pam,artifacts,src}
P=""
cleanup() {
	if [ -n "$P" ]; then kill "$P" 2>/dev/null; fi
	sleep 0.2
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

# --- input helpers (virtual pointer + virtual keyboard) ---------------------
VPXML=/usr/share/wlr-protocols/unstable/wlr-virtual-pointer-unstable-v1.xml
[ -f "$VPXML" ] || die "missing $VPXML"
wayland-scanner client-header "$VPXML" "$T/src/vptr-client.h" || die "vptr header failed"
wayland-scanner private-code "$VPXML" "$T/src/vptr-protocol.c" || die "vptr code failed"
sed 's#wlr-virtual-pointer-unstable-v1-client-protocol.h#vptr-client.h#' \
	"$ROOT/scripts/vptr.c" >"$T/src/vptr.c"
cc -O2 -I"$T/src" $(pkg-config --cflags wayland-client) "$T/src/vptr.c" \
	"$T/src/vptr-protocol.c" -o "$T/bin/vptr" \
	$(pkg-config --libs wayland-client) || die "vptr build failed"
VKXML="$ROOT/protocols/wlr-virtual-keyboard-unstable-v1.xml"
[ -f "$VKXML" ] || die "missing $VKXML"
wayland-scanner client-header "$VKXML" "$T/src/vk-client.h" || die "vkey header failed"
wayland-scanner private-code "$VKXML" "$T/src/vk-protocol.c" || die "vkey code failed"
sed 's#wlr-virtual-keyboard-unstable-v1-client-protocol.h#vk-client.h#' \
	"$ROOT/scripts/vkey.c" >"$T/src/vkey.c"
cc -O2 -I"$T/src" $(pkg-config --cflags wayland-client xkbcommon) "$T/src/vkey.c" \
	"$T/src/vk-protocol.c" -o "$T/bin/vkey" \
	$(pkg-config --libs wayland-client xkbcommon) || die "vkey build failed"

D="$T/run"
mkdir -p "$D"/{home,rt,config/polaris,cache,state,data}
chmod 700 "$D/rt"

cat >"$D/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
theme = black
palette = moss
glass = off
bar = off
window_animation_ms = 0
tiling = off
notifications_timeout = 30
lock_enabled = on
lock_show_monitor = off
lock_show_quote = off
lock_show_session = off
CFG

# One notes card in the lower-left; all fixed cards hidden.
cat >"$D/config/polaris/lock-layout.json" <<'JSON'
{
  "version": 1,
  "cards": [
    {"id": "monitor", "visible": false},
    {"id": "session", "visible": false},
    {"id": "quote", "visible": false},
    {"id": "media", "visible": false}
  ],
  "custom_cards": [
    {"id": "scratch", "type": "notes", "title": "Scratch",
     "content": "seed note", "visible": true,
     "x": 0.05, "y": 0.60, "w": 0.26, "h": 0.20,
     "opacity": 0.95, "blur": false, "radius": 18, "font_scale": 1.0}
  ]
}
JSON
LAYOUT=$D/config/polaris/lock-layout.json

# Test-only PAM module (never installed).
cc -shared -fPIC -O2 -Wall -Wextra "$ROOT/tests/pam_locktest.c" \
	-o "$T/pam_locktest.so" -lpam || die "test PAM module build failed"
cat >"$T/pam/polaris-lock-test" <<EOF
auth required $T/pam_locktest.so starlight
account required pam_permit.so
session required pam_permit.so
EOF
cat >"$T/bin/polaris-lock" <<EOF
#!/bin/sh
exec "$BIN/polaris-lock" --pam-service polaris-lock-test --pam-conf-dir "$T/pam" "\$@"
EOF
chmod +x "$T/bin/polaris-lock"

ENVV="HOME=$D/home XDG_RUNTIME_DIR=$D/rt XDG_CONFIG_HOME=$D/config XDG_CACHE_HOME=$D/cache XDG_STATE_HOME=$D/state XDG_DATA_HOME=$D/data PATH=$T/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1 POLARIS_LOG_FILE=$D/p.log"
env -i $ENVV "$BIN/polaris" --headless >"$D/p.log" 2>&1 &
P=$!
for i in $(seq 1 150); do
	[ -S "$D/rt/polaris/ipc.sock" ] && break
	kill -0 "$P" 2>/dev/null || break
	sleep 0.1
done
[ -S "$D/rt/polaris/ipc.sock" ] || die "compositor did not start (see $D/p.log)"
sleep 0.3
WD=$(sed -n 's/.*socket \([^)]*\)).*/\1/p' "$D/p.log" | tail -1)
[ -n "$WD" ] || die "no Wayland socket in $D/p.log"

ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$CTL" "$@"; }
vptr() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 5 "$T/bin/vptr" "$@"; }
vkey() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 20 "$T/bin/vkey" "$@"; }
shot() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 10 grim "$1" 2>/dev/null; }
log_count() { grep -c "$1" "$D/p.log" 2>/dev/null || true; }
wait_count() { # pattern count
	local i
	for i in $(seq 1 120); do
		[ "$(log_count "$1")" -ge "$2" ] && return 0
		sleep 0.1
	done
	return 1
}
json_content() {
	python3 - "$LAYOUT" <<'PY'
import json, sys
d = json.load(open(sys.argv[1]))
sys.stdout.write(d["custom_cards"][0]["content"])
PY
}
still_locked() { ctl status --json 2>/dev/null | grep -q '"locked":true'; }

# Card geometry: x=0.05+0.13, y=0.60+0.10 of 1280x720 -> (230, 504).
CX=230
CY=504

OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ]; then
	note "ctl lock launched the native locker"
else
	fail "ctl lock failed (rc=$RC): $OUT"
fi
wait_count 'lock surface configured' 1 || fail "lock surface never configured"
sleep 0.6
still_locked && note "session is locked" || fail "session is not locked after lock"

shot "$T/artifacts/before.png" || fail "baseline screenshot failed"
[ "$(json_content)" = "seed note" ] && note "seed note loaded from lock-layout.json" || fail "unexpected initial content: $(json_content)"

# 1. Double-click the notes card -> editor opens.
vptr dblclick "$CX" "$CY" >/dev/null 2>&1 || true
wait_count 'lock note: editing card 0' 1 && note "double-click opens the notes editor" || fail "notes editor did not open"
sleep 0.3
shot "$T/artifacts/editing.png" || fail "editing screenshot failed"
if python3 - "$T/artifacts/before.png" "$T/artifacts/editing.png" <<'PY'
import sys
from PIL import Image, ImageChops
a = Image.open(sys.argv[1]).convert('RGB').crop((64, 432, 397, 576))
b = Image.open(sys.argv[2]).convert('RGB').crop((64, 432, 397, 576))
diff = ImageChops.difference(a, b)
bbox = diff.getbbox()
sys.exit(0 if bbox is not None else 1)
PY
then
	note "editor changes the card rendering (accent border/caret)"
else
	fail "editing the card produced no visual change"
fi

# 2. Typing goes to the note, not the unlock prompt; Esc cancels.
vkey type " edited" >/dev/null 2>&1 || fail "vkey type failed"
sleep 0.2
still_locked && note "typing in the editor keeps the session locked" || fail "session unlocked while editing"
vkey key Escape >/dev/null 2>&1 || true
wait_count 'lock note: edit cancelled card 0' 1 && note "Esc cancels the edit" || fail "Esc did not cancel the edit"
sleep 0.3
[ "$(json_content)" = "seed note" ] && note "cancelled edit leaves the stored note unchanged" || fail "cancelled edit changed content: $(json_content)"
shot "$T/artifacts/cancelled.png" || true
if python3 - "$T/artifacts/before.png" "$T/artifacts/cancelled.png" <<'PY'
import sys
from PIL import Image, ImageChops
a = Image.open(sys.argv[1]).convert('RGB').crop((64, 432, 397, 576))
b = Image.open(sys.argv[2]).convert('RGB').crop((64, 432, 397, 576))
diff = ImageChops.difference(a, b)
vals = list(diff.convert('L').tobytes())
sys.exit(0 if max(vals) <= 2 else 1)
PY
then
	note "cancelled editor restores the original card"
else
	fail "cancel did not restore the original card rendering"
fi

# 3. Double-click, type more, Ctrl+Enter saves.
vptr dblclick "$CX" "$CY" >/dev/null 2>&1 || true
wait_count 'lock note: editing card 0' 2 && note "editor reopens on a second double-click" || fail "editor did not reopen"
vkey type " v2" >/dev/null 2>&1 || fail "vkey type failed"
vkey combo ctrl Return >/dev/null 2>&1 || fail "Ctrl+Enter failed"
wait_count 'lock note: saved card 0' 1 && note "Ctrl+Enter saves the note" || fail "note was not saved"
sleep 0.2
[ "$(json_content)" = "seed note v2" ] && note "saved content persisted to lock-layout.json" || fail "saved content wrong: '$(json_content)'"
still_locked && note "still locked after saving" || fail "session unlocked after saving"

# 4. Multi-line content: Ctrl+U clears, Return adds a line, save.
vptr dblclick "$CX" "$CY" >/dev/null 2>&1 || true
wait_count 'lock note: editing card 0' 3 || fail "editor did not reopen for multiline"
vkey combo ctrl u >/dev/null 2>&1 || fail "Ctrl+U failed"
vkey type "line1" >/dev/null 2>&1 || true
vkey key Return >/dev/null 2>&1 || true
vkey type "line2" >/dev/null 2>&1 || true
vkey combo ctrl Return >/dev/null 2>&1 || true
wait_count 'lock note: saved card 0' 2 && note "multi-line note saved" || fail "multi-line note not saved"
sleep 0.2
EXP=$'line1\nline2'
[ "$(json_content)" = "$EXP" ] && note "multi-line content persisted with newline" || fail "multi-line content wrong: '$(json_content)'"

# 5. Click outside the card saves and closes the editor.
vptr dblclick "$CX" "$CY" >/dev/null 2>&1 || true
wait_count 'lock note: editing card 0' 4 || fail "editor did not reopen for outside click"
vkey type "!" >/dev/null 2>&1 || true
vptr click 900 150 >/dev/null 2>&1 || true
wait_count 'lock note: saved card 0' 3 && note "clicking outside saves the note" || fail "outside click did not save"
sleep 0.2
[ "$(json_content)" = $'line1\nline2!' ] && note "outside-click save persisted" || fail "outside-click content wrong: '$(json_content)'"
still_locked && note "click outside only closes the editor and keeps lock" || fail "outside click changed lock state"

# 6. Esc after reopening opens nothing else; prompt still reachable via seal.
vptr click 640 360 >/dev/null 2>&1 || true
sleep 0.5
shot "$T/artifacts/prompt.png" || true
still_locked && note "session remains locked at the end" || fail "session not locked at end"

if [ "$fail_count" = "0" ]; then
	printf 'ALL LOCK NOTES EDITOR CHECKS PASSED\n'
	exit 0
fi
printf '%d check(s) failed\n' "$fail_count"
exit 1
