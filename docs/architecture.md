# Architecture

## Processes

| Process | Role | Rendering |
| --- | --- | --- |
| `polaris` | Wayland compositor, window manager, IPC hub, config/state owner | wlroots 0.20 scene graph |
| `polaris-bar` | Taskbar (start button, pinned apps, window buttons, tray, clock, show-desktop strip) | xdg-shell client, cairo + pango + wl_shm |
| `polaris-launcher` | Application menu and search launcher | xdg-shell client, cairo + pango + wl_shm |
| `polaris-panel` | Quick settings and calendar popup card (`--mode quicksettings|calendar`) | xdg-shell client, cairo + pango + wl_shm |
| `polaris-clip` | Clipboard history window (`Super+V`, started on demand) | xdg-shell client, cairo + pango + wl_shm |
| `polaris-desktop` | Desktop icon layer over the work area (auto-started by the compositor) | xdg-shell client, cairo + pango + wl_shm |
| `polaris-settings` | Settings window | xdg-shell client, cairo + pango + wl_shm |
| `polaris-wallpaper` | Wallpaper picker (built-in default, Mira library, fit chips; started on demand) | xdg-shell client, cairo + pango + wl_shm, gdk-pixbuf thumbnails |
| `polaris-lock` | Native session lock screen (`ext-session-lock-v1`, PAM in a worker; started on lock request) | wl_shm client, cairo + pango, software render |
| `polaris-ctl` | Command-line control client | none |

## Scene layers (bottom to top)

`background`, `bottom`, `desktop` (transparent desktop icon layer), `windows`, `top` (bar),
`fullscreen`, `overlay` (launcher, panel and the compositor context menu). Each is a
`wlr_scene_tree` child of the scene root. The optional night light overlay rect is
created after these trees; the `lock` tree is created after the night light, so while
engaged it is the topmost branch (above night light, OSD, menus and screenshot
feedback). The night-light tint and the screenshot flash are full-screen visual-only
rects drawn above the layers; `wm_toplevel_at()` temporarily disables both around
`wlr_scene_node_at()`, so neither can swallow pointer input or block focus.

## Protocols

The `wlr-protocols` 1.0 XMLs are vendored under `protocols/` with their copyright
headers kept: `wlr-foreign-toplevel-management-unstable-v1.xml`,
`wlr-screencopy-unstable-v1.xml` and `wlr-layer-shell-unstable-v1.xml` (plus
`xdg-shell.xml` from wayland-protocols). The compositor advertises the wlroots
globals for layer-shell (v4), foreign-toplevel-management, screencopy, xdg-output,
xdg-decoration, data-device and primary selection. `ext-session-lock-v1` (from
wayland-protocols staging) is advertised **only** when Polaris starts with
`lock_enabled = on`; the manager global is never created mid-session (a reload or
`set-config lock_enabled on` only logs that it takes effect after Polaris is restarted).
The compositor keeps the `ext-session-lock-v1` server, the locked-state IPC/keybind
boundary and the abandoned-lock dark red backdrop; `polaris-lock` is one native
`wl_shm`/`cairo`/`pango` client for all outputs that draws the lock UI (theme,
wallpaper, Polaris Shell style, widgets) and authenticates through PAM in a worker
thread. While locked, IPC is limited to harmless probes (`version`, `status`,
`blur-status`, `frame-times`, `confirm-status`, bare `keyboard-layout`/`night-light`,
`launcher-anchor`); clipboard, notifications, window lists, subscriptions and mesh/rect
dumps are denied. The confirmed `power <action> --yes` form is accepted only from the
locker process itself (matched against the lock client's `SO_PEERCRED` PID, captured
from the `ext-session-lock-v1` client). Seat grabs (pointer/keyboard/touch) are ended
on lock engage and any grab started while locked is cancelled immediately; compositor
key repeat is stopped on engage/unlock and synthetic repeats are only forwarded to the
lock surface. `gtklock -d`/`swaylock` remain fallbacks only when `polaris-lock` is not
on `PATH`. The lock client keeps a cached still layer per output (background, clock
stack, cards, prompt, popups); idle ticks repaint only the seal's ambient region
(vblank-aligned 30 fps, only while sealed with no popup; the `wl_surface.frame`
callback resyncs the next deadline and the timer skips missed periods) or the
`SYSTEM` card region when the 0.5 s stats sample changes, with damage limited to those
regions (a stats tick that lands on an ambient frame repaints both in one commit).
The main loop renders whenever a full-dirty or partial flag is set; a busy buffer
defers the frame to the release callback.
Popups, leaving focus and resize rebuild the full still layer and repaint the frame.
While the password prompt is open (no popup) the scene is blurred and dimmed (rendered
at 1/12 scale and upscaled bilinearly) and only the prompt and hint stay sharp. That
blurred backdrop is built once per focus session into the per-output cache (keyed only
by output size; the blur source is the already-downscaled backdrop) and reused frame
to frame, so reveal, typing, checking and retry frames repaint only the prompt region
and redraw the prompt card, hint and chevron (full-buffer blit only when the base is
first built or the output resizes); the seal animation, clock/date redraw, hover and
stats ticks pause while focused, and the prompt stays focused through the PAM
`Checking` phase. A vertical pointer-axis event in the seal phase opens the prompt
like a seal click.
`lock --print-layout W H` prints the computed geometry for tests and layout checks.
The persistent layout/card geometry and lock style come from
`~/.config/polaris/lock-layout.json` (`src/common/locklayout.c`, validated, atomic
0600 write, missing/corrupt/symlink falls back to defaults); the Settings **Lock
Screen** page edits it and saves on every change. Custom cards live in the same
file under `custom_cards` (types text, quote, notes, image, clock, stat, countdown,
weather, notifications; max 8; plain-text content sanitized on load; coordinates
normalized like the fixed cards; colour empty or #rrggbb; opacity/radius/font scale
clamped) and are drawn above the fixed cards by `draw_scene()` in
`src/lock/draw.c`. Image cards decode local files through
`pwall_load_image_bounded()` (max 640 px, 16 MiB, 4096 px side limit, decoded once
per path/mtime/size into a 4-slot cache; GIF = first frame only) and skip the decode
with a paused placeholder on low battery. While the prompt is focused or a
confirmation dialog is open, or while an output still holds a compositor buffer
(blanked screen), ambient animation frames are not scheduled. The
notifications card counts the entries in the cached `state.json` `notifications`
array at most once every 2 s; weather is manual text and never opens a network
connection. Notes custom cards have an inline editor: double-clicking one in the
sealed state loads its content into a bounded editing buffer with a caret and accent
border (`draw_note_editor()`, Pango caret placement); while editing, key events go to
the simple UTF-8 editor (insert, BackSpace/Delete, arrows, Home/End, Ctrl+U clear,
Enter newline, Ctrl+Enter save, Esc cancel) instead of the unlock prompt, and the
scroll/pointer handlers treat an outside click as save. Saving writes the whole
layout atomically through `locklayout_save()`; a failed save keeps the editor open
with a "Could not save note" hint. The locker reads the wallpaper, clock,
weather-free stats and active media card (from `media.state` below).

**MPRIS media (`src/compositor/media.c`)** — the compositor owns an sd-bus
connection on the session bus (event-loop fd, no polling; optional retry timer only
when the bus is absent/restarted) that watches `org.mpris.MediaPlayer2.*` names,
`PropertiesChanged` and `NameOwnerChanged`. It selects the best player (Playing beats
Paused; Stopped is hidden but still a Play target), bounds every string, and covers
only `http(s)`/`file` art URLs. Local `file://` art (empty or localhost host, absolute
percent-decoded path, no control bytes) is decoded in-process with strict limits: source
file <= 8 MiB, source dimensions <= 4096, longest side scaled to <= 512. The result is
written atomically as a 0600 PNG to
`$XDG_CACHE_HOME/polaris/media-art/art-<fnv64(path+mtime+size)>.png`; a valid existing
cache is reused, and older `art-*.png` files are pruned so only the current cover
remains. Remote URLs are never fetched: `art` keeps the URL, `art_file` stays empty.
Clients (bar/panel/lock) load only the cached PNG through cairo with regular-file,
4 MiB and 1024-px checks. The current title/artist/album/status plus `art_file` live
in memory and in the tiny `$XDG_CACHE_HOME/polaris/media.state` snapshot for the locker.
State changes call `server_notify_changed()` so the bar's `media` line updates once;
unchanged metadata causes no redraw or polling. `media status` returns the JSON
snapshot; `media prev|play|play-pause|next` calls the player over MPRIS (no shell).
Headless/nested runs skip the bus unless `POLARIS_TEST_MEDIA=1`.

**StatusNotifierItem tray (`src/compositor/tray.c`)** — the compositor also owns a
second session-bus connection and, when the name is available, serves
`org.kde.StatusNotifierWatcher` plus a host with `RegisterStatusNotifierItem`,
`RegisteredStatusNotifierItems`, `IsStatusNotifierHostRegistered` and the registered/
unregistered signals. Registered items are queried with `GetAll` for bounded properties
(id, title, status, icon name, IconThemePath, IconPixmap, menu path, attention flag),
watched for `NewIcon`/`NewStatus`/`NewTitle`/`PropertiesChanged`, and exposed as the
tray JSON array. Icons resolve from `IconThemePath` first (colon-separated absolute
roots, bounded directory walk rejecting `..`), then `IconPixmap` candidates up to
256x256 (network-order ARGB32 converted to premultiplied cairo ARGB32 and cached
atomically as hash-named PNGs under `$XDG_CACHE_HOME/polaris/tray-icons/`; stale files
are unlinked when the icon changes or the item disappears); the chosen path is published
as `icon_file` and the bar falls back to `icon` through the shared icon cache.
The bar draws SNI chips (with an overflow chip past the visible slots) and the media
pill. Left click sends `tray activate <service>`; right click sends
`tray popup <service>`, which calls `AboutToShow` then `GetLayout` asynchronously and
opens a dbusmenu overlay; with no menu path, an empty root or any failure it falls back
to `tray context <service>`. The layout is parsed once into a bounded cache (96 nodes,
depth 4, labels up to 152 bytes) that drops hidden entries; the overlay shows one page
at a time (18 entries plus `+N more`, separators and disabled entries skipped by the
keyboard, toggle checkmarks, submenu chevrons entered with click/Right and left with
Esc/Left), and a leaf click sends `tray menu <service> <item-id>` (dbusmenu `Event`).
The older `tray activate|context|menu <service> [item-id]` IPC paths remain available.
When no session bus exists the tray stays empty and quiet.
`xdg-decoration` sets `toplevel->csd`, which hides Polaris's title bar buffer
(title offset 0) so CSD browsers/header-bar apps show a single header. An explicit
SERVER_SIDE request always keeps the Polaris title bar; an explicit CLIENT_SIDE request
gets CLIENT_SIDE. Clients that never bind `xdg-decoration` (GTK3 header-bar apps such
as Lyra/Orion) are recognised automatically when their attached surface is larger than
the window geometry they declared — the CSD shadow/decorations margin — and are switched
to CSD on that commit; clients that bind decoration but leave the mode unset are decided
the same way and re-checked on commits, with the mode only re-sent when it changes.
Plain clients with no margin and no CSD request keep the Polaris title bar.
X11 toplevels map `_MOTIF_WM_HINTS` decorations onto the same `csd` flag:
`WLR_XWAYLAND_SURFACE_DECORATIONS_NO_TITLE` hides the Polaris title bar, and
dynamic `set_decorations` changes toggle it at runtime.
Interactive edge resizing grabs the outer 8 px border band of floating windows; the top
band stays active across the Polaris title bar except over the title-bar buttons, so
windows with a compositor title bar can still be resized from above. While the pointer
is on a resize band the compositor's resize cursor overrides any cursor surface the
focused client has set, and the client's cursor is restored when the pointer leaves.
Client-initiated move/resize requests are handled through `wm_begin_interactive`. Normal windows (xdg-shell and
XWayland, excluding the bar, launcher and override-redirect surfaces) get a
`wlr_foreign_toplevel_handle_v1` whose title, app_id, output, maximized/minimized/
activated/fullscreen state stay in sync; taskbars can request activate, minimize,
maximize, fullscreen and close. Polaris' own IPC remains for window list, focus,
spawn and screenshot control.

## Own clients

The bar, launcher, settings and other Polaris helper windows are regular xdg-shell
clients using reserved app_ids:

- `polaris-bar`: placed by the compositor at the bottom (default) or top of every output,
  full width, with height `bar_height * ui_scale`. Its pointer input is limited to the
  bar strip so the transparent tooltip strip above it stays click-through. Its area is
  excluded from the tiling work area.
- `polaris-desktop`: app_id `polaris-desktop`, transparent ARGB surface sized to the work
  area and reparented to the `desktop` layer below all windows; borderless, never focused at
  startup, excluded from tiling, Alt+Tab, the window list and show-desktop.
- `polaris-panel`: borderless card opened from the bar bell (notifications), the
  dedicated Quick Settings button/tray/clock or the context menu, placed at the
  bottom/top right of the work area on layer overlay, excluded from tiling, Alt+Tab and
  the window list. It maps immediately; external probes run on the first loop pass.
- `polaris-launcher`: centred overlay, sized by the compositor in proportion to the output,
  focused while open; `Esc` closes it.
