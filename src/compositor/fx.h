#ifndef POLARIS_FX_H
#define POLARIS_FX_H

#include <stdbool.h>
#include <scenefx/types/wlr_scene.h>

/* Small wrappers around SceneFX scene effects used by Polaris's compositor.
 * The plain wlroots scene graph has no blur/shadow/rounded-corner nodes; these
 * helpers keep the effect setup and geometry updates in one place. */

/* Returns false when the process bound common wlr_scene_* symbols to another
 * library than SceneFX (which would corrupt SceneFX blur/shadow state). */
bool fx_init_scene(struct wlr_scene *scene);
/* Applies SceneFX blur passes/radius with Polaris' fixed noise/tone constants. */
void fx_set_blur_data(struct wlr_scene *scene, int passes, int radius);
/* Cached mode makes every blur node reuse the optimized bottom-layer blur. */
void fx_set_blur_mode(struct wlr_scene *scene, bool cached);
struct fx_blur_stats {
	int total;
	int enabled;
	int cached;
	int live;
};
void fx_blur_stats(struct wlr_scene *scene, struct fx_blur_stats *out);

struct wlr_scene_shadow *fx_shadow_create(struct wlr_scene_tree *parent, float sigma);
struct wlr_scene_blur *fx_blur_create(struct wlr_scene_tree *parent,
	struct wlr_scene_buffer *mask);

void fx_shadow_sync(struct wlr_scene_shadow *shadow, int x, int y, int w, int h,
	int radius, float sigma);
void fx_shadow_alpha(struct wlr_scene_shadow *shadow, float alpha);
void fx_blur_sync(struct wlr_scene_blur *blur, int x, int y, int w, int h, int radius);
void fx_blur_sync_corners(struct wlr_scene_blur *blur, int x, int y, int w, int h,
	struct fx_corner_radii corners);
void fx_blur_alpha(struct wlr_scene_blur *blur, float alpha);
/* Forces one blur node to live (everything-below) blur regardless of the
 * global cached mode: a whole-screen backdrop must blur windows, not only
 * the bottom layer. */
void fx_blur_force_live(struct wlr_scene_blur *blur);
void fx_raise(struct wlr_scene_shadow *shadow, struct wlr_scene_blur *blur,
	struct wlr_scene_buffer *buffer);

#endif
