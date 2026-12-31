#include "server.h"
#include "util.h"
#include "log.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/wlr_texture.h>
#include <xkbcommon/xkbcommon.h>

/* Interactive area screenshot: a transparent/dimmed selection layer drawn on the
 * overlay scene tree, with a virtual-pointer drag and Esc/right-click cancel.
 * The output is rendered once without the selection overlay and cropped to the
 * selected region. */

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

static void set_source_hex(cairo_t *cr, uint32_t color, double alpha) {
	double r = 0, g = 0, b = 0, a = 1;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void clamp_to_output(struct polaris_server *s, double *x, double *y) {
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output)
		return;
	struct wlr_box box = server_output_box(s, po->wlr_output);
	if (*x < box.x)
		*x = box.x;
	if (*y < box.y)
		*y = box.y;
	if (*x > box.x + box.width)
		*x = box.x + box.width;
	if (*y > box.y + box.height)
		*y = box.y + box.height;
}

static void area_rect(const struct polaris_server *s, double *x, double *y,
		double *w, double *h) {
	const struct screenshot_area *a = &s->area;
	double x0 = a->x0 < a->x1 ? a->x0 : a->x1;
	double y0 = a->y0 < a->y1 ? a->y0 : a->y1;
	double x1 = a->x0 > a->x1 ? a->x0 : a->x1;
	double y1 = a->y0 > a->y1 ? a->y0 : a->y1;
	if (x) *x = x0;
	if (y) *y = y0;
	if (w) *w = x1 - x0;
	if (h) *h = y1 - y0;
}

