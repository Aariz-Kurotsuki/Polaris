# Polaris

Polaris is a from-scratch C99/Wayland window manager, bar, launcher, settings app and
lightweight service set for the ATLAS constellation. It is built to be fast, safe and light:
no Electron, no GTK in the core, small dependencies, and a plain-text configuration.

- `polaris` — the compositor/window manager (wlroots scene graph).
- `polaris-desktop` — `~/Desktop` icon layer (grid snap, drag, multi-select, rename, copy/paste, Trash with confirmation).
- `polaris-bar` — the bottom taskbar (start button, pinned apps, window tiles, tray, clock, show-desktop strip).
- `polaris-panel` — quick settings and calendar popup card opened from the taskbar.
- `polaris-launcher` — start menu (pinned grid, all apps, power footer) and type-to-find launcher.
- `polaris-settings` — settings window for appearance, display, input, keybinds, apps and system (live edits; `--print`, `--section NAME`).
- `polaris-clock` — clock and alarm app (default 05:00, loud alarm, `--alarm HH:MM[:SS]`, `--ring-now`, `--no-window`).
- `polaris-ctl` — command-line control and status client.

## Status

Milestones M0–M9, settings, services, clock and Round 2 Phases A–B (taskbar, quick
settings/calendar panel, start menu, desktop icons and right-click context menus) are
implemented and tested. See `PROGRESS.md` for the verified feature list,
`docs/benchmarks.md` for measurements and `MORNING.md` for open notes and unverified
hardware items.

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
  modifier and moves its own socket and IPC to `/tmp/polaris-nested-<uid>`; clients and
  `polaris-ctl` for that instance need `XDG_RUNTIME_DIR` pointing there).
- On a real session: run `polaris` from a TTY or display manager; it does not stop or change
  the running desktop.

- Test-only virtual input: with `POLARIS_VIRTUAL_INPUT=1` (headless tests only) Polaris
  exports the wlroots virtual-keyboard and virtual-pointer protocols, so a test client can
  inject real key combos and pointer moves/clicks/drags. Off by default.
  With `POLARIS_TEST_POWER_BLOCK=1` on the headless backend only, suspend/reboot/poweroff
  requests are logged instead of run with `systemctl`, so UI tests cannot touch the machine.

## Desktop and context menus

`polaris-desktop` is started automatically by the compositor and covers the work area below
windows. It shows the files and folders of `~/Desktop` in a grid:

- Double-click or Return opens an item (`.desktop` entries run their `Exec` line; folders and
  other files go through `xdg-open`).
- Drag an icon to move it; icons snap to the nearest free grid cell and their positions are
  saved in `$XDG_STATE_HOME/polaris/desktop-icons.tsv`. New items fill the first free cell
  without reshuffling existing icons.
- Click selects; drag on empty space draws a rubberband; Shift/Ctrl clicks extend the
  selection; type letters to jump to an icon. Ctrl+A selects all, Ctrl+C/X/V copy/cut/paste
  (folders recursively, with `(copy)` names), F2 renames, Delete moves to Trash, Shift+Delete
  deletes permanently; both destructive actions ask for confirmation first, Esc cancels.
- Right-click an icon for Open, Rename, Copy, Cut, Move to Trash and Delete Permanently…
  Right-click empty desktop space for New Folder, New File, Paste, Select All, Sort Icons,
  Open Terminal and Settings. Move to Trash follows the freedesktop Trash specification
  (`~/.local/share/Trash/{files,info}` with `.trashinfo`), including name collisions.

Right-click context menus also work across the rest of Polaris: taskbar empty space /
start button / show-desktop strip (Start Menu, Quick Settings, Calendar, Show Desktop,
Settings, Open Terminal), pinned app tiles (Open, Unpin from taskbar), running window tiles
(Focus/Restore & Focus, Minimize/Restore Window, Maximize/Restore Size, Fullscreen,
Float/Tile, Close), tray items (Quick Settings, Calendar, Clear Notifications, Settings),
the clock (Calendar, Quick Settings, Settings) and window title bars (the window actions).
Menus are drawn by the compositor above panels and closed with Esc, an outside click,
choosing an item, or Up/Down/Return keyboard navigation.

Default keys use `Super` (see `docs/keybinds.md`). Configuration lives in
`~/.config/polaris/config`, themes in `~/.config/polaris/themes/` (built-in `polestar`).

