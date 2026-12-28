# Polaris next plan

Updated after Round 2 Phase C9 (optional login-session helpers; C1–C8 done).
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
   layout cards (Windows 11, Plasma, macOS-like, Hyprland presets + live Custom card),
   live night-light status line, service action rows and power confirm. Still to come:
   custom theme editor with live preview + built-in cobalt theme (next), and display
   changes with Apply / "Keep these changes?" 15 s revert.
4. **Phase E — look** — dark/light/custom themes, glass from a prepared wallpaper blur,
   rounded corners, shadows, optional short animations.
5. **Phase F — wallpaper** — always show one; own built-in default, image picker and fit
   modes; read Mira (`atlas-bg`) interface without editing its repo, fall back gracefully.
6. **Phase G — clock** — rebuild with clock, alarms, timer and stopwatch; alarms off by
   default, tests create no system timers or alarms.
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
