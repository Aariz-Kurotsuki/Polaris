# Polaris

Polaris is a from-scratch C99/Wayland window manager, bar, launcher, settings app and
lightweight service set for the ATLAS constellation. It is built to be fast, safe and light:
no Electron, no GTK in the core, small dependencies, and a plain-text configuration.

- `polaris` — the compositor/window manager (wlroots scene graph).
- `polaris-desktop` — `~/Desktop` icon layer (grid snap, drag, multi-select, rename, copy/paste, Trash with confirmation).
- `polaris-bar` — the bottom taskbar (start button, pinned apps, window tiles, tray, clock, show-desktop strip).
- `polaris-panel` — quick settings and calendar popup card opened from the taskbar.
- `polaris-launcher` — start menu (pinned grid, all apps, power footer) and type-to-find launcher.

These Polaris-drawn desktop surfaces — taskbar, multi-monitor panels, Start menu, launcher,
Quick Settings and calendar panels, context menus, notification cards, OSD, display confirm
card, power screens, wallpaper picker and Settings — are collectively **Polaris Shell**
(not `$SHELL`). Its look is independent of the window/system theme and window glass:
**Settings → Appearance → Shell** has its own White/Black/Wallpaper base, palette, accent
colour, glass switch and strength, backdrop blur, opacity and background mode (`shell_theme`,
`shell_palette`, `shell_accent_color`, `shell_glass`, `shell_glass_strength`,
`shell_blur`, `shell_opacity`, `shell_background`); existing legacy taskbar/theme keys
migrate once while preserving the current look. With `shell_theme = wallpaper` the Shell
palette (and the lock screen palette when lock colours are not overridden) is derived from
the wallpaper, cached under `$XDG_CACHE_HOME/polaris/`, kept readable, and never taken
from the system theme; `shell_accent_color` still overrides the accent.
- `polaris-settings` — single-window settings for layout, appearance, wallpaper, taskbar, windows, display, mouse/keyboard, shortcuts, notifications, quick settings/OSD, apps, power/session and advanced system options (live edits, tabs, search, reset page; `--print`, `--section NAME`).
- `polaris-wallpaper` — wallpaper picker opened from Settings → Wallpaper & Desktop → Choose wallpaper… (built-in default, Mira library tiles, fit modes).
- `polaris-clock` — flip-clock (300 ms split-flap digits for changed digits only, optional seconds, honours `reduced_motion`), alarms, timer and stopwatch app, installed as the **Polaris Clock** launcher entry (alarms off by default; `--alarm HH:MM[:SS]`, `--timer SECONDS`, `--ring-now`, `--no-window`).
- `polaris-ctl` — command-line control and status client (windows, workspaces, config,
  notifications, clipboard, volume, brightness, screenshots, power, screen lock).

## Status

