#include "draw.h"

#include <math.h>
#include <stdio.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>

#include "wallpaper.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

static void color_rgba(uint32_t c, double alpha, double *r, double *g, double *b, double *a) {
	ptheme_rgba(c, r, g, b, a);
	*a *= alpha;
	if (*a < 0.0)
		*a = 0.0;
	if (*a > 1.0)
		*a = 1.0;
}

static void set_source(uint32_t c, double alpha, cairo_t *cr) {
	double r, g, b, a;
	color_rgba(c, alpha, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	if (r < 0.0)
		r = 0.0;
	double lim = (w < h ? w : h) / 2.0;
	if (r > lim)
		r = lim;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -M_PI / 2.0, 0.0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0.0, M_PI / 2.0);
	cairo_arc(cr, x + r, y + h - r, r, M_PI / 2.0, M_PI);
	cairo_arc(cr, x + r, y + r, r, M_PI, 3.0 * M_PI / 2.0);
	cairo_close_path(cr);
}

/* ---- background ------------------------------------------------------- */

static void draw_stars(cairo_t *cr, int w, int h, const struct ptheme *th, double s) {
	unsigned int seed = 0x504f4c41u;
	int count = 68;
	for (int i = 0; i < count; i++) {
		seed = seed * 1664525u + 1013904223u;
		double ux = (double)((seed >> 8) & 0xffff) / 65535.0;
		seed = seed * 1664525u + 1013904223u;
		double uy = (double)((seed >> 8) & 0xffff) / 65535.0;
		seed = seed * 1664525u + 1013904223u;
		double ur = (double)((seed >> 8) & 0xff) / 255.0;
		if (uy > 0.72 || (ux > 0.26 && ux < 0.74 && uy > 0.30))
			continue;
		double x = ux * w, y = uy * h * 0.80;
		double r = (0.7 + ur * 1.1) * (s > 0.3 ? s : 0.3);
		uint32_t col = (i % 4 == 0) ? th->accent : th->fg;
		set_source(col, 0.18 + ur * 0.38, cr);
		cairo_arc(cr, x, y, r, 0.0, 2.0 * M_PI);
		cairo_fill(cr);
	}
}

static void paint_backdrop(cairo_t *cr, int w, int h, cairo_surface_t *wall,
		int wall_w, int wall_h, const struct ptheme *th, double s, bool stars) {
	/* Base colour from the active theme, then the wallpaper. */
	set_source(th->bg, 1.0, cr);
	cairo_paint(cr);
	if (wall && wall_w > 0 && wall_h > 0) {
		cairo_save(cr);
		cairo_rectangle(cr, 0, 0, w, h);
		cairo_clip(cr);
		cairo_pattern_t *pat = cairo_pattern_create_for_surface(wall);
		if (pat) {
			/* Cover: scale the image uniformly to fill the output. */
			double sc = w / (double)wall_w > h / (double)wall_h
				? w / (double)wall_w : h / (double)wall_h;
			cairo_matrix_t m;
			cairo_matrix_init(&m, 1.0 / sc, 0, 0, 1.0 / sc,
				(w - wall_w * sc) / 2.0 / sc, (h - wall_h * sc) / 2.0 / sc);
			cairo_pattern_set_matrix(pat, &m);
			cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			cairo_pattern_destroy(pat);
		}
		cairo_restore(cr);
	}
	/* Theme wash keeps text legible over any wallpaper without hiding it. */
	double r, g, b, a;
	ptheme_rgba(th->bg, &r, &g, &b, &a);
	cairo_pattern_t *lin = cairo_pattern_create_linear(0, 0, 0, h);
	cairo_pattern_add_color_stop_rgba(lin, 0.0, r, g, b, 0.50);
	cairo_pattern_add_color_stop_rgba(lin, 0.42, r, g, b, 0.30);
	cairo_pattern_add_color_stop_rgba(lin, 1.0, r, g, b, 0.68);
	cairo_set_source(cr, lin);
	cairo_paint(cr);
	cairo_pattern_destroy(lin);

	/* Soft accent glow behind the emblem. */
	ptheme_rgba(th->accent, &r, &g, &b, &a);
	cairo_pattern_t *glow = cairo_pattern_create_radial(w * 0.5, h * 0.47, 0,
		w * 0.5, h * 0.47, w * 0.32);
	cairo_pattern_add_color_stop_rgba(glow, 0.0, r, g, b, 0.15);
	cairo_pattern_add_color_stop_rgba(glow, 0.55, r, g, b, 0.05);
	cairo_pattern_add_color_stop_rgba(glow, 1.0, r, g, b, 0.0);
	cairo_set_source(cr, glow);
	cairo_paint(cr);
	cairo_pattern_destroy(glow);
	if (stars)
		draw_stars(cr, w, h, th, s);
}

