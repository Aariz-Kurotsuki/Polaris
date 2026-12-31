#include "server.h"
#include "extras.h"
#include "util.h"
#include "log.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#if defined(__GLIBC__)
#include <malloc.h>
#endif

/* Everything expensive in this module is created on demand and released when
 * the overlay closes: the full-output CPU overlay buffer, the Alt+Tab screenshot
 * pixels, and the session pending list. Idle cost is a handful of zeroed bytes
 * inside polaris_server. */

#define EX_PI 3.14159265358979323846
#define EX_PI_2 1.57079632679489661923

struct ex_soft_buffer {
	struct wlr_buffer base;
	unsigned char *data;
	size_t stride;
	int width, height;
};

static void ex_soft_destroy(struct wlr_buffer *buf) {
	struct ex_soft_buffer *sb = wl_container_of(buf, sb, base);
	free(sb->data);
	free(sb);
}

static bool ex_soft_begin(struct wlr_buffer *buf, uint32_t flags, void **data,
		uint32_t *format, size_t *stride) {
	(void)flags;
	struct ex_soft_buffer *sb = wl_container_of(buf, sb, base);
	*data = sb->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = sb->stride;
	return true;
}

static void ex_soft_end(struct wlr_buffer *buf) {
	(void)buf;
}

static const struct wlr_buffer_impl ex_soft_impl = {
	.destroy = ex_soft_destroy,
	.begin_data_ptr_access = ex_soft_begin,
	.end_data_ptr_access = ex_soft_end,
};

static struct ex_soft_buffer *ex_soft_create(int w, int h) {
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (w > 4096)
		w = 4096;
	if (h > 4096)
		h = 4096;
	struct ex_soft_buffer *sb = xcalloc(1, sizeof(*sb));
	sb->stride = (size_t)w * 4;
	sb->data = xcalloc((size_t)h, sb->stride);
	sb->width = w;
	sb->height = h;
	wlr_buffer_init(&sb->base, &ex_soft_impl, w, h);
	return sb;
}

static void ex_set_hex(cairo_t *cr, uint32_t color, double alpha) {
	double r = 0, g = 0, b = 0, a = 1;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void ex_round_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	if (r > w / 2.0)
		r = w / 2.0;
	if (r > h / 2.0)
		r = h / 2.0;
	if (r < 0)
		r = 0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -EX_PI_2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, EX_PI_2);
	cairo_arc(cr, x + r, y + h - r, r, EX_PI_2, EX_PI);
	cairo_arc(cr, x + r, y + r, r, EX_PI, 3.0 * EX_PI_2);
	cairo_close_path(cr);
}

static void ex_fill_round(cairo_t *cr, double x, double y, double w, double h,
		double r, double sr, double sg, double sb, double sa) {
	cairo_set_source_rgba(cr, sr, sg, sb, sa);
	ex_round_rect(cr, x, y, w, h, r);
	cairo_fill(cr);
}