- `polaris-clip`: docked panel (`420x480` before `ui_scale`) sharing the panel slot with
  Quick Settings: `is_clip` + `is_panel`, overlay layer, `panel_geometry()` anchored
  bottom-right above the bar, no titlebar, excluded from tiling/Alt+Tab/window lists, closed
  by outside click, `Esc`, `ctl panel close` or `clipboard-toggle` with focus returned
  through `panel_prev_focus`. Opened by the `clipboard` binding (`Super+V`), the opt-in
  Quick Settings Clipboard button, `clipboard-show` or the bar button (`clipboard-toggle`);
  all paths share `server_clipboard_open()`, which focuses an existing open clipboard panel
  (or a just-launched pending one) instead of opening a second copy and replaces any other
  open panel. `src/clip/main.c` polls
  the IPC socket while open (no polling when closed), draws the newest-first list from
  `clipboard-view` and copies a row through `clipboard-set` before exiting; **Clear all**
  sends `clipboard-clear` and refreshes in place.
- `polaris-wallpaper`: ordinary floating window (820x560 before `ui_scale`, centred,
  reserved app_id, `is_picker` floating/never tiled) opened by Settings → Choose
  wallpaper… or `polaris-ctl wallpaper-picker`; single instance, drawn as a glass card
  with fit chips and a 3-column tile grid; see "Wallpaper and Mira (Phase F)".
- `polaris-settings`: ordinary floating window (760×560 logical before configured
  `ui_scale`) drawn as one window: sidebar, `/` search box, Normal/Advanced mode switch,
  tabs inside large pages and a **Reset page** button. `struct spage pages[PG_COUNT]`
  defines thirteen pages: Layout; Appearance (Theme, Effects, Fonts & icons); Wallpaper &
  Desktop; Taskbar (General, Look, Items); Windows (General, Tiling, Focus, Rules);
  Display; Mouse & Keyboard (Mouse, Touchpad, Keyboard); Shortcuts; Notifications; Quick
  Settings & OSD; Apps; Power & Session; System (Advanced only). Rows come from per-page
  tables (`K_FLOAT`, `K_INT`, `K_BOOL`, `K_ENUM`, `K_TEXT`, `K_KEYBIND`, `K_POWER`,
  `K_IPC`, `K_APP`, `K_COLOR`); each row names its tab (`row_tab_of`) and carries an
  `advanced` flag. `collect_visible_rows()` filters by current tab and mode. Numeric
  rows draw a draggable slider plus a number box (click it to type an exact value);
  `K_COLOR` (Accent colour) opens a modal picker with a saturation/value square, hue
  strip, preview/hex readout and **Apply** / **Use palette** buttons. Picker changes
  apply live; Apply/Enter keeps the colour and closes, Use palette clears
  `accent_color`. The picker is laid out top-down with a fixed bottom padding, and its
  buttons shrink and scale their label text to stay inside the rounded border even in
  narrow windows.

  `reset_current_page()` restores every key in the page's table (all its tabs,
  including hidden Advanced rows) to `pconfig_defaults()` through `apply_value()`,
  skipping power/IPC rows; `output_scale` on Display still uses the staged path. Search
  AND-matches whitespace words against the page name, row label and description
  (lowercased) across every row visible in the current mode, including all tabs, into at
  most 48 results; Enter jumps to the page, switches to the row's tab and selects it.
  Edits are applied live through `set-config` (or written to the config file when the
  compositor is not running); footer messages use the row label, not the config key.
  Keybinding rows capture the next key press; power rows send `power <action> --ask`
  once on `Enter`/click to open the compositor confirmation card. Theme
  lookup is config-driven: `ptheme_load_config` resolves the base (`theme` =
  `system|white|black`) then the palette (`palette` = `default`, built-in
  `cobalt`/`bloom`/`ember`/`moss`/`deepblack`/`deepred`, or a file in `~/.config/polaris/themes/`).
  Appearance → Theme draws fixed-size theme cards (168×92 logical) and palette tiles
  (152×36) that wrap onto new rows in narrow windows using cached per-card Y arrays;
  clicking calls `apply_value("theme"|"palette", ...)`, reloads `ptheme_load_config` and
  recolours Settings immediately. Layout draws 188×104 preset cards (Nova, Orbit,
  Custom) with the same wrap and hit-test scheme. Up/Down/Left/Right and the mouse wheel
  still drive the row table.

  Fit-to-window scaling: `ui_scale(st)` is `min(win_w/760, win_h/560)` clamped to
  0.55–2.0 once the window has a size (the configured `ui_scale`, clamped 0.75–2.0,
  sizes the preferred window), so the whole layout grows on large or maximized windows
  and shrinks on small ones instead of letting content run under the footer.
  `draw_settings()` records `win_w`/`win_h` before calling it, and hit tests read the
  same stored values. Sidebar item height is clamped so all 13 entries fit, and the
  page body between header and footer is clipped with cairo, so no row or card can draw
  over the footer strip even below the floor. The window asks for a 418×308 minimum
  through `pui_app_set_min_size()`; the normal (non-maximized, non-fullscreen) content
  size is saved debounced to `settings.window` and loaded as the preferred size at
  startup. `polaris-clock` uses the same scheme (`clock_scale()`, 264×259 minimum,
  `clock.window`). At map time the compositor now treats the client's initial buffer /
  xdg window geometry as content size and adds the server-side title bar
  (`have_client_size` passed to `cascade_geom()`, and the `is_settings` branch), so a
  restored preferred size is exact instead of drifting by the title bar height each
  restart; other geometry paths still pass an already-outer box.

  Display scaling (`output_scale`) on the Display page uses a staged model instead of
  immediate `set-config`: `apply_value` writes into a local copy of the config and the
  banner (`draw_display_banner`, height 60 at the top of the page, rows shifted below
  it) shows pending state; struct fields `display_backup`, `display_dirty`,
  `display_armed`, `display_remote`, `display_deadline_ms`, `display_remaining` and
  cached button rects drive it. Pending **Apply** (or Enter) sends
  `confirm-display 15000 <key> <value> ...` to the compositor, which snapshots the old
  values, writes the new config, reloads and owns the 15-second countdown. Settings
  mirrors the session by polling `confirm-status` in its main loop; **Keep** sends
  `confirm-keep`, **Revert** (or Esc) sends `confirm-revert` and reloads the config file,
  and if the compositor times out the settings app syncs `result = reverted`. When an
  older compositor rejects `confirm-display` (or no compositor is running), Settings
  falls back to the local `set-config` + local countdown path. `.closed` (xdg close),
  SIGTERM/SIGINT/SIGHUP and cleanup after the loop all revert an unconfirmed session.
  Other rows (including `xwayland` on System and `modifier` on Shortcuts, which now live
  on other pages) keep immediate `set-config`.

  `src/compositor/confirm.c` implements the compositor-owned prompt: it draws a modal
  centred card on the overlay scene tree in a physical-pixel CPU buffer mapped to an
  integer logical destination, keeping constant physical size (fit-clamped to the work
  area) at every output scale from 0.5 to 4.0 with crisp cairo/pango text. The card is a
  dense flat fill (0.94 opacity, Shell theme tint) with no SceneFX blur node, so a power
  or display confirmation stays readable over any window or wallpaper and never blurs the
  desktop behind it regardless of `shell_glass`/`shell_blur`; only the shadow and card
  buffer are raised. `confirm-display <timeout_ms> <key> <value> ...` accepts only
  `output_scale`, `xwayland` and `modifier`; it merges into an active session while
  keeping the original backup values. While active the prompt is modal: it closes the
  menu/launcher/panel, cancels an area screenshot or interactive grab, clears pointer and
  keyboard focus, swallows pointer buttons, motion, axis and keys (Enter keeps, Esc
  reverts), and restores focus on dismissal. Revert/timeout writes the backup values
  back and reloads; `confirm-status` reports
  `confirm active <0|1> remaining <s> result <kept|reverted|none>`, and `state.json`
  carries the same `confirm` object. Its timer schedules to whole-second boundaries so
  the countdown redraws only once per second. The same card handles power actions:
  `power <action> --ask` calls `power_confirm_start()` with mode `power` (title
  `"<Label>?"`, subtitle `"Cancelling in %d s unless you confirm"`, **Cancel Esc** /
  **Confirm**), refuses if a display confirmation is already active, and otherwise
  replaces any active power prompt. For power prompts `Enter` and `Esc` both cancel;
  timeout also cancels without touching config. **Confirm** sets result `confirmed`,
  restores focus and runs logout (`server_request_quit()`) or
  `services_run_power()`; result values are `confirmed`/`cancelled` for power and
  `kept`/`reverted` for display. JSON `confirm` adds `mode` (`display`|`power`) and
  `action`; the status line format is unchanged. Automatic idle suspend calls
  `services_run_power()` directly and never opens a prompt.

Third-party layer-shell, foreign-toplevel-management, screencopy and xdg-output clients
can use the standard protocols directly. Polaris' own IPC still provides window list,
focus and screenshot functionality for its own clients.

## Launcher

`polaris-launcher [--menu|--apps]` (default `--apps`):

- Geometry is owned by the compositor: `round(620 * ui_scale) x round(400 * ui_scale)`
  for `--apps` and `round(620 * ui_scale) x round(480 * ui_scale)` for `--menu`, with
  `ui_scale` clamped to 0.75..2.0, clamped to the primary output minus 20 px, minimum
  200x120 and centred on the primary output. The **Nova** start-menu style
  (`start_menu_style = auto|nova|orbit`, default `nova`; `auto` = Nova when the bar is
  at the bottom, else Orbit) is `round(640 * ui_scale) x round(440 * ui_scale)` and is
  anchored to the bar's actual start button: after each draw the bar sends its
  `HIT_START` rectangle (surface-local logical px) over IPC `launcher-anchor x y w h`
  (or `clear` when hidden); the compositor stores it per bar slot (matched by the
  socket peer pid), maps it to output coordinates with `wm_toplevel_box()`, and
  `wm_bar_start_rect()` exposes it to `launcher_geometry()`. For top/bottom bars Nova is
  horizontally centred over that button and sits above a bottom bar / below a top bar;
  for left/right bars it is vertically centred on the button and placed between the bar
  and the opposite screen edge. The final x/y are clamped inside the work area so the
  menu never spills past a screen edge. When no anchor has been reported (start button
  hidden or bar not yet drawn) it falls back to the bar-edge corner. Anchor changes
  while open call `wm_update_launcher()`; text `status` reports
  `bar-start x y w h` or `bar-start none`. `start_menu_is_nova()`
  in `wm.c` and `start_menu_nova()` in the launcher implement the same rule. Launcher
  geometry follows output, bar and `ui_scale` changes, including while open; on configure
  the client reloads config/theme so its padding and fonts scale with the window. The
  compositor records the launcher mode (`launcher_menu`) when it starts the client.
- Loads the same config/theme and scans XDG `.desktop` entries. Rows show a letter badge,
  the application name and a dim desktop id; Up/Down/PageUp/PageDown/Home/End move the
  selection, the wheel scrolls, Enter or a left click on a row launches it, BackSpace
  edits the query and Esc closes the window. A scrollbar appears when there are more
  results than fit; the footer shows `selected / total`, or an error.
- Start menu (`--menu`) layout: **Orbit** has a search field at the top, a "Pinned"
  section with a 5-column tile grid (up to 10 pins, each drawing a letter badge + name;
  hover highlights, click launches), an "All apps" header and the scrollable application
  list, a status strip (hints/counter, or a red confirmation prompt), and a bottom Power
  footer with four buttons: Log out, Suspend, Reboot, Power off. **Nova** adds a
  calculator strip, a left "Pinned (N)" grid (4 columns, up to 12 visible), a right
  column with "Recent" (up to 4 ids loaded from `recent_load()` and filtered to
  installed entries) above the scrollable "All apps" list, and a footer with a user chip
  (avatar initial + `$USER`/`getpwuid`, launches Settings) beside the same four power
  buttons and status strip. The compositor records every successful desktop launch in
  `recent_touch()` from the spawned child before exec into
  `$XDG_STATE_HOME/polaris/recent-apps` (most recent first, de-duplicated, max 12,
  atomic write); `tests/test_state.c` covers load/touch/order/cap. Typing filters the list and hides the
  Pinned/All apps sections. In Nova, right-clicking a pinned tile, Recent row or result
  row opens an in-window context menu (Open, Pin/Unpin from taskbar) drawn by the launcher
  and clamped to its window; it is hit-tested before any underlying item, closed by Esc or
  an outside click, and applies pin/unpin over IPC `pin`/`unpin` followed by
  `fetch_pins()`. A left press on a Nova app item arms a compositor-mediated drag
  (`drag-arm <desktop-id>`); `src/compositor/pindrag.c` tracks the pointer, and past an
  8 px `ui_scale` threshold forwards no motion and draws a cursor-following ghost pill plus
  an accent taskbar highlight on `layer_overlay` (lazy nodes, disabled while idle). A
  release over the taskbar validates the entry, adds a pin (max 32), saves
  `pinned`, notifies state and closes the launcher; a release elsewhere cancels and closes
  it; a press released below the threshold is forwarded as a plain click that launches the
  app. Launcher unmap/destroy cancels the armed drag; failures raise a `Taskbar`
  notification. A single click on a power button sends `power <action> --ask` over IPC
  and closes the menu on `ok`; the compositor then shows the centred power confirmation
  card. `Esc` closes the menu. On headless tests `POLARIS_TEST_POWER_BLOCK=1` logs the
  dispatch instead of running systemctl.
