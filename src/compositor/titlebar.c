#include "server.h"
#include "util.h"
#include "log.h"

#include <cairo/cairo.h>
#include <pango/pangocairo.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <drm_fourcc.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

/* A tiny CPU-backed buffer handed to the scene graph. wlroots uploads it through
 * the data-pointer access path, so it works with every renderer. */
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
	if (w > 8192)
		w = 8192;
	if (h > 8192)
		h = 8192;
	struct soft_buffer *sb = xcalloc(1, sizeof(*sb));
	sb->stride = (size_t)w * 4;
	sb->data = xcalloc((size_t)h, sb->stride);
	sb->width = w;
	sb->height = h;
	wlr_buffer_init(&sb->base, &soft_buffer_impl, w, h);
	return sb;
}

int titlebar_button_order(const struct pconfig *c, int out[3]) {
	if (!out)
		return 0;
	int n = 0;
	const char *p = c && c->window_button_order[0] ? c->window_button_order
		: "min,max,close";
	unsigned seen = 0;
	while (*p && n < 3) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		int kind = -1;
		unsigned bit = 0;
		if (len == 3 && strncasecmp(p, "min", 3) == 0) {
			kind = TITLEBAR_BTN_MIN;
			bit = 1u;
		} else if (len == 3 && strncasecmp(p, "max", 3) == 0) {
			kind = TITLEBAR_BTN_MAX;
			bit = 2u;
		} else if (len == 5 && strncasecmp(p, "close", 5) == 0) {
			kind = TITLEBAR_BTN_CLOSE;
			bit = 4u;
		}
		if (kind >= 0 && !(seen & bit)) {
			seen |= bit;
			out[n++] = kind;
		}
		if (!comma)
			break;
		p = comma + 1;
	}
	return n;
}

int titlebar_height(struct polaris_server *s) {
	if (!s)
		return POLARIS_TITLE_BASE_H;
	double sc = s->config.ui_scale;
	if (sc < 0.5)
		sc = 0.5;
	if (sc > 3.0)
		sc = 3.0;
	int h = (int)lround(POLARIS_TITLE_BASE_H * sc);
	if (h < 14)
		h = 14;
	if (h > 72)
		h = 72;
	return h;
}

static void set_source_hex(cairo_t *cr, uint32_t color) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a);
}

static uint32_t title_hash(const struct polaris_toplevel *t, bool focused) {
	uint32_t h = 5381;
	const char *p = t->title;
	while (p && *p)
		h = ((h << 5) + h) ^ (unsigned char)*p++;
	const char *order = t->server ? t->server->config.window_button_order : "";
	while (order && *order)
		h = ((h << 5) + h) ^ (unsigned char)*order++;
	h = ((h << 5) + h) ^ (focused ? 1u : 0u);
	h = ((h << 5) + h) ^ (t->server && t->server->config.window_borders ? 3u : 0u);
	return h;
}

void titlebar_update(struct polaris_toplevel *t, int w, int h) {
	if (!t || !t->titlebar)
		return;
	if (w < 3 * h || h < 8) {
		wlr_scene_buffer_set_buffer(t->titlebar, NULL);
		t->title_w = 0;
		t->title_h = 0;
		t->title_offset = 0;
		return;
	}
	if (w > 8192)
		w = 8192;
	struct polaris_server *s = t->server;
	bool shell = t->is_settings || t->is_picker || t->is_clip || t->is_launcher ||
		t->is_panel || t->is_bar || t->fx_glass;
	const struct ptheme *th = shell ? &s->shell_theme : &s->theme;
	bool focused = (s->focused == t);
	uint32_t hash = title_hash(t, focused);
	if (t->title_w == w && t->title_h == h && t->title_hash == hash && !t->title_dirty) {
		t->title_offset = h;
		return;
	}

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
		/* Background. */
		set_source_hex(cr, focused ? th->bg_alt : th->bg);
		cairo_rectangle(cr, 0, 0, w, h);
		cairo_fill(cr);
		/* Left accent bar when focused. */
		if (focused) {
			set_source_hex(cr, th->accent);
			cairo_rectangle(cr, 0, 0, 3.0, h);
			cairo_fill(cr);
		}
		/* Separator line at the bottom. */
		set_source_hex(cr, th->border);
		cairo_rectangle(cr, 0, h - 1.0, w, 1.0);
		cairo_fill(cr);

		int order[3];
		int nbtn = titlebar_button_order(&s->config, order);

		/* Title text. */
		const char *label = t->title[0] ? t->title : wm_toplevel_app_id(t);
		if (!label || !*label)
			label = "Window";
		char family[128];
		double fsize = 10.0;
		pconfig_parse_font(s->config.font, family, sizeof(family), &fsize);
		double sc = s->config.ui_scale;
		if (sc < 0.5)
			sc = 0.5;
		if (fsize < 4)
			fsize = 10;
		PangoLayout *layout = pango_cairo_create_layout(cr);
		PangoFontDescription *desc = pango_font_description_new();
		pango_font_description_set_family(desc, family);
		pango_font_description_set_size(desc, (int)(fsize * sc * PANGO_SCALE));
		pango_layout_set_font_description(layout, desc);
		pango_font_description_free(desc);
		pango_layout_set_text(layout, label, -1);
		int tw = w - nbtn * h - 14;
		if (tw < 10)
			tw = 10;
		pango_layout_set_width(layout, tw * PANGO_SCALE);
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
		pango_layout_set_single_paragraph_mode(layout, TRUE);
		int pw = 0, ph = 0;
		pango_layout_get_pixel_size(layout, &pw, &ph);
		set_source_hex(cr, focused ? th->fg : th->fg_dim);
		cairo_move_to(cr, 9.0, (h - ph) / 2.0);
		pango_cairo_show_layout(cr, layout);
		g_object_unref(layout);

		/* Buttons follow window_button_order, left to right (square, side = h). */
		double gs = h / 24.0;
		double ls = 1.5 * gs;
		if (ls < 1.0)
			ls = 1.0;
		cairo_set_line_width(cr, ls);
		cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
		for (int i = 0; i < nbtn; i++) {
			double cx = w - (nbtn - i - 0.5) * h;
			double cy = h / 2.0;
			int kind = order[i];
			set_source_hex(cr, th->fg_dim);
			if (kind == TITLEBAR_BTN_MIN) {
				cairo_move_to(cr, cx - 4.5 * gs, cy + 3.0 * gs);
				cairo_line_to(cr, cx + 4.5 * gs, cy + 3.0 * gs);
				cairo_stroke(cr);
			} else if (kind == TITLEBAR_BTN_MAX) {
				cairo_rectangle(cr, cx - 4.0 * gs, cy - 4.0 * gs, 8.0 * gs, 8.0 * gs);
				cairo_stroke(cr);
			} else {
				cairo_move_to(cr, cx - 4.0 * gs, cy - 4.0 * gs);
				cairo_line_to(cr, cx + 4.0 * gs, cy + 4.0 * gs);
				cairo_move_to(cr, cx + 4.0 * gs, cy - 4.0 * gs);
				cairo_line_to(cr, cx - 4.0 * gs, cy + 4.0 * gs);
				cairo_stroke(cr);
			}
		}
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	wlr_scene_buffer_set_buffer(t->titlebar, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(t->titlebar, w, h);
	t->title_w = w;
	t->title_h = h;
	t->title_offset = h;
	t->title_hash = hash;
	t->title_dirty = false;
}
