# Polaris resource and drag-cost investigation

Date: 2026-12-29. Host: Intel Core i3-2370M, Intel HD Graphics 3000 (i915),
1366x768 panel. `perf` is not installed; numbers below come from `/proc/PID/stat`,
`/proc/PID/task/*/stat`, `/proc/PID/status` context-switch counters,
`/proc/PID/smaps_rollup`, and source inspection. Every test ran under `timeout`
with an isolated `HOME`/`XDG_*` under `/tmp/opencode/perfmeasure`.

**Important separation of environments**

| Label | What ran | Renderer / hardware | Where used |
| --- | --- | --- | --- |
| Live session | `mango` (pid 1395252) on tty1, DRM/i915 | Mango's own renderer (not Polaris) | Mango comparison only |
| Nested "real-GPU" Polaris | Polaris `--nested` inside live mango, i915 via parent Wayland | GLES2 / Mesa EGL on i915 (`libEGL_mesa`, `libgallium`, `anon_inode:i915.gem`) | Real-hardware-path Polaris drag test |
| Headless Polaris | Polaris `--headless` with isolated runtime | pixman software renderer, 1280x720, no i915 GEM | Controlled before/after benchmark |
| Live DRM Polaris | **not present** during this investigation | — | Cannot be measured without replacing live mango |

The live session was mango throughout this investigation (Polaris's earlier
real-session run had already exited). No DRM/VT switch was attempted, so the
nested and headless numbers are the only Polaris numbers available. The host
was also loaded by unrelated activity (Brave playing video, editor, agent), so
live mango numbers are noisier than the isolated headless/nested runs.

---

## 1. Which renderer does the real session use, and is the cursor hardware?

### Evidence

- Polaris does **not** install a `wlr_log` callback, so wlroots does not print
  its usual `Using EGL ... / GL renderer ...` or hardware/software cursor lines
  to Polaris's stderr. The Polaris log only contains its own messages, e.g.:
  - Headless log (kept at `/tmp/opencode/perfmeasure/pm-headless-ev-oot661i_/log`):
    `[polaris] output.c:251: output HEADLESS-1: 1280x720 scale 1.00`
  - Nested log (kept at `/tmp/opencode/perfmeasure/pm-nested-5mdx3zgm/log`):
    `[polaris] output.c:251: output WL-1: 1280x720 scale 1.00`,
    plus XWayland socket errors and startup stall messages. No renderer/cursor
    line is present in either log.
- Headless forces software:
  `src/compositor/main.c:260-264` sets `WLR_BACKENDS=headless`,
  `WLR_HEADLESS_OUTPUTS=1`, and if unset `WLR_RENDERER=pixman`.
  A live headless `/proc/<pid>/maps` shows `libpixman-1.so` and the linked
  `libEGL`/`libGLESv2` (wlroots/gdk dependencies), but **no**
  `libEGL_mesa`, `libgallium`, or `anon_inode:i915.gem`; it has 1 thread.
  Therefore headless runs use **pixman** (software).
- Nested Polaris under live mango (which itself runs on i915 DRM) loads:
  - `/usr/lib/libEGL.so.1.1.0`
  - `/usr/lib/libEGL_mesa.so.0.0.0`
  - `/usr/lib/libGLESv2.so.2.1.0`
  - `/usr/lib/libgallium-26.3.3-arch1.1.so`
  - `anon_inode:i915.gem`
  and has 6 threads. This proves the nested real-GPU run is **GLES2 through
  Mesa EGL on i915**, not llvmpipe (no `swrast`/`llvmpipe` mapping) and not
  pixman.
- Cursor: `src/compositor/input.c` creates `wlr_cursor_create()` +
  `wlr_xcursor_manager_create(NULL, 24)`, loads cursors with
  `wlr_xcursor_manager_load`, and sets either client surfaces
  (`wlr_cursor_set_surface`) or named XCursors (`wlr_cursor_set_xcursor`).
  Polaris never calls `wlr_output_lock_software_cursors()` and has no
  cursor-specific render path; `src/compositor/output.c:146-160` only calls
  `wlr_scene_output_commit()` once per output frame.

