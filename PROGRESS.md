# Polaris progress

## Checkpoint — M1 complete

- Goal: build Polaris (C99/Wayland WM + bar + launcher + settings + services) per `PLAN.md`.
- Workspace: `/home/artix/Projects/atlas-wm`, branch `main` (SHA-256), origin
  `git@github.com:Aariz-Kurotsuki/Polaris.git`.
- Decisions:
  - wlr-protocols XMLs absent; use local `wlr-layer-shell-unstable-v1.xml` (copied from
    atlas-bg, MIT header kept) + installed xdg-shell XML; own IPC for windows/screenshot;
    layer-shell/xdg-decoration/data-device globals come from wlroots C API.
  - Own clients (bar/launcher/settings) are xdg-shell clients using cairo + pango + wl_shm.
  - wlroots 0.20 timing rule: all xdg toplevel setters and the decoration `set_mode` are
    deferred until `surface->initialized` (helpers in `wm.c`, staged answer in `xdg.c`).
  - Ctrl+Alt+F1..F12 VT switching: owned by kernel/Xwayland (wlroots session); documented.

## Status

| Area | State | Notes |
| --- | --- | --- |
| Recon | done | wlroots 0.20.3, wayland 1.26, cairo 1.18.6, pango 1.59, xkbcommon 1.13.3, foot 1.29, Xwayland, grim |
| M0 | done | scaffold, common lib, unit tests (`make test`), commit c1ee484 pushed |
| M1 | done | headless compositor, xdg-shell toplevels, tiling master/stack, titlebar, IPC, state.json, appearance.json, polaris-ctl |
| M2 | done | float/move/resize, snap 8 zones, maximize/restore, fullscreen, minimize/restore, tile, tiling toggle, workspaces, subscribe, errors — tested via polaris-ctl |
| M3 | done | input: keybinds, Alt+Tab, pointer move/resize, borders |
| M4 | done | config file + inotify reload + set-config |
| M5 | next | bar client |
| M6 | pending | launcher client |
| M7 | pending | bar status (workspace/window/title/clock) |
| M8 | pending | lazy XWayland |
| M9 | pending | docs, final state, README |
| Settings | pending | `polaris-settings` client |
| Services | pending | notifications, screenshot, clipboard history (memory-only), autostart, power menu, idle, lid |
| Clock app | pending | after M9: `polaris-clock` with 05:00 alarm; fallback timer stays until then |

## Verification log

- M0: `make test` ALL TESTS PASSED; `make asan` clean for common lib unit tests.
- M1: `/tmp/polaris/test-m1.sh` (headless, isolated HOME/XDG, `--no-bar`): version/status/
  windows/status --json/screenshot/state.json/appearance.json/quit all pass; foot maps tiled
  at 1268x708+6+6; compositor rc=0 on quit; log clean.
- M2: `/tmp/polaris/test-m2.sh` normal + ASan/UBSan builds both pass; compositor rc=0, no
  sanitizer reports. Fixed infinite self-recursion in xdg configure helper wrappers.
- M3: `/tmp/polaris/test-m3.sh` normal + ASan pass: 0/1/2/10 windows tiled with no overlaps,
  gaps=0 then live gaps=8 (inner + outer), per-workspace tiling, empty ws2/ws9, single window fills
  area.
- M4: `/tmp/polaris/test-m4.sh` normal + ASan pass: missing/empty/100KB garbage/2MB+100KB-line
  config, invalid/out-of-range values, inotify direct write, set-config write-back, unknown key
  error, config as directory, reload, spawn afterwards; compositor rc=0 throughout.
- M1/M2 NOT verified yet: nested (windowed) run on the live session, keyboard keybind actions,
  pointer interactions, titlebar button clicks, multi-output, XWayland.