static void ex_draw_text(cairo_t *cr, const char *text, double x, double y,
		double size, double maxw, uint32_t color, double alpha, bool bold) {
	if (!text || !*text)
		return;
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc = pango_font_description_new();
	pango_font_description_set_family(desc, "Sans");
	pango_font_description_set_size(desc, (int)lround(size * PANGO_SCALE));
	if (bold)
		pango_font_description_set_weight(desc, PANGO_WEIGHT_SEMIBOLD);
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	if (maxw > 0) {
		pango_layout_set_width(layout, (int)(maxw * PANGO_SCALE));
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	}
	ex_set_hex(cr, color, alpha);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

static struct polaris_output *ex_primary_output(struct polaris_server *s) {
	return server_primary_output(s);
}

static bool ex_rect_hit(const struct wlr_box *r, double x, double y) {
	return r && x >= r->x && x < r->x + r->width && y >= r->y && y < r->y + r->height;
}

static void ex_free_shot(struct polaris_extras *ex) {
	free(ex->shot);
	ex->shot = NULL;
	ex->shot_w = ex->shot_h = 0;
	ex->shot_stride = 0;
	ex->shot_xrgb = false;
}

static void ex_destroy_buffer(struct polaris_server *s) {
	struct polaris_extras *ex = &s->extras;
	if (!ex->buffer)
		return;
	wlr_scene_buffer_set_buffer(ex->buffer, NULL);
	wlr_scene_node_destroy(&ex->buffer->node);
	ex->buffer = NULL;
}

void extras_close(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_extras *ex = &s->extras;
	bool was = ex->active;
	ex->active = false;
	ex->mode = 0;
	ex->count = 0;
	ex->selected = -1;
	ex->hover = -1;
	ex->hover_zone = -1;
	ex->snap_zone_count = 0;
	for (int i = 0; i < EXTRAS_MAX_CARDS; i++) {
		ex->cards[i] = NULL;
		memset(&ex->card_rects[i], 0, sizeof(ex->card_rects[i]));
	}
	for (int i = 0; i < POLARIS_WORKSPACES; i++)
		memset(&ex->overview_rects[i], 0, sizeof(ex->overview_rects[i]));
	ex_free_shot(ex);
	ex_destroy_buffer(s);
#if defined(__GLIBC__)
	/* Return the freed overlay pixels (full-output cairo buffer and tar
	 * screenshot) to the OS instead of keeping them in the heap cache. */
	if (was)
		malloc_trim(0);
#endif
	if (was)
		LOG_DEBUG("extras overlay closed");
}

/* Capture the whole output into one ARGB CPU buffer. Only Alt+Tab does this,
 * and the pixels are freed as soon as the switcher closes. */
static bool ex_capture_shot(struct polaris_server *s) {
	struct polaris_extras *ex = &s->extras;
	struct polaris_output *po = ex_primary_output(s);
	if (!po || !po->wlr_output || !po->scene_output)
		return false;
	struct wlr_output *wo = po->wlr_output;
	int w = wo->width, h = wo->height;
	if (w <= 0 || h <= 0 || w > 8192 || h > 8192)
		return false;
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	bool hid_night = nightlight_capture_hide(s);
	bool rendered = wlr_scene_output_build_state(po->scene_output, &state, NULL);
	nightlight_capture_restore(s, hid_night);
	if (!rendered || !state.buffer) {
		wlr_output_state_finish(&state);
		return false;
	}
	void *data = NULL;
	uint32_t format = 0;
	size_t stride = 0;
	bool owned = false;
	if (!wlr_buffer_begin_data_ptr_access(state.buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
			&data, &format, &stride) || !data) {
		int bw0 = state.buffer->width, bh0 = state.buffer->height;
		if (bw0 <= 0 || bh0 <= 0 || bw0 > 16384 || bh0 > 16384) {
			wlr_output_state_finish(&state);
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
		bool ok = pixels && tex && wlr_texture_read_pixels(tex, &ro);
		if (tex)
			wlr_texture_destroy(tex);
		if (!ok) {
			free(pixels);
			wlr_output_state_finish(&state);
			return false;
		}
		data = pixels;
		format = DRM_FORMAT_ARGB8888;
		stride = st;
		owned = true;
	}
	int bw = state.buffer->width, bh = state.buffer->height;
	if (bw <= 0 || bh <= 0 || bw > 8192 || bh > 8192 || stride < (size_t)bw * 4) {
		if (owned)
			free(data);
		else
			wlr_buffer_end_data_ptr_access(state.buffer);
		wlr_output_state_finish(&state);
		return false;
	}
	if (owned) {
		ex->shot = data;
	} else {
		ex->shot = malloc(stride * (size_t)bh);
		if (ex->shot)
			memcpy(ex->shot, data, stride * (size_t)bh);
		wlr_buffer_end_data_ptr_access(state.buffer);
	}
	wlr_output_state_finish(&state);
	if (!ex->shot)
		return false;
	ex->shot_w = bw;
	ex->shot_h = bh;
	ex->shot_stride = stride;
	ex->shot_xrgb = (format == DRM_FORMAT_XRGB8888);
	return true;
}

static void ex_prepare_output(struct polaris_server *s) {
	struct polaris_extras *ex = &s->extras;
	struct polaris_output *po = ex_primary_output(s);
	if (po && po->wlr_output)
		ex->output_box = server_output_box(s, po->wlr_output);
	else
		ex->output_box = (struct wlr_box){0, 0, 1280, 800};
	if (ex->output_box.width < 1)
		ex->output_box.width = 1280;
	if (ex->output_box.height < 1)
		ex->output_box.height = 800;
}

static void ex_draw_alt_tab(cairo_t *cr, struct polaris_server *s, int w, int h) {
	struct polaris_extras *ex = &s->extras;
	struct wlr_box ob = ex->output_box;
	ex_set_hex(cr, s->shell_theme.bg, 0.72);
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_fill(cr);
	ex_draw_text(cr, "Switch windows", 32, 24, 16, w - 64, s->shell_theme.fg, 1.0, true);
	int n = ex->count;
	if (n <= 0) {
		ex_draw_text(cr, "No open windows on this workspace", 32, 64, 13, w - 64,
			s->shell_theme.fg_dim, 1.0, false);
		return;
	}
	int cols = n < 5 ? n : (n <= 12 ? 6 : 8);
	if (cols < 1)
		cols = 1;
	int rows = (n + cols - 1) / cols;
	double gap = 16.0;
	double avail_w = (double)w - 64.0;
	double avail_h = (double)h - 100.0;
	double cell_w = (avail_w - gap * (cols - 1)) / cols;
	if (cell_w > 280.0)
		cell_w = 280.0;
	double cell_h = (avail_h - gap * (rows - 1)) / rows;
	if (cell_h > cell_w * 0.68 + 46.0)
		cell_h = cell_w * 0.68 + 46.0;
	if (cell_w < 60.0)
		cell_w = 60.0;
	if (cell_h < 54.0)
		cell_h = 54.0;
	double total_w = cell_w * cols + gap * (cols - 1);
	double total_h = cell_h * rows + gap * (rows - 1);
	double ox = ob.x + (double)w / 2.0 - total_w / 2.0;
	double oy = ob.y + 76.0 + (avail_h - total_h) / 2.0;
	if (oy < ob.y + 76.0)
		oy = ob.y + 76.0;

	cairo_surface_t *shot = NULL;
	if (ex->shot && ex->shot_w > 0 && ex->shot_h > 0) {
		shot = cairo_image_surface_create_for_data(ex->shot,
			ex->shot_xrgb ? CAIRO_FORMAT_RGB24 : CAIRO_FORMAT_ARGB32,
			ex->shot_w, ex->shot_h, (int)ex->shot_stride);
		if (cairo_surface_status(shot) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(shot);
			shot = NULL;
		}
	}

	for (int i = 0; i < n; i++) {
		int col = i % cols, row = i / cols;
		double lx = (double)col * (cell_w + gap);
		double ly = (double)row * (cell_h + gap);
		struct wlr_box r = {
			.x = (int)lround(ox + lx), .y = (int)lround(oy + ly),
			.width = (int)lround(cell_w), .height = (int)lround(cell_h),
		};
		ex->card_rects[i] = r;
		double dx = r.x - ob.x, dy = r.y - ob.y;
		double cw = r.width, ch = r.height;
		double thumb_h = ch - 38.0;
		if (thumb_h < 20.0)
			thumb_h = ch * 0.65;
		bool sel = (i == ex->selected);
		ex_fill_round(cr, dx, dy, cw, ch, 12.0, 0.11, 0.13, 0.17, sel ? 0.96 : 0.80);
		if (sel) {
			ex_set_hex(cr, s->shell_theme.accent, 1.0);
			cairo_set_line_width(cr, 2.5);
			ex_round_rect(cr, dx + 1.5, dy + 1.5, cw - 3.0, ch - 3.0, 11.0);
			cairo_stroke(cr);
		}
		/* Thumbnail: crop the window frame from the captured output. */
		cairo_save(cr);
		ex_round_rect(cr, dx + 6.0, dy + 6.0, cw - 12.0, thumb_h - 6.0, 8.0);
		cairo_clip(cr);
		cairo_set_source_rgba(cr, 0.05, 0.06, 0.09, 0.9);
		cairo_paint(cr);
		struct polaris_toplevel *t = ex->cards[i];
		if (shot && t) {
			struct wlr_box tb = wm_toplevel_box(t);
			double lw = (double)ob.width, lh = (double)ob.height;
			double sx = (double)ex->shot_w / lw;
			double sy = (double)ex->shot_h / lh;
			double src_x = (tb.x - ob.x) * sx;
			double src_y = (tb.y - ob.y) * sy;
			double src_w = tb.width * sx;
			double src_h = tb.height * sy;
			if (src_x < 0) { src_w += src_x; src_x = 0; }
			if (src_y < 0) { src_h += src_y; src_y = 0; }
			if (src_x + src_w > ex->shot_w) src_w = ex->shot_w - src_x;
			if (src_y + src_h > ex->shot_h) src_h = ex->shot_h - src_y;
			if (src_w > 1 && src_h > 1) {
				cairo_surface_t *sub = cairo_surface_create_for_rectangle(shot,
					src_x, src_y, src_w, src_h);
				if (sub && cairo_surface_status(sub) == CAIRO_STATUS_SUCCESS) {
					double dw = cw - 12.0, dh = thumb_h - 6.0;
					double sc = fmin(dw / src_w, dh / src_h);
					double px = dx + 6.0 + (dw - src_w * sc) / 2.0;
					double py = dy + 6.0 + (dh - src_h * sc) / 2.0;
					cairo_translate(cr, px, py);
					cairo_scale(cr, sc, sc);
					cairo_set_source_surface(cr, sub, 0, 0);
					cairo_paint(cr);
				}
				if (sub)
					cairo_surface_destroy(sub);
			}
		}
		cairo_restore(cr);
		const char *title = t && t->title[0] ? t->title : (t ? wm_toplevel_app_id(t) : "");
		ex_draw_text(cr, title && *title ? title : "(untitled)", dx + 10.0,
			dy + thumb_h + 2.0, 10.5, cw - 20.0, s->shell_theme.fg, 1.0, sel);
	}
	if (shot)
		cairo_surface_destroy(shot);
	ex_draw_text(cr, "Tab: next  ·  Shift+Tab: previous  ·  Enter / release Alt: switch  ·  Esc: cancel",
		32, h - 30.0, 10.5, w - 64.0, s->shell_theme.fg_dim, 1.0, false);
}

static void ex_draw_overview(cairo_t *cr, struct polaris_server *s, int w, int h) {
	struct polaris_extras *ex = &s->extras;
	struct wlr_box ob = ex->output_box;
	ex_set_hex(cr, s->shell_theme.bg, 0.74);
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_fill(cr);
	ex_draw_text(cr, "Workspaces", 32, 22, 16, w - 64, s->shell_theme.fg, 1.0, true);
	ex_draw_text(cr, "Click a workspace to switch  ·  Esc to close", 32, 48, 10.5,
		w - 64, s->shell_theme.fg_dim, 1.0, false);
	double margin = 32.0, gap = 14.0;
	double avail_w = (double)w - margin * 2.0;
	double avail_h = (double)h - 86.0 - margin;
	double tw = (avail_w - gap * 2.0) / 3.0;
	double th = (avail_h - gap * 2.0) / 3.0;
	if (tw < 80.0) tw = 80.0;
	if (th < 60.0) th = 60.0;
	double ox = ob.x + margin;
	double oy = ob.y + 86.0;
	for (int ws = 0; ws < POLARIS_WORKSPACES; ws++) {
		int col = ws % 3, row = ws / 3;
		struct wlr_box r = {
			.x = (int)lround(ox + col * (tw + gap)),
			.y = (int)lround(oy + row * (th + gap)),
			.width = (int)lround(tw), .height = (int)lround(th),
		};
		ex->overview_rects[ws] = r;
		double dx = r.x - ob.x, dy = r.y - ob.y;
		bool current = ws == s->current_workspace;
		ex_fill_round(cr, dx, dy, tw, th, 12.0, 0.11, 0.13, 0.17,
			(ex->hover == ws) ? 0.98 : 0.82);
		if (current || ex->hover == ws) {
			ex_set_hex(cr, s->shell_theme.accent, current ? 1.0 : 0.65);
			cairo_set_line_width(cr, current ? 2.5 : 1.5);
			ex_round_rect(cr, dx + 1.5, dy + 1.5, tw - 3.0, th - 3.0, 11.0);
			cairo_stroke(cr);
		}
		char label[32];
		snprintf(label, sizeof(label), "%d", ws + 1);
		ex_draw_text(cr, label, dx + 10.0, dy + 7.0, 11.0, tw - 20.0, s->shell_theme.fg,
			current ? 1.0 : 0.8, current);
		/* Stylised window rectangles from each workspace's stacking list. */
		double inner_x = dx + 10.0, inner_y = dy + 28.0;
		double inner_w = tw - 20.0, inner_h = th - 38.0;
		if (inner_w < 10.0 || inner_h < 10.0)
			continue;
		struct polaris_toplevel *t;
		wl_list_for_each(t, &s->workspaces[ws].windows, ws_link) {
			if (!t->mapped || t->override_redirect || t->is_bar || t->is_launcher ||
					t->is_panel || t->is_desktop || t->is_clip || t->is_picker)
				continue;
			struct wlr_box b = wm_toplevel_box(t);
			if (b.width <= 0 || b.height <= 0)
				continue;
			double rx = inner_x + ((b.x - ob.x) / (double)ob.width) * inner_w;
			double ry = inner_y + ((b.y - ob.y) / (double)ob.height) * inner_h;
			double rw = (b.width / (double)ob.width) * inner_w;
			double rh = (b.height / (double)ob.height) * inner_h;
			if (rw < 4.0) rw = 4.0;
			if (rh < 4.0) rh = 4.0;
			if (rx < inner_x) rx = inner_x;
			if (ry < inner_y) ry = inner_y;
			if (rx + rw > inner_x + inner_w) rw = inner_x + inner_w - rx;
			if (ry + rh > inner_y + inner_h) rh = inner_y + inner_h - ry;
			ex_set_hex(cr, current ? s->shell_theme.accent : s->shell_theme.fg, t->minimized ? 0.18 : 0.30);
			ex_round_rect(cr, rx, ry, rw, rh, 3.0);
			cairo_fill_preserve(cr);
			ex_set_hex(cr, s->shell_theme.fg, 0.35);
			cairo_set_line_width(cr, 0.8);
			cairo_stroke(cr);
		}
	}
}

static void ex_draw_snap(cairo_t *cr, struct polaris_server *s, int w, int h) {
	struct polaris_extras *ex = &s->extras;
	struct wlr_box ob = ex->output_box;
	ex_set_hex(cr, s->shell_theme.bg, 0.72);
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_fill(cr);
	ex_draw_text(cr, "Snap layout", 32, 22, 16, w - 64, s->shell_theme.fg, 1.0, true);
	ex_draw_text(cr, "Click a zone to snap the focused window  ·  Esc to cancel",
		32, 48, 10.5, w - 64, s->shell_theme.fg_dim, 1.0, false);

	const char *labels[3] = { "Columns", "Rows", "Quadrants" };
	static const int zones[3][4] = {
		{ SNAP_LEFT, SNAP_RIGHT, 0, 0 },
		{ SNAP_TOP, SNAP_BOTTOM, 0, 0 },
		{ SNAP_TOPLEFT, SNAP_TOPRIGHT, SNAP_BOTTOMLEFT, SNAP_BOTTOMRIGHT },
	};
	static const int nz[3] = { 2, 2, 4 };
	double margin = 32.0, gap = 22.0;
	double cw = ((double)w - margin * 2.0 - gap * 2.0) / 3.0;
	if (cw > 300.0)
		cw = 300.0;
	double ch = cw * 0.68 + 42.0;
	if (ch > (double)h - 150.0)
		ch = (double)h - 150.0;
	if (ch < 90.0)
		ch = 90.0;
	double total = cw * 3.0 + gap * 2.0;
	double ox = ob.x + ((double)w - total) / 2.0;
	double oy = ob.y + 86.0 + ((double)h - 126.0 - ch) / 2.0;
	if (oy < ob.y + 86.0)
		oy = ob.y + 86.0;

	ex->snap_zone_count = 0;
	for (int p = 0; p < 3; p++) {
		double dx = ox + p * (cw + gap) - ob.x;
		double dy = oy - ob.y;
		ex_fill_round(cr, dx, dy, cw, ch, 12.0, 0.11, 0.13, 0.17, 0.88);
		ex_draw_text(cr, labels[p], dx + 12.0, dy + 9.0, 11.0, cw - 24.0,
			s->shell_theme.fg, 1.0, true);
		double zx = dx + 12.0, zy = dy + 34.0;
		double zw = cw - 24.0, zh = ch - 48.0;
		double pad = 4.0;
		for (int j = 0; j < nz[p]; j++) {
			double rx = zx, ry = zy, rw = zw, rh = zh;
			if (p == 0) {
				rw = (zw - pad) / 2.0;
				rx = zx + (j == 0 ? 0 : rw + pad);
			} else if (p == 1) {
				rh = (zh - pad) / 2.0;
				ry = zy + (j == 0 ? 0 : rh + pad);
			} else {
				rw = (zw - pad) / 2.0;
				rh = (zh - pad) / 2.0;
				rx = zx + ((j % 2) ? rw + pad : 0);
				ry = zy + ((j >= 2) ? rh + pad : 0);
			}
			if (ex->snap_zone_count < EXTRAS_MAX_ZONES) {
				struct extras_zone *z = &ex->snap_zones[ex->snap_zone_count++];
				z->rect = (struct wlr_box){ .x = (int)lround(rx + ob.x),
					.y = (int)lround(ry + ob.y), .width = (int)lround(rw),
					.height = (int)lround(rh) };
				z->snap = zones[p][j];
			}
			bool hov = (ex->hover_zone == ex->snap_zone_count - 1);
			ex_fill_round(cr, rx, ry, rw, rh, 6.0, 1, 1, 1, hov ? 0.24 : 0.10);
			if (hov) {
				ex_set_hex(cr, s->shell_theme.accent, 1.0);
				cairo_set_line_width(cr, 2.0);
				ex_round_rect(cr, rx + 1.0, ry + 1.0, rw - 2.0, rh - 2.0, 6.0);
				cairo_stroke(cr);
			}
		}
	}
}

static void ex_draw(struct polaris_server *s) {
	struct polaris_extras *ex = &s->extras;
	if (!ex->active)
		return;
	struct polaris_output *po = ex_primary_output(s);
	if (!po || !po->wlr_output)
		return;
	struct wlr_box box = ex->output_box;
	int w = box.width, h = box.height;
	if (w < 1 || h < 1)
		return;
	struct ex_soft_buffer *sb = ex_soft_create(w, h);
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
		if (ex->mode == EXTRAS_MODE_ALT_TAB)
			ex_draw_alt_tab(cr, s, w, h);
		else if (ex->mode == EXTRAS_MODE_OVERVIEW)
			ex_draw_overview(cr, s, w, h);
		else if (ex->mode == EXTRAS_MODE_SNAP)
			ex_draw_snap(cr, s, w, h);
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);
	if (!ex->buffer)
		ex->buffer = wlr_scene_buffer_create(s->layer_overlay, NULL);
	if (!ex->buffer) {
		wlr_buffer_drop(&sb->base);
		return;
	}
	wlr_scene_buffer_set_buffer(ex->buffer, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(ex->buffer, w, h);
	wlr_scene_node_set_position(&ex->buffer->node, box.x, box.y);
	wlr_scene_node_set_enabled(&ex->buffer->node, true);
	wlr_scene_node_raise_to_top(&ex->buffer->node);
}

static bool ex_begin(struct polaris_server *s, int mode) {
	struct polaris_extras *ex = &s->extras;
	if (!s || s->terminating)
		return false;
	if (extras_overlay_active(s))
		extras_close(s);
	ex_prepare_output(s);
	ex->active = true;
	ex->mode = mode;
	ex->selected = -1;
	ex->hover = -1;
	ex->hover_zone = -1;
	ex->snap_zone_count = 0;
	if (s->seat)
		wlr_seat_pointer_notify_clear_focus(s->seat);
	return true;
}

bool extras_open_alt_tab(struct polaris_server *s, bool reverse) {
	if (!s || !s->config.alt_tab_previews)
		return false;
	if (!ex_begin(s, EXTRAS_MODE_ALT_TAB))
		return false;
	struct polaris_extras *ex = &s->extras;
	/* Top-most window first: workspace list tail is the stacking top. */
	struct polaris_toplevel *t;
	wl_list_for_each_reverse(t, &s->workspaces[s->current_workspace].windows, ws_link) {
		if (ex->count >= EXTRAS_MAX_CARDS)
			break;
		if (!t->mapped || t->override_redirect || t->is_bar || t->is_launcher ||
				t->is_panel || t->is_desktop || t->is_clip || t->is_picker ||
				t->is_settings)
			continue;
		ex->cards[ex->count++] = t;
	}
	if (ex->count <= 1) {
		int only = ex->count;
		struct polaris_toplevel *target = only == 1 ? ex->cards[0] : NULL;
		extras_close(s);
		if (target) {
			if (target->minimized)
				wm_toplevel_minimize(target, false);
			wm_focus(s, target);
		}
		return target != NULL;
	}
	ex->selected = reverse ? ex->count - 1 : 1;
	(void)ex_capture_shot(s); /* preview pixels are best-effort; cards still draw */
	ex_draw(s);
	LOG_DEBUG("alt-tab previews open (%d windows, selected %d)", ex->count, ex->selected);
	return true;
}

bool extras_open_overview(struct polaris_server *s) {
	if (!s || !s->config.workspace_overview)
		return false;
	if (!ex_begin(s, EXTRAS_MODE_OVERVIEW))
		return false;
	ex_draw(s);
	LOG_DEBUG("workspace overview open");
	return true;
}

bool extras_open_snap_picker(struct polaris_server *s) {
	if (!s || !s->config.snap_layout_picker)
		return false;
	struct polaris_toplevel *f = s->focused;
	if (!f || !f->mapped || f->is_bar || f->is_launcher || f->is_panel ||
			f->is_desktop || f->override_redirect)
		return false;
	if (!ex_begin(s, EXTRAS_MODE_SNAP))
		return false;
	ex_draw(s);
	LOG_DEBUG("snap layout picker open");
	return true;
}

bool extras_overlay_active(const struct polaris_server *s) {
	return s && s->extras.active;
}

const char *extras_mode_name(const struct polaris_server *s) {
	if (!s || !s->extras.active)
		return "closed";
	switch (s->extras.mode) {
	case EXTRAS_MODE_ALT_TAB: return "alt-tab";
	case EXTRAS_MODE_OVERVIEW: return "overview";
	case EXTRAS_MODE_SNAP: return "snap-picker";
	default: return "open";
	}
}

void extras_status_line(const struct polaris_server *s, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	if (!s || !s->extras.active) {
		snprintf(out, cap, "extras closed\n");
		return;
	}
	snprintf(out, cap, "extras %s selected %d hover %d\n", extras_mode_name(s),
		s->extras.selected, s->extras.hover);
}

static void ex_commit_alt_tab(struct polaris_server *s) {
	struct polaris_extras *ex = &s->extras;
	struct polaris_toplevel *target = NULL;
	if (ex->selected >= 0 && ex->selected < ex->count)
		target = ex->cards[ex->selected];
	if (target && target->mapped) {
		bool minim = target->minimized;
		extras_close(s);
		if (minim)
			wm_toplevel_minimize(target, false);
		wm_focus(s, target);
		return;
	}
	extras_close(s);
}

static void ex_activate_hover(struct polaris_server *s) {
	struct polaris_extras *ex = &s->extras;
	if (ex->mode == EXTRAS_MODE_ALT_TAB) {
		ex_commit_alt_tab(s);
	} else if (ex->mode == EXTRAS_MODE_OVERVIEW) {
		int ws = ex->hover;
		extras_close(s);
		if (ws >= 0 && ws < POLARIS_WORKSPACES)
			wm_workspace_switch(s, ws);
	} else if (ex->mode == EXTRAS_MODE_SNAP) {
		int zone = SNAP_NONE;
		if (ex->hover_zone >= 0 && ex->hover_zone < ex->snap_zone_count)
			zone = ex->snap_zones[ex->hover_zone].snap;
		struct polaris_toplevel *f = s->focused;
		extras_close(s);
		if (f && f->mapped && zone != SNAP_NONE)
			wm_toplevel_snap(f, zone);
	} else {
		extras_close(s);
	}
}

bool extras_handle_key(struct polaris_server *s, uint32_t sym, bool pressed) {
	if (!s || !s->extras.active)
		return false;
	struct polaris_extras *ex = &s->extras;
	if (!pressed) {
		if (ex->mode == EXTRAS_MODE_ALT_TAB &&
				(sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R ||
				 sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R)) {
			ex_commit_alt_tab(s);
		}
		return true; /* overlay is modal: swallow releases of consumed keys */
	}
	if (sym == XKB_KEY_Escape) {
		extras_close(s);
		return true;
	}
	if (ex->mode == EXTRAS_MODE_ALT_TAB) {
		if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) {
			if (ex->count > 0) {
				int step = (sym == XKB_KEY_ISO_Left_Tab) ? -1 : 1;
				ex->selected = (ex->selected + step + ex->count) % ex->count;
				ex_draw(s);
			}
			return true;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			ex_commit_alt_tab(s);
			return true;
		}
		return true;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		ex_activate_hover(s);
		return true;
	}
	if (ex->mode == EXTRAS_MODE_OVERVIEW) {
		if (sym == XKB_KEY_Right) {
			int h = ex->hover < 0 ? s->current_workspace : ex->hover;
			ex->hover = h % 3 == 2 ? h - 2 : (h < POLARIS_WORKSPACES - 1 ? h + 1 : h);
			ex_draw(s);
		} else if (sym == XKB_KEY_Left) {
			int h = ex->hover < 0 ? s->current_workspace : ex->hover;
			ex->hover = h % 3 == 0 ? h + 2 : h - 1;
			ex_draw(s);
		} else if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) {
			int h = ex->hover < 0 ? s->current_workspace : ex->hover;
			int next = sym == XKB_KEY_Down ? h + 3 : h - 3;
			if (next >= 0 && next < POLARIS_WORKSPACES)
				ex->hover = next;
			ex_draw(s);
		}
		return true;
	}
	return true;
}

