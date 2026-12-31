#!/bin/bash
# Regression test: shell-first startup (U2).
#
# Covers:
#  - no bar/desktop spawned before the first output exists (delayed output)
#  - bar and desktop map before deferred work / autostart / session restore
#  - restored apps are reopened staggered and a save during startup does not
#    truncate the pending session file
#  - launcher maps promptly; an unmapped (stuck) launcher is replaced after
#    the grace period
#  - bar/desktop crash restarts, crash limit, and retry after the window
#  - normal (no delay) startup reaches shell-ready quickly
#
# Runs headless with isolated HOME/XDG; never touches a live session.
# Usage: scripts/test-shell-startup.sh
# Env:   POLARIS_BUILD_DIR (default: <repo>/build), KEEP=1
set -u

ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
BIN=${POLARIS_BUILD_DIR:-$ROOT/build}
[ -x "$BIN/polaris" ] || { echo "SKIP: $BIN/polaris not built"; exit 0; }
[ -x "$BIN/polaris-ctl" ] || { echo "SKIP: $BIN/polaris-ctl not built"; exit 0; }
command -v jq >/dev/null 2>&1 || { echo "SKIP: jq unavailable"; exit 0; }

PASS=0
FAIL=0
ok() { printf '  [ok] %s\n' "$*"; PASS=$((PASS + 1)); }
bad() { printf '  FAIL: %s\n' "$*"; FAIL=$((FAIL + 1)); }

T=$(mktemp -d "${TMPDIR:-/tmp}/polaris-startup.XXXXXX") || exit 1
CP=""
cleanup() {
	if [ -n "$CP" ] && kill -0 "$CP" 2>/dev/null; then
		kill -TERM "$CP" 2>/dev/null
		wait "$CP" 2>/dev/null
	fi
	[ -n "${KEEP:-}" ] || rm -rf "$T"
}
trap cleanup EXIT INT TERM

# The compositor resolves bar/desktop/launcher next to its own executable, so
# copy the main binary into T/app (a symlink would resolve back to build/).
APP="$T/app"
mkdir -p "$APP" "$T/config/polaris" "$T/state/polaris" "$T/cache" "$T/data/applications" \
	"$T/run" "$T/home"
chmod 700 "$T/run"
cp "$BIN/polaris" "$APP/polaris" || exit 1
for b in polaris-bar polaris-desktop polaris-panel polaris-settings; do
	[ -x "$BIN/$b" ] && ln -s "$BIN/$b" "$APP/$b"
done

# Launcher wrapper: with T/stuck present it never creates a Wayland window.
cat >"$APP/polaris-launcher" <<EOF
#!/bin/sh
if [ -e "$T/stuck" ]; then
	exec sleep 300
fi
exec "$BIN/polaris-launcher" "\$@"
EOF
chmod +x "$APP/polaris-launcher"

# Fake restored apps: record launch time, then stay alive a while.
cat >"$T/fake-app" <<EOF
#!/bin/sh
printf '%s %s\n' "\$1" "\$(date +%s%N)" >>"$T/restore.log"
exec sleep 10
EOF
chmod +x "$T/fake-app"
for id in fakebrowser fakeeditor fakeviewer; do
	cat >"$T/data/applications/$id.desktop" <<EOF
[Desktop Entry]
Type=Application
Name=$id
Exec=$T/fake-app $id
EOF
done

# Session to restore: three apps across two workspaces.
printf '1\tfakebrowser\t0\t0\t100\t100\t800\t600\n1\tfakeeditor\t0\t1\t50\t50\t900\t700\n2\tfakeviewer\t1\t0\t200\t200\t600\t400\n' \
	>"$T/state/polaris/session"

cat >"$T/config/polaris/config" <<'EOF'
lock_enabled = off
xwayland = off
session_restore = on
theme = black
palette = moss
shell_blur = on
shell_glass = on
glass = off
EOF

LOG="$T/polaris.log"
STATE="$T/cache/polaris/state.json"

run_ctl() { env XDG_RUNTIME_DIR="$T/run" XDG_STATE_HOME="$T/state" XDG_CACHE_HOME="$T/cache" \
	XDG_CONFIG_HOME="$T/config" HOME="$T/home" "$BIN/polaris-ctl" "$@"; }

wait_log() { # pattern tenths
	local pat=$1 ticks=${2:-60} i
	for ((i = 0; i < ticks; i++)); do
		grep -qE -- "$pat" "$LOG" 2>/dev/null && return 0
		sleep 0.1
	done
	return 1
}

