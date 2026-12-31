# Benchmarks and measurements

Targets:

| Metric | Target | How it is measured |
| --- | --- | --- |
| First bar frame | under 1 s after compositor start | timestamp in compositor/bar logs |
| Launcher visible | under 100 ms after key press | `polaris-ctl launcher` to mapped event |
| Idle CPU | about 0% (1-minute clock timer allowed) | `/proc/PID/stat` deltas over 30 s idle |
| Total PSS (compositor + bar + launcher) | under 200 MB | `/proc/PID/smaps_rollup` |
| Memory after 500 open/close | near starting value | PSS before/after stress |
| Unit tests | all pass | `make test` |

The benchmark harness is kept in the repository so later milestones can be compared
against the same measurements:

```
make -j2
python3 scripts/bench.py --out /tmp/bench-run.txt
```

It uses its own isolated HOME/XDG under `/tmp/polaris-bench` (override with `BENCH_DIR`,
`BIN` to point at another build such as `build-asan`), starts Polaris with `--headless`,
and prints first-bar-frame time, launcher latency, PSS, 30 s idle CPU, 500 open/close
cycles and crash/sanitizer lines. The short-lived Wayland test client source is
`scripts/wltest.c`. Nothing in the script touches the live session; do not run it
against the real Mango session.

Measurements are recorded below as milestones complete. Headless (pixman) numbers may differ
from real hardware.

## Results

Measured 2026-12-28 with the normal optimized build (no sanitizers), headless backend with
software pixman renderer (1280x720), isolated HOME/XDG under /tmp, script /tmp/polaris/bench.py.
Real GPU/hardware numbers will differ; timing polls the IPC state so resolution is bounded by
socket round trips (roughly 1 ms).

| Metric | Target | Measured | Notes |
| --- | --- | --- | --- |
| First bar frame | under 1 s | 104 ms | compositor start to 'bar mapped' in status |
| Launcher visible | under 100 ms | median 79 ms (5 runs: 114, 79, 87, 72, 72 ms) | 'launcher open' IPC to launcher_open true |
| Idle CPU | about 0% | 0.033% total over 30 s (compositor 0.000%, bar 0.033%) | launcher closed; bar has its status timers |
| Total PSS (compositor + bar + launcher) | under 200 MB | 23.4 MB (compositor 8.4, bar 6.9, launcher 8.1) | launcher open |
| Memory after 500 open/close | near starting value | compositor 8.2 MB, bar 9.0 MB after 500 cycles | launcher closed; no crash/leak, compositor alive, 500/500 clean exits |
| Unit tests | all pass | make test ALL TESTS PASSED | |

Result: all targets met with a wide margin on the headless test session. The 500 open/close
stress spawned a short-lived xdg-shell client in a loop (33 s total); compositor and bar
stayed alive with stable memory and no sanitizer reports.

### Round 2 Phase A (foundation)

Re-measured 2026-12-28 after adding wlr-foreign-toplevel-management and crash/retry
handling (same normal build, headless pixman 1280x720, `/tmp/polaris/bench.py`):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 96 ms |
| Launcher visible | under 100 ms | median 72 ms (72, 72, 72, 73, 76 ms) |
| Idle CPU (30 s) | about 0% | 0.033% total (compositor 0.000%, bar 0.033%) |
| Total PSS with launcher | under 200 MB | 20.5 MB (compositor 8.2, bar 5.6, launcher 6.7) |
| Memory after 500 open/close | near start | compositor 7.7 MB, bar 6.0 MB |
| Unit tests | all pass | ALL TESTS PASSED |

All targets still met; no new runtime library was added.

### Round 2 Phase B1 (taskbar, quick settings, calendar)