bool extras_pointer_motion(struct polaris_server *s, double lx, double ly) {
	if (!s || !s->extras.active)
		return false;
	struct polaris_extras *ex = &s->extras;
	int old_hover = ex->hover, old_zone = ex->hover_zone;
	ex->hover = -1;
	ex->hover_zone = -1;
	if (ex->mode == EXTRAS_MODE_ALT_TAB) {
		for (int i = 0; i < ex->count; i++) {
			if (ex_rect_hit(&ex->card_rects[i], lx, ly)) {
				ex->hover = i;
				if (ex->selected != i)
					ex->selected = i;
				break;
			}
		}
	} else if (ex->mode == EXTRAS_MODE_OVERVIEW) {
		for (int i = 0; i < POLARIS_WORKSPACES; i++) {
			if (ex_rect_hit(&ex->overview_rects[i], lx, ly)) {
				ex->hover = i;
				break;
			}
		}
	} else if (ex->mode == EXTRAS_MODE_SNAP) {
		for (int i = 0; i < ex->snap_zone_count; i++) {
			if (ex_rect_hit(&ex->snap_zones[i].rect, lx, ly)) {
				ex->hover_zone = i;
				break;
			}
		}
	}
	if (ex->hover != old_hover || ex->hover_zone != old_zone)
		ex_draw(s);
	return true;
}

