# Polaris — overnight list final report (Round 6)

_Last updated: 2026-12-30. All nine items in the overnight list are implemented, tested
and committed; Polaris is pushed to `origin/main` and ATeX to `origin/main`. Details
and older rounds are in `PROGRESS.md`; measurements in `docs/benchmarks.md`._

## Summary

- **Items 1–9: DONE.** None of the step 9 extras had to be dropped: with every extra
  closed the compositor has **0 KB idle RAM delta and 0 idle CPU**; overlays free their
  memory on close.
- **Polaris:** `make -j1` builds clean, `make -j1 test` prints **ALL TESTS PASSED**;
  headless functional suite for the extras passes **35/35**.
- **AteX:** item 8 committed at `b06a27c`; working tree clean.
- **Installed system binaries are older than this tree** — reinstall (commands below)
  before judging anything in a real session.

### Commit map

| Item | Commit | What |
| --- | --- | --- |
| 1 | `5598fd0` | Multi-scale screenshots and scale/clamp of special windows; launcher clamped to work area |
| 2 | `610e533` | RAM/CPU/wakeup stress measurements; captured tool children die with parent (no more orphan `bluetoothctl`) |
| 3 | `58f8cd8` | Scene nodes for xdg popups so app context menus are visible |
| 4 | `15024b8` | Whole-WM security/bug audit, `SECURITY.md`, private runtime dirs, atomic image writes, IPC peer checks, image limits |
| 5 | `e8f0526` | Taskbar edit mode (edge/float/height/reset/save), flexible spacers, drag-reorder |
| 6 | `d2f121d` | 22 official Fluent UI System Icons (MIT) for bar, panel, desktop, settings |
| 7 | `cc4e098` | Settings: Tiled windows page, Personalization controls, app pickers, numeric rows, keybinds, window rules |
| 8 | ATeX `b06a27c` | Rubber-band selection, chooser image previews, Enter-always Save/Open, Trash/Delete permanently |
| 9 | `0e9575c` (docs `7c3152f`) | On-demand extras + toggles + measurements |
| Follow-up | `ea24bcb` | Blur tuning/modes, frame timing, blur/transparency rules, focus rise delay, appearance icon, glass text lift |
| Follow-up | `d5d348a` | Fix install path of bundled icon README |
| Follow-up | `db46d9d` | Client min/max resize limits, X11 titlebar auto-hide, fullscreen blur, hybrid blur default |

## Follow-up fixes (real-hardware feedback, 2026-12-30)

- **Resize limits:** floating windows clamp to xdg-shell/X11 min/max sizes during edge
  drags, `polaris-ctl resize`, placement and client state updates; left/top drags keep the
  opposite edge fixed. Test in a fresh session or isolated headless session.
- **Title bar auto-hide:** X11 apps with `_MOTIF_WM_HINTS` no-title (and runtime changes)
  hide the Polaris title bar like Wayland CSD apps; `window_titlebar = on` still shows it
  for default-decorated clients.
- **Fullscreen blur/transparency:** fullscreen windows keep their blurred backdrop and
  window transparency.
- **Default `blur_mode = hybrid`:** cached wallpaper blur while dragging/resizing, live
  blur when still. `live` and `cached` remain selectable in Personalization → Advanced.
- **Docs:** `PROGRESS.md` records the follow-up commits; `BLUR_EXPERIMENT.md` tracks the
  slow-GPU blur experiments.
- **Clipboard + blur smoothness:** history now listens to the seat `set_selection`
  signal so Xwayland/X11 copies are captured too (and no longer closes the source's pipe
  write end, which broke async XWM transfers). Blur defaults are `blur_passes = 2`,
  `blur_radius = 16`, `blur_mode = hybrid` for the old 3/8 look at ~half the cost.
  **Reinstall and start a fresh Polaris session** before testing; the old installed
  binary predates the resize/titlebar fixes and these clipboard/blur fixes.

## How to test each item

Run these inside a **fresh Polaris session** (after reinstalling) or in an isolated
headless/nested test session; never against the live Mango session.

1. **Multi-scale screenshots** — set `ui_scale = 0.75`, `1.0`, `1.5` (Settings → Display
   or `polaris-ctl set-config ui_scale 1.5`) and open the launcher, start menu, quick
   settings, calendar, Settings, clipboard window, wallpaper picker; everything should
   scale, stay centred and fit inside the work area. Test with Nova/Orbit/Custom layouts.
