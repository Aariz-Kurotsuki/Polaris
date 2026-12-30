#include "server.h"
#include "util.h"
#include "log.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <scenefx/types/wlr_scene.h>

/* Screenshot feedback. A full-output white rect flashes briefly, then the
 * captured image appears at its source rectangle and shrinks into the preview
 * thumbnail of the screenshot notification. Both nodes live on layer_overlay
 * and are hidden whenever no animation is running, so idle cost is zero.
 * The whole sequence lasts under 0.6 s and is skipped when animations are off. */

#define SHOTFX_FLASH_MS 140
#define SHOTFX_SHRINK_MS 420
#define SHOTFX_TICK_MS 16
#define SHOTFX_FLASH_ALPHA 0.60
#define SHOTFX_ANIM_MAX_W 640
#define SHOTFX_ANIM_MAX_H 480
#define SHOTFX_THUMB_MAX_W 480
#define SHOTFX_THUMB_MAX_H 240

struct soft_buffer {
	struct wlr_buffer base;
	unsigned char *data;
	size_t stride;
	int width, height;
};

static void soft_buffer_destroy(struct wlr_buffer *buf) {
	struct soft_buffer *sb = wl_container_of(buf, sb, base);
	free(sb->data);
	free(sb);
}

static bool soft_buffer_begin_access(struct wlr_buffer *buf, uint32_t flags,
		void **data, uint32_t *format, size_t *stride) {
	(void)flags;
	struct soft_buffer *sb = wl_container_of(buf, sb, base);
	*data = sb->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = sb->stride;
	return true;
}

static void soft_buffer_end_access(struct wlr_buffer *buf) {
	(void)buf;
}

static const struct wlr_buffer_impl soft_buffer_impl = {
	.destroy = soft_buffer_destroy,
	.begin_data_ptr_access = soft_buffer_begin_access,
	.end_data_ptr_access = soft_buffer_end_access,
};

static struct soft_buffer *soft_buffer_create(int w, int h) {
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (w > 4096)
		w = 4096;
	if (h > 4096)
		h = 4096;
	struct soft_buffer *sb = xcalloc(1, sizeof(*sb));
	sb->stride = (size_t)w * 4;
	sb->data = xcalloc((size_t)h, sb->stride);
	sb->width = w;
	sb->height = h;
	wlr_buffer_init(&sb->base, &soft_buffer_impl, w, h);
	return sb;
}