bool extras_pointer_button(struct polaris_server *s, double lx, double ly,
		uint32_t button, bool pressed) {
	if (!s || !s->extras.active)
		return false;
	if (!pressed)
		return true;
	if (button != BTN_LEFT) {
		extras_close(s);
		return true;
	}
	extras_pointer_motion(s, lx, ly);
	struct polaris_extras *ex = &s->extras;
	if (ex->mode == EXTRAS_MODE_ALT_TAB) {
		if (ex->hover >= 0 && ex->hover < ex->count) {
			ex->selected = ex->hover;
			ex_commit_alt_tab(s);
		} else {
			extras_close(s);
		}
	} else if (ex->mode == EXTRAS_MODE_OVERVIEW) {
		if (ex->hover >= 0)
			ex_activate_hover(s);
		else
			extras_close(s);
	} else if (ex->mode == EXTRAS_MODE_SNAP) {
		if (ex->hover_zone >= 0)
			ex_activate_hover(s);
		else
			extras_close(s);
	} else {
		extras_close(s);
	}
	return true;
}

void extras_hot_corner_motion(struct polaris_server *s, double lx, double ly) {
	if (!s || !s->config.hot_corners || !s->cursor)
		return;
	struct polaris_extras *ex = &s->extras;
	if (ex->active || ex->swipe_active)
		return;
	if (s->cursor_mode != CUR_NORMAL || s->grabbed || confirm_active(s) ||
			screenshot_area_active(s) || wm_menu_is_open(s))
		return;
	struct polaris_output *po = ex_primary_output(s);
	if (!po || !po->wlr_output)
		return;
	struct wlr_box ob = server_output_box(s, po->wlr_output);
	if (ob.width < 80 || ob.height < 80)
		return;
	/* Reset the latch once the pointer leaves the corner neighbourhood. */
	if (ex->hot_corner == 1) {
		if (lx - ob.x > 56.0 || ly - ob.y > 56.0)
			ex->hot_corner = 0;
	} else if (ex->hot_corner == 2) {
		if (ob.x + ob.width - lx > 56.0 || ly - ob.y > 56.0)
			ex->hot_corner = 0;
	}
	if (ex->hot_corner != 0)
		return;
	bool tl = (lx - ob.x) <= 4.0 && (ly - ob.y) <= 4.0;
	bool tr = (ob.x + ob.width - lx) <= 4.0 && (ly - ob.y) <= 4.0;
	if (!tl && !tr)
		return;
	if (tl) {
		ex->hot_corner = 1;
		if (s->config.workspace_overview)
			extras_open_overview(s);
	} else if (tr) {
		ex->hot_corner = 2;
		if (!s->launcher_open)
			server_toggle_launcher(s, false);
	}
}

