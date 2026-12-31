#!/bin/bash
# Polaris isolation regression: killing Xwayland or spawned children must never
# take down the compositor. Runs headless with isolated HOME/XDG and never
# touches a live display/session.
#
# Usage: scripts/test-isolation.sh
# Env:   BLOOM_ARENA_DIR (default: ../bloom-arena next to this repo),
#        BLOOM_ARENA_SERVER (override binary), KEEP=1 (keep temp dir on success)
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN="${POLARIS_BUILD_DIR:-$ROOT/build}"
CTL="$BIN/polaris-ctl"
BLOOM_DIR=${BLOOM_ARENA_DIR:-$ROOT/../bloom-arena}
BLOOM_BIN=${BLOOM_ARENA_SERVER:-$BLOOM_DIR/bloom-arena-server}

fail_count=0
note() { printf '  [ok] %s\n' "$*"; }
skip() { printf '  [skip] %s\n' "$*"; }
fail() { printf '  FAIL: %s\n' "$*"; fail_count=$((fail_count + 1)); }
die() { printf 'FATAL: %s\n' "$*" >&2; exit 2; }

[ -x "$BIN/polaris" ] || die "missing $BIN/polaris (run make first)"
[ -x "$CTL" ] || die "missing $CTL (run make first)"
command -v foot >/dev/null 2>&1 || die "foot is required for the Wayland client check"
command -v xmessage >/dev/null 2>&1 || die "xmessage is required for the X11 client check"
command -v Xwayland >/dev/null 2>&1 || die "Xwayland is required for the Xwayland check"

T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-isolation.XXXXXX") || die "mktemp failed"
mkdir -p "$T"/home "$T"/run "$T"/config/polaris "$T"/state "$T"/cache
chmod 700 "$T/run"

XDISPLAY=""
CPID=""
XW=""
FW=""
BLOOM_PIDS=""
SKIP_BLOOM=0
if [ ! -x "$BLOOM_BIN" ] || [ ! -f "$BLOOM_DIR/game.bx" ] || [ ! -d "$BLOOM_DIR/web" ]; then
	SKIP_BLOOM=1
fi

find_xwl() {
	[ -n "${XDISPLAY:-}" ] || return 0
	ps -eo pid=,comm=,args= | awk -v d="$XDISPLAY" '$2 == "Xwayland" && $4 == d { print $1; exit }'
}

find_bloom() {
	[ -n "${CPID:-}" ] && [ -n "${BLOOM_PORT:-}" ] || return 0
	ps -eo pid=,ppid=,args= | awk -v c="$CPID" -v b="$BLOOM_BIN" -v p="--port $BLOOM_PORT" \
		'$2 == c && index($0, b) && index($0, p) { print $1; exit }'
}

cleanup() {
	[ -n "${XW:-}" ] && kill -9 "$XW" 2>/dev/null
	[ -n "${FW:-}" ] && kill -9 "$FW" 2>/dev/null
	for p in $BLOOM_PIDS; do kill -9 "$p" 2>/dev/null; done
	if [ -n "${XDISPLAY:-}" ]; then
		for p in $(find_xwl); do kill -9 "$p" 2>/dev/null; done
	fi
	if [ -n "${CPID:-}" ]; then
		kill "$CPID" 2>/dev/null
		wait "$CPID" 2>/dev/null
	fi
	wait 2>/dev/null
	if [ "${KEEP:-0}" = "1" ] || [ "$fail_count" != "0" ]; then
		printf 'kept %s\n' "$T"
	else
		rm -rf "$T"
	fi
}
trap cleanup EXIT
trap 'exit 130' INT TERM

unset XDG_DATA_HOME XDG_DATA_DIRS DISPLAY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS
export HOME="$T/home" XDG_RUNTIME_DIR="$T/run" XDG_CONFIG_HOME="$T/config" \
	XDG_STATE_HOME="$T/state" XDG_CACHE_HOME="$T/cache"
export PATH="$BIN:/usr/bin:/bin"
export WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=gles2 \
	LIBGL_ALWAYS_SOFTWARE=1 WLR_LIBINPUT_NO_DEVICES=1
export POLARIS_VIRTUAL_INPUT=1 POLARIS_TEST_POWER_BLOCK=1 POLARIS_LOG=debug
export POLARIS_LOG_FILE="$T/comp.log"

cat >"$T/config/polaris/config" <<EOF
bar_height = 40
window_transparency = 45
glass = on
glass_strength = 50
EOF

"$BIN/polaris" --headless >"$T/comp.log" 2>&1 &
CPID=$!

for i in $(seq 1 100); do
	[ -S "$T/run/polaris/ipc.sock" ] && break
	sleep 0.1
done
if [ ! -S "$T/run/polaris/ipc.sock" ]; then
	tail -20 "$T/comp.log" >&2
	die "Polaris did not create its IPC socket"
fi
WD=$(ls "$T"/run/wayland-* 2>/dev/null | head -1)
[ -n "$WD" ] || die "Polaris did not create a Wayland socket"
export WAYLAND_DISPLAY=$(basename "$WD")