2. **RAM/CPU/wakeups + orphan fix** — open and close the quick-settings panel ~20 times in
   a row, then check `pgrep -fa bluetoothctl` (no pile of orphans), and watch
   `polaris`/`polaris-bar` RSS in `htop` for growth. Stress table is in
   `docs/benchmarks.md` (Round 6 step 2).
3. **xdg popups** — right-click inside GTK/Qt apps (browser page, text editor, Settings
   list): their own context menus should appear at the pointer and stay above windows.
4. **Security/bug audit** — read `SECURITY.md`; `make test` covers private runtime dir,
   atomic PNG writes/symlink safety and PNG dimension guards. Runtime dir / IPC socket
   must be `0700`/`0600`; a symlinked runtime dir is refused.
5. **Taskbar edit + spacers** — right-click the taskbar → **Edit Taskbar**: cycle Edge,
   toggle Float/Flat, H−/H+, add a Spacer chip, drag chips across zones, Reset, Save.
   Check all four bar edges and that the layout persists after Save.
6. **Icons** — after install, the Settings search box shows the Fluent magnifier,
   quick-settings cards show Wi-Fi/Bluetooth/Power icons, the bar shows volume/Wi-Fi/
   battery/settings Fluent glyphs while real app icons still come from your icon theme
   (licence in `assets/icons/fluent/LICENSE`).
7. **Settings** — open `polaris-settings`: **Tiled windows** page (layout, master size,
   gaps, borders, placement), **Windows** (focus new windows, focus stealing), 
   **Personalization** (icon/cursor theme, cursor size, accent colour, menu radius,
   opacity), numeric rows with `[-] value [+]` and footer presets, **Apps** default
   browser/file manager/editor pickers with icons, **Keybinds** capture, **Window rules**
   editor (also reachable by `polaris-settings --section Keybinds` / `Window rules`).
8. **AteX UI** — in `atex-ui`'s main file view drag a rubber band over several files,
   press Delete (goes to Trash), then right-click → **Delete permanently…** and confirm
   the prompt. In the file picker / Save As dialog drag-select files, select an image to
   see its preview, click elsewhere in the dialog and press Enter — Save/Open still
   triggers for the current selection.
9. **Extras** — open **Settings → Extras** (eight switches, all on by default) or use
   `polaris-ctl set-config <key> on|off`:
   - `alt_tab_previews`: hold Super (or Alt when nested) and press Tab — preview cards
     with thumbnails/titles; Tab/Shift+Tab steps, Enter/click/release commits, Esc
     cancels. Off = plain focus cycle.
   - `workspace_overview`: `Super+O` — 3×3 workspace grid; arrows+Enter or click a tile
     switches, Esc or `Super+O` closes.
   - `snap_layout_picker`: `Super+P` — Columns/Rows/Quadrants cards; click a zone snaps
     the focused window, Esc cancels.
   - `hot_corners`: push the pointer into the top-left corner (overview) or top-right
     corner (launcher); move ~56 px away to re-arm.
   - `touchpad_gestures`: 3-finger horizontal swipe switches workspace; 3-finger swipe
     up opens the overview (real touchpad needed — see UNVERIFIED).
   - `session_restore`: open a couple of windows, exit Polaris gracefully
     (`Super+Shift+E` and confirm the power prompt, or `polaris-ctl power logout --ask`), start
     Polaris again — the apps reopen in the same workspaces/geometry. Off = no save or
     restore. Saved file: `~/.local/state/polaris/session`.
   - `workspace_switcher`: nine dots centred in the bar; click any dot to switch. Off
     hides the dots and clicks there do nothing.
   - `launcher_calculator`: open the launcher (`Super+D`), type `12*(3+4)` — a
     `= 84` strip appears; Enter copies `84` to the clipboard and closes the launcher.
   - IPC helpers for testing: `polaris-ctl extras status|alt-tab|alt-tab-reverse|overview|overview-close|snap-picker|snap-close|close`.
   - Toggle each switch off and confirm the corresponding shortcut/gesture/widget does
     nothing and everything else keeps working.

## Measurements (headless GLES2, isolated HOME/XDG, 2026-12-30)

Full table in `docs/benchmarks.md` (Round 6 step 9). Summary:

- **Idle, all extras off vs each individually on vs all on:** compositor PSS 35 452 kB,
  RSS 79 472 kB, **0 CPU ticks over 2 s** in every state — every extra costs nothing
  while closed/unused.
