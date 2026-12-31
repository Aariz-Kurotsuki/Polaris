#include "server.h"
#include "util.h"
#include "log.h"
#include "theme.h"
#include "desktop.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>

/* Nova start-menu drag-to-pin. The launcher arms a drag on left press over an
 * application item (IPC "drag-arm <desktop-id>"). The compositor tracks the
 * pointer itself because Wayland pointer focus leaves the launcher surface as
 * soon as the cursor crosses toward the taskbar. Past an 8px threshold a small
 * ghost pill follows the cursor and the taskbar lights up; releasing over the
 * taskbar pins the application and closes the menu, releasing elsewhere drops
 * the drag and also dismisses the menu. A press released without moving is
 * forwarded to the launcher as a normal click, which launches the app.
 * All scene nodes live on layer_overlay and are disabled while idle. */

#define PIN_DRAG_THRESHOLD 8.0
#define PIN_DRAG_MSG_LEN 256
#define PIN_DRAG_PI 3.14159265358979323846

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
	if (w > 2048)
		w = 2048;
	if (h > 2048)
		h = 2048;
	struct soft_buffer *sb = xcalloc(1, sizeof(*sb));
	sb->stride = (size_t)w * 4;
	sb->data = xcalloc((size_t)h, sb->stride);
	sb->width = w;
	sb->height = h;
	wlr_buffer_init(&sb->base, &soft_buffer_impl, w, h);
	return sb;
}

static double ui_scale(const struct polaris_server *s) {
	double sc = s ? s->config.ui_scale : 1.0;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static void set_source_hex(cairo_t *cr, uint32_t color, double alpha_mul) {
	double r = 0, g = 0, b = 0, a = 1;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha_mul);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h,
		double r) {
	if (r > w / 2.0)
		r = w / 2.0;
	if (r > h / 2.0)
		r = h / 2.0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -PIN_DRAG_PI / 2.0, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, PIN_DRAG_PI / 2.0);
	cairo_arc(cr, x + r, y + h - r, r, PIN_DRAG_PI / 2.0, PIN_DRAG_PI);
	cairo_arc(cr, x + r, y + r, r, PIN_DRAG_PI, 3.0 * PIN_DRAG_PI / 2.0);
	cairo_close_path(cr);
}

/* Splits a config font string like "Sans 10" into family and base point size. */
static void parse_font(const char *spec, char *family, size_t cap, double *size) {
	if (!family || cap == 0)
		return;
	snprintf(family, cap, "%.*s", (int)cap - 1, (spec && *spec) ? spec : "Sans");
	*size = 10.0;
	char *sp = strrchr(family, ' ');
	if (sp && sp[1]) {
		char *end = NULL;
		double v = strtod(sp + 1, &end);
		if (end && *end == 0 && v >= 4.0 && v <= 48.0) {
			*size = v;
			*sp = 0;
		}
	}
	if (!family[0])
		snprintf(family, cap, "Sans");
}

static double text_width(cairo_t *cr, const char *family, double fsize,
		PangoWeight weight, const char *text) {
	if (!cr || !text || !*text)
		return 0.0;
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc = pango_font_description_new();
	pango_font_description_set_family(desc, family && *family ? family : "Sans");
	pango_font_description_set_size(desc, (int)lround(fsize * PANGO_SCALE));
	pango_font_description_set_weight(desc, weight);
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	(void)th;
	g_object_unref(layout);
	return (double)tw;
}