static cairo_surface_t *new_surface(int w, int h) {
	if (w < 1 || h < 1)
		return NULL;
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		if (surf)
			cairo_surface_destroy(surf);
		return NULL;
	}
	return surf;
}

bool lock_bg_build(struct lock_bg *b, int w, int h, cairo_surface_t *wall,
		int wall_w, int wall_h, const struct pconfig *cfg, const struct ptheme *th) {
	if (!b || w < 1 || h < 1 || !cfg || !th)
		return false;
	memset(b, 0, sizeof(*b));
	b->w = w;
	b->h = h;
	b->bw = w / 8 > 0 ? w / 8 : 1;
	b->bh = h / 8 > 0 ? h / 8 : 1;
	b->bg = new_surface(w, h);
	b->blur = new_surface(b->bw, b->bh);
	if (!b->bg || !b->blur) {
		lock_bg_free(b);
		return false;
	}
	double ui = cfg->ui_scale;
	if (!isfinite(ui))
		ui = 1.0;
	if (ui < 0.75)
		ui = 0.75;
	if (ui > 1.25)
		ui = 1.25;
	double s = fmin(w / 1920.0, h / 1080.0) * ui;
	if (s < 0.1)
		s = 0.1;

	cairo_t *cr = cairo_create(b->bg);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		paint_backdrop(cr, w, h, wall, wall_w, wall_h, th, s, true);
	}
	cairo_destroy(cr);

	cr = cairo_create(b->blur);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_scale(cr, (double)b->bw / (double)w, (double)b->bh / (double)h);
		paint_backdrop(cr, w, h, wall, wall_w, wall_h, th, s, false);
	}
	cairo_destroy(cr);
	cairo_surface_flush(b->bg);
	cairo_surface_flush(b->blur);
	return true;
}

void lock_bg_free(struct lock_bg *b) {
	if (!b)
		return;
	if (b->bg)
		cairo_surface_destroy(b->bg);
	if (b->blur)
		cairo_surface_destroy(b->blur);
	memset(b, 0, sizeof(*b));
}

/* ---- text ------------------------------------------------------------- */

enum text_align { TA_LEFT = 0, TA_CENTER, TA_RIGHT };

/* Draws text into a logical rect. Pango handles shaping and wrapping. The
 * caller owns the font family string (from the Polaris config). */
static double draw_text(cairo_t *cr, const char *text, const char *family,
		double size, int weight, bool italic, uint32_t color, double alpha,
		double x, double y, double w, double h, enum text_align align,
		bool ellipsize, bool wrap) {
	if (!text || !*text || size <= 0.1)
		return 0.0;
	PangoLayout *layout = pango_cairo_create_layout(cr);
	if (!layout)
		return 0.0;
	PangoFontDescription *desc = pango_font_description_new();
	pango_font_description_set_family(desc, family && *family ? family : "Sans");
	pango_font_description_set_absolute_size(desc, size * PANGO_SCALE);
	pango_font_description_set_weight(desc, weight > 0 ? weight : PANGO_WEIGHT_NORMAL);
	if (italic)
		pango_font_description_set_style(desc, PANGO_STYLE_ITALIC);
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	if (w > 0) {
		pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
		pango_layout_set_alignment(layout,
			align == TA_CENTER ? PANGO_ALIGN_CENTER :
			align == TA_RIGHT ? PANGO_ALIGN_RIGHT : PANGO_ALIGN_LEFT);
	}
	if (wrap)
		pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
	else
		pango_layout_set_wrap(layout, PANGO_WRAP_CHAR);
	if (ellipsize)
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	if (h > 0 && ellipsize)
		pango_layout_set_height(layout, (int)(h * PANGO_SCALE));
	pango_layout_set_text(layout, text, -1);
	int lw = 0, lh = 0;
	pango_layout_get_pixel_size(layout, &lw, &lh);
	(void)lh;
	/* pango_cairo_show_layout colours glyphs with the current cairo source. */
	set_source(color, alpha, cr);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	double used = (double)lh;
	g_object_unref(layout);
	return used;
}

/* ---- glass cards ------------------------------------------------------ */

static void fake_backdrop(struct pglass *g, const struct lock_bg *bg) {
	memset(g, 0, sizeof(*g));
	if (!bg || !bg->blur)
		return;
	g->ok = true;
	g->surf = bg->blur;
	g->rx = 0;
	g->ry = 0;
	g->rw = bg->w;
	g->rh = bg->h;
	g->iw = bg->bw;
	g->ih = bg->bh;
}