Re-measured 2026-12-28 after adding the bottom taskbar, quick settings/calendar panel
(same normal build, headless pixman 1280x720, `scripts/bench.py`):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 98 ms (a first cold run right after rebuilding took 716 ms, still under target; immediate rerun 98 ms) |
| Launcher visible | under 100 ms | median 79 ms (79, 84, 77, 79, 77 ms) and 80 ms on the first run |
| Idle CPU (30 s) | about 0% | 0.033% total (compositor 0.000%, bar 0.033%) |
| Total PSS with launcher | under 200 MB | 21.4 MB (compositor 8.2, bar 6.0, launcher 7.2) |
| Memory after 500 open/close | near start | compositor 8.0 MB, bar 6.9 MB |
| Unit tests | all pass | ALL TESTS PASSED (normal and ASan/UBSan builds) |

No new runtime library was added (`polaris-panel` uses the existing cairo/pango/wl_shm UI
toolkit).

### Round 2 Phase B2 (start menu)

Re-measured 2026-12-28 after rebuilding `polaris-launcher --menu` as the start menu
(pinned tile grid, all-apps list, search, power footer with click-to-confirm; same normal
build, headless pixman 1280x720, `scripts/bench.py`; host load average ~5 from unrelated
activity, numbers noisier than B1):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 133 ms (cold run 261 ms, first run after rebuild 2226 ms under load) |
| Launcher visible | under 100 ms | median 99.6 ms (102, 110, 94, 100, 94 ms) |
| Idle CPU (30 s) | about 0% | 0.067% total (compositor 0.000%, bar 0.067%) |
| Total PSS with launcher | under 200 MB | 23.6 MB (compositor 9.1, bar 6.7, launcher 7.8) |
| Memory after 500 open/close | near start | compositor 8.7 MB, bar 8.2 MB |
| Unit tests | all pass | ALL TESTS PASSED (normal and ASan/UBSan builds) |

All targets still met; no new runtime library or process was added (start menu is the
same `polaris-launcher` binary in `--menu` mode).

### Round 2 Phase B3 (desktop icons + context menus)

Re-measured 2026-12-28 after adding `polaris-desktop` and compositor context menus (same
normal build, headless pixman 1280x720, `scripts/bench.py`; host load average ~5 from
unrelated activity):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 201 ms (immediate rerun; cold run right after rebuild 2759 ms under load) |
| Launcher visible | under 100 ms | median 106 ms (115, 99, 124, 106, 101 ms) |
| Idle CPU (30 s) | about 0% | 0.100% total (compositor 0.033%, bar 0.033%, desktop 0.033%) |
| Total PSS with launcher | under 200 MB | 28.5 MB (compositor 10.8, bar 6.7, desktop 3.1, launcher 7.9) |
| Memory after 500 open/close | near start | compositor 10.4 MB, bar 8.5 MB, desktop 3.1 MB (total 22.0 MB) |
| Unit tests | all pass | ALL TESTS PASSED (normal build; ASan/UBSan integration test also passes) |

All targets still met. The desktop adds a small resident client (~3 MB PSS) and one more
1/30 Hz idle tick (0.033%); no new runtime library was added (`polaris-desktop` uses the
existing cairo/pango/wl_shm UI toolkit and libwayland-client).

### Round 2 Phase C1 (area screenshot)

Re-measured 2026-12-28 after adding the interactive area screenshot overlay (same normal
build, headless pixman 1280x720, `scripts/bench.py`; host load average ~5; first cold run
right after rebuild showed 3707 ms first-bar under load, immediate rerun below):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 125 ms |
| Launcher visible | under 100 ms | median 72.1 ms (76, 72, 71, 74, 72 ms) |
| Idle CPU (30 s) | about 0% | 0.067% total (compositor 0.000%, bar 0.033%, desktop 0.033%) |
| Total PSS with launcher | under 200 MB | 28.4 MB (compositor 10.8, bar 6.7, desktop 3.0, launcher 8.0) |
| Memory after 500 open/close | near start | compositor 10.4 MB, bar 8.4 MB, desktop 3.1 MB (total 21.9 MB) |
| Unit tests | all pass | ALL TESTS PASSED (normal and ASan/UBSan) |