static void draw_text_line(cairo_t *cr, const char *family, double fsize,
		PangoWeight weight, uint32_t color, double alpha, double x, double y,
		double w, double h, int align, const char *text) {
	if (!cr || !text || !*text || w <= 0.0)
		return;
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc = pango_font_description_new();
	pango_font_description_set_family(desc, family && *family ? family : "Sans");
	pango_font_description_set_size(desc, (int)lround(fsize * PANGO_SCALE));
	pango_font_description_set_weight(desc, weight);
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	double tx = x;
	if (align == 1)
		tx = x + (w - (double)tw) / 2.0;
	else if (align == 2)
		tx = x + w - (double)tw;
	if (tx < x)
		tx = x;
	double ty = y + (h - (double)th) / 2.0;
	if (ty < y)
		ty = y;
	set_source_hex(cr, color, alpha);
	cairo_move_to(cr, tx, ty);
	pango_cairo_update_layout(cr, layout);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

/* Computes the taskbar strip on the primary output for the configured edge. */
static bool pin_drag_bar_rect(struct polaris_server *s, struct wlr_box *out) {
	if (!s || !out)
		return false;
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output)
		return false;
	struct wlr_box ob = server_output_box(s, po->wlr_output);
	if (ob.width <= 0 || ob.height <= 0)
		return false;
	int bh = server_bar_height_px(s);
	if (bh <= 0)
		return false;
	if (bh > ob.height)
		bh = ob.height;
	const char *pos = s->config.bar_position;
	if (strcmp(pos, "top") == 0) {
		*out = (struct wlr_box){ ob.x, ob.y, ob.width, bh };
	} else if (strcmp(pos, "left") == 0) {
		*out = (struct wlr_box){ ob.x, ob.y, bh, ob.height };
	} else if (strcmp(pos, "right") == 0) {
		*out = (struct wlr_box){ ob.x + ob.width - bh, ob.y, bh, ob.height };
	} else {
		*out = (struct wlr_box){ ob.x, ob.y + ob.height - bh, ob.width, bh };
	}
	return out->width > 0 && out->height > 0;
}

static bool point_in_box(const struct wlr_box *b, double x, double y) {
	return b && x >= b->x && x < b->x + b->width &&
		y >= b->y && y < b->y + b->height;
}

/* Loads the XDG desktop list at most once per drag (kept until cancel/release)
 * so the ghost-name lookup and the drop both share one scan. */
static struct desktop_list *pin_drag_desktop_cache(struct pin_drag *d) {
	if (!d)
		return NULL;
	if (!d->app_cache_loaded) {
		d->app_cache = calloc(1, sizeof(*d->app_cache));
		if (d->app_cache)
			desktop_list_load(d->app_cache);
		d->app_cache_loaded = true;
	}
	return d->app_cache;
}

static void pin_drag_desktop_cache_clear(struct pin_drag *d) {
	if (!d)
		return;
	if (d->app_cache) {
		desktop_list_free(d->app_cache);
		free(d->app_cache);
		d->app_cache = NULL;
	}
	d->app_cache_loaded = false;
}

static void pin_drag_resolve_name(struct pin_drag *d) {
	if (d->app_name[0])
		return;
	struct desktop_list *list = pin_drag_desktop_cache(d);
	struct desktop_entry *e = list ? desktop_list_find(list, d->app_id) : NULL;
	if (e && e->name && *e->name) {
		snprintf(d->app_name, sizeof(d->app_name), "%s", e->name);
	} else {
		char buf[PIN_DRAG_MSG_LEN];
		snprintf(buf, sizeof(buf), "%s", d->app_id);
		char *dot = strrchr(buf, '.');
		if (dot && strcmp(dot, ".desktop") == 0)
			*dot = 0;
		snprintf(d->app_name, sizeof(d->app_name), "%.*s",
			(int)sizeof(d->app_name) - 1, buf);
	}
}

/* Renders the pill that follows the cursor. Returns true when the buffer was
 * attached; ghost_w/ghost_h are set to the layout size. */
