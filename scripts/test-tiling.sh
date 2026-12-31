#!/bin/bash
# Polaris tiling regression: dwindle layout, directional focus/swap and the
# other layouts. Runs headless with isolated HOME/XDG and never touches a live
# display/session.
#
# Usage: scripts/test-tiling.sh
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
command -v foot >/dev/null 2>&1 || die "foot is required for the tiling windows"

T=$(mktemp -d /tmp/polaris-tiling.XXXXXX) || die "mktemp failed"
mkdir -p "$T"/{home,rt,config/polaris,cache,state} || die "mkdir failed"
chmod 700 "$T/rt"
cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
theme = black
palette = moss
glass = off
bar = off
window_animation_ms = 0
tiling = on
gaps = 6
CFG
ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state PATH=/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_LOG_FILE=$T/p.log"
PIDS=""
cleanup() {
  for p in $PIDS; do kill "$p" 2>/dev/null; done
  wait 2>/dev/null
  if [ "${KEEP:-0}" = "1" ]; then
    printf 'kept: %s\n' "$T"
  else
    rm -rf "$T"
  fi
}
trap cleanup EXIT

env -i $ENVV "$BIN/polaris" --no-bar --no-desktop >"$T/p.log" 2>&1 &
P=$!
PIDS="$PIDS $P"
for _ in $(seq 1 60); do
  env -i $ENVV "$CTL" status >/dev/null 2>&1 && break
  sleep 0.1
done
env -i $ENVV "$CTL" status >/dev/null 2>&1 || die "compositor did not start (see $T/p.log)"
WD=$(sed -n 's/.*socket \([^)]*\)).*/\1/p' "$T/p.log" | tail -1)
[ -n "$WD" ] || die "no Wayland socket in log"
ctl() { env -i $ENVV WAYLAND_DISPLAY="$WD" "$CTL" "$@"; }

for n in 1 2 3 4; do
  env -i $ENVV WAYLAND_DISPLAY="$WD" foot --app-id="foot$n" sh -c 'sleep 20' >/dev/null 2>&1 &
  PIDS="$PIDS $!"
  sleep 0.5
done

win_line() { ctl windows | grep -E " $1 " | head -1; }
win_active() { ctl windows | grep -E ' \[active\]' | head -1 | awk '{print $4}'; }
expect_geom() { # app expected-geometry
  local line
  line=$(win_line "$1")
  case "$line" in
    *" $2 "*|*" $2") note "$1 at $2" ;;
    *) fail "$1 expected $2, got: ${line:-missing}" ;;
  esac
}
expect_focus() { # expected-app
  local got
  got=$(win_active)
  if [ "$got" = "$1" ]; then note "focused $1"; else fail "expected focus $1, got: ${got:-none}"; fi
}

echo "-- dwindle layout (default) --"
expect_geom foot1 "631x708+6+6"
expect_geom foot2 "631x351+643+6"
expect_geom foot3 "312x351+643+363"
expect_geom foot4 "313x351+961+363"
expect_focus foot4

echo "-- directional focus --"
ctl focusdir left >/dev/null; expect_focus foot3
ctl focusdir up >/dev/null; expect_focus foot2
ctl focusdir right >/dev/null; expect_focus foot4
ctl focusdir right >/dev/null; expect_focus foot4
if ctl focusdir bogus 2>&1 | grep -q 'usage: focusdir|swapdir'; then
  note "invalid direction rejected"
else
  fail "invalid direction was not rejected"
fi

echo "-- swap --"
ctl swapdir left >/dev/null
expect_geom foot3 "313x351+961+363"
expect_geom foot4 "312x351+643+363"
expect_focus foot4
ctl swapdir right >/dev/null
expect_geom foot4 "313x351+961+363"
expect_geom foot3 "312x351+643+363"
if ctl swapdir right >/dev/null; then
  fail "swapdir right should find no tile to the right of foot4"
else
  note "swap with missing neighbour is a no-op error"
fi

echo "-- other layouts --"
for l in master-stack columns grid; do
  ctl set-config tiling_layout "$l" >/dev/null
  sleep 0.2
  count=$(ctl windows | grep -c ' tiled ')
  if [ "$count" = "4" ]; then note "layout $l: 4 tiled windows"; else fail "layout $l: $count tiled windows"; fi
done

echo "-- shutdown --"
kill "$P" 2>/dev/null
wait "$P" 2>/dev/null
rc=$?
if [ "$rc" = "0" ] || [ "$rc" = "143" ]; then note "clean shutdown (rc=$rc)"; else fail "shutdown rc=$rc"; fi
PIDS=$(echo " $PIDS " | sed "s/ $P / /")

if [ "$fail_count" -gt 0 ]; then
  printf '\n%d check(s) failed\n' "$fail_count"
  exit 1
fi
printf '\nALL TILING TESTS PASSED\n'