- Launching sends `spawn-desktop <id>` over IPC and closes the launcher on `ok`
  (the compositor runs the entry via fork/exec without a shell).

## Extras (switcher, overview, snap picker, hot corners, gestures, session restore)

`src/compositor/extras.{c,h}` implements the optional step-9 helpers in one module,
embedded as `struct polaris_extras extras` inside `polaris_server`. Each helper has a
boolean config key (`src/common/config.{c,h}`, all default `on`) and a switch on its
logical Settings page (Taskbar → Items for workspace dots, Windows → Tiling for the snap
picker, Windows → Focus for Alt+Tab previews and overview, Shortcuts → Hot corners,
Mouse & Keyboard → Touchpad for gestures, Power & Session → Restore session, Apps →
Launcher calculator); disabling one makes its entry point return immediately and
removes its keybinding/bar widget, with no background work attached.

- **On-demand rendering.** `extras_open_*` switches on an overlay mode and paints the
  whole output through cairo/pango into a temporary CPU `wlr_buffer` (`ex_soft_create`)
  placed on `s->layer_overlay`. Only Alt+Tab additionally captures the workspace with
  `wlr_scene_output_build_state` (night-light overlay temporarily hidden; texture read
  fallback when the buffer is not CPU-accessible) into `ex->shot`, one ARGB copy.
  `extras_close` frees the screenshot pixels, destroys the scene buffer and calls
  `malloc_trim(0)` on glibc so freed pages are returned to the OS; no persistent
  overlays, timers or polling exist. Card rectangles, snap zones and overview tiles are
  plain arrays in the server struct.
- **Input.** `input.c` opens preview cards on the `switch-windows` chord (default
  `Alt+Tab`) when `alt_tab_previews` is on, steps with Tab/Shift+Tab, cancels on Esc,
  commits on Enter, click or modifier release (`keyboard_modifiers`), and routes pointer
  motion/click to card and zone hit tests.
  Pointer motion also checks the hot corners (`hot_corners`): top-left opens the
  overview and top-right opens the launcher, latched until the pointer moves about 56 px
  away. Touchpad swipe begin/update/end events on pointer devices drive
  `touchpad_gestures` (horizontal = workspace switch, upward = overview) when the
  config key is on. The `overview` and `snap-picker` keybind actions (defaults
  `Super+Tab` (also `Super+O`) and `p`) toggle their overlays.
- **Window operations.** Overview and Alt+Tab focus switches reuse `wm_focus` /
  workspace switching helpers; snap zones call `wm_toplevel_snap` with the existing
  halves/quarters constants. The bar gains the `workspaces` arrangement token
  (`TOK_WORKSPACES`/`HIT_WORKSPACES`): nine dots that send `workspace <n>` over IPC and
  disappear when `workspace_switcher` is off. The `clipboard` token (`TOK_CLIP`/`HIT_CLIP`) draws the bundled clipboard glyph and sends `clipboard-toggle` on left click to open or close the docked clipboard panel; older arrangements missing it get it inserted before the clock in the right zone. The default `bar_arrangement` centers
  them. `polaris-launcher` parses `+ - * / % ^` and parentheses into a `= result` strip
  when `launcher_calculator` is on; Enter copies the result to the clipboard through the
  existing wl-clipboard helper and closes the launcher.
- **Session restore.** With `session_restore` on, map/unmap events keep the session file
  in sync by atomically (temp file + rename) writing one tab-separated line per eligible
  window (`workspace, app_id, floating, maximized, x, y, w, h`) to
  `polaris_state_dir()/session`. Saves are reconstructable state: they use
  `write_file_atomic_nosync` (no `fsync`, so a busy disk cannot stall the compositor event
  loop on a move or workspace switch) and compare the serialized body against the last
  written copy in `extras.session_cache`, skipping the write when only the workspace
  view changed. When `session_restore` is turned off the cache is dropped so re-enabling
  writes the current windows. On startup `extras_session_restore` spawns those apps
  and matches their newly mapped windows to the pending entries to reapply workspace and
  geometry. `extras_fini` saves the final list and then sets `session_sealed` before
  client teardown so unmap hooks during shutdown cannot overwrite the saved file with an
  empty one; `session_restore = off` skips both saving and reopening.
- **IPC.** `polaris-ctl extras [status|alt-tab|alt-tab-reverse|overview|overview-close|
  snap-picker|snap-close|close]` drives the overlays and prints
  `extras <mode> selected <n> hover <n>` or `extras closed`.

Measured idle cost of all eight extras while closed is zero (no PSS/RSS delta, 0 CPU
ticks over 2 s); overlay open/close costs and the flat residual are in
`docs/benchmarks.md`.

## IPC

Socket: `$XDG_RUNTIME_DIR/polaris/ipc.sock` inside a `0700` directory, socket mode `0600`.
One request per line (max 64 KiB), one response per line:

```
ok [payload...]
err <message>
```

Commands: `version`, `status`, `windows`, `focus <id>`, `close <id>`, `spawn <cmd...>`,
`panel [quicksettings|notifications|calendar|close]`, `showdesktop [on|off|toggle]`,
`open-path <path>` (default-app routing, see Desktop), `terminal`,
`menu-pin <desktop-id>`, `menu-window <id>`, `menu-taskbar`, `menu-tray`, `menu-clock`,
`menu-close`,
`pin-order <desktop-id>...`,
`spawn-desktop <desktop-id>`, `snap <id> left|right|top|bottom|tl|tr|bl|br`, `maximize <id>`,
`fullscreen <id>`, `minimize <id>`, `restore <id>`, `float <id>`, `tile <id>`,
`move <id> <x> <y>`, `resize <id> <w> <h>`, `workspace <1-9>`,
`movetoworkspace <id> <1-9>`, `tiling [on|off]`, `focusdir left|right|up|down`,
`swapdir left|right|up|down`, `switch [prev]`, `launcher [open|close|menu|toggle]`,
`pin <desktop-id>`, `unpin <desktop-id>`, `pinned`, `drag-arm <desktop-id>`,
`drag-cancel`, `launcher-anchor <x> <y> <w> <h>|clear` (bar only), `lock`, `reload`, `quit`,
`screenshot [path]`, `screenshot-area [path]`,
`confirm-display <timeout_ms> <key> <value> ...`, `confirm-keep`, `confirm-revert`,
`confirm-status`, `set-config <key> <value>`, `subscribe`,
`notify <title>[<TAB>body]`, `notifications [--json]`, `notifications-clear`,
`notifications-dismiss <id>`, `notifications-dnd` (replies `on`/`off`),
`clipboard [--json]`, `clipboard-clear`, `clipboard-show` (open/focus docked clipboard panel),
`clipboard-toggle` (open the docked clipboard panel or close it),
`keyboard-layout [next|set <index|name>]`,
`power <action> [--ask|--yes]`, `media [status|prev|play|play-pause|next]`,
`tray [list|activate <service>|context <service>|popup <service>|menu <service> [item-id]]`.

With `subscribe`, the server pushes a full snapshot whenever windows/workspaces/focus change:

```
pinned <id> <id> ...
workspace <current> <tiling 0|1>
window <id> <workspace> <flags> <app_id> <title>
active <id|-1>
notif <count> [latest title]
mesh ...
media {"active":...}
tray [{"id":...,...}]
end
```

`flags` is a comma list of `tiled`, `floating`, `minimized`, `maximized`, `fullscreen`,
`active`. Titles have tabs and newlines replaced by spaces.

While a session lock is active, the dispatcher allows only harmless probes (`version`,
`status`, `--json status`, `blur-status`, `frame-times`, `confirm-status`, bare
`keyboard-layout`/`night-light` and the bar's `launcher-anchor` report) plus, only when
the IPC peer PID matches the active locker PID, confirmed
`power <suspend|reboot|poweroff|logout> --yes` and
`media prev|play|play-pause|next`. Everything else — including `windows`, `pinned`,
`notifications`, `clipboard`, `subscribe`, `mesh`, `tray`, `media status`, `lock`,
`set-config`, `reload`, `focus`, workspace/window mutations and
`screenshot`/`screenshot-area` — is rejected with `err session is locked`. JSON status
adds `lock_enabled` and `locked`; text `status` adds `lock locked|unlocked|disabled`.

## Bar status

`polaris-bar` refreshes its right-side status every 5 s and redraws only when a value
changes:

- volume: `wpctl get-volume @DEFAULT_AUDIO_SINK@` (`vol 42%`, `vol muted`), falling
  back to `pactl get-sink-volume`/`get-sink-mute`; each helper runs with a 300 ms total
  deadline and without a shell. If neither tool works the item is hidden.
- network: interfaces in `/sys/class/net` (except `lo`) with operstate `up` or
  `unknown`; `wifi` (with quality from `/proc/net/wireless` when available), `eth`,
  or `net down` when interfaces exist but none is up; hidden if the directory is absent.
- battery: first `Battery` in `/sys/class/power_supply` with an integer capacity
  0..100; adds `+` while `Charging`; hidden if no battery is readable.
- clock: local `HH:MM`, updated on the minute boundary.

For tests, the sysfs root can be overridden with `POLARIS_SYSFS` (default `/sys`).

## Taskbar, panel and start menu (Phase B)

`polaris-bar` is a bottom taskbar by default (`bar_height = 45`, `bar_position = bottom|top|left|right`,
`bar_alignment = center|left|right`, `bar_length_mode = fill|fit|custom`,
`shell_background = default|opaque|translucent`, `bar_extra_edges = top,...`). The
independent Shell look keys (`shell_theme`, `shell_palette`, `shell_accent_color`,
`shell_glass`, `shell_glass_strength`, `shell_blur`, `shell_opacity`, `shell_background`)
feed the shared **Polaris Shell** style resolver (`shell_theme = wallpaper` resolves
through `ptheme_load_wallpaper_config()` in `src/common/theme.c`: a deterministic sample
of the decoded wallpaper picks a dark or light base, foregrounds are adjusted to
WCAG-style contrast (primary ≥ 7:1, dim ≥ 4.5:1, accent ≥ 3.2:1), the dominant vivid hue
is the accent unless `shell_accent_color` overrides it, and the result is cached at
`$XDG_CACHE_HOME/polaris/wallpaper-theme-<fnv64>.theme` keyed by cache version, path,
mtime, size and accent override. The compositor seeds the cache from every decoded
wallpaper so non-PNG files work too; `polaris-lock` derives from its loaded background
and still applies Lock Screen colour/accent overrides last. The system theme is never
consulted). These keys drive the shared **Polaris Shell** style resolver
(`src/common/shellstyle.h/.c`), so the bar,
multi-monitor panels, Start menu, launcher, Quick Settings/calendar panels, context menus,
notification cards, OSD, display confirm card, power screens, wallpaper picker and Settings
share one look that never follows the window/system theme or window glass. Polaris Shell
means Polaris's own desktop UI, never `$SHELL`. The resolver reads only the `shell_*`
keys; `pconfig_load()` migrates each missing `shell_*` key once from the legacy
`theme`/`palette`/`accent_color`/`glass`/`bar_blur`/`glass_strength`/`bar_opacity`/`bar_background`
keys of an existing config (freezing `theme = system` through `ptheme_system_base()`) and
persists the migrated values with `pconfig_write_key()`, preserving the previous look and
leaving the legacy keys untouched for the window/desktop look. Extra-edge
bars are separate `polaris-bar` processes (`POLARIS_BAR_OUTPUT=<output>|<edge>`,
app_id `polaris-bar:<output>|<edge>`); the compositor reserves each present edge:

- Taskbar Settings is the **Taskbar** page of `polaris-settings`: right-click taskbar →
  **Taskbar Settings…** (`menu.c` `ACT_TASKBAR_SETTINGS`) calls
  `server_spawn_settings_section(s, "Taskbar")`, and the legacy `panel taskbarsettings`
  / `panel taskbar` IPC does the same. There is no separate panel mode or window. The
  page changes `bar_visibility`, `bar_length_mode`, `bar_extra_edges` and the other bar
  keys via `set-config`; fit-content reuses the bar's zone measurement in
  `bar_geom_init()`, the shared Polaris Shell look controls live under **Appearance →
  Shell** (resolved by `pshell_style_resolve_config()` and only changing the
  pill/strip/shell-surface fill, icons and text untouched), and extra edges spawn/drop live in
  `server_sync_bars()` (crash-restart encodes the slot edge):

**Accent and on-accent ink (`src/common/theme.c`).** `theme.accent` is the single
  accent for Shell controls. `apply_accent_override()` re-derives `theme.selection`
  as a tint of the override accent over `theme.bg`, and `ptheme_ink_on()` returns the
  WCAG-contrast winner (near black or white) for text/icons drawn on accent fills.
  With `shell_theme = wallpaper` the derived light/dark base keeps taskbar icons
  readable over both bright and dark wallpapers.

**Taskbar visibility (`bar_visibility`, `src/compositor/wm.c`).** `always` is the
  default and the only mode for which `server_work_area()` (in `output.c`) reserves
  the bar edge. `autohide`, `dodge` and `below` overlay the window work area, so hiding
  never resizes or reflows windows. Overlay placement uses `server_overlay_area()`,
  which shares the same bar-edge calculation but always reserves each present bar edge
  regardless of mode: the Nova launcher, Quick Settings/calendar panels, notifications,
  OSD, context menus, the display confirm card and desktop icons therefore stay clear
  of the taskbar in every mode, while normal windows still use `server_work_area()`. A hidden bar's frame tree is disabled; `autohide` and `dodge` slide
  it toward its edge with `vis_offset` in up to ten timer steps when `animations = on`
  (instantly otherwise). Auto-hide is event-driven by pointer motion
  (`wm_bar_autohide_motion`): a `3 * ui_scale` strip along the bar's screen edge reveals
  it, and it stays while the pointer is on the bar, in the strip, or a bar menu/popup is
  open (`wm_menu_is_open()`, `bar_vis_popups` via `wm_bar_popup_delta()`); leaving starts
  the `bar_hide_delay_ms` timer. Dodge (`wm_bar_visibility_changed`) recomputes overlap
  with mapped normal windows on the same output and workspace on window events, hides
  after the delay when overlapped, and returns when clear. `below` reparents every bar
  to `layer_desktop` so normal windows cover it while the `fullscreen` layer still sits
  above; switching back to any other mode reparents bars to `layer_top`. One settle
  timer drives delays and the short slide; there is no polling. `bar_vis_update_timer()`
  re-arms that timer from the current slide state and the soonest pending
  `vis_deadline_ms` whenever a deadline or target changes (not only when visibility
  flips), so delayed dodge/auto-hide hides fire reliably. Legacy
  `bar_autohide` is synced with `bar_visibility == autohide` in both directions.

- left-to-right in the strip: aligned app cluster, flexible space, tray items
  (`bat 88%`, `eth`/`wifi`/`net down`, `vol 42%`, hidden when unavailable; clicked opens
  quick settings), StatusNotifierItem chips (icons from IconThemePath/IconPixmap with
  the icon theme as fallback, first `BAR_SNI_VISIBLE` plus an overflow chip that opens
  the tray menu; left click `activate`, right click opens the dbusmenu dropdown and
  falls back to `context`) and the media pill (note glyph, ellipsized
  title/artist, play-pause state; clicking toggles play/pause), a dedicated **Quick
  Settings** sliders button (`quick` token,
  appended to the right zone when loading older saved arrangements), the always-visible
  **notification bell** with a red dot when unread notifications exist, clock (`HH:MM`,
  clicked opens the calendar), and a slim show-desktop strip at the far right edge.
  Bell clicks open `panel notifications`; Quick Settings/tray clicks open
  `panel quicksettings`.
- The app cluster holds the start button (2x2 accent tiles; launches `launcher menu`) followed
  by pinned apps (left click launches, middle click also launches, right click unpins) and
  then unpinned windows of the current workspace (active pill, dim running dash; left or
  right click focuses, or minimizes when already focused; middle click closes). Pins can be
  dragged with the pointer to reorder (`pin-order`); an accent insertion bar previews the drop.
  After drawing, the bar reports the live `HIT_START` rectangle via `launcher-anchor` so the
  Nova menu opens centred over the real start button and clamps to the screen border.
- App buttons draw the app's real icon from the installed freedesktop icon theme (looked up
  by the desktop entry's `Icon=`, then the `.desktop` basename, then the client `app_id`;
  `POLARIS_ICON_THEME` overrides the theme). PNGs are loaded and SVGs rasterised at the
  button's device-pixel size by the per-process cache in `src/ui/icons.c`; a letter badge
  tile is the fallback when no icon exists, so the taskbar never depends on an icon theme.
  Minimised or other-workspace buttons are painted at 55% opacity. Tooltips still show names.
