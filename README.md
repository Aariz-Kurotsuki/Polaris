# Polaris

Polaris is a from-scratch C99/Wayland window manager, bar, launcher, settings app and
lightweight service set for the ATLAS constellation. It is built to be fast, safe and light:
no Electron, no GTK in the core, small dependencies, and a plain-text configuration.

- `polaris` — the compositor/window manager (wlroots scene graph).
- `polaris-bar` — the top bar (start menu, pinned apps, window list, clock, status).
- `polaris-launcher` — application menu and type-to-find launcher.
- `polaris-settings` — settings window for appearance, display, input, keybinds, apps and system (live edits; `--print`, `--section NAME`).
- `polaris-clock` — clock and alarm app (default 05:00, loud alarm, `--alarm HH:MM[:SS]`, `--ring-now`, `--no-window`).
- `polaris-ctl` — command-line control and status client.

## Status

Early development. See `PROGRESS.md` for what is actually verified and `MORNING.md` for
open notes.

## Build

Dependencies (all from the distribution): wlroots 0.20, wayland-server, wayland-client,
wayland-protocols, xkbcommon, pixman, cairo, pango, wayland-scanner; `foot` for the default
terminal and `Xwayland` for X11 apps.

```sh
make            # builds the binaries in build/
make test       # builds and runs the unit tests
make asan       # sanitizer build in build-asan/
```

## Run

- Headless (for tests): `WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman ./build/polaris`
- Nested inside another Wayland session: `./build/polaris --nested` (uses `Alt` as the
  modifier and its own socket/runtime directory under `/tmp/polaris-nested`).
- On a real session: run `polaris` from a TTY or display manager; it does not stop or change
  the running desktop.

Default keys use `Super` (see `docs/keybinds.md`). Configuration lives in
`~/.config/polaris/config`, themes in `~/.config/polaris/themes/` (built-in `polestar`).

Run `polaris-settings` inside the session to change settings live: arrow keys select and
adjust, Enter edits text or captures a keybinding, Tab switches sections, Esc closes.
`polaris-settings --print` prints every setting and binding; `--section Keybinds` opens
a section directly. Changes are sent through the compositor's `set-config` IPC and
written to the config file; with no compositor running the file is written directly.

## Documentation

- [PLAN.md](PLAN.md) — the detailed build plan and approved additions.
- [docs/architecture.md](docs/architecture.md) — layers, processes, IPC and protocols.
- [docs/dependencies.md](docs/dependencies.md) — what Polaris links against.
- [docs/keybinds.md](docs/keybinds.md) — default key bindings and config keys.
- [docs/benchmarks.md](docs/benchmarks.md) — measured performance and memory numbers.
- [MORNING.md](MORNING.md) — status report, known gaps and things to do.

## Integration

Polaris publishes its state for the other ATLAS projects:

- `~/.local/state/polaris/appearance.json` — `theme`, `font` and `ui_scale` for apps that
  want to match Polaris. Optional: Polaris works normally if no one reads it.
- `~/.cache/polaris/state.json` — versioned live state (workspace, active window, windows,
  bar height, config values). Readable while Polaris is stopped.
- `$XDG_RUNTIME_DIR/polaris/ipc.sock` — line-oriented control and event socket
  (`polaris-ctl status --json` is the easy hook; `polaris-ctl subscribe` gives live events).

- `~/.cache/polaris/clock.json` — `polaris-clock` time, alarm time, alarm_enabled and ringing. Optional.

One-line hook for other nodes: `polaris-ctl --json status` prints the same live state that
`~/.cache/polaris/state.json` holds. When Polaris is not running, `polaris --status [--json]`
and `polaris-ctl --status [--json]` print the cached state from `state.json` instead.

## Licence

MIT, Copyright 2026 Aariz-Kurotsuki.