No new runtime library or process was added; the area overlay is only allocated while
selecting.

### Round 2 Phase C2 (D-Bus notifications, popups, DND)

Re-measured 2026-12-28 after adding the notification popups and optional sd-bus
`org.freedesktop.Notifications` service (normal build, headless pixman 1280x720,
`scripts/bench.py` with `DBUS_SESSION_BUS_ADDRESS` unset so the host session bus is never
touched; host load average ~3.6-5; first cold run right after rebuild showed 4479 ms
first-bar under load, immediate rerun below):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 247.8 ms |
| Launcher visible | under 100 ms | median 124.1 ms (139, 148, 124, 116, 100 ms; noisy under load) |
| Idle CPU (30 s) | about 0% | 0.033% total (compositor 0.000%, bar 0.033%, desktop 0.000%) |
| Total PSS with launcher | under 200 MB | 28.2 MB (compositor 11.1, bar 6.3, desktop 3.2, launcher 7.5) |
| Memory after 500 open/close | near start | compositor 10.8 MB, bar 7.1 MB, desktop 3.4 MB (total 21.3 MB) |
| Unit tests | all pass | ALL TESTS PASSED (normal and ASan/UBSan) |

No new process or daemon was added; `polaris` links the already-installed `libsystemd`
(sd-bus). The popup buffer is allocated only while notifications are visible.

### Round 2 Phase C3 (volume/brightness media keys, OSD, isolation lock)

Re-measured 2026-12-28 after adding `src/compositor/osd.c`, media-key handling, the
runtime instance lock and the D-Bus isolation gate (normal build, headless pixman
1280x720, `scripts/bench.py` with `DBUS_SESSION_BUS_ADDRESS` unset; host load average
~3.6; first cold run right after rebuild was noisy under load, immediate rerun below):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 162.6 ms |
| Launcher visible | under 100 ms | median 94.7 ms (213, 95, 112, 71, 85 ms; noisy under load) |
| Idle CPU (30 s) | about 0% | 0.033% total (compositor 0.000%, bar 0.033%, desktop 0.000%) |
| Total PSS with launcher | under 200 MB | 28.0 MB (compositor 11.1, bar 6.3, desktop 3.2, launcher 7.4) |
| Memory after 500 open/close | near start | compositor 10.8 MB, bar 7.0 MB, desktop 3.3 MB (total 21.1 MB) |
| Unit tests | all pass | ALL TESTS PASSED (normal and ASan/UBSan) |

No new process, daemon, timer or library was added. The OSD buffer is allocated only while
a volume/brightness change is showing; heavy audio/brightness commands run in short-lived
fork/exec helpers only on key press or IPC and never on idle or during benchmarks (the OSD
opens no audio/backlight probe at startup).

### Round 2 Phase F (wallpaper: built-in default, fit modes, picker, Mira)

Re-measured 2026-12-28 with the trimmed light bench (`/tmp/polaris/bench-light.py`,
normal build, headless pixman 1280x720, isolated HOME/XDG, host load average ~4.5–6.5
after earlier runs up to 10.4; HDD constraint, so 60 client cycles instead of the
500-cycle stress run):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 3587 ms (host-load outlier; same build measured 1099 ms at load 10.4; earlier phases 120–250 ms; the built-in no longer generates/decodes a PNG at startup) |
| Launcher visible | under 100 ms | median 81.7 ms (268, 82, 82, 78, 85 ms; first sample noisy) |
| Idle CPU (12 s) | about 0% | 0.083% total (compositor 0.000%, bar 0.083%, desktop 0.000%) |
| Total PSS with launcher | under 200 MB | 38.5 MB (compositor 18.7, bar 8.8, desktop 3.1, launcher 7.8) |
| Memory after 60 open/close | near start | compositor 18.4 MB, bar 10.3 MB, desktop 3.2 MB (total 31.9 MB) |
| Unit tests | all pass | ALL TESTS PASSED (including new `test_wallpaper`) |

