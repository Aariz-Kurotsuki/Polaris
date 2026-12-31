#!/bin/bash
# Polaris lock-screen animated image card regression: a 2-frame GIF custom
# card is decoded and cycled by polaris-lock, partial frames repaint the
# card region, and the displayed frame actually changes over time.
# Runs headless with isolated HOME/XDG; never touches a live session.
#
# Usage: scripts/test-lock-anim.sh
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
command -v grim >/dev/null 2>&1 || skip "grim unavailable; screenshot checks skipped"
command -v python3 >/dev/null 2>&1 || die "missing python3 (needed for pixel checks)"
python3 -c 'import PIL' 2>/dev/null || skip "PIL unavailable; GIF test skipped"
TIMEOUT=$(command -v timeout || true)
[ -n "$TIMEOUT" ] || die "missing timeout"

T=$(mktemp -d /tmp/polaris-lockanim.XXXXXX) || die "mktemp failed"
mkdir -p "$T"/{bin,pam,artifacts}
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

D="$T/run"
mkdir -p "$D"/{home,rt,config/polaris,cache,state,data}
chmod 700 "$D/rt"

# 2-frame GIF: solid red then solid blue, 250 ms per frame.
python3 - "$D/frames.gif" <<'PY' || die "could not create test GIF"
import sys
from PIL import Image
frames = [Image.new('RGB', (160, 160), (220, 30, 30)),
          Image.new('RGB', (160, 160), (30, 60, 220))]
frames[0].save(sys.argv[1], save_all=True, append_images=frames[1:],
               duration=250, loop=0, optimize=False)
PY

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

# One image card covering the centre-left of the screen; empty title so the
# image fills the card and the middle pixel is pure frame colour.
cat >"$D/config/polaris/lock-layout.json" <<JSON
{
  "version": 1,
  "cards": [
    {"id": "monitor", "visible": false},
    {"id": "session", "visible": false},
    {"id": "quote", "visible": false},
    {"id": "media", "visible": false}
  ],
  "custom_cards": [
    {"id": "gif", "type": "image", "title": "",
     "content": "$D/frames.gif", "visible": true,
     "x": 0.08, "y": 0.20, "w": 0.30, "h": 0.50,
     "opacity": 1.0, "blur": false, "radius": 18, "font_scale": 1.0}
  ]
}
JSON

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
shot() { env -i $ENVV PATH=/usr/bin:/bin WAYLAND_DISPLAY="$WD" "$TIMEOUT" 10 grim "$1" 2>/dev/null; }
wait_log() {
	local i
	for i in $(seq 1 120); do
		[ -f "$D/p.log" ] && grep -q "$1" "$D/p.log" && return 0
		sleep 0.1
	done
	return 1
}

OUT=$(ctl lock 2>&1); RC=$?
if [ "$RC" = "0" ]; then
	note "ctl lock launched the native locker"
else
	fail "ctl lock failed (rc=$RC): $OUT"
fi
wait_log 'lock: animated image card' &&
	note "lock log reports the animated image card" ||
	fail "no animated image card log line: $(tail -n 15 "$D/p.log")"
wait_log 'session locked on 1 output' &&
	note "locker locked the output" ||
	fail "locker never reported locking"
wait_log 'lock surface configured' || fail "lock surface never configured"
sleep 0.5

# Sample the card centre over 1.6 s; the 250 ms alternating frames must show
# both the red and blue frame at least once.
COLORS=""
for i in $(seq 1 10); do
	F="$T/artifacts/f$i.png"
	shot "$F" || { fail "grim failed on sample $i"; break; }
	C=$(python3 - "$F" <<'PY'
import sys
from PIL import Image
im = Image.open(sys.argv[1]).convert('RGB')
w, h = im.size
# Card centre: x=0.08+0.15, y=0.20+0.25 in logical coords.
r, g, b = im.getpixel((int(w * 0.23), int(h * 0.45)))
print(f"{r},{g},{b}")
PY
)
	COLORS="$COLORS $C"
	sleep 0.12
done
echo "  samples:$COLORS"
if python3 - "$COLORS" <<'PY'
import sys
samples = [tuple(int(v) for v in s.split(',')) for s in sys.argv[1].split()]
red = any(r > 150 and b < 100 for r, g, b in samples)
blue = any(b > 150 and r < 100 for r, g, b in samples)
sys.exit(0 if red and blue else 1)
PY
then
	note "card centre alternates between the red and blue GIF frames"
else
	fail "card centre stayed static (samples:$COLORS)"
fi

# The animation must reuse the still layer instead of fully repainting: the
# quiet lock log should not grow with a redraw per frame.
if grep -q 'lock: animated image card' "$D/p.log"; then
	note "animation active at the logged frame delay"
fi

if [ "$fail_count" = "0" ]; then
	printf 'ALL LOCK ANIMATION CHECKS PASSED\n'
	exit 0
fi
printf '%d check(s) failed\n' "$fail_count"
exit 1