### Answer

- **Real DRM Polaris renderer:** not directly observable because the live
  session is mango, not Polaris. The closest real-hardware evidence is nested
  Polaris on i915, which uses **GLES2/Mesa EGL on i915 hardware** (libEGL_mesa
  + libgallium + i915.gem). It is not pixman and not llvmpipe.
- **Headless/test Polaris renderer:** **pixman** software, forced by
  `main.c`.
- **Cursor:** with a real DRM backend, wlroots will try the i915 hardware cursor
  plane through the DRM backend and fall back to a software cursor composited
  into the scene only when the plane is unavailable; Polaris does not disable
  hardware cursors or draw a custom software cursor. This is inferred from
  wlroots 0.20 scene/DRM behavior (`drmModeSetCursor` /
  `wlr_output_add_software_cursors_to_render_pass` symbols in
  `libwlroots-0.20.so`) and Polaris source, **not** verified by a live DRM
  Polaris log. In the nested run the cursor is owned by the parent mango
  compositor, and in headless it is software-only.

---

## 2. Every Polaris process, thread, timer and background service

### Processes (headless, isolated, steady state)

Measured with `/tmp/opencode/perfmeasure/procs.py` over 6 s after 2 s startup;
two reruns agreed. Earlier first-ever sample showed a one-off startup transient
(`polaris-bar` 141 wakeups / 1.33% CPU); steady reruns were 21 wakeups /
0.0-0.17% CPU, so the steady values below are used.

| Process | Threads | PSS | CPU (idle) | Voluntary wakeups / 6 s | Role |
| --- | --- | --- | --- | --- | --- |
| `polaris` | 1 (2 in nested? measured 6 with Mesa) | 13.6 MB (headless); 30.1 MB nested | 0.0% (0.167% rounded sample) | 3 (~0.5/s) | Compositor/WM, output commit, IPC, look timer |
| `polaris-bar` | 2 (`polaris-bar`, `[pango] fontcon`; earlier sample caught 1) | 9.1-9.3 MB | 0.0-0.17% | 21 (~3.5/s) | Top/bottom bar, clock, status, volume probe, IPC subscription |
| `polaris-desktop` | 1 | 2.8-2.9 MB | 0.0% | 12 (~2/s) | Desktop icons window, inotify on Desktop dir, config poll |

Total steady headless PSS is about 25.5 MB for compositor + bar + desktop
(15.7 MB for compositor + bar in the drag harness, which disables desktop).
Nested compositor PSS is 30.1 MB with 6 threads because of Mesa/i915 and the
nested backend. There is no separate GPU/llvmpipe helper process in Polaris
itself.

### On-demand helper processes (not resident at idle)

| Helper | Started when | Lifetime |
| --- | --- | --- |
| `polaris-launcher` | launcher/menu requested over IPC/keybind | exits when closed |
| `polaris-panel` | quick-settings/calendar panel opened | exits when closed |
| `polaris-settings` | Settings requested | exits when closed |
| `polaris-wallpaper` | wallpaper picker requested | exits when closed |
| `polaris-clip` | clipboard history/paste UI requested | exits when closed |
| `polaris-ctl` | CLI command invoked | short-lived |
| `polaris-clock` | standalone clock/world-clock window when launched | exits when closed |
| `system_theme_init` fork | once at startup deferred work | exits immediately after portal query |

These are already demand-started and are not idle cost. `polaris-launcher`
in `--menu` mode is the start menu; all share the small cairo/pango UI toolkit.

### In-process timers and background work

