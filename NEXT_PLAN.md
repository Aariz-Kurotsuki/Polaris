# Polaris next plan

Updated after Round 2 Phase G (clock rebuild: alarms off by default, timer, stopwatch;
A–G done, Phase H next).
Ranked by value divided by risk; each item is small, tested headless with isolated
HOME/XDG under /tmp, then committed and pushed.

1. ~~**Phase B remaining — desktop surface**~~ — DONE (B3): `polaris-desktop` icon layer with
   multi-select, drag/grid snap, open, rename, copy/paste, new folder, Trash/delete with
   confirmation, plus right-click context menus on desktop, icons, taskbar, tray, clock,
   pinned/running tiles and title bars. Verified `/tmp/polaris/test-b3.sh` normal + ASan.
2. **Phase C — own services, started only when needed** — done: C1 screenshot with area
   select (`Super+Shift+S`), C2 D-Bus notifications (`org.freedesktop.Notifications`) with
   popup cards, memory history and do-not-disturb, C3 volume/brightness media keys with OSD
   (wpctl/pactl, logind SetBrightness with test hooks) plus instance lock and D-Bus/process
   isolation; C4 clipboard history window (`Super+V`, owned selection, `clipboard-view`/
   `clipboard-set`); C5 keyboard layout switching (`keyboard_layout = us,de` lists,
   `Super+Space`, `keyboard-layout` IPC, state fields); C6 panel toggle cards for Wi-Fi
   (`nmcli`, connected SSID shown), Bluetooth (`bluetoothctl`) and Power mode
   (`powerprofilesctl`, cycles available profiles), refreshed on open, after an action
   and every 30 s only while the panel is open (C locale, hard timeouts, clean
   `Unavailable` fallback); C7 night light (`night_light = off|on|auto`,
   `night_light_temp = 1500..6500`, `night_light_from`/`night_light_to = HH:MM`, top
   scene overlay with blackbody tint, single event-loop timer for the next auto boundary,
   `polaris-ctl night-light [on|off|auto|temp <K>]`, state fields, tint hidden from
   screenshots); C8 default apps (`default_browser`, `default_file_manager`,
   `default_editor` command lines routed by `open-path` via directory/browser/text
   classification in `src/common/apps.c` with a bounded text sniff for unknown names,
   no-shell argv split, `xdg-open` fallback, warning on missing program, empty value
   clears via `set-config`); C9 optional login-session helpers in `contrib/`
   (`polaris.desktop` + `polaris-session` wrapper exporting the session environment,
   private `dbus-run-session` only when no bus is configured, `POLARIS_BIN` override,
   runtime-dir checks; not installed by `make`). Remaining: password prompt agent;
   idle/lock only if safely testable; snap assist, Alt+Tab previews, drag-and-drop,
   multi-monitor, emoji picker. (Autostart exists from M4; extend if needed.)
3. ~~**Phase D — settings rebuild**~~ — DONE (core): sidebar + search, nine pages (Desktop,
   Appearance, Display, Input, Keybinds, Apps, Services, Night light, System), Desktop
   layout cards (Nova, Orbit presets + live Custom card),
   live night-light status line, service action rows and power confirm. Theme work DONE
   (after user feedback dropped the custom editor): White/Black/System(default) theme
   cards with palette-aware miniature previews (System split light/dark, portal
   colour-scheme sampled once at compositor start, `POLARIS_SYSTEM_APPEARANCE` override),
   five built-in palettes as "pellets" in Settings (Default/Cobalt/Bloom/Ember/Moss, 3
   overlapping dots per tile, inspired by the Freecode desktop palette UI, own colours),
   user theme files discovered as extra pellets, `theme`+`palette` config keys with
   validation, unit + headless tests and full Themes docs. Display page DONE: edits
   stage locally, Apply pushes `output_scale`/`xwayland`/`modifier` and arms a 15 s
   "Keep these changes?" countdown; Keep/Revert buttons or Enter/Esc; timeout, window
   close and SIGTERM/SIGINT/SIGHUP revert the last kept values; pure discard writes
   nothing; headless test passes.
4. ~~**Phase E — look**~~ — DONE: shared blurred-wallpaper glass cache in the runtime
   dir (`glass.meta`/`glass.raw`, reduced to at most 512 px, 3-pass box blur, atomic
   write, validated read, 1 s stat throttle) used by bar/launcher/panel (aligned via the
   new `rect <app_id>` IPC) and by the compositor context menu, notification cards and
   OSD; rounded glass cards + layered shadows; modern notification card (336 px, letter
   badge, slide+fade 150 ms); menu fade 120 ms, OSD fade 130 ms; `glass`/`animations`
   config keys + Settings Appearance toggles. Verified `/tmp/polaris/test-look.sh`
   PASS=26 FAIL=0, theme regression PASS=51, screenshots inspected. Third-party window
   rounded corners remain out of scope (no wlroots 0.20 scene corner-radius API).