- **Overlays (with two foot windows, baseline PSS 37 265 kB):** open deltas Alt+Tab
  +11 556 kB, overview +8 104 kB, snap picker +8 124 kB; after close PSS is within
  +759…+919 kB of baseline (one-time GL/cairo cache warm-up) and stays flat after 5
  repeated overview open/close cycles (+5 kB). `extras_close` frees the screenshot and
  overlay buffer and calls `malloc_trim(0)` so pages go back to the OS.
- **Bar:** `polaris-bar` PSS 9 227 kB with switcher on / 9 205 kB off, 0 CPU ticks/2 s.
  **Launcher:** 6 128 kB with calculator off / 6 107 kB on, 0 CPU ticks/2 s; the launcher
  process exits when closed (memory fully released).
- **Decision:** no extra was left out; none raised idle RAM/CPU noticeably or made the
  compositor less smooth in headless tests.

## Install commands (not run — need sudo)

**Polaris** (keeps the existing `/usr/share/wayland-sessions` location; icons, licence
and Settings entry install under `/usr/local`):

```sh
cd ~/Projects/atlas-wm
make -j1 && make -j1 test
sudo make install PREFIX=/usr/local SESSIONDIR=/usr/share/wayland-sessions
```

Then log out and pick **Polaris** at the display manager (or start a new session).

**AteX** (headless CLI + GTK3 UI, desktop entry and icon; needs GTK3 dev packages
already present on this machine):

```sh
cd ~/Projects/atex
make -j1 && make ui && make test
sudo make install-all PREFIX=/usr/local     # atex + atex-ui + desktop entry + icon
# or only the desktop UI: sudo make install-ui PREFIX=/usr/local
```

## Not done / UNVERIFIED (need your real session)

- **Real touchpad 3-finger gestures** — not exercised; the virtual pointer cannot
  generate touchpad swipe events. The swipe begin/update/end handlers were reviewed and
  compile clean, but the gesture feel is UNVERIFIED.
- **Real GPU/DRM visuals and smoothness** of Alt+Tab previews, overview, snap picker,
  hot corners, cursor/overlay feel, and multi-scale scaling on the actual display.
- **Real-session session restore** (login → exit → reopen on the actual desktop and
  display manager), and real apps' transient/settings window exclusion.
- **Real AteX GTK desktop feel** (rubber-band selection, previews, confirmation dialog
  layout, focus after clicking elsewhere) — verified headlessly/build-tested only.
- **Real hardware keyboard/pointer/touchpad feel**, display-manager/TTY login with the
  newly installed binaries, real brightness/volume OSD, real multi-output, real reboot/
  poweroff dispatch, real D-Bus urgency, and real GTK/Qt popup grabs on DRM.
- The live Mango session, real system volume/brightness/network/Bluetooth and real user
  files were not touched.

## Good to know

- Extras are all opt-out in **Settings → Extras** and `~/.config/polaris/config`
  (`alt_tab_previews`, `snap_layout_picker`, `workspace_overview`,
  `workspace_switcher`, `hot_corners`, `touchpad_gestures`, `session_restore`,
  `launcher_calculator`; all default `on`).
- New keybind actions `overview` (default `o`) and `snap-picker` (default `p`) can be
  changed under `keybinds` or in Settings → Keybinds.
- The bar's default arrangement now centres the workspace switcher:
  `left:start,showdesk,apps;center:workspaces;right:tray,notifications,mesh,clock`.
  Existing configs with an explicit `bar_arrangement` are untouched; add `workspaces`
  to a zone to enable the dots, or turn `workspace_switcher` off.
- Docs updated: `README.md`, `docs/keybinds.md`, `docs/user-guide.md`,
  `docs/architecture.md`, `docs/benchmarks.md`; earlier security notes in `SECURITY.md`.
- Test harnesses live under `/tmp/opencode/r5/` (temporary; not part of the repo).

## Latest fix (idle screen-blank setting)

- **Power & Session → Screen blank after** (`blank_timeout`, seconds idle, default 0)
  restores control over when the screen goes black. Setting a value blanks displays
  after that many idle seconds independently of locking; `0` keeps the current
  15 s-after-lock blanking (or never when locking is off). Changes apply on reload;
  input wakes the display. Verified headlessly (`e2e_blank.sh` 5/5, `e2e_idle.sh`
  12/12, unit tests 14/14); live session untouched.