/* Paints a rounded Polaris Shell surface for the current clip. The caller
 * sets the clip/path (typically a rounded rectangle). */
static void card_paint(cairo_t *cr, const struct lock_bg *bg,
		const struct pshell_style *style, uint32_t tint) {
	struct pglass g;
	fake_backdrop(&g, bg);
	pshell_style_fill(style, &g, cr, 0, 0, 1.0, tint, g.ok);
}

static void draw_card(cairo_t *cr, const struct lock_bg *bg,
		const struct pshell_style *style, const struct ptheme *th,
		double x, double y, double w, double h, double radius) {
	cairo_save(cr);
	rounded_rect(cr, x, y, w, h, radius);
	cairo_clip(cr);
	card_paint(cr, bg, style, th->bg);
	cairo_restore(cr);
	rounded_rect(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, radius);
	set_source(th->border, 0.55, cr);
	cairo_set_line_width(cr, 1.0);
	cairo_stroke(cr);
}

static void draw_progress(cairo_t *cr, double x, double y, double w, double h,
		double pct, uint32_t track, uint32_t fill) {
	if (pct < 0.0)
		pct = 0.0;
	if (pct > 100.0)
		pct = 100.0;
	rounded_rect(cr, x, y, w, h, h / 2.0);
	set_source(track, 0.18, cr);
	cairo_fill(cr);
	if (pct > 0.01) {
		double fw = w * pct / 100.0;
		if (fw < h)
			fw = h;
		if (fw > w)
			fw = w;
		rounded_rect(cr, x, y, fw, h, h / 2.0);
		set_source(fill, 0.95, cr);
		cairo_fill(cr);
	}
}

/* ---- icons ------------------------------------------------------------ */

static void draw_power_icon(cairo_t *cr, double cx, double cy, double s, uint32_t col) {
	cairo_save(cr);
	set_source(col, 1.0, cr);
	cairo_set_line_width(cr, 2.2 * s);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	double r = 10.0 * s;
	cairo_arc(cr, cx, cy + 1.0 * s, r, -M_PI / 2.0 + 0.62, -M_PI / 2.0 - 0.62 + 2.0 * M_PI);
	cairo_stroke(cr);
	cairo_move_to(cr, cx, cy - 12.0 * s);
	cairo_line_to(cr, cx, cy - 1.0 * s);
	cairo_stroke(cr);
	cairo_restore(cr);
}

static void draw_lock_icon(cairo_t *cr, double cx, double cy, double s, uint32_t col) {
	cairo_save(cr);
	set_source(col, 0.95, cr);
	cairo_set_line_width(cr, 2.0 * s);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_arc(cr, cx, cy - 2.0 * s, 5.5 * s, M_PI, 2.0 * M_PI);
	cairo_stroke(cr);
	rounded_rect(cr, cx - 8.5 * s, cy - 2.0 * s, 17.0 * s, 13.0 * s, 3.0 * s);
	cairo_fill(cr);
	cairo_set_source_rgba(cr, 0, 0, 0, 0.55);
	cairo_arc(cr, cx, cy + 3.5 * s, 1.8 * s, 0.0, 2.0 * M_PI);
	cairo_fill(cr);
	cairo_restore(cr);
}

static void draw_star(cairo_t *cr, double cx, double cy, double outer, double inner,
		int points, uint32_t col, double alpha) {
	cairo_new_sub_path(cr);
	for (int i = 0; i < points * 2; i++) {
		double a = -M_PI / 2.0 + (double)i * M_PI / (double)points;
		double r = (i % 2 == 0) ? outer : inner;
		double x = cx + cos(a) * r, y = cy + sin(a) * r;
		if (i == 0)
			cairo_move_to(cr, x, y);
		else
			cairo_line_to(cr, x, y);
	}
	cairo_close_path(cr);
	set_source(col, alpha, cr);
	cairo_fill(cr);
}