static int64_t mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double ui_scale(const struct polaris_server *s) {
	double sc = s ? s->config.ui_scale : 1.0;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static void fit_dims(int sw, int sh, double max_w, double max_h, int *ow, int *oh) {
	double sc = 1.0;
	if (sw > 0 && (double)sw > max_w)
		sc = fmin(sc, max_w / (double)sw);
	if (sh > 0 && (double)sh > max_h)
		sc = fmin(sc, max_h / (double)sh);
	int w = (int)lround((double)sw * sc);
	int h = (int)lround((double)sh * sc);
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	*ow = w;
	*oh = h;
}

/* Draw src scaled into an ARGB32 pixel buffer (premultiplied, source-over). */
static bool render_scaled(cairo_surface_t *src, int sw, int sh, int dw, int dh,
		unsigned char *data, int stride) {
	if (!src || sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 || !data || stride < dw * 4)
		return false;
	cairo_surface_t *dst = cairo_image_surface_create_for_data(data,
		CAIRO_FORMAT_ARGB32, dw, dh, stride);
	if (!dst || cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
		if (dst)
			cairo_surface_destroy(dst);
		return false;
	}
	cairo_t *cr = cairo_create(dst);
	bool ok = false;
	if (cr && cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgba(cr, 0, 0, 0, 0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_save(cr);
		cairo_scale(cr, (double)dw / (double)sw, (double)dh / (double)sh);
		cairo_set_source_surface(cr, src, 0, 0);
		cairo_pattern_set_filter(cairo_get_source(cr), CAIRO_FILTER_GOOD);
		cairo_pattern_set_extend(cairo_get_source(cr), CAIRO_EXTEND_PAD);
		cairo_paint(cr);
		cairo_restore(cr);
		cairo_surface_flush(dst);
		ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	}
	if (cr)
		cairo_destroy(cr);
	cairo_surface_destroy(dst);
	return ok;
}

static void shotfx_raise_nodes(struct screenshot_fx *fx) {
	if (fx->image && fx->image->node.enabled)
		wlr_scene_node_raise_to_top(&fx->image->node);
	if (fx->flash && fx->flash->node.enabled)
		wlr_scene_node_raise_to_top(&fx->flash->node);
}

void screenshot_fx_raise(struct polaris_server *s) {
	if (!s || !s->shotfx.active)
		return;
	shotfx_raise_nodes(&s->shotfx);
}

static void shotfx_finish(struct screenshot_fx *fx) {
	fx->active = false;
	fx->stage = 0;
	fx->have_dst = false;
	if (fx->timer)
		wl_event_source_timer_update(fx->timer, 0);
	if (fx->image) {
		wlr_scene_node_set_enabled(&fx->image->node, false);
		wlr_scene_buffer_set_buffer(fx->image, NULL);
		wlr_scene_buffer_set_opacity(fx->image, 1.0f);
		wlr_scene_buffer_set_corner_radii(fx->image, corner_radii_all(0));
	}
	if (fx->flash)
		wlr_scene_node_set_enabled(&fx->flash->node, false);
}

void screenshot_fx_cancel(struct polaris_server *s) {
	if (!s)
		return;
	shotfx_finish(&s->shotfx);
}

static int shotfx_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct screenshot_fx *fx = &s->shotfx;
	if (!fx->active || !fx->image) {
		shotfx_finish(fx);
		return 0;
	}
	int64_t elapsed = mono_ms() - fx->stage_start_ms;
	if (elapsed < 0)
		elapsed = 0;
	if (fx->stage == 0) {
		double t = (double)elapsed / (double)SHOTFX_FLASH_MS;
		if (t >= 1.0) {
			if (!fx->have_dst) {
				shotfx_finish(fx);
				return 0;
			}
			fx->stage = 1;
			fx->stage_start_ms = mono_ms();
			if (fx->flash)
				wlr_scene_node_set_enabled(&fx->flash->node, false);
			wlr_scene_node_set_enabled(&fx->image->node, true);
			shotfx_raise_nodes(fx);
			wl_event_source_timer_update(fx->timer, SHOTFX_TICK_MS);
			return 0;
		}
		double inv = 1.0 - t;
		float a = (float)(SHOTFX_FLASH_ALPHA * inv * inv);
		float col[4] = { a, a, a, a };
		if (fx->flash)
			wlr_scene_rect_set_color(fx->flash, col);
		shotfx_raise_nodes(fx);
		wl_event_source_timer_update(fx->timer, SHOTFX_TICK_MS);
		return 0;
	}
	double t = (double)elapsed / (double)SHOTFX_SHRINK_MS;
	if (t >= 1.0) {
		shotfx_finish(fx);
		return 0;
	}
	if (t < 0.0)
		t = 0.0;
	/* Smoothstep ease: starts from rest and lands softly on the thumbnail. */
	double e = t * t * (3.0 - 2.0 * t);
	double x = fx->src_x + (fx->dst_x - fx->src_x) * e;
	double y = fx->src_y + (fx->dst_y - fx->src_y) * e;
	double w = fx->src_w + (fx->dst_w - fx->src_w) * e;
	double h = fx->src_h + (fx->dst_h - fx->src_h) * e;
	int iw = (int)lround(w);
	int ih = (int)lround(h);
	if (iw < 1)
		iw = 1;
	if (ih < 1)
		ih = 1;
	wlr_scene_node_set_position(&fx->image->node, (int)lround(x), (int)lround(y));
	wlr_scene_buffer_set_dest_size(fx->image, iw, ih);
	double op = 1.0;
	if (t > 0.85)
		op = 1.0 - (t - 0.85) / 0.15;
	if (op < 0.0)
		op = 0.0;
	wlr_scene_buffer_set_opacity(fx->image, (float)op);
	int rad = (int)lround(6.0 * ui_scale(s) * e);
	int max_rad = (iw < ih ? iw : ih) / 2;
	if (rad > max_rad)
		rad = max_rad;
	if (rad < 0)
		rad = 0;
	wlr_scene_buffer_set_corner_radii(fx->image, corner_radii_all(rad));
	shotfx_raise_nodes(fx);
	wl_event_source_timer_update(fx->timer, SHOTFX_TICK_MS);
	return 0;
}

void screenshot_fx_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->shotfx, 0, sizeof(s->shotfx));
	if (s->loop)
		s->shotfx.timer = wl_event_loop_add_timer(s->loop, shotfx_timer_cb, s);
}

void screenshot_fx_fini(struct polaris_server *s) {
	if (!s)
		return;
	screenshot_fx_cancel(s);
	struct screenshot_fx *fx = &s->shotfx;
	if (fx->image) {
		wlr_scene_node_destroy(&fx->image->node);
		fx->image = NULL;
	}
	if (fx->flash) {
		wlr_scene_node_destroy(&fx->flash->node);
		fx->flash = NULL;
	}
	if (fx->timer) {
		wl_event_source_remove(fx->timer);
		fx->timer = NULL;
	}
}

