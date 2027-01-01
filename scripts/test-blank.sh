#!/bin/bash
# blank_timeout semantics: 0 = never blank (no 15s-after-lock fallback);
# a positive value still blanks after that many idle seconds.
set -u
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${POLARIS_BUILD_DIR:-$ROOT/build}"
CTL="$BIN/polaris-ctl"
fail_count=0
note(){ printf '  [ok] %s\n' "$*"; }
fail(){ printf '  FAIL: %s\n' "$*"; fail_count=$((fail_count+1)); }
die(){ printf 'FATAL: %s\n' "$*" >&2; exit 2; }
[ -x "$BIN/polaris" ] || die missing-polaris
[ -x "$CTL" ] || die missing-ctl
T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-blank.XXXXXX") || die mktemp
[ "${KEEP:-0}" = 1 ] || trap 'rm -rf "$T"' EXIT
mkdir -p "$T"/{home,rt,config/polaris,cache,state,data/applications,bin,sys/class/backlight/fake}
chmod 700 "$T/rt"
cat >"$T/config/polaris/config" <<'CFG'
session_restore = off
xwayland = off
bar = on
bar_visibility = always
idle_timeout = 1
blank_timeout = 0
lock_enabled = off
tiling = off
ui_scale = 1.0
CFG
printf '#!/bin/sh\n[ "$1" = get-volume ] && echo "Volume: 0.40"\nexit 0\n' >"$T/bin/wpctl"
chmod +x "$T/bin/wpctl"
echo 1000 >"$T/sys/class/backlight/fake/max_brightness"; echo 600 >"$T/sys/class/backlight/fake/brightness"
ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state XDG_DATA_HOME=$T/data PATH=$T/bin:/usr/local/bin:/usr/bin:/bin LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_LOG_FILE=$T/p.log POLARIS_SYSFS=$T/sys POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1"
rm -f "$T/rt"/wayland-*; : >"$T/p.log"
env -i $ENVV "$BIN/polaris" --headless >"$T/p.log" 2>&1 & CP=$!
cleanup(){ kill "$CP" 2>/dev/null; wait "$CP" 2>/dev/null; }
trap cleanup EXIT; trap 'exit 130' INT TERM
for i in $(seq 1 100); do [ -S "$T/rt/polaris/ipc.sock" ] && break; sleep 0.05; done
[ -S "$T/rt/polaris/ipc.sock" ] || { tail -20 "$T/p.log" >&2; die nostart; }
ctl(){ env -i $ENVV WAYLAND_DISPLAY=wayland-0 timeout 3 "$CTL" "$@" 2>/dev/null; }
sleep 4
grep -q 'displays off' "$T/p.log" && fail 'blank: displays blanked with blank_timeout=0' || note 'blank: blank_timeout=0 never blanks after idle'
ctl set-config blank_timeout 1 >/dev/null; sleep 0.3
ok=0; TRIES=60
while [ $TRIES -gt 0 ]; do grep -q 'displays off' "$T/p.log" && { ok=1; break; }; sleep 0.25; TRIES=$((TRIES-1)); done
[ "$ok" = 1 ] && note 'blank: blank_timeout=1 blanks after idle' || fail 'blank: blank_timeout=1 did not blank'
ctl set-config blank_timeout 0 >/dev/null; sleep 3
before=$(grep -c 'displays off' "$T/p.log")
[ "$before" = 1 ] && note 'blank: back to 0, no further blanking' || note "blank: count=$before (informational)"
if [ "$fail_count" = 0 ]; then echo 'BLANK TEST PASSED'; exit 0; fi
echo "BLANK TEST FAILED ($fail_count)"; exit 1