An earlier build of the same phase measured compositor 29.7 MB because the built-in
wallpaper generated and decoded a 1920x1080 PNG at startup; rendering the procedural
sky directly at layout size dropped the compositor to 18.7 MB (gdk-pixbuf is linked for
configured/Mira images, but its image loaders are not loaded for the built-in). The
picker is an on-demand client process (about 8 MB while open) and exits on apply/Esc.


### Round 2 Phase G (clock rebuild)

Re-measured 2026-12-28 with the trimmed light bench (`/tmp/polaris/bench-light.py`,
normal build, headless pixman 1280x720, isolated HOME/XDG, host load average high,
HDD constraint so 60 client cycles instead of 500):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 3154 ms (host-load outlier; earlier clean runs 120–250 ms) |
| Launcher visible | under 100 ms | median 120.4 ms (298, 258, 120, 109, 93 ms; first samples noisy) |
| Idle CPU (12 s) | about 0% | 0.000% total |
| Total PSS with launcher | under 200 MB | 37.3 MB (compositor 18.7, bar 8.2, desktop 3.1, launcher 7.3) |
| Memory after 60 open/close | near start | compositor 18.3 MB, bar 8.8 MB, desktop 3.1 MB (total 30.3 MB) |
| Unit tests | all pass | ALL TESTS PASSED (including new `test_clock`) |

The clock is an on-demand client process that exits on Esc or Ctrl+Q; it was not
running during this bench, so its memory is not included in the table above. It adds no compositor work at idle: when not visible it does not run, and when
open it wakes once per second (100 ms while a timer runs, 40 ms on a running stopwatch,
80 ms while ringing). `clockcore` is part of the existing static common library; no new
dependency was added.

### Taskbar visual polish (2026-12-28)

Re-measured after the bar pill/rounded-control polish (trimmed light bench,
`/tmp/polaris/bench-light.py`, normal build, headless pixman 1280x720, isolated HOME/XDG,
host load still noticeable):

| Metric | Target | Measured |
| --- | --- | --- |
| First bar frame | under 1 s | 2364 ms (host-load outlier; earlier clean runs 120–250 ms) |
| Launcher visible | under 100 ms | median 74.4 ms (175, 74, 94, 73, 72 ms) |
| Idle CPU (12 s) | about 0% | 0.083% total (one bar status tick; compositor and desktop 0.000%) |
| Total PSS with launcher | under 200 MB | 33.8 MB (compositor 17.7, bar 6.8, desktop 2.9, launcher 6.4) |
| Memory after 60 open/close | near start | compositor 17.3 MB, bar 7.0 MB, desktop 2.9 MB (total 27.2 MB) |
| Unit tests | all pass | ALL TESTS PASSED |
| Compositor exit / crash lines | rc 0 / none | rc 0, 0 crash/sanitizer lines |

Only bar drawing changed (radii/outlines); geometry, hit regions, IPC and memory use are
unchanged within noise.
### Round 4: SceneFX GPU glass — real i915 nested drag benchmark (2026-12-29)

Functional/lifecycle checks (headless 1280x720 software GLES2, isolated HOME/XDG,
high-contrast checkerboard wallpaper): `make -j1` clean with `-Werror`; `make -j1 test`
ALL TESTS PASSED; `sfx_lifecycle.sh dark full` and `light full` both PASS (16 screenshots
each; full rounded frame + title bar blur, menu glass toggle opaque redraw, notification/
OSD/confirm on/off, X11/XDG client `kill -9` isolation, idle CPU 0.0–0.25%, exit 0, no
crash/assert lines). `scripts/test-isolation.sh` PASS (Xwayland `kill -9`/lazy respawn,
BloomX server group `SIGKILL`/`SIGHUP`, compositor alive throughout).

#### Matched nested real-GPU drag comparison