| Owner | Timer/work | Period / trigger | Notes |
| --- | --- | --- | --- |
| compositor | `look.poll_timer` | every 2000 ms | `look_refresh()` checks wallpaper candidates; `pglass_refresh()` stats at most 1/s |
| compositor | inotify `config_watch` | event-driven | config + theme directories; reload on file close/write |
| compositor | `notify_timer` | 15 ms coalescing, armed only on state change | writes `state.json`/signals |
| compositor | `notifydbus` bus fd + bus timer | D-Bus event-driven / reconnect timer | notification server, in-process |
| compositor | `night_timer` | next night-light boundary | only when night light enabled |
| compositor | `osd` audio/brightness timers | 700 ms / 1200 ms timeouts, fd-driven | armed when audio/brightness watch active |
| compositor | `menu.fade_timer`, `notif.heal/anim_timer`, `confirm` timer | 16 ms only during animation/confirmation | idle otherwise |
| compositor | `idle_timer` | configured `idle_timeout` | not armed when timeout = 0 |
| compositor | `startup_timer`, `theme_timer` | 90 ms once, 450 ms startup check | startup only |
| compositor | `bar_retry_timer` | 60 s after repeated bar crash | error path only |
| compositor | `clip_pending_timer` | 1000 ms while clipboard selection pending | event path only |
| compositor | `sigchld` | child exit | restarts bar/desktop within crash limits |
| bar | main loop | computed timeout (clock/status/config/probe/glass/hover) | steady ~3.5 wakeups/s |
| bar | clock update | minute boundary | `clock_update()` in loop |
| bar | `status_refresh` | 5000 ms | sysfs network/battery reads |
| bar | volume probe | 5000 ms, async `wpctl`/`pactl` | forks a short-lived child; loop capped to 15 ms while probe active |
| bar | config mtime check | 2000 ms | catches local edits |
| bar | `pui_glass_sync` | 150 ms rect query / 1 s cache stat when drawing | glass on only |
| desktop | main poll | 500 ms fixed timeout | checks message expiry and config mtime |
| desktop | config mtime check | 1500 ms | reloads icon layout/config |
| desktop | inotify | event-driven | icon changes on Desktop dir |

### What can be removed, merged or made on-demand

- `polaris-desktop` is optional visual furniture (2.9 MB PSS, ~2 wakeups/s);
  keeping it is fine, but its fixed 500 ms poll can be replaced by an exact
  timeout to cut idle wakeups at no visual cost. It cannot be merged into the
  compositor without losing process isolation, but it is already a separate
  lightweight client.
- `polaris-bar` is permanently resident and useful; its volume probe already
  runs asynchronously and only every 5 s. Glass-on adds extra glass sync calls
  on redraw, not per-frame work.
- All other UI helpers are already on-demand; do not make them resident.
- The compositor's per-frame work is event-driven (`output_frame` only on
  backend frame events); idle CPU is 0.0% in isolated runs.
- No background daemon, service manager unit, or extra renderer process is
  spawned by Polaris at idle.

---

## 3. Where does drag CPU time go? Opaque vs transparent vs blur

Harness: `/tmp/opencode/perfmeasure/measure.py` + `wdrag2` client (400x300
window, titlebar drag via virtual pointer, 140 pointer moves over ~2.2 s,
about 64 moves/s). CPU is `/proc/<pid>/stat` delta for the Polaris PID only
(plus thread breakdown). `window_transparency=40` makes the window 60% opaque.

### Headless pixman, 1280x720 (isolated, no other load)

| Mode | Glass | Idle CPU | Opaque drag CPU | Transparent(40) drag CPU | PSS |
| --- | --- | --- | --- | --- | --- |
| glass on | cached blurred wallpaper | 0.0% | 2.7% (0.06 s / 2.18 s) | 4.6% (0.10 s / 2.20 s) | 15.7 MB |
| glass off | opaque UI | 0.0% | 2.3% (0.05 s / 2.20 s) | 4.5% (0.10 s / 2.21 s) | 15.4 MB |

All measured Polaris CPU time is in the single `polaris` main thread; no
worker threads consumed CPU.

### Nested GLES2/i915, output 839x444 (real i915 path via live mango)

| Mode | Glass | Idle CPU | Opaque drag CPU | Transparent(40) drag CPU | PSS |
| --- | --- | --- | --- | --- | --- |
| glass on | cached blurred wallpaper | 0.0% | 4.6% (0.10 s / 2.19 s) | 4.1% (0.09 s / 2.20 s) | 30.1 MB |

