#define _GNU_SOURCE
#include "fx.h"

#include <dlfcn.h>
#include <stddef.h>
#include <string.h>
#include <wlr/util/log.h>

/* SceneFX 0.5 is used here for real GPU backdrop blur, rounded corners and
 * shadows (same library/implementation Mango uses). Blur nodes are normal
 * scene blur nodes, so SceneFX only blurs the current damage region and does
 * no rendering at all while the compositor is idle. */

#define FX_BLUR_PASSES 2
#define FX_BLUR_RADIUS 16
static bool fx_blur_cached;
#define FX_BLUR_NOISE 0.02f
#define FX_BLUR_BRIGHTNESS 0.9f
#define FX_BLUR_CONTRAST 0.9f
#define FX_BLUR_SATURATION 1.15f
#define FX_SHADOW_SIGMA 18.0f
#define FX_SHADOW_ALPHA 0.38f

/* Both libscenefx and libwlroots export the common wlr_scene_* symbols, and
 * the two libraries lay out the extended scene structs differently. Every
 * scene symbol the executable uses must therefore resolve to the same shared
 * object as the SceneFX-only blur API. Checking with dladdr turns a silent
 * ABI mismatch (which previously surfaced as a linked_node assert crash) into
 * a clear startup error. */
static bool fx_scene_symbols_consistent(void) {
	Dl_info fx = {0};
	if (!dladdr((const void *)wlr_scene_blur_create, &fx) || !fx.dli_fbase)
		return false;
	const void *symbols[] = {
		(const void *)wlr_scene_buffer_create,
		(const void *)wlr_scene_buffer_from_node,
		(const void *)wlr_scene_node_for_each_buffer,
		(const void *)wlr_scene_node_set_enabled,
		(const void *)wlr_scene_node_set_position,
		(const void *)wlr_scene_node_raise_to_top,
		(const void *)wlr_scene_node_destroy,
		(const void *)wlr_scene_output_build_state,
		(const void *)wlr_scene_output_needs_frame,
	};
	for (size_t i = 0; i < sizeof(symbols) / sizeof(symbols[0]); i++) {
		Dl_info info = {0};
		if (!dladdr(symbols[i], &info) || info.dli_fbase != fx.dli_fbase) {
			wlr_log(WLR_ERROR,
				"scene symbol %zu bound to %s instead of SceneFX (%s); "
				"check SCENEFX_LIBS order in the Makefile",
				i, info.dli_fname ? info.dli_fname : "unknown",
				fx.dli_fname ? fx.dli_fname : "unknown");
			return false;
		}
	}
	return true;
}

bool fx_init_scene(struct wlr_scene *scene) {
	if (!scene)
		return false;
	if (!fx_scene_symbols_consistent())
		return false;
	fx_blur_cached = false;
	wlr_scene_set_blur_data(scene, FX_BLUR_PASSES, FX_BLUR_RADIUS,
		FX_BLUR_NOISE, FX_BLUR_BRIGHTNESS, FX_BLUR_CONTRAST,
		FX_BLUR_SATURATION);
	return true;
}

void fx_set_blur_data(struct wlr_scene *scene, int passes, int radius) {
	if (!scene)
		return;
	if (passes < 1)
		passes = 1;
	if (passes > 6)
		passes = 6;
	if (radius < 1)
		radius = 1;
	if (radius > 32)
		radius = 32;
	wlr_scene_set_blur_data(scene, passes, radius,
		FX_BLUR_NOISE, FX_BLUR_BRIGHTNESS, FX_BLUR_CONTRAST,
		FX_BLUR_SATURATION);
}

static void fx_set_blur_mode_node(struct wlr_scene_node *node, bool cached) {
	if (!node)
		return;
	if (node->type == WLR_SCENE_NODE_BLUR) {
		wlr_scene_blur_set_should_only_blur_bottom_layer(
			wlr_scene_blur_from_node(node), cached);
	} else if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		struct wlr_scene_node *child;
		wl_list_for_each(child, &tree->children, link)
			fx_set_blur_mode_node(child, cached);
	}
}

void fx_set_blur_mode(struct wlr_scene *scene, bool cached) {
	fx_blur_cached = cached;
	if (scene)
		fx_set_blur_mode_node(&scene->tree.node, cached);
}