line_of() { grep -nE -m1 -- "$1" "$LOG" 2>/dev/null | cut -d: -f1; }
count_of() { grep -cE -- "$1" "$LOG" 2>/dev/null; }

state_val() { jq -r "$1" "$STATE" 2>/dev/null; }
wait_state() { # jq-expr expected tenths
	local expr=$1 want=$2 ticks=${3:-60} i v
	for ((i = 0; i < ticks; i++)); do
		v=$(state_val "$expr")
		[ "$v" = "$want" ] && return 0
		sleep 0.1
	done
	return 1
}

wait_bar_pid() { # old-pid tenths -> prints new pid
	local old=$1 ticks=${2:-60} i v
	for ((i = 0; i < ticks; i++)); do
		v=$(state_val '.bar.pid')
		if [ -n "$v" ] && [ "$v" != "0" ] && [ "$v" != "$old" ] &&
			[ "$(state_val '.bar.mapped')" = "true" ] && kill -0 "$v" 2>/dev/null; then
			echo "$v"
			return 0
		fi
		sleep 0.1
	done
	return 1
}

latest_desktop_pid() {
	grep -oE 'started desktop \(pid [0-9]+\)' "$LOG" | tail -1 | grep -oE '[0-9]+'
}
wait_desktop_pid() { # old-pid tenths -> prints new pid
	local old=$1 ticks=${2:-60} i v
	for ((i = 0; i < ticks; i++)); do
		v=$(latest_desktop_pid)
		if [ -n "$v" ] && [ "$v" != "$old" ] && kill -0 "$v" 2>/dev/null; then
			echo "$v"
			return 0
		fi
		sleep 0.1
	done
	return 1
}

wait_log_count() { # pattern min-count tenths
	local pat=$1 want=$2 ticks=${3:-40} i
	for ((i = 0; i < ticks; i++)); do
		[ "$(count_of "$pat")" -ge "$want" ] && return 0
		sleep 0.1
	done
	return 1
}

start_polaris() { # extra env...
	env -i HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_STATE_HOME="$T/state" \
		XDG_CACHE_HOME="$T/cache" XDG_DATA_HOME="$T/data" XDG_DATA_DIRS="$T/data:/usr/share" \
		XDG_RUNTIME_DIR="$T/run" PATH="$APP:/usr/local/bin:/usr/bin:/bin" \
		LANG=C.UTF-8 WLR_BACKENDS=headless WLR_RENDERER=pixman \
		WLR_LIBINPUT_NO_DEVICES=1 POLARIS_LOG_FILE="$LOG" \
		POLARIS_TEST_POWER_BLOCK=1 "$@" "$APP/polaris" --headless >/dev/null 2>&1 &
	CP=$!
}

stop_polaris() {
	if [ -n "$CP" ] && kill -0 "$CP" 2>/dev/null; then
		kill -TERM "$CP" 2>/dev/null
		wait "$CP" 2>/dev/null
	fi
	CP=""
}

echo "== 1. delayed output: shell before heavy work =="
: >"$T/restore.log"
start_polaris POLARIS_TEST_DELAYED_OUTPUT_MS=1000 POLARIS_TEST_BAR_RETRY_MS=600 \
	WLR_HEADLESS_OUTPUTS=0
if wait_log 'ipc: listening' 40; then
	ok "compositor reached IPC ready"
	if grep -qE 'started bar |started desktop ' "$LOG"; then
		bad "bar/desktop spawned before output existed"
	else
		ok "no bar/desktop spawned before the first output"
	fi
else
	bad "compositor did not reach IPC ready"
fi
if wait_log 'shell ready in [0-9]+ ms' 80; then
	ok "shell became ready"
else
	bad "shell never became ready"
fi
l_out=$(line_of 'test: adding delayed headless output')
l_bar=$(line_of 'started bar for primary')
l_desk=$(line_of 'started desktop \(pid')
l_dmap=$(line_of 'shell mapped: polaris-desktop')
l_bmap=$(line_of 'shell mapped: polaris-bar')
l_ready=$(line_of 'shell ready in')
l_restore=$(line_of 'session restore: reopening [0-9]+ window')
if [ -n "$l_out" ] && [ -n "$l_bar" ] && [ -n "$l_desk" ] &&
	[ "$l_out" -lt "$l_bar" ] && [ "$l_out" -lt "$l_desk" ]; then
	ok "bar and desktop started only after the output arrived"