The nested output is only 839x444 because live mango tiles the nested window;
this is smaller than the real 1366x768 display (and larger than the
0.75-scaled logical area in pixel count only in part), so it is a lower bound
for a full-screen DRM Polaris session. Parent mango's own compositing cost of
the nested window is **not** included in Polaris's PID CPU.

### Attribution (no `perf`; from source and thread deltas)

- Drag motion path: `input.c:process_cursor_motion` -> `wm_toplevel_move_to`
  (`wm.c:1771`) -> `wlr_scene_node_set_position(&t->frame_tree->node, x, y)`.
  For Wayland clients this is the only work per pointer event; there is no
  `server_notify_changed`, no titlebar redraw, no state file write, and no IPC
  in the move path. X11 clients additionally call
  `wlr_xwayland_surface_configure()` per move.
- Rendering path: each output frame (`output.c:146`) calls
  `wlr_scene_output_commit()`, which builds a render pass for the damaged
  region and composites the scene. With opaque windows, scene buffers can be
  copied/overdrawn; with window opacity < 1, every damaged pixel of the window
  and frame is alpha-blended. That matches the pixman result: transparent drag
  costs about 1.7-1.9x the CPU of opaque drag (4.5-4.6% vs 2.3-2.7%).
- Glass-on vs glass-off during drag differs only in the bar/chrome paint (the
  blurred backdrop is precomputed and cached) and is within noise
  (2.7% vs 2.3% opaque, 4.6% vs 4.5% transparent on pixman). The "blur" path
  is not re-blurring per frame.
- On nested GLES2/i915 the transparent-vs-opaque difference is within one
  sample tick (0.01 s) and total is 4.1-4.6% at 839x444, so on a full
  1366x768 DRM Polaris session transparency will cost more than the small
  nested measurement but likely remains well under the 10% drag target; this
  cannot be confirmed without a live DRM Polaris run. A 10% target is not
  guaranteed to be measurable on this hardware because no live DRM Polaris
  session exists in this environment.
- Headless glass-off idle is 0.0%; glass-on idle is also 0.0% steady state.

---

## 4. Is blur/glass recalculated or redrawn every frame? Is damage limited to changed regions?

- **Blur is not per-frame.** `src/common/glass.c:pglass_publish()` fits the
  wallpaper once, runs a two-pass box blur, and writes `glass.meta` +
  `glass.raw` into the runtime directory. `look_load_candidate()` calls it
  only when the wallpaper/geometry/fit/theme changes (or glass is newly
  enabled). `look_refresh()` runs on a 2 s poll timer; `pglass_refresh()` only
  stats the cache (at most once per second) and reloads if the file changed.
  During a window drag there is no wallpaper reload and no blur computation.
- **Glass is cached wallpaper backdrop, not live backdrop blur.** The
  compositor, bar, launcher, panels and menus paint the pre-blurred image
  clipped to their own translucent cards (`pglass_paint`/`pglass_fill`).
  Moving a window does not change or recompute that image.
- **Window transparency is scene-buffer opacity.** `wm_toplevel_apply_opacity()`
  (`wm.c:1333`) walks the toplevel frame tree and calls
  `wlr_scene_buffer_set_opacity()` on its buffers. The scene renderer then
  blends those buffers during normal damage rendering; opacity is not
  recomputed per frame, only applied when config/rules change.
- **Damage is region-limited through wlroots scene.** Polaris does not damage
  the whole output on move; `wlr_scene_node_set_position()` on the frame tree
  lets wlroots scene damage the old and new window rectangles (and any
  affected overlapping/scene bounds). `output_frame` commits only that damaged
  region via `wlr_scene_output_commit()`. There is no custom full-output
  redraw loop and no per-frame timer in the compositor. The bar and other UI
  clients are normal Wayland clients: they redraw only when their own state
  changes, not every output frame. The measurable cost of transparency is
  therefore alpha blending in the damaged old+new window regions, not blur or
  full-screen redraw.

---

## 5. Same drag test on mango (and Plasma status)

