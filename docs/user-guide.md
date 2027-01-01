# Polaris user guide

Polaris is a small Wayland window manager and desktop shell written in C. The compositor
(`polaris`) draws the desktop, manages windows, and hosts the built-in services; the bar,
panel, launcher, settings window, clock and control client are separate programs started
only when needed or as children of the compositor (the bar and desktop layer).

This guide covers everyday use, configuration, the `polaris-ctl` command line, isolation
from other desktops, and troubleshooting. For developer/architecture details see
[architecture.md](architecture.md), key and config tables in [keybinds.md](keybinds.md),
and measured numbers in [benchmarks.md](benchmarks.md).

## Getting started

### Build

Requirements are the distribution packages for wlroots 0.20, wayland-server,
wayland-client, wayland-protocols, wayland-scanner, xkbcommon, pixman, cairo, pango and
libsystemd; `foot` is the default terminal and `Xwayland` is optional for X11 apps. No
package is downloaded by the build.

```sh
make            # optimized binaries in build/
make test       # unit tests
make asan       # sanitiser build in build-asan/ (for development/testing)
```

### Run Polaris

Run the compositor on a TTY or from a display manager with the usual environment
(`XDG_RUNTIME_DIR`, and a seat/DRM or a nested Wayland parent):

```sh
./build/polaris
```

It starts `polaris-bar` and `polaris-desktop` automatically, loads your config/theme and
starts `autostart` entries once. Configuration is optional: with no files at all Polaris
uses safe defaults.

**Login session helper:** `contrib/polaris-session` is a small POSIX `sh` wrapper and
`contrib/polaris.desktop` is the matching session entry. `make install` installs the
binaries and `polaris-session` into `$(PREFIX)/bin` (default `/usr/local/bin`),
generates `polaris.desktop` in `$(PREFIX)/share/wayland-sessions` with absolute
`Exec`/`TryExec` paths, and installs `contrib/polaris-portals.conf` as
`$(PREFIX)/share/xdg-desktop-portal/polaris-portals.conf` (default gtk backend for
portals, with `org.freedesktop.impl.portal.FileChooser=atex;gtk` so ATEX provides the
file picker when its portal backend is installed and gtk is the automatic fallback);
`PREFIX`, `BINDIR`, `SESSIONDIR`, `PORTALCONFDIR` and `DESTDIR` are overridable and
`make uninstall` removes the installed files.

Polaris publishes its session environment to the D-Bus activation environment
(one short-lived `dbus-update-activation-environment` call after startup, on
config reload and when XWayland becomes ready): `WAYLAND_DISPLAY`, the session
identity, XDG base directories, `XCURSOR_THEME`/`XCURSOR_SIZE` and its own
XWayland `DISPLAY` (cleared while XWayland is off, never an outer X display).
D-Bus-activated services such as the ATEX portal backend therefore open their
windows on Polaris; the picker inherits the compositor's output scale
automatically. If the helper is missing the call fails quietly. If your display manager
only scans `/usr/share/wayland-sessions`, install the entry there, e.g.
`sudo make install PREFIX=/usr/local SESSIONDIR=/usr/share/wayland-sessions`; for a
user-local copy use `make install PREFIX=$HOME/.local`.

The wrapper exports `XDG_SESSION_TYPE=wayland`, `XDG_CURRENT_DESKTOP=Polaris`,
`XDG_SESSION_DESKTOP=polaris` and `DESKTOP_SESSION=polaris`, puts its own directory at
the front of `PATH` so `polaris` and the `polaris-*` clients are found even with a
minimal display-manager `PATH`, prefers the sibling `polaris` binary, falls back to
`/run/user/<uid>` when `XDG_RUNTIME_DIR` is unset (warning if the directory is not mode
0700, refusing a missing directory), and uses `dbus-run-session -- polaris` only when
`DBUS_SESSION_BUS_ADDRESS` is empty so a display-manager session keeps its existing bus.
`POLARIS_BIN` overrides the compositor path and extra arguments are passed through.
`polaris` can also be run straight from `build/` without installing: either add
`build/` to `PATH` or set `POLARIS_BIN=/path/to/build/polaris`.

**Isolated trial run (recommended for trying Polaris without touching your real desktop):**

- Nested inside another Wayland session:

  ```sh
  T=/tmp/polaris-try; NRT=/tmp/polaris-nested-$(id -u)
  rm -rf "$T" "$NRT"; mkdir -p "$T"/{home,run,config,state,cache}; chmod 700 "$T/run"
  RT=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
  case "$WAYLAND_DISPLAY" in /*) SOCK=$WAYLAND_DISPLAY ;; *) SOCK=$RT/${WAYLAND_DISPLAY:-wayland-0} ;; esac
  env HOME="$T/home" XDG_RUNTIME_DIR="$T/run" XDG_CONFIG_HOME="$T/config" \
      XDG_STATE_HOME="$T/state" XDG_CACHE_HOME="$T/cache" \
      WAYLAND_DISPLAY="$SOCK" ./build/polaris --nested
  ```

  Nested mode uses `Alt` as the modifier instead of `Super`, shows Polaris in a window
  inside the parent compositor, and moves its own socket/IPC to
  `/tmp/polaris-nested-<uid>`. Clients and `polaris-ctl` for that instance need
  `XDG_RUNTIME_DIR=/tmp/polaris-nested-<uid>` along with the same isolated `HOME`/`XDG_*`.

- Headless (tests/automation):

  ```sh
  WLR_BACKENDS=headless WLR_HEADLESS_OUTPUTS=1 WLR_RENDERER=pixman ./build/polaris --headless
  ```

- Leave Polaris with `Super+Shift+E` (nested: `Alt+Shift+E`) or
  `./build/polaris-ctl quit`. `Ctrl+Alt+F1..F12` is left to the kernel for VT switching.

## Isolation and coexistence with another desktop

Polaris is intended to be safe beside your normal window manager:

- **Nothing runs unless you start Polaris.** All services live inside the `polaris`
  process and stop when it exits. The repository installs no systemd user units, timers,
  D-Bus activation `.service` files or background daemons. `polaris-bar` and
  `polaris-desktop` are stopped with the compositor; the launcher, panel, settings and
  clock are only running when opened.
- **One Polaris per runtime directory.** A non-blocking `flock` on
  `$XDG_RUNTIME_DIR/polaris/instance.lock` (mode 0600, created on start, released by the
  kernel on exit or crash) makes an accidental second launch refuse to start with
  `Polaris is already running for this runtime directory; refusing to start`. It cannot
  overwrite the live instance's socket, state cache or child clients.
- **No forced D-Bus ownership.** Polaris never installs activation files and never
  replaces another notification daemon. While running as the normal session shell it asks
  for `org.freedesktop.Notifications` only if the name is free (the request has neither
  the replace nor the queue flag), and releases it on exit. If another desktop owns the
  name, Polaris skips its D-Bus service quietly and still shows notifications sent over
  its own IPC. `--headless` and `--nested` runs do not touch the session bus for
  notifications unless you explicitly set `POLARIS_NOTIFICATIONS_BUS=1`.
- **Separate files.** Polaris reads and writes only its own names:
  `$XDG_CONFIG_HOME/polaris/`, `$XDG_STATE_HOME/polaris/`, `$XDG_CACHE_HOME/polaris/` and
  `$XDG_RUNTIME_DIR/polaris/` (nested uses `/tmp/polaris-nested-<uid>`). It never edits
  another WM's config, processes or Wayland socket.
- **Installing is explicit.** `make` and `make test` never install anything or touch the
  running desktop; only `make install` copies the binaries, the session wrapper and the
  session entry (see above), and `make uninstall` removes them. The installed session
  entry is additive: it does not change another desktop's files or make Polaris the
  default session.

## Desktop

`polaris-desktop` covers the work area behind windows and shows the contents of
`~/Desktop` (respecting `XDG_DESKTOP_DIR` if set) in a grid sized by
`desktop_icon_size` (24–128 logical pixels, default 48 → 96×104 cells, scaled with
`ui_scale`). `desktop_icons = off` hides icons and ignores clicks and hover on them
while the empty-desktop right-click menu still works.

- **Open:** double-click or `Return` on the selected icon. `.desktop` entries run their
  `Exec` line; other items use the configured default apps (see
  [Default apps](#default-apps)) or fall back to `xdg-open`.
- **Move:** drag an icon; it snaps to the nearest free grid cell. With
  `desktop_auto_arrange = on` (default) icons stay in sorted order and drags snap back;
  set it `off` to keep dragged positions, saved in
  `$XDG_STATE_HOME/polaris/desktop-icons.tsv`.
- **Select:** click selects; drag on empty space draws a rubberband; `Shift`/`Ctrl`
  clicks extend; typing letters jumps to matching icons; `Ctrl+A` selects all.
- **File operations:** `Ctrl+C`/`Ctrl+X`/`Ctrl+V` copy/cut/paste (folders recursively,
  copying into the same folder gives a `(copy)` name), `F2` renames, `Delete` moves to
  the freedesktop Trash (`~/.local/share/Trash/{files,info}` with `.trashinfo`),
  `Shift+Delete` deletes permanently. Delete/Trash ask for confirmation first; `Esc`
  cancels.
- **Right-click menus:** on an icon (Open, Rename, Copy, Cut, Move to Trash, Delete
  Permanently…), on empty desktop (New Folder, New File, Paste, Select All, Sort Icons,
  Open Terminal, Settings). Right-click menus also work on the taskbar, pinned tiles,
  window tiles, tray, clock and window title bars. Navigate with Up/Down/Return, click an
  item, click outside or press Esc to close.

## Windows

Floating and tiled windows get a Polaris title bar with minimise, maximise/restore and
close buttons; dragging it moves the window and right-clicking opens the window menu.
Clients that draw their own header/tab strip (browsers, and header-bar apps such as
Lyra and Orion) keep it: Polaris hides its title bar automatically, so there is only one
header, and their own drag/resize requests still move and resize the window. This works
for explicit client-side decoration requests, for GTK3 apps that never bind
`xdg-decoration` (Polaris recognises their client-side shadow margins), and for X11
apps that declare `_MOTIF_WM_HINTS` without a title decoration, including apps that
add or remove the hint while running. Apps that ask for server-side decorations (or
plain clients with no CSD margins) keep the Polaris title bar. Floating windows honour client minimum and maximum size limits from both
xdg-shell and X11 size hints across interactive edge resizing, `polaris-ctl resize`
and initial placement; the outer frame size (including the Polaris title bar) is clamped
while the opposite edge stays fixed when dragging from the left or top. The outer 8 px
of any floating window resizes from that edge — including the top border over a Polaris
title bar (except over the window buttons) — and the resize cursor appears on window
borders even when the app has set its own pointer cursor.

### Tiling

Tiling is per workspace: `Super+T` (or `polaris-ctl tiling on|off|toggle`) toggles it
and applies to tiled, non-floating windows. Tiled windows drop the compositor title bar,
so their content is the whole tile. The `tiling_layout` key picks how the work area is
split (default `dwindle`):

- `dwindle` — Hyprland-style split: the first window takes half of the work area along
  its longer side, and each next window repeats on the remaining half.
- `master-stack` — one master column on the left (`tiling_master_size`, default 55%)
  and the other windows stacked on the right.
- `columns` — equal-width vertical columns.
- `grid` — near-square grid filled row by row.

While the focused window is tiled, `Super+Arrows` move focus to the nearest tile in
that direction and `Super+Shift+Arrows` swap the focused tile with that neighbour; the
layout is recomputed in one linear pass without allocating, and tiles whose box did not
change are left untouched. In floating mode the same keys keep their snap, maximize and
minimize behaviour. The focus and swap keys are configurable actions, and the compositor
also accepts `polaris-ctl focusdir left|right|up|down` and `swapdir left|right|up|down`.

## Taskbar, start menu and panel

### Taskbar (`polaris-bar`)

Lives along the bottom edge by default (`bar_height = 45 * ui_scale`). Two styles are
available with `taskbar_style = modern|classic` (default `modern`; changes apply live):
`modern` is a floating rounded glass pill with a Polaris-star Start button, rounded app
tiles, smooth hover fades and drawn status glyphs (battery, network, volume); `classic`
is the previous full-width boxy strip with text tray labels. The floating pill paints a
soft layered drop shadow and a subtle inner bottom shade for depth; hovered controls get
a translucent pill with a thin outline, while the active app tile keeps its accent fill,
outline and bottom indicator. Icons share one square size and padding and are drawn
crisp at every `ui_scale`. The taskbar is icon-only by default (`bar_labels = off`);
`bar_labels = on` adds text labels in the modern style (classic is always icon-only).

- **Start button**: opens the start menu (`polaris-launcher --menu`).
- **Pinned apps**: show the app's real icon from the installed icon theme (a letter tile
  when no icon exists; Settings falls back to `preferences-system` or a drawn gear);
  click to launch, drag to reorder (`pin-order`), right-click for the Open / Unpin from
  taskbar menu, middle-click to spawn another instance. Pin/unpin with
  `polaris-ctl pin|unpin <desktop-id>`. **Settings** (`polaris-settings.desktop`) is
  pinned by default on first run; an existing pinned file or `pinned =` key overrides
  the default, and unpinning it is remembered.
- **Window tiles**: current-workspace windows with the app's icon and active highlight;
  click to focus, click the active tile again to minimize, right-click for actions
  (focus/restore, minimize, maximize, fullscreen, float/tile, close).
- **Workspace switcher**: nine dots (centered by default via the `workspaces` token in
  `bar_arrangement`); click a dot to switch workspace. Hide it with
  `workspace_switcher = off` (also in Settings → Taskbar → Items).
- **Notification bell**: always shown on the right side of the bar (before the tray); a
  red dot marks unread notifications and the tooltip shows `Notifications (N)`. Left click
  opens the notification panel.
- **Quick Settings button**: a dedicated sliders glyph next to the bell, separate from the
  status items; left click opens the Quick Settings panel. Saved `bar_arrangement` files
  from older versions that lack the `quick` token get it appended to the right zone
  automatically.
- **Clipboard button**: a clipboard glyph between the mesh indicator and the clock (the
  `clipboard` `bar_arrangement` token; attached automatically to the right zone for older
  saved arrangements). Left click opens or closes the docked Clipboard history panel; right click opens the
  tray menu. It is also present on the right side in the Classic taskbar style.
- **Tray items** (volume, network, battery, clock) -> click opens Quick Settings; clock
  opens the calendar. Sources that are missing are hidden rather than showing fake data.
- **StatusNotifierItem tray** — running apps that export a StatusNotifierItem (Electron,
  Qt, GTK indicator apps) register with the compositor's built-in watcher/host
  (`org.kde.StatusNotifierWatcher`); the bar draws each item's icon, up to
  `BAR_SNI_VISIBLE` (4) chips plus an overflow chip that opens the tray menu. Left click
  activates the item; right click opens the item's dbusmenu dropdown when it exports one
  (separators, disabled entries, checkmarks for toggles, submenus entered with click or
  Right and left with Esc or Left) and falls back to
  the item's `ContextMenu` otherwise. Icons come from `IconThemePath`, a bounded
  `IconPixmap` (cached as PNGs under `$XDG_CACHE_HOME/polaris/tray-icons/`) or the
  theme icon name. Huge menus are capped: 96 entries are cached and each page shows 18
  entries plus `+N more`. A single entry can also be triggered through IPC
  (`polaris-ctl tray menu <service> <item-id>`). Without a session D-Bus the tray stays
  empty.
- **Media pill** — while an MPRIS player is Playing or Paused, a pill left of the tray
  shows the track title and artist with a play/pause note glyph; clicking it toggles
  play/pause. Metadata is pushed from the compositor's event-driven MPRIS bridge (no
  polling) and can be inspected with `polaris-ctl media status`.