static bool pin_drag_render_ghost(struct polaris_server *s) {
	struct pin_drag *d = &s->pindrag;
	if (!s->layer_overlay || !d->ghost)
		return false;
	double sc = ui_scale(s);
	char family[64];
	double base = 10.0;
	parse_font(s->config.font, family, sizeof(family), &base);
	double title_size = base * sc;
	double hint_size = base * 0.82 * sc;
	const char *hint = d->over_bar ? "Release to pin" : "Drop on taskbar to pin";

	cairo_surface_t *measure = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	if (!measure || cairo_surface_status(measure) != CAIRO_STATUS_SUCCESS) {
		if (measure)
			cairo_surface_destroy(measure);
		return false;
	}
	cairo_t *mcr = cairo_create(measure);
	double tw = text_width(mcr, family, title_size, PANGO_WEIGHT_SEMIBOLD, d->app_name);
	double hw = text_width(mcr, family, hint_size, PANGO_WEIGHT_NORMAL, hint);
	if (mcr)
		cairo_destroy(mcr);
	cairo_surface_destroy(measure);

	double px = 14.0 * sc;
	double w = fmax(fmax(tw, hw) + px * 2.0, 150.0 * sc);
	double maxw = 360.0 * sc;
	if (w > maxw)
		w = maxw;
	double h = 50.0 * sc;
	int iw = (int)ceil(w);
	int ih = (int)ceil(h);
	if (iw < 1)
		iw = 1;
	if (ih < 1)
		ih = 1;
	if (iw > 1024)
		iw = 1024;
	if (ih > 256)
		ih = 256;

	struct soft_buffer *sb = soft_buffer_create(iw, ih);
	cairo_surface_t *surf = cairo_image_surface_create_for_data(sb->data,
		CAIRO_FORMAT_ARGB32, iw, ih, (int)sb->stride);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&sb->base);
		return false;
	}
	cairo_t *cr = cairo_create(surf);
	if (!cr || cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
		if (cr)
			cairo_destroy(cr);
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&sb->base);
		return false;
	}
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	double r = 10.0 * sc;
	rounded_rect(cr, 0.5 * sc, 0.5 * sc, iw - sc, ih - sc, r);
	set_source_hex(cr, s->shell_theme.bg_alt, 0.97);
	cairo_fill_preserve(cr);
	set_source_hex(cr, d->over_bar ? s->shell_theme.accent : s->shell_theme.border, 1.0);
	cairo_set_line_width(cr, (d->over_bar ? 1.8 : 1.0) * sc);
	cairo_stroke(cr);
	draw_text_line(cr, family, title_size, PANGO_WEIGHT_SEMIBOLD, s->shell_theme.fg, 1.0,
		px, 7.0 * sc, iw - px * 2.0, 20.0 * sc, 0, d->app_name);
	draw_text_line(cr, family, hint_size, PANGO_WEIGHT_NORMAL,
		d->over_bar ? s->shell_theme.accent : s->shell_theme.fg_dim, 1.0,
		px, 27.0 * sc, iw - px * 2.0, 16.0 * sc, 0, hint);
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	wlr_scene_buffer_set_buffer(d->ghost, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(d->ghost, iw, ih);
	wlr_scene_buffer_set_filter_mode(d->ghost, WLR_SCALE_FILTER_BILINEAR);
	d->ghost_w = (double)iw;
	d->ghost_h = (double)ih;
	return true;
}