else
	bad "bar/desktop start ordering wrong (out=$l_out bar=$l_bar desk=$l_desk)"
fi
if [ -n "$l_dmap" ] && [ -n "$l_bmap" ] && [ -n "$l_ready" ] &&
	[ "$l_dmap" -lt "$l_ready" ] && [ "$l_bmap" -lt "$l_ready" ]; then
	ok "bar and desktop mapped before deferred work"
else
	bad "shell mapped after deferred work (dmap=$l_dmap bmap=$l_bmap ready=$l_ready)"
fi
if [ -n "$l_ready" ] && [ -n "$l_restore" ] && [ "$l_ready" -lt "$l_restore" ]; then
	ok "session restore started only after shell ready"
else
	bad "session restore started before shell ready (ready=$l_ready restore=$l_restore)"
fi
if wait_log 'session restore: reopening fakebrowser' 40 &&
	wait_log 'session restore: reopening fakeviewer' 40; then
	ok "all restored apps were reopened"
else
	bad "not all restored apps were reopened"
fi
# Stagger: the three launches must be spaced (120 ms target; accept >= 80 ms).
# The compositor logs "reopening <app>" before the spawned app writes its
# timing line, so wait briefly for the fake apps to finish recording.
for i in $(seq 1 40); do
	[ "$(wc -l <"$T/restore.log" 2>/dev/null || echo 0)" -ge 3 ] && break
	sleep 0.1
done
stagger_ok=0
if [ "$(wc -l <"$T/restore.log" 2>/dev/null || echo 0)" -ge 3 ]; then
	read -r a1 t1 < <(sed -n '1p' "$T/restore.log")
	read -r a2 t2 < <(sed -n '2p' "$T/restore.log")
	read -r a3 t3 < <(sed -n '3p' "$T/restore.log")
	d1=$(((t2 - t1) / 1000000))
	d2=$(((t3 - t2) / 1000000))
	[ "$d1" -ge 80 ] && [ "$d2" -ge 80 ] && stagger_ok=1
	note="launches: $a1 -> $a2 (${d1} ms) -> $a3 (${d2} ms)"
else
	note="restore log has fewer than 3 lines"
fi
if [ "$stagger_ok" = 1 ]; then
	ok "restored apps are staggered ($note)"
else
	bad "restored apps not staggered ($note)"
fi

# A save during startup must not drop entries that are still pending.
run_ctl workspace 2 >/dev/null 2>&1
sleep 0.2
sess_lines=$(grep -c 'fake' "$T/state/polaris/session" 2>/dev/null || echo 0)
if [ "$sess_lines" -ge 3 ]; then
	ok "pending session entries survive a save during startup"
else
	bad "session file truncated during startup ($sess_lines lines)"
fi
run_ctl workspace 1 >/dev/null 2>&1

echo "== 2. launcher maps and stuck launcher is replaced =="
if run_ctl launcher open >/dev/null 2>&1 &&
	wait_log 'started launcher apps \(pid [0-9]+\)' 30 &&
	wait_state '.launcher_open' true 30; then
	ok "launcher mapped after open"
else
	bad "launcher did not map after open"
fi
run_ctl launcher close >/dev/null 2>&1
if wait_state '.launcher_open' false 30; then
	ok "launcher closed on request"
else
	bad "launcher did not close on request"
fi
# launcher_open flips false as soon as close is requested, while the old
# launcher process may still be tearing down; a reopen during that teardown is
# (correctly) treated as the same launcher not yet mapped, so wait for the old
# process to exit before asking for a fresh one.
old_lpid=$(grep -oE 'started launcher apps \(pid [0-9]+\)' "$LOG" | tail -1 | grep -oE '[0-9]+')
if [ -n "$old_lpid" ]; then
	for i in $(seq 1 40); do
		kill -0 "$old_lpid" 2>/dev/null || break
		sleep 0.1
	done
fi
sleep 0.2
launch_lines=$(count_of 'started launcher apps \(pid')
: >"$T/stuck"
run_ctl launcher open >/dev/null 2>&1
wait_log_count 'started launcher apps \(pid' $((launch_lines + 1)) 30
sleep 1.1
rm -f "$T/stuck"
run_ctl launcher open >/dev/null 2>&1
if wait_log 'launcher process [0-9]+ did not map within [0-9]+ ms; replacing it' 30 &&
	wait_log_count 'started launcher apps \(pid' $((launch_lines + 2)) 30 &&
	wait_state '.launcher_open' true 30; then
	ok "stuck launcher replaced and new launcher mapped"
