# Good morning — Polaris overnight report

_This file is updated as work proceeds. Last update: start of build._

## Current state

Work has just started. Nothing is verified yet beyond the reconnaissance below.

## Recon findings

- `/home/artix/Projects/atlas-wm` is an empty SHA-256 git repo on `main` (no commits/remote).
- Installed: wlroots **0.20.3**, wayland-server/client 1.26.0, wayland-protocols,
  cairo 1.18.6, pango 1.59.0, xkbcommon 1.13.3, libinput, pixman, Xwayland, foot 1.29.0,
  grim, wayland-scanner, gcc/clang, make, pkg-config, git.
- Init system: systemd. Current session: mango on `wayland-0`.
- System update (pacman + kernel rebuild) was still running when work began.

## Things you need to do / know (not done by me)

1. **`wlr-protocols` XML files are missing** from this machine. Per your answer, nothing was
   downloaded. Installed XMLs on the machine are used (`xdg-shell`), and the missing pieces
   are worked around as described in `PLAN.md` section 3. If you install `wlr-protocols`
   later, layer-shell/foreign-toplevel/screencopy support for third-party clients can be
   added.
2. **`AGENTS.md` and `REPOS.md` were left untouched.** Polaris needs adding to
   `~/Projects/REPOS.md` (and optionally the project notes in `~/artix/AGENTS.md`):
   - Project: **Polaris** — local path `/home/artix/Projects/atlas-wm`,
     remote `git@github.com:Aariz-Kurotsuki/Polaris.git`,
     web `https://github.com/Aariz-Kurotsuki/Polaris`, SHA-256.
3. **Appearance sync for other ATLAS apps:** Polaris publishes `theme`, `font` and
   `ui_scale` in `~/.local/state/polaris/appearance.json`. Needed changes in other repos
   (not made by me): each ATLAS app should optionally read that file on start (and when it
   changes) and apply the values, falling back to its own defaults if the file is missing.

## What works

- Nothing yet.

## UNVERIFIED

- Everything except the recon above.

## How to run nested (once compositor works)

To be filled in when M1/M2 are verified. Planned command: run inside the current mango
session with `--nested` (Alt modifier), `WAYLAND_DISPLAY` pointing at mango's socket and
Polaris' own socket/runtime directory under `/tmp`.

## Escape if frozen

Press `Super+Shift+E` (or `Alt+Shift+E` when nested) to quit; from a TTY or another terminal
run `polaris-ctl quit` with the same `XDG_RUNTIME_DIR`, or `kill` the Polaris PID (never
mango's). `Ctrl+Alt+F1..F12` VT switching is kept working.

## Measured numbers

None yet.

## Questions for you

None — all eight questions were answered before you went to sleep.

## Commit/push log

- (pending)
