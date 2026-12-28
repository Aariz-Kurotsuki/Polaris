# Polaris next plan

Updated after Round 2 Phase C2 (notifications D-Bus/popups/DND; C1 area screenshot done). Ranked by value divided
by risk; each item is small, tested headless with isolated HOME/XDG under /tmp, then
committed and pushed.

1. ~~**Phase B remaining — desktop surface**~~ — DONE (B3): `polaris-desktop` icon layer with
   multi-select, drag/grid snap, open, rename, copy/paste, new folder, Trash/delete with
   confirmation, plus right-click context menus on desktop, icons, taskbar, tray, clock,
   pinned/running tiles and title bars. Verified `/tmp/polaris/test-b3.sh` normal + ASan.
2. **Phase C — own services, started only when needed** — done: C1 screenshot with area
   select (`Super+Shift+S`), C2 D-Bus notifications (`org.freedesktop.Notifications`) with
   popup cards, memory history and do-not-disturb. Remaining: volume/brightness media keys
   and on-screen popup (brightness via logind, test-blocked hooks); network/Bluetooth/battery/
   power profiles where supported; clipboard history window; night light; autostart; default
   apps; password prompt agent; idle/lock only if safely testable; login session entry (not
   installed); snap assist, Alt+Tab previews, drag-and-drop, multi-monitor, keyboard layout
   switching, emoji picker.
3. **Phase D — settings rebuild** — sidebar + search, page per service, COSMIC-style Desktop
   Layout cards with live previews (Windows, Plasma, macOS-like, Hyprland tiling, Custom);
   display changes with Apply / "Keep these changes?" 15 s revert.
4. **Phase E — look** — dark/light/custom themes, glass from a prepared wallpaper blur,
   rounded corners, shadows, optional short animations.
5. **Phase F — wallpaper** — always show one; own built-in default, image picker and fit
   modes; read Mira (`atlas-bg`) interface without editing its repo, fall back gracefully.
6. **Phase G — clock** — rebuild with clock, alarms, timer and stopwatch; alarms off by
   default, tests create no system timers or alarms.
7. **Phase H — constellation mesh and sync** — status mesh across ATLAS apps and sync with
   them.
8. **User docs** — `docs/user-guide.md` and updated README: getting started, running Polaris,
   desktop/taskbar/start menu/context menus, keybinds, settings pages, services,
   themes/wallpaper/glass, clock, configuration reference, integration, troubleshooting.
9. **Integration tests in repo** — the headless/virtual-input scripts live under /tmp/polaris
   (not in git); ask the user before copying them into tests/integration.
10. **Hardware verification** — real keyboard/pointer/touchpad, lid switch, XWayland resize,
    multi-output, live-session nested run; see MORNING.md UNVERIFIED.

Safety and testing rules stay as in `AGENTS.md`: no sudo, no package installs, no writes
outside the repo and /tmp, never touch mango, headless first, every test under `timeout`,
one heavy build at a time, sanitizer build for correctness. Never run real suspend, reboot,
poweroff or logout in tests; never change real brightness, volume, network or Bluetooth in
tests; `POLARIS_TEST_POWER_BLOCK=1` on headless logs power actions instead.