Milestones M0–M9, settings, services, clock and Round 2 Phases A–G are implemented and
tested: taskbar, quick settings/calendar panel, start menu, desktop icons and context
menus (A–B); area screenshot, D-Bus notifications with popups/DND, volume/brightness
media keys with OSD, clipboard, keyboard layouts, panel toggles, night light and default
apps (C); settings rebuild with themes/palettes and a compositor-owned Display Keep/Revert overlay (D);
blurred-wallpaper glass cards, rounded surfaces, shadows and short animations (E);
always-on wallpaper with a procedural built-in night sky, fit modes, a picker window and
read-only Mira (`atlas-bg`) library/live-state support (F); rebuilt clock with alarms
off by default, timer, stopwatch, saved state and desktop notifications (G). KDE-style
per-window rules (`window_rules`) match `app_id`/`title`/`role` globs and set
float/tile, maximize, no-titlebar, opacity/transparency, blur, workspace and initial geometry. Blur
can run live, cached against the wallpaper, or cached while dragging and live when still, with
optional frame-time logging (`blur_passes`, `blur_radius`, `blur_mode`, `frame_log`).
Optional extras — Alt+Tab preview cards, 3×3 workspace overview (`Super+Tab` / `Super+O`), snap layout
picker (`Super+P`), bar workspace switcher dots, hot corners, touchpad gestures, session
restore and a launcher calculator — load only when used, are individually switchable in
their Settings pages (Layout, Taskbar, Windows, Mouse & Keyboard, Shortcuts, Apps, Power & Session), and cost zero idle RAM/CPU while closed (measurements in
`docs/benchmarks.md`).
Session locking (`ext-session-lock-v1`, opt-in with `lock_enabled = on`) is handled by
one lightweight native client, `polaris-lock`: it covers every layer with the active
wallpaper/theme, a top-left brand mark, clock/date/tagline, compact SYSTEM/quote/SESSION
cards, optional custom cards (text, quote, notes, local image, clock, system stat,
countdown, manual weather note, notification count — up to 8) and a low-centred seal
with light animations (scroll, click or type to open the prompt, which blurs and
dims everything else), and verifies the password through
PAM (dedicated `polaris-lock` service when installed, else `login`) without storing it anywhere. It blocks shortcuts and mutating IPC while locked, allows only
the confirmed power actions, and stays locked even if the client dies (`Super+Shift+L` or
`polaris-ctl lock`; `gtklock -d`/`swaylock` are used only when `polaris-lock` is not
installed; `lock_enabled` defaults to `off`).
Process/D-Bus isolation and the user guide (`docs/user-guide.md`) are included; Phase
H is tracked in `NEXT_PLAN.md` / `PLAN.md`. See `PROGRESS.md` for
the verified feature list, `docs/benchmarks.md` for measurements and `MORNING.md` for open
notes and unverified hardware items.

## Build

Dependencies (all from the distribution): wlroots 0.20, wayland-server, wayland-client,
wayland-protocols, xkbcommon, pixman, cairo, pango, gdk-pixbuf-2.0 (wallpaper image
decoding), wayland-scanner; `foot` for the default terminal and `Xwayland` for X11 apps.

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
- As a login session: `make install` installs the binaries and `polaris-session` into
  `$(PREFIX)/bin` (default `/usr/local/bin`), a matching `polaris.desktop` into
  `$(PREFIX)/share/wayland-sessions` with absolute `Exec`/`TryExec` paths, and
  `polaris-portals.conf` into `$(PREFIX)/share/xdg-desktop-portal` so portal-aware apps
  use the ATEX file picker when ATEX is installed (falling back to gtk otherwise), and
  publishes the session environment to D-Bus activation so portal backends open on
  Polaris; `PREFIX`, `BINDIR`, `SESSIONDIR`, `PORTALCONFDIR` and `DESTDIR` are overridable, and
  `make uninstall` removes them. If your display manager only scans `/usr/share/wayland-sessions` (nwg-hello,
  greetd setups), install the entry there:
  `sudo make install PREFIX=/usr/local SESSIONDIR=/usr/share/wayland-sessions` (or
  `make install PREFIX=$HOME/.local` for a user-local copy). `polaris-session` exports
  `XDG_SESSION_TYPE=wayland`, `XDG_CURRENT_DESKTOP=Polaris`,
  `XDG_SESSION_DESKTOP`/`DESKTOP_SESSION=polaris`, puts its own directory in `PATH`
  so `polaris` and the `polaris-*` clients are found with a minimal display-manager
  `PATH`, checks `XDG_RUNTIME_DIR` (falling back to `/run/user/<uid>` with a warning
  if the mode is not 0700), and starts `dbus-run-session -- polaris` only when no
  session bus is already configured; `POLARIS_BIN` overrides the compositor path.

- Test-only virtual input: with `POLARIS_VIRTUAL_INPUT=1` (headless tests only) Polaris
  exports the wlroots virtual-keyboard and virtual-pointer protocols, so a test client can
  inject real key combos and pointer moves/clicks/drags. Off by default.
  With `POLARIS_TEST_POWER_BLOCK=1` on the headless backend only, suspend/reboot/poweroff
  requests are logged instead of run with `systemctl`, so UI tests cannot touch the machine.

