# Polaris — final report

_Last updated: 2026-12-29 (Round 3). Everything is committed and pushed to `origin/main`
(HEAD `33584b5`). Built and tested under `/home/artix/Projects/atlas-wm` per `PLAN.md`
and `AGENTS.md`; per-step details and earlier rounds are in `PROGRESS.md`._

## Current state (short)

- **All planned phases A–H are implemented, unit-tested, headless-verified and pushed**,
  including this round's fixes/features: popup SIGABRT fix, launcher entry filtering and
  smoother open, deferred startup, async media-key OSD, Settings taskbar pin + desktop
  entry, modern/classic taskbar styles, notification timeout/position/style/urgency
  settings, and the **Phase H constellation mesh** (peer discovery, Polaris status
  publishing, `mesh` IPC/state/bar/tray menu).
- `make -j1` builds clean (no warnings) and `make -j1 test` passes (ALL TESTS PASSED,
  including the new `test_mesh`).
- **The installed system binaries are older than this tree.** The fixes/features above
  (notably the popup crash fix) take effect only after reinstalling — command below.

## What changed in Round 3

1. **Popup crash fix** — the SIGABRT in the coredump was a Polaris bug, not hardware:
   `handle_new_popup()` unconstrained the xdg popup before wlroots 0.20 finished its first
   configure. `server_popup_new()` now defers unconstraining until the popup's first
   commit (recursing into child popups, cleaning listener state on destroy); used by both
   xdg and layer-shell popups. Standalone client `/tmp/opencode/popup`: popup created,
   compositor alive, clean quit rc 0.
2. **Launcher** — real freedesktop visibility rules (`Type`, `NoDisplay`, `Hidden`,
   `OnlyShowIn`, `NotShowIn`, `TryExec`, shadowing by id), tokenize-once search, config/
   theme re-read only when file stats change, glass deferred until the layer rect exists,
   synthetic Settings entry when no desktop file provides one. Steady open median ~75–80 ms.
3. **Startup** — wallpaper/glass, D-Bus notification init and the portal/theme probe moved
   out of the pre-event-loop path into a 90 ms startup timer (with a 450 ms theme re-check).
4. **Media keys / OSD** — volume keys use a non-blocking event-loop child state machine
   with coalesced requests and optimistic OSD/cache; logind brightness writes are detached.
   IPC `volume`/`brightness` stay synchronous.
5. **Settings discoverability** — pinned by default when no pinned file / `pinned =` exists
   (unpinning still sticks), `server_spawn_settings()` fallback, installed
   `polaris-settings.desktop` entry (`make install` with `APPDIR`).
6. **Taskbar styles** — `taskbar_style = modern|classic` (default modern: floating glass
   pill, star start button, rounded app tiles, drawn tray glyphs; classic: square strip
   with text tray), validated in config, applied live after the bar's 2 s poll.
7. **Notification settings** — `notifications_timeout` (0–60 s, 0 = stay open),
   `notifications_position` (`top-right` default, `top-left`, `bottom-right`,
   `bottom-left`), `notifications_style` (`card`/`compact`), `notifications_urgency`
   (`all`/`normal`/`critical`); filtered popups still go to history; Settings rows added.
8. **Phase H constellation mesh** — on-demand scan of sibling `<cache>/<node>/status.json`
   files (atlas-terminal/Terminal, atfind/AT-Find, atlas-bg/Mira, atlas-sigil/Sigil,
   atlas-edit/Lyra, atlas-disk/Quasar, atlas-monitor/Orion, atex/ATEX; strict contract/
   present/pid validation, cached parse with pid liveness rechecked every scan). Polaris
   publishes its own `<cache>/polaris/status.json` (contract 1; atomic; removed on clean
   exit when the pid matches). Peers appear in `state.json`/`status --json` as `"mesh"`,
   in `polaris-ctl mesh [--json]` and `polaris-ctl status` (`mesh N labels`), the cached
   stopped-state text, the bar (modern three-dot glyph / classic `mesh N`, tooltip lists
   labels, click opens the tray menu) and the tray menu's **Constellation** section
   (up to six peers + `+N more`, or `No peers detected`).

## Install command (not run — needs sudo)

The binaries currently in `/usr/local/bin` and the session entry are from an earlier
build. To install this verified tree (keeps the existing `/usr/share/wayland-sessions`
location; Settings entry goes to `/usr/local/share/applications`):

```sh
cd ~/Projects/atlas-wm
make -j1 && sudo make install PREFIX=/usr/local SESSIONDIR=/usr/share/wayland-sessions
```