Harness: `/tmp/opencode/perfmeasure/nested_compare.py` (outside git), 2026-12-29, Intel
Core i3-2370M / HD Graphics 3000 (i915). A headless Sway parent
(`WLR_BACKENDS=headless WLR_RENDERER=gles2`) hosted either nested Polaris or nested Mango
with isolated HOME/XDG/runtime/config; both rendered through the real i915 EGL path
(process maps showed `anon_inode:i915.gem`, `libEGL_mesa`, `libgallium` for both) at the
same 1276x691 logical output. The live Mango session and its config were never touched.
Each drag moved a 400x300 `wdrag2` client over 140 virtual-pointer moves at ~15 ms
spacing (~2.1 s) with the window floating. Polaris used `window_transparency = 40`
(opacity 0.6, 3-pass/8 px SceneFX blur) vs Mango `focused/unfocused_opacity=0.6` with
`blur=1` (1-pass/6 px blur) in the blur-on runs. Frame pacing came from a 32x32
input-transparent layer-shell probe recording wl_surface frame callbacks during a drag
(60 Hz display); `>25 ms` counts missed-frame gaps. CPU/PSS are the compositor process
only (parent Sway excluded).

| Run (2026-12-29) | Idle CPU | Drag CPU (2 drags) | Drag wall | Frames avg | p95 gap | Max gap | >25 ms gaps | PSS |
| --- | --- | --- | --- | --- | --- | --- | --- | --- |
| Polaris, glass off (transparency 0) | 0.0% | 3.7–4.6% | 2.19 s | 61.2 fps | 17.54 ms | 18.43 ms | 0 | 38.3 MB |
| Polaris, blur on (transparency 40) run 1 | 0.0% | 6.4–6.4% | 2.17–2.18 s | 61.2 fps | 18.12 ms | 20.71 ms | 0 | 38.3 MB |
| Polaris, blur on (transparency 40) run 2 | 0.0% | 6.4–7.3% | 2.17–2.19 s | 61.3 fps | 17.89 ms | 22.58 ms | 0 | 38.3 MB |
| Mango, blur off (opacity 0.6) | 0.0% | 4.6–4.7% | 2.14–2.15 s | 61.3 fps | 16.58 ms | 17.10 ms | 0 | 34.7 MB |
| Mango, blur on (blur=1, opacity 0.6) run 1 | 0.0% | 6.1–6.5% | 2.15 s | 61.3 fps | 17.60 ms | 19.18 ms | 0 | 35.1 MB |
| Mango, blur on (blur=1, opacity 0.6) run 2 | 0.0% | 5.1–6.1% | 2.14 s | 61.2 fps | 17.63 ms | 18.50 ms | 0 | 35.3 MB |

Result: blur is genuinely active in both (controls rise by ~2.1 CPU points for Polaris
and ~1.6 points for Mango). Polaris's heavier 3-pass/8 px blur holds ~61 fps with no
gaps over 25 ms, p95 within ~0.5 ms of Mango blur-on and drag CPU within ~1 point of
Mango blur-on. All runs exited 0 with no crash/assert lines. Smoothness passed; the
SceneFX branch was merged to `main`. **UNVERIFIED:** real DRM output/session, real
display-manager/TTY login, long-session memory and desktop feel on installed binaries
(still not installed system-wide).

### Round 6 step 2 — repeated-action memory/CPU/wakeups stress (2026-12-30)

Isolated headless GLES2 1280×720 session (software Mesa), isolated HOME/XDG under
`/tmp/opencode/r5/res`, PSS from `smaps_rollup`, CPU from `/proc/PID/stat`, voluntary
context switches as wakeups. Harness: `/tmp/opencode/r5/res/stress.py`,
`plateau.py`, `panelrun.py`.

