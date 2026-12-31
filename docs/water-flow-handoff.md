# Handoff — Polaris Shell water flow (WIP)

Date: 2027-01-01. Branch `main`, repo `~/Projects/atlas-wm` (origin `git@github.com:Aariz-Kurotsuki/Polaris.git`).
Status: implementation compiles and tests pass, but the visual is NOT final — the user
rejected the first look ("too scattered and feels like cloud") and asked for **connected
flow like heavy mist / dark colour in pure water, moving slowly from the top down**, then
said they will give instructions for how to make it. Wait for their instructions before
redesigning further.

## What exists (uncommitted at handoff / committed with this note)

- `src/common/config.h/.c`: new `shell_flow` bool key, default on; parses via `parse_bool`,
  formats as `on`/`off`; not in legacy `shell_config_keys` migration list.
- `src/common/water.h/.c`: renderer `pwater_paint(cr, bg, accent, base_alpha, t_sec, dark)`,
  `pwater_now()`. Current C version uses two thresholded fBm A8 tiles + drifting radial
  glints — **this is the "cloudy" look the user rejected**. Tiles are lazy-built once.
  Overlays use `CAIRO_OPERATOR_ATOP` so the surface alpha stays exactly at the fill alpha
  budget (default/opaque/translucent, glass strength all preserved).
- `src/common/shellstyle.h/.c`: `pshell_flow_active/animating/time`,
  `PSHELL_FLOW_FRAME_MS 80`, `pshell_style_fill_water()` (same alpha rules as
  `pshell_style_fill`; flat tint when `shell_flow` off; static water at t=0 when
  animations off or reduced motion on).
- Wired into standalone shell clients: `polaris-bar` (classic + modern), `polaris-launcher`,
  `polaris-panel`, `polaris-clock`, `polaris-wallpaper`, `polaris-settings` (draw call +
  main-loop redraw/timeout tick while animating & visible/unsuspended).
- Settings row "Shell water flow" (`shell_flow`, K_BOOL, group Shell) in `src/settings/main.c`.
- Tests in `tests/test_config.c` and `tests/test_shellstyle.c` (default/parse/format,
  flow off == flat fill, alpha budgets in all 3 modes, deterministic at t=0, differs at t=4,
  reduced/animations-off static). `make -j4` clean (Werror), `make -j1 test` ->
  ALL TESTS PASSED.
- NOT wired: compositor-drawn transient surfaces (`src/compositor/menu.c`, `notify.c`,
  `osd.c`, `confirm.c`) and `src/lock/draw.c`.

## Headless verification already done

- Capture script: `/tmp/opencode/water-capture.sh` (isolated HOME/XDG, headless pixman,
  `--no-desktop`, fake `wpctl/nmcli/bluetoothctl`, `notifications_dnd=on` to avoid popups,
  panel opened with `polaris-ctl panel quicksettings`). Old cloud-look PNGs in
  `/tmp/opencode/water/` (palettes default/cobalt/bloom/ember/moss/deepblack/deepred;
  glass on/off modes; flow off; reduced motion).
- Animation check `/tmp/opencode/water-anim.sh`: launcher/panel frames 1.5 s apart —
  flow on changes ~75% pixels; flow off / reduced motion / animations off are byte-identical.
- Text stays readable; glass fallback without compositor blur works; translucent clearly
  more transparent.

## Prototype for the next look (not yet in C)

Found via web: ink-in-water shaders use **double domain warping** of anisotropic periodic
fBm + ridge/contour extraction (band = fractional part of fbm, ridge = 1-|2x-1|), plus a
soft low-frequency ink/mist layer. References:
- https://shaderbattle.com/concepts/domain-warping (warp fbm twice, warp strength, add time)
- https://shaderbattle.com/challenges/swirling-fluid-flow-noise
- https://ileivoivm.github.io/inkField/tech/en/ink-effects.html (ink density contrast)

Python prototypes:
- `/tmp/opencode/proto_water2.py` -> `tile_silkA.png`, `tile_silkA2.png`, `tile_mistA.png`,
  `vA-<palette>.png`, `vA-<palette>-bar.png`.
- `/tmp/opencode/proto_water3.py` -> brighter variant `vB-<palette>.png` / `-bar.png`.
- Generator parameters (periodic C-port-ready):
  - silk tiles 256x128, lattice px=2, py=10 (silkA) / py=12 (silkA2), 3 octaves;
    warp lattice 2x3, 3 octaves, wamp 0.34/0.36; bands 2.0; ridge threshold 0.60/0.66;
    sharpen power 1.3/1.2; seeds 11 / 97; two box-blur passes.
  - mist tile 128x96, lattice 1x2, 3 octaves, warped (2x2, wamp 0.40), smoothstep over
    threshold 0.36 toward 1, power 1.4, seed 211.
  - Layer preview: ink mist (colour bg*0.35, alpha ~0.42), silkA (scale 2.8, alpha ~0.66,
    aqua mixed 10% white), silkA2 (scale 2.1, alpha ~0.32, aqua). Alpha scaled by
    `base_alpha/0.55` clamped 0.25..1 as before.
- User's latest instruction: ribbons should **flow downward from the top, slowly**
  (vertical drift top->bottom; keep subtle sideways meander instead of purely horizontal
  sliding). They will provide further instructions — wait for those before finalizing.

## Next steps

1. Read user's instructions for the flow.
2. Port the domain-warped tile generator (integer-hash periodic value noise + fbm + two
   warp passes + ridge + blur) into `src/common/water.c`, replacing `make_caustic`.
3. Set layer drift so ribbons travel top to bottom slowly (e.g. pattern oy decreasing so
   content moves downward; ~3-8 visible px/s) with slow sideways sway; keep glints low.
4. Re-run `make -j4`, `make -j1 test`, re-run capture/animation scripts, inspect all
   palettes + default/opaque/translucent + flow off + reduced motion.
5. Update docs: `docs/user-guide.md` (Shell background section ~line 996, shell keys table
   ~1095: add `shell_flow`, describe water look + motion policy), `docs/architecture.md`
   if needed, append `PROGRESS.md` checkpoint.
6. Commit + push; give user install commands (`cd ~/Projects/atlas-wm && make install`,
   restart Polaris session) — never run sudo/install from the agent.