static void draw_seal(cairo_t *cr, const struct lock_layout *l, const struct lock_view *v) {
	double cx = l->seal_x, cy = l->seal_y, r = l->seal_r, s = l->s;
	const struct ptheme *th = v->theme;
	double r_, g_, b_, a_;
	ptheme_rgba(th->accent, &r_, &g_, &b_, &a_);
	cairo_pattern_t *glow = cairo_pattern_create_radial(cx, cy, r * 0.2, cx, cy, r * 2.5);
	cairo_pattern_add_color_stop_rgba(glow, 0.0, r_, g_, b_, 0.30);
	cairo_pattern_add_color_stop_rgba(glow, 0.55, r_, g_, b_, 0.09);
	cairo_pattern_add_color_stop_rgba(glow, 1.0, r_, g_, b_, 0.0);
	cairo_set_source(cr, glow);
	cairo_arc(cr, cx, cy, r * 2.5, 0.0, 2.0 * M_PI);
	cairo_fill(cr);
	cairo_pattern_destroy(glow);

	double pulse = v->phase == LOCK_PHASE_REVEAL ? 1.0 - v->reveal : 0.0;
	/* Orbit rings. */
	set_source(th->fg, 0.20, cr);
	cairo_set_line_width(cr, 1.1 * s);
	cairo_arc(cr, cx, cy, r, 0.0, 2.0 * M_PI);
	cairo_stroke(cr);
	set_source(th->accent, 0.55 + 0.35 * pulse, cr);
	cairo_set_line_width(cr, 1.8 * s);
	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_rotate(cr, -0.55);
	cairo_scale(cr, 1.0, 0.46);
	cairo_arc(cr, 0, 0, r * 0.96, 0.0, 2.0 * M_PI);
	cairo_restore(cr);
	cairo_stroke(cr);
	set_source(th->fg, 0.16, cr);
	cairo_set_line_width(cr, 1.1 * s);
	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_rotate(cr, 0.55);
	cairo_scale(cr, 1.0, 0.46);
	cairo_arc(cr, 0, 0, r * 0.96, 0.0, 2.0 * M_PI);
	cairo_restore(cr);
	cairo_stroke(cr);

	/* Small orbit markers. */
	for (int i = 0; i < 4; i++) {
		double ang = -0.55 + (double)i * M_PI / 2.0 + (i % 2 ? 0.3 : 0.0);
		double px = cx + cos(ang) * r * 0.96;
		double py = cy + sin(ang) * r * 0.96 * 0.46;
		set_source(i == 0 ? th->accent : th->fg, i == 0 ? 0.95 : 0.55, cr);
		cairo_arc(cr, px, py, (i == 0 ? 3.4 : 2.0) * s, 0.0, 2.0 * M_PI);
		cairo_fill(cr);
	}

	/* Constellation reveals progressively around the emblem. */
	static const double pts[7][2] = {
		{-1.62, -0.55}, {-1.05, -1.18}, {-0.28, -1.02}, {0.48, -1.42},
		{1.22, -0.92}, {0.90, -0.20}, {1.72, 0.26},
	};
	double p = v->phase == LOCK_PHASE_SEAL ? 0.28 :
		v->phase == LOCK_PHASE_REVEAL ? v->reveal : 1.0;
	for (int i = 0; i < 7; i++) {
		double thresh = (double)i / 6.0;
		if (p + 0.0001 < thresh)
			continue;
		double px = cx + pts[i][0] * r, py = cy + pts[i][1] * r;
		if (i > 0) {
			double prev_thresh = (double)i / 6.0;
			if (p + 0.0001 >= prev_thresh) {
				double ox = cx + pts[i - 1][0] * r, oy = cy + pts[i - 1][1] * r;
				set_source(th->accent, 0.32, cr);
				cairo_set_line_width(cr, 1.0 * s);
				cairo_move_to(cr, ox, oy);
				cairo_line_to(cr, px, py);
				cairo_stroke(cr);
			}
		}
		double local = (p - thresh) / 0.16;
		if (local > 1.0)
			local = 1.0;
		if (local < 0.0)
			local = 0.0;
		double rr = (2.0 + 1.4 * (i % 3 == 0 ? 1.4 : 0.0)) * s;
		set_source(i % 3 == 0 ? th->accent : th->fg, 0.45 + 0.45 * local, cr);
		cairo_arc(cr, px, py, rr * (0.6 + 0.4 * local), 0.0, 2.0 * M_PI);
		cairo_fill(cr);
	}

	/* Eight-point Polaris star. */
	double star_scale = 1.0 + 0.05 * pulse;
	draw_star(cr, cx, cy, 30.0 * s * star_scale, 11.0 * s * star_scale, 8,
		th->accent, 0.96);
	draw_star(cr, cx, cy, 14.0 * s, 5.0 * s, 4, th->fg, 0.92);
	set_source(th->fg, 0.82, cr);
	cairo_arc(cr, cx, cy, 2.4 * s, 0.0, 2.0 * M_PI);
	cairo_fill(cr);
}

/* ---- monitor card ----------------------------------------------------- */