Harness: `/tmp/opencode/perfmeasure/mango_drag.py` drives the live mango
session through `mmsg` and a virtual pointer (`wdrag2`, 360x240 client,
mango logical output 1707x960 at scale 0.80):
`togglefloating,client,<id>` then `moveresize,curmove,client,<id>` with the
left button held, 140 pointer moves (~2.14 s) matching the Polaris move
pattern. Mango config at measurement time had `blur=0`, `layer_blur=0`,
`shadows=1`, `shadow_only_floating=1`, `animations=1`.

| Target | Idle CPU (live) | Drag CPU (live) | Notes |
| --- | --- | --- | --- |
| mango (pid 1395252) | 4.25-5.75% | 7.0% (drag1 0.15 s / 2.14 s; drag2 7.0%) | 5 threads, RSS 74.7 MB, PSS unreadable in this environment |

- Background load was high (unrelated Brave renderer around 90% CPU plus
  editor/agent), so live idle is noisy and cannot be compared directly to the
  isolated Polaris idle 0.0%.
- This is **not a perfectly controlled comparison**: mango runs on real DRM
  at 1707x960 logical (1366x768 physical, scaled 0.80) with shadows on and
  blur off; the Polaris nested test ran in an 839x444 nested output with
  Polaris titlebar/chrome and glass backdrop cached. The similar 7.0% vs
  4.1-4.6% numbers only show order of magnitude; each measures only the
  compositor's own PID CPU.
- **Plasma:** installed (`/usr/bin/kwin_wayland`, `plasmashell`,
  `startplasma-wayland`, `/usr/share/wayland-sessions/plasma.desktop`) but
  **not measured**. Running a nested KWin/Plasma session and driving the same
  virtual-pointer drag would require a separate Wayland/D-Bus session and a
  protocol KWin accepts for virtual pointer injection; the current harness
  uses `zwlr_virtual_pointer_manager.v1`, which is a wlroots protocol and is
  not exposed by KWin. Measuring Plasma would need a different input
  injection mechanism (e.g. a dedicated test seat/uinput) and risks touching
  the live session, so it was left unmeasured rather than run unsafely.

---

## 6. Measured-on-real-hardware vs headless summary

| Measurement | Environment | Real hardware? |
| --- | --- | --- |
| Renderer = GLES2/Mesa EGL/i915 (nested Polaris) | Polaris `--nested` under live mango | Yes, i915 hardware (via parent Wayland) |
| Renderer = pixman (headless) | Polaris `--headless` isolated | No, software pixman |
| Polaris idle CPU ~0%, PSS ~15.4-15.7 MB (compositor+bar), ~25.5 MB with desktop | Headless isolated | No (but controlled baseline) |
| Polaris opaque drag 2.3-2.7%, transparent 4.5-4.6% | Headless pixman 1280x720 | No, software |
| Polaris opaque drag 4.6%, transparent 4.1% (839x444) | Nested under live mango | Yes, real-GPU path; small output, parent cost excluded |
| Mango idle 4.25-5.75%, drag 7.0% | Live mango DRM session | Yes, real hardware; noisy host load |
| Live DRM Polaris drag CPU / log lines | Not available | Live session is mango, not Polaris |

No `perf` profile exists because `perf` is not installed; the CPU attribution
is from per-PID/per-thread `/proc` deltas, context-switch counters, and code
path inspection.

---

## Fixes, ranked by expected gain and risk

