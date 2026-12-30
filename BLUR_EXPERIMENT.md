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