static void area_draw(struct polaris_server *s) {
	struct screenshot_area *a = &s->area;
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output)
		return;
	struct wlr_box box = server_output_box(s, po->wlr_output);
	int w = box.width, h = box.height;
	if (w < 1 || h < 1)
		return;
	if (w > 4096)
		w = 4096;
	if (h > 4096)
		h = 4096;

	struct soft_buffer *sb = soft_buffer_create(w, h);
	cairo_surface_t *surf = cairo_image_surface_create_for_data(sb->data,
		CAIRO_FORMAT_ARGB32, w, h, (int)sb->stride);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&sb->base);
		return;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgba(cr, 0, 0, 0, 0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		/* Dim the whole output. */
		cairo_set_source_rgba(cr, 0.02, 0.03, 0.06, 0.45);
		cairo_rectangle(cr, 0, 0, w, h);
		cairo_fill(cr);

		double rx, ry, rw, rh;
		area_rect(s, &rx, &ry, &rw, &rh);
		if (a->dragging && rw > 0 && rh > 0) {
			double lx = rx - box.x;
			double ly = ry - box.y;
			/* Punch the selection through the dim layer. */
			cairo_save(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
			cairo_rectangle(cr, lx, ly, rw, rh);
			cairo_fill(cr);
			cairo_restore(cr);
			set_source_hex(cr, s->shell_theme.accent, 1.0);
			cairo_set_line_width(cr, 2.0);
			cairo_rectangle(cr, lx + 1.0, ly + 1.0, rw - 2.0, rh - 2.0);
			cairo_stroke(cr);
			/* Corner ticks for a crisp selection handle look. */
			double tick = fmin(14.0, fmin(rw, rh) / 3.0);
			cairo_set_line_width(cr, 3.0);
			double dirs[4][2] = { { 0, 0 }, { 1, 0 }, { 0, 1 }, { 1, 1 } };
			for (int i = 0; i < 4; i++) {
				double cx = dirs[i][0] ? lx + rw : lx;
				double cy = dirs[i][1] ? ly + rh : ly;
				double sx = dirs[i][0] ? -1.0 : 1.0;
				double sy = dirs[i][1] ? -1.0 : 1.0;
				cairo_move_to(cr, cx, cy + sy * tick);
				cairo_line_to(cr, cx, cy);
				cairo_line_to(cr, cx + sx * tick, cy);
				cairo_stroke(cr);
			}
			char label[64];
			snprintf(label, sizeof(label), "%d \u00d7 %d", (int)lround(rw), (int)lround(rh));
			PangoLayout *layout = pango_cairo_create_layout(cr);
			PangoFontDescription *desc = pango_font_description_from_string("Sans");
			pango_font_description_set_size(desc, 10 * PANGO_SCALE);
			pango_font_description_set_weight(desc, PANGO_WEIGHT_SEMIBOLD);
			pango_layout_set_font_description(layout, desc);
			pango_font_description_free(desc);
			pango_layout_set_text(layout, label, -1);
			int tw = 0, th = 0;
			pango_layout_get_pixel_size(layout, &tw, &th);
			double bx = lx;
			double by = ly - th - 14.0;
			if (by < 4.0)
				by = ly + 6.0;
			if (bx + tw + 14.0 > w)
				bx = w - tw - 14.0;
			if (bx < 4.0)
				bx = 4.0;
			cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.92);
			cairo_rectangle(cr, bx, by, tw + 14.0, th + 8.0);
			cairo_fill(cr);
			set_source_hex(cr, s->shell_theme.fg, 1.0);
			cairo_move_to(cr, bx + 7.0, by + 4.0);
			pango_cairo_show_layout(cr, layout);
			g_object_unref(layout);
		}
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	if (!a->buffer)
		a->buffer = wlr_scene_buffer_create(s->layer_overlay, NULL);
	if (!a->buffer) {
		wlr_buffer_drop(&sb->base);
		return;
	}
	struct wlr_scene_buffer *node = a->buffer;
	wlr_scene_buffer_set_buffer(node, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(node, w, h);
	wlr_scene_node_set_position(&node->node, box.x, box.y);
	wlr_scene_node_set_enabled(&node->node, true);
	wlr_scene_node_raise_to_top(&node->node);
}

static void area_cancel(struct polaris_server *s) {
	struct screenshot_area *a = &s->area;
	if (!a->active)
		return;
	a->active = false;
	a->dragging = false;
	free(a->path);
	a->path = NULL;
	if (a->buffer) {
		wlr_scene_node_set_enabled(&a->buffer->node, false);
		wlr_scene_buffer_set_buffer(a->buffer, NULL);
	}
}

void screenshot_area_cancel(struct polaris_server *s) {
	if (!s)
		return;
	if (s->area.active)
		LOG_DEBUG("screenshot area cancelled");
	area_cancel(s);
}

struct area_shot_ctx {
	int w, h;
	char *path;
};

static void area_shot_done(void *ctx, bool ok) {
	struct area_shot_ctx *a = ctx;
	if (!a)
		return;
	if (ok)
		LOG_INFO("screenshot area saved %dx%d to %s", a->w, a->h,
			a->path ? a->path : "");
	else
		LOG_WARN("screenshot area: write failed");
	free(a->path);
	free(a);
}

static bool area_capture(struct polaris_server *s, const char *path, double lx, double ly,
		double lw, double lh, char *err, size_t errcap) {
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output || !po->scene_output) {
		snprintf(err, errcap, "no output");
		return false;
	}
	struct wlr_box box = server_output_box(s, po->wlr_output);
	if (box.width <= 0 || box.height <= 0) {
		snprintf(err, errcap, "bad output size");
		return false;
	}
	screenshot_fx_cancel(s);
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	bool hid_night = nightlight_capture_hide(s);
	bool rendered = wlr_scene_output_build_state(po->scene_output, &state, NULL);
	nightlight_capture_restore(s, hid_night);
	if (!rendered || !state.buffer) {
		wlr_output_state_finish(&state);
		snprintf(err, errcap, "render failed");
		return false;
	}
	void *data = NULL;
	uint32_t format = 0;
	size_t stride = 0;
	bool owned_data = false;
	if (!wlr_buffer_begin_data_ptr_access(state.buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
			&data, &format, &stride) || !data) {
		/* GPU-backed output buffers (dmabuf / GL FBO) cannot be mapped
		 * directly: import as a texture and read the pixels back, like
		 * the full-output screenshot path. */
		int bw0 = state.buffer->width;
		int bh0 = state.buffer->height;
		if (bw0 <= 0 || bh0 <= 0 || bw0 > 16384 || bh0 > 16384) {
			wlr_output_state_finish(&state);
			snprintf(err, errcap, "bad buffer");
			return false;
		}
		struct wlr_texture *tex = wlr_texture_from_buffer(s->renderer, state.buffer);
		size_t st = (size_t)bw0 * 4;
		unsigned char *pixels = tex ? calloc(1, st * (size_t)bh0) : NULL;
		struct wlr_texture_read_pixels_options ro = {
			.data = pixels,
			.format = DRM_FORMAT_ARGB8888,
			.stride = (uint32_t)st,
			.dst_x = 0, .dst_y = 0,
			.src_box = { .x = 0, .y = 0, .width = bw0, .height = bh0 },
		};
		bool read_ok = pixels && tex && wlr_texture_read_pixels(tex, &ro);
		if (tex)
			wlr_texture_destroy(tex);
		if (!read_ok) {
			free(pixels);
			wlr_output_state_finish(&state);
			snprintf(err, errcap, "buffer access failed");
			return false;
		}
		data = pixels;
		format = DRM_FORMAT_ARGB8888;
		stride = st;
		owned_data = true;
	}
	int bw = state.buffer->width;
	int bh = state.buffer->height;
	if (bw <= 0 || bh <= 0 || bw > 16384 || bh > 16384 ||
			stride < (size_t)bw * 4) {
		if (owned_data)
			free(data);
		else
			wlr_buffer_end_data_ptr_access(state.buffer);
		wlr_output_state_finish(&state);
		snprintf(err, errcap, "bad buffer");
		return false;
	}
	cairo_format_t cfmt = (format == DRM_FORMAT_XRGB8888)
		? CAIRO_FORMAT_RGB24 : CAIRO_FORMAT_ARGB32;
	cairo_surface_t *full = cairo_image_surface_create_for_data((unsigned char *)data,
		cfmt, bw, bh, (int)stride);
	bool started = false;
	if (full && cairo_surface_status(full) == CAIRO_STATUS_SUCCESS) {
		cairo_surface_mark_dirty(full);
		double sx = (double)bw / (double)box.width;
		double sy = (double)bh / (double)box.height;
		int px = (int)lround((lx - box.x) * sx);
		int py = (int)lround((ly - box.y) * sy);
		int cw = (int)lround(lw * sx);
		int ch = (int)lround(lh * sy);
		if (px < 0) { cw += px; px = 0; }
		if (py < 0) { ch += py; py = 0; }
		if (px + cw > bw) cw = bw - px;
		if (py + ch > bh) ch = bh - py;
		if (cw < 1) cw = 1;
		if (ch < 1) ch = 1;
		if (px + cw > bw) cw = bw - px;
		if (py + ch > bh) ch = bh - py;
		cairo_surface_t *out = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, cw, ch);
		if (out && cairo_surface_status(out) == CAIRO_STATUS_SUCCESS) {
			cairo_t *cr = cairo_create(out);
			if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
				cairo_set_source_surface(cr, full, -px, -py);
				cairo_paint(cr);
			}
			cairo_destroy(cr);
			cairo_surface_flush(out);
			int ow = cairo_image_surface_get_width(out);
			int oh = cairo_image_surface_get_height(out);
			int ostride = cairo_image_surface_get_stride(out);
			const unsigned char *opix = cairo_image_surface_get_data(out);
			struct area_shot_ctx *actx = (opix && ow > 0 && oh > 0 && ostride > 0)
				? calloc(1, sizeof(*actx)) : NULL;
			if (actx) {
				actx->w = ow;
				actx->h = oh;
				actx->path = xstrdup(path);
				struct shot_job *job = shot_job_start(s, opix, ow, oh, ostride,
					false, path, "Area screenshot saved", lx, ly, lw, lh,
					true, area_shot_done, actx, err, errcap);
				if (job) {
					started = true;
				} else {
					free(actx->path);
					free(actx);
				}
			} else if (err && errcap && !err[0]) {
				snprintf(err, errcap, "out of memory");
			}
		} else if (err && errcap && !err[0]) {
			snprintf(err, errcap, "out of memory");
		}
		if (out)
			cairo_surface_destroy(out);
	}
	if (full)
		cairo_surface_destroy(full);
	if (owned_data)
		free(data);
	else
		wlr_buffer_end_data_ptr_access(state.buffer);
	wlr_output_state_finish(&state);
	if (!started && err && errcap && !err[0])
		snprintf(err, errcap, "write failed");
	return started;
}