static void draw_monitor_card(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	struct lock_rect c = l->monitor;
	draw_card(cr, bg, &v->card_style, th, c.x, c.y, c.w, c.h, 22.0 * s);
	double x = c.x + 22.0 * s;
	double w = c.w - 44.0 * s;
	double top = c.y;
	draw_text(cr, "SYSTEM", fam, 12.0 * s, 600, false, th->fg_dim, 0.9,
		x, top + 16.0 * s, w, 18.0 * s, TA_LEFT, false, false);

	const struct lock_stats *st = v->stats;
	if (!st)
		return;
	/* CPU sparkline. */
	double sx = x, sy = top + 46.0 * s, sw = w, sh = 56.0 * s;
	cairo_save(cr);
	rounded_rect(cr, sx, sy, sw, sh, 8.0 * s);
	cairo_clip(cr);
	set_source(th->fg, 0.05, cr);
	cairo_paint(cr);
	set_source(th->fg, 0.10, cr);
	cairo_set_line_width(cr, 1.0);
	for (int g = 1; g <= 2; g++) {
		double gy = sy + sh * (double)g / 3.0;
		cairo_move_to(cr, sx, gy);
		cairo_line_to(cr, sx + sw, gy);
		cairo_stroke(cr);
	}
	int n = st->hist_len;
	if (n > LOCK_STATS_HIST)
		n = LOCK_STATS_HIST;
	if (n >= 1) {
		double step = sw / (double)(n > 1 ? n - 1 : 1);
		if (n == 1) {
			double py = sy + sh - (sh * 0.8 * st->cpu_hist[0] / 100.0) - sh * 0.1;
			set_source(th->accent, 0.95, cr);
			cairo_arc(cr, sx + 6.0 * s, py, 3.0 * s, 0.0, 2.0 * M_PI);
			cairo_fill(cr);
		} else {
			/* Soft area under the curve. */
			cairo_new_path(cr);
			cairo_move_to(cr, sx, sy + sh);
			for (int i = 0; i < n; i++) {
				double px = sx + step * (double)i;
				double pct = st->cpu_hist[i];
				if (pct > 100.0) pct = 100.0;
				double py = sy + sh - (sh * 0.82 * pct / 100.0) - sh * 0.08;
				cairo_line_to(cr, px, py);
			}
			cairo_line_to(cr, sx + step * (double)(n - 1), sy + sh);
			cairo_close_path(cr);
			set_source(th->accent, 0.16, cr);
			cairo_fill(cr);
			set_source(th->accent, 0.95, cr);
			cairo_set_line_width(cr, 1.8 * s);
			cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
			for (int i = 0; i < n; i++) {
				double px = sx + step * (double)i;
				double pct = st->cpu_hist[i];
				if (pct > 100.0) pct = 100.0;
				double py = sy + sh - (sh * 0.82 * pct / 100.0) - sh * 0.08;
				if (i == 0)
					cairo_move_to(cr, px, py);
				else
					cairo_line_to(cr, px, py);
			}
			cairo_stroke(cr);
		}
	}
	cairo_restore(cr);

	double rows[3] = { st->cpu, st->mem, st->disk };
	const char *labels[3] = { "CPU", "Memory", "Disk" };
	for (int i = 0; i < 3; i++) {
		double ry = top + (118.0 + i * 34.0) * s;
		char val[24];
		snprintf(val, sizeof(val), "%d%%", (int)lround(rows[i]));
		draw_text(cr, labels[i], fam, 14.0 * s, 500, false, th->fg, 0.94,
			x, ry, w * 0.6, 18.0 * s, TA_LEFT, false, false);
		draw_text(cr, val, fam, 13.0 * s, 500, false, th->fg_dim, 1.0,
			x + w * 0.6, ry, w * 0.4, 18.0 * s, TA_RIGHT, false, false);
		draw_progress(cr, x, ry + 19.0 * s, w, 5.0 * s, rows[i],
			th->fg, i == 0 ? th->accent : th->fg);
	}
	/* Network rates. */
	double ny = top + 230.0 * s;
	if (st->net_available) {
		char rxbuf[40], txbuf[40];
		snprintf(rxbuf, sizeof(rxbuf), "\xE2\x86\x93 %s", st->rx_rate);
		snprintf(txbuf, sizeof(txbuf), "\xE2\x86\x91 %s", st->tx_rate);
		draw_text(cr, rxbuf, fam, 12.0 * s, 500, false, th->fg_dim, 1.0,
			x, ny, w * 0.52, 18.0 * s, TA_LEFT, true, false);
		draw_text(cr, txbuf, fam, 12.0 * s, 500, false, th->fg_dim, 1.0,
			x + w * 0.48, ny, w * 0.52, 18.0 * s, TA_RIGHT, true, false);
	} else {
		draw_text(cr, "No network data", fam, 12.0 * s, 500, false,
			th->fg_dim, 0.8, x, ny, w, 18.0 * s, TA_LEFT, false, false);
	}
}