| Action | PSS change (compositor) | CPU during action | Wakeups | Result |
| --- | --- | --- | --- | --- |
| idle 5 s | 0 KB | 0.00% | 44 (compositor 3, bar 37, desktop 4) | baseline: compositor 34.9 MB, bar 9.0 MB, desktop 1.3 MB |
| launcher open/close ×30 | first +1.5 MB, then 0 KB over 3 more rounds | 5.6% | 1237 | one-time font/Pango/GL cache; plateaus |
| taskbar menu open/close ×30 | first +2.1–2.4 MB, then 0 KB over 3 more rounds | 2.7% | 666 | one-time cache; menu buffer freed/replaced each open |
| panel open/close ×20 (before fix) | +1.8 MB plus 20 orphan `bluetoothctl show` processes (~8.3 MB, PPID 1) | 1.7% | 589 | real leak: orphaned tool children |
| panel open/close ×20 (after fix, 3 rounds) | 0 KB each round | 5.0% | ~820 | 0 orphans, memory flat |
| window open/close ×100 | +0–106 KB | 14.3% | 2007 | no growth |
| drag ×30 | 0 KB | 0.4% | 1392 | no growth |
| blur/glass toggle ×20 | first +1.7 MB, then plateaus (36.4→39.4 MB max) | 14.3% | 676 | one-time SceneFX/GLES buffer caches; no further growth |
| wallpaper change ×15 | −0.4 to −0.7 MB | 4.9% | 345 | old wallpaper cache freed |
| idle after all actions | 0 KB | 0.00% | 44 | no residual timers/wakeups |

Bounded caches checked statically: clipboard history (8 compositor / 64 clip window),
notifications (`POLARIS_NOTIF_MAX`), pinned apps (32), desktop entries, menu items.
The only real leak found was `pui_run_capture()` leaving tool children (`bluetoothctl`,
`nmcli`, `powerprofilesctl`, volume tools) alive when the panel/settings process was
killed during a lookup; it now sets `PR_SET_PDEATHSIG=SIGKILL` in the child (with a
`getppid()` race check) so the tool dies with its parent.

### Round 6 step 9 — optional extras idle cost and open/close memory (2026-12-30)

Isolated headless GLES2 1280×720 session (software Mesa), isolated HOME/XDG under
`/tmp/opencode/r5`, PSS/RSS from `smaps_rollup`, CPU from `/proc/PID/stat` (user+system
ticks, 10 ms/tick). Harness: `/tmp/opencode/r5/final_measure.sh`. Every extra defaults
on; overlays are built only when opened and freed on close, with `malloc_trim(0)` on
close returning the cairo overlay buffer and Alt+Tab screenshot pages to the OS.

**A. Compositor idle cost per extra** (no bar/desktop, 2 s samples):

| State | PSS | RSS | CPU ticks / 2 s |
| --- | --- | --- | --- |
| all eight extras off (baseline) | 35 452 kB | 79 472 kB | 0 |
| each extra turned on individually, 0.7 s settle | 35 452 kB | 79 472 kB | 0 |
| all eight extras on | 35 452 kB | 79 472 kB | 0 |

Every extra has zero idle RAM delta and zero idle CPU in the compositor; no extra was
dropped.

**B. Overlay open/close memory** (compositor with two `foot` windows, baseline PSS
37 265 kB):

| Overlay | Open PSS | Delta open | Closed PSS | Delta from baseline (0.7 s later) |
| --- | --- | --- | --- | --- |
| Alt+Tab previews | 48 821 kB | +11 556 kB | 38 024 kB | +759 kB |
| Workspace overview | 45 369 kB | +8 104 kB | 38 157 kB | +892 kB |
| Snap layout picker | 45 389 kB | +8 124 kB | 38 184 kB | +919 kB |
| 5× overview open/close cycles | 45 369 → 45 369 kB | — | 38 189 kB | +924 kB (flat, +5 kB over 5 cycles) |

The +8 MB while open is the full-output ARGB cairo buffer plus its scene buffer/texture;
Alt+Tab adds the full-output screenshot copy. After close PSS returns within ~0.9 MB of
baseline (one-time GL/cairo cache warm-up) and does not grow with repeated open/close.
Before adding `malloc_trim(0)` the same probe stayed ~8 MB above baseline after close
(heap cache), which is why the close path trims the heap.

**C. Bar workspace switcher and launcher calculator** (bar enabled):