static void fx_blur_stats_node(struct wlr_scene_node *node,
		struct fx_blur_stats *out) {
	if (!node || !out)
		return;
	if (node->type == WLR_SCENE_NODE_BLUR) {
		struct wlr_scene_blur *blur = wlr_scene_blur_from_node(node);
		out->total++;
		if (node->enabled) {
			out->enabled++;
			if (blur->should_only_blur_bottom_layer)
				out->cached++;
			else
				out->live++;
		}
	} else if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		struct wlr_scene_node *child;
		wl_list_for_each(child, &tree->children, link)
			fx_blur_stats_node(child, out);
	}
}

void fx_blur_stats(struct wlr_scene *scene, struct fx_blur_stats *out) {
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (scene)
		fx_blur_stats_node(&scene->tree.node, out);
}

struct wlr_scene_shadow *fx_shadow_create(struct wlr_scene_tree *parent, float sigma) {
	if (!parent)
		return NULL;
	float color[4] = { 0.0f, 0.0f, 0.0f, FX_SHADOW_ALPHA };
	struct wlr_scene_shadow *shadow = wlr_scene_shadow_create(parent, 1, 1, 0,
		sigma > 0.0f ? sigma : FX_SHADOW_SIGMA, color);
	if (shadow)
		wlr_scene_node_set_enabled(&shadow->node, false);
	return shadow;
}

struct wlr_scene_blur *fx_blur_create(struct wlr_scene_tree *parent,
		struct wlr_scene_buffer *mask) {
	if (!parent)
		return NULL;
	struct wlr_scene_blur *blur = wlr_scene_blur_create(parent, 1, 1);
	if (!blur)
		return NULL;
	if (mask)
		wlr_scene_blur_set_transparency_mask_source(blur, mask);
	wlr_scene_blur_set_should_only_blur_bottom_layer(blur, fx_blur_cached);
	wlr_scene_node_set_enabled(&blur->node, false);
	return blur;
}

void fx_shadow_sync(struct wlr_scene_shadow *shadow, int x, int y, int w, int h,
		int radius, float sigma) {
	if (!shadow)
		return;
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (sigma <= 0.0f)
		sigma = FX_SHADOW_SIGMA;
	int s = (int)(sigma + 0.5f);
	wlr_scene_shadow_set_size(shadow, w + s * 2, h + s * 2);
	wlr_scene_node_set_position(&shadow->node, x - s, y - s);
	wlr_scene_shadow_set_corner_radius(shadow, radius);
	wlr_scene_shadow_set_clipped_region(shadow, (struct clipped_region) {
		.area = { .x = s, .y = s, .width = w, .height = h },
		.corners = corner_radii_all(radius),
	});
}

void fx_shadow_alpha(struct wlr_scene_shadow *shadow, float alpha) {
	if (!shadow)
		return;
	if (alpha < 0.0f)
		alpha = 0.0f;
	if (alpha > 1.0f)
		alpha = 1.0f;
	float color[4] = { 0.0f, 0.0f, 0.0f, FX_SHADOW_ALPHA * alpha };
	wlr_scene_shadow_set_color(shadow, color);
}

void fx_blur_sync_corners(struct wlr_scene_blur *blur, int x, int y, int w, int h,
		struct fx_corner_radii corners) {
	if (!blur)
		return;
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	wlr_scene_blur_set_size(blur, w, h);
	wlr_scene_node_set_position(&blur->node, x, y);
	wlr_scene_blur_set_corner_radii(blur, corners);
}

void fx_blur_sync(struct wlr_scene_blur *blur, int x, int y, int w, int h, int radius) {
	fx_blur_sync_corners(blur, x, y, w, h, corner_radii_all(radius));
}

void fx_blur_force_live(struct wlr_scene_blur *blur) {
	if (!blur)
		return;
	wlr_scene_blur_set_should_only_blur_bottom_layer(blur, false);
}

void fx_blur_alpha(struct wlr_scene_blur *blur, float alpha) {
	if (!blur)
		return;
	if (alpha < 0.0f)
		alpha = 0.0f;
	if (alpha > 1.0f)
		alpha = 1.0f;
	wlr_scene_blur_set_alpha(blur, alpha);
}

void fx_raise(struct wlr_scene_shadow *shadow, struct wlr_scene_blur *blur,
		struct wlr_scene_buffer *buffer) {
	if (shadow)
		wlr_scene_node_raise_to_top(&shadow->node);
	if (blur)
		wlr_scene_node_raise_to_top(&blur->node);
	if (buffer)
		wlr_scene_node_raise_to_top(&buffer->node);
}