bool screenshot_area_begin(struct polaris_server *s, const char *path, char *err,
		size_t errcap) {
	if (!s) {
		snprintf(err, errcap, "no server");
		return false;
	}
	if (session_lock_active(s)) {
		snprintf(err, errcap, "session is locked");
		return false;
	}
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output || !po->scene_output) {
		snprintf(err, errcap, "no output");
		return false;
	}
	if (s->area.active)
		area_cancel(s);
	if (s->launcher_open)
		server_close_launcher(s);
	if (s->panel_open)
		server_close_panel(s);
	wm_menu_close(s);
	struct screenshot_area *a = &s->area;
	a->active = true;
	a->dragging = false;
	a->x0 = a->y0 = a->x1 = a->y1 = 0;
	if (path && *path) {
		const char *p = path;
		while (*p == ' ' || *p == '\t')
			p++;
		char *clean = xstrdup(p);
		char *trim = trim_inplace(clean);
		a->path = xstrdup(trim && *trim ? trim : "");
		free(clean);
		if (!a->path || !*a->path) {
			free(a->path);
			a->path = NULL;
		}
	}
	if (!a->path)
		a->path = ipc_screenshot_default_path();
	if (s->seat)
		wlr_seat_pointer_notify_clear_focus(s->seat);
	area_draw(s);
	LOG_DEBUG("screenshot area started");
	return true;
}