## Coexistence and isolation

Polaris is designed to be a quiet neighbour in a multi-WM machine:

- **No background service** — notifications, clipboard history, idle/lid and the volume/
  brightness helpers live inside the `polaris` process and die with it. There are no
  systemd user units, timers, D-Bus activation `.service` files or always-on daemons
  installed by this repo; Polaris only runs when you start it. Its own clients
  (`polaris-bar`, `polaris-desktop`, panels, launcher) are children of the compositor and
  are stopped when it exits.
- **One Polaris per runtime directory** — a process-lifetime `flock` on
  `$XDG_RUNTIME_DIR/polaris/instance.lock` makes a second accidental launch refuse to
  start (leaving the running compositor's socket, state cache and clients untouched). The
  lock is released automatically by the kernel on exit or crash.
- **D-Bus only while running, never by force** — Polaris requests
  `org.freedesktop.Notifications` only while it is the running session shell, only if the
  name is free (no queueing, no replacement), and releases it on exit. If another desktop
  or notification daemon owns the name, Polaris quietly skips its D-Bus service and keeps
  working locally. Headless and nested runs never claim session-wide bus names unless
  explicitly opted in with `POLARIS_NOTIFICATIONS_BUS=1`.
- **Deterministic sandbox hooks** — tests use isolated `HOME`/`XDG_*` directories, a
  private D-Bus daemon when needed, fake `wpctl`/`pactl` scripts on `PATH`, a temporary
  `POLARIS_SYSFS` backlight tree and `POLARIS_TEST_POWER_BLOCK=1`; they never touch the
  host session bus, real audio, real backlight or power actions. Nested runs use the
  separate `/tmp/polaris-nested-<uid>` runtime directory and never modify another WM's
  configuration or process.

## Desktop and context menus

`polaris-desktop` is started automatically by the compositor and covers the work area below
windows. It shows the files and folders of `~/Desktop` in a grid:

- Double-click or Return opens an item (`.desktop` entries run their `Exec` line; other
  items use the configured `default_file_manager` / `default_browser` / `default_editor`
  when set, otherwise `xdg-open`).
- Drag an icon to move it; icons snap to the nearest free grid cell and their positions are
  saved in `$XDG_STATE_HOME/polaris/desktop-icons.tsv`. New items fill the first free cell
  without reshuffling existing icons. With `desktop_auto_arrange = on` (default) icons stay
  in sorted auto-arranged cells and drags snap back; set it `off` for free placement with
  saved positions. `desktop_icon_size` (24–128, default 48) sets the icon and grid cell
  size (96×104 cells at the default), and `desktop_icons = off` hides icons while keeping
  the empty-desktop context menu.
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
choosing an item, or Up/Down/Return keyboard navigation. In the Nova start menu,
right-clicking an application item (pinned tile, Recent row or All apps/search row) opens
an in-menu context menu with Open and Pin to taskbar (or Unpin from taskbar), and dragging
an application item onto the taskbar pins it and closes the menu.

Default keys use `Super` (see `docs/keybinds.md`). Configuration lives in
`~/.config/polaris/config`. Appearance has three window/desktop theme bases — **White**, **Black** and
**System (default)** (follows the desktop light/dark scheme) — and palette "pellets":
five built-in palettes (Default, Cobalt, Bloom, Ember, Moss) plus your own colour files in
`~/.config/polaris/themes/`. Pick them with the Appearance theme cards and palette tiles or the `theme`
and `palette` config keys — see [docs/user-guide.md](docs/user-guide.md#themes).
Polaris Shell has its own separate **Shell** tab with only **White** and **Black** bases
(never System), its own Shell palette and accent colour, so changing the window theme or
window glass never changes the taskbar, panels, menus, Settings or other Shell surfaces.

Run `polaris-settings` inside the session to change settings live. Everything is in one
window with a sidebar of thirteen pages (Layout; Appearance with Theme/Effects/Fonts &
icons/Shell tabs; Wallpaper & Desktop; Taskbar with General/Look/Items; Windows with
General/Tiling/Focus/Rules; Display; Mouse & Keyboard with Mouse/Touchpad/Keyboard;
Shortcuts; Notifications; Quick Settings & OSD; Apps; Power & Session; System), a `/`
search box and a Reset page button; large pages use tabs. Press `/`, type words such as
`night temp` or `default browser`, then Up/Down and Enter to jump straight to a setting.
Layout has one-click layout cards (Nova, Orbit, Custom) that rewrite the bar and window
options below them. Arrows select and adjust, Enter edits text or captures a keybinding,
clicking the left/right side of a row adjusts it, Tab switches pages and Esc closes. The
window is resizable and maximizable, scales its whole layout to fit any size (0.55–2.0)
and remembers its normal size across restarts. Changes are sent
through the compositor's `set-config` IPC and written to the config file (with no
compositor running the file is written directly). `polaris-settings --print` prints every
setting and binding; `--section Keybinds` opens Shortcuts directly (aliases: `Bar` =
Taskbar, `Input` = Mouse & Keyboard, `Personalization` = Appearance, `Services` = Quick
Settings & OSD, `System` = Power & Session). Appearance → Shell holds the independent
Polaris Shell look (White/Black base, Shell palette, accent colour, glass switch and
strength, backdrop blur, opacity and background mode); Appearance → Effects holds window
glass strength (0–100), animations, blur mode/passes/radius and Solid when fullscreen; the Start icon
(`app_icon`, or `app-icon.svg`/`app-icon.png` in `$XDG_CONFIG_HOME/polaris/appearance/`)
is under Appearance → Fonts & icons and window transparency (0–80%) under Windows →
General; Mouse & Keyboard covers pointer speed/acceleration, scroll factor and touchpad
tap-and-drag and disable-while-typing.

## Services

Small services live inside the compositor and are driven through `polaris-ctl`:

- **Notifications** — Polaris implements the standard session-bus service
  `org.freedesktop.Notifications` (GetCapabilities, GetServerInformation, Notify,
  CloseNotification, NotificationClosed), so any app or `notify-send` works too. The name
  is requested only while Polaris is running and free (never queued/replaced); if no
  session bus is available, another daemon owns the name, or Polaris runs headless/nested
  without `POLARIS_NOTIFICATIONS_BUS=1`, Polaris quietly skips the service and IPC
  notifications still work. `Notify` and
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
- **Volume and brightness** — when Polaris is running, the hardware media keys are
  intercepted by the compositor: `XF86AudioRaiseVolume`/`LowerVolume` step 5% through
  `wpctl` (PipeWire) with `pactl` fallback, `XF86AudioMute` toggles mute, and
  `XF86MonBrightnessUp`/`Down` step 5% using `/sys/class/backlight` and write via
  logind's `Session.SetBrightness` without root (falling back to a writable sysfs file).
  Volume, mute and brightness keys stay live while the session is locked (handled by
  the compositor with the OSD drawn above the lock screen, never forwarded into the
  password prompt). Rapid presses are coalesced through one background writer and advance the OSD
  immediately from the requested target, so feedback never sticks while a slow write is
  still in flight. Each change shows a small bottom-centre on-screen display card (208×48 × `ui_scale`):
  only the volume/brightness icon, a `%` number and a progress bar. The volume icon's
  wave count and the brightness sun's ray length follow the percentage (muted shows an X
  and `0%` with an empty bar). It auto-hides after 1.5 s and follows `ui_scale`. The same actions are available over IPC:
  `polaris-ctl volume up|down|mute|set <0-100>` and
  `polaris-ctl brightness up|down|set <0-100>`. Missing tools, missing backlight, a
  read-only file or a corrupt `max_brightness` are reported as a clean error and never
  crash the compositor. For tests, `POLARIS_SYSFS` points at a fake sysfs tree and fake
  `wpctl`/`pactl` scripts are placed first in `PATH`; real hardware is never touched.
  State JSON/text includes `volume_known`, `volume_pct`, `volume_muted`,
  `brightness_known`, `brightness_pct`, `osd_visible`, `osd_kind` and `osd_value`.