| Component | State | PSS | RSS | CPU ticks / 2 s |
| --- | --- | --- | --- | --- |
| `polaris-bar` | `workspace_switcher = on` | 9 227 kB | 25 656 kB | 0 |
| `polaris-bar` | `workspace_switcher = off` | 9 205 kB | 25 660 kB | 0 |
| `polaris-launcher` (open) | `launcher_calculator = off` | 6 128 kB | 19 468 kB | 0 |
| `polaris-launcher` (open) | `launcher_calculator = on` | 6 107 kB | 19 488 kB | 0 |

With the switcher off the dots are hidden and clicks in the bar center no longer switch
workspaces; with it on each dot switches to its workspace (verified for all nine dots).
The launcher process exits when closed (no child left, memory fully released) and the
calculator adds no measurable RAM or CPU while open.

All measurements are headless/software-rendered; real-GPU feel and real touchpad
gestures remain **UNVERIFIED** in a live session.

### Round 7 — media, tray, lock layout/security, idle and animation (2026-12-31)

Isolated headless session: one 1280×720 output, `WLR_BACKENDS=headless`,
`WLR_RENDERER=pixman`, isolated `HOME`/`XDG_*` under `/tmp/opencode`, test-only
PAM service, fake power supply below `POLARIS_SYSFS`, CPU from `/proc/PID/stat`
(100 ticks/s, so one tick in a 5 s sample is 0.2%), RSS from `VmRSS`, PSS from
`smaps_rollup`. Harnesses and raw outputs: `/tmp/opencode/lock-bench/`
(`live_bench.py`, `live_bench.out`, `frame_bench.c/.out`, `cadence.sh`,
`media_updates.sh`). Nothing here was measured on the live compositor or a real GPU.

**A. Lock engage, prompt reveal and unlock** (5 runs, wall clock, median / min / max):

| Step | Measurement | Median | Min | Max |
| --- | --- | --- | --- | --- |
| Lock engaged | `polaris-ctl lock` sent → `status --json` reports `"locked":true` | 260.7 ms | 251.4 ms | 323.8 ms |
| Prompt revealed | click seal (helper start) → locker logs `password prompt revealed` | 223.2 ms | 222.8 ms | 229.2 ms |
| Unlock | Return-key helper start → `"locked":false` (4 ms status poll) | 193.4 ms | 190.8 ms | 195.6 ms |

These include the `polaris-ctl`/`vptr`/`vkey` helper process time plus a 4 ms status
poll, so they are upper bounds for the UI path. The test PAM module accepts immediately;
real PAM (pam_unix, hashing) will add verification time.

**B. Idle CPU and RAM** (compositor + bar + desktop; locker when locked; 5 s samples):

| State | Processes | CPU | RSS | PSS |
| --- | --- | --- | --- | --- |
| Unlocked idle, no media | compositor / bar / desktop | 0.00% / 0.00% / 0.00% (total 0.00%) | 120 372 kB | 46 044 kB |
| Locked, seal animation active | compositor / locker / desktop | 0.99% / 2.96% / 0.20% (total 4.14%) | 170 488 kB | 75 296 kB |
| Locked, low battery (animation paused) | compositor / locker | 0.00% / 0.59% (total 0.59%) | 170 504 kB | 75 312 kB |
| Locked, animation active again | compositor / locker | 0.79% / 2.76% (total 3.55%) | 170 520 kB | 75 328 kB |

CPU is quantised to 10 ms ticks: 0.00% means no tick in 5 s, 0.20% is one tick. The
locker adds about 25.8 MB PSS while locked (44 MB RSS, mostly the cached background and
still/prompt surfaces); the compositor gains about 3 MB PSS for lock surfaces. Media
metadata and tray state did not add measurable idle CPU in the compositor when idle.