bool screenshot_area_active(const struct polaris_server *s) {
	return s && s->area.active;
}

void screenshot_area_motion(struct polaris_server *s, double x, double y) {
	if (!s || !s->area.active)
		return;
	clamp_to_output(s, &x, &y);
	if (s->area.dragging) {
		s->area.x1 = x;
		s->area.y1 = y;
		area_draw(s);
	}
}

bool screenshot_area_pointer_button(struct polaris_server *s, uint32_t button, bool pressed) {
	if (!s || !s->area.active)
		return false;
	struct screenshot_area *a = &s->area;
	if (!pressed) {
		if (button == BTN_LEFT && a->dragging) {
			double x = s->cursor ? s->cursor->x : a->x1;
			double y = s->cursor ? s->cursor->y : a->y1;
			clamp_to_output(s, &x, &y);
			a->x1 = x;
			a->y1 = y;
			a->dragging = false;
			double rx, ry, rw, rh;
			area_rect(s, &rx, &ry, &rw, &rh);
			char *path = a->path ? xstrdup(a->path) : NULL;
			bool save = rw >= 4.0 && rh >= 4.0 && path;
			area_cancel(s);
			if (save) {
				char err[128] = "";
				if (!area_capture(s, path, rx, ry, rw, rh, err, sizeof(err)))
					LOG_WARN("screenshot area: %s", err[0] ? err : "failed");
			}
			free(path);
		}
		return true;
	}
	if (button == BTN_LEFT) {
		if (!a->dragging) {
			double x = s->cursor ? s->cursor->x : 0;
			double y = s->cursor ? s->cursor->y : 0;
			clamp_to_output(s, &x, &y);
			a->dragging = true;
			a->x0 = a->x1 = x;
			a->y0 = a->y1 = y;
			area_draw(s);
		}
	} else {
		screenshot_area_cancel(s);
	}
	return true;
}

void screenshot_area_fini(struct polaris_server *s) {
	if (!s)
		return;
	area_cancel(s);
	if (s->area.buffer) {
		wlr_scene_node_destroy(&s->area.buffer->node);
		s->area.buffer = NULL;
	}
}
