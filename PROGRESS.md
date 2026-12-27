# Polaris progress

## Checkpoint — start of build

- Goal: build Polaris (C99/Wayland WM + bar + launcher + settings + services) per `PLAN.md`.
- Workspace: `/home/artix/Projects/atlas-wm` (empty SHA-256 repo on `main`, no remote yet).
- Decisions:
  - wlr-protocols XMLs absent; use installed xdg-shell XML + reserved app_ids for our own
    clients; own IPC for windows/screenshot; layer-shell/xdg-decoration/data-device globals
    come from wlroots C API.
  - Own clients (bar/launcher/settings) are xdg-shell clients using cairo + pango + wl_shm.
- Next steps: M0 scaffold, unit tests, first commit + push; then compositor core (M1).

## Status

| Area | State | Notes |
| --- | --- | --- |
| Recon | done | wlroots 0.20.3, wayland 1.26, cairo 1.18.6, pango 1.59, xkbcommon 1.13.3, foot 1.29, Xwayland, grim |
| M0 | in progress | |
| PLAN.md | done | plan + approved additions |
| MORNING.md | done | |