After installing, start a new Polaris session (or log out and pick **Polaris** at the
display manager) to pick up the popup crash fix and new features.

## Verified on this tree

- `make -j1` clean; `make -j1 test` ALL TESTS PASSED (includes `test_mesh`, expanded
  `test_desktop`, `test_config`, `test_state`).
- Headless mesh run (`/tmp/opencode/mesh.sh`, isolated HOME/XDG, fake live/dead/corrupt/
  wrong-contract/present-false peers): own `status.json` created with pid + contract 1 and
  removed on quit; `mesh`, `mesh --json`, status/snapshot lines and `state.json` mesh
  array correct; killing a live peer's pid drops it on the next scan; modern glyph,
  classic `mesh 4` and tray Constellation menu inspected in screenshots.
- Notification settings headless run (`/tmp/opencode/notif.sh`): card/compact layouts at
  each corner, urgency filter (history kept), timeout auto-hide inspected in crops.
- Taskbar style screenshots inspected in dark and light themes; startup timings via
  `/tmp/opencode/tstart.py`; `/tmp/polaris/test-c3.sh` functional checks pass (one
  recurring OCR string check on the muted `0%` glyph flake; one run also flaked the
  `ui_scale 2` OSD-reload timing check under concurrent host load — passed on re-runs);
  popup client rc 0 with compositor alive.
- Earlier Round 2 suites (M1–M9, clock, settings, services, wallpaper, look, nested,
  isolation, 19/19 headless login-session smoke) remain in `PROGRESS.md`.

## Measured numbers (headless pixman 1280×720, isolated HOME/XDG)

| Metric | Before | After |
| --- | --- | --- |
| IPC socket ready | 273.8 ms | 24.7 ms |
| Output ready | 414.7 ms | 157.6 ms |
| Bar first frame mapped | 1315.1 ms | 326.4–252.9 ms |
| Launcher visible (steady) | — | median ~79 ms (75–118 ms across runs) |
| PSS with launcher+desktop | 28.0 MB | 32.9 MB (compositor 14.4, bar 9.0, desktop 2.9, launcher 6.5) |
| Idle CPU (12 s) | 0.033% | 0.250% (noisy host; same headless stack) |
| Open/close cycles | — | 60 cycles 4.9 s, rc 0, no crash/sanitizer lines |

Numbers fluctuate with host load; the earlier `docs/benchmarks.md` baseline (104 ms bar,
23.4 MB PSS) was measured on a quieter tree. Real GPU/GLES2 performance was not measured.

## UNVERIFIED (not exercised here)

- Real display-manager/TTY login and real Polaris session with the **newly installed**
  binaries; real DRM/GPU behaviour and hardware performance.
- Real hardware keyboard/pointer/touchpad, lid switch, VT switching, multi-output.
- Nested Polaris inside the live Mango session since the latest changes; real
  PipeWire/logind latency for the async media keys.
- Installed `polaris-settings.desktop` showing up in the live launcher/desktop menus.
- Bar hover/tooltip feel and tray-menu interaction by hand; mesh with real running
  neighbour apps (all verification used synthetic status files), 6+ peer overflow path,
  real D-Bus urgency values, bottom-left/right notification slide feel.
- Real reboot/poweroff dispatch (tests block it; suspend was verified once earlier).

## Good to know

- Nested/headless launch commands and escape hatch are in the README/user guide; nested
  defaults to the Alt modifier and `/tmp/polaris-nested-$(id -u)`.
- `~/Projects/AGENTS.md` and `~/Projects/REPOS.md` were left untouched; Polaris still
  needs adding to `REPOS.md` (and optionally notes in `~/artix/AGENTS.md`).
- The old `/tmp/opencode/core.polaris` coredump is still on disk and can be deleted.
- Key commits this round: `5a98a60` popup fix → `64abc96` launcher → `6a2f845`
  startup/OSD/Settings → `7299f2c` taskbar styles → `d7f6f8d` notification settings →
  `33584b5` constellation mesh. All pushed to `origin main`.

## Questions for you

1. Want me to add Polaris to `~/Projects/REPOS.md` / `~/artix/AGENTS.md` (needs your OK to
   edit them)?
2. Should the headless/integration scripts under `/tmp/polaris` and `/tmp/opencode` be
   copied into the repo (e.g. `tests/integration/`) so they survive a reboot?
3. Is IPC sufficient for window-list/screenshot, or do you want `wlr-protocols` XMLs
   provided for foreign-toplevel-management + screencopy?
4. Anything you want adjusted after trying the reinstalled session (bar/tooltip feel,
   mesh summaries, notification style, taskbar modern vs classic default)?