alive() {
	kill -0 "$CPID" 2>/dev/null && timeout 5 "$CTL" status >/dev/null 2>&1
}
win_has() {
	timeout 5 "$CTL" windows 2>/dev/null | grep -qi -- "$1"
}
wait_win() {
	local pat=$1 i
	for i in $(seq 1 80); do
		win_has "$pat" && return 0
		sleep 0.1
	done
	return 1
}
wait_win_gone() {
	local pat=$1 i
	for i in $(seq 1 50); do
		win_has "$pat" || return 0
		sleep 0.1
	done
	return 1
}
wait_pid_gone() {
	local pid=$1 i
	for i in $(seq 1 50); do
		kill -0 "$pid" 2>/dev/null || return 0
		sleep 0.1
	done
	return 1
}

for i in $(seq 1 100); do
	timeout 5 "$CTL" status 2>/dev/null | grep -q 'bar mapped' && break
	sleep 0.1
done
sleep 0.5
XDISPLAY=$(sed -n 's/.*XWayland ready (lazy, DISPLAY=\(:[0-9]*\)).*/\1/p' "$T/comp.log" | head -1)
[ -n "$XDISPLAY" ] || die "Polaris did not announce a lazy XWayland display"
printf 'Polaris pid=%s display=%s Xwayland display=%s\n' "$CPID" "$WAYLAND_DISPLAY" "$XDISPLAY"

# ---------------------------------------------------------------- Xwayland death
DISPLAY="$XDISPLAY" xmessage -geometry 320x140+200+180 "Polaris isolation test" >"$T/xmsg.log" 2>&1 &
XW=$!
if wait_win xmessage; then
	sleep 0.3
	XPID=$(find_xwl)
	if [ -n "$XPID" ]; then
		note "X11 client opened (Xwayland pid $XPID on $XDISPLAY)"
		kill -9 "$XPID"
		for i in $(seq 1 40); do [ -z "$(find_xwl)" ] && break; sleep 0.1; done
		if [ -z "$(find_xwl)" ]; then note "Xwayland killed with SIGKILL"; else fail "Xwayland still running after SIGKILL"; fi
		sleep 0.5
		if alive; then note "compositor alive after Xwayland death"; else fail "compositor dead after Xwayland death"; fi
		if wait_win_gone xmessage; then note "dead X11 client window removed"; else fail "X11 window lingered after Xwayland death"; fi
		if kill -0 "$XW" 2>/dev/null; then
			kill -9 "$XW" 2>/dev/null
		fi
		wait "$XW" 2>/dev/null
		XW=""
	else
		fail "could not find Xwayland process for $XDISPLAY"
	fi
else
	fail "xmessage window did not appear"
fi

# A Wayland client must still open after Xwayland died.
foot -a isofoot -T IsoFoot sh -c 'sleep 60' >"$T/foot.log" 2>&1 &
FW=$!
if wait_win isofoot; then
	note "Wayland client opens after Xwayland death"
else
	fail "Wayland client did not open after Xwayland death"
fi
if alive; then note "compositor responsive with new Wayland client"; else fail "compositor unresponsive after Xwayland death"; fi

# The next X11 client should lazily respawn Xwayland, not crash the compositor.
DISPLAY="$XDISPLAY" xmessage -geometry 260x110+300+240 "Xwayland respawn test" >"$T/xmsg2.log" 2>&1 &
XW=$!
if wait_win xmessage; then
	NEW_XPID=""
	for i in $(seq 1 40); do NEW_XPID=$(find_xwl); [ -n "$NEW_XPID" ] && break; sleep 0.1; done
	if [ -n "$NEW_XPID" ]; then
		note "Xwayland lazily respawned (pid $NEW_XPID) for the next X11 client"
	else
		fail "X11 client window appeared but Xwayland process is missing"
	fi
else
	fail "X11 client did not reopen after Xwayland death"
fi
if [ -n "$XW" ]; then
	kill -9 "$XW" 2>/dev/null
	wait "$XW" 2>/dev/null
	XW=""
fi
wait_win_gone xmessage || true
sleep 0.3
if alive; then note "compositor alive after respawned X11 client kill"; else fail "compositor dead after respawned X11 client kill"; fi
win_has isofoot || fail "pre-existing Wayland client lost after X11 churn"

# ------------------------------------------------------- spawned BloomX server
if [ "$SKIP_BLOOM" = "1" ]; then
	skip "Bloom Arena server not built at $BLOOM_BIN (set BLOOM_ARENA_DIR/BLOOM_ARENA_SERVER to enable)"