- **Clipboard history** — the last 8 copied text selections are kept in memory only
  (never written to disk; `state.json` stores just `clipboard_count`), consecutive
  duplicates are ignored, and the history is discarded on exit. `polaris-ctl clipboard
  [--json]` lists entries, `clipboard-clear` empties them. A selection is captured when
  a focus-serialised Wayland client sets it; a source that exits after its content was
  read does not lose the entry.
- **Keyboard layouts** — `keyboard_layout` accepts one xkb layout or up to four
  comma-separated (`us,de`, trimmed and lowercased). `Super+Space` (configurable action
  `keyboard-layout`) cycles layouts by rebuilding the keymap on every keyboard;
  `polaris-ctl keyboard-layout` queries, `next` advances, `set <index|name>` selects.
  State carries `keyboard_layout`, `keyboard_layout_index` (1-based),
  `keyboard_layout_count` and `keyboard_layouts`; reloads keep the active layout when
  still present and clamp otherwise.
- **Quick settings toggles** — the panel's Wi-Fi, Bluetooth and Power mode cards run
  `nmcli radio wifi on|off`, `bluetoothctl power on|off` and
  `powerprofilesctl set <profile>` (cycling available profiles). State is read when the
  panel opens, right after an action and at most every 30 s while it stays open, always
  in the C locale with hard timeouts, so no daemon or polling is added. Missing tools,
  no adapter or a failing command show `Unavailable` or an error message in the footer
  and never crash the panel; an enabled Wi-Fi card shows the connected SSID. An opt-in
  Clipboard quick action (`quicksettings_clipboard = on`, off by default) opens the
  docked clipboard history panel from Quick Settings with no extra daemon or polling.
