# Polaris next plan

Updated after the services milestone (M0–M9, clock, settings, services done). Ranked by
value divided by risk; each item is small, tested headless with isolated HOME/XDG under
/tmp, then committed and pushed.

1. **Clock alarm follow-through** — closed: the user cancelled the alarm in the clock UI
   (~04:40, `alarm_enabled: false`, live process gone) and the transient fallback timer
   `polaris-wake-fallback.timer` was stopped at 04:41; no clock/alarm processes or timers
   remain. Real 05:00 firing was not observed; +2s firing/WAV/ringing/SIGTERM are verified
   in test-clock.sh.
2. **Input verification tooling** — done: `POLARIS_VIRTUAL_INPUT=1` exposes wlroots virtual
   keyboard/pointer managers for headless tests; test-input.sh verifies keybinds, titlebar
   buttons/drag/resize, bar-start click and launcher toggle; found and fixed Shift keybinds
   and titlebar hit zones. XWayland pointer drag/click/close, launcher row click and
   settings sidebar/row clicks are now verified with the virtual pointer too.
3. **Power menu UI** — done: Settings -> System has Log out / Suspend / Reboot / Power off
   rows that arm on first activation and dispatch `power <action> --yes` only on a second
   consecutive activation; cancelled by any other key, move, click or section change.
   `POLARIS_TEST_POWER_BLOCK=1` (headless only) logs instead of running systemctl for safe
   UI tests (verified in probe-power-ui.sh).
4. **Idle actions** — optionally blank/dim the output after `idle_timeout` (needs a safe
   test path) and a real lock screen only if it can be verified without locking the user
   out. Medium risk.
5. **Polish** — tray/notification history view, brightness, multi-monitor output config,
   theme presets, and further memory/CPU measurements on real hardware.
6. **Integration tests in repo** — the headless/virtual-input test scripts live under
   /tmp/polaris (not in git); ask the user before copying them into tests/integration.
7. **Hardware verification** — real keyboard/pointer/touchpad, lid switch, XWayland resize,
   multi-output, live-session nested run; see MORNING.md UNVERIFIED.

Safety and testing rules stay as in `AGENTS.md`: no sudo, no package installs, no writes
outside the repo and /tmp, never touch mango, headless first, every test under `timeout`,
one heavy build at a time, sanitizer build for correctness.