5. ~~**Phase F — wallpaper**~~ — DONE: always-on wallpaper with a procedural built-in
   polar-night sky (`src/common/wallpaper.c`, rendered directly with cairo, no startup PNG
   or decoder), fit modes `cover`/`contain`/`stretch`/`center`/`tile` with letterboxing
   in the theme background, candidate resolution config → Mira active → built-in with
   skip-on-failure and one warning, 2 s poll, glass published from the same decoded image,
   read-only Mira (`atlas-bg`) cache/config/library/active/live.pid/status.json readers
   (live hides Polaris' wallpaper node while Mira's live scene shows), on-demand
   `polaris-wallpaper` picker (glass card, fit chips, Built-in + Mira library tiles,
   keyboard/mouse/wheel, Enter applies via `set-config`), Settings Appearance rows
   "Choose wallpaper…" and "Wallpaper fit", JSON/status fields, `wallpaper-picker` IPC,
   gdk-pixbuf decoding in `polaris`/`polaris-wallpaper` only documented in
   `docs/dependencies.md`. Fixed quick close/open races for picker and launcher PIDs.
   Unit test `test_wallpaper` added; `/tmp/polaris/test-wallpaper.sh` PASS=92 FAIL=0
   (twice), look regression PASS=26, theme2 PASS=52, screenshots inspected; bench
   compositor PSS 18.7–18.8 MB, total 38.6 MB with launcher, idle CPU 0.000%.
6. ~~**Phase G — clock**~~ — DONE: rebuilt `polaris-clock` with four tabs (Clock, Alarms,
   Timer, Stopwatch) in a glass card at 480×470; alarms off by default (one 05:00 alarm
   pre-filled off, up to 8 daily alarms, add/remove/toggle/±5 min/±1 min); 24-hour day
   ring with alarm markers and next-alarm line; timer 5 s–24 h with presets, start/pause/
   reset and ±1 min/±10 s; stopwatch with centisecond display and up to 64 laps/splits;
   header follows the active tab; ringing banner (pulse) + synthesized `alarm.wav` looped
   via `pw-play`/`paplay`/`aplay` (auto-stop 600 s) + desktop notification; dismiss by
   Space/Return/Esc/click; `clock.state` (0600, atomic, corrupt-safe) for tab/alarms/timer
   duration; `clock.json` version 2 (alarms[], ringing_kind, tab, timer, stopwatch);
   `--alarm`, `--timer`, `--timer-run`, `--ring-now`, `--no-window`; pure `clockcore`
   module with `tests/test_clock`. Loaded-host-safe alarm window check; **no system
   timers/alarms of any kind**. Unit tests ALL PASSED; `/tmp/polaris/test-clock.sh`
   PASS=115 FAIL=0; screenshots inspected light+dark; bench compositor PSS 18.3 MB, total
   37.3 MB with launcher, idle CPU 0.000%.
7. **Phase H — constellation mesh and sync** — status mesh across ATLAS apps and sync with
   them.
8. ~~**User docs**~~ — DONE: `docs/user-guide.md` added and README/docs/keybinds/dependencies/
   architecture/benchmarks updated for Round 2 A–C3 and isolation; keep extending as Phases
   D–H land (themes/wallpaper/glass, clock rebuild, mesh).
9. **Integration tests in repo** — the headless/virtual-input scripts live under /tmp/polaris
   (not in git); ask the user before copying them into tests/integration.
10. **Hardware verification** — real keyboard/pointer/touchpad, lid switch, XWayland resize,
    multi-output, live-session nested run; see MORNING.md UNVERIFIED.

Safety and testing rules stay as in `AGENTS.md`: no sudo, no package installs, no writes
outside the repo and /tmp, never touch mango, headless first, every test under `timeout`,
one heavy build at a time, sanitizer build for correctness. Never run real suspend, reboot,
poweroff or logout in tests; never change real brightness, volume, network or Bluetooth in
tests; `POLARIS_TEST_POWER_BLOCK=1` on headless logs power actions instead.
8. ~~**Round 4 — SceneFX GPU glass**~~ — DONE and merged to `main`: GPU backdrop blur,
   full-frame rounded window corners/shadows, alpha masks for shell glass clients,
   symbol-binding guard, crash fixes and live glass-toggle redraws. Headless dark+light
   lifecycle PASS (`make -j1 test` PASS, idle CPU ~0%, 0.0–0.25% samples) and
   `scripts/test-isolation.sh` PASS (Xwayland `kill -9`/lazy respawn, BloomX process-group
   `SIGKILL`/`SIGHUP`, compositor survives). Matched nested real-i915 drag benchmark on
   the HD 3000 passed smoothness: Polaris blur-on ~61 fps, p95 gap 17.89–18.12 ms, max
   20.71–22.58 ms, zero gaps >25 ms, drag CPU 6.4–7.3% vs Mango blur-on 5.1–6.5% (p95
   17.60–17.63 ms); blur-off controls confirm blur active in both. Merged to `main` and
   pushed, not installed system-wide. Remaining UNVERIFIED: real DRM/HD 3000 session
   output, real display-manager/TTY login, long-session memory and desktop feel.

9. **Polaris UI Round 2 — finish the new UI pass** — (a) ~~Settings `Normal`/`Advanced`
   mode toggle (`settings_advanced`) + search filtering across all 12 pages~~ — DONE
   (headless verified, committed); (b) ~~wire
   `window_titlebar`, `window_button_order`, `window_radius`, `window_shadows`,
   `window_borders`, `window_animation_ms`, `focus_policy` in compositor/titlebar/input/fx~~
   — DONE (headless verified, committed); (c) ~~wire `desktop_icons`, `desktop_icon_size`,
   `desktop_auto_arrange`~~ — DONE (headless verified, committed); (d) ~~wire `bar_grouping`
   and `bar_blur`~~ — DONE (headless verified, committed); `bar_autohide`, `bar_per_screen` — DONE
   (headless verified, committed); (e) ~~taskbar
   depth/hover polish + notification/OSD appearance keys~~ — DONE (headless verified,
   committed); (f) profile blur drag CPU and
   optimize without lowering quality; (g) re-inspect screenshots at 0.75/1.0/1.5 across
   layouts and update docs before each commit.