## Latest work (Polaris Shell independent appearance — item 1)

- **Settings → Appearance → Shell** (4th tab): independent Polaris Shell White/Black base
  (`shell_theme`, never `system`), Shell palette tiles (`shell_palette`), Shell accent
  colour (`shell_accent_color`), Shell glass surfaces (`shell_glass`), Shell glass
  strength (`shell_glass_strength`), Shell backdrop blur (`shell_blur`), Shell opacity
  (`shell_opacity`) and Shell background mode (`shell_background`).
- Shell surfaces (taskbar, multi-monitor panels, Start menu, launcher, Quick Settings and
  calendar panels, context menus, notifications, OSD, confirm card, power screens,
  wallpaper picker and Settings itself) use the Shell look; the window/system theme and
  window glass no longer affect them, and Shell blur no longer depends on `glass`.
- Existing configs migrate once: missing `shell_*` keys are filled from the legacy
  `theme`/`palette`/`accent_color`/`glass`/`bar_blur`/`glass_strength`/`bar_opacity`/
  `bar_background` keys and persisted, preserving the current look (`theme = system`
  freezes to the currently resolved base). Legacy keys are kept untouched.
- Verified headlessly (isolated): `make -j1` clean, `make -j1 test` 15/15,
  `e2e_shell.sh` 58/58; live session untouched. Docs updated: `docs/user-guide.md`,
  `docs/keybinds.md`, `docs/architecture.md`, `README.md`.
- Temporary for the live session during this work: `idle_timeout = 0` in
  `~/.config/polaris/config` (backup in `/tmp/opencode/config-live-backup-085834`;
  original was 300). After updating to a build with `blank_timeout`, restore
  `idle_timeout = 300` and set `blank_timeout = 86400` (or a large value) to keep
  auto-lock at 5 min without blanking.

## Latest work (tray dropdown menus and icons — item 3)

- Right-clicking a StatusNotifierItem chip in the bar now opens its real dbusmenu
  dropdown as a Polaris menu overlay (separators, disabled entries, toggle checkmarks,
  submenu chevrons; click or Right enters a submenu, Esc or Left goes back, Esc at the
  root closes). Items without a usable menu fall back to `ContextMenu`.
- Tray icons now come from `IconThemePath` directories or SNI `IconPixmap` data, with
  the theme icon name as fallback. Pixmaps are size-limited (256x256), the closest to
  32 px is used, and converted PNGs are cached under `$XDG_CACHE_HOME/polaris/tray-icons/`
  with stale files removed.
- Huge menus are bounded: up to 96 nodes are cached and each page shows 18 entries plus
  `+N more`. The old `polaris-ctl tray activate|context|menu` commands still work, and
  `tray popup <service>` opens the same dropdown from IPC.
- Verified headlessly in an isolated session (component/unit tests all pass,
  `e2e_tray.sh` 72/72); live session untouched, installed binaries not yet updated.

## Latest fix (volume/brightness keys on the lock screen)

- Media keys (`XF86AudioRaiseVolume`/`LowerVolume`/`Mute`, `XF86MonBrightnessUp`/`Down`)
  now work while the session is locked. The compositor handles them itself and consumes
  them, so they never reach the password prompt.
- The volume/brightness OSD now has its own scene layer and is shown above the lock
  screen for 1.5 s, then hidden automatically.
- Verified headlessly in an isolated session: unit tests all pass, `e2e_lockmedia.sh`
  27/27 (fake `wpctl` and fake backlight tree; password unlock still works afterwards).
  Live session untouched; installed binaries not yet updated.

## Latest work (local-only album art — item 4)

- Quick Settings media card and lock screen media card now show album art, but only from
  local `file://` cover files. The compositor bounds the source (<= 8 MiB, <= 4096 px
  side), scales it to <= 512 px, and caches one PNG under
  `$XDG_CACHE_HOME/polaris/media-art/`. Remote `http(s)` art is never fetched; the
  cards keep their built-in glyph.
- Verified headlessly in an isolated session (unit tests all pass, `e2e_mediaart.sh`
  40/40, screenshots inspected); live session untouched, installed binaries not yet
  updated.

## Latest fix (Power & Session page — item 5)

- Reviewed the Settings > Power & Session page from headless screenshots; the three
  idle timeout row descriptions were cut off mid-word, so they were shortened to fit
  cleanly. Everything else on the page looked right; screenshots re-checked after the
  change.