| Rank | Fix | Expected gain | Risk | Decision |
| --- | --- | --- | --- | --- |
| 1 | Trim idle wakeups: `polaris-desktop` fixed 500 ms poll -> exact timeout to next config/msg event; remove duplicate glass sync in bar draw | Cuts desktop idle wakeups from ~2/s to ~0.7/s and removes redundant IPC/stat calls; no visual latency change | Low: local timer arithmetic / duplicate call | **Implement** |
| 2 | Micro-optimize move path: skip `wlr_scene_node_set_position` when coordinates did not change; avoid redundant work for unchanged positions | Small, safe reduction in scene-damage attempts on duplicate motion events | Low | **Implement** |
| 3 | Coalesce pointer-move positions to output frame (apply once per frame) | Could reduce scene updates for high-rate mice | Medium: changes drag responsiveness/event timing, needs careful input tests | Propose only |
| 4 | Reduce bar/desktop config mtime polling via inotify | Fewer idle wakeups (already <0.3% CPU) | Low-medium: more file-watch state to manage | Propose only |
| 5 | Throttle X11 configure requests during drag | Helps X11 apps on slow VMs | Medium: can make X11 resize/move feel laggy | Propose only |
| 6 | Replace scene opacity with pre-blended buffers / opaque-region tricks | Could reduce transparent blending cost on pixman | High: visual and correctness risk, subpixel/rounded corners | Do not implement |

Targets after fixes: idle ~0% is already met on isolated runs; drag well under
10% is met in headless (2.3-4.6%) and nested real-GPU (4.1-4.6% at 839x444),
with the caveat that a live full-size DRM Polaris measurement was not
possible. Full glass/blur and window transparency stay enabled according to
their own settings: ATLAS targets full quality and speed together, with no
quality-off toggle. Measurements before/after each implemented fix are
recorded below as they are completed.

---

## Implemented low-risk fixes and before/after measurements

All commits are on `main`. Before/after measurements used the same headless
pixman 1280x720 harness and isolated HOME/XDG unless noted.

### 1. Quality-off toggle removed

An earlier commit added a `performance_mode` config key, Settings row and
glass/opacity gates. It has been removed completely: no config key, no UI row,
no global glass helper and no compositor opacity override. Glass/blur and
window transparency now follow their own settings unconditionally, because
ATLAS must deliver full quality and speed together. Unknown old config keys are
ignored with the normal config warning.

### 2. Desktop exact-timeout poll (commit `8671c5c`)

`polaris-desktop` now sleeps until the next config check or message expiry
instead of a fixed 500 ms poll; Wayland and inotify events still wake it
immediately.

| Process (6 s idle sample) | Before | After |
| --- | --- | --- |
| `polaris-desktop` voluntary wakeups | 12 | 4 |
| `polaris-desktop` CPU | 0.0% | 0.0% |
| `polaris-bar` wakeups | 21 | 22 |
| `polaris` wakeups | 3 | 3 |

No visual latency change: message expiry and config reload wakeups are
scheduled exactly at their deadlines. `make test` passed.

### 3. Skip duplicate drag coordinates (commit `e1b266b`)

`wm_toplevel_move_to()` now returns early when the requested x/y equals the
toplevel's current geometry, avoiding redundant scene position updates (and
X11 configure requests) for repeated motion coordinates. Headless drag after
this change: opaque 3.2% (0.07 s / 2.19 s), transparent 4.6% (0.10 s / 2.18 s)
— within run-to-run noise and no regression; coordinates still updated to the
final drag position. `make test` passed.

### Sanitizer build

`make asan` initially failed on an unrelated `-Werror=format-truncation`
warning in Settings; fixed by sizing the shown-value buffer for enum
decorations (commit `c203618`). After that `make asan` completed and
**ALL TESTS PASSED** (all unit tests under ASan/UBSan).

### Remaining proposals (not implemented)

- Coalesce pointer motion to output frames during drag (medium risk, potential
  gain for very high-rate pointers).
- Use inotify instead of mtime polling for bar/desktop config checks (small
  idle wakeup gain, more watch state).
- Throttle X11 configure requests during drag (medium risk to X11 feel).
- Do not hack transparent blending/pre-blended buffers without stronger visual
  tests; optimize the real blur/transparency path instead of disabling quality.

## Crash fix: client cursor disconnect / compositor teardown

### Root cause (reproduced, not guessed)

Decoded core dumps from `/usr/local/bin/polaris` showed the shutdown crash:

- `core...1385029`: SIGABRT in `wl_display_destroy_clients`, assertion
  `types/wlr_compositor.c:736 surface_handle_resource_destroy:
  wl_list_empty(&surface->events.destroy.listener_list)`.