void screenshot_fx_show(struct polaris_server *s, struct _cairo_surface *shot,
		double src_x, double src_y, double src_w, double src_h,
		const char *path, const char *title) {
	if (!s || !shot)
		return;
	cairo_surface_t *surface = (cairo_surface_t *)shot;
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
		return;
	int sw = cairo_image_surface_get_width(surface);
	int sh = cairo_image_surface_get_height(surface);
	if (sw <= 0 || sh <= 0 || sw > 16384 || sh > 16384)
		return;
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output)
		return;
	struct wlr_box out_box = server_output_box(s, po->wlr_output);
	if (out_box.width <= 0 || out_box.height <= 0)
		return;

	/* Clip the source rectangle to the output box in layout coordinates. */
	double sx0 = src_x, sy0 = src_y;
	double sx1 = src_x + src_w, sy1 = src_y + src_h;
	if (sx0 < out_box.x)
		sx0 = out_box.x;
	if (sy0 < out_box.y)
		sy0 = out_box.y;
	if (sx1 > out_box.x + out_box.width)
		sx1 = out_box.x + out_box.width;
	if (sy1 > out_box.y + out_box.height)
		sy1 = out_box.y + out_box.height;
	if (sx1 - sx0 < 1.0 || sy1 - sy0 < 1.0)
		return;
	src_x = sx0;
	src_y = sy0;
	src_w = sx1 - sx0;
	src_h = sy1 - sy0;

	screenshot_fx_cancel(s);

	/* Build a compact preview and attach it to a notification. */
	int tw = 0, th = 0;
	fit_dims(sw, sh, SHOTFX_THUMB_MAX_W, SHOTFX_THUMB_MAX_H, &tw, &th);
	unsigned char *thumb = calloc((size_t)tw * (size_t)th, 4);
	if (thumb && !render_scaled(surface, sw, sh, tw, th, thumb, tw * 4)) {
		free(thumb);
		thumb = NULL;
	}
	if (!thumb) {
		tw = 0;
		th = 0;
	}
	uint64_t nid = services_notify_thumb(s, "Screenshots",
		title && *title ? title : "Screenshot saved",
		path ? path : "", -1, 1, thumb, tw, th);

	struct screenshot_fx *fx = &s->shotfx;
	fx->have_dst = false;
	double dx = 0, dy = 0, dw = 0, dh = 0;
	if (nid && s->notif_ui.count > 0 && s->notif_ui.ids[0] == nid &&
			notifications_ui_newest_thumb_rect(s, &dx, &dy, &dw, &dh) &&
			dw > 1.0 && dh > 1.0) {
		fx->dst_x = dx;
		fx->dst_y = dy;
		fx->dst_w = dw;
		fx->dst_h = dh;
		fx->have_dst = true;
	}

	if (!s->config.animations || !s->layer_overlay || !fx->timer)
		return;

	int aw = 0, ah = 0;
	fit_dims(sw, sh, SHOTFX_ANIM_MAX_W, SHOTFX_ANIM_MAX_H, &aw, &ah);
	struct soft_buffer *sb = soft_buffer_create(aw, ah);
	if (!render_scaled(surface, sw, sh, aw, ah, sb->data, (int)sb->stride)) {
		wlr_buffer_drop(&sb->base);
		return;
	}
	if (!fx->image)
		fx->image = wlr_scene_buffer_create(s->layer_overlay, NULL);
	if (!fx->flash) {
		float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
		fx->flash = wlr_scene_rect_create(s->layer_overlay, 1, 1, clear);
		if (fx->flash)
			wlr_scene_node_set_enabled(&fx->flash->node, false);
	}
	if (!fx->image || !fx->flash) {
		wlr_buffer_drop(&sb->base);
		return;
	}

	fx->src_x = src_x;
	fx->src_y = src_y;
	fx->src_w = src_w;
	fx->src_h = src_h;
	fx->out_box = out_box;

	int iw0 = (int)lround(src_w);
	int ih0 = (int)lround(src_h);
	if (iw0 < 1)
		iw0 = 1;
	if (ih0 < 1)
		ih0 = 1;
	wlr_scene_buffer_set_buffer(fx->image, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(fx->image, iw0, ih0);
	wlr_scene_buffer_set_opacity(fx->image, 1.0f);
	wlr_scene_buffer_set_filter_mode(fx->image, WLR_SCALE_FILTER_BILINEAR);
	wlr_scene_buffer_set_corner_radii(fx->image, corner_radii_all(0));
	wlr_scene_node_set_position(&fx->image->node, (int)lround(src_x),
		(int)lround(src_y));
	wlr_scene_node_set_enabled(&fx->image->node, true);

	wlr_scene_rect_set_size(fx->flash, out_box.width, out_box.height);
	wlr_scene_node_set_position(&fx->flash->node, out_box.x, out_box.y);
	float a = (float)SHOTFX_FLASH_ALPHA;
	float col[4] = { a, a, a, a };
	wlr_scene_rect_set_color(fx->flash, col);
	wlr_scene_node_set_enabled(&fx->flash->node, true);

	fx->active = true;
	fx->stage = 0;
	fx->stage_start_ms = mono_ms();
	shotfx_raise_nodes(fx);
	wl_event_source_timer_update(fx->timer, SHOTFX_TICK_MS);
}