## Latest fix (lock PAM service selection — item 6)

- The locker now uses the dedicated `polaris-lock` PAM service automatically when
  `/etc/pam.d/polaris-lock` is installed (it is on this machine), and falls back to
  the system `login` service otherwise. An explicit `--pam-service NAME` still wins.
- To verify after installing the new binaries: run `polaris-lock --print-pam-service`
  (expect `polaris-lock` here, or `login` if the dedicated file is absent). The locker
  also logs `lock: PAM service <name>` when it starts. No PAM files were installed or
  changed; full isolated lock regression passes.

## Latest feature (separate lock background — item 8)

- The lock screen can now use its own background image, independent of the desktop
  wallpaper. On Settings > Power & Session set `Lock background` to an image path
  (leave empty to keep using the wallpaper), then optionally `Lock background fit`
  (cover/contain/stretch/center/tile), `Lock background dim` (0-90) and
  `Lock background blur`. Config keys: `lock_background`, `lock_background_fit`,
  `lock_background_dim`, `lock_background_blur`.
- Bad or oversized paths warn and fall back to the desktop wallpaper; the image is
  decoded with the same bounded loader as wallpapers. Headless lock screenshots
  confirmed the custom image, dim, blur and fallback. Live session untouched.

## Latest feature (wallpaper-derived Shell and lock colours — item 9)

- **Settings → Appearance → Shell → Shell theme** now offers **Wallpaper** in addition
  to White and Black (`shell_theme = wallpaper`). It derives the Shell palette from the
  active wallpaper: a dark or light base chosen from the wallpaper, an accent from its
  most vivid colour, and guaranteed-readable text, cached under `~/.cache/polaris/`.
  `shell_accent_color` still overrides the accent. The lock screen uses the same
  derivation from its background image/wallpaper unless Lock Screen colour overrides
  are set. The system theme is never used. Existing configs keep their current look.
- Headless screenshots verified dark and light wallpapers, the accent override and the
  lock derivation. Live session untouched; binaries not yet reinstalled.


## Latest feature (custom lock cards — item 7)

- **Settings > Lock Screen** now lets you add up to 8 custom cards with the
  **New custom:** chips: Text, Quote, Notes, Image, Clock, Stat, Timer, Weather,
  Alerts (notification count). Select one in the preview to set its Title, Content,
  Colour, Backdrop blur, Duplicate or Delete it; the opacity, corner radius and font
  scale sliders then edit that card, and you can drag, resize and nudge it like the
  fixed cards. Save writes the layout atomically and the lock screen picks it up on
  the next lock.
- Content is plain text only (no commands or scripts). Weather is a manual note and
  never uses the network. Image cards load local files with a bounded loader; GIFs
  show their first frame (no frame animation yet) and pause with a placeholder on
  low battery. The notification card reads Polaris's cached state file every couple
  of seconds and shows "Unavailable" when it cannot.
- Headless screenshots verified all card types and the Settings editor; live session
  untouched; binaries not yet reinstalled.


## Latest: item 10 audit

- Audited every earlier request in PROGRESS.md/MORNING.md against the code; all
  numbered items and the lock cards are implemented. Two honest limits remain:
  GIF image cards show their first (static) frame, and notes are edited in
  Settings rather than on the lock screen. Weather is a manual note with no
  network access; there was no earlier request for live weather.
- Custom stat/clock/countdown/notifications cards now refresh on the stats tick,
  the notification counter only reads state.json while such a card is shown, and
  image cards are decoded once per file version. Ambient animation no longer
  wakes the locker while an output holds a compositor buffer (blanked screen).


## Latest: morning follow-ups

- Power/display confirmation card is now a dense flat card with no backdrop blur, so
  opening a power prompt no longer blurs the desktop behind it.
- Polaris Clock has a split-flap HH:MM flip clock (digits flip over 0.4 s on change,
  small seconds chip) and a Polaris Clock launcher entry (`contrib/polaris-clock.desktop`),
  so it is searchable in the launcher and can be pinned.
- ATLAS-Terminal (`ac1ff44`, pushed) follows the system light/dark appearance in the
  `atlas` theme live (`system`/`auto` aliases) via Polaris state, GSettings and GTK.
- Verified: make -j1, make -j1 test (ALL TESTS PASSED), isolated e2e_power 81/81,
  headless screenshot checks. Live session untouched; binaries/desktop file installed
  to /usr/local after verification.