- **Album art** — when a player reports local cover art (`file://` URL), the
  compositor decodes it with a size limit (file <= 8 MiB, longest side <= 512 px),
  caches the result under `$XDG_CACHE_HOME/polaris/media-art/` and both the Quick
  Settings media card and the lock screen media card show it. Remote `http(s)` art is
  never fetched; those cards fall back to a built-in glyph.
- **Show-desktop strip** at the right edge: minimize/restore all windows.
- Hover tooltips work on icon/tile labels. The bar polls config mtime every 2 seconds and
  updates the clock/status every few seconds.

`bar_position = bottom|top|left|right`, `bar_alignment = center|left|right` are config keys. Right-click the taskbar and choose **Taskbar Settings...** (or run `polaris-ctl panel taskbarsettings`) to open **Settings → Taskbar**; there is no separate taskbar settings window. The **General** tab holds **Length** (Fill the screen / Fit the items / Custom), **Extra panels**, **Visibility** and the bar position/size options; **Look** has **Background** (Default/Opaque/Translucent; applies to the bar and every other Polaris Shell surface, while icons and text stay sharp), **Opacity** and **Backdrop blur**; **Items** has the element switches. The same settings are `bar_visibility`, `bar_length_mode`, `bar_background` and `bar_extra_edges` in the config file.

**Taskbar visibility** (`bar_visibility`, General tab) has four modes:

- **Always visible** (default) — the bar stays on screen and reserves its edge, so tiled and maximized windows do not cover it.
- **Auto-hide** — the bar is tucked off the screen edge and slides back in when the pointer touches a thin strip along that edge. It stays visible while the pointer is on the bar or a bar menu/popup is open, and hides again after the pointer leaves. Windows use the full screen, so hiding never moves or resizes them.
- **Dodge windows** — the bar stays visible until a normal window on the same screen and workspace overlaps its area; it hides after the overlap appears and returns when the window moves away or closes. Windows are not reflowed.
- **Windows go below** — the bar never hides, but normal windows are allowed to cover it; it reappears when they move away.

In every mode a fullscreen window covers the bar. Auto-hide and Dodge use `bar_hide_delay_ms` (0–5000 ms, default 300; **Hide delay** is in Advanced mode) and a short slide when `animations = on` (instant when animations are off). The legacy `bar_autohide = on` still works and selects **Auto-hide** (and saving Auto-hide writes `bar_autohide = on` for older tools). The Nova start menu, app launcher, Quick Settings/calendar panels, notifications, OSD, context menus and desktop icons always open clear of the bar edge in every mode, so they are never drawn underneath the taskbar.
If the bar exits unexpectedly the compositor restarts it at most five times in a rolling
minute, then waits and retries.

### Start menu and launcher (`polaris-launcher`)

The start button (or a quick tap of `Super` under 250 ms) opens the **start menu**; holding `Super` does not open it on release, so it is safe to hold for shortcuts or Super+click.

Two start menu styles are available, chosen by `start_menu_style = auto|nova|orbit`
(default `nova`, the compact Menu 11 layout; also Settings → Layout → Start menu style):

- **Nova** — the compact Menu 11-style two-column menu (640×440 logical px) inspired by
  Plasma's "Menu 11 Enhanced" arrangement: search field and calculator strip at the top, a
  **Pinned (N)** tile grid on the left (4 columns, up to 12 visible), **Recent** (up to 4
  recently launched apps) and a scrollable **All apps** list on the right; app rows and
  tiles show real application icons from the installed icon theme (letter badge when no
  icon exists), and a footer
  with a user chip (avatar initial + username; click opens Settings) plus Log out /
  Suspend / Reboot / Power off buttons. It opens centred over the start button (above the
  bar when the bar is at the bottom, below it at the top; beside the bar and vertically
  centred on the button for left/right bars) and clamps to the screen/work-area border so
  it never overflows when the start button sits near an edge.
- **Orbit** — the floating, centred launcher card (620×480 for the menu, 620×400 for the
  compact apps launcher) with search, pinned tiles, all-apps list and power footer.
- `auto` picks **Nova** when the bar is at the bottom and **Orbit** otherwise.

In **Nova**, right-clicking an application item (a pinned tile, a Recent row, or an
All apps/search result row) opens a small in-menu context menu anchored near the pointer
with **Open** and **Pin to taskbar** (or **Unpin from taskbar** when already pinned).
Pinning updates the taskbar immediately and shows a confirmation in the status strip.
You can also press and drag a Nova application item; past a small threshold a pill with
the app name follows the pointer and the taskbar highlights. Releasing over the taskbar
pins the app and closes the menu; releasing elsewhere cancels. A plain click without
dragging still launches the app. Orbit keeps its existing click behaviour and ignores
right-clicks on application rows.

Search, selection and launch work the same in both styles: an empty query shows the
sections, typing filters apps and hides the headings, and clicking a tile/app or using
the arrow keys + `Return` launches it. `BackSpace` edits the query, `Esc` clears/closes,
mouse wheel scrolls. Entries with `NoDisplay`, `Hidden`, a non-`Application` `Type`, an
unresolvable `TryExec`, or an `OnlyShowIn`/`NotShowIn` that excludes
`XDG_CURRENT_DESKTOP` are skipped (user dirs shadow system ids). A built-in **Settings**
entry is added when no `polaris-settings.desktop` is installed. No matches shows
`No applications match`.

The **Recent** list is fed by the compositor: each successful desktop launch is recorded
(most recent first, de-duplicated, at most 12 ids) in
`$XDG_STATE_HOME/polaris/recent-apps`, written atomically; the launcher shows the newest
four still-installed entries.

A single click on a power button sends `power <action> --ask` and closes the menu on
success, opening the centred compositor confirmation card: **Confirm** runs the
action, while **Cancel**, `Esc`, `Enter` or the 15-second countdown cancelling it
leaves everything unchanged. Log out exits Polaris after confirmation;
suspend/reboot/poweroff require `systemctl`.

`Super+D` (or `polaris-ctl launcher open|toggle`) opens the compact **apps launcher** with
the same search and list.

With `launcher_calculator = on` (default), typing an arithmetic expression such as
`12*(3+4)` into the search field shows a `= 84` result strip above the app results.
Enter copies the result to the clipboard and closes the launcher (the expression supports
`+ - * / % ^ ( )` and unary minus). Toggle it in Settings → Apps → Launcher calculator or with
`set-config launcher_calculator off`.

### Extras: previews, overview, snap picker, hot corners and gestures

These helpers are opt-out extras; each has its own key (default `on`) and a switch on its
logical Settings page (Taskbar → Items for workspace dots, Windows → Tiling for the snap
picker, Windows → Focus for Alt+Tab previews and the overview, Shortcuts → Hot corners,
Mouse & Keyboard → Touchpad → Touchpad gestures, Power & Session → Restore session,
Apps → Launcher calculator). Overlay buffers and screenshots are created only while an
overlay is open and released when it closes, and no timers run for them at idle. Turn
one off when you do not want it — nothing else changes.

- **Alt+Tab window previews** (`alt_tab_previews`): pressing `Alt+Tab` (or the bound
  `switch-windows` chord) opens a card switcher with a screenshot of the workspace,
  window thumbnails and titles; Tab/Shift+Tab moves the selection, Enter, a click or
  releasing the modifier commits, Esc cancels. With it off, `Alt+Tab` switches windows
  immediately. `Super+grave` cycles windows of the same application.
- **Workspace overview** (`workspace_overview`, `Super+Tab`, `Super+O` or top-left hot corner, or a
  3-finger swipe up): a 3×3 grid showing each workspace with its windows and tiling
  layout; arrow keys select, Enter or a click switches workspace, Esc closes.
- **Snap layout picker** (`snap_layout_picker`, `Super+P`): Columns, Rows and Quadrants
  cards; click a zone to snap the focused window there, Esc cancels.
- **Hot corners** (`hot_corners`): top-left opens the overview, top-right opens the
  launcher. A corner stays latched until the pointer moves about 56 px away.
- **Touchpad gestures** (`touchpad_gestures`): a 3-finger horizontal swipe switches
  workspace, a 3-finger swipe up opens the overview.
- **Session restore** (`session_restore`): on graceful exit Polaris writes the eligible
  normal windows (not Settings/transient popups) atomically to
  `$XDG_STATE_HOME/polaris/session`; on the next start it reopens their apps and restores
  workspace and geometry. Saving is non-blocking and skips unchanged content, so moving
  or switching workspaces stays responsive even when the disk is busy or an app is
  frozen. Turning it off stops both saving and reopening.
- **Bar workspace switcher** (`workspace_switcher`): the nine-dot switcher described
  under Taskbar.
- **Calculator in the launcher** (`launcher_calculator`): the `= result` strip described
  under Launcher.

Overlays can also be driven over IPC:
`polaris-ctl extras [status|alt-tab|alt-tab-reverse|overview|overview-close|snap-picker|snap-close|close]`.
`extras status` prints `extras closed` or `extras <mode> selected <n> hover <n>`.

### Quick settings, notifications and calendar (`polaris-panel`)

Opened from the taskbar Quick Settings button, tray items, clock, notification bell or the
context menu:

- **Quick settings** (`polaris-panel --mode quicksettings`): a **media card** at the top
  (hidden when no track is active) with a glyph placeholder cover, title/artist and
  previous / play-pause / next buttons that send `media prev|play-pause|next` (disabled
  when the player reports it cannot do them); then date/time, Volume/Network/
  Battery tiles (refreshed every 5 seconds, showing unknown/unavailable cleanly), two real
  **Volume** and **Brightness** sliders (click or drag the track; values come from IPC
  status first, volume falls back to `wpctl`/`pactl`, brightness to sysfs) that send
  throttled `volume set <pct>` / `brightness set <pct>` IPC while dragging, three toggle
  cards — **Wi-Fi** (on/off, shows the connected SSID when on), **Bluetooth** (on/off) and
  **Power mode** (cycles the available power profiles) — Show Desktop, Calendar, Settings
  buttons, and Log out / Suspend / Reboot / Power off buttons. Each power button sends
  `power <action> --ask` and closes the panel, so one click opens the centred power
  confirmation card described under [Idle, lid and power](#idle-lid-and-power). With `quicksettings_clipboard = on`
  (off by default) a fourth **Clipboard** quick action appears and the quick-action row
  becomes a 2×2 grid; clicking it closes the panel and opens (or focuses) the existing
  `polaris-clip` history window.
- **Notifications** (`--mode notifications`): cards grouped by app with a count header,
  per-notification dismiss (×) and **Clear all** (both remove the stored history entry),
  and a **Do not disturb** toggle; the list refreshes every 1.5 s while the panel is open.
- **Calendar** (`--mode calendar`): month title, time, `< Today >` navigation, a
  Monday-first month grid, and footer buttons for Quick settings/Settings.

The panel window maps immediately, and external probes (`wpctl`, `nmcli`,
`bluetoothctl`, `powerprofilesctl`) run on the first loop pass afterwards, so a slow tool
never delays the panel appearing; clicks made while probes are still running are queued
and applied when they finish. The Wi-Fi, Bluetooth and Power mode cards use `nmcli`
(NetworkManager), `bluetoothctl` (BlueZ) and `powerprofilesctl` (power-profiles-daemon)
when installed and only run a changing command when you click a card. Their state is read
once when the panel opens, right after each action and at most every 30 s while a
normal panel stays open, with a short timeout (1.5–3 s) and fixed English (`LC_ALL=C`)
parsing so a slow or stuck tool never blocks the panel for long. Without these tools the
card shows `Unavailable` and clicking it tells you what is missing; a failed toggle keeps
the old state and reports the error in the footer. The Calendar and Notifications panels
do not run these toggle probes; notifications and DND are polled every 1.5 s and status
every 5 s.

Outside click or `Esc` closes the panel and returns focus; `polaris-ctl panel
[quicksettings|notifications|calendar|close]` works too.

## Settings (`polaris-settings`)

Settings is pinned on the taskbar by default, appears in the launcher/start menu, and is
available from the desktop, taskbar and tray right-click menus. Run `polaris-settings`
inside the Polaris session for the graphical settings window. Everything is in one
window: a sidebar switches between thirteen pages, pages with many options have tabs
under the header, and the search box at the top filters settings by page name, setting
name or description. The `Normal` / `Advanced` switch in the content header (keyboard
`m`; persisted as `settings_advanced`) controls how many rows are shown: Normal keeps the
common options, while Advanced adds the `[Adv]` rows (and shows the System page). Search
only matches rows visible in the current mode.

The window opens at 760×560 logical content units (times `ui_scale`) and is resizable
and maximizable like any normal window. The whole layout (sidebar, controls and text)
scales to fit the window: it shrinks down to a legibility floor of 0.55 and grows up to
2.0 on large or maximized windows, so the content always fills the frame. The normal
(non-maximized) size is remembered in `$XDG_STATE_HOME/polaris/settings.window` and
restored next time; maximizing never overwrites it, and the window cannot be shrunk
below its 418×308 minimum. The page body is clipped above the footer, so no row or card
can draw over the footer strip.

| Page | Tabs and what it changes |
| --- | --- |
| Layout | layout cards (Nova, Orbit, Custom) and `start_menu_style` |
| Appearance | **Theme**: window theme cards (White, Black, System default), palette tiles and the **Accent colour** picker (`accent_color`); **Effects**: window `glass`, `glass_strength`, `animations`, `reduced_motion`, `blur_mode`, `window_solid_fullscreen` (**Solid when fullscreen**); Advanced `blur_passes`, `blur_radius`, `menu_radius`, `menu_opacity`; **Fonts & icons**: `font`, `icon_theme`, `app_icon`, `cursor_theme`, `cursor_size`; **Shell**: independent Polaris Shell White/Black cards, Shell palette tiles and `shell_accent_color`, `shell_glass`, `shell_glass_strength`, `shell_blur`, `shell_opacity`, `shell_background` |
| Wallpaper & Desktop | `wallpaper`, Choose wallpaper… picker, `wallpaper_fit`, `desktop_icons`; Advanced `desktop_icon_size`, `desktop_auto_arrange` |
| Taskbar | **General**: `taskbar_style`, `bar_position`, `bar_alignment`, `bar_height`, `bar_floating`, `bar_visibility` (Always visible / Auto-hide / Dodge windows / Windows go below); Advanced `bar_hide_delay_ms` (**Hide delay**), `bar_length`, `bar_length_mode`, `bar_extra_edges`, `bar_per_screen`; **Look**: `bar_icon_size`, `bar_labels`; Advanced `bar_margin`, `bar_radius`, `bar_spacing` (background, opacity and backdrop blur moved to Appearance → Shell); **Items**: Edit taskbar, `bar_show_*`, `clock_seconds` and `workspace_switcher` switches; Advanced `bar_grouping`, `bar_arrangement` |
| Windows | **General**: `window_titlebar`, `window_borders`, `window_shadows`; Advanced `window_button_order`, `window_transparency`, `window_radius`, `window_animation_ms`; **Tiling**: `tiling`, `tiling_layout`, `tiling_master_size`, `gaps`, `new_window_placement`, `snap_layout_picker`; **Focus**: `focus_new_windows`, `focus_popups`, `focus_stealing`, `focus_rise_delay_ms`, `alt_tab_previews`, `workspace_overview`; Advanced `focus_policy`; **Rules**: `window_rules` |
| Display | `output_scale` (staged; see below), `ui_scale`, `night_light`, `night_light_temp`, `night_light_from`, `night_light_to` |
| Mouse & Keyboard | **Mouse**: `pointer_speed`, `pointer_accel`, `mouse_natural_scroll`, `scroll_factor`; **Touchpad**: `touchpad_natural_scroll`, `touchpad_tap_to_click`, `touchpad_tap_drag`, `touchpad_dwt`, `touchpad_gestures`; **Keyboard**: `keyboard_layout`, `keyboard_repeat_rate`, `keyboard_repeat_delay` |
| Shortcuts | `modifier`, `hot_corners` and the rebindable Polaris shortcuts, including Lock screen (`lock`), screenshots and clipboard history |
| Notifications | `notifications_dnd`, `notifications_timeout`, `notifications_position`, `notifications_style`, `notifications_urgency`, Clear notifications; Advanced `notifications_opacity`, `notifications_width`, `notifications_radius`, `notifications_shadow` |
| Quick Settings & OSD | `quicksettings_clipboard`, clipboard history view/clear, screenshot, screenshot area; Advanced `osd`, `osd_opacity`, `osd_radius` |
| Apps | `default_browser`, `default_file_manager`, `default_editor`, `terminal`, `autostart`, `launcher_calculator`, `pinned` |
| Power & Session | `blank_timeout`, `idle_timeout`, `suspend_timeout`, `lid_action`, `lock_enabled`, `lock_quote`, `lock_show_monitor`, `lock_show_session`, `lock_show_power`, `session_restore`, Log out, Suspend, Reboot, Power off |
| Lock Screen | layout editor: preview with drag/resize cards on a snap grid, show/hide Monitor, Session, Quote and Media cards, background/foreground/accent colours, opacity, corner radius, font scale, grid snap, Show media / Show caps / Show stats switches, Save, Undo and Reset |
| System | Advanced only: `xwayland`, `frame_log`, About |

- **Editing rows** — click a row to select it. `Left`/`Right` (or clicking the left/right
  half of the value cell) adjust numbers and enums; the mouse wheel scrolls the list
  (`Up`/`Down` selection, never changing a value); switches and action rows activate with
  `Enter`/`Space` or a click on the value; text rows open an inline editor (`Enter`
  saves, `Esc` cancels, `Backspace` deletes); keybinding rows capture the next key press
  (`Esc` cancels). Rows that change a number or scale show a slider with a number box:
  drag or click the slider, or click the number box and type an exact value.
- **Accent colour picker** — on Appearance → Theme, click the Accent colour swatch to
  open the picker. Click the saturation/value square and the hue strip to choose a colour
  (applied live), then **Apply** (or `Enter`) to keep it. **Use palette** clears the custom
  colour so the palette accent is used again; `Esc` or a click outside closes the picker
  and keeps what is already applied.
- **Reset page** — the button at the top right of every page restores every setting on
  that page (all of its tabs, including hidden Advanced rows) to its default. It does not
  touch other pages. On Display, resetting `output_scale` is staged like any other edit
  and still needs Apply/Keep.
- **Theme cards and palette tiles** — three cards pick **White**, **Black** or
  **System (default)** and preview the active palette (System shows a split light/dark
  preview). Palette tiles — Default, Cobalt, Bloom, Ember, Moss, Deep Black, Deep Red and any theme
  files you add — each show three overlapping dots (background alt, dim foreground,
  accent). Cards and tiles have a fixed size and wrap onto new rows when the window is
  narrow. Click a card or tile to apply it; changes recolour Settings at once and the rest
  of Polaris on reload/next open. See [Themes](#themes).
- **Window rules** — the `window_rules` key holds one line of rules separated by `;`, each a
  comma list of clauses. Match clauses: `app_id=`, `title=` or `role=` with case-insensitive
  `*` and `?` globs (at least one is required). Action clauses: `float`, `tile`,
  `maximize`, `no-titlebar`, `opacity=10..100`, `transparency=0..80`, `blur=on|off`,
  `workspace=1..9`, and initial geometry `x=`, `y=` (relative to the work-area origin),
  `w=`, `h=` (pixels; clamped to the work area, minimum 50x40). Example:
  `window_rules = app_id=firefox, float, x=40, y=30, w=900, h=600; title=*Picture in Picture*, float, no-titlebar, opacity=90`.
  Later matching rules override earlier ones; geometry implies floating unless `tile` is
  given, `maximize` wins over floating, and `tile` only applies when the target workspace
  has tiling on. `transparency` lowers window opacity the same way as the global key
  (later of `opacity`/`transparency` wins); `blur=on` forces the GPU backdrop blur on
  even when global glass is off, and `blur=off` disables it for that window. Placement
  rules run when a window opens; `no-titlebar`, `opacity`, `transparency` and `blur`
  also refresh on open windows when the config reloads. Invalid clauses are ignored with
  a warning in the log. Edit the line in Settings → Windows → Rules or with
  `polaris-ctl set-config window_rules '...'`.
- **Solid when fullscreen** — Appearance → Effects → **Solid when fullscreen**
  (`window_solid_fullscreen`, on by default) makes a fullscreen window fully opaque and
  removes its backdrop blur. Transparency and blur come back when the window leaves
  fullscreen, and the rule applies to windows matched by a `window_rules` entry as well.
- **Layout cards** — Nova (bottom taskbar) and Orbit (top bar with tiling) apply a bundle
  of bar/tiling keys in one click; Custom lights up when the current values match no
  preset. Changing a preset key by hand switches the active card to Custom.
- **Display changes (Apply / Keep / Revert)** — editing **Display scaling**
  (`output_scale`) on the Display page only *stages* the value: nothing is sent to the
  compositor and no config file is written yet. A banner appears ("Display changes
  pending") with **Apply** and **Revert** buttons; `Revert` (or `Esc`) discards the
  staged edit without closing the window. Pressing **Apply** (or `Enter`) sends the staged
  value to the compositor and starts a 15-second **"Keep these display changes?"**
  countdown. The compositor itself shows a centred modal card on top of every window, at
  a constant physical size on every output scale, with a progress bar and **Keep** /
  **Revert** buttons; the Settings banner also counts down and its primary button becomes
  **Keep changes**. Press **Keep** (or `Enter`) to confirm, or **Revert** (or `Esc`) to roll
  the display scale back to the last kept value immediately. If the countdown reaches zero
  the compositor reverts the change automatically. Closing the Settings window (`Esc` is
  captured as Revert while pending, the title-bar close button, or `polaris-ctl close`),
  SIGTERM/SIGINT/SIGHUP, or pressing **Revert** while waiting for Keep also revert it. The
  prompt is modal: while it is visible, clicks and keys go to the prompt (Enter keeps, Esc
  reverts), not to the window underneath. Editing again while the countdown is running
  keeps the original backup; the new edit stays staged until the next Apply. Everything
  else on the Display page and other pages saves immediately.
- **Keyboard shortcuts on Display** — while an edit is pending or waiting for Keep:
  `Enter` applies or keeps, `Esc` discards or reverts; the footer shows the active hint.
- **Search** — press `/` (or click the search box), type one or more words (`night temp`,
  `default browser`); every word must match the page name, setting label or description.
  Results cover every visible row on every tab of the current mode. `Up`/`Down` choose a
  result, `Enter` jumps to the row (switching to its page and tab), `Esc`/`Backspace`
  clear the search.
- **Notifications and Quick Settings & OSD** — action rows send IPC commands to the
  compositor (`Clear notifications`, `Show clipboard history`, `Clear clipboard history`,
  `Take screenshot`, `Screenshot area`); the footer reports the result.
- **Lock screen** — Power & Session has a `Lock screen` switch (`lock_enabled`, off by
  default), the `Screen blank after` row (seconds idle before displays blank, key
  `blank_timeout`; 0 = never), the `Lock after` row (seconds idle before
  locking, key `idle_timeout`), the `Suspend after` row (seconds idle before suspending,
  key `suspend_timeout`), a
  `Lock quote` text row and switches for the lock screen's system monitor card, session
  card and power menu (`lock_quote`, `lock_show_monitor`, `lock_show_session`,
  `lock_show_power`); `Lock background` picks a separate lock-screen image
  (`lock_background`, empty = desktop wallpaper) with `lock_background_fit`
  (`cover`/`contain`/`stretch`/`center`/`tile`), `lock_background_dim` (0-90 percent)
  and `lock_background_blur`; Shortcuts has a `Lock screen` row (default `Shift+L`, i.e.
  `Super+Shift+L`). Changing `lock_enabled` in the running session only logs that it
  takes effect after Polaris is restarted; see
  [Idle, lid and power](#idle-lid-and-power).
- **Lock Screen page** — a visual editor for the lock screen layout. The preview shows
  the lock seal and the four cards (Monitor, Session, Quote, Media); click a card to
  select it, drag to move it or drag the corner handle to resize it (snapped to the
  grid; arrow keys nudge by one step), and use the visibility buttons to show or hide
  cards. The style controls set background, foreground and accent colours, card
  opacity (0.4–1.0), corner radius (0–40), font scale (0.75–1.5), grid snap, and the
  Show media / Show caps / Show stats switches. **Save** writes
  `~/.config/polaris/lock-layout.json` atomically (0600) and reports the result in the
  footer; **Undo** steps back through edits since the last save; **Reset** restores the
  defaults. The lock screen reads this file when it starts, so changes apply at the
  next lock; a missing, unreadable or corrupt file falls back to the built-in layout
  without breaking unlock.
- **Custom lock cards** — the Lock Screen page also adds your own cards
  (**New custom:** Text, Quote, Notes, Image, Clock, Stat, Timer, Weather, Alerts;
  up to 8). A selected custom card gets its own **Title**, **Content**, **Colour**
  (#rrggbb or empty for the theme text colour) and **Backdrop** (blur) controls,
  plus **Dup** / **Delete**; the style sliders then edit that card's opacity, corner
  radius and font scale. Content is plain text only — never commands, scripts or
  markup. Types: **Text / Quote / Notes** show the text; **Image** loads a local
  picture (GIFs show their first frame) with a bounded loader; **Clock** shows the
  time, date or both; **Stat** shows one system value (cpu, memory, disk, battery,
  uptime, net); **Timer** counts down to YYYY-MM-DD HH:MM[:SS] or a daily HH:MM:SS;
  **Weather** is a manual note (no network access); **Alerts** shows the number of
  notifications in Polaris's notification centre. Custom cards draw above the fixed
  cards and can be moved, resized and nudged like them.
- **System power rows** — Log out, Suspend, Reboot and Power off send
  `power <action> --ask` on the first `Enter`/click and open the centred compositor
  confirmation card; the footer shows "Confirm <action> in the Polaris prompt".
- **Saving** — edits other than the staged Display scaling are sent to the running
  compositor via `set-config` and written to the config file; if no compositor is running
  the settings app writes the file directly. Offline edits apply the next time Polaris
  starts. Display scaling is staged and written only when you press Apply; the compositor
  keeps the pre-Apply backup and restores it on Revert, timeout, or Settings closing
  while unconfirmed. Footer messages use the setting's plain name, never its config key.
- `polaris-settings --print` prints every current setting and keybinding.
- `polaris-settings --section NAME` opens the window on that page (case-insensitive;
  aliases: `Personalization` = Appearance, `Wallpaper` = Wallpaper & Desktop, `Bar` =
  Taskbar, `Input` = Mouse & Keyboard, `Keybinds` = Shortcuts, `Services` = Quick
  Settings & OSD, `System` = Power & Session).

`Esc` closes the window when you are not editing, searching, in the colour picker, or
holding unconfirmed Display changes (then it discards or reverts them instead); the title
bar close button works too.

## Media keys, OSD and services

All of these are handled by the running `polaris` process; nothing is a separate daemon.

### Volume and brightness (Phase C3)

The hardware media keys are consumed by the compositor while Polaris is running,
including while the session is locked (the keys are not sent to the lock screen, so they
never touch the password prompt, and the OSD card is drawn above the lock surface):

| Key | Action |
| --- | --- |
| `XF86AudioRaiseVolume` / `XF86AudioLowerVolume` | change output volume by 5% |
| `XF86AudioMute` | toggle mute |
| `XF86MonBrightnessUp` / `XF86MonBrightnessDown` | change backlight by 5% |

Volume uses `wpctl` (PipeWire) when present, otherwise `pactl` (PulseAudio/PipeWire
pulse compatibility). Missing tools, no default sink, or a command error is reported at
debug level and leaves state alone; the compositor keeps running. `volume up` while muted
unmutes.

Brightness reads `/sys/class/backlight` (the first device with readable
`max_brightness` and `brightness`). Writes go through logind's D-Bus method
`org.freedesktop.login1.Session.SetBrightness("backlight", device, value)` so no root is
needed; if the system bus/logind is unavailable it falls back to writing the sysfs file
when that file is writable. Brightness is clamped to `1..max_brightness`, so repeated
"down" presses never turn the panel completely dark; `set 0` reports 0% while writing the
safe minimum 1.

Every change shows a small on-screen display card at the bottom centre of the work area
for 1.5 seconds: a compact rounded dark card (208×48 × `ui_scale`) with only the
volume/brightness icon, a percent number and a progress bar. The volume icon's wave arcs
and the brightness sun's rays lengthen with the percentage; mute shows an X, `0%` and an
empty bar (the stored level is kept for unmuting). It follows `ui_scale` and re-renders
live if settings change while visible. `osd = off` suppresses the card (volume and
brightness still change; a visible card hides at once), `osd_opacity` (30–100, default
85) sets the tint opacity and `osd_radius` (0–32, default 14) the corner radius. No audio or
backlight command runs at startup or while idle; `run_capture` helpers are short-lived
child processes with a 400 ms timeout.

The same actions over IPC:

```sh
polaris-ctl volume up|down|mute|set 0-100
polaris-ctl brightness up|down|set 0-100
```

Invalid arguments return a usage error. Unavailable audio/backlight returns
`err volume unavailable` / `err brightness unavailable`.

### Notifications

Polaris provides the standard `org.freedesktop.Notifications` D-Bus service while
running (when the name is free), so `notify-send` and desktop apps work. It supports
`GetCapabilities` (body only), `GetServerInformation`, `Notify`, `CloseNotification` and
emits `NotificationClosed`.

- New notifications appear as up to three stacked glass cards in the corner chosen by
  `notifications_position` (`top-right` default, `top-left`, `bottom-right`,
  `bottom-left`). The default `notifications_style = card` has a rounded accent badge with
  the first letter, app name, title and body; `compact` is a narrower card with a slim
  accent rail and shorter text. Urgency level 2 uses the urgent accent; new cards slide in
  from their edge when animations are on.
- Screenshot notifications (`Screenshots` app) include a preview thumbnail rendered in
  the card; the capture first flashes and shrinks from its source rectangle into that
  thumbnail when animations are on.
- Sender expiry is capped at 60 seconds. When a sender does not specify a timeout,
  `notifications_timeout` applies (seconds, default `5`; `0` keeps the card open until
  dismissed). Apps that send their own timeout keep it.
- `notifications_urgency` filters popups: `all` (default), `normal` (skip low-urgency
  notification popups) or `critical` (only urgency-2 popups). Filtered notifications still
  enter history and are not sent a closed signal until dismissed.
- Click a card to dismiss just that popup; its history entry stays. `Esc`/outside clicks
  do not dismiss popups.
- History keeps the last 8 notifications in memory (`state.json` records timestamps, app,
  title, body, urgency); it is never written to disk. The bar always shows a bell icon
  with a red dot while unread notifications exist (never a title); click it to open the
  notifications panel.
- **Appearance** (Advanced settings or config): `notifications_opacity` (30–100, default
  85) sets the card tint opacity, `notifications_width` (0–560 logical px, default 0 =
  auto: 336 card / 264 compact) fixes the card width, `notifications_radius` (0–32,
  default 12) rounds the corners, and `notifications_shadow = off` removes the soft
  shadow. Changes apply live on config reload.
- **Do not disturb** (`notifications_dnd = on`, Settings toggle, or
  `polaris-ctl set-config notifications_dnd on`) suppresses popups but still stores
  history; turning it on closes currently open popups with reason 2.

- **Notification panel**: the bell opens a panel listing up to 8 cards grouped by app
  with a count header; each card has a dismiss button (×) and there is a **Clear all**
  button and a **Do not disturb** toggle. Dismissing or clearing from the panel removes
  the stored history entry (unlike clicking a popup card, which only hides the popup).
  The panel keeps itself fresh while open (1.5 s polling).

Over IPC: `polaris-ctl notify "Title" ["Body"]`, `polaris-ctl notify $'Title\tBody'`,
`notifications [--json]`, `notifications-clear`, `notifications-dismiss <id>`,
`notifications-dnd` (replies `on`/`off`), and `panel notifications`.

### Clipboard history

The last 8 copied text selections are kept in memory only (never on disk; state.json
stores only `clipboard_count`). Selections are captured from both Wayland clients and
Xwayland X11 applications (whichever client owns the seat selection); the entry survives
the source client exiting; consecutive duplicates are ignored.
Clipboard history is cleared when Polaris exits; Polaris does not install a clipboard
manager daemon.

`Super+V`, the bar's clipboard button, `polaris-ctl spawn polaris-clip`, the launcher or
`polaris-ctl clipboard-show` shows **Clipboard history** as a docked panel, anchored
bottom-right just above the taskbar in the same way as Quick Settings (not a floating
window: it is excluded from tiling, Alt+Tab and the window list). It lists the saved
entries newest first, with a
preview, character count and live refresh while it is open. Selecting a row (`Up`/`Down`,
`Home`/`End`, mouse wheel, then `Enter` or a click) copies it: the entry becomes the
current Wayland selection (owned by the compositor, so it survives the original app
closing) and moves to the top of the list. `Esc`, clicking outside the panel, left-clicking
the bar clipboard button again (which sends `clipboard-toggle`) or `polaris-ctl panel
close` closes it and returns focus to the window you were using. **Clear all** empties
the history and keeps the panel open.

Over IPC: `polaris-ctl clipboard [--json]` lists entries oldest first, `clipboard-view`
prints newest-first lines `<index>\t<length>\t<preview>`, `clipboard-set <index>` makes
that entry the current selection and newest entry, and `clipboard-clear` empties the
history. Previews collapse whitespace, drop control bytes and cut at 160 bytes without
splitting a UTF-8 character.

### Keyboard layouts

`keyboard_layout` takes an xkb layout name or a comma-separated list of up to four
(`keyboard_layout = us,de`; default `us`). Values are trimmed, lowercased and validated;
invalid lists are rejected with a log warning. `Super+Space` (configurable action
`keyboard-layout`, default `space`) switches to the next layout; each switch rebuilds the
keymap for all keyboards. Over IPC: `polaris-ctl keyboard-layout` prints
`keyboard-layout <index>/<count> <name>`, `polaris-ctl keyboard-layout next` advances and
`polaris-ctl keyboard-layout set <index|name>` selects the 1-based index or a layout name
(case-insensitive). `state.json` carries `keyboard_layout`, `keyboard_layout_index`
(1-based), `keyboard_layout_count` and `keyboard_layouts`. Reloading the config keeps the
active layout if it is still in the list, else clamps to the last entry.

### Default apps

`open-path` (desktop icons, context menus and `polaris-ctl open-path`) can route
documents to your own commands instead of `xdg-open`:

- `default_browser` — opened for web documents (`.html`, `.htm`, `.xhtml`, `.xht`).
- `default_file_manager` — opened for directories.
- `default_editor` — opened for text files: common text, source, config and document
  extensions (`.txt`, `.md`, `.c`, `.json`, `.toml`, `.sh`, …), well-known names such
  as `README`, `LICENSE` or `Makefile`, and — for unknown extensions and empty files —
  a bounded 512-byte sniff that accepts text-like content without NUL/control bytes.
  Known images, audio/video, archives, PDFs and office files are never sniffed.

Each value is a command line with optional arguments, for example
`default_browser = firefox --new-window` or `default_editor = "code" --wait`. It is
split without a shell (quotes and backslash escapes work) and the opened path is
appended as one separate argument, so spaces, quotes or `$(...)` in file names are
harmless. Defaults are empty, meaning `xdg-open` is used exactly as before. If the
configured program is missing from `PATH`, Polaris logs a warning and falls back to
`xdg-open` for that file.

Set them in the config file, or with
`polaris-ctl set-config default_browser "firefox --new-window"`. Set an empty value
(`polaris-ctl set-config default_editor ""`) to clear one. Commands must be a single
line under 256 characters; invalid values are rejected and leave the old value in place.
`.desktop` files keep running their `Exec` line (and `Terminal=true` keeps using the
`terminal` key).

### Night light

- `night_light = off|on|auto` (default `off`): `on` always draws the warm layer,
  `auto` draws it only between `night_light_from` and `night_light_to`, `off` never.
- `night_light_temp = 1500..6500` Kelvin (default `3500`): lower is warmer, `6500` is
  neutral (no visible tint). Values outside the range are clamped.
- `night_light_from` / `night_light_to` in `HH:MM` local time (defaults `19:00` /
  `07:00`). The window may cross midnight (`22:00` to `07:00`); `from == to` turns
  the schedule off. `7:05` is accepted and stored as `07:05`.
- In `auto` mode Polaris arms one timer for the next boundary (start or end) and
  re-evaluates only then, so nothing is polled.
- `polaris-ctl night-light` prints `night-light <mode> <active|inactive> <temp>K from
  <from> to <to>`. `polaris-ctl night-light on|off|auto` and `polaris-ctl night-light
  temp <1500-6500>` apply the change and save it to your config file.
- `state.json` includes `night_light`, `night_light_active`, `night_light_temp`,
  `night_light_from` and `night_light_to`.
- Whole-screen and area screenshots leave the tint out so pictures show the real scene
  colours. For testing, starting Polaris with `POLARIS_SCREENSHOT_TINT=1` makes
  captures include the tint.
- The tint is a translucent warm layer above the scene rather than a display gamma
  lookup table: it works on every backend (including software/headless), but dark pixels
  are lifted slightly at the warmest settings and the hardware cursor is not tinted.

### Screenshots

- `Print` or `polaris-ctl screenshot [path]` — whole output.
- `Shift+Print` or `polaris-ctl screenshot-area [path]` — dims the screen for a modal
  drag selection: left-drag selects, live `W × H` badge, accent border/corner ticks,
  right-click or `Esc` cancels, tiny (<4×4) clicks are ignored, selection is clipped to
  the output.
- After a successful capture the screen flashes white briefly, then the captured image
  shrinks from where it was taken into a preview on the "Screenshot saved" notification
  (for area capture, from the selected rectangle). With `animations = off` the flash and
  shrink are skipped and the notification appears immediately.
- `Print`/`Shift+Print` work without Super or Alt; `Ctrl+Print` is left to the focused
  application (handy for terminal copy shortcuts). While the session is locked both
  commands (and their IPC forms) are refused with `err session is locked` so the lock
  screen cannot be captured.
- Without a path, files go to `~/Pictures/Screenshots`, which is created automatically
  (if that cannot be created, `~/Pictures` is tried, then `$HOME`), named
  `polaris-YYYYMMDD-HHMMSS.png` (with a `-1`, `-2`, ... suffix if that name already exists).

### Idle, lid and power

- `lock_enabled = on|off` (default `off`): enables the standard
  `ext-session-lock-v1` lock screen. Polaris only advertises the protocol when it
  starts with `lock_enabled = on`; changing it in a running session (or with
  `polaris-ctl set-config lock_enabled on`) logs that it takes effect after Polaris is
  restarted. Once enabled, `Super+Shift+L` (action `lock`), `polaris-ctl lock` or
  `lid_action = lock` starts the native `polaris-lock` client (searched on `PATH`,
  next to the other Polaris binaries). Only when `polaris-lock` is absent does Polaris
  fall back to `gtklock -d` and then `swaylock` without `-d`.
- **PAM** — the password is verified through PAM. A dedicated service file is
  provided at `contrib/polaris-lock.pam`; install it yourself as administrator with
  `sudo install -Dm644 contrib/polaris-lock.pam /etc/pam.d/polaris-lock`. When
  `/etc/pam.d/polaris-lock` exists as a readable regular file, `polaris-lock` selects
  the `polaris-lock` service automatically; otherwise it falls back to the system
  `login` service (no extra file needed). `--pam-service NAME` overrides the choice.
  Check what will be used after install with `polaris-lock --print-pam-service`
  (prints `polaris-lock` or `login`); the locker also logs `lock: PAM service NAME`
  when it starts. The build and tests never install or modify PAM files.
- **What the lock screen shows** — the active wallpaper/theme with a layout borrowed
  from the Starlit reference (artwork not copied): brand mark top-left, a large clock,
  date and the tagline "Beyond the desktop" with thin side rules top-centre, and the
  seal low-centre with its hint and `^` chevron under it. Compact Polaris Shell cards
  sit in the side columns: `SYSTEM` (CPU with a mini sparkline, memory, disk, network
  rates) in the upper-left, the quote card (your `lock_quote` or the built-in one,
  attributed) bottom-left, and `SESSION` (user@host, uptime, power source) bottom-right
  with a power button in its corner. Click the seal, scroll anywhere (mouse wheel or
  two-finger swipe) or start typing to open the password prompt: the rest of the lock
  screen blurs and dims so only the input stays sharp, and the seal's ambient
  animation pauses while you type. `Enter` authenticates, `Esc` clears the field or
  hides the prompt when it is empty, `Ctrl+U` clears the field, `BackSpace` edits. The password is verified through PAM (default
  service `login`) and is never stored on disk or logged; a wrong password shows a
  generic message and keeps the session locked. System stats refresh every 0.5 s. The
  seal has a slow ambient animation (orbiting rings, drifting markers, twinkling
  constellation) paced to whole display vblanks (30 fps at 60 Hz); the prompt
  slide/fade, power-menu and confirmation-dialog transitions run for 0.2 s. Only the
  seal region (or the `SYSTEM` card when stats change) is repainted on those ticks,
  the animation pauses whenever the prompt is open, and the blurred prompt backdrop
  is cached for the whole focus session with only the prompt region repainted for
  typing/retry, so the animation stays smooth while idle cost stays low. On a real low
  battery (battery present, discharging, no AC, at most 15%) the seal animation pauses
  and only the 0.5 s stats tick repaints; AC power or charging never pauses it. The
  media card (hidden by default; enable `Show media` in the Lock Screen page) shows
  the current title/artist with previous / play-pause / next buttons, and Caps Lock and
  the active keyboard layout are indicated while typing. Unavailable data sources hide
  their rows; `lock_show_monitor`, `lock_show_session` and `lock_show_power` hide the
  cards/power button. The card positions, visibility and style come from
  `~/.config/polaris/lock-layout.json` (see the Lock Screen settings page), as do any
  custom cards you added there: text, quote, notes, image, clock, stat, countdown,
  manual weather note and notification count. A **notes** custom card is edited right on
  the lock screen: double-click it to open the inline editor, type (Enter adds a line,
  BackSpace/Delete/arrows/Home/End/Up/Down edit, Ctrl+U clears), `Ctrl+Enter` or clicking
  outside the card saves it to `lock-layout.json`, and `Esc` cancels without changing the
  stored note. While the editor is open, keyboard input edits the note instead of opening
  the unlock prompt. Custom image cards load local files
  with a bounded loader (animated GIFs cycle; oversized or static GIFs show their first
  frame) and show a paused placeholder on low battery instead of decoding. When shown,
  the power button opens a menu with Suspend, Restart, Power off and Log out; each opens
  a confirmation dialog with a 15-second countdown (`Cancels in N s`). **Confirm**
  runs the action; **Cancel**, `Enter`/`Esc`, or letting the countdown reach zero
  closes it without acting. Confirmed power actions and the media transport buttons
  from the locker
  process are the only mutating IPC accepted while locked.
- **Lock security boundary** — while locked, an opaque backdrop and the locker's
  per-output surfaces cover every layer; compositor shortcuts, menus and OSD are
  bypassed, client seat grabs are cancelled, stale key repeat is stopped, pointer and
  keyboard input go to the locker, and `polaris-ctl` accepts only harmless probes
  (`version`, `status`, `blur-status`, `frame-times`, `confirm-status`, bare
  `keyboard-layout`/`night-light`, `launcher-anchor`) plus the exact confirmed
  `power <suspend|reboot|poweroff|logout> --yes` and
  `media prev|play|play-pause|next` forms from the locker process itself (clipboard,
  notifications, window lists, subscriptions, `tray`, `media status`, other mutations,
  `lock` and screenshots return `err session is locked`). A second locker is rejected with
  `finished`. If the locker exits or is killed, the session stays locked on a dark red
  backdrop until another locker takes over and unlocks. `polaris-ctl status` prints
  `lock locked|unlocked|disabled`; state JSON adds `lock_enabled` and `locked`. If the
  requested locker is missing, `polaris-ctl lock` returns `cannot start locker`; with
  locking disabled it returns `screen lock is disabled`. Unlocking restores layer
  visibility, night light, focus and cursor.
- `blank_timeout = seconds` (0, the default, = never): after that many seconds
  with no input, Polaris blanks the displays; any input wakes them and resets the
  timer. When set, it controls idle blanking independently of locking (it can blank
  before or after the lock engages). When 0, displays never blank on idle.
  Changes apply immediately on reload.
- `idle_timeout = seconds` (0, the default, = off): after that many seconds with no input,
  Polaris sets `"idle": true` in `state.json`. If `lock_enabled = on`, the same timer
  first locks the session. Input or disabling resets the timer. Without locking
  enabled the timeout only sets the idle flag (no blanking or locking).
- `suspend_timeout = seconds` (0, the default, = off): after that many seconds with no
  input, Polaris suspends the computer through the same secure-suspend path as the
  power menu: with `lock_enabled = on` it locks first and only calls
  `systemctl --no-ask-password suspend` once the lock is active (cancelling suspend if
  the lock cannot engage). Any input resets the timer. Independent of `idle_timeout`,
  so you can lock before suspending by choosing a shorter `idle_timeout`.
- `lid_action = ignore|suspend|lock` (default `ignore`): `suspend` requests suspend on
  lid close (through the secure lock-first path when locking is enabled); `lock` requests the lock screen (which needs
  `lock_enabled = on`, otherwise Polaris logs that the lock screen is disabled). Real
  lid events are hardware-dependent.
- `polaris-ctl power logout|suspend|reboot|poweroff --ask|--yes`: `--ask` (used once
  by the start-menu, Quick Settings and Settings power buttons) opens the centred
  compositor confirmation card; **Confirm** runs the action, while **Cancel**, `Esc`,
  `Enter` or the 15-second timeout cancels it. `--yes` runs the action immediately and
  is reserved for scripts and the lock screen. Without either flag the request is
  refused with a usage message. `logout` quits Polaris; the other three run
  `systemctl --no-ask-password <action>` directly (no shell, no sudo). Automatic idle
  suspend runs directly without a prompt. Suspend (from the menu, lid,
  `suspend_timeout` or IPC) locks first when locking is enabled and cancels itself if
  the lock does not engage.

### Autostart, pinned apps and default apps

- `autostart` config key: comma-separated `.desktop` ids or commands launched once when
  the compositor starts (via the same no-shell `.desktop` exec path as the launcher).
- `pinned` key / bar pin/unpin / drag-reorder: persisted under
  `$XDG_STATE_HOME/polaris/pinned`.
- `.desktop` files are discovered using the standard XDG data directories
  (`$XDG_DATA_HOME/applications`, `$XDG_DATA_DIRS/applications`); `.desktop` entries with
  `Exec` lines are launched without a shell.
- Default applications for `open-path`: `default_browser`, `default_file_manager` and
  `default_editor` (see [Default apps](#default-apps)); unset or missing commands fall
  back to `xdg-open`.

## Wallpaper and Mira

Polaris always shows a wallpaper, even with an empty config:

- **`wallpaper = <path>`** — a local image (PNG, JPEG, WebP, BMP, TIFF or GIF; `~/` is
  expanded). **`wallpaper = default`** forces the built-in image and ignores Mira. When
  the key is empty, missing or undecodable, the next source is used; a broken file is
  remembered and skipped with one warning until it changes.
- **Mira (`atlas-bg`)** — read-only. With no configured wallpaper, Polaris uses Mira's
  active wallpaper (the `mango-theme/wallpaper` pointer under `XDG_CACHE_HOME`,
  `~/.cache-mango` or `~/.cache`, falling back to `status.json`), and the picker lists
  Mira's library folder (`wallpaper_dir` from its `config.conf`, default
  `~/Pictures/Wallpapers`, depth 3, up to 400 images). While a Mira `--live` process is
  running (`live.pid` points at a running `atlas-bg` process), Polaris hides its own
  wallpaper node so Mira's live scene is visible; the glass backdrop stays published from
  the same image. Polaris never writes to Mira's cache, config or library.
- **Built-in default** — a procedural polar night sky (aurora curtains, stars, a north
  star and low hills), rendered directly at the layout size with no image file or decoder
  involved. It is the last fallback and the first tile in the picker.
- **Fit** — `wallpaper_fit = cover` (default), `contain`, `stretch`, `center` or
  `tile`. Letterboxed modes (`contain`, `center`, and gaps in `tile`) show the theme
  background colour. Invalid values are rejected and fall back to `cover`.
- **Picker** — Settings → Wallpaper & Desktop → **Choose wallpaper…** (or
  `polaris-ctl wallpaper-picker`) opens an 820×560 window with the current `Fit` chips and
  a three-column tile grid: Built-in default plus the Mira library. Click a tile or press
  Enter to apply it (`wallpaper = default` or the image's absolute path) and close the
  window; `Left`/`Right`/`Up`/`Down`, `Home`/`End`, the wheel and the fit chips
  change the selection/mode, and `Esc` closes. Thumbnails are cached in memory (and LRU
  thumbnails on disk, at most 36).
- **Live updates** — config reloads, the 2 s look poll and output layout changes pick up a
  new wallpaper, fit, Mira state or live flag without restarting; state/JSON expose
  `wallpaper`, `wallpaper_source` (`config`/`mira`/`builtin`) and `wallpaper_fit`.

## Look: glass, corners and animations

Polaris renders its own chrome — taskbar strip, launcher card, quick settings/calendar
panel, start menu, context menu, notification cards and OSD — and app windows with
real **GPU glass** (built on SceneFX 0.5): the compositor blurs whatever is actually
behind each surface/rounded frame on the GPU, so the backdrop stays live when
wallpaper, windows or video change and no CPU-blurred wallpaper cache is generated
or published while glass effects are on. The UI clients draw only a translucent
theme tint over that blur. Window glass uses `glass_strength` and Polaris Shell
surfaces use their own `shell_glass_strength` (both 0–100, default 50): 0 paints a
fully opaque tint, 50 keeps the classic look, and 100 halves the base tint alpha so
the blurred backdrop shows through most clearly. The compositor uses the GLES2/EGL
renderer and exits with a clear error if EGL is unavailable.

**Polaris Shell** is the name of Polaris's own desktop UI: the taskbar, multi-monitor
panels, Start menu, launcher, Quick Settings and calendar panels, context menus,
notification cards, OSD, power screens, wallpaper picker and Settings. The display
confirm card uses the Shell palette but is always a dense flat card (never blurred). It
is not `$SHELL`. Its look is completely independent of the system/window
theme and window glass: it never follows `theme = system` and changing the window
theme, palette, glass, blur or transparency never changes a Shell surface. Configure it
under **Settings → Appearance → Shell** (the **Shell** tab) or with these keys:

- **Shell theme** (`shell_theme`) — `white` (light Shell), `black` (dark Shell,
  default) or `wallpaper` (light/dark base and accent derived from the active wallpaper,
  or the built-in sky when none is set). `system` is rejected; an existing
  `theme = system` is frozen to the current resolved base when first migrated. In
  `wallpaper` mode the Shell and lock palettes never come from the system theme; text
  contrast is guaranteed and the result is cached under `~/.cache/polaris/`. On the
  lock screen the lock background image (if set) or the wallpaper is sampled, and
  Lock Screen colour overrides still win.
- **Shell palette** (`shell_palette`, default `default`) — colour palette for Shell
  surfaces: `default`, built-in `cobalt`/`bloom`/`ember`/`moss`/`deepblack`/`deepred`, or a theme
  file in `~/.config/polaris/themes/`. **Shell accent colour** (`shell_accent_color`,
  empty = palette accent, otherwise `#rrggbb`) overrides only the Shell accent. The
  accent drives every Shell control — buttons, tabs, toggles, sliders, active tiles,
  taskbar highlights and focus/selection rings — and selection tints are derived from
  it. Text and icons drawn on an accent fill automatically switch to the readable ink
  (near black or white) for that accent, so bright and dark accents both stay legible.
- **Shell glass surfaces** (`shell_glass`, default on) and **Shell glass strength**
  (`shell_glass_strength`, 0–100, default 50) — glass backgrounds for Shell surfaces;
  the compositor overlays, Settings and Shell clients share this switch and strength.
- **Shell backdrop blur** (`shell_blur`, default on) — blur the wallpaper behind Shell
  surfaces; it requires `shell_glass = on`, and `shell_background = opaque` disables it
  for that mode. Window blur (`glass`) is a separate switch.
- **Shell opacity** (`shell_opacity`, 0–100, default 78) — effective background opacity
  in every background mode, scaling each surface's local tint base (modern taskbar
  0.58 dark / 0.62 light, classic taskbar 0.68, launcher 0.74, panel 0.72, menus /
  notifications / OSD their opacity keys, Settings 0.78; the display-confirm card is a
  dense flat 0.94 card that ignores these controls).
- **Shell background** (`shell_background`) — `default` (theme tint), `opaque` (flat
  theme tint, no backdrop blur; Shell opacity still applies, so 100 is fully solid) or
  `translucent` (opacity capped at 55% and glass tint at 0.42). Icons, text and controls
  stay at full strength.
- **Shell ink flow** (`shell_flow`, default on) — a faint ink background on Shell
  surfaces (bar, launcher, panel, clock, Settings, desktop wallpaper surface) and on
  the ATLAS-Terminal canvas when following Polaris: like clear water with a faint deep
  shade of the accent hanging down from the header, never a solid accent fill. One
  generated tile is reused (no live fluid physics), starting about half full and
  filling fairly fast at first then slower (exponential, hours to cover) based on
  accumulated visible time, with a slight soft swirl. Works with every background mode
  and with glass on or off; text stays readable. Updates run about once a second only
  while the surface is visible, pause on low battery (discharging at 15% or less),
  and freeze static when Animations are off or Reduced motion is on. Menus are not
  inked.

The bar, launcher, panel, Settings and compositor overlays all use
`pshell_style_resolve_config()` and `pshell_config_blur()` in
`src/common/shellstyle.h/.c`, so these controls cannot drift apart. The older taskbar
Look keys `bar_background`, `bar_opacity`, `bar_blur`, `glass`, `glass_strength` and the
legacy window theme/palette keys are migrated once into `shell_*` in an existing config
(preserving the previous look) and are no longer read by Shell surfaces.

- **Rounded corners and shadows** apply to all Polaris-drawn surfaces and popups
  (bar, launcher, panel, menu, notifications, OSD) and to ordinary app windows as well
  (full-frame rounded blur including a translucent Polaris title bar; X11/Xwayland
  windows included). Shadows and blur nodes are
  disabled or destroyed when a surface hides, so idle rendering is zero.
- **Live settings** — changing any `shell_*` key or reloading the config updates open
  menus, notification cards and OSD immediately: turning `shell_glass` or `shell_blur`
  off redraws them as flat tinted cards at the Shell opacity and hides their blur nodes.
  The display-confirm card stays a dense flat card regardless of Shell glass/blur.
  The bar, launcher and Settings pick the change up on their next reload/config check.
- **Animations** are short and calm: the context menu fades in over 120 ms, a new
  notification card slides 22 px into place while fading over 150 ms, and the volume or
  brightness OSD fades in over 130 ms. A second card arriving beside an existing one does
  not re-animate it, and animation timers are created only while an animation runs.
- **Window transparency** — `window_transparency` (0–80%, default 0) lowers the opacity
  of ordinary application windows through the wlroots scene graph's per-buffer opacity.
  Polaris Shell surfaces (bar, launcher, panel, menus, notifications, OSD), Settings, the
  wallpaper picker and desktop layer are not affected by `window_transparency`. The desktop
  and other windows show through, and with GPU glass on the area behind the translucent window is
  blurred and clipped to its rounded corners.
- **Text over glass** — while `shell_glass = on` (for Shell surfaces) or `glass = on`
  (for window themes), the built-in palettes lift primary and secondary text slightly
  toward higher contrast so labels stay crisp over the blurred backdrop; custom theme
  files keep their exact colours.
- **Blur tuning** — `blur_passes` (1–6, default 2) and `blur_radius` (1–32, default 16)
  tune the SceneFX blur kernel for slower GPUs such as Intel HD 3000: fewer passes and a
  smaller radius cost less per frame. `blur_mode` chooses when the backdrop is re-blurred:
  `cached` (default) reuses a pre-blurred frosted background for every frame, so compositing
  stays cheap and idle CPU near zero; `live` blurs the current scene every frame (optional,
  needed when content behind the glass moves, e.g. playing video under transparent glass);
  `hybrid` uses the cached blur while a window is dragged/resized and switches back to live
  blur when the pointer is released. Fullscreen windows keep
  their blurred backdrop, and cached and hybrid modes only cache the background
  wallpaper rectangle, so windows stacked behind a blurred surface are not part of the
  cached backdrop. All three modes share the same blur
  look, passes and radius.
- **Frame timing** — the compositor always keeps in-memory counters for frame interval,
  CPU time inside the scene commit and present latency (monotonic clock, 2 s windows).
  `polaris-ctl frame-times [--json]` and `polaris-ctl blur-status [--json]` read them
  from the running session; `frame_log = on` also logs a line per 2 s window and writes
  the latest snapshot as JSON to `$XDG_CACHE_HOME/polaris/frame-times.txt`.
- **Focus rise delay** — `focus_rise_delay_ms` (0–2000, default 0) delays only the
  stacking raise when a window gains focus by that many milliseconds; activation,
  keyboard focus and the rest of focus handling stay immediate, so a click or key press
  never waits.
- **Turning it off** — `shell_glass = off` (or `shell_blur = off`) under Settings →
  Appearance → Shell draws Shell surfaces and compositor cards/menus as flat tinted
  cards at the Shell opacity and hides their blur nodes, without touching window blur.
  `glass = off` under Settings → Appearance → Effects → Glass effects disables window
  blur/shadow nodes and leaves translucent windows unblurred without changing Shell
  surfaces. `animations = off` makes menus, notifications and the OSD appear instantly
  and skips the screenshot flash/shrink (the preview notification still appears).
  None of these settings affects input, screenshots or the bar layout.

## Configuration reference

Config file: `$XDG_CONFIG_HOME/polaris/config` (default `~/.config/polaris/config`),
plain `key = value`, `#` comments; missing or unknown keys are ignored and invalid values
fall back with a log message. Changes are watched with inotify and also reloaded with
`Super+Shift+R` or `polaris-ctl reload`.

All keys and defaults are listed in [keybinds.md](keybinds.md#config-file). The most used:

| Key | Default | Notes |
| --- | --- | --- |
| `modifier` | `super` (nested `alt`) | modifier for keybinds |
| `terminal` | `foot` | command for `Super+Enter` and `Terminal=true` desktop entries |
| `default_browser` | empty | command for HTML files opened via `open-path` (`xdg-open` when empty) |
| `default_file_manager` | empty | command for folders opened via `open-path` |
| `default_editor` | empty | command for text files opened via `open-path` |
| `bar_height` / `bar_position` / `bar_alignment` | `45` / `bottom` / `center` | bar size, edge and content alignment |
| `bar_length_mode` | `fill` | bar length: `fill` (full size), `fit` (shrink to items only), `custom` (use `bar_length` px) |
| `shell_theme` | `black` | independent Polaris Shell base: `white`, `black` or `wallpaper` (derived from the wallpaper, cached, readable; never follows the system theme); migrated from `theme` for existing configs |
| `shell_palette` | `default` | Shell palette: `default`, built-in `cobalt`/`bloom`/`ember`/`moss`/`deepblack`/`deepred`, or a theme file name in `~/.config/polaris/themes/`; migrated from `palette` |
| `shell_accent_color` | empty | Shell accent override (`#rrggbb`); empty = palette accent; migrated from `accent_color` |
| `shell_glass` | `on` | glass backgrounds for Polaris Shell surfaces (taskbar, panels, launcher, menus, notifications, OSD, Settings); never changes window glass or the dense flat confirm card |
| `shell_glass_strength` | `50` | Shell glass tint strength 0–100 (0 opaque, 50 classic, 100 half base tint alpha) |
| `shell_blur` | `on` | backdrop blur behind Shell surfaces; requires `shell_glass = on` and is off for `shell_background = opaque`; never changes window blur |
| `shell_opacity` | `78` | effective Shell surface background opacity 0–100 in every background mode (translucent capped at 55%; `opaque` at 100 is fully solid); scales the Shell glass tint |
| `shell_background` | `default` | Shell background: `default` (theme tint), `opaque` (flat tint, no backdrop blur; still follows `shell_opacity`), `translucent` (opacity capped at 55%, glass tint at 0.42); icons and text unchanged |
| `shell_flow` | `on` | faint ink background on Shell surfaces (and the ATLAS-Terminal canvas when following Polaris): deep accent shade hanging from the top, half full at start filling exponentially over hours; respects Animations/Reduced motion, pauses on low battery; menus excluded |
| `bar_background`, `bar_opacity`, `bar_blur` | — | legacy pre-Shell-look keys; an existing config without `shell_*` keys is migrated once (each missing Shell key is filled from the matching legacy key and persisted), then Shell surfaces read only `shell_*` |
| `bar_extra_edges` | empty | extra panels on the same screens, comma list of `top|bottom|left|right` (primary edge excluded), e.g. `top` |
| `bar_visibility` | `always` | taskbar visibility: `always` (reserves its edge), `autohide` (reveal from the screen edge), `dodge` (hide while a window overlaps it) or `below` (normal windows may cover it); fullscreen covers the bar in every mode. `bar_autohide = on` is the legacy alias for `autohide` |
| `bar_hide_delay_ms` | `300` | delay before an auto-hide or dodge bar hides, 0–5000 ms |
| `taskbar_style` | `modern` | `modern` (floating glass pill, drawn tray glyphs) or `classic` (original full-width strip, text tray labels) |
| `ui_scale` | `1.0` | UI scale 0.75–2.0; affects bar, launcher, panel, desktop, OSD, settings |
| `gaps` | `6` | tiling gap in logical pixels |
| `tiling` | `on` | start with tiling enabled |
| `tiling_layout` | `dwindle` | tiled layout: `dwindle` (Hyprland-style split halves), `master-stack`, `columns` or `grid` |
| `tiling_master_size` | `55` | master column width in percent for `master-stack`, clamped to 25–75 |
| `start_menu_style` | `nova` | start menu layout: `nova` (compact Menu 11 layout, default), `auto` (Nova when the bar is at the bottom, else Orbit) or `orbit` |
| `theme` | `system` | appearance base: `white`, `black` or `system` (follows desktop light/dark; legacy `polestar` maps to `system`) (see [Themes](#themes)) |
| `palette` | `default` | colour palette: `default`, built-in `cobalt`/`bloom`/`ember`/`moss`/`deepblack`/`deepred`, or a theme file name in `$XDG_CONFIG_HOME/polaris/themes/` |
| `wallpaper` | empty | background image path, or `default` for the built-in image; empty = Mira active wallpaper, then built-in |
| `wallpaper_fit` | `cover` | `cover`, `contain`, `stretch`, `center` or `tile` |
| `glass` | `on` | window glass: blurred backdrop for normal app windows (legacy Shell fallback for migration); `off` = flat/unblurred windows; does not change Shell surfaces |
| `glass_strength` | `50` | window glass tint strength 0–100: 0 opaque tint, 50 classic, 100 half the base tint alpha (Shell surfaces use `shell_glass_strength`) |
| `window_transparency` | `0` | percent opacity removed from normal app windows (0–80); shell/desktop surfaces stay opaque |
| `window_solid_fullscreen` | `on` | fullscreen windows are fully opaque with no backdrop blur (applies to window rules too); transparency and blur return when the window leaves fullscreen |
| `blur_mode` | `cached` | `cached` (pre-blurred frosted background reused; default), `live` (re-blur every frame, optional) or `hybrid` (cached while dragging, live when still) |
| `blur_passes` | `2` | blur kernel passes, clamped to 1–6 (lower is faster; 2 with radius 16 matches the old 3/8 look at about half the cost) |
| `blur_radius` | `16` | blur kernel radius, clamped to 1–32 (radius barely changes cost; lower is sharper) |
| `frame_log` | `off` | log each 2 s frame-timing window and write `frame-times.txt` |
| `focus_rise_delay_ms` | `0` | milliseconds before a newly focused window is raised in the stack, clamped to 0–2000 |
| `app_icon` | empty | Start button icon: path (`/` or `~`) or theme icon name; falls back to `$XDG_CONFIG_HOME/polaris/appearance/app-icon.{svg,png}` |
| `window_rules` | empty | one line of per-window rules (`;` separated, comma clauses); see Window rules above |
| `animations` | `on` | short menu fade, notification slide, OSD fade and screenshot flash/shrink, plus the clock flip; `off` = instant (screenshot notification still appears) |
| `reduced_motion` | `off` | switch `polaris-clock` digits instantly without the split-flap animation |
| `clock_seconds` | `on` | show the seconds chip in `polaris-clock`; `off` hides it and the clock wakes once a minute instead of every second |
| `font` | `Sans 10` | UI font family and size |
| `quicksettings_clipboard` | `off` | show an opt-in Clipboard button in Quick Settings that opens clipboard history |
| `notifications_dnd` | `off` | do not disturb |
| `notifications_timeout` | `5` | popup seconds when the sender gives no timeout (0–60; 0 = stay until dismissed) |
| `notifications_position` | `top-right` | `top-right`, `top-left`, `bottom-right` or `bottom-left` |
| `notifications_style` | `card` | `card` (badge, full text) or `compact` (narrower card, accent rail) |
| `notifications_urgency` | `all` | popup filter: `all`, `normal` (hide low) or `critical` (urgency 2 only) |
| `notifications_opacity` / `notifications_radius` / `notifications_shadow` | `85` / `12` / `on` | popup card tint opacity (30–100), corner radius (0–32) and drop shadow |
| `notifications_width` | `0` | fixed popup card width 0–560 logical px (`0` = auto: 336 card / 264 compact) |
| `osd` / `osd_opacity` / `osd_radius` | `on` / `85` / `14` | volume/brightness OSD visibility, tint opacity (30–100) and corner radius (0–32) |
| `night_light` | `off` | `off`, `on` or `auto` (scheduled warm tint) |
| `night_light_temp` | `3500` | Kelvin 1500–6500 (lower is warmer; 6500 neutral) |
| `night_light_from` / `night_light_to` | `19:00` / `07:00` | `HH:MM` `auto` window; may wrap midnight |
| `lock_enabled` | `off` | enable the `ext-session-lock-v1` lock screen (`Super+Shift+L` / `polaris-ctl lock` / idle timeout start the native `polaris-lock`, falling back to `gtklock -d`/`swaylock` only when it is absent); only applied at Polaris startup |
| `lock_quote` | (built-in) | quote shown above the lock seal; empty uses the built-in line |
| `lock_show_monitor` | `on` | show the system monitor card on the lock screen (rows hide when a source is missing) |
| `lock_show_session` | `on` | show the session card (user, uptime, power source) on the lock screen |
| `lock_show_power` | `on` | show the lock screen power button and confirmed Suspend/Restart/Power off/Log out menu |
| `blank_timeout` | `0` | idle seconds before displays blank, independent of locking; 0 = never blanks; any input wakes |
| `idle_timeout` | `0` | idle seconds before locking (with `lock_enabled = on`) and setting `idle`; 0 = off |
| `suspend_timeout` | `0` | idle seconds before secure suspend (locks first when `lock_enabled = on`); any input resets it; 0 = off |
| `lid_action` | `ignore` | `ignore`, `suspend`, `lock` (needs `lock_enabled = on`; otherwise logged as disabled) |
| `keybinds` | defaults | override actions: `action=key;...` |
| `pointer_speed` | `0.00` | libinput pointer speed −1.0–1.0 (0 = device default) |
| `pointer_accel` | `adaptive` | `adaptive` or `flat` libinput acceleration profile when supported |
| `mouse_natural_scroll` | `off` | invert mouse wheel scrolling (per device via libinput) |
| `scroll_factor` | `1.00` | scroll delta multiplier 0.25–2.0 (non-unit values drop discrete steps) |
| `touchpad_natural_scroll` | `off` | invert touchpad scrolling |
| `touchpad_tap_to_click` | `on` | touchpad tap-to-click |
| `touchpad_tap_drag` | `on` | touchpad tap-and-drag |
| `touchpad_dwt` | `on` | disable touchpad while typing when the device supports it |
| `keyboard_layout` | `us` | one layout or comma list (`us,de`, max 4); `Super+Space` cycles |
| `pinned`, `autostart` | empty | comma-separated ids/commands |
| `xwayland` | `auto` | lazy XWayland or `off` |
| `alt_tab_previews` | `on` | preview cards while cycling with `switch-windows` (default `Alt+Tab`; `off` = plain focus cycle) |
| `snap_layout_picker` | `on` | `Super+P` snap layout picker |
| `workspace_overview` | `on` | `Super+Tab` / `Super+O` workspace overview |
| `workspace_switcher` | `on` | bar workspace switcher dots |
| `hot_corners` | `on` | top-left overview / top-right launcher hot corners |
| `touchpad_gestures` | `on` | 3-finger swipe workspace/overview gestures |
| `session_restore` | `on` | reopen eligible windows on next start |
| `launcher_calculator` | `on` | inline calculator with Enter-to-copy in the launcher |

### Themes

Polaris separates **appearance** (how light or dark surfaces are) from **palette**
(which colour family is used).

**Appearance bases** (`theme` key):

| `theme` | Look |
| --- | --- |
| `system` (default) | follows the desktop colour scheme: light -> White, dark -> Black |
| `white` | light neutral surfaces, dark text, blue accent |
| `black` | dark neutral surfaces, light text, soft periwinkle accent |

**Palettes** (`palette` key, shown as "pellets" in Settings):

| `palette` | Look |
| --- | --- |
| `default` (default) | plain White/Black base colours (no tint) |
| `cobalt` | cool blue surfaces with a cobalt accent |
| `bloom` | plum/pink surfaces with a magenta accent |
| `ember` | warm sand/brown surfaces with an amber accent |
| `moss` | soft green surfaces with a green accent |
| `deepblack` | pure black surfaces with a neutral white accent (OLED/deep-dark look) |
| `deepred` | deep red surfaces derived from the lock fallback `#380808`, with a deep-red accent |

Every built-in palette has a light and a dark colour set, so it works with either base:
`theme = white` + `palette = cobalt` gives light Cobalt, `theme = black` +
`palette = cobalt` gives dark Cobalt, and `theme = system` picks whichever the desktop
asks for.

**How System resolves light or dark**

`theme = system` looks for the desktop preference in this order:

1. `POLARIS_SYSTEM_APPEARANCE=light|dark` environment variable (handy for tests or a
   fixed override).
2. The hint the compositor stores at start from the XDG desktop portal setting
   `org.freedesktop.appearance` / `color-scheme` (light -> White, dark or "no preference"
   -> Black) in `$XDG_STATE_HOME/polaris/system-appearance`.
3. Black when no hint is available.

The portal is read once at compositor start with a 300 ms cap (no polling, no daemon, no
error when the portal or session bus is missing). The preference is sampled at start:
after changing the desktop's light/dark mode, restart Polaris to re-sample it.

**Choosing in Settings**

Open `polaris-settings` -> **Appearance** -> **Theme**:

- **Theme cards** — White, Black and System (default), each drawn as a miniature window
  previewing the active palette; System is split light/dark. The selected card has an
  accent outline. Click a card (or select the **Theme** row and use `Left`/`Right`) to
  apply it.
- **Palette pellets** — five tiles per row, one per palette, each showing three
  overlapping colour dots (background alt, dim foreground, accent) plus its label. Click
  a pellet (or select the **Palette** row and use `Left`/`Right`) to apply it.
- The Theme tab changes the window/desktop look and the preview cards; Polaris Shell
  surfaces (including Settings itself) stay on the independent Shell look described
  under **Look** and keep their colours when the window theme changes. Window-theme
  changes apply live to Settings previews and windows; the Shell tab changes the bar,
  launcher, panel, Settings, clock, desktop/wallpaper picker and OSD immediately or on
  their next reload (`Super+Shift+R` reloads at once). Both choices are saved to the
  config file.

**Custom palettes (theme files)**

Your own colour files live in `$XDG_CONFIG_HOME/polaris/themes/<name>` (default
`~/.config/polaris/themes/<name>`). The file name is the palette name: set
`palette = ocean` in the config, or click its pellet in Settings. Settings lists the
built-in palettes first, then user files sorted by name (files starting with `.` are
ignored, at most 10 pellets are shown). Use a name that is not a built-in palette name
(`default`, `cobalt`, `bloom`, `ember`, `moss`, `deepblack`, `deepred`): built-in names always select the
built-in palette in the config, and `white`/`black`/`system` are reserved for bases.

**File format**

One `key = value` per line; blank lines and lines starting with `#` are comments;
unknown keys are ignored; missing keys inherit the Black base colours. Colours are
`#rrggbb` or `#rrggbbaa` (alpha last).

| Key | What it colours |
| --- | --- |
| `name` | display name stored in the file (informational; the file name is what `palette` selects) |
| `background` | main window/panel background |
| `background_alt` | sidebar, cards, hover and secondary surfaces |
| `foreground` | primary text |
| `foreground_dim` | hints, subtitles and inactive text |
| `accent` | highlights, active markers, buttons, focus outlines |
| `urgent` | errors, destructive actions, urgent notifications |
| `border` | separators and window outlines |
| `selection` | selected row background |

Example `~/.config/polaris/themes/ocean`:

```
name = ocean
background = #123456
background_alt = #1b4567
foreground = #f0f8ff
foreground_dim = #9fb8d0
accent = #ff00aa
urgent = #ff6b81
border = #234b70
selection = #1d4266
```

Save the file, then open Settings (or restart the bar/launcher) to pick **Ocean** from
the palette tiles, or run `polaris-ctl set-config palette ocean`.

**Fallbacks — a broken palette never breaks Polaris**

- `theme` accepts only `white`, `black` or `system` (case-insensitive; the legacy name
  `polestar` is read as `system`). Any other value logs
  `config: invalid theme '...' (system|white|black)` and is ignored, keeping the previous
  or default value.
- `palette` accepts letters, digits, `-` and `_` (lowercased); invalid values log
  `config: invalid palette ...` and are ignored.
- A palette name that matches neither a built-in palette nor a theme file in
  `$XDG_CONFIG_HOME/polaris/themes/` falls back to the base theme in every Polaris
  window (compositor titlebars/menus, bar, launcher, panel, desktop, clock, settings).
- A colour line that is not `#rrggbb` / `#rrggbbaa` logs `theme: bad colour ...` and keeps
  the base default for that slot; the rest of the file still applies.
- A missing, unreadable, empty or garbage theme file loads as defaults with no crash.
- A user file that only sets a few keys inherits the Black base colours for the rest.

## `polaris-ctl` command line

`polaris-ctl` talks to the running compositor over the line-oriented Unix socket
`$XDG_RUNTIME_DIR/polaris/ipc.sock` (owner-only directory). If the compositor is not
running, `status` prints the cached `state.json` instead.

```sh
polaris-ctl [--json] status          # live state, or cached when stopped
polaris-ctl windows | focus <id> | close [id]
polaris-ctl spawn <cmd...> | spawn-desktop <desktop-id>
polaris-ctl workspace <1-9> | movetoworkspace <1-9> [id]
polaris-ctl snap left|right|... | maximize | fullscreen | minimize | restore
polaris-ctl float | tile | move <x> <y> | resize <w> <h> | tiling on|off|toggle
polaris-ctl switch [next|prev] | launcher open|close|toggle|menu
polaris-ctl panel [quicksettings|calendar|notifications|close] | showdesktop [on|off|toggle]
polaris-ctl wallpaper-picker                    # open the wallpaper picker window
polaris-ctl pin <desktop-id> | unpin <desktop-id> | pinned | pin-order <ids...>
polaris-ctl volume up|down|mute|set <0-100>
polaris-ctl brightness up|down|set <0-100>
polaris-ctl notify "Title" ["Body"] | notifications [--json] | notifications-clear
polaris-ctl clipboard [--json] | clipboard-view | clipboard-set <index> | clipboard-clear
polaris-ctl clipboard-show                # open or focus the docked clipboard panel
polaris-ctl clipboard-toggle              # open the docked clipboard panel, or close it
polaris-ctl keyboard-layout [next | set <index|name>]
polaris-ctl extras [status|alt-tab|alt-tab-reverse|overview|overview-close|snap-picker|snap-close|close]
polaris-ctl night-light [on|off|auto | temp <1500-6500>]
polaris-ctl mesh [--json]                # detected ATLAS constellation peers
polaris-ctl blur-status [--json]         # global blur mode, cache state, passes and radius
polaris-ctl frame-times [--json]         # frame interval/CPU/present timings for the last 2 s window
polaris-ctl screenshot [path] | screenshot-area [path]
polaris-ctl media [status|prev|play|play-pause|next]   # MPRIS player snapshot / transport
polaris-ctl tray [list|activate|context|popup|menu] ... # StatusNotifierItem tray IPC
polaris-ctl lock                      # lock the screen (needs lock_enabled = on)
polaris-ctl set-config <key> <value> | reload   (empty value clears default_* keys)
polaris-ctl confirm-display <ms> <key> <value> ... | confirm-keep | confirm-revert | confirm-status
polaris-ctl power logout|suspend|reboot|poweroff [--ask|--yes]
polaris-ctl subscribe                # live event stream
polaris-ctl quit                     # same as power logout --yes
```

`polaris-ctl --json status` prints one JSON object with the same live fields as
`state.json`. `polaris --status [--json]` also reads the cached state while stopped.

## Files and sockets

| Path | Contents |
| --- | --- |
| `$XDG_CONFIG_HOME/polaris/config` | `key = value` config |
| `$XDG_CONFIG_HOME/polaris/themes/` | custom palette colour files (built-in palettes are compiled in) |
| `$XDG_CONFIG_HOME/polaris/appearance/` | appearance folder (created 0700); put `app-icon.svg` or `app-icon.png` here to replace the Start button icon |
| `$XDG_CONFIG_HOME/polaris/lock-layout.json` | lock screen card layout and style (0600, atomic writes; defaults when missing or corrupt) |
| `$XDG_STATE_HOME/polaris/system-appearance` | last light/dark hint sampled from the desktop portal (`light`/`dark`) |
| `$XDG_STATE_HOME/polaris/pinned` | pinned desktop IDs (0600, atomic writes) |
| `$XDG_STATE_HOME/polaris/desktop-icons.tsv` | desktop icon grid cells |
| `$XDG_STATE_HOME/polaris/appearance.json` | published appearance for ATLAS apps (version 2): effective `theme` and `palette` names, `appearance` (`dark`/`light`), `accent`, `font`, `ui_scale` and `colors` (background, background_alt, foreground, foreground_dim, accent, urgent, border, selection) |
| `$XDG_STATE_HOME/polaris/clock.state` | saved `polaris-clock` tab, alarms and timer duration (0600, atomic writes) |
| `$XDG_STATE_HOME/polaris/clock.window`, `settings.window` | remembered normal window size (content pixels, 0600, atomic writes) |
| `$XDG_CACHE_HOME/polaris/state.json` | versioned live state; readable while stopped |
| `$XDG_CACHE_HOME/polaris/clock.json` | clock/alarm state published by `polaris-clock` |
| `$XDG_CACHE_HOME/polaris/media.state` | active media title/artist/status snapshot read by the lock screen |
| `$XDG_CACHE_HOME/polaris/frame-times.txt` | latest 2 s frame-timing JSON snapshot (written with `frame_log = on`) |
| `$XDG_RUNTIME_DIR/polaris/ipc.sock` | control/event socket (dir 0700) |
| `$XDG_RUNTIME_DIR/polaris/instance.lock` | single-instance flock (PID text, 0600) |
| `$XDG_RUNTIME_DIR/polaris/glass.meta`, `glass.raw` | legacy shared blurred-wallpaper backdrop (not written while GPU glass is active) |

Nested mode uses `/tmp/polaris-nested-<uid>` for its runtime directory. Clipboard text
and notification bodies are kept in memory only, not written to disk by Polaris; state
JSON contains notification title/body for live integration, so be aware of that when
sharing `state.json`.

## Clock (`polaris-clock`)

`polaris-clock` is a glass-card app with four tabs: **Clock**, **Alarms**, **Timer** and
**Stopwatch** (click a tab or press `1`–`4`; `Tab`/`Shift+Tab` cycles). The Clock tab shows
the time as a flip clock: four split-flap cards for HH:MM; when the minute changes, only
the digits that actually changed flip, folding their top half down to reveal the new
digit over about 0.3 s. A small seconds chip sits beside the cards, the date and a
24-hour progress ring with alarm markers follow, then the next enabled alarm.
`clock_seconds = off` (Settings → Taskbar → Items → **Clock seconds**) hides the chip;
`reduced_motion = on` (Settings → Appearance → Effects → **Reduced motion**) switches
the digits instantly instead of flipping, and `animations = off` also skips the flip.
Config changes (palette, font, seconds, reduced motion) apply to an open clock window
without restarting it. While the window is minimized or otherwise suspended it stops
repainting and uses no CPU; between digit changes nothing animates, and with seconds
hidden it wakes only once a minute. Polaris Clock is installed as a launcher entry (`polaris-clock.desktop`),
so it can be found in the Start menu/launcher search (try "clock", "alarm", "timer" or
"stopwatch") and pinned to the taskbar.
Alarms are off by default (one 05:00 alarm is pre-filled, switched off); up to eight daily
alarms can be added. The Timer (5 s – 24 h, presets 1–30 min, start/pause/reset) and
Stopwatch (centiseconds, up to 64 laps with splits) run on the monotonic clock in memory
only.

When an alarm or a timer finishes, `polaris-clock` plays a synthesized 4-second WAV
(`$XDG_CACHE_HOME/polaris/alarm.wav`) looped through `pw-play`/`paplay`/`aplay` (auto-stops
after 10 minutes), sends a desktop notification (`Alarm · HH:MM` or `Timer finished`) and
shows a pulsing urgent banner; `Space`, `Return`, `Esc` or any click dismisses it.

The clock window is resizable and maximizable; its layout (flip cards, tabs, rows and
controls) scales to fit the window from the 0.55 legibility floor up to 2.0, with the
same 264×259 minimum size. Its normal size is remembered in
`$XDG_STATE_HOME/polaris/clock.window` across restarts (maximizing does not overwrite
it).

Saved state lives in `$XDG_STATE_HOME/polaris/clock.state` (tab, alarm list, timer
duration; 0600, atomic; corrupt files are ignored with a warning and defaults used).
Tab switches, alarm edits and timer duration changes save immediately; a running timer,
the stopwatch and laps are not persisted. `polaris-clock` publishes
`$XDG_CACHE_HOME/polaris/clock.json` (version 2: `time`, `alarm`, `alarm_enabled`,
`alarm_count`, `alarms[]`, `ringing`, `ringing_kind`, `tab`, `timer{...}`,
`stopwatch{...}`) whenever something changes.

Options: `--alarm HH:MM[:SS]` (adds an enabled alarm in memory, not saved),
`--timer SECONDS` (1–86400, in memory), `--timer-run` (starts it immediately),
`--ring-now`, `--no-window` (daemon mode until `SIGTERM`; clears ringing on exit),
`--version`, `--help`. All timing is checked inside the process against the wall clock
and the monotonic clock: `polaris-clock` creates **no** system timers, `at`/cron jobs or
systemd units, and alarms still fire if a loaded machine skips their exact second. Tests
use `--no-window`, a fake `pw-play` first in `PATH`, and temporary `HOME`/`XDG_*` so
nothing touches the real session. Keyboard shortcuts are listed in
[keybinds.md](keybinds.md#clock-window).

## Integration with other ATLAS projects

Polaris exposes:

- `~/.local/state/polaris/appearance.json`: the effective Polaris appearance for apps
  that want to match Polaris, optional and atomically rewritten on startup, reload or a
  theme/palette/accent change. Version 2 carries `theme` (effective palette/base name),
  `palette`, `appearance` (`dark` or `light` from the background luminance), `accent`,
  `font`, `ui_scale`, and `colors` with `background`, `background_alt`, `foreground`,
  `foreground_dim`, `accent`, `urgent`, `border` and `selection` as `#rrggbbaa`
  (custom `accent_color` overrides are already applied). Version 1 fields are unchanged,
  so older readers keep working. ATLAS-Terminal's **Follow Polaris** option (menu →
  Theme, on by default) watches this file and applies background, tabs, cursor,
  selection and accent live, falling back to its own theme when the file is missing,
  corrupt or the option is off.
- `~/.cache/polaris/state.json`: versioned live state (`workspace`, active window,
  windows, bar/panel/menu flags, config values, `idle`, `clipboard_count`,
  `keyboard_layout`/`keyboard_layout_index`/`keyboard_layout_count`/`keyboard_layouts`,
  `notifications_dnd`, `notifications`, volume/brightness/OSD fields,
  `wallpaper`/`wallpaper_source`/`wallpaper_fit`/`wallpaper_live`). Readable while
  Polaris is stopped.
- `polaris-ctl --json status` — one-line hook for live state; `polaris-ctl subscribe`
  gives change events.
- `~/.cache/polaris/clock.json` — clock, alarms, timer and stopwatch state (version 2;
  `~/.local/state/polaris/clock.state` holds saved settings).
- `~/.cache/polaris/status.json` — Polaris' constellation mesh node status (`node`,
  `contract: 1`, `version`, `present`, `pid`, workspace/window/theme/wallpaper/bar/
  notification fields, `updated`). Written atomically when state changes, removed on
  clean exit; readers treat a missing file, `present: false`, wrong contract or dead
  pid as absent.
- `mesh` in `state.json` / `status --json`, `polaris-ctl mesh [--json]` and a `mesh N`
  status line: the live ATLAS peers Polaris detected from `<cache>/<node>/status.json`
  (atlas-terminal → Terminal, atfind → AT-Find, atlas-bg → Mira, atlas-sigil → Sigil,
  atlas-edit → Lyra, atlas-disk → Quasar, atlas-monitor → Orion, atex → ATEX).
- Bar indicator: modern style shows a three-dot connected glyph before the tray, classic
  style shows `mesh N`; hovering shows the peer labels, clicking opens the tray menu
  whose **Constellation** section lists up to six peers with a one-line summary.
- `$XDG_RUNTIME_DIR/polaris/ipc.sock` — control socket for scripts.

Polaris consumes `XDG_*`, `~/Desktop`, standard `.desktop` entries, `/sys/class/
backlight`, and the sibling nodes' `<cache>/<node>/status.json` files (read on demand,
never polled). It also reads Mira (`atlas-bg`) state, config and wallpaper library on a
read-only basis. It does not depend on another ATLAS tool and falls back if they are
absent.

## Troubleshooting

- **"Polaris is already running for this runtime directory"** — another `polaris` has the
  lock in the same `XDG_RUNTIME_DIR` (or nested runtime directory). Quit it with
  `polaris-ctl quit`, or use a different isolated `XDG_RUNTIME_DIR` for a test run. A
  killed/compositor crash releases the lock automatically; the `instance.lock` file itself
  may remain and is reused.
- **No notifications from other apps** — check whether another notification daemon owns
  `org.freedesktop.Notifications`; Polaris deliberately does not steal or queue for it.
  `polaris-ctl notify` and in-session notifications still work. In headless/nested runs
  set `POLARIS_NOTIFICATIONS_BUS=1` only if you really want it to request the name on the
  current session bus (tests should use a private bus instead).
- **Volume keys do nothing / `volume unavailable`** — install/start PipeWire (`wpctl`) or
  PulseAudio compatibility (`pactl`) and ensure a default sink exists. Missing audio is
  not an error for the compositor.
- **Brightness keys do nothing / `brightness unavailable`** — check
  `/sys/class/backlight/*/{max_brightness,brightness}` exists and is readable; writing
  needs logind `Session.SetBrightness` on the system bus or a writable sysfs file.
- **Quick settings card says `Unavailable`** — install/start NetworkManager (`nmcli`),
  BlueZ (`bluetoothctl`) or power-profiles-daemon (`powerprofilesctl`). The card is
  read again the next time the panel is opened (or after clicking another toggle).
- **Night light looks off / screenshots are not warm** — run `polaris-ctl night-light`;
  in `auto` mode `inactive` means the local time is outside
  `night_light_from`..`night_light_to`, and `night_light_temp = 6500` is intentionally
  neutral. Screenshots and area captures hide the tint by design; launch Polaris with
  `POLARIS_SCREENSHOT_TINT=1` if you want captures that include it.
- **A second launch did not show a window** — check
  `$XDG_RUNTIME_DIR/polaris` logs (`POLARIS_LOG=debug` for debug output) and `polaris-ctl
  status`; inspect the JSON/state files listed above. Nested instances live under
  `/tmp/polaris-nested-<uid>`, not `$XDG_RUNTIME_DIR`.
- **Safe test hooks** — `POLARIS_TEST_POWER_BLOCK=1` (headless only) logs power actions
  instead of running `systemctl`; `POLARIS_VIRTUAL_INPUT=1` enables virtual keyboard/
  pointer for headless tests; fake `wpctl`/`pactl` first in `PATH` and `POLARIS_SYSFS` to
  a temporary backlight tree avoid touching real audio/backlight; `POLARIS_SCREENSHOT_TINT=1`
  keeps the night light tint in screenshots for visual tests; `POLARIS_SYSTEM_APPEARANCE=light|dark`
  overrides the System theme base. Tests use a private
  D-Bus daemon and never the host session bus.
- **Logs** — set `POLARIS_LOG=debug` (or `info`/`warn`) for the compositor output. Config
  and theme parse errors name the bad value and fall back; they never crash the session.

## Known limitations (see `MORNING.md`)

- Lock screen (`ext-session-lock-v1`) is opt-in (`lock_enabled = on`, applied at
  startup) and needs `polaris-lock` (built by `make` and installed with the other
  Polaris binaries) or a fallback locker (`gtklock`/`swaylock`) on `PATH`;
  otherwise a lock request returns `cannot start locker`. Fingerprint unlock is not
  supported (password via PAM only). The locker is not auto-respawned after a crash:
  the session stays locked on the dark red backdrop until a replacement `polaris-lock`
  is started manually. Idle blanking is controlled by `blank_timeout` (default 0 = never). Real lid events are
  hardware-dependent.
- While locked, only the harmless probes and the locker's confirmed power/media
  commands listed above are accepted; `lid_action = lock` starts the same locker on lid
  close.
- No multi-monitor configuration UI or cell-placement beyond one output layout. The
  StatusNotifierItem tray shows icons and renders right-click dbusmenu dropdowns
  (including IconThemePath/pixmap icons), but does not fetch cover art (the Quick
  Settings media card shows a glyph placeholder); the lock screen layout editor is
  controlled with the mouse and keyboard and saves on **Save**, not on every drag.
- Hardware verification on real keyboard/pointer/touchpad, real Wi-Fi/battery changes,
  multi-output and real GPU performance is still listed in `MORNING.md` as unverified.
- Remaining planned phases (G clock rebuild, H constellation mesh) are tracked in
  `NEXT_PLAN.md` and `PLAN.md`. Wallpaper decoding caps the long side at 4096 px;
  the wallpaper picker's thumbnail cache lives under `$XDG_CACHE_HOME/polaris/`.
- App windows are rounded and translucent windows get a real GPU backdrop blur
  clipped to the rounded frame. The compositor requires EGL/GLES2 (no pixman renderer
  fallback). See [Look](#look-glass-corners-and-animations).
- `window_transparency` is applied per buffer (title bar, client surface and
  subsurfaces) on map, commit and config reload. With GPU glass on, translucent normal
  windows blur the backdrop; with glass off they simply blend with what is behind them.
  Polaris Shell surfaces and Settings are unaffected by `window_transparency`.