- Reading the still-linked listener from that core resolved it to
  `cursor_surface_destroy` in Polaris.

`seat_request_set_cursor()` attached `cursor_surface_destroy` to the client
cursor surface's `events.destroy`, but `cursor_surface_destroy()` cleared
`cursor_surface_listener_set` without removing the listener link. When the
client disconnected before the compositor cleared its cursor, the destroyed
surface kept a live destroy listener and wlroots aborted inside
`wl_display_destroy_clients()` (or hit stale state during teardown).

A headless reproducer (`cursor_client` sets a wlr virtual-pointer cursor while
a second window/keyboard has focus, then disconnects) reproduced the identical
assertion and abort on the unpatched build.

### Fix

- Remove `&s->cursor_surface_destroy.link` in the destroy callback itself.
- Detach the cursor-surface listener before `wl_display_destroy_clients()` on
  compositor shutdown and clear `client_cursor_active`.
- Spawn user apps/bar/desktop in their own session/process group (`setsid()` in
  the child) with a clean signal mask and default SIGHUP, so signals sent to a
  process group (Ctrl-C, `kill -- -PGID`, terminal hangup) cannot hit the
  compositor or sibling children.

### Verification

- Unpatched headless reproducer: compositor exit `-6` (SIGABRT) with the same
  wlroots assertion. Patched normal build: disconnect case and
  "SIGTERM while cursor client is alive" both exit `0`.
- Same targeted tests under `build-asan/polaris` (ASan/UBSan,
  `detect_leaks=0`): both exit `0`, no sanitizer findings.
- `polaris-ctl spawn "sleep 20"` child observed with its own PGID and SID
  (1691695), different from the compositor's PGID/SID; still alive when the
  compositor exits.
- `make test` and `make asan`: ALL TESTS PASSED.
---

## Isolated kill regression (Task 1, 2026-12-29)

Added `scripts/test-isolation.sh` so client/process deaths stay reproducible without
touching a live session. It runs headless with isolated `HOME`/`XDG_*`, its own runtime
dir, `POLARIS_VIRTUAL_INPUT=1` and `POLARIS_TEST_POWER_BLOCK=1`, and cleans up its own
Xwayland/BloomX processes by PID/display.

Final regression run (after fixing an output typo): `PASS`, all checks green:

- X11 `xmessage` opens on the isolated Xwayland display; `SIGKILL` of Xwayland leaves the
  compositor alive, removes the dead X11 window, and a new Wayland `foot` client opens;
  the next X11 client lazily respawns a new Xwayland PID; killing that client leaves the
  compositor alive and the pre-existing Wayland client intact.
- A BloomX (`bloom-arena-server`) spawned via `polaris-ctl spawn` gets its own process
  group/session, answers HTTP 200, is removed by `kill -9 -- -PGID`, is recreated, and is
  removed again by `SIGHUP -- -PGID`; the compositor stays alive and responsive after
  each event.
- Clean compositor exit code 0 and no crash/assert/sanitizer lines in the compositor log.
- Earlier isolated Xwayland runs confirmed Xwayland reparents to PID 1, so the harness
  matches it by its `DISPLAY` argument (never by PPID) and never touches the live `:0`.

---

## SceneFX GPU glass (2026-12-29, merged to main)

Goal: real GPU backdrop blur/rounded corners/shadows behind Polaris chrome and
windows without the CPU-blurred wallpaper cache, benchmarked against Mango only after
lifecycle stability is proven. Only `/tmp/opencode` isolated harnesses and the repo
under `/home/artix/Projects/atlas-wm` were used; the live Mango session was untouched.

- **Library**: SceneFX 0.5 (MIT), `libscenefx-0.5.so`; both it and
  `libwlroots-0.20.so` export `wlr_scene_*` with different struct layouts.
  `SCENEFX_LIBS` must precede `WLROOTS_LIBS`. `fx_init_scene()` now checks with
  `dladdr` that all used scene symbols come from the same object as
  `wlr_scene_blur_create`; `LD_PRELOAD=/usr/lib/libwlroots-0.20.so build/polaris
  --headless` exits rc 1 with `scene effects unavailable (SceneFX symbol binding
  mismatch)` and no crash. Renderer is `fx_renderer_create()` (EGL/GLES2 only; no
  pixman fallback on this branch).