- **Night light** — `night_light = off|on|auto` (default `off`), `night_light_temp`
  in Kelvin (1500–6500, default 3500) and `night_light_from` / `night_light_to`
  (`HH:MM` local time, defaults `19:00` / `07:00`; the window may wrap midnight and
  `from == to` never activates). Night light draws a warm translucent layer above the
  scene; `auto` arms one event-loop timer for the next window boundary (no polling),
  `on` forces it regardless of the clock and 6500 K is neutral. `polaris-ctl
  night-light` reports mode, active state, temperature and window;
  `night-light on|off|auto` and `night-light temp <1500-6500>` change and persist
  them. State adds `night_light`, `night_light_active`, `night_light_temp`,
  `night_light_from` and `night_light_to`. Screenshots and area captures hide the
  tint so pictures keep natural colours (`POLARIS_SCREENSHOT_TINT=1` keeps it for
  tests). The overlay lifts blacks slightly at the warmest settings; a true display
  colour transform can replace it in the look pass.
- **Default apps** — `default_browser`, `default_file_manager` and `default_editor`
  (command lines with optional arguments, empty by default) pick what `open-path`
  launches for web documents (`.html`, `.htm`, `.xhtml`, `.xht`), directories, and text
  files (common source/config/document extensions, well-known names such as `README` or
  `Makefile`, and a bounded 512-byte text sniff for unknown extensions and empty files).
  The path is appended as one argv element after splitting the command without a shell.
  Known media/binary types, missing files and anything unclassified still go to
  `xdg-open`; a configured program that is not on `PATH` logs a warning and falls back
  to `xdg-open` too. `set-config default_browser ""` clears a default.
