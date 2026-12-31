#!/bin/sh
# Regression test: shutdown with a held key must not crash the compositor.
#
# Core dump 2026-12-31 11:38 showed wlr_keyboard_finish() injecting key-release
# events into keyboard_key() after seat teardown had begun, dereferencing stale
# seat state. POLARIS_TEST_LATE_KEYBOARD=1 (test builds only) creates a synthetic
# wlr keyboard with a held Enter and finishes it from a wl_display destroy
# listener, i.e. at the same teardown point as the physical backend. Without the
# input guard + server_input_detach_keyboards() this exits 139 (SIGSEGV);
# with the fix it exits 0.
set -u
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${1:-$ROOT/build/polaris}
[ -x "$BIN" ] || { echo "SKIP: $BIN not built" >${SKIP_RC:+1}; exit 0; }
T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-shutdown.XXXXXX") || exit 1
cleanup() {
	if [ -n "${CP:-}" ] && kill -0 "$CP" 2>/dev/null; then
		kill -9 "$CP" 2>/dev/null
		wait "$CP" 2>/dev/null
	fi
	[ -n "${KEEP:-}" ] || rm -rf "$T"
}
trap cleanup EXIT INT TERM
mkdir -p "$T/config/polaris" "$T/state" "$T/cache" "$T/run" "$T/home"
chmod 700 "$T/run"
printf 'lock_enabled = off\n' >"$T/config/polaris/config"
env -i HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_STATE_HOME="$T/state" \
	XDG_CACHE_HOME="$T/cache" XDG_RUNTIME_DIR="$T/run" \
	PATH="$ROOT/build:/usr/local/bin:/usr/bin:/bin" LANG=C.UTF-8 \
	WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman \
	WLR_LIBINPUT_NO_DEVICES=1 POLARIS_LOG_FILE="$T/polaris.log" \
	POLARIS_TEST_POWER_BLOCK=1 POLARIS_TEST_LATE_KEYBOARD=1 \
	"$BIN" --headless --no-bar --no-desktop >/dev/null 2>&1 &
CP=$!
i=0
while [ "$i" -lt 80 ]; do
	grep -q 'running on headless' "$T/polaris.log" 2>/dev/null && break
	kill -0 "$CP" 2>/dev/null || break
	i=$((i + 1))
	sleep 0.1
done
if ! grep -q 'test: late keyboard ready with held key' "$T/polaris.log" 2>/dev/null; then
	echo "FAIL: synthetic held-key hook did not arm (is this a test build?)"
	cat "$T/polaris.log" 2>/dev/null
	exit 1
fi
kill -TERM "$CP" 2>/dev/null
i=0
while [ "$i" -lt 50 ]; do
	kill -0 "$CP" 2>/dev/null || break
	i=$((i + 1))
	sleep 0.1
done
if kill -0 "$CP" 2>/dev/null; then
	echo "FAIL: compositor did not exit after SIGTERM within 5 s"
	exit 1
fi
wait "$CP"
RC=$?
CP=""
if [ "$RC" -ne 0 ]; then
	echo "FAIL: compositor exited with status $RC during shutdown with a held key"
	tail -15 "$T/polaris.log" 2>/dev/null
	exit 1
fi
grep -q 'Polaris exiting' "$T/polaris.log" || {
	echo "FAIL: clean shutdown was not logged"
	exit 1
}
echo "PASS: shutdown with held key exited cleanly (rc=0)"