void extras_swipe_begin(struct polaris_server *s, uint32_t fingers) {
	if (!s || !s->config.touchpad_gestures || s->extras.active)
		return;
	struct polaris_extras *ex = &s->extras;
	ex->swipe_active = (fingers == 3);
	ex->swipe_fingers = fingers;
	ex->swipe_dx = 0.0;
	ex->swipe_dy = 0.0;
}

void extras_swipe_update(struct polaris_server *s, double dx, double dy) {
	if (!s || !s->extras.swipe_active)
		return;
	s->extras.swipe_dx += dx;
	s->extras.swipe_dy += dy;
}

void extras_swipe_end(struct polaris_server *s, bool cancelled) {
	if (!s || !s->extras.swipe_active)
		return;
	struct polaris_extras *ex = &s->extras;
	bool fingers_ok = ex->swipe_fingers == 3;
	double dx = ex->swipe_dx, dy = ex->swipe_dy;
	ex->swipe_active = false;
	ex->swipe_fingers = 0;
	ex->swipe_dx = ex->swipe_dy = 0.0;
	if (cancelled || !fingers_ok)
		return;
	if (fabs(dx) > fabs(dy) && fabs(dx) > 80.0) {
		int ws = s->current_workspace + (dx < 0 ? 1 : -1);
		if (ws >= 0 && ws < POLARIS_WORKSPACES)
			wm_workspace_switch(s, ws);
	} else if (dy < -80.0) {
		if (s->config.workspace_overview)
			extras_open_overview(s);
	}
}