else
	BLOOM_PORT=$(python3 -c 'import socket; s=socket.socket(); s.bind(("127.0.0.1", 0)); print(s.getsockname()[1]); s.close()' 2>/dev/null)
	[ -n "$BLOOM_PORT" ] || BLOOM_PORT=18765
	CPGID=$(ps -o pgid= -p "$CPID" | tr -d ' ')
	CSID=$(ps -o sid= -p "$CPID" | tr -d ' ')

	http_ok() {
		timeout 3 bash -c 'exec 3<>/dev/tcp/127.0.0.1/'"$BLOOM_PORT"'; printf "GET /state?since=0 HTTP/1.0\r\nHost: localhost\r\n\r\n" >&3; head -c 200 <&3' 2>/dev/null | grep -q '200 OK'
	}

	spawn_bloom() {
		timeout 5 "$CTL" spawn "$BLOOM_BIN --port $BLOOM_PORT --web $BLOOM_DIR/web --game $BLOOM_DIR/game.bx" >/dev/null 2>&1
		local i pid=""
		for i in $(seq 1 40); do
			pid=$(find_bloom)
			[ -n "$pid" ] && { printf '%s\n' "$pid"; return 0; }
			sleep 0.1
		done
		return 1
	}

	# Server 1: verify HTTP, own session/process group, then SIGKILL the group.
	BPID=$(spawn_bloom) || BPID=""
	if [ -n "$BPID" ]; then
		BLOOM_PIDS="$BLOOM_PIDS $BPID"
		read -r _ _ BPGID BSID <<EOF
$(ps -o pid=,ppid=,pgid=,sid= -p "$BPID" 2>/dev/null)
EOF
		if [ -n "$BPGID" ] && [ "$BPGID" != "$CPGID" ] && [ "$BSID" != "$CSID" ]; then
			note "BloomX server spawned in its own process group/session (pid $BPID, pgid $BPGID, sid $BSID)"
		else
			fail "spawned server shares the compositor process group/session"
		fi
		for i in $(seq 1 30); do http_ok && break; sleep 0.1; done
		if http_ok; then note "BloomX server answers HTTP on 127.0.0.1:$BLOOM_PORT"; else fail "BloomX server did not answer HTTP"; fi
		if [ -n "$BPGID" ] && [ "$BPGID" != "1" ] && [ "$BPGID" != "$CPGID" ]; then
			kill -9 -- "-$BPGID" 2>/dev/null
			if wait_pid_gone "$BPID"; then note "BloomX server gone after SIGKILL of its process group"; else fail "BloomX server survived process-group SIGKILL"; fi
		else
			fail "refusing unsafe process-group kill (pgid '$BPGID')"
			kill -9 "$BPID" 2>/dev/null
		fi
		sleep 0.3
		if alive; then note "compositor alive after BloomX server group SIGKILL"; else fail "compositor dead after BloomX server group SIGKILL"; fi
		win_has isofoot || fail "Wayland client lost after BloomX server kill"
	else
		fail "polaris-ctl spawn did not start the BloomX server"
	fi

	# Server 2: recreate, then simulate a terminal hangup with SIGHUP to the group.
	BPID2=$(spawn_bloom) || BPID2=""
	if [ -n "$BPID2" ]; then
		BLOOM_PIDS="$BLOOM_PIDS $BPID2"
		read -r _ _ BPGID2 BSID2 <<EOF
$(ps -o pid=,ppid=,pgid=,sid= -p "$BPID2" 2>/dev/null)
EOF
		if [ -n "$BPGID2" ] && [ "$BPGID2" != "$CPGID" ] && [ "$BSID2" != "$CSID" ]; then
			note "BloomX server recreated in an isolated group/session (pid $BPID2)"
		else
			fail "recreated server shares the compositor process group/session"
		fi
		for i in $(seq 1 30); do http_ok && break; sleep 0.1; done
		http_ok || fail "recreated BloomX server did not answer HTTP"
		if [ -n "$BPGID2" ] && [ "$BPGID2" != "1" ] && [ "$BPGID2" != "$CPGID" ]; then
			kill -HUP -- "-$BPGID2" 2>/dev/null
			if wait_pid_gone "$BPID2"; then note "BloomX server gone after SIGHUP to its process group"; else fail "BloomX server survived process-group SIGHUP"; fi
		else
			fail "refusing unsafe process-group SIGHUP (pgid '$BPGID2')"
			kill -9 "$BPID2" 2>/dev/null
		fi
		sleep 0.3
		if alive; then note "compositor alive after BloomX server group SIGHUP"; else fail "compositor dead after BloomX server group SIGHUP"; fi
		win_has isofoot || fail "Wayland client lost after BloomX SIGHUP"
	else
		fail "polaris-ctl spawn did not recreate the BloomX server"
	fi
fi

# -------------------------------------------------------------------- teardown
timeout 5 "$CTL" quit >/dev/null 2>&1
wait "$CPID"
rc=$?
CPID=""
if [ "$rc" = "0" ]; then note "compositor exited cleanly (0)"; else fail "compositor exit code $rc"; fi
if grep -iE 'assert|segfault|crash|double free|Sanitizer|runtime error' "$T/comp.log" | grep -viE 'x11-unix' | head -5 | grep -q .; then
	grep -iE 'assert|segfault|crash|double free|Sanitizer|runtime error' "$T/comp.log" | grep -viE 'x11-unix' | head -5
	fail "log contains crash-like errors"
else
	note "no crash/assert lines in compositor log"
fi

if [ "$fail_count" = "0" ]; then
	printf 'RESULT: PASS\n'
	exit 0
fi
printf 'RESULT: FAIL (%s checks)\n' "$fail_count"
exit 1