static bool pin_drag_ensure_nodes(struct polaris_server *s) {
	struct pin_drag *d = &s->pindrag;
	if (!s->layer_overlay)
		return false;
	if (!d->ghost) {
		d->ghost = wlr_scene_buffer_create(s->layer_overlay, NULL);
		if (!d->ghost)
			return false;
		wlr_scene_node_set_enabled(&d->ghost->node, false);
	}
	float clear[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
	if (!d->bar_hl) {
		d->bar_hl = wlr_scene_rect_create(s->layer_overlay, 1, 1, clear);
		if (d->bar_hl)
			wlr_scene_node_set_enabled(&d->bar_hl->node, false);
	}
	for (int i = 0; i < 4; i++) {
		if (!d->bar_edge[i]) {
			d->bar_edge[i] = wlr_scene_rect_create(s->layer_overlay, 1, 1, clear);
			if (d->bar_edge[i])
				wlr_scene_node_set_enabled(&d->bar_edge[i]->node, false);
		}
	}
	return d->ghost != NULL;
}

static void pin_drag_hide(struct polaris_server *s) {
	struct pin_drag *d = &s->pindrag;
	if (d->ghost) {
		wlr_scene_node_set_enabled(&d->ghost->node, false);
		wlr_scene_buffer_set_buffer(d->ghost, NULL);
	}
	if (d->bar_hl)
		wlr_scene_node_set_enabled(&d->bar_hl->node, false);
	for (int i = 0; i < 4; i++) {
		if (d->bar_edge[i])
			wlr_scene_node_set_enabled(&d->bar_edge[i]->node, false);
	}
}

static void pin_drag_set_highlight(struct polaris_server *s, const struct wlr_box *br) {
	struct pin_drag *d = &s->pindrag;
	if (!br || !d->bar_hl)
		return;
	double sc = ui_scale(s);
	double r = 0, g = 0, b = 0, a = 1;
	ptheme_rgba(s->shell_theme.accent, &r, &g, &b, &a);
	float fill[4] = { (float)r, (float)g, (float)b, (float)(a * 0.16) };
	wlr_scene_rect_set_color(d->bar_hl, fill);
	wlr_scene_rect_set_size(d->bar_hl, br->width, br->height);
	wlr_scene_node_set_position(&d->bar_hl->node, br->x, br->y);
	wlr_scene_node_set_enabled(&d->bar_hl->node, true);

	int lw = (int)lround(2.0 * sc);
	if (lw < 1)
		lw = 1;
	float edge[4] = { (float)r, (float)g, (float)b, (float)(a * 0.9) };
	int ex[4] = { br->x, br->x, br->x, br->x + br->width - lw };
	int ey[4] = { br->y, br->y + br->height - lw, br->y, br->y };
	int ew[4] = { br->width, br->width, lw, lw };
	int eh[4] = { lw, lw, br->height, br->height };
	for (int i = 0; i < 4; i++) {
		if (!d->bar_edge[i])
			continue;
		wlr_scene_rect_set_color(d->bar_edge[i], edge);
		wlr_scene_rect_set_size(d->bar_edge[i], ew[i], eh[i]);
		wlr_scene_node_set_position(&d->bar_edge[i]->node, ex[i], ey[i]);
		wlr_scene_node_set_enabled(&d->bar_edge[i]->node, true);
		wlr_scene_node_raise_to_top(&d->bar_edge[i]->node);
	}
	wlr_scene_node_raise_to_top(&d->bar_hl->node);
}

static void pin_drag_update_nodes(struct polaris_server *s, double lx, double ly) {
	struct pin_drag *d = &s->pindrag;
	if (!pin_drag_ensure_nodes(s))
		return;
	struct wlr_box br;
	if (d->over_bar && pin_drag_bar_rect(s, &br)) {
		pin_drag_set_highlight(s, &br);
	} else {
		if (d->bar_hl)
			wlr_scene_node_set_enabled(&d->bar_hl->node, false);
		for (int i = 0; i < 4; i++) {
			if (d->bar_edge[i])
				wlr_scene_node_set_enabled(&d->bar_edge[i]->node, false);
		}
	}
	if (!d->ghost)
		return;
	double sc = ui_scale(s);
	double gx = lx + 16.0 * sc;
	double gy = ly + 16.0 * sc;
	struct polaris_output *po = server_primary_output(s);
	if (po && po->wlr_output) {
		struct wlr_box ob = server_output_box(s, po->wlr_output);
		if (ob.width > 0 && ob.height > 0) {
			if (gx + d->ghost_w > ob.x + ob.width)
				gx = lx - d->ghost_w - 12.0 * sc;
			if (gy + d->ghost_h > ob.y + ob.height)
				gy = ly - d->ghost_h - 12.0 * sc;
			if (gx < ob.x)
				gx = ob.x;
			if (gy < ob.y)
				gy = ob.y;
		}
	}
	wlr_scene_node_set_position(&d->ghost->node, (int)lround(gx), (int)lround(gy));
	wlr_scene_node_set_enabled(&d->ghost->node, true);
	wlr_scene_node_raise_to_top(&d->ghost->node);
}

void pin_drag_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->pindrag, 0, sizeof(s->pindrag));
}

void pin_drag_cancel(struct polaris_server *s) {
	if (!s)
		return;
	struct pin_drag *d = &s->pindrag;
	bool was_active = d->active;
	d->active = false;
	d->dragging = false;
	d->over_bar = false;
	d->launcher = NULL;
	d->app_id[0] = 0;
	d->app_name[0] = 0;
	d->ghost_w = 0;
	d->ghost_h = 0;
	pin_drag_desktop_cache_clear(d);
	pin_drag_hide(s);
	if (was_active && s->cursor)
		server_cursor_update(s);
}

void pin_drag_launcher_unmap(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t)
		return;
	if (s->pindrag.active && s->pindrag.launcher == t)
		pin_drag_cancel(s);
}

void pin_drag_fini(struct polaris_server *s) {
	if (!s)
		return;
	struct pin_drag *d = &s->pindrag;
	pin_drag_cancel(s);
	if (d->ghost) {
		wlr_scene_node_destroy(&d->ghost->node);
		d->ghost = NULL;
	}
	if (d->bar_hl) {
		wlr_scene_node_destroy(&d->bar_hl->node);
		d->bar_hl = NULL;
	}
	for (int i = 0; i < 4; i++) {
		if (d->bar_edge[i]) {
			wlr_scene_node_destroy(&d->bar_edge[i]->node);
			d->bar_edge[i] = NULL;
		}
	}
}