- Shell glyphs (tray/status icons, notification bell, Quick Settings sliders, panel toggles,
  desktop entries, Settings search and the launcher's fallback marks) come from the bundled
  MIT-licensed **Iconoir** set in `assets/icons/iconoir/` (rounded 1.5px stroke, rendered
  as monochrome alpha masks and tinted at paint time; see `assets/icons/README.md`). The
  launcher's pinned tiles, Recent rows and result rows draw real application icons from the
  installed icon theme through the same cache, keeping the letter badge fallback.
- Hovering an item shows a pill tooltip in a transparent strip above/below the bar (window
  title, or `Name — Title` for an active pin). The extra strip has no pointer input.
- Config/theme changes are picked up live (mtime poll every 2 s).

`polaris-panel --mode quicksettings|notifications|calendar` is a borderless popup card
placed at the bottom-right (or top-right for a top bar) of the work area on the overlay
layer:

- Quick settings (380x490 * ui_scale; 540 with `quicksettings_clipboard = on`): header with date/time, three live tiles (Volume
  from IPC status first then wpctl/pactl, Network from sysfs, Battery from sysfs —
  refreshed every 5 s), real **Volume** and **Brightness** slider tracks (click or drag;
  volume IPC set / brightness IPC set, or sysfs fallback; drag updates are throttled to
  50 ms with a pending flush so a drag does not flood IPC), three toggle cards (Wi-Fi via
  `nmcli radio wifi` / `nmcli -t -f ACTIVE,SSID dev wifi`, Bluetooth via
  `bluetoothctl show`, Power mode via `powerprofilesctl list` with a `get` fallback,
  cycling the listed profiles), quick buttons Show desktop, Calendar, Settings (plus an
  opt-in Clipboard button when `quicksettings_clipboard = on`, which turns the quick actions
  into a 2×2 grid and adds 50 logical px to the panel height), and four
  power buttons (Log out, Suspend, Reboot, Power off) that send
  `power <action> --ask` on a single click and close the panel on `ok` (the compositor
  shows the centred confirmation card; `Esc` closes).
- Notifications (mode `notifications`, own pref size/title): cards grouped by app with
  count headers for up to `P_MAX_NOTIF` (8) stored entries, each card has a dismiss ×
  button (IPC `notifications-dismiss <id>`), plus Clear all (`notifications-clear`) and a
  Do not disturb toggle (`notifications-dnd` / `set-config notifications_dnd on|off`).
  Panel dismiss removes the stored history entry; popup click still hides only the popup.
- Startup order: the panel creates and maps its xdg window first, pumps
  `pui_app_iterate` until `pui_app_configured` (up to 20×5 ms plus one 1 ms pass), and
  only then runs `refresh_status` / `refresh_toggles`; external probes therefore never
  delay the panel appearing. Clicks arriving during probes queue and apply afterwards.
- Polling: notification/DND refresh every 1500 ms while the notifications panel is open,
  status every 5 s, toggle cards once on open and every 30 s only in quick-settings mode
  (calendar and notifications spawn no toggle probes). Each call goes through
  `pui_run_capture` (parent PID = `getpid()`, env `LC_ALL=C`, no shell, 1.5–3 s timeout);
  the parsers tolerate missing tools, empty output, ANSI escapes from `bluetoothctl` and
  terse-mode escaping in SSIDs. Active cards get an accent border and tinted background;
  icons (Wi-Fi arcs, Bluetooth rune, power gauge) are drawn with cairo, so no icon library
  or theme is needed.
- Calendar: month title + live `HH:MM`, `<` / Today / `>` navigation, Monday-first 6-week
  grid with today highlighted, and footer buttons to switch to Quick settings or open Settings.
- `panel quicksettings`, `panel notifications` and `panel calendar` toggle closed when
  the same mode is already open and replace another mode; clicking outside the panel
  (except the bar) closes it and focus returns to the previously focused window.

IPC additions: `panel [quicksettings|notifications|calendar|close]`,
`notifications-dismiss <id>`, `notifications-dnd`, `showdesktop [on|off|toggle]`,
`pin-order <id>...` (must list every pinned id exactly once). `showdesktop on` hides all
normal windows of the current workspace (state `showdesktop`); spawning/focusing a window
brings windows back. Status/JSON expose `bar.position`, `bar.alignment`, `panel_open`,
`panel_mode`, `showdesktop` and `pinned`.

`focus <id>` restores a minimized window before focusing it. `set-config` rejects unknown
keys or invalid values with `unknown config key or invalid value`.

## Desktop icons and context menus (Phase B3)

- `polaris-desktop` renders `~/Desktop` (or `$XDG_DESKTOP_DIR`) as icons on a 96x104 logical
  grid scaled by `ui_scale`, sorted folders-first then case-insensitive name. It loads/saves
  cell positions in `$XDG_STATE_HOME/polaris/desktop-icons.tsv`; on reload it merges the
  previous positions with the saved map so existing icons keep their cells and new items
  take the first free cell. A directory watch (inotify) plus periodic rescan refreshes the
  view; an inline rename updates the entry before reload so the renamed icon stays put.
- Interaction: single click + double click (<480 ms) opens; drag moves and snaps to the
  nearest free grid cell; rubberband, Shift/Ctrl click selection; type-ahead; Ctrl+A/C/X/V,
  F2, Delete, Shift+Delete, Return, Esc. Copy/paste duplicates files and folders recursively
  with ` (copy)` names. Opening sends `open-path <path>` to the compositor: `.desktop` files
  are parsed and run via fork/exec (Terminal=true wraps the configured terminal with `-e`).
  Other items are classified by `src/common/apps.c` — directory, browser document,
  editor text (extension/name tables plus a bounded 512-byte text sniff for unknown
  names, never for known media/binary extensions) or other — and routed to
  `default_file_manager`, `default_browser`, `default_editor` when configured; a command
  line is split without a shell and the path appended as its own argv element. Unset or
  unavailable programs fall back to `xdg-open` (with a warning for a missing program).
  Trash implements the freedesktop Trash specification
  (`.trashinfo` with `Path`/`DeletionDate`, collision-safe names, cross-filesystem move);
  delete and permanent delete open an in-surface confirmation dialog; results show in a
  toast. The desktop right-click menu is drawn in the desktop surface.
- Compositor context menu (`src/compositor/menu.c`) is a cairo/pango buffer on the overlay
  layer, raised to the top, positioned at the cursor and clamped to the primary work area.
  Opening one closes the launcher and panel and clears pointer focus. While open it consumes
  pointer motion/buttons and Up/Down/Return/Esc keys. Builders: `menu-pin` (Open, Unpin from
  taskbar), `menu-window` (Focus/Restore & Focus, Minimize/Restore Window, Maximize/Restore
  Size, Fullscreen, Float/Tile, Close), title-bar right-click (same without Focus),
  `menu-taskbar` (Start Menu, Quick Settings, Calendar, Show Desktop/Restore Windows,
  Settings, Open Terminal), `menu-tray` (Quick Settings, Calendar, Clear Notifications,
  Settings) and `menu-clock` (Calendar, Quick Settings, Settings). The bar's right-click
  sends these IPC commands; status exposes `menu open|closed` and JSON `menu_open`.

## Services

`src/compositor/services.c` holds the lightweight in-compositor services; none of them
block the event loop.

- **Notifications**: a ring of the last 8 entries (`app`, `title[128]`, `body[256]`, id,
  urgency 0/1/2, timestamp, popup/deadline) in memory. They are serialised into
  `state.json` (`"notifications":[{id,timestamp,title,body,app,urgency}]` plus
  `notifications_dnd`), listed by `notifications [--json]`, cleared by
  `notifications-clear`, removed individually by `notifications-dismiss <id>`, and
  summarised in the subscribe snapshot as `notif <count> <latest title>`. The bar always
  draws a bell icon before the status items, with a red dot while `notif_count > 0`.
  See the notification popups/D-Bus/panel section below for the service and overlay.
- **Clipboard history**: the seat's `set_selection` signal is observed after the accepted
  `selection_source` is installed; this catches Wayland copies (validated through
  `request_set_selection`, so only a focused client can set it) and Xwayland copies, which
  call `wlr_seat_set_selection()` directly from XWM. The accepted text source is read
  asynchronously through a pipe with a 1 s deadline, bounded to 4096 bytes, and stored in a
  ring of the last 8 strings (memory only, consecutive duplicates skipped). The source owns
  the write end of the pipe (Xwayland may write asynchronously), so the compositor does not
  close it after `wlr_data_source_send()`. The ring is cleared on exit and never written to
  disk; `state.json` carries only `clipboard_count`. If the source exits, its already-read
  entry stays. `clipboard-view` prints newest-first `<index>\t<length>\t<preview>` lines
  (preview: whitespace collapsed, control bytes dropped, UTF-8-safe 160-byte cap).
  `clipboard-set <index>` moves the chosen entry to newest and installs it as the seat
  selection through a compositor-owned `wlr_data_source` (`struct polaris_clip_source`)
  that writes the text and closes the pipe, so the selection outlives the original client;
  selected entries are not re-captured.
- **Idle**: `idle_timeout` (seconds, 0 = off) arms a timer; on expiry `idle` becomes true
  in state and `state.json`. When the lock screen is enabled (`lock_enabled = on`) it
  first requests a lock (`session_lock_request()`). An explicit positive `blank_timeout` (seconds,
  0 = never) arms an independent `blank_timer` off `idle_last_ms` that blanks
  outputs even while unlocked; 0 never blanks, locked or not. A separate
  `auto_suspend_timer` (`suspend_timeout`, seconds, 0 = off) runs off the same
  `idle_last_ms` clock; on expiry it logs, restarts the idle window and calls
  `services_run_power("suspend")`, so it uses the same lock-first, wait-up-to-4-s
  secure suspend path as the power menu. Pointer/keyboard activity resets both timers,
  wakes blanked outputs (`services_screen_wake()`) and clears idle. Reloading config
  re-arms or disarms both timers, and shutdown removes them.
- **Lid switch**: `WLR_INPUT_DEVICE_SWITCH` devices are tracked; `WLR_SWITCH_TYPE_LID` in
  the closed state runs `lid_action`: `ignore` (default) nothing, `suspend` runs
  `systemctl --no-ask-password suspend`, `lock` calls `session_lock_request()` (spawns
  the locker when `lock_enabled = on`, otherwise logs that the lock screen is disabled).
- **Power**: `power <logout|suspend|reboot|poweroff> [--ask|--yes]`. `--ask` opens the
  compositor confirmation card (see `confirm.c` above); `--yes` runs immediately and
  is the form accepted from the locker process; neither flag returns a usage error.
  `logout` quits the compositor, the others fork/exec
  `systemctl --no-ask-password <action>` without a shell or sudo. Suspend is secure:
  when locking is enabled and the session is unlocked, `services_run_power()` first
  starts the locker and only runs `systemctl suspend` once the lock is active; it polls
  in 250 ms steps for up to 4 s and cancels suspend with a log error if the lock does
  not engage. `POLARIS_TEST_POWER_BLOCK=1` (headless only) still logs instead of
  running `systemctl` before this path.
- **Screenshot default path**: without an explicit path, `screenshot` and `screenshot-area`
  write to `$HOME/Pictures/Screenshots`, creating missing directories recursively
  (`ensure_dir_p`). If that cannot be created it falls back to `$HOME/Pictures`, then
  `$HOME` (or `/tmp` without `HOME`). The file is `polaris-YYYYMMDD-HHMMSS.png`; on a
  name collision `-1`, `-2`, ... is appended (up to 1000 tries).

## Area screenshot (Phase C)

`screenshot-area [path]` (default key `Shift+Print`, action `screenshot-area`) starts a
modal selection on the overlay layer: `src/compositor/area.c` draws a dimmed buffer with
the selected rectangle punched clear, accent border/corner ticks and a live `W × H` badge.
While active, pointer motion/buttons and all keys are intercepted before normal dispatch
(`input.c`); left press+drag+release selects, right click or Esc cancels, and selections
smaller than 4x4 logical pixels are dropped. On release the overlay node is disabled and
the output scene is rendered once through `wlr_scene_output_build_state`; the selected
region (clipped to the output and mapped through output scale) is cropped via cairo and
written to PNG. Starting area select closes the compositor menu, launcher and panel and
clears pointer focus.

## Night light (Phase C)

`src/compositor/nightlight.c` implements the optional warm overlay.
`nightlight_init()` (from `main.c` after the scene layers and background rect exist)
creates the topmost `wlr_scene_rect` and the timer, then applies the config;
`nightlight_apply()` runs from `server_reload()`, the timer callback and after IPC
changes. `nightlight_update_geometry()` is called from `server_update_bg()` so the
rect follows the output layout box (position and size in layout coordinates, like
`bg_rect`). Colour is an approximate blackbody fit (`kelvin_rgb`) with alpha
`0.30 * (6500 - K) / 5000` and premultiplied RGB; 6500 K has alpha 0. `on` forces
the overlay, `off` disables it, and `auto` evaluates the local-time window with
`pconfig_night_active()` (same-day or midnight-wrapping; `from == to` never active)
and arms one `wl_event_loop_add_timer` for the next boundary computed by
`pconfig_night_next_change()` — no polling loop. `pconfig_parse_time()` validates and
normalises `HH:MM` in the config layer, which is unit-tested in `tests/test_config.c`.
IPC `night-light [on|off|auto|temp <1500-6500>]` writes the config key and calls
`server_reload()`; `night-light` without arguments prints
`night-light <mode> <active|inactive> <temp>K from <from> to <to>`. State JSON adds
`night_light`, `night_light_active`, `night_light_temp`, `night_light_from` and
`night_light_to`. `ipc_screenshot()` and `area_capture()` hide the rect around
`wlr_scene_output_build_state()` so captures are untinted and restore it afterwards;
`POLARIS_SCREENSHOT_TINT=1` skips hiding for tests. Limitation: as an alpha overlay it
slightly lifts blacks at warm temperatures and does not tint the hardware cursor;
wlroots output colour transforms (which headless/pixman may lack) remain a candidate
for the look pass.

## Session lock (`lock.c`)

`src/compositor/lock.c` implements opt-in `ext-session-lock-v1` support. `lock_init()`
(called from `main.c` after the night light and `layer_lock` tree exist) creates the
manager only when `lock_enabled` is on at startup, adds the `new_lock` listener and
builds a disabled black `lock.bg` scene rect inside the topmost `layer_lock` tree;
`lock_fini()` removes the manager. `server_reload()` never creates the manager: it logs
once that `lock_enabled = %s takes effect after Polaris is restarted`.

- **Engaging** — `server_lock_request()` spawns the native `polaris-lock` (next to the
  other Polaris binaries / on `PATH`), falling back to `gtklock -d` and then `swaylock`
  without `-d` only when `polaris-lock` is not found; the executable is pre-checked and
  checked after fork; failure returns `cannot start locker`. The real
  lock starts when a client binds the manager and issues `lock`. `lock_engage()` closes
  compositor menus/popups, cancels area selection, screenshot feedback and drag-pin,
  clears consumed/Super state, hides `layer_bg`..`layer_overlay` and the night light
  rect, raises and enables `layer_lock` (black backdrop), clears focus and resets the
  cursor. Input dispatch checks `session_lock_active()` before anything else: pointer
  motion/buttons/axis and keyboard keys go only to lock surfaces, never to bindings,
  menus, OSD or the Super tap. Default cursor is `left_ptr` unless the lock client sets
  a cursor; `wm_focus()` refuses to move focus while locked.
- **Surfaces** — each lock surface from the protocol is attached to a per-output scene
  subsurface tree positioned at the output box; configure is sent with
  `wlr_output_effective_resolution()` and re-sent when geometry changes
  (`server_update_bg()` → `lock_update_outputs()`); removed outputs detach their lock
  surface. `lock.bg` covers the layout box behind the surfaces.
- **Lifecycle** — a second lock attempt while one is active is rejected with
  `finished`. `unlock` removes the surface/lock and restores the saved layer enabled
  states, night light, focus and cursor; the `destroy` handler while locked is treated
  as an abandoned lock: the compositor stays locked, lock surfaces are removed, the
  backdrop turns dark red `(0.22, 0.03, 0.03)` and only a fresh locker (a new
  `new_lock`/`lock` client) can take over and unlock. Disconnecting a rejected second
  locker never affects the active one.
- **IPC** — `lock` calls `server_lock_request()`; `ipc_allowed_while_locked()` gates the
  dispatcher and `ipc_screenshot()`/`area_capture()` refuse while locked; status JSON
  gains `lock_enabled`/`locked` and text status gains `lock ...`.
- **Settings/ctl** — Settings → Power & Session has a `Lock screen` toggle (`lock_enabled`),
  an `Idle`/lock-after timeout, lock card toggles and quote; Settings → Lock Screen is a
  layout editor (drag/resize cards on the snap grid, visibility toggles, style colors,
  opacity, radius, font scale, media/caps/stats switches, Save/Undo/Reset, saved
  atomically to `~/.config/polaris/lock-layout.json`); Shortcuts has a `Lock screen` row
  (action `lock`, default `Shift+L`); `S_MAX_BINDS` is 23; `polaris-ctl` lists `lock` in
  usage. The locked IPC allow-list and locker-PID check are in `ipc.c`; the PAM service
  resolver (`lock_pam_service_resolve` in `src/lock/auth.c`) picks `polaris-lock` when
  that service file exists in the PAM config dir and otherwise `login`; the sample is
  `contrib/polaris-lock.pam`; low-battery animation pause requires a
  real battery, not charging, no AC and <=15% (`lock_stats_low_battery()`).
- **Tests** — `scripts/locktest.c` (probe + minimal locker using the installed
  `ext-session-lock-v1` XML: `get_lock_surface` per bound output after `locked`, solid
  colour buffers, pointer event log, SIGUSR1 unlock) and `scripts/test-lock.sh`
  (headless, isolated HOME/XDG, timeout): disabled manager absent/status/refusal/no
  spawn; reload with `lock_enabled on` warns without enabling; enabled manager/status;
  native `polaris-lock` preference and `gtklock`/`swaylock` fallback only when it is
  absent; lock surface coverage pixel;
  second locker rejected with `finished`; read-only IPC allowed and mutations/`lock`/
  screenshots rejected while locked; pointer routed to lock surface; unlock restores
  desktop and IPC; locker SIGKILL stays locked with dark red backdrop (56,8,8) and IPC
  still denied; replacement locker takes over and unlocks; missing locker error.

## Crash recovery and bad input

- **Bar restart limit**: if `polaris-bar` exits unexpectedly while Polaris is running,
  it is restarted at most 5 times in a rolling 60 s window. If it crashes again after the
  limit, the compositor waits 60 s (`bar_retry_ms`; headless tests may override it with
  `POLARIS_TEST_BAR_RETRY_MS`) before resetting the counter and retrying, so a broken
  bar cannot spin the CPU and a fixed bar recovers without restarting the session. A
  failed fork/exec also arms the retry timer.
- **Launcher/settings**: if the launcher dies or is killed while open, its toplevel unmap
  clears `launcher_open` and focus returns to the workspace's top window; it is started
  again on demand. Settings is started on demand and its pid is reaped safely.
- **Bad config fallback**: on startup and every reload, config is reset to built-in
  defaults before parsing, so an unreadable/missing/oversized/garbage file can never leave
  half-applied state. Invalid values keep the default (and log a warning); lines longer
  than 1 KiB and unknown keys are ignored. Theme loading never fails: `theme` accepts
  only `system`/`white`/`black` (legacy `polestar` -> `system`, other values logged and
  ignored), `palette` tokens are `[A-Za-z0-9_-]` lowercased and capped at 31 chars.
  `ptheme_load_config` resolves the dark base via `ptheme_config_dark` (white -> light,
  black -> dark, system -> `ptheme_system_base()`), applies `default` as the base copy,
  then built-in palettes (light/dark sets), then a theme file
  `themes/<palette>`, else falls back to the base. `ptheme_system_base()` checks
  `POLARIS_SYSTEM_APPEARANCE`, then the state hint `$XDG_STATE_HOME/polaris/system-appearance`
  (written by the compositor's one-shot portal read, `src/compositor/systemtheme.c`,
  300 ms cap, no polling), else Black. A bad colour line logs a warning and keeps the
  default for that slot, so no theme can break startup or drawing.
- **Client crashes**: unmapped/destroyed clients have their listeners, workspace links,
  foreign-toplevel handles and scene nodes torn down; SIGCHLD reaps children.

## Glass, wallpaper and look (Phase E)

- **Shared glass cache** (`src/common/glass.h/.c`): `pglass_publish` decodes the wallpaper
  PNG, cover-fits it to a reduced ARGB32 copy no larger than 512 px on either axis, runs
  three separable box-blur passes and writes `glass.raw` (tight iw x ih x 4 bytes) and
  `glass.meta` (`version=1`, layout rect `x/y/w/h`, image size `iw/ih`) atomically
  (temp file + rename, mode 0600) into `$XDG_RUNTIME_DIR/polaris`. Nothing is written
  outside the runtime directory. `pglass_refresh` stats the meta file at most once per
  second, validates version/sizes and mmaps nothing — it reads into an owned buffer and
  wraps it in a cairo ARGB32 surface; any error frees the cache and lets callers fall
  back. `pglass_paint` maps the pattern with origin `(gx, gy)` in layout pixels and
  `local_scale` (cairo units per layout pixel), so compositor buffers drawn in
  `ui_scale` pixels align with 1:1 client surfaces. `pglass_tint_alpha(base, strength)` maps the classic base tint alpha by
  `glass_strength` (0–100): 0 → 1.0 (opaque tint), 50 → base unchanged, 100 → half the
  base alpha; values are clamped. `pglass_fill` paints the backdrop and then an
  alpha-scaled theme tint; with glass off or missing it paints the opaque tint.
- **Polaris Shell style** (`src/common/shellstyle.h/.c`): `pshell_style_resolve_config()`
  turns the independent Shell keys (`shell_background`, `shell_opacity`, `shell_blur`,
  `shell_glass`, `shell_glass_strength`) into one effective surface style and
  `pshell_config_blur()` reports whether Shell blur is active; `pshell_style_resolve()` is
  the low-level helper taking explicit values. `ptheme_load_shell_config()` resolves the
  Shell palette/accent/base through `ptheme_config_shell_dark()` (`white` = light,
  anything else = dark, never `system`). Each caller supplies its local base tint:
  modern bar 0.58 dark / 0.62 light, classic bar 0.68, launcher 0.74, panel 0.72,
  menu/notifications/OSD their opacity keys, Settings 0.78; the display-confirm card is
  always a dense flat 0.94 fill that ignores Shell glass/blur. In every
  mode the effective opacity is `shell_opacity` (clamped 0..1), and the base tint is
  multiplied by it: `opaque` disables backdrop blur (so 100 is fully solid and lower
  values are a flat see-through tint); `translucent` additionally caps opacity at 0.55
  and the glass tint base at 0.42. Backdrop blur is requested only when
  `shell_glass && shell_blur` and the mode is not `opaque`; window glass (`glass`,
  `glass_strength`, `window_transparency`, window rules) is resolved separately and never
  changes Shell surfaces. `pshell_style_fill()` paints the aligned backdrop with the
  strength-mapped tint when available, otherwise a flat theme tint at the effective
  opacity. It is shared by the bar (modern and classic), launcher, panel, clock, wallpaper
  picker, Settings, menu.c, notify.c, osd.c, confirm.c (flat fill only, no blur) and the
  other compositor Shell overlays, so clients and overlays cannot drift apart.
- **Compositor look state** (`src/compositor/look.c`): owns the wallpaper scene node and
  publishes/removes the cache on init, `look_reload` (config reload) and
  `server_look_layout` (output resize/layout, called after background updates).
  `server_look_init` runs after the runtime directory exists; `look_refresh` early-returns
  while the wallpaper node is not initialised yet so early config reloads cannot poison
  state.
- **Client alignment** (`src/ui/ui.h/.c`): `struct pui_glass` caches the shared image and
  the surface layout rect. `pui_glass_sync(gs, app_id, force)` asks the compositor for
  `rect <app_id>` (throttled to 150 ms, using `CLOCK_MONOTONIC`) and refreshes the cache
  (stat at most once per second); it returns true when either changed. The bar, launcher
  and panel clients poll it every 80 ms only while they do not have a rect yet, then
  redraw and free everything on exit. `rect` scans mapped toplevels for the app_id and
  returns `x/y/w/h`; for the bar it reports the full surface rect including the
  transparent tooltip strip along the output edge (the client draws the strip inside that
  surface). Launcher/panel report their compositor-assigned layout box.
- **Blur mode default**: `blur_mode` defaults to `cached` — the frosted background is
  pre-blurred and reused every frame rather than re-blurred live; `live` (blur current
  scene per frame) and `hybrid` remain selectable in config/Settings.
- **Compositor UI**: the context menu (`menu.c`), notification cards (`notify.c`) and OSD
  (`osd.c`) use `s->look.glass` directly with `local_scale = ui_scale` and the buffer
  origin, so they need no IPC. Notification cards are now 336 px wide with a 28 px rounded
  accent badge (first alphanumeric letter), softer layered shadow, 12 px padding and a
  glass background.
- **Animations** are gated by `config.animations`: menu 120 ms opacity fade (quadratic
  ease-out, `menu_fade_cb` timer created lazily on first open, cancelled and reset on
  close, removed in `wm_menu_fini`); notifications 150 ms slide + fade when a previously
  unseen notification id appears (ids captured before render, `notif_anim_cb` timer
  created in `notif_ui_init`, removed in fini, reset on hide); OSD 130 ms fade-in on a
  hidden→visible transition (`osd_fade_cb` timer in `osd_init`/`osd_fini`). All timers
  disable themselves when the animation completes.
- **Settings**: Appearance has a fourth **Shell** tab with independent Shell theme cards
  (White/Black/Wallpaper → `shell_theme`; the Wallpaper card previews the derived
  palette), Shell palette tiles (`shell_palette`) and rows for
  `shell_accent_color`, `shell_glass`, `shell_glass_strength`, `shell_blur`,
  `shell_opacity` and `shell_background`; Settings chrome itself uses the Shell look.
  Appearance → Effects has window glass `Glass effects` (`glass`, default on), `Glass
  strength` (`glass_strength`, 0–100 step 5, default 50), `Animations` (`animations`),
  `Blur quality` (`blur_mode`), `Solid when fullscreen` (`window_solid_fullscreen`,
  default on) and Advanced `Blur passes`, `Blur radius`, `Menu corner radius` and `Menu
  opacity`; Appearance → Theme has the `Accent colour` picker. Windows → General has
  `Window transparency` (`window_transparency`, 0–80 step 5, default 0). Mouse &
  Keyboard → Mouse has `Pointer speed` (−1..1 step 0.1), `Pointer acceleration`
  (adaptive|flat), `Natural scrolling` and `Scroll amount` (0.25..2.0 step 0.05);
  Touchpad has natural scrolling, tap to click, tap and drag, disable while typing and
  gestures; Keyboard has layout, repeat rate and delay. All are live config keys written
  by `set-config` (except staged Display scaling).
- **Window transparency**: `scene_node_set_opacity` walks a toplevel's frame scene tree
  (title bar buffer, client surface buffer and subtree children) and sets
  `wlr_scene_buffer_set_opacity` on every buffer. `wm_toplevel_apply_opacity` computes
  `t->rule_opacity/100` when a window rule set an opacity, otherwise
  `1 - window_transparency/100`, for normal windows and 1.0 for override-redirect and
  reserved shell/desktop/settings/picker/clip surfaces; `wm_apply_window_transparency`
  reapplies to all toplevels from `server_reload`. It runs on map, commit and X11
  surface attach when already mapped.
- **Solid when fullscreen** (`window_solid_fullscreen`, default on):
  `toplevel_opacity_value()` returns 1.0 and `toplevel_blur_enabled()` returns false
  while `t->fullscreen` is set, so a fullscreen window loses both transparency and
  backdrop blur; this is checked before per-window rule opacity/blur, so rule windows
  are covered too. `wm_toplevel_set_fullscreen()` reapplies opacity/corners/blur when
  the fullscreen state changes, restoring the normal values on exit.
- **Window rules** (`window_rules`): `pconfig_parse_window_rules` (`src/common/config.c`)
  splits the config string on `;` and clauses on `,` into up to `PCONFIG_MAX_RULES` (32)
  `struct pwindow_rule` entries stored on the server (`server_parse_window_rules`, run on
  init and reload). Match fields are `app_id`, `title` and `role` globs
  (`pconfig_glob_match`, case-insensitive `*`/`?`, iterative backtracking) and
  `pconfig_window_rule_matches` requires every non-empty pattern to match. Invalid
  clauses or rules without a match criterion are skipped with a warning; numeric values
  are clamped (opacity 10..100, workspace 1..9, w >= 50, h >= 40, x/y within ±100000).
  `wm_toplevel_map` evaluates matching rules once for normal windows
  (`wm_eval_rules`, later rules override earlier ones): workspace selects the target
  workspace (then `wm_arrange_ws` lays that workspace out), float/tile/geometry set the
  initial state (geometry forces floating unless `tile` is set, clamped to
  `server_work_area`), `no-titlebar` sets `t->hide_titlebar` (checked in
  `wm_apply_geometry` alongside CSD), `opacity` sets `t->rule_opacity`, and
  `maximize` calls `wm_toplevel_set_maximized` after placement. On reload
  `wm_window_rules_refresh` re-evaluates open normal toplevels and refreshes only
  `hide_titlebar` and `rule_opacity` (re-running `wm_apply_geometry` when the titlebar
  visibility changes); placement/workspace actions only apply when a window opens.
  `wm_arrange` is a wrapper around `wm_arrange_ws(s, s->current_workspace)`; it is also
  called for the target workspace from `wm_workspace_switch` so windows placed on another
  workspace get tile geometry.
- **Limits**: glass only blurs the wallpaper cache; there is no server-side backdrop blur
  of arbitrary windows behind a surface, and third-party toplevels are not rounded
  (the wlroots 0.20 scene API has no corner-radius property). `window_transparency`
  likewise uses per-buffer scene opacity, so translucent windows blend with whatever is
  behind them without blurring it. The glass cache is a flat
  reduced copy of the wallpaper, not a per-window snapshot. Glass is taken from the same
  decoded image and fit as the wallpaper (see the next section).

## Wallpaper and Mira (Phase F)

- **Modules** (`src/common/wallpaper.h/.c`): shared helpers — fit enum/names/labels,
  `pwall_draw_fit` (source-surface fit with the inverse cairo pattern matrix; contain and
  center are clipped to the drawn sub-rectangle so letterboxes keep the background
  colour), `pwall_builtin_surface(w, h)` (procedural polar night sky: sky gradient,
  stars, three aurora curtains, north star, hills, vignette, deterministic),
  `pwall_builtin_png()` (optional cached export under `$XDG_CACHE_HOME/polaris`, not
  needed at startup), read-only Mira readers (`pwall_mira_cache_dir`,
  `pwall_mira_config_dir`, `pwall_mira_library_dir`, `pwall_mira_active`,
  `pwall_mira_live_active`, `pwall_mira_read_status`), `pwall_is_image_name` and
  `pwall_scan_images` (depth ≤ 3, sorted, bounded, ignores errors).
- **Decoding** (`src/common/wallpaper_pix.h/.c`): gdk-pixbuf loads an image without
  upscaling (long side capped at 4096 px) into a premultiplied ARGB32 cairo surface,
  with a cairo PNG fallback. Linked only into `polaris` and `polaris-wallpaper`.
- **Resolution** (`src/compositor/look.c`): candidates per refresh are the config path
  (unless empty or `default`, must be an existing non-empty regular file) → Mira active
  image (unless `default`) → built-in. Identity is `F|path|size|mtime` for files and
  `B|mem|WxH` for the built-in. A file that fails to decode is remembered in
  `failed_id` (warned once) so the poll does not retry it every cycle; a changed file
  gets a fresh identity. The built-in is rendered directly at layout size (long side
  capped at 2560 px, then fitted), so the default startup decodes no image, writes no
  PNG and loads no gdk-pixbuf loader. `look_load_candidate` publishes the fitted
  wallpaper scene buffer and — when glass is on — the shared blur cache from the same
  image; `look_poll_cb` re-checks every 2 s; `server_notify_changed` fires when the
  source, fit, live flag or resolved path changes. `wp_resolved` is the real path or
  `builtin`; `look_source_name` maps `config`/`mira`/`builtin`.
- **Mira interface (read-only)**: cache dir `MIRA_CACHE_DIR` → `ATLAS_CACHE_DIR/atlas-bg`
  → `XDG_CACHE_HOME/atlas-bg` → `~/.cache/atlas-bg`; config dir `MIRA_CONFIG_DIR` →
  `XDG_CONFIG_HOME/atlas-bg` → `~/.config/atlas-bg`; library `wallpaper_dir` from
  `config.conf` when absolute, else `~/Pictures/Wallpapers`; active image from
  `mango-theme/wallpaper` under `XDG_CACHE_HOME`, `~/.cache-mango`, `~/.cache` or
  `status.json` `"wallpaper"`; live check reads `live.pid` and verifies the process
  command line is an `atlas-bg` run with `--live`. While live, the wallpaper scene node
  is disabled (Mira's live scene shows) while the glass cache stays published. Nothing
  under Mira's directories is ever written.
- **Picker** (`src/wallpaper/main.c`, app_id `polaris-wallpaper`): spawned by
  `server_start_wallpaper_picker`; one instance at a time (`wallpaper_picker_pid` is
  cleared when the toplevel is destroyed and in the SIGCHLD handler so an immediate
  reopen always spawns). Floating 820×560 (× `ui_scale`), glass card with header, Fit
  chips, a 3-column grid of Built-in default + Mira library images (up to 400, disk LRU
  thumbnails ≤ 36, decoded at ≤ 256 px), keyboard/mouse/wheel navigation, footer hints.
  Click/Enter writes `wallpaper = default` or the image's realpath through `set-config`
  and exits; a fit chip writes `wallpaper_fit`; `Esc` exits without changes.
- **Wiring**: Settings Appearance gains `Choose wallpaper...` (K_IPC row showing `Open`)
  and `Wallpaper fit` (5-value enum) after `Wallpaper path`. `rect <app_id>` now
  subtracts the title bar offset for titled windows so clients align their glass against
  the actual client surface. JSON state adds `wallpaper`, `wallpaper_source`,
  `wallpaper_fit`, `wallpaper_live`; the status text adds
  `wallpaper <source> fit <fit>[ live]`; `polaris-ctl wallpaper-picker` opens the
  picker. The launcher PID is also cleared when its toplevel is destroyed, matching the
  picker so a quick close/open never races process teardown.
- **Limits**: wallpapers are decoded at up to 4096 px on the long side (then fitted with
  cairo into the layout-size buffer); glass blurs a separate ≤ 512 px copy. Mira's live
  scene is not composited by Polaris — Polaris only hides its own wallpaper while Mira
  owns the background.

## Clock (Phase G)

`src/common/clockcore.c/.h` is the pure, unit-tested logic shared by the clock app and
`tests/test_clock.c`: up to 8 daily alarms (HH:MM[:SS], on/off, wrap-around adjust, next
enabled alarm), strict HM(S) parsing/formatting, timer/stopwatch text formatting, and the
versioned `clock.state` text format (`version=1`, `tab`, `timer`, `alarms` + `alarm=`
lines; corrupt or mismatched input is rejected untouched, unknown keys ignored). No
system timers or alarms are ever created.

`src/clock/main.c` is a single Wayland client (`polaris-clock`, preferred 480×470 ×
`ui_scale`, title "Polaris Clock") drawn with the shared `src/ui` helpers as a glass card.
It keeps four tabs (Clock, Alarms, Timer, Stopwatch) as a small hit-table UI: the header
follows the active tab, pointer clicks and keys edit the same state, and all cairo arcs
start with `cairo_new_path` so pango text leaves no stray current point. The Clock tab
draws the time as four split-flap cards (HH:MM) that flip over about 0.3 s when a digit
changes (only cards whose digit changed move; the top half folds onto the split, then
the new bottom unfolds), with an optional seconds chip (`clock_seconds`, default on),
the date and a 24-hour ring (progress arc, alarm dots on/off, current knob, percent,
next-alarm line). `reduced_motion` or `animations = off` switches the digits
instantly (`flip_sync(..., animate)`), and the animation cancels immediately when the
setting is turned off. Alarm additions default to the next
full hour and ON; alarms are otherwise off by default (one pre-filled 05:00 alarm, off). Timer and stopwatch use
`CLOCK_MONOTONIC` only (timer end timestamp; stopwatch accumulated + start timestamp) and
are never saved.

The toolkit tracks the xdg-toplevel `suspended` state (`pui_app_suspended()`, bound at
xdg_wm_base v6); Polaris's compositor sends it when a window is minimized. The clock
treats a suspended window as hidden: alarms/timers keep running, but repaints and the
flip animation are skipped (zero CPU while minimized). A config-directory inotify watch
(`pui_app_set_extra_fd`, no polling) reloads palette, font, `clock_seconds` and
`reduced_motion` live and cancels a running flip when it becomes instant.

Main loop: with the seconds chip visible and no flip running, the sleep is aligned to
the next wall-clock second (one wake per second); ~16 ms only while a flip-clock card
is animating, 100 ms while a timer runs, 40 ms while the stopwatch runs on its tab,
80 ms while ringing. With `clock_seconds = off` (or the window suspended/minimized)
and no armed alarm, it sleeps to the next wall-clock minute, so an idle hidden clock
wakes once a minute and does no work. Armed alarms still check once a second so
second-precision alarms are not missed.
Alarm checks use the elapsed wall-clock window since the previous tick (capped at 120 s
after a clock jump), with a 60 s duplicate guard per alarm, so a loaded host that skips
the exact second still fires. Ringing (`start_ring`/`ring_tick`) forks the first found
`pw-play`/`paplay`/`aplay` on the synthesized `alarm.wav`, reaps and restarts it while
ringing, auto-stops after 600 s, and sends a best-effort `notify` IPC line (≤300 ms poll,
silent when the compositor is absent). Any click or Space/Return/Esc dismisses; SIGTERM
clears ringing and the player before exiting 0. `save_state` writes
`$XDG_STATE_HOME/polaris/clock.state` (0600, atomic) on tab switches, alarm edits and
timer duration changes; invalid files log one warning and fall back to defaults.
`publish_state` atomically rewrites `$XDG_CACHE_HOME/polaris/clock.json` only when the
serialized text changes. `--no-window` runs the same loop without creating the window;
`--alarm`, `--timer` and `--timer-run` inject in-memory state, `--ring-now` rings
immediately. `contrib/polaris-clock.desktop` installs the **Polaris Clock** entry into
`$APPDIR`, so the launcher and application menus find and launch it like any app.

## Files

- `~/.config/polaris/config` — `key = value` settings. Unknown keys ignored; values clamped;
  files larger than 256 KiB are read only up to the limit and lines longer than 1 KiB are ignored.
  `tiling` sets the startup mode of workspaces; runtime per-workspace toggles are not written back.
- `~/.config/polaris/themes/<name>` — custom palette colours, `key = #rrggbb[aa]` lines;
  White/Black bases and the `default`/`cobalt`/`bloom`/`ember`/`moss`/`deepblack`/`deepred` palettes live in
  `src/common/theme.c`. Built-in palette names win in the config path; low-level
  `ptheme_load` prefers a same-named user file, then the built-in dark variant.
  `ptheme_write_file` writes atomically (used by tests and helpers).
- `~/.local/state/polaris/system-appearance` — `light` or `dark`, the last desktop portal
  colour-scheme hint sampled at compositor start; read by `theme = system` when
  `POLARIS_SYSTEM_APPEARANCE` is unset.
- `~/.local/state/polaris/pinned` — one desktop id per line, written atomically.
- `~/.local/state/polaris/appearance.json` — published appearance for ATLAS apps
  (version 2, written by `appearance_write_ex()` in `src/common/theme.c` on startup and on
  every `server_reload` after the theme/palette/accent are resolved): `theme`, `palette`,
  `appearance` (`dark`/`light`), `accent`, `font`, `ui_scale`, plus the Shell look
  published for the terminal ink layer (`shell_flow`, `shell_background`, `shell_glass`,
  `shell_blur`, `shell_opacity`, `shell_glass_strength`) and the full `colors` object
  (background, background_alt, foreground, foreground_dim, accent, urgent, border,
  selection as `#rrggbbaa`). ATLAS-Terminal consumes it for live theme following and for
  its faint ink canvas (same once-generated tile, accumulated visible time, low-battery
  pause; header chrome translucency stays in its CSS).
- `~/.local/state/polaris/desktop-icons.tsv` — saved desktop icon grid cells
  (`col<TAB>row<TAB>name`, atomic write, rebuilt with defaults when missing/corrupt).
- `~/.cache/polaris/state.json` — versioned state, written only when it changes.
- `~/.cache/polaris/status.json` — Polaris' constellation mesh node status (contract 1);
  rewritten atomically only when the published body changes, removed on clean exit if
  the file still carries this process' pid.

## Constellation mesh (Phase H)

`src/common/atlas_mesh.{c,h}` scans the fixed node order's
`<cache>/<node>/status.json` files on demand (`$ATLAS_CACHE_DIR`, else
`$XDG_CACHE_HOME`, else `~/.cache`; atlas-bg honours `MIRA_CACHE_DIR`). A status file is
accepted only as a JSON object with a known `node`, `contract: 1`, `present: true`, and an
optional `pid` that must be alive (not a zombie); each peer's inode/size/mtime identity is
cached so unchanged files are not reparsed, but pid liveness is rechecked on every scan.
`src/compositor/mesh.{c,h}` embeds the list in the server, refreshes it in
`ipc_state_json()`, `mesh` IPC and snapshot/status replies, appends the peer array to
`state.json`, and publishes Polaris' own `status.json` from `server_notify_changed()`.
There is no timer or polling: files appear in the next reply/menu open. The bar receives
`mesh <count> <labels>` in its snapshot, shows the modern glyph or classic `mesh N`, and
routes clicks on it to `menu-tray`, which renders the Constellation section.

## XWayland (lazy)

X11 support is lazy: xwayland = auto (default) creates the wlroots XWayland server at
startup without launching the Xwayland process until the first X11 client connects;
xwayland = off disables it entirely. Children spawned through Polaris get DISPLAY
pointing at Polaris' own XWayland (or DISPLAY unset when XWayland is off), never an outer
session's display.

X11 toplevels are managed like native windows (tile, float, move, resize, snap, maximize,
fullscreen, minimize, close, workspaces). Override-redirect windows (menus, tooltips) are
unmanaged on the overlay layer and position themselves. X11 `_MOTIF_WM_HINTS` with
no-title hides the Polaris title bar like Wayland CSD (including runtime changes via
`set_decorations`), and `xcb_size_hints_t` min/max limits are applied like xdg-shell
minimum/maximum sizes. Floating windows clamp their outer frame (including title bar)
to the client content limits on placement, client state updates, `polaris-ctl resize`
and interactive edge drags; dragging the left or top edge keeps the right/bottom edge
fixed while clamping. At shutdown XWayland is destroyed
before clients are torn down.

Screenshots render through the output's scene buffer; opaque XRGB output buffers are decoded
as RGB24 so the unused alpha byte is ignored when writing PNG. Both `ipc_screenshot()`
and `area_capture()` hide the night light rect for the render so captures are untinted.
When direct buffer mapping is unavailable (GPU dmabuf / GL FBO, including the headless
pixman test renderer) both paths import the output buffer as a texture and read pixels
back through `wlr_texture_read_pixels`.

### Screenshot feedback (`shotfx.c`)

After a successful capture both paths call `screenshot_fx_show(s, surface, x, y, w, h,
path, title)` (the desktop rectangle of the captured image). `shotfx.c` scales the
captured cairo surface into an owned ARGB32 preview, queues a `services_notify_thumb()`
notification (title + saved path + preview), shows a ~140 ms white flash on
`layer_overlay`, then shrinks the captured image from its source rectangle into the newest
notification card's preview rectangle over ~420 ms with smoothstep easing and fades it out
in the last ~15% to reveal the real thumbnail behind it. The card height/geometry in
`notify.c` accounts for the preview, and `notifications_ui_newest_thumb_rect()` reports
the drawn preview rect in output coordinates. One 16 ms timer drives the effect and is
disarmed when idle; new captures cancel/restart it, nodes are hidden and buffers freed at
the end, and with `animations = off` the effect is skipped (notification still appears).
If no popup target exists (e.g. DND), only the flash plays. The flash rect is visual
only: `wm_toplevel_at()` disables it (and the night-light rect) during hit testing, so
it cannot intercept clicks while it is on screen.

## State while stopped

`ipc_state_json()` writes `~/.cache/polaris/state.json` atomically, only when its content
changes. `polaris --status [--json]` reads that cached file directly; `polaris-ctl status`
falls back to it when the IPC socket is not reachable. The reader caps the file at 1 MiB and
rejects malformed or truncated JSON without touching live state.

## Input test hook and hit-testing notes

- `POLARIS_VIRTUAL_INPUT=1` (ignored when unset or `0`) creates
  `wlr_virtual_keyboard_manager_v1` and `wlr_virtual_pointer_manager_v1` for headless
  tests. Virtual keyboards reuse the normal attach path without overwriting the client's
  keymap; virtual pointers attach to the cursor like any other pointer. Both managers are
  removed cleanly before display teardown.
- `POLARIS_TEST_POWER_BLOCK=1` on the headless backend only: `services_run_power()` logs
  the action and returns without running `systemctl`, for safe power-menu UI tests.
  Combined with `WLR_BACKENDS=headless`, the power confirmation, lock-screen countdown
  and automatic idle suspend can be exercised without touching the live session.
- Key repeat is owned by the compositor (`input.c`, `struct polaris_keyboard.repeat_timer`):
  wlroots 0.20 only stores repeat info and no longer injects repeat key events, so a
  `wl_event_loop_add_timer` timer synthesizes repeated presses for repeatable keys using
  `kb->repeat_info` delay/rate and a single tracked keycode. Repeats are armed only when
  a press is actually forwarded to a client (`keyboard_forward_key`), so consumed
  shortcuts such as `Super+Q` or `Super+1..9` never repeat into the next focused window;
  any new press clears a previous repeat. Synthetic repeats bypass all compositor
  shortcut/menu/overlay handling and go only to `wlr_seat_keyboard_notify_key`; release
  or keyboard destruction stops/removes the timer.
- X11 maximize/fullscreen requests mirror the state the client asked for
  (`xsurface->maximized_horz/vert`, `xsurface->fullscreen`) instead of forcing `true`, so
  clients can leave fullscreen/maximized again.
- Keybindings match both the produced keysym and the unshifted keysym of the same keycode,
  so `Shift` combos (`Super+Shift+1..9`, `Super+Shift+R/E`, `Alt+Shift+Tab`) work.
  `bind_parse_spec()` (`input.c`) parses full modifier chords (`Shift`, `Ctrl`/`Control`,
  `Alt`, `Super`/`Logo`/`Win`/`Meta`) into a `BM_*` mask; specs without Ctrl/Alt/Super
  are implicit and receive the primary modifier (`Super`, or `Alt` in nested /
  `modifier = alt` runs), while explicit chords such as `Alt+Tab`, `Super+Tab` or
  `Super+Alt+Left` match the exact active modifier set. `Print`/`Shift+Print` stay
  global (Ctrl+Print is forwarded to the client) with an unshifted-keysym fallback.
  Workspace digits use the unshifted sym and are built in: they fire only when the
  primary modifier is active with optional Shift and no Ctrl/Alt, so with Super as
  primary `Alt+1..9` and keypad `Alt+KP_1..9` always reach the focused application.
  New default bindings: `switch-windows=Alt+Tab`, `same-app=Super+grave`
  (`wm_focus_next_app()` cycles same-app windows on the current workspace),
  `overview=Super+Tab`, `focus-*=Super+Alt+arrows`, and `taskbar-1..9=Super+Ctrl+1..9`
  (`wm_taskbar_activate()` walks pinned apps then current-workspace windows grouped by
  app id, minimizing the active item or focusing the next window; out-of-range indexes
  are consumed). `switch-windows`/`same-app` accept an extra Shift (and the
  `ISO_Left_Tab` fallback) for reverse cycling. `keybinds` overrides are parsed per
  action; `scripts/test-keybinds.sh` covers these paths headlessly.
- **Keyboard layouts** (`input.c`): `keyboard_layout` is validated/normalized in
  `config.c` (`pconfig_layout_count`/`pconfig_layout_at`, max 4 names of `[A-Za-z0-9_-]`,
  lowercased). The active index lives in `server->keyboard_layout_index` (0-based);
  `setup_keymap()` compiles a single-layout xkb keymap for that index and
  `server_keyboard_layout_set()` calls `server_apply_keyboard_config()` to replace the
  keymap on every keyboard, which updates wlroots' xkb state and notifies clients, then
  broadcasts state. `state.json` exposes `keyboard_layout`, `keyboard_layout_index`
  (1-based), `keyboard_layout_count` and `keyboard_layouts`. Config reloads preserve the
  index when valid and clamp to the last layout otherwise; an invalid single layout in the
  keymap falls back to `us`.
- Titlebar hit zones use the drawn titlebar width; buttons are the rightmost `3 * th`
  columns (minimize, maximize/restore, close). Titlebar clicks also work while maximized.

## Notification popups and D-Bus service (Phase C)

Two compositor modules own the user-facing side: `src/compositor/notify.c` (popup overlay,
timer, history dismissal) and `src/compositor/notifydbus.c` (session-bus service).

- **D-Bus service**: if `sd_bus_open_user` succeeds, Polaris registers
  `/org/freedesktop/Notifications` with interface `org.freedesktop.Notifications` and
  requests the name `org.freedesktop.Notifications` only when it is free (request flags 0:
  neither `SD_BUS_NAME_REPLACE_EXISTING`, `SD_BUS_NAME_ALLOW_REPLACEMENT` nor
  `SD_BUS_NAME_QUEUE` is set; a positive reply means acquired, `-EEXIST`/`-EALREADY` or a
  defensive queued reply `0` is skipped and the connection dropped). The bus connection and name are dropped in
  `notif_dbus_fini`/process exit, so nothing remains owned or auto-started when Polaris is
  not running. Headless (`--headless`) and nested (`--nested`) runs skip session-bus
  registration by default so a test or nested Polaris inside another desktop cannot claim
  the host's notifications; `POLARIS_NOTIFICATIONS_BUS=1` opts in. A missing bus, a name
  already owned by another daemon, or a bus disconnect is ignored (debug log only), never
  fatal. Methods:
  `GetCapabilities` -> `["body"]`, `GetServerInformation` -> `("Polaris","Polaris","0.2","1.2")`,
  `Notify(app_name, replaces_id, app_icon, summary, body, actions, hints, expire_timeout)`
  -> id (parses the `urgency` hint byte, ignores actions/other hints, replaces in place when
  `replaces_id` matches), and `CloseNotification(id)` (dismiss reason 3). Signals:
  `NotificationClosed(u id, u reason)` and the declared `ActionInvoked`. The sd-bus fd and
  timeout are driven by the Wayland event loop via `wl_event_source_fd`/timer; if the bus
  disconnects the sources are torn down and the compositor continues. `libsystemd` (sd-bus)
  is the only new library, chosen because it is already part of the base system and avoids
  a hand-written wire parser or spawning a separate daemon; see `docs/dependencies.md`.
- **History**: `services_notify_ex` appends/replaces entries; when DND is off it marks the
  entry as a popup (`expire_timeout < 0` -> 5000 ms, capped at 60000 ms, 0 = never auto
  close). `notifications_dnd` config (with live `set-config`/reload) prevents new popups
  and, when turned on while popups are visible, closes them with reason 2. History entries
  survive popup dismissal/expiry until `notifications-clear` (reason 2) or ring eviction
  (reason 2 if still popup).
- **Popup overlay**: `notify.c` draws up to the three newest popup entries as stacked
  rounded glass cards at the top-right of the primary work area (336 x ui_scale wide,
  rounded accent badge with the first letter, app label, bold title up to 2 lines, body
  up to 4 lines, accent using `theme.accent` or `theme.urgent` for urgency 2, glass
  background and layered shadow) into a small cairo CPU buffer on `layer_overlay`;
  notifications carrying a preview (screenshot notifications) reserve a 16:9 thumbnail
  area below the text and draw the owned ARGB32 image with rounded corners; the
  buffer exists only while at least one popup is visible. A single timer armed for the
  nearest deadline expires popups, emits `NotificationClosed(..., 1)`, re-renders and
  reschedules. Left clicks are intercepted in `input.c` before menus/windows and hit-test
  the card under the pointer; dismissing hides just that popup (reason 2). Starting an
  area screenshot/opening the launcher etc. does not clear notifications; popups sit above
  the wallpaper/desktop and below the compositor menu/screenshot overlay as normal
  `layer_overlay` children (raised to top when drawn). Pointer hit-testing uses the same
  work-area coordinates at ui_scale, matching the existing compositor menu.
- **Panel**: the taskbar bell (`HIT_NOTIF`) opens `polaris-panel --mode notifications`,
  which lists stored history grouped by app (cards with title/body, dismiss ×, Clear all,
  DND toggle) and polls `notifications --json` / `notifications-dnd` every 1.5 s while
  open. `server_toggle_panel()` and IPC `panel notifications` share that path. The
  `notifications-dnd` IPC reply ends in a newline; the panel parses replies in
  `panel_query()` with a non-blocking poll and 400 ms deadline so a stalled/malformed
  reply cannot freeze panel creation.

## Volume, brightness and OSD (Phase C3)

`src/compositor/osd.c` owns the media-key actions, backend probing and the on-screen
display; `input.c` hands pressed media keys to `osd_handle_media_key()` before normal key
dispatch and marks both press and release as consumed so apps never see them twice.

- **Audio**: `run_capture()` is a compositor-local fork/pipe/poll/waitpid helper with a
  400 ms deadline, `execvp` (no shell), `/dev/null` stdin/stderr and
  `server_close_extra_fds()` in the child. It reads `wpctl get-volume
  @DEFAULT_AUDIO_SINK@` first (`Volume: 0.50 [MUTED]`), falling back to `pactl
  get-sink-volume @DEFAULT_SINK@` plus `pactl get-sink-mute @DEFAULT_SINK@`. Writes use
  the detected backend (`wpctl set-volume`/`set-mute` or `pactl set-sink-volume`/
  `set-sink-mute`). Volume steps are ±5 percentage points clamped to 0–100; volume up/down
  while muted also unmutes; `mute` toggles. Missing/failing backends log at debug level and
  return false.
- **Brightness**: `brightness_find()` scans `$POLARIS_SYSFS/class/backlight` (default
  `/sys/class/backlight`) for the first directory with a readable `max_brightness` and
  `brightness` (regular files, decimal 0..max), picking one device. Steps are ±5% of
  `max_brightness` rounded to at least 1 raw step, clamped to 1..max (never fully dark via
  keys or `set 0`). Writing uses logind `org.freedesktop.login1.Session.SetBrightness
  ("backlight", name, value)` on `/org/freedesktop/login1/session/self` through a
  short-lived system sd-bus connection (500 ms timeout, no interactive authorization), so
  no root and no daemon of ours is needed. If the system bus is unavailable or logind
  refuses, it falls back to opening `<device>/brightness` O_WRONLY (works only if the file
  is writable). A regular-file fallback is truncated to the written length so test
  stand-ins do not keep old trailing digits; real sysfs replaces by write count.
  Writing runs in one background child at a time (pipe EOF + 1200 ms kill timer, like the
  audio helper); while it runs, rapid presses update `brightness_target_raw` and the OSD
  immediately shows the requested percentage, so steps compute from that pending target
  instead of re-reading stale sysfs. When the child exits, the latest target is coalesced
  into one follow-up write if it differs from the value just sent, keeping writes ordered
  and bounded. The child reports success over the pipe; on failure/timeout the pending
  state is cleared and the next press re-reads sysfs.
- **Test/sandbox hooks**: if `POLARIS_SYSFS` is set (or
  `POLARIS_TEST_BRIGHTNESS_BLOCK=1`), logind is never called and only the sysfs file is
  written synchronously; tests point it at a temporary tree with `chmod 0444`/corrupt/missing
  cases. `POLARIS_TEST_BRIGHTNESS_ASYNC=1` with `POLARIS_TEST_BRIGHTNESS_DELAY_MS` delays
  the background sysfs write to simulate slow logind for coalescing tests. Audio tests put
  fake `wpctl`/`pactl` scripts first in `PATH`.
- **OSD overlay**: `osd_show_volume()`/`osd_show_brightness()` update `struct osd_state`
  (`visible`, `kind`, `value`, `muted`, last known volume/brightness) and call
  `osd_render()`. The card is a compact 208x48 * `ui_scale` cairo ARGB `soft_buffer` on
  `layer_overlay`, positioned bottom-centre of `server_work_area()` minus 34 px, raised
  above other overlay children, with a rounded background, border, volume/brightness icon,
  a percent number and a bottom progress bar (filled portion uses `theme.accent`, dim when
  muted). The volume icon draws 0/1/2/3 wave arcs for 0%, 1-40%, 41-75% and 76-100% (X
  when muted); the brightness sun's core and ray length scale with the percentage. Muted
  displays 0% with an empty bar while the stored volume level is kept for unmuting. The buffer is stored on `osd.buffer` (allocated on first
  use, hidden with `wlr_scene_buffer_set_buffer(NULL)`) and a 1500 ms Wayland event-loop
  timer hides it. `osd_apply_config()` re-renders on reload if visible. `osd_fini()`
  removes the timer and scene node before display teardown.
- **IPC/state**: `polaris-ctl volume up|down|mute|set <0-100>` and `brightness
  up|down|set <0-100>` parse and validate 0..100, answer `ok` or `err volume unavailable` /
  `err brightness unavailable`; invalid arguments return usage errors without touching
  state. `osd_append_state_json()` adds `volume_known`, `volume_pct`, `volume_muted`,
  `brightness_known`, `brightness_pct`, `osd_visible`, `osd_kind` (`none|volume|brightness`)
  and `osd_value`; the text `status` shows `volume N%[ muted]`, `brightness N%` and
  `osd ...` lines. Changes call `server_notify_changed()` so `state.json` and IPC
  subscribers update.

## Process and session isolation

Polaris should never surprise another desktop or leave anything running after it exits:

- **Single instance per runtime dir**: `main.c` acquires an exclusive non-blocking
  `flock` on `$XDG_RUNTIME_DIR/polaris/instance.lock` (0600, PID written, O_CLOEXEC) before
  creating the Wayland display, socket, IPC server or clients. A second launch in the same
  runtime directory exits non-zero with `Polaris is already running for this runtime
  directory; refusing to start` and cannot clobber the live instance's IPC socket, cached
  state or bar/desktop children. The kernel releases the lock on exit or crash; the lock
  file is left in the runtime directory (tmpfs) for the next launch to reuse. Nested mode
  uses its own `/tmp/polaris-nested-<uid>` runtime directory.
- **No installed services/daemons/timers**: the repository contains no systemd units,
  timers, D-Bus `.service` activation files or autostart installation. `contrib/` only
  holds the login-session helpers and portal backend preference
  (`polaris.desktop`, `polaris-session`, `polaris-portals.conf`): only the
  explicit `make install` copies them (with generated absolute `Exec`/`TryExec`; the
  wrapper prepends its own directory to `PATH`), `make`/`make test` never install
  anything; the wrapper just exports the standard session environment and execs
  `polaris` (through `dbus-run-session` only when no session bus is set). All services are
  modules of the single compositor process; bar/desktop are spawned children reaped and
  stopped on exit. `polaris-launcher`, `polaris-settings`, `polaris-panel`,
  `polaris-clip` and `polaris-clock` run only when the user (or a taskbar click /
  `Super+V`) starts them.
- **D-Bus coexistence**: the only session-bus name Polaris ever requests is
  `org.freedesktop.Notifications`, only while the session compositor is running, only if
  unowned, and it is released on exit. Headless and nested runs skip it by default
  (`POLARIS_NOTIFICATIONS_BUS=1` opts in). The notification vtable ignores activation; no
  bus name is claimed for anything else.
- **Session environment for D-Bus-activated services**: D-Bus activation does not
  inherit the compositor's environment, so a portal backend started on demand would lack
  `WAYLAND_DISPLAY` and could not map its window. `server_publish_session_env()`
  (`src/compositor/server.c`) forks a one-shot `dbus-update-activation-environment`
  helper (stdin/stdout/stderr to `/dev/null`, reaped by the normal SIGCHLD handler)
  publishing `WAYLAND_DISPLAY`, the session identity, XDG base directories and
  `XCURSOR_THEME`/`XCURSOR_SIZE` (set from the cursor config in `input.c`), plus
  `DISPLAY` only from our own XWayland (an explicit empty `DISPLAY=` clears a stale
  outer X display while XWayland is off or starting). It runs after the backend starts,
  on config reload, and from the XWayland `ready` listener; a missing helper is ignored
  and the event loop never waits on it.
- **Per-user file namespaces**: config/themes under `$XDG_CONFIG_HOME/polaris`, state and
  cache under `$XDG_STATE_HOME/polaris` / `$XDG_CACHE_HOME/polaris`, runtime socket/lock
  under `$XDG_RUNTIME_DIR/polaris`. Polaris never reads or writes another WM's files.
- **Safe test sandbox**: tests run with temporary `HOME`/`XDG_*`, never inherit a host
  `DBUS_SESSION_BUS_ADDRESS` (bench unsets it; notification tests use a private
  `dbus-daemon` config with no service directories), use fake `wpctl`/`pactl` in `PATH`,
  `POLARIS_SYSFS` for backlight, `POLARIS_TEST_POWER_BLOCK=1` and
  `POLARIS_VIRTUAL_INPUT=1` only on headless. `scripts/test-ui.sh` drives notifications,
  DND, dismiss/clear, Quick Settings probes and slider drags, recent apps and both start
  menu styles headless with temp HOME/XDG, fake `wpctl` and fake sysfs, and
  `scripts/test-lock.sh` exercises the opt-in session lock headless with fake lockers
  and isolated runtime/HOME; it builds the
  virtual pointer helper (`scripts/vptr.c`) into its temp dir to click/drag real bar and
  panel hit regions; `scripts/test-workspace.sh` preloads an `fsync` delay into headless
  Polaris with `session_restore = on`, freezes the test client, and checks that moves and
  switches return in milliseconds while the session file updates only when membership
  changes. None touches a live session, audio, brightness, network or power. `polaris --status`/`polaris-ctl --status`
  only read the cached JSON and never wake a service or compositor.