- **Lock screen** — opt-in `ext-session-lock-v1` support, off unless
  `lock_enabled = on` (default `off`; the global is advertised only when Polaris starts
  with it on, and changing it later logs that it takes effect after a restart). Once
  locked, an opaque backdrop and the locker's per-output surfaces cover every layer,
  compositor shortcuts and menus are bypassed, pointer and keyboard input goes only to
  the locker, and `polaris-ctl` accepts only harmless probes plus the locker process's
  confirmed `power ... --yes` (from the lock screen's 15 s confirmation dialog) and
  `media prev|play|play-pause|next` commands (other
  commands answer `err session is locked`; screenshots are refused too). A second
  locker is rejected with `finished`. If the locker dies or is killed the session
  stays locked on a dark red backdrop until a replacement locker unlocks it.
  `Super+Shift+L` (action `lock`), `polaris-ctl lock`, idle expiry or
  `lid_action = lock` starts the native `polaris-lock` (falling back to
  `gtklock -d`/`swaylock` only when it is absent); a missing locker returns
  `cannot start locker` and a disabled one `screen lock is disabled`.
  `polaris-ctl status` reports `lock locked|unlocked|disabled`, and state JSON adds
  `lock_enabled` and `locked`. The lock screen layout, cards (including media),
  colours and indicators are edited on the **Lock Screen** Settings page and stored in
  `$XDG_CONFIG_HOME/polaris/lock-layout.json`. Unlocking restores the previous layer
  visibility, night light, focus and cursor.
- **Idle** — `idle_timeout = seconds` (0 = off) after which `"idle": true` is set in
  `state.json`; with `lock_enabled = on` the same timer locks the session first.
  `blank_timeout = seconds` blanks displays after idle time independently of locking
  (0 = 15 s after the lock engages, or never when locking is off).
  `suspend_timeout = seconds` (0 = off) suspends after idle time, locking first
  through the secure suspend path when locking is enabled. Any input resets the
  timers and wakes blanked displays.
- **Lid** — the lid switch is read through wlroots; `lid_action = ignore|suspend|lock`
  (default `ignore`). `suspend` requests suspend on close (locking first when locking
  is enabled); `lock` locks the session when `lock_enabled = on` and logs that the
  lock screen is disabled otherwise.
- **Power** — `polaris-ctl power logout|suspend|reboot|poweroff [--ask|--yes]`.
  `--ask` opens the centred compositor confirmation card (Confirm runs; Cancel,
  `Esc`, `Enter` or the 15 s timeout cancels). Panel, launcher and Settings power
  buttons send `--ask` once on a single click/`Enter`; `--yes` runs immediately and
  is reserved for scripts and the locked locker IPC. Without either flag the request is
  refused with a usage message. Automatic idle suspend runs directly without a prompt.
  `logout` quits the compositor; the other actions run
  `systemctl --no-ask-password <action>` directly (no shell, no sudo). Suspend from
  the menu, lid, `suspend_timeout` or IPC locks first when locking is enabled and
  cancels itself if the lock does not engage.
- **Media and tray** — the compositor bridges MPRIS players (natively, event-driven)
  for the bar media pill, Quick Settings media card, lock screen media card and
  `polaris-ctl media status|prev|play|play-pause|next`, and hosts a built-in
  StatusNotifierItem tray watcher for the bar chips (`polaris-ctl tray ...`), including
  right-click dbusmenu dropdowns and IconThemePath/pixmap icons cached locally. Album
  art comes from local `file://` covers only (bounded, cached as PNG under
  `$XDG_CACHE_HOME/polaris/media-art/`); remote URLs are never fetched.
- **Screenshots** — `Print` or `polaris-ctl screenshot [path]` captures the whole
  output. `Shift+Print` or `polaris-ctl screenshot-area [path]` dims the screen and lets
  you drag a rectangle; the selection is cropped at full resolution (a size badge and
  corner ticks show the area, Esc or right-click cancels, clicks smaller than 4x4 are
  ignored) and the normal desktop returns when saved. On success the screen flashes, the
  captured image shrinks into a preview on a "Screenshot saved" notification, and the file
  lands in `$XDG_PICTURES_DIR` if it exists, else `~/Pictures` if it exists, else
  `$HOME`, named `polaris-YYYYMMDD-HHMMSS.png`. Both screenshot commands are refused
  while the session is locked so the lock screen cannot be captured or leaked.

## Documentation

- [PLAN.md](PLAN.md) — the detailed build plan and approved additions.
- [docs/architecture.md](docs/architecture.md) — layers, processes, IPC and protocols.
- [docs/dependencies.md](docs/dependencies.md) — what Polaris links against.
- [docs/user-guide.md](docs/user-guide.md) — getting started, desktop, services, config,
  IPC and troubleshooting.
- [docs/keybinds.md](docs/keybinds.md) — default key bindings, media keys and config keys.
- [docs/benchmarks.md](docs/benchmarks.md) — measured performance and memory numbers.
- [MORNING.md](MORNING.md) — status report, known gaps and things to do.

## Integration

Polaris publishes its state for the other ATLAS projects:

- `~/.local/state/polaris/appearance.json` — effective `theme`, `palette`, `appearance`,
  `accent`, `colors`, `font` and `ui_scale` for apps that want to match Polaris (version 2,
  rewritten on every theme/palette/accent change; ATLAS-Terminal follows it live). Optional:
  Polaris works normally if no one reads it.
- `~/.cache/polaris/state.json` — versioned live state (workspace, active window, windows,
  bar height, panel/menu state, config values, idle, lock_enabled/locked,
  clipboard_count, keyboard layout fields, night_light fields, notifications_dnd,
  notifications, volume/brightness/OSD fields). Readable
  while Polaris is stopped.
- `~/.local/state/polaris/desktop-icons.tsv` — saved desktop icon grid cells. Optional; the
  desktop recreates it with defaults when missing or corrupt.
- `$XDG_RUNTIME_DIR/polaris/ipc.sock` — line-oriented control and event socket
  (`polaris-ctl status --json` is the easy hook; `polaris-ctl subscribe` gives live events).

- `~/.cache/polaris/clock.json` — `polaris-clock` version 2 state: time, alarms, ringing kind, timer and stopwatch. Optional.
- `~/.local/state/polaris/clock.state` — saved clock tab, alarm list and timer duration (0600). Optional.
- `~/.cache/polaris/frame-times.txt` — last two-second frame-timing snapshot (JSON, written when
  `frame_log` is on); `polaris-ctl frame-times [--json]` reads the same counters live.
- `~/.cache/polaris/status.json` — Polaris' node status for the constellation mesh
  (`node: "polaris"`, `contract: 1`, `version`, `present: true`, `pid`, `workspace`,
  `windows`, `active_app`, `active_title`, `theme`, `palette`, `wallpaper`, `bar`,
  `notifications_dnd`, `unread`, `updated`). Written atomically, removed on clean exit;
  absent or stale-pid files are ignored by readers.

Polaris also reads the other constellation nodes (atlas-terminal, atfind, atlas-bg,
atlas-sigil, atlas-edit, atlas-disk, atlas-monitor, atex) from their
`<cache>/<node>/status.json` files on demand — no polling, no daemon. Live peers appear as
`"mesh": [...]` in `state.json`/`status --json`, from `polaris-ctl mesh [--json]` and
`polaris-ctl status`, and in the bar (a three-dot glyph in modern style, `mesh N` in
classic style); clicking the indicator or the tray menu's **Constellation** section lists
`Label — summary` for up to six peers. Missing, corrupt, `present: false`, wrong-contract
or dead-pid status files are simply treated as absent.

One-line hook for other nodes: `polaris-ctl --json status` prints the same live state that
`~/.cache/polaris/state.json` holds. When Polaris is not running, `polaris --status [--json]`
and `polaris-ctl --status [--json]` print the cached state from `state.json` instead.

## Licence

MIT, Copyright 2026 Aariz-Kurotsuki.