void extras_reload(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_extras *ex = &s->extras;
	if (!s->config.alt_tab_previews && ex->mode == EXTRAS_MODE_ALT_TAB)
		extras_close(s);
	if (!s->config.workspace_overview && ex->mode == EXTRAS_MODE_OVERVIEW)
		extras_close(s);
	if (!s->config.snap_layout_picker && ex->mode == EXTRAS_MODE_SNAP)
		extras_close(s);
	if (!s->config.hot_corners)
		ex->hot_corner = 0;
	if (!s->config.touchpad_gestures) {
		ex->swipe_active = false;
		ex->swipe_fingers = 0;
		ex->swipe_dx = ex->swipe_dy = 0.0;
	}
	if (!s->config.session_restore) {
		ex->pending_count = 0;
		free(ex->session_cache);
		ex->session_cache = NULL;
		ex->session_cache_len = 0;
	} else {
		extras_session_save(s);
	}
}

/* ------------------------------------------------------------------ session restore */

static bool ex_session_eligible(const struct polaris_toplevel *t) {
	if (!t || !t->mapped || t->override_redirect)
		return false;
	if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop || t->is_clip ||
			t->is_picker || t->is_settings)
		return false;
	if (t->workspace < 0 || t->workspace >= POLARIS_WORKSPACES)
		return false;
	const char *id = wm_toplevel_app_id((struct polaris_toplevel *)t);
	if (!id || !*id || strncmp(id, "polaris-", 8) == 0)
		return false;
	return true;
}

