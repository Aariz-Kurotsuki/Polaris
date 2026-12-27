# Polaris next plan

Written after M0–M9 and the clock app. Ranked by value divided by risk; each item is small,
tested headless with isolated HOME/XDG under /tmp, then committed and pushed.

1. **Clock alarm follow-through** — keep the live `polaris-clock --alarm 05:00` process
   and the fallback systemd timer alive until 05:00; after the alarm, verify it rang and
   dismiss/re-arm as needed. Low risk, highest immediate value.
2. **`polaris-settings` real UI** — replace the stub with an xdg-shell client using
   `src/ui/ui.c`: sections for ui_scale, theme, font, wallpaper, keybinds, mouse, touchpad,
   keyboard, display scale, pinned apps and startup apps. Edit through `polaris-ctl
   set-config` (live reload) or the config file; show current values and validation errors.
   Medium value, medium risk (UI + config surface).
3. **Wire remaining config keys** — touchpad tap-to-click / natural scroll via libinput on
   pointer devices, wallpaper rendering on the background layer (PNG via cairo, fallback to
   colour when missing/invalid), and keybind overrides parsed from a `keybinds` value so the
   settings screen can edit them. Medium value, medium risk (libinput/backend edges).
4. **Services, in this order**:
   - notifications: `polaris-ctl notify <title> [body]` + a lightweight queue in the bar or
     a small client overlay; never block the compositor.
   - screenshot: already available as `polaris-ctl screenshot [path]`; add a keybind/power
     menu entry and a default save path under XDG_PICTURES if sane.
   - clipboard history (memory only): own `wlr_data_device_manager` selection tracking with a
     small ring buffer, clear on exit, no disk writes.
   - autostart: already implemented via `autostart` config; expose it in settings.
   - power menu + idle + lid: `polaris-ctl power <action>` with explicit confirmation for
     destructive actions; idle timer in compositor using `idle_timeout`; lid switch events via
     wlroots when available, default ignore. Lock screen stays off unless safely testable.
   Medium value, low-to-medium risk.
5. **Input verification tooling** — a tiny in-repo test helper or virtual input path to
   exercise keybinds, bar/launcher/settings clicks and titlebar buttons headlessly so the
   UNVERIFIED input list shrinks. Medium value, medium risk.
6. **Nested session check** — run `polaris --nested` on the live session briefly (reversible)
   and verify Alt modifier, cursor, window placement; document exact command in MORNING.md.
7. **Polish** — bar tray/notifications indicator, brightness, multi-monitor output config,
   theme presets, and further memory/CPU measurements on real hardware.

Safety and testing rules stay as in `AGENTS.md`: no sudo, no package installs, no writes
outside the repo and /tmp, never touch mango, headless first, every test under `timeout`,
one heavy build at a time, sanitizer build for correctness.