else
	bad "stuck launcher was not replaced"
fi
run_ctl launcher close >/dev/null 2>&1
wait_state '.launcher_open' false 20
sleep 0.2

echo "== 3. bar crash restart, crash limit, retry =="
bar=$(state_val '.bar.pid')
[ -n "$bar" ] && [ "$bar" != "0" ] || bar=""
ok_bar=1
for n in 1 2 3 4 5; do
	[ -n "$bar" ] || { ok_bar=0; break; }
	kill -9 "$bar" 2>/dev/null
	if ! wait_log "restarting bar primary \($n/5 this minute\)" 40; then ok_bar=0; break; fi
	if ! bar=$(wait_bar_pid "$bar" 50); then ok_bar=0; break; fi
done
if [ "$ok_bar" = 1 ] && [ -n "$bar" ]; then
	ok "bar restarted through 5 crashes"
else
	bad "bar did not restart through 5 crashes"
fi
kill -9 "$bar" 2>/dev/null
if wait_log 'bar primary crashed too often; retrying in 600 ms' 40; then
	ok "bar crash limit engaged"
else
	bad "bar crash limit did not engage"
fi
if wait_log 'shell crash-limit window elapsed; retrying' 60 &&
	bar2=$(wait_bar_pid "$bar" 50) && [ -n "$bar2" ]; then
	ok "bar restarted after crash-limit window"
else
	bad "bar did not restart after crash-limit window"
fi

echo "== 4. desktop crash restart, crash limit, retry =="
desk=$(latest_desktop_pid)
ok_desk=1
for n in 1 2 3 4 5; do
	[ -n "$desk" ] || { ok_desk=0; break; }
	kill -9 "$desk" 2>/dev/null
	if ! wait_log "restarting desktop \($n/5 this minute\)" 40; then ok_desk=0; break; fi
	desk=$(wait_desktop_pid "$desk" 50)
done
if [ "$ok_desk" = 1 ] && [ -n "$desk" ] && kill -0 "$desk" 2>/dev/null; then
	ok "desktop restarted through 5 crashes"
else
	bad "desktop did not restart through 5 crashes (pid=$desk)"
fi
kill -9 "$desk" 2>/dev/null
if wait_log 'desktop crashed too often; retrying in 600 ms' 40; then
	ok "desktop crash limit engaged"
else
	bad "desktop crash limit did not engage"
fi
if wait_log 'shell crash-limit window elapsed; retrying' 60 &&
	desk2=$(wait_desktop_pid "$desk" 50) && [ -n "$desk2" ]; then
	ok "desktop restarted after crash-limit window"
else
	bad "desktop did not restart after crash-limit window"
fi
stop_polaris

echo "== 5. normal headless startup (no delayed output) =="
RUN2="$T/run2"
mkdir -p "$RUN2" "$T/state2/polaris" "$T/cache2"
chmod 700 "$RUN2"
LOG="$T/polaris2.log"
STATE="$T/cache2/polaris/state.json"
env -i HOME="$T/home" XDG_CONFIG_HOME="$T/config" XDG_STATE_HOME="$T/state2" \
	XDG_CACHE_HOME="$T/cache2" XDG_DATA_HOME="$T/data" XDG_DATA_DIRS="$T/data:/usr/share" \
	XDG_RUNTIME_DIR="$RUN2" PATH="$APP:/usr/local/bin:/usr/bin:/bin" \
	LANG=C.UTF-8 WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman \
	WLR_LIBINPUT_NO_DEVICES=1 POLARIS_LOG_FILE="$LOG" \
	POLARIS_TEST_POWER_BLOCK=1 "$APP/polaris" --headless >/dev/null 2>&1 &
CP=$!
if wait_log 'shell ready in [0-9]+ ms' 60; then
	ready_ms=$(grep -oE 'shell ready in [0-9]+' "$LOG" | head -1 | grep -oE '[0-9]+')
	ok "normal startup reached shell ready (${ready_ms} ms after startup began)"
else
	bad "normal startup never reached shell ready"
fi
if wait_log 'shell mapped: polaris-bar' 20 && wait_log 'shell mapped: polaris-desktop' 20; then
	ok "normal startup mapped bar and desktop"
else
	bad "normal startup did not map bar and desktop"
fi
stop_polaris

echo
if [ "$FAIL" -eq 0 ]; then
	echo "ALL TESTS PASSED ($PASS checks)"
	exit 0
fi
echo "FAILED: $FAIL of $((PASS + FAIL)) checks"
exit 1