Run `polaris-settings` inside the session to change settings live: arrow keys select and
adjust, Enter edits text or captures a keybinding, Tab switches sections, Esc closes.
`polaris-settings --print` prints every setting and binding; `--section Keybinds` opens
a section directly. Changes are sent through the compositor's `set-config` IPC and
written to the config file; with no compositor running the file is written directly.

## Services

Small services live inside the compositor and are driven through `polaris-ctl`:

- **Notifications** — Polaris implements the standard session-bus service
  `org.freedesktop.Notifications` (GetCapabilities, GetServerInformation, Notify,
  CloseNotification, NotificationClosed), so any app or `notify-send` works too. If no
  session bus is available or another daemon already owns the name, Polaris quietly
  skips the service and IPC notifications still work. `Notify` and
  `polaris-ctl notify "Title" "Body"` (body optional) add to a memory queue of the last
  8 entries (app, title, body, urgency, timestamp); the bar shows `N  Title` in the accent
  colour, `state.json` includes the queue and `notifications_dnd`, and
  `polaris-ctl notifications [--json]` lists it; `notifications-clear` empties it. New
  notifications appear as up to three stacked cards at the top-right of the work area
  (urgent ones get the urgent accent), auto-dismiss after the sender's timeout (capped at
  60 s; 0 keeps them open), and left-clicking a card dismisses just that popup while its
  history entry stays. Dismissals/expiry emit `NotificationClosed` with the standard
  reason (1 expired, 2 dismissed, 3 closed via CloseNotification). Do not disturb
  (`notifications_dnd = on`, the Settings toggle, or `polaris-ctl set-config
  notifications_dnd on`) suppresses popups and hides open ones immediately.
- **Clipboard history** — the last 8 copied text selections are kept in memory only
  (never written to disk; `state.json` stores just `clipboard_count`), consecutive
  duplicates are ignored, and the history is discarded on exit. `polaris-ctl clipboard
  [--json]` lists entries, `clipboard-clear` empties them. A selection is captured when
  a focus-serialised Wayland client sets it; a source that exits after its content was
  read does not lose the entry.
- **Idle** — `idle_timeout = seconds` (0 = off). After that many seconds without input
  the compositor sets `"idle": true` in `state.json` (and `false` again on activity or
  when disabled with `idle_timeout = 0`).
- **Lid** — the lid switch is read through wlroots; `lid_action = ignore|suspend|lock`
  (default `ignore`). `suspend` runs `systemctl --no-ask-password suspend` on close;
  `lock` is accepted but the lock screen is disabled and logs that it is ignored.
- **Power** — `polaris-ctl power logout|suspend|reboot|poweroff --yes`. Without
  `--yes` the request is refused with a confirmation message. `logout` quits the
  compositor; the other actions run `systemctl --no-ask-password <action>` directly
  (no shell, no sudo).
- **Screenshots** — `Super+S` or `polaris-ctl screenshot [path]` captures the whole
  output. `Super+Shift+S` or `polaris-ctl screenshot-area [path]` dims the screen and lets
  you drag a rectangle; the selection is cropped at full resolution (a size badge and
  corner ticks show the area, Esc or right-click cancels, clicks smaller than 4x4 are
  ignored) and the normal desktop returns when saved. Without a path both commands write
  to `$XDG_PICTURES_DIR` if it exists, else `~/Pictures` if it exists, else `$HOME`,
  named `polaris-YYYYMMDD-HHMMSS.png`.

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
  bar height, panel/menu state, config values, idle, clipboard_count, notifications_dnd,
  notifications). Readable
  while Polaris is stopped.
- `~/.local/state/polaris/desktop-icons.tsv` — saved desktop icon grid cells. Optional; the
  desktop recreates it with defaults when missing or corrupt.
- `$XDG_RUNTIME_DIR/polaris/ipc.sock` — line-oriented control and event socket
  (`polaris-ctl status --json` is the easy hook; `polaris-ctl subscribe` gives live events).

- `~/.cache/polaris/clock.json` — `polaris-clock` time, alarm time, alarm_enabled and ringing. Optional.

One-line hook for other nodes: `polaris-ctl --json status` prints the same live state that
`~/.cache/polaris/state.json` holds. When Polaris is not running, `polaris --status [--json]`
and `polaris-ctl --status [--json]` print the cached state from `state.json` instead.

## Licence

MIT, Copyright 2026 Aariz-Kurotsuki.
