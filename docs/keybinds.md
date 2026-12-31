# Key bindings and configuration

Default modifier is `Super`; when Polaris runs nested it switches to `Alt` automatically
(`--nested`, `POLARIS_NESTED=1`, or the Wayland backend). The `modifier = super|alt` config
key overrides this.

| Keys | Action |
| --- | --- |
| `Super` (quick tap, under 250 ms) | open the start menu (launcher in menu mode); holding `Super` never opens it |
| `Super+D` | toggle the launcher (type to find, Enter runs, Esc closes) |
| `Super+Enter` | open the terminal (`terminal` config key, default `foot`) |
| `Super+Q` | close the focused window |
| `Super+Alt+Left/Right/Up/Down` | tiling: focus the nearest tile in that direction; floating: snap left/right, maximize (or restore), minimize/restore (actions `focus-left/right/up/down`) |
| `Super+Shift+Arrows` | tiling: swap the focused tile with the nearest tile in that direction; floating: snap to the left / right / top / bottom half |
| `Alt+Tab` | switch to the next window (`Shift` reverses; with `alt_tab_previews = on` preview cards open and commit when Alt is released; action `switch-windows`) |
| `Super+`` (grave)` | cycle windows of the same application on this workspace (`super` + `` ` ``; action `same-app`) |
| `Super+Tab` | open the 3×3 workspace overview (action `overview`) |
| `Super+O` | toggle the 3×3 workspace overview (same as `Super+Tab`) |
| `Super+P` | toggle the snap layout picker for the focused window (action `snap-picker`) |
| `Super+T` | toggle tiling on the current workspace |
| `Super+1..9` | go to workspace 1..9 |
| `Super+Shift+1..9` | move focused window to workspace 1..9 |
| `Super+Ctrl+1..9` | activate the 1st–9th taskbar item (actions `taskbar-1`..`taskbar-9`; pinned apps first, then other windows on this workspace, grouped like the bar when `bar_grouping = on`; active item minimizes, otherwise focuses, out-of-range chords are consumed) |
| `Print` | take a screenshot (flash, then shrinks into a preview notification) |
| `Shift+Print` | take an area screenshot (drag to select, Esc or right-click cancels) |
| `Super+V` | open the clipboard history window (focus it if already open) |
| `Super+Space` | switch to the next keyboard layout (when more than one is configured) |
| `Super+F` | toggle fullscreen |
| `Super+Shift+R` | reload configuration, theme and pins |
| `Super+Shift+L` | lock the screen — starts the native `polaris-lock` (falls back to `gtklock -d`/`swaylock` only when it is missing); needs `lock_enabled = on` |
| `Super+Shift+E` | exit Polaris |

`Alt+1..9` (and keypad `Alt+KP_1..9`) are delivered to the focused application (for
example browser tab switching) and never switch workspaces; workspace digits use the
primary modifier only (in nested / `modifier = alt` runs the primary modifier is Alt).
Ctrl+Alt+F1..F12 are left alone for VT switching.
Holding a printable/editing key repeats
it into the focused application at `keyboard_repeat_rate` after `keyboard_repeat_delay`;
synthetic repeats never re-trigger compositor shortcuts.

## Media keys and OSD

While Polaris is running, the compositor handles these keys without a modifier and
consumes them so applications do not react twice:

| Key | Action |
| --- | --- |
| `XF86AudioRaiseVolume` / `XF86AudioLowerVolume` | volume ±5% via `wpctl` (or `pactl` fallback) |
| `XF86AudioMute` | toggle mute |
| `XF86MonBrightnessUp` / `XF86MonBrightnessDown` | backlight ±5% via logind `Session.SetBrightness` (or writable sysfs fallback) |

Every change shows a small bottom-centre OSD card (208×48 × `ui_scale`) with only the
volume/brightness icon (volume wave count and brightness ray length follow the level;
muted shows an X), a percent number and a progress bar. It stays for 1.5 s, follows
`ui_scale` and is re-rendered live when the config reloads. `osd = off` suppresses the
card while volume/brightness state still updates (a visible OSD hides immediately);
`osd_opacity` (30–100, default 85) sets the card tint and `osd_radius` (0–32, default
14 logical pixels) its corner radius. Brightness never goes below 1 raw step so the panel cannot be driven fully
dark by repeated key presses. Volume up while muted also unmutes.

The same actions are available without a keyboard:

```sh
polaris-ctl volume up|down|mute|set <0-100>
polaris-ctl brightness up|down|set <0-100>
```

`status` / `--json status` and `state.json` expose `volume_known`, `volume_pct`,
`volume_muted`, `brightness_known`, `brightness_pct`, `osd_visible`, `osd_kind` and
`osd_value`. If no audio backend is available or the backlight is missing/read-only, the
command returns an error (`volume unavailable` / `brightness unavailable`) and state is
left untouched.

Test sandbox: set `POLARIS_SYSFS` to a fake tree containing
`class/backlight/<name>/{max_brightness,brightness}` (writable regular files) to keep
brightness off real hardware, and put fake `wpctl`/`pactl` scripts first in `PATH` to keep
audio off real hardware. `POLARIS_NOTIFICATIONS_BUS=1` opts headless/nested runs into the
session D-Bus notification service (off by default); normal sessions do not need it.

## Screen lock

Locking uses the standard `ext-session-lock-v1` protocol and is **off by default**: set
`lock_enabled = on` and start a fresh Polaris session (the global is only advertised at
startup; changing it while running just logs that it takes effect after a restart).
`Super+Shift+L` (action `lock`), `polaris-ctl lock`, an idle timeout
(`idle_timeout`) or closing the lid with `lid_action = lock` starts the native
`polaris-lock` client (built by `make`, searched on `PATH`); `gtklock -d`/`swaylock`
are fallbacks only when `polaris-lock` is absent. `polaris-lock` authenticates through
PAM (dedicated service `polaris-lock` when `/etc/pam.d/polaris-lock` is installed,
otherwise the system `login` service; the optional service file is
`contrib/polaris-lock.pam`, installed with
`sudo install -Dm644 contrib/polaris-lock.pam /etc/pam.d/polaris-lock`; check the
choice with `polaris-lock --print-pam-service`). The lock
layout/cards/quote are kept in `~/.config/polaris/lock-layout.json` and edited on the
Settings **Lock Screen** page; a missing or corrupt file falls back to the defaults.
While locked, an opaque backdrop plus the locker's per-output surfaces cover every
layer, compositor shortcuts and menus are bypassed, pointer/keyboard input goes to the
locker, and `polaris-ctl` allows only harmless probes (`version`, `status`,
`blur-status`, `frame-times`, `confirm-status`, bare `keyboard-layout`/`night-light`,
`launcher-anchor`) plus the confirmed `power <action> --yes` and
`media prev|play|play-pause|next` commands from the locker process itself; anything
else (including `screenshot`/`screenshot-area`, `tray`, `media status` and `lock`)
answers `err session is locked`. A second locker is rejected with `finished`. If the
locker exits or is killed, the session stays locked on a dark red backdrop until a
replacement locker takes over and unlocks it. `polaris-ctl status` shows
`lock locked|unlocked|disabled` and state JSON carries `lock_enabled` and `locked`.
Unlocking restores the previous layer visibility, night light, focus and cursor. The
seal animation pauses while the prompt is open and on a real low battery (not charging,
no AC, at most 15%); AC or charging never pauses it.

## Clipboard history

`Super+V` (action `clipboard`) opens a small floating **Clipboard history** window with the
last 8 text selections, newest first. It is a normal Polaris helper client
(`polaris-clip`, started on demand and reused if already open). Inside the window:
`Up`/`Down`, `Home`/`End` and the mouse wheel move the selection, `Enter` or a click on a
row copies that entry, `Esc` closes, and **Clear all** empties the history (the window
stays open and refreshes live while other apps copy text).

The same controls work from the command line:

```sh
polaris-ctl clipboard [--json]      # oldest first, list or JSON array of strings
polaris-ctl clipboard-view          # newest first: <index>\t<length>\t<preview>
polaris-ctl clipboard-set <index>   # make entry current selection + newest entry
polaris-ctl clipboard-clear
polaris-ctl clipboard-show          # open or focus the docked clipboard panel
polaris-ctl clipboard-toggle        # open the docked clipboard panel, or close it
```

Choosing an entry makes it the current Wayland selection through a compositor-owned
data source, so any Wayland app can paste it with its normal paste shortcut. `clipboard`
and `clipboard-view` previews are not written to disk; `state.json` keeps only
`clipboard_count`. History lives in memory and is cleared when Polaris exits.

## Clock window

`polaris-clock` opens as a regular window (float it with `Super+F` or `polaris-ctl float`
for the 480×470 card). Keys inside the window:

| Keys | Action |
| --- | --- |
| `1`–`4`, `Tab` / `Shift+Tab` | Clock / Alarms / Timer / Stopwatch tabs |
| `Esc` | close the window (`Ctrl+Q` quits from any tab, even while ringing) |
| Alarms: `Up`/`Down`, `Space`/`Return`, `Left`/`Right` (`Shift` = ±1 min), `N`/`Insert`, `Delete`/`Backspace` | select, toggle on/off, shift time by ±5 min (±1 min), add alarm, remove alarm |
| Timer: `Space`/`Return`, `R`, `Left`/`Right` (`Shift` = ±10 s) | start/pause/resume, reset, adjust duration |
| Stopwatch: `Space`/`Return`, `L`, `R`, `Up`/`Down` | start/stop, lap, reset, scroll laps |
| While ringing: `Space`, `Return`, `Esc` or any click | dismiss the alarm/timer banner |

Mouse clicks activate tabs, alarm rows, ON/OFF pills and × delete buttons, timer preset
chips and buttons, and stopwatch buttons. Alarms are off by default and nothing is
scheduled outside the `polaris-clock` process.

## Config file

`~/.config/polaris/config`, plain `key = value`, `#` comments. Unknown keys are ignored.

| Key | Default | Meaning |
| --- | --- | --- |
| `keybinds` | defaults | override action keys: `action=key;...` (see below) |
| `modifier` | `super` (nested: `alt`) | modifier for key bindings |
| `terminal` | `foot` | terminal command for `Super+Enter` and `Terminal=true` desktop entries |
| `default_browser` | empty | command line for HTML documents opened with `open-path`; empty = `xdg-open` |
| `default_file_manager` | empty | command line for directories opened with `open-path`; empty = `xdg-open` |
| `default_editor` | empty | command line for text files opened with `open-path`; empty = `xdg-open` |
| `bar_height` | `45` | bar height in logical pixels before `ui_scale` |
| `bar_grouping` | `on` | group running windows of the same app into one taskbar tile with a count badge (`off` shows one tile per window) |
| `bar_visibility` | `always` | taskbar visibility for every `bar_position`: `always` (reserves its edge in the work area), `autohide` (hidden offscreen until the pointer touches the screen-edge strip, stays while the pointer is on the bar or a bar menu/popup is open), `dodge` (hides after a window on the same screen/workspace overlaps the bar and returns when clear) or `below` (never hides, but normal windows may cover it). Only `always` shrinks the work area, so hiding never reflows windows; fullscreen covers the bar in every mode. Legacy `bar_autohide = on` maps to `autohide` and stays in sync |
| `bar_hide_delay_ms` | `300` | delay before an auto-hide or dodge bar hides, 0–5000 ms (the same delay is used before a dodge bar hides; reveal from the edge is immediate) |
| `bar_per_screen` | `off` | run one bar per connected output instead of a single bar on the primary output; each bar sits on its own output, reserves that output's work area in `always` mode, and reveals/hides independently under `autohide`/`dodge` |
| `bar_length_mode` | `fill` | panel length: `fill` (full size), `fit` (shrink to items only), `custom` (use `bar_length`); also in Settings → Taskbar (right-click taskbar → Taskbar Settings…) |
| `shell_theme` | `black` | independent Polaris Shell base: `white`, `black` or `wallpaper` (derived from the wallpaper, cached and readable; also used by the lock unless lock colours override it); never follows the system theme or `theme = system`; in Settings → Appearance → Shell |
| `shell_palette` | `default` | Shell palette: `default`, built-in `cobalt`/`bloom`/`ember`/`moss`/`deepblack`/`deepred`, or a user theme file; in Settings → Appearance → Shell |
| `shell_accent_color` | (empty) | Shell accent override (`#rrggbb`); empty inherits the Shell palette accent; in Settings → Appearance → Shell |
| `shell_glass` | `on` | glass backgrounds for Shell surfaces (bar, launcher, panels, menus, notifications, OSD, confirm card, Settings, power screens); independent of window `glass` |
| `shell_glass_strength` | `50` | Shell glass tint strength 0–100: 0 opaque, 50 classic, 100 half base tint alpha; independent of `glass_strength` |
| `shell_blur` | `on` | backdrop blur behind Shell surfaces; needs `shell_glass = on` and is disabled by `shell_background = opaque`; independent of window blur |
| `shell_opacity` | `78` | effective Shell surface background opacity 0–100 in every background mode (`translucent` caps at 55; `opaque` at 100 is fully solid); scales the Shell glass tint |
| `shell_background` | `default` | Shell background: `default`, `opaque` (flat tint, no backdrop blur; still follows `shell_opacity`) or `translucent` (opacity capped at 55%, glass tint at 0.42); icons and text stay sharp; in Settings → Appearance → Shell |
| `bar_background`, `bar_opacity`, `bar_blur` | — | legacy taskbar Look keys: a pre-Shell config is migrated once into `shell_background`/`shell_opacity`/`shell_blur` (and other `shell_*` keys) and persisted; Shell surfaces no longer read these keys |
| `bar_extra_edges` | empty | extra panels on the same screens, comma list of `top|bottom|left|right` excluding the main edge, e.g. `top`; also in Settings → Taskbar → General (Advanced) |
| `taskbar_style` | `modern` | `modern` (floating rounded glass pill, drawn tray glyphs) or `classic` (full-width strip, text tray labels) |
| `font` | `Sans 10` | UI font family and size (pt) before `ui_scale` |
| `ui_scale` | `1.0` | global UI scale, clamped to 0.75–2.0 |
| `gaps` | `6` | tiling gap in logical pixels before `ui_scale` |
| `tiling` | `on` | start with tiling enabled |
| `tiling_layout` | `dwindle` | tiled layout: `dwindle` (Hyprland-style split halves), `master-stack` (master column left, stack right), `columns` (equal columns) or `grid` (near-square rows) |
| `tiling_master_size` | `55` | master column width in percent for `master-stack`, clamped to 25–75 |
| `desktop_icons` | `on` | show desktop icons (`off` hides them; the empty-desktop right-click menu still works) |
| `desktop_icon_size` | `48` | desktop icon tile size in logical pixels, clamped to 24–128 (scaled with `ui_scale`; cells grow from 96×104 at 48) |
| `desktop_auto_arrange` | `on` | keep icons in sorted auto-arranged cells (`off` honours dragged positions saved in `desktop-icons.tsv`) |
| `theme` | `system` | appearance base: `white`, `black` or `system` (follows desktop light/dark; legacy `polestar` -> `system`) |
| `palette` | `default` | `default`, built-in `cobalt`/`bloom`/`ember`/`moss`/`deepblack`/`deepred`, or a user theme file name in `~/.config/polaris/themes/` |
| `wallpaper` | (empty) | background image path, or `default` for the built-in image (empty = Mira active wallpaper, then built-in) |
| `wallpaper_fit` | `cover` | `cover`, `contain`, `stretch`, `center` or `tile` |
| `glass` | `on` | window glass: blurred backdrop for normal app windows (legacy fallback used only when migrating a pre-Shell config); does not change Shell surfaces |
| `glass_strength` | `50` | window glass tint strength 0–100: 0 opaque, 50 classic, 100 half the base tint alpha; Shell surfaces use `shell_glass_strength` |
| `window_transparency` | `0` | percent opacity removed from normal app windows (0–80) |
| `window_solid_fullscreen` | `on` | fullscreen windows are fully opaque with no backdrop blur; transparency and blur return when the window leaves fullscreen (window rules included) |
| `blur_mode` | `hybrid` | `live`, `cached` (reuse a wallpaper-only blur) or `hybrid` (cached while dragging/resizing, live when still) |
| `blur_passes` | `2` | blur kernel passes, clamped to 1–6 (2 passes with radius 16 matches the older 3/8 look at ~half the cost) |
| `blur_radius` | `16` | blur kernel radius, clamped to 1–32 |
| `frame_log` | `off` | log each 2 s frame-timing window and write the JSON snapshot to `<cache>/frame-times.txt` |
| `focus_rise_delay_ms` | `0` | delay before a newly focused window is raised in the stack, clamped to 0–2000 (focus itself stays immediate) |
| `app_icon` | (empty) | Start button icon: path (`/` or `~`) or icon theme name; empty falls back to `$XDG_CONFIG_HOME/polaris/appearance/app-icon.svg|png` then the default star |
| `window_rules` | (empty) | per-window rules: `app_id`/`title`/`role` globs; `float`, `tile`, `maximize`, `no-titlebar`, `opacity=10..100`, `transparency=0..80`, `blur=on|off`, `workspace=1..9`, `x`, `y`, `w`, `h`; rules separated by `;` |
| `window_titlebar` | `on` | show compositor title bars on normal windows (`off` = none); automatically hidden when a client draws its own decorations (CSD request or X11 `_MOTIF_WM_HINTS` with no title) |
| `window_button_order` | `min,max,close` | title-bar buttons left to right: comma list of `min`, `max`, `close` |
| `window_radius` | `10` | window corner radius, clamped to 0–32 logical pixels (scaled with `ui_scale`) |
| `window_shadows` | `on` | rounded shadows around normal floating windows |
| `window_borders` | `on` | 1 px theme-coloured border around normal windows, cut at `window_radius` corners |
| `window_animation_ms` | `150` | window open fade-in, clamped to 0–1000 ms (needs `animations = on` and non-zero) |
| `focus_policy` | `click` | `click` (click to focus) or `follow` (hover focuses normal windows; focus changes when the pointer enters a different window) |
| `focus_popups` | `on` | new windows and popups take focus and keep it until the pointer enters a different window (overrides `focus_stealing`; with `off`, focus-stealing prevention applies as before) |
| `animations` | `on` | short menu/notification/OSD/window animations, including the screenshot flash/shrink (skipped when off; the preview notification still appears) |
| `settings_advanced` | `off` | Settings window shows all rows (Advanced) instead of common rows (Normal) |
| `pinned` | `polaris-settings.desktop` on first run | comma-separated desktop ids pinned to the bar |
| `autostart` | (empty) | comma-separated desktop ids or commands started at login |
| `output_scale` | `1.0` | output scale factor (separate from `ui_scale`) |
| `pointer_speed` | `0.00` | libinput pointer speed −1.0–1.0 |
| `pointer_accel` | `adaptive` | `adaptive` or `flat` libinput acceleration profile |
| `mouse_natural_scroll` | `off` | invert mouse wheel |
| `scroll_factor` | `1.00` | scroll delta multiplier 0.25–2.0 |
| `touchpad_natural_scroll` | `off` | invert touchpad scroll |
| `touchpad_tap_to_click` | `on` | touchpad tap-to-click |
| `touchpad_tap_drag` | `on` | touchpad tap-and-drag |
| `touchpad_dwt` | `on` | disable touchpad while typing (when supported) |
| `keyboard_layout` | `us` | xkb layout or comma-separated list (`us,de`), up to 4 layouts; spaces/case normalized |
| `keyboard_repeat_rate` | `25` | key repeat rate (Hz) |
| `keyboard_repeat_delay` | `600` | key repeat delay (ms) |
| `xwayland` | `auto` | `auto` (lazy start) or `off` |
| `alt_tab_previews` | `on` | screenshot preview cards while cycling with `switch-windows` (default `Alt+Tab`; `off` = plain focus cycle) |
| `snap_layout_picker` | `on` | `Super+P` snap zone layout picker |
| `workspace_overview` | `on` | `Super+Tab` / `Super+O` 3×3 workspace overview |
| `workspace_switcher` | `on` | workspace dot switcher in the bar (`workspaces` arrangement token) |
| `hot_corners` | `on` | top-left corner opens the overview, top-right opens the launcher |
| `touchpad_gestures` | `on` | 3-finger swipe: horizontal switches workspace, up opens the overview |
| `session_restore` | `on` | reopen eligible windows on the next Polaris start |
| `launcher_calculator` | `on` | inline arithmetic with Enter-to-copy in the launcher |
| `lock_enabled` | `off` | lock screen service (`ext-session-lock-v1`: `Super+Shift+L` / `polaris-ctl lock` / idle timeout spawn the native `polaris-lock`, with `gtklock -d`/`swaylock` fallbacks only when it is missing); only applied at startup |
| `blank_timeout` | `0` | idle seconds before displays blank independently of locking; any input wakes (0 = 15 s after lock, or never when locking is off) |
| `idle_timeout` | `0` | idle seconds before auto-lock and before `state.json` reports `"idle": true`; any input resets it (0 = off) |
| `suspend_timeout` | `0` | idle seconds before secure suspend (locks first when `lock_enabled = on`); any input resets it; 0 = off |
| `lid_action` | `ignore` | `ignore`, `suspend` (systemctl) or `lock` (locks when `lock_enabled = on`, otherwise logs that the lock screen is disabled) when the lid closes |
| `quicksettings_clipboard` | `off` | opt-in Clipboard button in Quick Settings that opens clipboard history |
| `notifications_dnd` | `off` | do not disturb: new notifications stay in history but show no popup; turning it on also hides open popups |
| `notifications_timeout` | `5` | popup seconds when the sender gives no timeout, clamped to 0–60 (`0` = stay open) |
| `notifications_position` | `top-right` | `top-right`, `top-left`, `bottom-right`, `bottom-left` |
| `notifications_style` | `card` | `card` (badge and full text) or `compact` (narrower card with accent rail) |
| `notifications_urgency` | `all` | which popups appear: `all`, `normal` (urgency ≥ 1) or `critical` (urgency 2 only) |
| `notifications_opacity` | `85` | popup card base tint opacity when glass is active (30–100), then scaled by `bar_opacity`; flat fallback uses the Polaris Shell opacity |
| `notifications_width` | `0` | fixed popup card width in logical pixels, clamped to 0–560 (`0` = auto: 336 card, 264 compact; any non-zero width is at least 200) |
| `notifications_radius` | `12` | popup card corner radius in logical pixels, clamped to 0–32 (limited to half the card size) |
| `notifications_shadow` | `on` | soft drop shadow behind notification cards |
| `osd` | `on` | show the volume/brightness OSD card (`off` still applies the change and hides a visible card) |
| `osd_opacity` | `85` | OSD card base tint opacity when glass is active (30–100), then scaled by `bar_opacity`; flat fallback uses the Polaris Shell opacity |
| `osd_radius` | `14` | OSD card corner radius in logical pixels, clamped to 0–32 (limited to half the card height) |
| `night_light` | `off` | `off`, `on` (always) or `auto` (between from and to) |
| `night_light_temp` | `3500` | colour temperature in Kelvin, clamped to 1500–6500 (lower is warmer; 6500 is neutral) |
| `night_light_from` | `19:00` | start of the `auto` window, `HH:MM` local time (normalized to two-digit hour) |
| `night_light_to` | `07:00` | end of the `auto` window; may be earlier than `from` to wrap midnight; equal to `from` disables |

Default-app commands are single-line strings under 256 characters; arguments are split
like a shell (quotes and backslash escapes) and the opened path is appended as its own
argument, never interpreted by a shell. `polaris-ctl set-config <key> ""` clears one
back to the `xdg-open` fallback; invalid values are rejected without changing anything.


## Configurable actions

The `keybinds` key overrides the key for the configurable actions. Format:
`action=key;action=key`. A key is a key name (xkb keysym name such as `Return`, `grave`,
`space`, `Left`, a letter or digit) optionally prefixed with modifiers
`Super+`, `Ctrl+`, `Alt+` and `Shift+` (aliases `Logo`, `Win`, `Meta`,
`Control`), in any order. Supported actions and their defaults:

| Action | Default | Action | Default |
| --- | --- | --- | --- |
| `terminal` | `Return` | `launcher` | `d` |
| `close` | `q` | `tiling` | `t` |
| `fullscreen` | `f` | `reload` | `Shift+r` |
| `quit` | `Shift+e` | `lock` | `Shift+l` |
| `screenshot` | `Print` | `screenshot-area` | `Shift+Print` |
| `clipboard` | `v` | `keyboard-layout` | `space` |
| `overview` | `Super+Tab` | `snap-picker` | `p` |
| `focus-left` | `Super+Alt+Left` | `focus-right` | `Super+Alt+Right` |
| `focus-up` | `Super+Alt+Up` | `focus-down` | `Super+Alt+Down` |
| `swap-left` | `Shift+Left` | `swap-right` | `Shift+Right` |
| `swap-up` | `Shift+Up` | `swap-down` | `Shift+Down` |
| `switch-windows` | `Alt+Tab` | `same-app` | `Super+grave` |
| `taskbar-1`..`taskbar-9` | `Super+Ctrl+1`..`Super+Ctrl+9` | | |

Rules:

- A spec without Ctrl, Alt or Super (for example `d`, `Shift+r`, `Left`) is
  **implicit**: the active primary modifier is added, which is `Super` normally and
  `Alt` in nested / `modifier = alt` runs. An explicit chord such as `Alt+Tab`,
  `Super+Tab` or `Super+Alt+Left` is absolute and keeps working the same way in nested
  runs. `Print` and `Shift+Print` are global without any primary modifier (only
  Ctrl+Print is passed through to the focused app).
- Chords match the exact set of active modifiers, so `Alt+Tab` no longer collides
  with `Super+Tab` and `Alt+1..9` is free for applications.
- `switch-windows` and `same-app` accept an extra Shift (and `Shift+Tab` /
  `ISO_Left_Tab`) to cycle in reverse.
- `swap-*` only swaps tiles while the focused window is tiled; otherwise they keep the
  floating snap behaviour. `focus-*` focuses the nearest tile while tiled; in floating
  mode it keeps the older snap left/right and maximize/minimize behaviour.
- `taskbar-1..9` follow taskbar order: pinned apps in `pinned` order first, then
  the remaining windows on the current workspace in bar order (grouped by app id when
  `bar_grouping = on`). Activating the focused item minimizes it, otherwise the next
  window of that app is focused; an index with no item is consumed without effect.
- Workspace digits (`Super+1..9`, `Super+Shift+1..9`, or `Alt+` digits when Alt is
  the primary modifier) are built in and not part of the `keybinds` list.

Unknown actions or keys fall back to the default for that action. Example:

    keybinds = launcher=w;quit=Shift+x;switch-windows=Super+Tab;overview=Super+o

The Settings window (Shortcuts page) captures full modifier chords and writes this
value through `set-config`; assigning a chord that is already used moves the other
action to the previous key of the edited one, so bindings stay conflict-free.

## Extras

The optional helpers can each be switched off on their Settings page (Taskbar → Items
for workspace dots, Windows → Tiling for the snap picker, Windows → Focus for Alt+Tab
previews and the overview, Shortcuts → Hot corners, Mouse & Keyboard → Touchpad →
Touchpad gestures, Power & Session → Restore session, Apps → Launcher calculator) or
with `set-config <key> off`; while closed they allocate no buffers, run no timers and
cost nothing at idle.

- **Alt+Tab previews** — with `alt_tab_previews = on`, `Alt+Tab` (or the bound
  `switch-windows` chord) opens preview cards with thumbnails and titles; Tab/Shift+Tab
  steps, Enter or releasing the modifier commits, Esc cancels, clicking a card focuses
  that window. With previews off the same chord switches immediately.
- **Workspace overview** (`Super+Tab`, `Super+O`, top-left hot corner, 3-finger swipe up) — 3×3 grid
  of windows with their workspace layouts; arrows move, Enter switches, click a tile to
  switch, Esc or the same shortcut closes it.
- **Snap layout picker** (`Super+P`) — Columns, Rows and Quadrants zone cards; click a
  zone to snap the focused window, Esc cancels.
- **Hot corners** — the top-left corner opens the overview, the top-right corner opens
  the launcher; a corner latches until the pointer moves more than ~56 px away.
- **Touchpad gestures** — a 3-finger horizontal swipe switches workspace, a 3-finger swipe
  up opens the overview.
- **Session restore** — on graceful exit eligible windows (tiled/floating, not
  settings/transient surfaces) are written atomically to
  `$XDG_STATE_HOME/polaris/session` (default `~/.local/state/polaris/session`); the next
  start reopens their apps and reapplies workspace and geometry. `session_restore = off`
  disables saving and reopening.
- **Launcher calculator** — type arithmetic with `+ - * / % ^ ( )` (for example
  `12*(3+4)`) in the launcher; a `= result` strip appears and Enter copies the result to
  the clipboard and closes the launcher.
- **Bar workspace switcher** — nine dots in the bar (`workspaces` token, centered by
  default); click a dot to switch workspace. Turn `workspace_switcher` off to hide it.

`polaris-ctl extras [status|alt-tab|alt-tab-reverse|overview|overview-close|snap-picker|snap-close|close]`
drives the overlays and reports `extras <mode> selected <n> hover <n>` or `extras closed`.

## Keyboard layouts

`keyboard_layout` accepts one xkb layout (`us`) or a comma-separated list of up to four
(`us,de,fr`, default `us`). Values are trimmed, lowercased and validated; empty segments,
invalid characters or more than four layouts are rejected and the previous value stays.
Switching rebuilds the xkb keymap for every keyboard, so clients immediately see the new
layout:

- `Super+Space` (action `keyboard-layout`, default `space`) cycles to the next layout.
- `polaris-ctl keyboard-layout` prints `keyboard-layout <index>/<count> <name>`.
- `polaris-ctl keyboard-layout next` advances; `keyboard-layout set <index|name>` picks
  the 1-based index or layout name (case-insensitive).
- `state.json` carries `keyboard_layout`, `keyboard_layout_index` (1-based),
  `keyboard_layout_count` and `keyboard_layouts`. Reloading the config keeps the active
  layout when it is still in the list, otherwise clamps to the last entry.
- `polaris-ctl night-light` prints `night-light <mode> <active|inactive> <temp>K from
  <from> to <to>`; `night-light on|off|auto` and `night-light temp <1500-6500>` set
  and save the keys. `state.json` adds `night_light`, `night_light_active`,
  `night_light_temp`, `night_light_from` and `night_light_to`.

Mouse and touchpad keys (`pointer_speed`, `pointer_accel`, `mouse_natural_scroll`,
`scroll_factor`, `touchpad_natural_scroll`, `touchpad_tap_to_click`,
`touchpad_tap_drag`, `touchpad_dwt`) and keyboard repeat keys are applied live on reload
and via `set-config` to existing libinput devices, and stored for devices connected later.
Glass strength and window transparency are also live: `glass_strength` scales the tint
alpha of the shared glass helper (`pglass_tint_alpha`), and `window_transparency`
updates scene opacity on every mapped toplevel. `blur_mode`, `blur_passes` and
`blur_radius` re-apply to the blur nodes on reload; `polaris-ctl blur-status [--json]`
prints the active mode, cache state, passes and radius. `focus_rise_delay_ms` applies
to the next focus change. `window_rules` reloads immediately:
`no-titlebar`, per-window `opacity`/`transparency` and `blur` refresh on open windows,
while workspace, geometry, float/tile and maximize actions apply when a window next
opens. `frame_log` turns on periodic frame-timing logging; `polaris-ctl frame-times
[--json]` reads the live counters at any time. Window style
keys (`window_titlebar`, `window_button_order`, `window_radius`, `window_shadows`,
`window_borders`) re-apply to every open window on reload; `window_animation_ms` and
`focus_policy` take effect on the next window event. Desktop keys (`desktop_icons`,
`desktop_icon_size`, `desktop_auto_arrange`) apply live in `polaris-desktop` on its
1.5 s config check; toggling `desktop_auto_arrange` on snaps icons back to sorted cells,
toggling it off restores the saved manual positions without deleting them.