/* ---- session card ----------------------------------------------------- */

static void draw_power_button(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (!v->show_power)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	struct lock_rect b = l->power_btn;
	double rad = 16.0 * s;
	cairo_save(cr);
	rounded_rect(cr, b.x, b.y, b.w, b.h, rad);
	cairo_clip(cr);
	if (v->power_hover || v->popup == LOCK_POPUP_MENU) {
		set_source(th->accent, 0.88, cr);
		cairo_paint(cr);
	} else {
		card_paint(cr, bg, &v->card_style, th->bg);
	}
	cairo_restore(cr);
	rounded_rect(cr, b.x + 0.5, b.y + 0.5, b.w - 1.0, b.h - 1.0, rad);
	set_source(th->border, 0.65, cr);
	cairo_set_line_width(cr, 1.0);
	cairo_stroke(cr);
	draw_power_icon(cr, b.x + b.w / 2.0, b.y + b.h / 2.0, s,
		(v->power_hover || v->popup == LOCK_POPUP_MENU) ? th->bg : th->fg);
}

static void draw_session_card(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	struct lock_rect c = l->session;
	draw_card(cr, bg, &v->card_style, th, c.x, c.y, c.w, c.h, 22.0 * s);
	double x = c.x + 22.0 * s;
	double w = c.w - 44.0 * s;
	double top = c.y;
	draw_text(cr, "SESSION", fam, 12.0 * s, 600, false, th->fg_dim, 0.9,
		x, top + 16.0 * s, w, 18.0 * s, TA_LEFT, false, false);
	char who[160];
	snprintf(who, sizeof(who), "%s@%s", v->user && *v->user ? v->user : "user",
		v->host && *v->host ? v->host : "polaris");
	draw_text(cr, who, fam, 18.0 * s, 700, false, th->fg, 0.97,
		x, top + 42.0 * s, w, 26.0 * s, TA_LEFT, true, false);

	char up[48];
	if (v->stats)
		lock_format_uptime(v->stats->uptime, up, sizeof(up));
	else
		snprintf(up, sizeof(up), "-");
	draw_text(cr, "Uptime", fam, 12.0 * s, 500, false, th->fg_dim, 0.9,
		x, top + 82.0 * s, w * 0.5, 16.0 * s, TA_LEFT, false, false);
	draw_text(cr, up, fam, 15.0 * s, 600, false, th->fg, 0.95,
		x, top + 100.0 * s, w, 20.0 * s, TA_LEFT, true, false);

	char power[64];
	if (v->stats && v->stats->has_battery) {
		snprintf(power, sizeof(power), "%d%% \xC2\xB7 %s", v->stats->battery_pct,
			v->stats->charging ? "Charging" : (v->stats->ac ? "Plugged in" : "On battery"));
	} else if (v->stats && v->stats->ac) {
		snprintf(power, sizeof(power), "AC power");
	} else {
		snprintf(power, sizeof(power), "AC power");
	}
	draw_text(cr, "Power", fam, 12.0 * s, 500, false, th->fg_dim, 0.9,
		x, top + 134.0 * s, w * 0.5, 16.0 * s, TA_LEFT, false, false);
	draw_text(cr, power, fam, 15.0 * s, 600, false, th->fg, 0.95,
		x, top + 152.0 * s, w - 46.0 * s, 20.0 * s, TA_LEFT, true, false);

	/* Separator and shell attribution. */
	set_source(th->border, 0.45, cr);
	cairo_set_line_width(cr, 1.0);
	cairo_move_to(cr, x, top + 190.0 * s);
	cairo_line_to(cr, x + w, top + 190.0 * s);
	cairo_stroke(cr);
	draw_text(cr, "Polaris Shell", fam, 13.0 * s, 600, false, th->fg, 0.9,
		x, top + 202.0 * s, w - 44.0 * s, 18.0 * s, TA_LEFT, true, false);
	draw_text(cr, "Locked with PAM", fam, 12.0 * s, 500, false, th->fg_dim, 0.9,
		x, top + 224.0 * s, w - 44.0 * s, 18.0 * s, TA_LEFT, true, false);
}

/* ---- password prompt -------------------------------------------------- */