bool pin_drag_arm(struct polaris_server *s, const char *app_id) {
	if (!s || !app_id || !*app_id || strlen(app_id) >= PIN_DRAG_MSG_LEN)
		return false;
	if (!s->cursor || !s->seat)
		return false;
	if (strpbrk(app_id, " \t\r\n"))
		return false;
	struct polaris_toplevel *lt = NULL;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (t->is_launcher && t->mapped) {
			lt = t;
			break;
		}
	}
	if (!lt)
		return false;
	pin_drag_cancel(s);
	struct pin_drag *d = &s->pindrag;
	d->active = true;
	d->dragging = false;
	d->over_bar = false;
	d->launcher = lt;
	snprintf(d->app_id, sizeof(d->app_id), "%s", app_id);
	d->press_x = s->cursor->x;
	d->press_y = s->cursor->y;
	return true;
}

bool pin_drag_active(const struct polaris_server *s) {
	return s && s->pindrag.active;
}

bool pin_drag_dragging(const struct polaris_server *s) {
	return s && s->pindrag.active && s->pindrag.dragging;
}

bool pin_drag_motion(struct polaris_server *s, double lx, double ly) {
	if (!s)
		return false;
	struct pin_drag *d = &s->pindrag;
	if (!d->active)
		return false;
	if (!d->launcher || !d->launcher->mapped) {
		pin_drag_cancel(s);
		return false;
	}
	double sc = ui_scale(s);
	if (!d->dragging) {
		double thresh = PIN_DRAG_THRESHOLD * sc;
		double dx = lx - d->press_x;
		double dy = ly - d->press_y;
		if (dx * dx + dy * dy < thresh * thresh)
			return false;
		d->dragging = true;
		pin_drag_resolve_name(d);
		if (!pin_drag_ensure_nodes(s)) {
			d->dragging = false;
			return false;
		}
		struct wlr_box br;
		d->over_bar = pin_drag_bar_rect(s, &br) && point_in_box(&br, lx, ly);
		if (!pin_drag_render_ghost(s)) {
			pin_drag_cancel(s);
			return false;
		}
	}
	struct wlr_box br;
	bool now_over = pin_drag_bar_rect(s, &br) && point_in_box(&br, lx, ly);
	if (now_over != d->over_bar) {
		d->over_bar = now_over;
		pin_drag_render_ghost(s);
	}
	pin_drag_update_nodes(s, lx, ly);
	return true;
}

/* Pins the dragged application if the pointer is over the taskbar. Returns true
 * when a drag (moved past the threshold) was handled; false for a plain click
 * so the caller forwards the release to the launcher. */
bool pin_drag_release(struct polaris_server *s) {
	if (!s)
		return false;
	struct pin_drag *d = &s->pindrag;
	if (!d->active)
		return false;
	if (!d->dragging) {
		pin_drag_cancel(s);
		return false;
	}
	char id[PIN_DRAG_MSG_LEN];
	snprintf(id, sizeof(id), "%s", d->app_id);
	char name[160];
	snprintf(name, sizeof(name), "%.*s", (int)sizeof(name) - 1,
		d->app_name[0] ? d->app_name : id);
	struct wlr_box br;
	bool dropped = pin_drag_bar_rect(s, &br) && s->cursor &&
		point_in_box(&br, s->cursor->x, s->cursor->y);

	char err[128] = "";
	bool ok = false;
	if (dropped) {
		struct desktop_list *list = pin_drag_desktop_cache(d);
		struct desktop_entry *e = list ? desktop_list_find(list, id) : NULL;
		char *with_suffix = NULL;
		if (!e && list) {
			with_suffix = xasprintf("%s.desktop", id);
			e = desktop_list_find(list, with_suffix);
		}
		if (!e || !e->id) {
			snprintf(err, sizeof(err), "Application not found");
		} else if (pinned_index_of(&s->pinned, e->id) >= 0) {
			ok = true; /* already pinned: drop just closes the menu */
		} else if (s->pinned.count >= 32) {
			snprintf(err, sizeof(err), "Taskbar is full");
		} else if (!pinned_add(&s->pinned, e->id)) {
			snprintf(err, sizeof(err), "Out of memory");
		} else if (!pinned_save(&s->pinned)) {
			pinned_remove(&s->pinned, e->id);
			snprintf(err, sizeof(err), "Could not save pins");
		} else {
			ok = true;
			server_notify_changed(s);
		}
		free(with_suffix);
	}
	pin_drag_cancel(s);
	if (dropped && !ok) {
		char body[200];
		snprintf(body, sizeof(body), "%.100s: %.80s",
			name, err[0] ? err : "Could not pin");
		services_notify(s, "Taskbar", body);
	}
	server_close_launcher(s);
	return true;
}