static void ex_clean_field(const char *in, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	size_t j = 0;
	for (const unsigned char *p = (const unsigned char *)(in ? in : "");
			*p && j + 1 < cap; p++) {
		if (*p == '\t' || *p == '\n' || *p == '\r' || *p < 0x20)
			continue;
		out[j++] = (char)*p;
	}
	out[j] = 0;
}

static char *ex_session_path(void) {
	char *dir = polaris_state_dir();
	char *p = path_join(dir, "session");
	free(dir);
	return p;
}

void extras_session_save(struct polaris_server *s) {
	if (!s || !s->config.session_restore || s->extras.session_sealed)
		return;
	struct strbuf sb;
	strbuf_init(&sb);
	int count = 0;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!ex_session_eligible(t) || count >= EXTRAS_MAX_PENDING)
			continue;
		char id[160];
		ex_clean_field(wm_toplevel_app_id(t), id, sizeof(id));
		if (!id[0])
			continue;
		struct wlr_box b = t->geom;
		if (!t->floating && !t->maximized && b.width <= 0)
			b = wm_toplevel_box(t);
		strbuf_appendf(&sb, "%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\n",
			t->workspace, id, t->floating ? 1 : 0, t->maximized ? 1 : 0,
			b.x, b.y, b.width, b.height);
		count++;
	}
	/* Keep entries that are still waiting to be reopened (staggered restore or
	 * apps that have not mapped yet) so a save during startup cannot truncate
	 * the saved session. Mapped windows above already account for the first
	 * mapped_same entries of each app id. */
	struct polaris_extras *ex = &s->extras;
	for (int i = 0; i < ex->pending_count && count < EXTRAS_MAX_PENDING; i++) {
		struct extras_session_entry *e = &ex->pending[i];
		if (!e->app_id[0])
			continue;
		int mapped_same = 0, pending_rank = 0;
		wl_list_for_each(t, &s->toplevels, link) {
			if (ex_session_eligible(t) && strcmp(wm_toplevel_app_id(t), e->app_id) == 0)
				mapped_same++;
		}
		for (int j = 0; j <= i; j++) {
			if (strcmp(ex->pending[j].app_id, e->app_id) == 0)
				pending_rank++;
		}
		if (mapped_same >= pending_rank)
			continue;
		struct wlr_box pb = e->geom;
		strbuf_appendf(&sb, "%d\t%s\t%d\t%d\t%d\t%d\t%d\t%d\n",
			e->workspace, e->app_id, e->floating ? 1 : 0, e->maximized ? 1 : 0,
			pb.x, pb.y, pb.width, pb.height);
		count++;
	}
	/* Session state is reconstructable and written from the event loop: never
	 * fsync here (a synchronous flush stalled moves/switches on busy disks), and
	 * skip the write entirely when the content is unchanged (e.g. workspace
	 * switching alone). */
	const char *body = sb.data ? sb.data : "";
	size_t len = sb.len;
	if (ex->session_cache && ex->session_cache_len == len &&
			memcmp(ex->session_cache, body, len) == 0) {
		strbuf_free(&sb);
		return;
	}
	char *path = ex_session_path();
	if (!path) {
		strbuf_free(&sb);
		return;
	}
	if (!write_file_atomic_nosync(path, body, len)) {
		LOG_WARN("session restore: could not save %s", path);
	} else {
		char *copy = malloc(len + 1);
		if (copy) {
			memcpy(copy, body, len);
			copy[len] = 0;
			free(ex->session_cache);
			ex->session_cache = copy;
			ex->session_cache_len = len;
		}
	}
	free(path);
	strbuf_free(&sb);
}