static void draw_prompt(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (v->phase == LOCK_PHASE_SEAL)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	double alpha = 1.0;
	if (v->phase == LOCK_PHASE_REVEAL)
		alpha = 0.10 + 0.90 * v->reveal;
	struct lock_rect p = l->prompt;
	cairo_push_group(cr);
	draw_card(cr, bg, &v->card_style, th, p.x, p.y, p.w, p.h, 24.0 * s);
	double cy = p.y + p.h / 2.0;
	draw_lock_icon(cr, p.x + 34.0 * s, cy, s, th->accent);
	double tx = p.x + 58.0 * s;
	double tw = p.w - 80.0 * s;
	if (v->phase == LOCK_PHASE_CHECKING) {
		draw_text(cr, v->status && *v->status ? v->status : "Checking\xE2\x80\xA6",
			fam, 18.0 * s, 500, false, th->fg, 0.92,
			tx, cy - 13.0 * s, tw, 26.0 * s, TA_LEFT, true, false);
	} else if (v->pass_chars <= 0) {
		draw_text(cr, "Enter password", fam, 18.0 * s, 500, false,
			th->fg_dim, 0.85, tx, cy - 13.0 * s, tw, 26.0 * s, TA_LEFT, true, false);
	} else {
		/* Draw dots rather than characters, so nothing leaks visually. */
		int dots = v->pass_chars;
		int shown = dots > 24 ? 24 : dots;
		double dx = tx + 4.0 * s;
		double r = 4.6 * s;
		double gap = 15.0 * s;
		if (shown * gap > tw - 20.0 * s) {
			gap = (tw - 20.0 * s) / (double)shown;
			if (gap < 8.0 * s)
				gap = 8.0 * s;
		}
		set_source(th->fg, 0.96, cr);
		for (int i = 0; i < shown; i++) {
			cairo_arc(cr, dx + gap * i, cy, r, 0.0, 2.0 * M_PI);
			cairo_fill(cr);
		}
		if (dots > 24)
			draw_text(cr, "+", fam, 18.0 * s, 600, false, th->fg_dim, 0.9,
				dx + gap * shown, cy - 13.0 * s, 24.0 * s, 26.0 * s, TA_LEFT, false, false);
	}
	cairo_pop_group_to_source(cr);
	cairo_paint_with_alpha(cr, alpha);

	/* Hint or error under the card. */
	const char *line = (v->error && *v->error) ? v->error :
		"Enter to unlock  \xC2\xB7  Esc to clear";
	uint32_t col = (v->error && *v->error) ? th->urgent : th->fg_dim;
	draw_text(cr, line, fam, 14.0 * s, 500, false, col,
		(v->error && *v->error) ? 0.98 : 0.82,
		p.x, l->hint_y, p.w, 24.0 * s, TA_CENTER, true, false);
}

/* ---- power menu and confirmation -------------------------------------- */

static void draw_power_menu(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (v->popup != LOCK_POPUP_MENU || !v->show_power)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	struct lock_rect m = l->menu;
	draw_card(cr, bg, &v->menu_style, th, m.x, m.y, m.w, m.h, 16.0 * s);
	for (int i = 0; i < LOCK_MENU_ITEMS; i++) {
		struct lock_rect it = l->menu_items[i];
		bool hot = v->hover_item == i;
		if (hot) {
			rounded_rect(cr, it.x + 6.0 * s, it.y + 4.0 * s, it.w - 12.0 * s,
				it.h - 8.0 * s, 10.0 * s);
			set_source(th->accent, 0.24, cr);
			cairo_fill(cr);
		}
		uint32_t dot = i == 2 ? th->urgent : (i == 3 ? th->fg_dim : th->accent);
		set_source(dot, hot ? 1.0 : 0.85, cr);
		cairo_arc(cr, it.x + 24.0 * s, it.y + it.h / 2.0, 3.2 * s, 0.0, 2.0 * M_PI);
		cairo_fill(cr);
		draw_text(cr, lock_power_labels[i], fam, 15.0 * s, hot ? 700 : 500, false,
			th->fg, hot ? 1.0 : 0.92, it.x + 40.0 * s, it.y + (it.h - 20.0 * s) / 2.0,
			it.w - 52.0 * s, 20.0 * s, TA_LEFT, true, false);
	}
}