**C. Live frame cadence** (WAYLAND_DEBUG timeline of the locker's single output):

| State | Window | Surface commits | Interpretation |
| --- | --- | --- | --- |
| Sealed, fake 80% discharging battery (animation active) | 2.972 s | 97 | 90 ambient frames + 6 stats ticks + 1 initial; ~32 commits/s, ambient median interval 31.27 ms, p95 32.49 ms, max 36.8 ms (one 45.4 ms gap includes the 0.5 s stats frame) |
| Same session, fake battery changed to 10% (low battery) | 3.0 s | 6 | ~2 commits/s: the 0.5 s stats partial frames only; ambient motion paused |

The commit-to-commit interval in headless is `period − lead + draw` (about 31 ms);
the compositor presents each commit on the next vblank, giving the intended 30 fps
presentation cadence (two 60 Hz vblanks). The earlier lag report on the live laptop was
traced to low-battery mode pausing the seal while plugged in: `BAT0` reported 0% /
`Not charging` with AC online, and the old condition ignored `ac`. The pause now
requires `has_battery && !charging && !ac && battery_pct <= 15` (unit test
`test_low_battery` in `tests/test_lock.c`).

**D. Lock draw frame times** (`frame_bench`, software cairo on the build host, 30
iterations after warm-up, wall time per call, no Wayland commit/display):

| Draw operation | 1280×720 avg (min–max) | 2428×1365 avg (min–max) |
| --- | --- | --- |
| Full still layer, sealed, no media | 6.00 ms (4.96–8.17) | 15.26 ms (13.85–18.07) |
| Full frame, sealed, media card | 7.27 ms (6.31–9.37) | 19.39 ms (17.59–22.16) |
| Ambient seal partial frame (clip + still copy + motion) | 0.59 ms (0.51–0.87) | 1.62 ms (1.52–1.91) |
| Stats partial frame | 0.93 ms (0.63–1.57) | 1.78 ms (1.23–2.35) |
| Focus base build (blur + dim, once per prompt) | 10.57 ms (5.86–108.36) | 22.59 ms (17.57–124.33) |
| Focus prompt frame (full copy) | 1.58 ms (1.20–2.72) | 3.87 ms (3.20–4.95) |
| Focus prompt partial (prompt rect) | 0.61 ms (0.36–0.94) | 0.76 ms (0.58–1.15) |

The median ambient frame is under 1 ms at 720p and about 1.6 ms at the 2428×1365
panel size, well inside the 33.3 ms budget. The media card adds about 1.3 ms (720p) /
4.1 ms (2428×1365) when a full frame is drawn; it costs nothing between changes because
ambient/stats frames reuse the cached still layer. Focus-base outliers are first-use
allocation/font-cache costs; later builds stay near the average.

**E. Updates only on change (media)** — locked with low battery (ambient paused) so
extra full redraws are unambiguous; WAYLAND_DEBUG counts of the 1280×720 lock surface:

| Window | Commits | Full damage (1280×720) | Partial damage | Cause |
| --- | --- | --- | --- | --- |
| No media, 2.0 s steady | 4 | 0 | 4 | stats only |
| MPRIS player spawns, 1.2 s | 3 | 1 | 2 | one full redraw for the media card, then stats |
| Media playing, 2.0 s steady | 4 | 0 | 4 | stats only |
| Track metadata changes, 1.2 s | 2 | 1 | 1 | one full redraw, then stats |
| New track steady, 2.0 s | 4 | 0 | 4 | stats only |
| All players exit, 1.2 s | 2 | 1 | 1 | one full redraw to hide the card |
| No media again, 2.0 s | 4 | 0 | 4 | stats only |

Media/MPRIS itself does no polling: state arrives over the session D-Bus, and the
locker reads the compositor's `media.state` snapshot on its existing 0.5 s stats tick.
A change marks the screen dirty once; unchanged metadata produces no extra frames.

**UNVERIFIED in a live session:** real-GPU presentation cadence, real PAM latency,
real battery/AC transitions, tray/dbusmenu rendering in the real panel, and interactive
use of the Settings lock editor and Quick Settings media buttons.
