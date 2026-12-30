# Blur experiment log (slow GPUs: Intel HD 3000 / GL 3.3)

Goal: keep Polaris backdrop blur usable on the HD 3000 without dropping quality
needlessly. Small updates are appended here as the experiment runs; main task work is
already committed (`be97d20`).

## Baseline

- Polaris uses SceneFX 0.5 blur nodes. Each live blur node runs `blur_passes` downsample
  passes + the same number of upsample passes + one optional effects pass
  (noise/brightness/contrast/saturation) inside the damaged region.
- Defaults: `blur_passes = 3`, `blur_radius = 8` → 7 blur draws per damaged region.
- `blur_mode = hybrid` caches a wallpaper-only blur while dragging/resizing and uses live
  blur when still; `cached` always reuses the wallpaper-only blur; `live` blurs the
  current scene every damaged frame.
- User's real session snapshot (`~/.cache/polaris/frame-times.txt`, live, passes 2,
  radius 1, glass off, transparency 15): 27.6 fps, interval avg 36.3 ms, present avg
  21.2 ms, max 46.9 ms — real hardware is much heavier than nested/headless tests.

## Hypotheses to test

1. Fewer passes with a larger radius might keep a similar blur spread at a fraction of
   the draws (`passes=1, radius=8..16` vs `passes=3, radius=8`).
2. The post effects pass costs a whole extra draw and currently darkens the backdrop
   (`brightness 0.9`, `contrast 0.9`); skipping it may improve both speed and the
   "text looks dark under blur" complaint, at the risk of banding.
3. A lightweight auto profile for old GL renderers (or a new `blur_mode`) could make
   blur smooth out of the box while leaving fast GPUs on full quality.
4. Cached/hybrid wallpaper blur remains the fallback if live blur cannot be made smooth.

## Log

- 2026-12-30: created log; starting isolated nested real-i915 measurements and
  screenshot comparisons of pass/radius/effects combinations.

### 2026-12-30 — nested real-i915 harness results

Harness (outside git): `/tmp/opencode/blurexp/{bench.sh,static.sh,anim.c}`, isolated
HOME/XDG under `/tmp/opencode/blurexp`, headless sway (GLES2, i915) running Polaris
nested, full-window animated client (`anim`, 1200x640, every pixel changes per frame),
2 s settled frame-times window. Nested is 60 Hz vsync-capped, so compare CPU cost/max
frame CPU rather than fps.

| mode | passes | radius | CPU avg ms | CPU max ms |
|---|---|---|---|---|
| live | 3 | 8 | 1.34 | 9.10 |
| live | 2 | 8 | 1.08 | 5.37 |
| live | 2 | 5 | 0.94 | 4.43 |
| live | 1 | 16 | 0.83 | 2.88 |
| live | 1 | 8 | 0.71 | 1.94 |
| cached | 3 | 8 | 0.49 | 0.99 |

4 overlapping blur nodes (no rules): live 3/8 CPU avg 2.78 max 15.19; live 1/16 avg
1.70 max 4.83; cached avg 0.90 max 1.86. So passes/effects are the dominant cost on
this driver; dropping from 3 to 2 passes roughly halves max frame CPU, 3→1 cuts it
~3x.

Screenshot comparison against baseline 3/8 (same wallpaper/client, mean gradient and
mean absolute difference inside the client area):
- 2 passes/radius 16: grad 0.750, MAD 0.88 — visually closest to 3/8.
- 2 passes/radius 12: grad 0.732, MAD 1.22.
- 2 passes/radius 8: grad 0.729, MAD 3.34; 2/5 MAD 7.41.
- 1 pass (r4..r32): grad 1.27–1.82, MAD 4.9–14.3 — visibly too sharp, not a match.
- 3 passes/radius 5: MAD 1.62.

Effects-pass test (temporarily set noise 0, brightness/contrast/saturation neutral in
`fx.c`, then reverted; tree clean): removing the effects draw makes the blur much
smoother (grad 0.31 vs 0.69) and brighter by ~+11 RGB (MAD 10.5 vs baseline), i.e. a
visible look change, not a free win. It also removes the darkening under text. Good
candidate for a user-facing `blur_effects = off` / old-GPU auto mode, but not a silent
default.

### Conclusions / candidates

1. Best quality-preserving saving: default 2 passes with radius ~12–16 (or scale radius
   with passes); ~half the max CPU at near-identical look.
2. For old GL renderers: auto profile of passes=2, radius=16 (or an `auto` blur mode
   that picks it from GL renderer) with existing `hybrid` caching during motion.
3. Optional `blur_effects = off` gives another draw saved and fixes darkening, but must
   be opt-in.
4. SceneFX-side optimization (single-pass shader / cached blur) needs a local patched
   build; system libscenefx-0.5.so is root-owned so install/update implications must be
   documented first.

Next: implement candidate 1/2 or test a patched SceneFX blur locally, then full tests,
real-laptop verification (UNVERIFIED until user checks), docs, commit/push.

### 2026-12-30 — implementation

- Implemented candidate 1: defaults are now `blur_passes = 2`, `blur_radius = 16`
  (`fx.c` initial setup and `config.c` defaults / tests / docs updated). This is the
  closest match to the old 3/8 look (MAD 0.88) at roughly half the max frame CPU.
- `blur_mode` still defaults to `hybrid` (cached wallpaper blur while dragging/resizing,
  live when still); user config had only `blur_passes`/`blur_radius` explicitly set, so
  the radius was updated from 1 to 16 with a backup at
  `~/.config/polaris/config.bak-pre-blur`.
- Clipboard capture was also fixed in the same pass (seat `set_selection` listener plus
  pipe ownership fix for Xwayland); see `PROGRESS.md`.
- **UNVERIFIED:** real HD 3000 feel after reinstalling/restarting the session.

### 2026-12-30 — non-blur lag/stutter findings

- The earlier 28 fps `frame-times` snapshot was stale (07:22 old build/config), so it is
  not reliable evidence for the current lag. Live tty1 is currently on Mango and no
  Polaris session is running, so fresh real-hardware frame timing is still pending.
- The "cursor stuck when opening an app" symptom matched synchronous disk I/O in the
  compositor: `spawn-desktop` scanned every XDG applications directory and read every
  `.desktop` file inside the event loop before forking. That scan now runs in the forked
  child, so slow/failing HDD reads do not stall pointer input.
- Recurring `cursor_button` SIGSEGV at shutdown was a teardown use-after-free: wlroots
  injects held-button releases during `wlr_pointer_finish()`, after Polaris had already
  destroyed clients/seat state. Cursor listeners are now detached before display teardown.
- Still to verify on real hardware: cursor/window-drag smoothness and fresh `frame-times`
  after reinstalling and starting a new Polaris session.
