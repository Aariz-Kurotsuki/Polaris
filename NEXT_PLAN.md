# Polaris next plan

Updated after the services milestone (M0–M9, clock, settings, services done). Ranked by
value divided by risk; each item is small, tested headless with isolated HOME/XDG under
/tmp, then committed and pushed.

1. **Clock alarm follow-through** — the live `polaris-clock --alarm 05:00` process and the
   fallback systemd timer stay in place until 05:00; after the alarm, confirm it rang and
   dismissed/re-armed as needed.
2. **Input verification tooling** — done: `POLARIS_VIRTUAL_INPUT=1` exposes wlroots virtual
   keyboard/pointer managers for headless tests; test-input.sh verifies keybinds, titlebar
   buttons/drag/resize, bar-start click and launcher toggle; found and fixed Shift keybinds
   and titlebar hit zones. XWayland pointer drag/click/close is now verified with xmessage
   too. Follow-ups: settings/launcher item clicks with the virtual pointer.
3. **Power menu UI** — a small menu (bar/launcher or a System row in Settings) that calls
   `polaris-ctl power <action> --yes` only after an explicit on-screen confirmation; the
   screenshot configurable action and Settings rows for idle/lid are already done. Low risk.
4. **Idle actions** — optionally blank/dim the output after `idle_timeout` (needs a safe
   test path) and a real lock screen only if it can be verified without locking the user
   out. Medium risk.
5. **Polish** — tray/notification history view, brightness, multi-monitor output config,
   theme presets, and further memory/CPU measurements on real hardware.

Safety and testing rules stay as in `AGENTS.md`: no sudo, no package installs, no writes
outside the repo and /tmp, never touch mango, headless first, every test under `timeout`,
one heavy build at a time, sanitizer build for correctness.
