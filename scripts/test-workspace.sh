#!/bin/bash
# Polaris workspace-move regression: moving windows between workspaces or
# switching workspaces must stay responsive even when the session save cannot
# rely on fast disk I/O, and even when the window's client is frozen. Uses an
# LD_PRELOAD that makes every fsync sleep, and asserts the compositor never
# blocks on it. Runs headless with isolated HOME/XDG and never touches a live
# session.
#
# Usage: scripts/test-workspace.sh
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
command -v cc >/dev/null 2>&1 || die "missing cc"
command -v foot >/dev/null 2>&1 || die "foot is required for the Wayland client check"
TIMEOUT=$(command -v timeout || true)
[ -n "$TIMEOUT" ] || die "missing timeout"

T=$(mktemp -d /tmp/polaris-workspace.XXXXXX) || die "mktemp failed"
mkdir -p "$T"/{home,rt,config/polaris,cache,state,data}
chmod 700 "$T/rt"

# Delay every fsync so a synchronous session save would visibly stall IPC.
cat >"$T/slowfsync.c" <<'EOF'
#define _GNU_SOURCE
#include <dlfcn.h>
#include <stdlib.h>
#include <unistd.h>
static int (*real_fsync)(int);
int fsync(int fd) {
	if (!real_fsync)
		real_fsync = dlsym(RTLD_NEXT, "fsync");
	const char *s = getenv("SLOWFSYNC_MS");
	usleep((useconds_t)((s ? atoi(s) : 1500) * 1000));
	return real_fsync(fd);
}
EOF
cc -shared -fPIC -O2 "$T/slowfsync.c" -o "$T/slowfsync.so" -ldl || die "slow fsync build failed"

cat >"$T/config/polaris/config" <<'EOF'
session_restore = on
xwayland = off
theme = black
palette = moss
glass = off
bar = on
bar_position = bottom
window_animation_ms = 0
tiling = off
lock_enabled = off
EOF

ENVV="HOME=$T/home XDG_RUNTIME_DIR=$T/rt XDG_CONFIG_HOME=$T/config XDG_CACHE_HOME=$T/cache XDG_STATE_HOME=$T/state XDG_DATA_HOME=$T/data LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman WLR_LIBINPUT_NO_DEVICES=1 POLARIS_VIRTUAL_INPUT=1 POLARIS_LOG_FILE=$T/p.log POLARIS_SYSFS=$T/sys POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_BRIGHTNESS_BLOCK=1 POLARIS_LOG=info"
# Needed for sanitizer builds, where the test's fsync preload precedes libasan.
[ -n "${ASAN_OPTIONS:-}" ] && ENVV="$ENVV ASAN_OPTIONS=$ASAN_OPTIONS"

P=""
F=""
WD=""
SESSION="$T/state/polaris/session"
cleanup() {
	if [ -n "$F" ]; then kill -CONT "$F" 2>/dev/null; kill -9 "$F" 2>/dev/null; fi
	if [ -n "$P" ]; then kill "$P" 2>/dev/null; fi
	sleep 0.3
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

# The slow fsync is only preloaded into Polaris, not the test client.
env -i $ENVV LD_PRELOAD="$T/slowfsync.so" SLOWFSYNC_MS=1500 \
	"$BIN/polaris" --headless >"$T/p.log" 2>&1 &
P=$!
for _ in $(seq 1 80); do
	env -i $ENVV "$CTL" status >/dev/null 2>&1 && break
	sleep 0.1
done
if ! env -i $ENVV "$CTL" status >/dev/null 2>&1; then
	tail -20 "$T/p.log" >&2
	die "compositor did not start"
fi
WD=$(sed -n 's/.*socket \([^)]*\)).*/\1/p' "$T/p.log" | tail -1)
[ -n "$WD" ] || die "no Wayland socket in $T/p.log"

env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 45 foot -a foottest \
	>"$T/foot.log" 2>&1 &
F=$!
ID=""
for _ in $(seq 1 80); do
	ID=$(env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 2 "$CTL" windows 2>/dev/null |
		awk '/foottest/{print $1; exit}')
	[ -n "$ID" ] && break
	sleep 0.1
done
[ -n "$ID" ] || {
	tail -20 "$T/foot.log" >&2
	die "foot client did not map"
}
sleep 0.2

# --- checks -----------------------------------------------------------------
first_session_line() { head -1 "$SESSION" 2>/dev/null; }

expect_session() { # label expected_prefix
	local label="$1" want="$2" got
	got=$(first_session_line)
	case "$got" in
		"$want"*) note "$label: session updated ($got)" ;;
		*) fail "$label: session expected prefix '$want', got '$got'" ;;
	esac
}

ctl_timed() { # label args...
	local label="$1"; shift
	local t0 t1 rc ms
	t0=$(date +%s%N)
	env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 6 "$CTL" "$@" >/dev/null
	rc=$?
	t1=$(date +%s%N)
	ms=$(( (t1 - t0) / 1000000 ))
	if [ "$rc" -ne 0 ]; then
		fail "$label: polaris-ctl failed rc=$rc"
	elif [ "$ms" -ge 600 ]; then
		fail "$label: took ${ms}ms (limit 600ms with 1500ms fsync)"
	else
		note "$label: ${ms}ms"
	fi
}

expect_session "mapped window saved" "0	foottest	"

# Freeze the client, matching a hung application; the compositor must stay
# responsive for workspace operations.
kill -STOP "$F" 2>/dev/null

ctl_timed "move to workspace 2 (frozen client)" movetoworkspace "$ID" 2
expect_session "move to workspace 2" "1	foottest	"

before=$(stat -c '%y %s' "$SESSION" 2>/dev/null)
sleep 0.1
ctl_timed "switch to workspace 2" workspace 2
ctl_timed "switch to workspace 1" workspace 1
after=$(stat -c '%y %s' "$SESSION" 2>/dev/null)
if [ -n "$before" ] && [ "$before" = "$after" ]; then
	note "pure workspace switches do not rewrite session"
else
	fail "pure workspace switches rewrote session ($before -> $after)"
fi

ctl_timed "move back to workspace 1 (frozen client)" movetoworkspace "$ID" 1
expect_session "move back to workspace 1" "0	foottest	"

if env -i $ENVV WAYLAND_DISPLAY="$WD" "$TIMEOUT" 2 "$CTL" windows 2>/dev/null |
		awk -v id="$ID" '$1 == id && $2 == 1 { found = 1 } END { exit !found }'; then
	note "window is listed on workspace 1"
else
	fail "window not listed on workspace 1 after move back"
fi

kill -CONT "$F" 2>/dev/null

if grep -q 'ipc command took' "$T/p.log"; then
	fail "log reports a stalled IPC command"
else
	note "log reports no stalled IPC command"
fi

echo
if [ "$fail_count" -ne 0 ]; then
	printf 'WORKSPACE TEST FAILED (%d failure(s))\n' "$fail_count"
	exit 1
fi
printf 'WORKSPACE TEST PASSED\n'