static void draw_confirm(cairo_t *cr, int w, int h, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (v->popup != LOCK_POPUP_CONFIRM)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.46);
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_fill(cr);

	int act = v->pending_action;
	if (act < 0 || act >= LOCK_MENU_ITEMS)
		act = 0;
	static const char *const titles[LOCK_MENU_ITEMS] = {
		"Suspend", "Restart", "Power off", "Log out"
	};
	static const char *const bodies[LOCK_MENU_ITEMS] = {
		"Suspend the session? Press a key or the power button to wake the computer.",
		"Restart the computer? All open applications will close and unsaved work may be lost.",
		"Power off the computer? All open applications will close and unsaved work may be lost.",
		"Log out of this session? Open applications will close.",
	};
	struct lock_rect c = l->confirm;
	draw_card(cr, bg, &v->confirm_style, th, c.x, c.y, c.w, c.h, 20.0 * s);
	double x = c.x + 28.0 * s, ww = c.w - 56.0 * s;
	draw_text(cr, titles[act], fam, 24.0 * s, 700, false, th->fg, 1.0,
		x, c.y + 24.0 * s, ww, 34.0 * s, TA_LEFT, true, false);
	draw_text(cr, bodies[act], fam, 15.0 * s, 400, false, th->fg_dim, 0.98,
		x, c.y + 70.0 * s, ww, 64.0 * s, TA_LEFT, false, true);

	/* Cancel button: outline. */
	struct lock_rect cn = l->confirm_cancel;
	bool cn_hot = v->hover_confirm == 1;
	rounded_rect(cr, cn.x, cn.y, cn.w, cn.h, 10.0 * s);
	if (cn_hot) {
		set_source(th->fg, 0.12, cr);
		cairo_fill_preserve(cr);
	}
	set_source(th->border, 0.85, cr);
	cairo_set_line_width(cr, 1.2 * s);
	cairo_stroke(cr);
	draw_text(cr, "Cancel", fam, 14.0 * s, 600, false, th->fg, 0.95,
		cn.x, cn.y + (cn.h - 19.0 * s) / 2.0, cn.w, 19.0 * s, TA_CENTER, true, false);

	/* Confirm button: accent. */
	struct lock_rect ok = l->confirm_ok;
	bool ok_hot = v->hover_confirm == 2;
	rounded_rect(cr, ok.x, ok.y, ok.w, ok.h, 10.0 * s);
	set_source(th->accent, ok_hot ? 1.0 : 0.90, cr);
	cairo_fill(cr);
	draw_text(cr, lock_power_labels[act], fam, 14.0 * s, 700, false, th->bg, 1.0,
		ok.x, ok.y + (ok.h - 19.0 * s) / 2.0, ok.w, 19.0 * s, TA_CENTER, true, false);
}

/* ---- top-level -------------------------------------------------------- */

void lock_draw_screen(cairo_t *cr, int w, int h, const struct lock_bg *bg,
		const struct lock_view *v) {
	if (!cr || !v || !v->cfg || !v->theme || w < 1 || h < 1)
		return;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, v->cfg->ui_scale, &l);
	double s = l.s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;

	/* Cached background, or a live theme fallback if it is missing. */
	if (bg && bg->bg && bg->w == w && bg->h == h) {
		cairo_save(cr);
		cairo_set_source_surface(cr, bg->bg, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	} else {
		set_source(th->bg, 1.0, cr);
		cairo_paint(cr);
	}

	/* Clock and date. The date sits below the clock's cap height rather
	 * than its line box, so it can never collide with the digits. */
	draw_text(cr, v->clock, fam, 98.0 * s, 300, false, th->fg, 0.97,
		l.clock_x - 360.0 * s, l.clock_y, 720.0 * s, l.clock_h, TA_CENTER, false, false);
	draw_text(cr, v->date, fam, 22.0 * s, 500, false, th->fg, 0.92,
		l.clock_x - 420.0 * s, l.date_y, 840.0 * s, 30.0 * s, TA_CENTER, true, false);

	/* Quote: two lines at most, ellipsized if the user's quote is long. It
	 * must stay above the constellation around the seal. */
	double qy = l.quote_y;
	double seal_top = l.seal_y - l.seal_r * 1.42 - 10.0 * s;
	double qavail = seal_top - qy;
	if (qavail < 30.0 * s)
		qavail = 30.0 * s;
	if (qavail > 66.0 * s)
		qavail = 66.0 * s;
	draw_text(cr, v->quote, fam, 19.0 * s, 400, true, th->fg, 0.82,
		l.quote_x, qy, l.quote_w, qavail, TA_CENTER, true, true);

	draw_seal(cr, &l, v);

	if (l.side && v->show_monitor)
		draw_monitor_card(cr, &l, v, bg);
	if (l.side && v->show_session)
		draw_session_card(cr, &l, v, bg);
	draw_power_button(cr, &l, v, bg);
	draw_prompt(cr, &l, v, bg);
	draw_power_menu(cr, &l, v, bg);
	draw_confirm(cr, w, h, &l, v, bg);
}