- **Crash causes fixed**:
  - `wlr_scene_blur_set_transparency_mask_source(blur, NULL)` in SceneFX 0.5
    dereferences NULL when a mask is linked. X11 associate/dissociate now lets
    scene-tree destruction unlink the mask.
  - `confirm_start()` built a local `next` struct, copied buffer and timer, then
    assigned `*c = next`, dropping `shadow`/`blur`; the second
    `polaris-ctl confirm-display` crashed at `confirm.c:415`. Core
    `1868318` (`/tmp/opencode/core.1868318`) showed SIGSEGV in
    `wlr_scene_node_set_enabled` from `libscenefx-0.5.so`. `next` now preserves
    `shadow` and `blur` too.
- **Visual fixes**:
  - Open menu was not redrawn on config reload, so `glass = off` hid the blur but left
    the tint-only buffer showing a sharp checkerboard through the translucent menu.
    Added `wm_menu_redraw()` called from `wm_apply_shell_glass()`; dark/light
    lifecycle screenshots and an automated opaque-redraw check now pass.
  - Normal translucent windows previously blurred only below the title bar
    (`by = t->title_offset`), leaving the translucent title bar sharp. Now the full
    rounded frame (title bar included) is blurred with `corner_radii_all`; masks are
    used only for `fx_glass` shell clients whose rounded/alpha artwork shapes the blur.
- **Lifecycle evidence** (`/tmp/opencode/sfx_lifecycle.sh <dark|light> full`,
  headless 1280x720 software GLES2, isolated HOME/XDG, fake `wpctl`, no real
  audio/brightness touched): PASS both themes, 16 screenshots per theme under
  `/tmp/opencode/sfxlife-{dark,light}/shots/` with grids at `grid.png`. Covers window
  blur on/off/on, menu on/toggle-off/toggle-on, notification on/off, launcher, OSD
  on/off, display confirm on/off/revert, X11 xmessage blur on/off then `kill -9`,
  second X11 client `kill -9`, XDG foot `kill -9` and recreate, compositor alive
  after every client death, idle CPU 0.0% (0.25% in a later dark run), exit 0, no crash/assert lines. Light
  launcher/bar screenshots inspected. `make -j1 test` ALL TESTS PASSED and
  `/tmp/opencode/sfx_test.sh` PASS.
- **Real-GPU drag benchmark (Task 4)**: matched nested-polish run under a headless Sway
  parent using the real i915 EGL path (`anon_inode:i915.gem`, `libEGL_mesa`,
  `libgallium` verified for both compositors), same 1276x691 output, isolated
  HOME/XDG/runtime, 400x300 `wdrag2` client with 140 virtual-pointer moves. Polaris
  GPU glass (`window_transparency = 40`, 3-pass/8 px blur) vs Mango blur-on
  (`blur=1`, opacity 0.6, 1 pass/6 px): both ~61 fps, p95 frame gap 17.89-18.12 ms vs
  17.60-17.63 ms, max 20.71-22.58 ms vs 18.50-19.18 ms, zero gaps >25 ms, drag CPU
  6.4-7.3% vs 5.1-6.5%; blur-off controls 3.7-4.6% (Polaris) and 4.6-4.7% (Mango)
  confirm blur is active in both. Idle CPU 0.0%, compositor PSS 38.3-38.4 MB vs
  35.1-35.3 MB, exit 0, no crash/assert lines. Full table in `docs/benchmarks.md`.
- **Decision**: smoothness passed, so `prototype-gpu-glass` was merged into `main` and
  pushed; no system-wide install was done. **Still UNVERIFIED**: real DRM/HD 3000
  session output, real display-manager/TTY login, long-session memory and real desktop
  feel; live session remains on the installed pre-SceneFX binaries.