/* Restore launches one app per tick: opening several heavy apps (browser,
 * editor, ...) in the same instant as the bar/desktop competes for CPU and
 * disk right at login. */
#define EXTRAS_RESTORE_STAGGER_MS 120

static bool extras_pending_unspawned(struct polaris_extras *ex) {
	for (int i = 0; i < ex->pending_count; i++) {
		if (!ex->pending[i].spawned)
			return true;
	}
	return false;
}

static void extras_pending_remove(struct polaris_extras *ex, int idx) {
	for (int j = idx + 1; j < ex->pending_count; j++)
		ex->pending[j - 1] = ex->pending[j];
	ex->pending_count--;
}

static int extras_restore_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->running || s->terminating)
		return 0;
	struct polaris_extras *ex = &s->extras;
	int idx = -1;
	for (int i = 0; i < ex->pending_count; i++) {
		if (!ex->pending[i].spawned) {
			idx = i;
			break;
		}
	}
	if (idx < 0)
		return 0;
	struct extras_session_entry *e = &ex->pending[idx];
	if (server_spawn_desktop(s, e->app_id)) {
		e->spawned = true;
		LOG_INFO("session restore: reopening %s", e->app_id);
	} else {
		LOG_DEBUG("session restore: skipped unavailable app %s", e->app_id);
		extras_pending_remove(ex, idx);
	}
	if (extras_pending_unspawned(ex) && ex->restore_timer)
		wl_event_source_timer_update(ex->restore_timer, EXTRAS_RESTORE_STAGGER_MS);
	return 0;
}

void extras_session_restore(struct polaris_server *s) {
	if (!s || !s->config.session_restore)
		return;
	struct polaris_extras *ex = &s->extras;
	ex->pending_count = 0;
	char *path = ex_session_path();
	if (!path)
		return;
	size_t len = 0;
	char *data = read_file(path, 128 * 1024, &len);
	free(path);
	if (!data || !len) {
		free(data);
		return;
	}
	char *p = data;
	while (*p && ex->pending_count < EXTRAS_MAX_PENDING) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *line = trim_inplace(p);
		if (*line && *line != '#') {
			int ws = -1, fl = 0, mx = 0, x = 0, y = 0, w = 0, h = 0;
			char id[160] = "";
			if (sscanf(line, "%d\t%159[^\t]\t%d\t%d\t%d\t%d\t%d\t%d",
					&ws, id, &fl, &mx, &x, &y, &w, &h) >= 8 && id[0] &&
					ws >= 0 && ws < POLARIS_WORKSPACES) {
				struct extras_session_entry *e =
					&ex->pending[ex->pending_count++];
				memset(e, 0, sizeof(*e));
				e->workspace = ws;
				snprintf(e->app_id, sizeof(e->app_id), "%s", id);
				e->floating = fl != 0;
				e->maximized = mx != 0;
				e->spawned = false;
				e->geom = (struct wlr_box){ .x = x, .y = y, .width = w, .height = h };
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	if (ex->pending_count > 0) {
		LOG_INFO("session restore: reopening %d window(s), staggered", ex->pending_count);
		if (ex->restore_timer)
			wl_event_source_timer_update(ex->restore_timer, 10);
	}
}

void extras_session_map(struct polaris_toplevel *t) {
	if (!t || !t->server || !t->server->config.session_restore)
		return;
	struct polaris_server *s = t->server;
	struct polaris_extras *ex = &s->extras;
	if (ex->pending_count > 0 && ex_session_eligible(t)) {
		const char *id = wm_toplevel_app_id(t);
		for (int i = 0; i < ex->pending_count; i++) {
			struct extras_session_entry *e = &ex->pending[i];
			if (strcmp(e->app_id, id) != 0)
				continue;
			struct wlr_box g = e->geom;
			bool fl = e->floating, mx = e->maximized;
			int ws = e->workspace;
			for (int j = i + 1; j < ex->pending_count; j++)
				ex->pending[j - 1] = ex->pending[j];
			ex->pending_count--;
			if (ws != t->workspace && ws >= 0 && ws < POLARIS_WORKSPACES)
				wm_toplevel_move_to_workspace(t, ws);
			if (fl) {
				wm_toplevel_set_floating(t, true);
				if (g.width >= 50 && g.height >= 40) {
					wm_toplevel_move_to(t, g.x, g.y);
					wm_toplevel_resize_to(t, g.width, g.height);
				}
			}
			if (mx)
				wm_toplevel_set_maximized(t, true);
			LOG_DEBUG("session restore: matched %s", id);
			break;
		}
	}
	extras_session_save(s);
}

void extras_session_unmap(struct polaris_toplevel *t) {
	if (!t || !t->server || !t->server->config.session_restore)
		return;
	/* Save after the window has left the workspace list (called from unmap/destroy
	 * hooks once volatile state is cleared). */
	extras_session_save(t->server);
}

void extras_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->extras, 0, sizeof(s->extras));
	s->extras.selected = -1;
	s->extras.hover = -1;
	s->extras.hover_zone = -1;
	if (s->loop)
		s->extras.restore_timer = wl_event_loop_add_timer(s->loop, extras_restore_timer_cb, s);
}

void extras_fini(struct polaris_server *s) {
	if (!s)
		return;
	extras_session_save(s);
	/* Client teardown below unmaps windows; do not let that rewrite the session. */
	s->extras.session_sealed = true;
	if (s->extras.restore_timer) {
		wl_event_source_remove(s->extras.restore_timer);
		s->extras.restore_timer = NULL;
	}
	extras_close(s);
	s->extras.pending_count = 0;
	free(s->extras.session_cache);
	s->extras.session_cache = NULL;
	s->extras.session_cache_len = 0;
}
