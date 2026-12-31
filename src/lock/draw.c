#include "draw.h"

#include <errno.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <math.h>
#include <stdio.h>
#include <sys/stat.h>
#include <unistd.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "log.h"
#include "wallpaper.h"
#include "wallpaper_pix.h"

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
		int wall_w, int wall_h, int fit, const struct ptheme *th, double s,
		bool stars) {
	/* Base colour from the active theme, then the wallpaper. */
	set_source(th->bg, 1.0, cr);
	cairo_paint(cr);
	if (wall && wall_w > 0 && wall_h > 0)
		pwall_draw_fit(cr, wall, wall_w, wall_h, 0, 0, w, h, fit);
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
		int wall_w, int wall_h, const struct pconfig *cfg, const struct ptheme *th,
		bool lock_fit_override) {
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
	int fit = pwall_fit_from_name(lock_fit_override ? cfg->lock_background_fit
		: cfg->wallpaper_fit);
	if (fit < 0)
		fit = PWALL_FIT_COVER;

	cairo_t *cr = cairo_create(b->bg);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		paint_backdrop(cr, w, h, wall, wall_w, wall_h, fit, th, s, true);
	}
	cairo_destroy(cr);

	cr = cairo_create(b->blur);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_scale(cr, (double)b->bw / (double)w, (double)b->bh / (double)h);
		paint_backdrop(cr, w, h, wall, wall_w, wall_h, fit, th, s, false);
	}
	cairo_destroy(cr);

	/* Optional lock-background softening: the low-resolution backdrop is a
	 * cheap blur; upscaling it bilinearly over the full background blurs the
	 * whole lock screen without extra per-pixel passes. */
	if (cfg->lock_background_blur) {
		cairo_surface_flush(b->blur);
		cr = cairo_create(b->bg);
		if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
			cairo_save(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
			cairo_scale(cr, (double)w / (double)b->bw,
				(double)h / (double)b->bh);
			cairo_set_source_surface(cr, b->blur, 0, 0);
			cairo_pattern_set_filter(cairo_get_source(cr),
				CAIRO_FILTER_BILINEAR);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		cairo_destroy(cr);
	}

	/* Optional darkening applied to both the crisp and the softened copies. */
	int dim = cfg->lock_background_dim;
	if (dim > 0) {
		if (dim > 90)
			dim = 90;
		double a = (double)dim / 100.0;
		cr = cairo_create(b->bg);
		if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
			cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, a);
			cairo_paint(cr);
		}
		cairo_destroy(cr);
		cr = cairo_create(b->blur);
		if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
			cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, a);
			cairo_paint(cr);
		}
		cairo_destroy(cr);
	}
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
/* Optional user font scale from the lock layout file. Applied centrally so
 * every text run (clock, cards, prompt) scales consistently. */
static double g_lock_font_scale = 1.0;

static double draw_text(cairo_t *cr, const char *text, const char *family,
		double size, int weight, bool italic, uint32_t color, double alpha,
		double x, double y, double w, double h, enum text_align align,
		bool ellipsize, bool wrap) {
	if (!text || !*text || size <= 0.1)
		return 0.0;
	if (g_lock_font_scale > 0.0 && g_lock_font_scale != 1.0)
		size *= g_lock_font_scale;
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

/* Soft accent halo behind the emblem. Static, so it lives in the still
 * layer and idle frames do not repaint it. */
/* While the password prompt is open (and no popup is up) the rest of the
 * lock screen is blurred and dimmed so only the input stays sharp. */
bool lock_prompt_focused(const struct lock_view *v) {
	return v && v->popup == LOCK_POPUP_NONE &&
		(v->phase == LOCK_PHASE_REVEAL || v->phase == LOCK_PHASE_INPUT ||
		 v->phase == LOCK_PHASE_CHECKING);
}

static void draw_seal_glow(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v) {
	double cx = l->seal_x, cy = l->seal_y, r = l->seal_r;
	const struct ptheme *th = v->theme;
	double r_, g_, b_, a_;
	ptheme_rgba(th->accent, &r_, &g_, &b_, &a_);
	cairo_pattern_t *glow = cairo_pattern_create_radial(cx, cy, r * 0.2, cx, cy, r * 2.5);
	if (!glow)
		return;
	cairo_pattern_add_color_stop_rgba(glow, 0.0, r_, g_, b_, 0.30);
	cairo_pattern_add_color_stop_rgba(glow, 0.55, r_, g_, b_, 0.09);
	cairo_pattern_add_color_stop_rgba(glow, 1.0, r_, g_, b_, 0.0);
	cairo_set_source(cr, glow);
	cairo_arc(cr, cx, cy, r * 2.5, 0.0, 2.0 * M_PI);
	cairo_fill(cr);
	cairo_pattern_destroy(glow);
}

/* Animated seal parts: orbit rings turn slowly, two markers drift along the
 * accent ring, the constellation sways and twinkles and the Polaris star
 * breathes. Everything stays inside the rectangle reported by
 * lock_seal_ambient_rect() so idle frames only repaint that small area. */
void lock_draw_seal_motion(cairo_t *cr, int w, int h, const struct lock_view *v) {
	(void)w; (void)h;
	if (!cr || !v || !v->cfg || !v->theme || lock_prompt_focused(v) ||
			v->popup != LOCK_POPUP_NONE)
		return;
	struct lock_layout l;
	lock_layout_compute((double)(w > 0 ? w : 1920), (double)(h > 0 ? h : 1080),
		v->cfg->ui_scale, &l);
	double cx = l.seal_x, cy = l.seal_y, r = l.seal_r, s = l.s;
	const struct ptheme *th = v->theme;
	double t = v->t;
	double pulse = v->phase == LOCK_PHASE_REVEAL ? 1.0 - v->reveal : 0.0;
	double rot_a = -0.55 + t * 0.07;
	double rot_b = 0.55 - t * 0.05;

	/* Orbit rings. */
	set_source(th->fg, 0.20, cr);
	cairo_set_line_width(cr, 1.1 * s);
	cairo_arc(cr, cx, cy, r, 0.0, 2.0 * M_PI);
	cairo_stroke(cr);
	set_source(th->accent, 0.55 + 0.35 * pulse, cr);
	cairo_set_line_width(cr, 1.8 * s);
	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_rotate(cr, rot_a);
	cairo_scale(cr, 1.0, 0.46);
	cairo_arc(cr, 0, 0, r * 0.96, 0.0, 2.0 * M_PI);
	cairo_restore(cr);
	cairo_stroke(cr);
	set_source(th->fg, 0.16, cr);
	cairo_set_line_width(cr, 1.1 * s);
	cairo_save(cr);
	cairo_translate(cr, cx, cy);
	cairo_rotate(cr, rot_b);
	cairo_scale(cr, 1.0, 0.46);
	cairo_arc(cr, 0, 0, r * 0.96, 0.0, 2.0 * M_PI);
	cairo_restore(cr);
	cairo_stroke(cr);

	/* Two markers drifting along the accent ring. */
	for (int k = 0; k < 2; k++) {
		double ang = (k == 0 ? 0.0 : M_PI) + t * 0.36;
		double ox = cos(ang) * r * 0.96, oy = sin(ang) * r * 0.96 * 0.46;
		double px = cx + ox * cos(rot_a) - oy * sin(rot_a);
		double py = cy + ox * sin(rot_a) + oy * cos(rot_a);
		double tw = 0.85 + 0.15 * sin(t * 2.1 + k * 2.4);
		set_source(k == 0 ? th->accent : th->fg, (k == 0 ? 0.95 : 0.62) * tw, cr);
		cairo_arc(cr, px, py, (k == 0 ? 3.4 : 2.2) * s, 0.0, 2.0 * M_PI);
		cairo_fill(cr);
	}

	/* Constellation: reveals progressively around the emblem, then sways
	 * and twinkles while the screen stays locked. */
	static const double pts[7][2] = {
		{-1.62, -0.55}, {-1.05, -1.18}, {-0.28, -1.02}, {0.48, -1.42},
		{1.22, -0.92}, {0.90, -0.20}, {1.72, 0.26},
	};
	double p = v->phase == LOCK_PHASE_SEAL ? 0.28 :
		v->phase == LOCK_PHASE_REVEAL ? v->reveal : 1.0;
	double sway = 0.085 * sin(t * 0.45);
	double cs = cos(sway), sn = sin(sway);
	double qx[7], qy[7];
	for (int i = 0; i < 7; i++) {
		qx[i] = cx + (pts[i][0] * cs - pts[i][1] * sn) * r;
		qy[i] = cy + (pts[i][0] * sn + pts[i][1] * cs) * r;
	}
	for (int i = 0; i < 7; i++) {
		double thresh = (double)i / 6.0;
		if (p + 0.0001 < thresh)
			continue;
		if (i > 0) {
			double la = 0.24 + 0.10 * sin(t * 0.9 + i * 1.3);
			set_source(th->accent, la, cr);
			cairo_set_line_width(cr, 1.0 * s);
			cairo_move_to(cr, qx[i - 1], qy[i - 1]);
			cairo_line_to(cr, qx[i], qy[i]);
			cairo_stroke(cr);
		}
		double local = (p - thresh) / 0.16;
		if (local > 1.0)
			local = 1.0;
		if (local < 0.0)
			local = 0.0;
		double rr = (2.0 + 1.4 * (i % 3 == 0 ? 1.4 : 0.0)) * s;
		double tw = 0.84 + 0.16 * sin(t * 1.25 + (double)i * 1.7);
		set_source(i % 3 == 0 ? th->accent : th->fg, (0.50 + 0.42 * local) * tw, cr);
		cairo_arc(cr, qx[i], qy[i], rr * (0.6 + 0.4 * local), 0.0, 2.0 * M_PI);
		cairo_fill(cr);
	}

	/* Eight-point Polaris star with a slow breath and a faster twinkle. */
	double breath = 1.0 + 0.030 * sin(t * 1.15) + 0.05 * pulse;
	double glint = 0.92 + 0.08 * sin(t * 2.3 + 0.6);
	draw_star(cr, cx, cy, 30.0 * s * breath, 11.0 * s * breath, 8,
		th->accent, 0.96 * glint);
	draw_star(cr, cx, cy, 14.0 * s * (2.0 - breath), 5.0 * s, 4, th->fg, 0.92);
	set_source(th->fg, 0.82, cr);
	cairo_arc(cr, cx, cy, 2.4 * s, 0.0, 2.0 * M_PI);
	cairo_fill(cr);
}

bool lock_seal_ambient_rect(int w, int h, double ui_scale, struct lock_rect *out) {
	if (!out || w < 1 || h < 1)
		return false;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, ui_scale, &l);
	if (l.seal_r <= 0.0 || l.s <= 0.0)
		return false;
	double x0 = l.seal_x - l.seal_r * 1.95 - 6.0 * l.s;
	double x1 = l.seal_x + l.seal_r * 1.95 + 6.0 * l.s;
	double y0 = l.seal_y - l.seal_r * 1.62 - 6.0 * l.s;
	/* Keep the bottom above the hint/chevron and the password prompt,
	 * which start a little below the orbit ring. */
	double y1 = l.seal_y + l.seal_r * 1.08 + 4.0 * l.s;
	x0 = floor(x0);
	y0 = floor(y0);
	x1 = ceil(x1);
	y1 = ceil(y1);
	if (x0 < 0.0) x0 = 0.0;
	if (y0 < 0.0) y0 = 0.0;
	if (x1 > (double)w) x1 = (double)w;
	if (y1 > (double)h) y1 = (double)h;
	if (x1 <= x0 || y1 <= y0)
		return false;
	out->x = x0;
	out->y = y0;
	out->w = x1 - x0;
	out->h = y1 - y0;
	return true;
}

/* ---- monitor card ----------------------------------------------------- */

static void draw_mini_spark(cairo_t *cr, double x, double y, double w, double h,
		const double *hist, int n, uint32_t col, double s) {
	if (n > LOCK_STATS_HIST)
		n = LOCK_STATS_HIST;
	if (n < 1)
		return;
	cairo_save(cr);
	set_source(col, 0.16, cr);
	cairo_set_line_width(cr, 1.0);
	cairo_move_to(cr, x, y + h - 0.5);
	cairo_line_to(cr, x + w, y + h - 0.5);
	cairo_stroke(cr);
	double step = n > 1 ? w / (double)(n - 1) : 0.0;
	double last_x = x, last_y = y + h * 0.5;
	for (int i = 0; i < n; i++) {
		double pct = hist[i];
		if (pct < 0.0) pct = 0.0;
		if (pct > 100.0) pct = 100.0;
		double px = x + step * (double)i;
		double py = y + h - h * 0.84 * pct / 100.0 - h * 0.08;
		if (i == 0) {
			cairo_move_to(cr, px, py);
		} else {
			cairo_line_to(cr, px, py);
		}
		last_x = px;
		last_y = py;
	}
	set_source(col, 0.92, cr);
	cairo_set_line_width(cr, 1.5 * s);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_stroke(cr);
	set_source(col, 0.95, cr);
	cairo_arc(cr, last_x, last_y, 1.9 * s, 0.0, 2.0 * M_PI);
	cairo_fill(cr);
	cairo_restore(cr);
}

static void draw_monitor_card(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	struct lock_rect c = l->monitor;
	draw_card(cr, bg, &v->card_style, th, c.x, c.y, c.w, c.h,
		v->card_radius >= 0.0 ? v->card_radius * s : 20.0 * s);
	double x = c.x + 20.0 * s;
	double w = c.w - 40.0 * s;
	double top = c.y;
	draw_text(cr, "SYSTEM", fam, 12.0 * s, 600, false, th->fg_dim, 0.9,
		x, top + 14.0 * s, w, 18.0 * s, TA_LEFT, false, false);

	const struct lock_stats *st = v->stats;
	if (!st)
		return;
	static const char *const labels[4] = { "CPU", "Memory", "Disk", "Net" };
	for (int i = 0; i < 4; i++) {
		double ry = top + (44.0 + i * 38.0) * s;
		char val[40];
		val[0] = 0;
		if (i < 3) {
			double pct = i == 0 ? st->cpu : (i == 1 ? st->mem : st->disk);
			if (pct < 0.0) pct = 0.0;
			if (pct > 100.0) pct = 100.0;
			snprintf(val, sizeof(val), "%d%%", (int)lround(pct));
		}
		draw_text(cr, labels[i], fam, 14.0 * s, 500, false, th->fg, 0.94,
			x, ry, 70.0 * s, 22.0 * s, TA_LEFT, false, false);
		if (i < 3) {
			draw_text(cr, val, fam, 14.0 * s, 600, false, th->fg, 0.96,
				x + 68.0 * s, ry, 100.0 * s, 22.0 * s, TA_LEFT, false, false);
		} else if (st->net_available) {
			char rxbuf[40];
			snprintf(rxbuf, sizeof(rxbuf), "\xE2\x86\x93 %s", st->rx_rate);
			draw_text(cr, rxbuf, fam, 13.0 * s, 600, false, th->fg, 0.94,
				x + 68.0 * s, ry, 104.0 * s, 22.0 * s, TA_LEFT, true, false);
			char txbuf[40];
			snprintf(txbuf, sizeof(txbuf), "\xE2\x86\x91 %s", st->tx_rate);
			draw_text(cr, txbuf, fam, 11.5 * s, 500, false, th->fg_dim, 0.95,
				x + w - 92.0 * s, ry + 2.0 * s, 92.0 * s, 18.0 * s,
				TA_RIGHT, true, false);
		} else {
			draw_text(cr, "no data", fam, 13.0 * s, 500, false, th->fg_dim, 0.8,
				x + 68.0 * s, ry, 100.0 * s, 22.0 * s, TA_LEFT, false, false);
		}
		if (i == 0 && st->hist_len > 0)
			draw_mini_spark(cr, x + w - 60.0 * s, ry + 2.0 * s, 60.0 * s,
				18.0 * s, st->cpu_hist, st->hist_len, th->accent, s);
	}
}

/* ---- quote card (bottom-left) ----------------------------------------- */

static void draw_quote_card(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	struct lock_rect c = l->quote_card;
	draw_card(cr, bg, &v->card_style, th, c.x, c.y, c.w, c.h,
		v->card_radius >= 0.0 ? v->card_radius * s : 18.0 * s);
	/* Decorative opening quotation mark, then up to three lines. */
	draw_text(cr, "\xE2\x80\x9C", fam, 34.0 * s, 700, false, th->accent, 0.85,
		c.x + 14.0 * s, c.y + 4.0 * s, 36.0 * s, 36.0 * s, TA_LEFT, false, false);
	double tx = c.x + 44.0 * s;
	double tw = c.w - 44.0 * s - 16.0 * s;
	draw_text(cr, v->quote, fam, 13.5 * s, 400, false, th->fg, 0.92,
		tx, c.y + 20.0 * s, tw, 66.0 * s, TA_LEFT, true, true);
	draw_text(cr, "\xE2\x80\x94 Polaris", fam, 11.5 * s, 500, false, th->fg_dim, 0.9,
		tx, c.y + c.h - 27.0 * s, tw, 16.0 * s, TA_LEFT, true, false);
}

/* ---- session card ----------------------------------------------------- */

static void draw_power_button(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (!v->show_power)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	struct lock_rect b = l->power_btn;
	double rad = 14.0 * s;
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
	draw_power_icon(cr, b.x + b.w / 2.0, b.y + b.h / 2.0, s * 0.85,
		(v->power_hover || v->popup == LOCK_POPUP_MENU) ? th->bg : th->fg);
}

static void draw_session_card(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	struct lock_rect c = l->session;
	draw_card(cr, bg, &v->card_style, th, c.x, c.y, c.w, c.h,
		v->card_radius >= 0.0 ? v->card_radius * s : 20.0 * s);
	double x = c.x + 20.0 * s;
	double w = c.w - 40.0 * s;
	double top = c.y;
	draw_text(cr, "SESSION", fam, 12.0 * s, 600, false, th->fg_dim, 0.9,
		x, top + 14.0 * s, w, 18.0 * s, TA_LEFT, false, false);
	char who[160];
	snprintf(who, sizeof(who), "%s@%s", v->user && *v->user ? v->user : "user",
		v->host && *v->host ? v->host : "polaris");
	draw_text(cr, who, fam, 17.0 * s, 700, false, th->fg, 0.97,
		x, top + 35.0 * s, w, 24.0 * s, TA_LEFT, true, false);

	/* Two compact stat columns: uptime and power source. The right column
	 * stops before the power button in the card's lower-right corner. */
	double colw = (w - 52.0 * s) / 2.0;
	char up[48];
	if (v->stats)
		lock_format_uptime(v->stats->uptime, up, sizeof(up));
	else
		snprintf(up, sizeof(up), "-");
	char power[64];
	if (v->stats && v->stats->has_battery) {
		snprintf(power, sizeof(power), "%d%% \xC2\xB7 %s", v->stats->battery_pct,
			v->stats->charging ? "Charging" : (v->stats->ac ? "Plugged in" : "On battery"));
	} else {
		snprintf(power, sizeof(power), "AC power");
	}
	draw_text(cr, "Uptime", fam, 11.5 * s, 500, false, th->fg_dim, 0.9,
		x, top + 68.0 * s, colw, 16.0 * s, TA_LEFT, false, false);
	draw_text(cr, up, fam, 14.0 * s, 600, false, th->fg, 0.95,
		x, top + 84.0 * s, colw, 20.0 * s, TA_LEFT, true, false);
	double rx = x + colw + 10.0 * s;
	draw_text(cr, "Power", fam, 11.5 * s, 500, false, th->fg_dim, 0.9,
		rx, top + 68.0 * s, colw, 16.0 * s, TA_LEFT, false, false);
	draw_text(cr, power, fam, 14.0 * s, 600, false, th->fg, 0.95,
		rx, top + 84.0 * s, colw, 20.0 * s, TA_LEFT, true, false);

	draw_text(cr, "Polaris Shell \xC2\xB7 PAM", fam, 11.5 * s, 500, false,
		th->fg_dim, 0.85, x, top + 124.0 * s, w - 46.0 * s, 16.0 * s,
		TA_LEFT, true, false);
}

/* ---- media card (optional, positioned by the lock layout file) --------- */

static void draw_media_card(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (!v->media_active)
		return;
	struct lock_rect c = l->media_card;
	if (c.w < 40.0 * l->s || c.h < 48.0 * l->s)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	draw_card(cr, bg, &v->card_style, th, c.x, c.y, c.w, c.h,
		v->card_radius >= 0.0 ? v->card_radius * s : 20.0 * s);
	double x = c.x + 16.0 * s;
	double w = c.w - 32.0 * s;
	double top = c.y;
	/* Optional square cover art sits top-right, clear of the control strip
	 * and the title/artist text. Too-narrow cards keep the full text width. */
	double tw = w;
	double art = 0.0, ax = 0.0, ay = 0.0;
	if (v->media_art) {
		art = fmin(c.h - 46.0 * s, c.w * 0.28);
		if (art < 34.0 * s || w - art - 10.0 * s < 80.0 * s)
			art = 0.0;
	}
	if (art > 0.0) {
		ax = c.x + c.w - 14.0 * s - art;
		ay = top + 12.0 * s;
		tw = ax - 8.0 * s - x;
		cairo_save(cr);
		rounded_rect(cr, ax, ay, art, art, 8.0 * s);
		cairo_clip(cr);
		double iw = cairo_image_surface_get_width(v->media_art);
		double ih = cairo_image_surface_get_height(v->media_art);
		double scale = fmax(art / iw, art / ih);
		cairo_translate(cr, ax + (art - iw * scale) / 2.0,
			ay + (art - ih * scale) / 2.0);
		cairo_scale(cr, scale, scale);
		cairo_pattern_t *pat = cairo_pattern_create_for_surface(v->media_art);
		if (pat) {
			cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			cairo_pattern_destroy(pat);
		}
		cairo_restore(cr);
		rounded_rect(cr, ax + 0.5, ay + 0.5, art - 1.0, art - 1.0, 8.0 * s);
		set_source(th->border, 0.65, cr);
		cairo_set_line_width(cr, 1.0);
		cairo_stroke(cr);
	}
	draw_text(cr, "NOW PLAYING", fam, 12.0 * s, 600, false, th->fg_dim, 0.9,
		x, top + 12.0 * s, tw, 16.0 * s, TA_LEFT, false, false);
	draw_text(cr, v->media_title[0] ? v->media_title : "Unknown title",
		fam, 16.0 * s, 700, false, th->fg, 0.97, x, top + 30.0 * s, tw,
		22.0 * s, TA_LEFT, true, false);
	if (v->media_artist[0])
		draw_text(cr, v->media_artist, fam, 12.5 * s, 500, false, th->fg_dim,
			0.95, x, top + 52.0 * s, tw, 18.0 * s, TA_LEFT, true, false);
	/* Three equal control zones along the bottom strip; the click targets
	 * are defined by lock_hit_media(). */
	double by = c.y + c.h - 30.0 * s;
	double zw = c.w / 3.0;
	uint32_t col = th->fg;
	bool playing = strcmp(v->media_status, "Playing") == 0;
	draw_text(cr, "\xE2\x97\x80", fam, 16.0 * s, 600, false, col, 0.92,
		c.x, by, zw, 22.0 * s, TA_CENTER, false, false);
	draw_text(cr, playing ? "II" : "\xE2\x96\xB6", fam,
		15.0 * s, 600, false, th->accent, 0.98, c.x + zw, by, zw,
		22.0 * s, TA_CENTER, false, false);
	draw_text(cr, "\xE2\x96\xB8", fam, 16.0 * s, 600, false, col, 0.92,
		c.x + 2.0 * zw, by, zw, 22.0 * s, TA_CENTER, false, false);
}

/* ---- user-defined cards ----------------------------------------------- */

/* Builds the text shown inside a custom card. Returns true when the card
 * should be drawn as text and stores the header/body in the buffers.
 * Image cards are handled separately in draw_custom_card(). */
static bool custom_card_text(const struct lock_view *v,
		const struct locklayout_custom_card *cc, char *head, size_t headcap,
		char *body, size_t bodycap, bool *italic, bool *big) {
	const struct lock_stats *st = v->stats;
	*italic = false;
	*big = false;
	snprintf(head, headcap, "%s", cc->title);
	body[0] = 0;
	if (strcmp(cc->type, "clock") == 0) {
		if (!head[0])
			snprintf(head, headcap, "CLOCK");
		*big = true;
		if (strcmp(cc->content, "date") == 0) {
			snprintf(body, bodycap, "%s", v->date);
		} else if (strcmp(cc->content, "both") == 0) {
			snprintf(body, bodycap, "%s\n%s", v->clock, v->date);
		} else {
			snprintf(body, bodycap, "%s", v->clock);
		}
		return true;
	}
	if (strcmp(cc->type, "stat") == 0) {
		if (!head[0])
			snprintf(head, headcap, "SYSTEM");
		if (!st) {
			snprintf(body, bodycap, "No data");
			return true;
		}
		if (strcmp(cc->content, "cpu") == 0) {
			snprintf(body, bodycap, "%d%%", (int)lround(st->cpu));
		} else if (strcmp(cc->content, "memory") == 0) {
			snprintf(body, bodycap, "%d%%", (int)lround(st->mem));
		} else if (strcmp(cc->content, "disk") == 0) {
			snprintf(body, bodycap, "%d%%", (int)lround(st->disk));
		} else if (strcmp(cc->content, "battery") == 0) {
			if (st->has_battery)
				snprintf(body, bodycap, "%d%% %s", st->battery_pct,
					st->charging ? "charging" :
					(st->ac ? "plugged in" : "on battery"));
			else
				snprintf(body, bodycap, "AC power");
		} else if (strcmp(cc->content, "uptime") == 0) {
			lock_format_uptime(st->uptime, body, bodycap);
		} else if (strcmp(cc->content, "net") == 0) {
			if (st->net_available)
				snprintf(body, bodycap, "Down %s\nUp %s", st->rx_rate,
					st->tx_rate);
			else
				snprintf(body, bodycap, "No network data");
		} else {
			snprintf(body, bodycap, "No data");
		}
		return true;
	}
	if (strcmp(cc->type, "countdown") == 0) {
		if (!head[0])
			snprintf(head, headcap, "COUNTDOWN");
		*big = true;
		time_t now = time(NULL);
		struct tm tmnow;
		if (!localtime_r(&now, &tmnow)) {
			snprintf(body, bodycap, "Unavailable");
			return true;
		}
		int Y = 0, M = 0, D = 0, h = 0, m = 0, sec = 0;
		time_t target = 0;
		bool ok = false;
		int got = sscanf(cc->content, "%d-%d-%d %d:%d:%d",
			&Y, &M, &D, &h, &m, &sec);
		if (got >= 5 && Y >= 1970 && M >= 1 && M <= 12 && D >= 1 && D <= 31) {
			struct tm t;
			memset(&t, 0, sizeof(t));
			t.tm_year = Y - 1900;
			t.tm_mon = M - 1;
			t.tm_mday = D;
			t.tm_hour = h;
			t.tm_min = m;
			t.tm_sec = got >= 6 ? sec : 0;
			t.tm_isdst = -1;
			target = mktime(&t);
			ok = target != (time_t)-1;
		} else if (sscanf(cc->content, "%d:%d:%d", &h, &m, &sec) == 3 &&
				h >= 0 && h <= 23 && m >= 0 && m <= 59 &&
				sec >= 0 && sec <= 59) {
			struct tm t = tmnow;
			t.tm_hour = h;
			t.tm_min = m;
			t.tm_sec = sec;
			t.tm_isdst = -1;
			target = mktime(&t);
			ok = target != (time_t)-1;
			if (ok && target <= now)
				target += 86400;
		}
		if (!ok) {
			snprintf(body, bodycap, "Set a target date or time");
			return true;
		}
		long long diff = (long long)(target - now);
		if (diff <= 0) {
			snprintf(body, bodycap, "Time is up");
		} else {
			long long days = diff / 86400;
			int rem = (int)(diff % 86400);
			int hh = rem / 3600, mm = (rem % 3600) / 60, ss = rem % 60;
			if (days > 0)
				snprintf(body, bodycap, "%lldd %02d:%02d:%02d", days,
					hh, mm, ss);
			else
				snprintf(body, bodycap, "%02d:%02d:%02d", hh, mm, ss);
		}
		return true;
	}
	if (strcmp(cc->type, "weather") == 0) {
		if (!head[0])
			snprintf(head, headcap, "WEATHER");
		snprintf(body, bodycap, "%s", cc->content[0] ? cc->content :
			"No weather set");
		return true;
	}
	if (strcmp(cc->type, "notifications") == 0) {
		if (!head[0])
			snprintf(head, headcap, "NOTIFICATIONS");
		if (st && st->notification_valid) {
			if (st->notification_count > 0)
				snprintf(body, bodycap, "%d unread", st->notification_count);
			else
				snprintf(body, bodycap, "All clear");
		} else {
			snprintf(body, bodycap, "Unavailable");
		}
		return true;
	}
	if (strcmp(cc->type, "quote") == 0)
		*italic = true;
	if (cc->content[0]) {
		snprintf(body, bodycap, "%s", cc->content);
	} else if (strcmp(cc->type, "quote") == 0) {
		snprintf(body, bodycap, "%s", v->quote ? v->quote : "");
	} else if (strcmp(cc->type, "notes") == 0) {
		snprintf(body, bodycap, "Double-click to write a note");
	} else {
		snprintf(body, bodycap, "Empty card");
	}
	if (!head[0]) {
		if (strcmp(cc->type, "quote") == 0)
			snprintf(head, headcap, "QUOTE");
		else if (strcmp(cc->type, "notes") == 0)
			snprintf(head, headcap, "NOTES");
		else
			snprintf(head, headcap, "NOTE");
	}
	return true;
}

/* Small decode cache for custom image cards: four slots keyed by path, mtime
 * and size. Full redraws (stats ticks, focus changes) reuse the decoded
 * surface instead of reading and scaling the file again; a changed file is
 * reloaded on the next draw. An empty slot records a failed load too, so a
 * broken path is not retried on every frame.
 *
 * GIF files whose declared canvas and frame count fit the decode budget are
 * animated with GdkPixbufAnimation. The slot's surface always holds the
 * current frame, scaled once to CUSTOM_IMG_MAX_DIM; the lock client advances
 * frames on the deadlines reported by lock_custom_anim_next() and repaints
 * only the card region. Animations that exceed the budget (or fail to load)
 * fall back to the static first frame with pwall_load_image_bounded(). */
#define CUSTOM_IMG_SLOTS 4
#define CUSTOM_IMG_MAX_DIM 640
#define CUSTOM_IMG_MAX_FILE (16u * 1024u * 1024u)
#define CUSTOM_IMG_MAX_SRC_DIM 4096
#define CUSTOM_GIF_MAX_FRAMES 512
/* Decoded frame budget: frames * canvas pixels. A 16 MiB GIF can expand to
 * far more than its file size, so the animation is refused before decoding
 * when this is exceeded. */
#define CUSTOM_GIF_MAX_PIXELS (12LL * 1000LL * 1000LL)
#define CUSTOM_GIF_MIN_DELAY 20
#define CUSTOM_GIF_MAX_DELAY 10000

struct custom_img_slot {
	bool used;
	char path[512];
	time_t mtime;
	long long size;
	cairo_surface_t *surface;
	bool animated;
	GdkPixbufAnimation *anim;
	GdkPixbufAnimationIter *iter;
	double next_frame;   /* CLOCK_MONOTONIC seconds; HUGE_VAL when stopped */
	int delay_ms;        /* clamped display time of the current frame, <0: none */
};
static struct custom_img_slot g_custom_img[CUSTOM_IMG_SLOTS];

static double custom_mono_sec(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0.0;
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

static unsigned custom_path_hash(const char *path) {
	unsigned hash = 2166136261u;
	for (const unsigned char *p = (const unsigned char *)path; *p; p++) {
		hash ^= *p;
		hash *= 16777619u;
	}
	return hash;
}

static void custom_slot_clear(struct custom_img_slot *slot) {
	if (!slot)
		return;
	if (slot->surface) {
		cairo_surface_destroy(slot->surface);
		slot->surface = NULL;
	}
	if (slot->iter) {
		g_object_unref(slot->iter);
		slot->iter = NULL;
	}
	if (slot->anim) {
		g_object_unref(slot->anim);
		slot->anim = NULL;
	}
	slot->animated = false;
	slot->next_frame = 0.0;
	slot->delay_ms = 0;
}

/* Reads a regular file up to max_file bytes into a fresh buffer. */
static unsigned char *custom_read_file(const char *path, size_t max_file,
		size_t *out_len) {
	if (!path || !*path || !out_len)
		return NULL;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return NULL;
	struct stat st;
	if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
			(unsigned long long)st.st_size > (unsigned long long)max_file) {
		close(fd);
		return NULL;
	}
	size_t n = (size_t)st.st_size;
	unsigned char *buf = malloc(n);
	if (!buf) {
		close(fd);
		return NULL;
	}
	size_t off = 0;
	while (off < n) {
		ssize_t r = read(fd, buf + off, n - off);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			free(buf);
			close(fd);
			return NULL;
		}
		if (r == 0)
			break;
		off += (size_t)r;
	}
	close(fd);
	if (off != n) {
		free(buf);
		return NULL;
	}
	*out_len = n;
	return buf;
}

/* Walks the GIF block structure to read the canvas size and count frames
 * without decoding any pixels. Returns true for a well-formed GIF87a/89a. */
static bool custom_gif_scan(const unsigned char *d, size_t n, int *w, int *h,
		int *frames) {
	if (!d || !w || !h || !frames || n < 13)
		return false;
	if (memcmp(d, "GIF87a", 6) != 0 && memcmp(d, "GIF89a", 6) != 0)
		return false;
	int cw = d[6] | (d[7] << 8);
	int ch = d[8] | (d[9] << 8);
	if (cw < 1 || ch < 1)
		return false;
	size_t p = 13;
	unsigned char packed = d[10];
	if (packed & 0x80) {
		size_t gct = 3u * (1u << ((packed & 7u) + 1u));
		if (gct > n - p)
			return false;
		p += gct;
	}
	int count = 0;
	while (p < n) {
		unsigned char b = d[p++];
		if (b == 0x3b)
			break;
		if (b == 0x21) {
			if (p >= n)
				return false;
			p++; /* extension label */
			for (;;) {
				if (p >= n)
					return false;
				size_t len = d[p++];
				if (len == 0)
					break;
				if (len > n - p)
					return false;
				p += len;
			}
		} else if (b == 0x2c) {
			if (n - p < 9)
				return false;
			unsigned char ipacked = d[p + 8];
			p += 9;
			if (ipacked & 0x80) {
				size_t lct = 3u * (1u << ((ipacked & 7u) + 1u));
				if (lct > n - p)
					return false;
				p += lct;
			}
			if (p >= n)
				return false;
			p++; /* LZW minimum code size */
			for (;;) {
				if (p >= n)
					return false;
				size_t len = d[p++];
				if (len == 0)
					break;
				if (len > n - p)
					return false;
				p += len;
			}
			if (count < 0x7fffffff)
				count++;
		} else {
			return false;
		}
	}
	if (count < 1)
		return false;
	*w = cw;
	*h = ch;
	*frames = count;
	return true;
}

/* Converts a GdkPixbuf to an ARGB32 image surface, scaling so the longest
 * side is at most max_dim. Same pixel layout conversion as the static
 * bounded loader in wallpaper_pix.c. */
static cairo_surface_t *custom_surface_from_pixbuf(GdkPixbuf *pb, int max_dim) {
	if (!pb)
		return NULL;
	int w = gdk_pixbuf_get_width(pb);
	int h = gdk_pixbuf_get_height(pb);
	if (w < 1 || h < 1 || w > CUSTOM_IMG_MAX_SRC_DIM ||
			h > CUSTOM_IMG_MAX_SRC_DIM)
		return NULL;
	GdkPixbuf *scaled = NULL;
	if (w > max_dim || h > max_dim) {
		double s = (double)max_dim / (double)(w > h ? w : h);
		int nw = (int)(w * s + 0.5);
		int nh = (int)(h * s + 0.5);
		if (nw < 1)
			nw = 1;
		if (nh < 1)
			nh = 1;
		scaled = gdk_pixbuf_scale_simple(pb, nw, nh, GDK_INTERP_BILINEAR);
		if (!scaled)
			return NULL;
		pb = scaled;
		w = nw;
		h = nh;
	}
	int nc = gdk_pixbuf_get_n_channels(pb);
	int rs = gdk_pixbuf_get_rowstride(pb);
	gboolean has_alpha = gdk_pixbuf_get_has_alpha(pb);
	const guchar *px = gdk_pixbuf_read_pixels(pb);
	if (!px || nc < 3) {
		if (scaled)
			g_object_unref(scaled);
		return NULL;
	}
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		if (scaled)
			g_object_unref(scaled);
		return NULL;
	}
	unsigned char *dst = cairo_image_surface_get_data(surf);
	int ds = cairo_image_surface_get_stride(surf);
	for (int y = 0; y < h; y++) {
		const guchar *srow = px + (size_t)y * (size_t)rs;
		unsigned char *drow = dst + (size_t)y * (size_t)ds;
		for (int x = 0; x < w; x++) {
			const guchar *sp = srow + (size_t)x * (size_t)nc;
			unsigned int a = (has_alpha && nc >= 4) ? sp[3] : 255;
			unsigned int r = sp[0], g = sp[1], b = sp[2];
			unsigned char *dp = drow + (size_t)x * 4;
			dp[0] = (unsigned char)((b * a + 127) / 255);
			dp[1] = (unsigned char)((g * a + 127) / 255);
			dp[2] = (unsigned char)((r * a + 127) / 255);
			dp[3] = (unsigned char)a;
		}
	}
	cairo_surface_mark_dirty(surf);
	if (scaled)
		g_object_unref(scaled);
	return surf;
}

static int custom_gif_delay(int d) {
	/* Browsers treat 0/1-centisecond GIF delays as 100 ms. */
	if (d <= 10)
		return 100;
	if (d < CUSTOM_GIF_MIN_DELAY)
		return CUSTOM_GIF_MIN_DELAY;
	if (d > CUSTOM_GIF_MAX_DELAY)
		return CUSTOM_GIF_MAX_DELAY;
	return d;
}

static void custom_gtime(double t, gpointer out) {
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	GTimeVal *tv = out;
	tv->tv_sec = (glong)t;
	tv->tv_usec = (glong)((t - (double)tv->tv_sec) * 1000000.0);
	G_GNUC_END_IGNORE_DEPRECATIONS
}

static bool custom_slot_load_gif(struct custom_img_slot *slot, const char *path) {
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	if (!slot || !path)
		return false;
	size_t n = 0;
	unsigned char *buf = custom_read_file(path, CUSTOM_IMG_MAX_FILE, &n);
	if (!buf)
		return false;
	int gw = 0, gh = 0, frames = 0;
	if (!custom_gif_scan(buf, n, &gw, &gh, &frames) || frames <= 1) {
		free(buf);
		return false;
	}
	if (gw > CUSTOM_IMG_MAX_SRC_DIM || gh > CUSTOM_IMG_MAX_SRC_DIM) {
		free(buf);
		LOG_WARN("lock: image card animation too large (%dx%d); using first frame",
			gw, gh);
		return false;
	}
	long long pixels = (long long)frames * (long long)gw * (long long)gh;
	if (frames > CUSTOM_GIF_MAX_FRAMES || pixels > CUSTOM_GIF_MAX_PIXELS) {
		free(buf);
		LOG_WARN("lock: image card animation over budget (%d frames, %dx%d); using first frame",
			frames, gw, gh);
		return false;
	}
	free(buf);
	GError *err = NULL;
	GdkPixbufAnimation *anim = gdk_pixbuf_animation_new_from_file(path, &err);
	if (!anim) {
		if (err)
			g_error_free(err);
		return false;
	}
	if (gdk_pixbuf_animation_is_static_image(anim)) {
		g_object_unref(anim);
		return false;
	}
	int aw = gdk_pixbuf_animation_get_width(anim);
	int ah = gdk_pixbuf_animation_get_height(anim);
	if (aw < 1 || ah < 1 || aw > CUSTOM_IMG_MAX_SRC_DIM ||
			ah > CUSTOM_IMG_MAX_SRC_DIM ||
			(long long)frames * (long long)aw * (long long)ah >
				CUSTOM_GIF_MAX_PIXELS) {
		g_object_unref(anim);
		return false;
	}
	double now = custom_mono_sec();
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	GTimeVal start;
	G_GNUC_END_IGNORE_DEPRECATIONS
	custom_gtime(now, &start);
	GdkPixbufAnimationIter *iter = NULL;
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	iter = gdk_pixbuf_animation_get_iter(anim, &start);
	G_GNUC_END_IGNORE_DEPRECATIONS
	if (!iter) {
		g_object_unref(anim);
		return false;
	}
	GdkPixbuf *first = NULL;
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	first = gdk_pixbuf_animation_iter_get_pixbuf(iter);
	G_GNUC_END_IGNORE_DEPRECATIONS
	cairo_surface_t *surf = custom_surface_from_pixbuf(first, CUSTOM_IMG_MAX_DIM);
	if (!surf) {
		g_object_unref(iter);
		g_object_unref(anim);
		return false;
	}
	int delay = 0;
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	delay = gdk_pixbuf_animation_iter_get_delay_time(iter);
	G_GNUC_END_IGNORE_DEPRECATIONS
	slot->anim = anim;
	slot->iter = iter;
	slot->surface = surf;
	slot->animated = true;
	if (delay < 0) {
		slot->delay_ms = -1;
		slot->next_frame = HUGE_VAL;
	} else {
		slot->delay_ms = custom_gif_delay(delay);
		slot->next_frame = now + (double)slot->delay_ms / 1000.0;
	}
	LOG_INFO("lock: animated image card %s (%d frames, %dx%d)", path, frames,
		gw, gh);
	G_GNUC_END_IGNORE_DEPRECATIONS
	return true;
}

static cairo_surface_t *custom_image_get(const char *path) {
	if (!path || !*path)
		return NULL;
	struct stat st;
	bool ok = stat(path, &st) == 0 && S_ISREG(st.st_mode);
	struct custom_img_slot *slot =
		&g_custom_img[custom_path_hash(path) % CUSTOM_IMG_SLOTS];
	time_t mtime = ok ? st.st_mtime : 0;
	long long size = ok ? (long long)st.st_size : 0;
	if (slot->used && strcmp(slot->path, path) == 0 &&
			slot->mtime == mtime && slot->size == size)
		return slot->surface;
	custom_slot_clear(slot);
	slot->used = true;
	snprintf(slot->path, sizeof(slot->path), "%s", path);
	slot->mtime = mtime;
	slot->size = size;
	if (!ok)
		return NULL;
	if (custom_slot_load_gif(slot, path))
		return slot->surface;
	slot->surface = pwall_load_image_bounded(path, CUSTOM_IMG_MAX_DIM,
		CUSTOM_IMG_MAX_FILE, CUSTOM_IMG_MAX_SRC_DIM);
	return slot->surface;
}

/* Cached animated slot for a card path, or NULL when the path is static /
 * not loaded yet. */
static struct custom_img_slot *custom_anim_lookup(const char *path) {
	if (!path || !*path)
		return NULL;
	struct custom_img_slot *slot =
		&g_custom_img[custom_path_hash(path) % CUSTOM_IMG_SLOTS];
	if (slot->used && slot->animated && strcmp(slot->path, path) == 0)
		return slot;
	return NULL;
}

static bool custom_slot_advance(struct custom_img_slot *slot, double now) {
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	if (!slot || !slot->animated || !slot->iter || slot->delay_ms < 0 ||
			now < slot->next_frame)
		return false;
	bool changed = false;
	int guard = 0;
	while (slot->delay_ms >= 0 && now >= slot->next_frame && guard++ < 512) {
		double due = slot->next_frame;
		double pass = due + 0.001; /* safely past the frame boundary */
		G_GNUC_BEGIN_IGNORE_DEPRECATIONS
		GTimeVal tv;
		G_GNUC_END_IGNORE_DEPRECATIONS
		custom_gtime(pass, &tv);
		gboolean moved = FALSE;
		G_GNUC_BEGIN_IGNORE_DEPRECATIONS
		moved = gdk_pixbuf_animation_iter_advance(slot->iter, &tv);
		G_GNUC_END_IGNORE_DEPRECATIONS
		int delay = 0;
		G_GNUC_BEGIN_IGNORE_DEPRECATIONS
		delay = gdk_pixbuf_animation_iter_get_delay_time(slot->iter);
		G_GNUC_END_IGNORE_DEPRECATIONS
		if (delay < 0) {
			slot->delay_ms = -1;
			slot->next_frame = HUGE_VAL;
		} else {
			slot->delay_ms = custom_gif_delay(delay);
			slot->next_frame = due + (double)slot->delay_ms / 1000.0;
		}
		if (moved)
			changed = true;
	}
	if (slot->delay_ms >= 0 && now >= slot->next_frame)
		slot->next_frame = now + (double)slot->delay_ms / 1000.0;
	if (!changed)
		return false;
	GdkPixbuf *frame = NULL;
	G_GNUC_BEGIN_IGNORE_DEPRECATIONS
	frame = gdk_pixbuf_animation_iter_get_pixbuf(slot->iter);
	G_GNUC_END_IGNORE_DEPRECATIONS
	cairo_surface_t *surf = custom_surface_from_pixbuf(frame, CUSTOM_IMG_MAX_DIM);
	if (!surf)
		return false; /* keep displaying the previous frame */
	if (slot->surface)
		cairo_surface_destroy(slot->surface);
	slot->surface = surf;
	G_GNUC_END_IGNORE_DEPRECATIONS
	return true;
}

double lock_custom_anim_next(void) {
	const struct locklayout *cfg = lock_layout_config();
	if (!cfg)
		return -1.0;
	double best = -1.0;
	int n = cfg->custom_count < LOCKLAYOUT_MAX_CUSTOM ? cfg->custom_count :
		LOCKLAYOUT_MAX_CUSTOM;
	for (int i = 0; i < n; i++) {
		const struct locklayout_custom_card *cc = &cfg->custom[i];
		if (!cc->visible || strcmp(cc->type, "image") != 0)
			continue;
		struct custom_img_slot *slot = custom_anim_lookup(cc->content);
		if (!slot || slot->delay_ms < 0 || slot->next_frame == HUGE_VAL)
			continue;
		if (best < 0.0 || slot->next_frame < best)
			best = slot->next_frame;
	}
	return best;
}

bool lock_custom_anim_tick(double now) {
	const struct locklayout *cfg = lock_layout_config();
	if (!cfg)
		return false;
	bool changed = false;
	int n = cfg->custom_count < LOCKLAYOUT_MAX_CUSTOM ? cfg->custom_count :
		LOCKLAYOUT_MAX_CUSTOM;
	for (int i = 0; i < n; i++) {
		const struct locklayout_custom_card *cc = &cfg->custom[i];
		if (!cc->visible || strcmp(cc->type, "image") != 0)
			continue;
		struct custom_img_slot *slot = custom_anim_lookup(cc->content);
		if (slot && custom_slot_advance(slot, now))
			changed = true;
	}
	return changed;
}

int lock_custom_anim_regions(int w, int h, double ui_scale,
		struct lock_rect *out, int max) {
	if (!out || max <= 0 || w < 1 || h < 1)
		return 0;
	const struct locklayout *cfg = lock_layout_config();
	if (!cfg)
		return 0;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, ui_scale, &l);
	int n = l.custom_count < cfg->custom_count ? l.custom_count :
		cfg->custom_count;
	if (n > LOCKLAYOUT_MAX_CUSTOM)
		n = LOCKLAYOUT_MAX_CUSTOM;
	int count = 0;
	for (int i = 0; i < n && count < max; i++) {
		const struct locklayout_custom_card *cc = &cfg->custom[i];
		struct lock_rect c = l.custom[i];
		if (!cc->visible || strcmp(cc->type, "image") != 0)
			continue;
		if (!custom_anim_lookup(cc->content))
			continue;
		if (c.w < 24.0 * l.s || c.h < 16.0 * l.s)
			continue;
		/* Card border stroke and rounded corners sit just outside. */
		double m = 4.0 * l.s;
		double x0 = floor(c.x - m), y0 = floor(c.y - m);
		double x1 = ceil(c.x + c.w + m), y1 = ceil(c.y + c.h + m);
		if (x0 < 0.0)
			x0 = 0.0;
		if (y0 < 0.0)
			y0 = 0.0;
		if (x1 > (double)w)
			x1 = (double)w;
		if (y1 > (double)h)
			y1 = (double)h;
		if (x1 <= x0 || y1 <= y0)
			continue;
		out[count].x = x0;
		out[count].y = y0;
		out[count].w = x1 - x0;
		out[count].h = y1 - y0;
		count++;
	}
	return count;
}

static void draw_custom_image(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct locklayout_custom_card *cc,
		struct lock_rect c, uint32_t fg, double tx, double ty, double tw,
		double th) {
	double s = l->s;
	(void)c;
	const char *fam = v->cfg->font;
	if (!cc->content[0]) {
		draw_text(cr, "No image selected", fam, 13.0 * s, 500, false,
			v->theme->fg_dim, 0.85, tx, ty, tw, th, TA_LEFT, true, true);
		return;
	}
	/* Low battery pauses animated card media; a static preview is skipped
	 * too so the card reports the paused state instead of decoding work. */
	if (v->low_battery) {
		draw_text(cr, "Image paused - low battery", fam, 13.0 * s, 500,
			false, v->theme->fg_dim, 0.85, tx, ty, tw, th, TA_LEFT, true,
			true);
		return;
	}
	cairo_surface_t *img = custom_image_get(cc->content);
	if (!img || cairo_image_surface_get_width(img) <= 0 ||
			cairo_image_surface_get_height(img) <= 0) {
		draw_text(cr, "Image unavailable", fam, 13.0 * s, 500, false,
			v->theme->fg_dim, 0.85, tx, ty, tw, th, TA_LEFT, true, true);
		return;
	}
	double iw = (double)cairo_image_surface_get_width(img);
	double ih = (double)cairo_image_surface_get_height(img);
	double scale = fmin(tw / iw, th / ih);
	double dw = iw * scale, dh = ih * scale;
	double dx = tx + (tw - dw) / 2.0, dy = ty + (th - dh) / 2.0;
	cairo_save(cr);
	rounded_rect(cr, dx, dy, dw, dh, 8.0 * s);
	cairo_clip(cr);
	cairo_translate(cr, dx, dy);
	cairo_scale(cr, scale, scale);
	cairo_set_source_surface(cr, img, 0, 0);
	cairo_pattern_t *pat = cairo_get_source(cr);
	if (pat)
		cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
	cairo_paint(cr);
	cairo_restore(cr);
	(void)fg;
}

/* Inline editor for a notes custom card: title, key hint or save error, the
 * editable text with a caret at v->edit_cursor, and an accent border. */
static void draw_note_editor(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct locklayout_custom_card *cc,
		struct lock_rect c, uint32_t fg, double tx, double ty, double tw,
		double thgt, double fs) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	double head_h = 23.0 * s * fs;
	const char *head = cc->title[0] ? cc->title : "NOTES";
	draw_text(cr, head, fam, 12.0 * s * fs, 600, false, fg, 0.88, tx, ty,
		tw, 17.0 * s * fs, TA_LEFT, true, false);
	if (v->edit_error && *v->edit_error) {
		draw_text(cr, v->edit_error, fam, 10.5 * s * fs, 600, false,
			th->urgent, 0.95, tx, ty, tw, 17.0 * s * fs, TA_RIGHT, true,
			false);
	} else if (tw > 170.0 * s) {
		draw_text(cr, "Ctrl+Enter saves - Esc cancels", fam,
			10.0 * s * fs, 500, false, th->fg_dim, 0.80, tx, ty, tw,
			17.0 * s * fs, TA_RIGHT, true, false);
	}
	ty += head_h;
	thgt -= head_h;
	if (thgt < 8.0 * s)
		return;
	double bsize = 14.5 * s * fs;
	if (g_lock_font_scale > 0.0 && g_lock_font_scale != 1.0)
		bsize *= g_lock_font_scale;
	const char *text = v->edit_text ? v->edit_text : "";
	size_t len = strlen(text);
	size_t cur = v->edit_cursor;
	if (cur > len)
		cur = len;
	cairo_save(cr);
	cairo_rectangle(cr, tx - 2.0 * s, ty - 2.0 * s, tw + 4.0 * s,
		thgt + 4.0 * s);
	cairo_clip(cr);
	PangoLayout *layout = pango_cairo_create_layout(cr);
	if (layout) {
		PangoFontDescription *desc = pango_font_description_new();
		pango_font_description_set_family(desc,
			fam && *fam ? fam : "Sans");
		pango_font_description_set_absolute_size(desc,
			bsize * PANGO_SCALE);
		pango_font_description_set_weight(desc, PANGO_WEIGHT_MEDIUM);
		pango_layout_set_font_description(layout, desc);
		pango_font_description_free(desc);
		pango_layout_set_width(layout, (int)(tw * PANGO_SCALE));
		pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
		if (text[0]) {
			pango_layout_set_text(layout, text, -1);
			set_source(fg, 0.95, cr);
			cairo_move_to(cr, tx, ty);
			pango_cairo_show_layout(cr, layout);
		} else {
			draw_text(cr, "Type a note...", fam, 14.5 * s * fs, 500,
				true, th->fg_dim, 0.75, tx, ty, tw, thgt,
				TA_LEFT, true, true);
			pango_layout_set_text(layout, " ", -1);
		}
		PangoRectangle strong;
		memset(&strong, 0, sizeof(strong));
		pango_layout_get_cursor_pos(layout, (int)cur, &strong, NULL);
		double cx = tx + (double)strong.x / PANGO_SCALE;
		double cy = ty + (double)strong.y / PANGO_SCALE;
		double ch = (double)strong.height / PANGO_SCALE;
		if (ch < bsize * 0.8)
			ch = bsize * 1.2;
		set_source(th->accent, 0.98, cr);
		cairo_rectangle(cr, floor(cx), floor(cy),
			fmax(1.5, 2.0 * s), ceil(ch));
		cairo_fill(cr);
		g_object_unref(layout);
	}
	cairo_restore(cr);
	cairo_save(cr);
	rounded_rect(cr, c.x + 0.5, c.y + 0.5, c.w - 1.0, c.h - 1.0,
		cc->radius * s);
	set_source(th->accent, 0.85, cr);
	cairo_set_line_width(cr, 1.5 * s);
	cairo_stroke(cr);
	cairo_restore(cr);
}

static void draw_custom_card(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg,
		const struct locklayout_custom_card *cc, struct lock_rect c,
		int idx) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	uint32_t fg = th->fg;
	if (cc->color[0])
		ptheme_parse_color(cc->color, th->fg, &fg);
	struct pshell_style cs = v->card_style;
	cs.opacity = cc->opacity;
	cs.glass = cc->blur && v->card_style.glass;
	double rad = cc->radius * s;
	draw_card(cr, bg, &cs, th, c.x, c.y, c.w, c.h, rad);

	double pad = 14.0 * s;
	double tx = c.x + pad;
	double ty = c.y + pad;
	double tw = c.w - pad * 2.0;
	double thgt = c.h - pad * 2.0;
	if (tw < 8.0 * s || thgt < 8.0 * s)
		return;
	double fs = cc->font_scale > 0.0 ? cc->font_scale : 1.0;

	if (v->edit_card == idx && strcmp(cc->type, "notes") == 0) {
		draw_note_editor(cr, l, v, cc, c, fg, tx, ty, tw, thgt, fs);
		return;
	}

	if (strcmp(cc->type, "image") == 0) {
		if (cc->title[0]) {
			draw_text(cr, cc->title, fam, 12.0 * s * fs, 600, false,
				fg, 0.9, tx, ty, tw, 16.0 * s * fs, TA_LEFT, true,
				false);
			ty += 21.0 * s * fs;
			thgt -= 21.0 * s * fs;
			if (thgt < 8.0 * s)
				return;
		}
		draw_custom_image(cr, l, v, cc, c, fg, tx, ty, tw, thgt);
		return;
	}

	char head[LOCKLAYOUT_CUSTOM_TITLE_MAX + 8];
	char body[LOCKLAYOUT_CUSTOM_CONTENT_MAX + 80];
	bool italic = false, big = false;
	if (!custom_card_text(v, cc, head, sizeof(head), body, sizeof(body),
			&italic, &big))
		return;
	if (head[0]) {
		draw_text(cr, head, fam, 12.0 * s * fs, 600, false, fg, 0.88, tx,
			ty, tw, 17.0 * s * fs, TA_LEFT, true, false);
		ty += 23.0 * s * fs;
		thgt -= 23.0 * s * fs;
		if (thgt < 8.0 * s)
			return;
	}
	double bsize = (big ? 25.0 : 14.5) * s * fs;
	int weight = big ? 600 : 500;
	draw_text(cr, body, fam, bsize, weight, italic, fg, 0.95, tx, ty, tw,
		thgt, TA_LEFT, true, true);
}

static void draw_custom_cards(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	const struct locklayout *cfg = lock_layout_config();
	if (!cfg)
		return;
	int n = l->custom_count < cfg->custom_count ? l->custom_count :
		cfg->custom_count;
	if (n > LOCKLAYOUT_MAX_CUSTOM)
		n = LOCKLAYOUT_MAX_CUSTOM;
	for (int i = 0; i < n; i++) {
		const struct locklayout_custom_card *cc = &cfg->custom[i];
		struct lock_rect c = l->custom[i];
		if (!cc->visible || c.w < 24.0 * l->s || c.h < 16.0 * l->s)
			continue;
		draw_custom_card(cr, l, v, bg, cc, c, i);
	}
}

/* ---- password prompt, hint and chevron -------------------------------- */

static void draw_chevron(cairo_t *cr, double cx, double cy, double s,
		uint32_t col, double alpha) {
	cairo_save(cr);
	set_source(col, alpha, cr);
	cairo_set_line_width(cr, 2.0 * s);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	cairo_move_to(cr, cx - 7.0 * s, cy + 3.5 * s);
	cairo_line_to(cr, cx, cy - 3.5 * s);
	cairo_line_to(cr, cx + 7.0 * s, cy + 3.5 * s);
	cairo_stroke(cr);
	cairo_restore(cr);
}

static void draw_hint(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, double hint_y, double chev_y, double alpha) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	bool err = v->error && *v->error;
	const char *base = err ? v->error :
		(v->phase == LOCK_PHASE_SEAL ? "Scroll, click or type to unlock" :
		"Enter to unlock  \xC2\xB7  Esc to clear");
	char line[320];
	snprintf(line, sizeof(line), "%s", base);
	if (v->caps_on)
		snprintf(line + strlen(line), sizeof(line) - strlen(line), "  \xC2\xB7  CAPS");
	if (v->layout[0])
		snprintf(line + strlen(line), sizeof(line) - strlen(line), "  \xC2\xB7  %s",
			v->layout);
	uint32_t col = err ? th->urgent : th->fg_dim;
	double tw = fmin(560.0, l->U - 48.0) * s;
	draw_text(cr, line, fam, 14.0 * s, 500, false, col,
		alpha * (err ? 0.98 : 0.85), l->seal_x - tw / 2.0, hint_y, tw,
		24.0 * s, TA_CENTER, true, false);
	draw_chevron(cr, l->seal_x, chev_y, s, th->fg_dim, alpha * 0.8);
}

/* Logical rectangle touched by draw_prompt(): the password card (at both ends
 * of its slide-up animation) and the hint/chevron line at both its seal and
 * prompt positions. Used to clip the alpha group and to repaint only the
 * prompt on focused frames. */
static bool prompt_bounds(const struct lock_layout *l, struct lock_rect *out) {
	if (!l || !out || l->s <= 0.0)
		return false;
	double s = l->s;
	struct lock_rect p = l->prompt;
	double tw = fmin(560.0, l->U - 48.0) * s;
	if (tw < 0.0)
		tw = 0.0;
	double x0 = fmin(p.x, l->seal_x - tw / 2.0) - 4.0 * s;
	double x1 = fmax(p.x + p.w, l->seal_x + tw / 2.0) + 4.0 * s;
	double y0 = fmin(p.y, fmin(l->hint_seal_y, l->hint_y)) - 6.0 * s;
	double y1 = p.y + p.h + 12.0 * s + 2.0 * s;
	double hint_bottom = fmax(l->hint_y, l->hint_seal_y) + 24.0 * s;
	double chev_bottom = fmax(l->chevron_y, l->chevron_seal_y) + 14.0 * s;
	if (hint_bottom > y1)
		y1 = hint_bottom;
	if (chev_bottom > y1)
		y1 = chev_bottom;
	y1 += 6.0 * s;
	if (x1 <= x0 || y1 <= y0)
		return false;
	out->x = x0;
	out->y = y0;
	out->w = x1 - x0;
	out->h = y1 - y0;
	return true;
}

bool lock_prompt_region(int w, int h, double ui_scale, struct lock_rect *out) {
	if (!out || w < 1 || h < 1)
		return false;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, ui_scale, &l);
	struct lock_rect r;
	if (!prompt_bounds(&l, &r))
		return false;
	if (r.x < 0.0)
		r.x = 0.0;
	if (r.y < 0.0)
		r.y = 0.0;
	double x1 = r.x + r.w, y1 = r.y + r.h;
	if (x1 > (double)w)
		x1 = (double)w;
	if (y1 > (double)h)
		y1 = (double)h;
	if (x1 <= r.x || y1 <= r.y)
		return false;
	r.w = x1 - r.x;
	r.h = y1 - r.y;
	*out = r;
	return true;
}

static void draw_prompt(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	if (v->phase == LOCK_PHASE_SEAL) {
		draw_hint(cr, l, v, l->hint_seal_y, l->chevron_seal_y, 1.0);
		return;
	}
	/* 0 = sealed, 1 = fully revealed. The card slides up and fades in
	 * while the hint/chevron glide down to make room for it. */
	double e = v->phase == LOCK_PHASE_REVEAL ? v->reveal : 1.0;
	if (e < 0.0)
		e = 0.0;
	if (e > 1.0)
		e = 1.0;
	double dy = (1.0 - e) * 12.0 * s;
	struct lock_rect p = l->prompt;
	p.y += dy;
	/* At full reveal the group alpha is 1.0, so drawing straight onto the
	 * target skips a full intermediate surface; while fading, clip the
	 * group to the prompt's own bounds so it stays small. */
	bool direct = e >= 0.999;
	struct lock_rect clip;
	bool have_clip = prompt_bounds(l, &clip);
	cairo_save(cr);
	if (have_clip) {
		cairo_rectangle(cr, clip.x, clip.y, clip.w, clip.h);
		cairo_clip(cr);
	}
	if (!direct)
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
	if (!direct) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.10 + 0.90 * e);
	}

	/* Hint and error line: slides from just under the seal to under the
	 * prompt card as it opens. */
	double hint_y = l->hint_seal_y + (l->hint_y - l->hint_seal_y) * e;
	double chev_y = hint_y + (l->chevron_y - l->hint_y);
	draw_hint(cr, l, v, hint_y, chev_y, 0.25 + 0.75 * e);
	cairo_restore(cr);
}

/* ---- power menu and confirmation -------------------------------------- */

static void draw_power_menu(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (v->popup != LOCK_POPUP_MENU || !v->show_power)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	double e = v->menu_t;
	if (!(e >= 0.0))
		e = 0.0;
	if (e > 1.0)
		e = 1.0;
	if (e <= 0.001)
		return;
	double off = (1.0 - e) * 10.0 * s;
	struct lock_rect m = l->menu;
	bool direct = e >= 0.999;
	cairo_save(cr);
	cairo_rectangle(cr, m.x - 2.0 * s, m.y - 2.0 * s, m.w + 4.0 * s,
		m.h + 14.0 * s);
	cairo_clip(cr);
	if (!direct)
		cairo_push_group(cr);
	draw_card(cr, bg, &v->menu_style, th, m.x, m.y + off, m.w, m.h, 16.0 * s);
	for (int i = 0; i < LOCK_MENU_ITEMS; i++) {
		struct lock_rect it = l->menu_items[i];
		it.y += off;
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
	if (!direct) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.12 + 0.88 * e);
	}
	cairo_restore(cr);
}

static void draw_confirm(cairo_t *cr, int w, int h, const struct lock_layout *l,
		const struct lock_view *v, const struct lock_bg *bg) {
	if (v->popup != LOCK_POPUP_CONFIRM)
		return;
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	double e = v->confirm_t;
	if (!(e >= 0.0))
		e = 0.0;
	if (e > 1.0)
		e = 1.0;
	cairo_set_source_rgba(cr, 0.0, 0.0, 0.0, 0.46 * e);
	cairo_rectangle(cr, 0, 0, w, h);
	cairo_fill(cr);
	if (e <= 0.001)
		return;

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
	bool direct = e >= 0.999;
	cairo_save(cr);
	cairo_rectangle(cr, c.x - 3.0 * s, c.y - 3.0 * s, c.w + 6.0 * s,
		c.h + 14.0 * s);
	cairo_clip(cr);
	if (!direct)
		cairo_push_group(cr);
	/* The dialog scales up slightly from its centre while it fades in. */
	double cxm = c.x + c.w / 2.0, cym = c.y + c.h / 2.0;
	double k = 0.96 + 0.04 * e;
	cairo_save(cr);
	cairo_translate(cr, cxm, cym + (1.0 - e) * 8.0 * s);
	cairo_scale(cr, k, k);
	cairo_translate(cr, -cxm, -cym);
	draw_card(cr, bg, &v->confirm_style, th, c.x, c.y, c.w, c.h, 20.0 * s);
	double x = c.x + 28.0 * s, ww = c.w - 56.0 * s;
	draw_text(cr, titles[act], fam, 24.0 * s, 700, false, th->fg, 1.0,
		x, c.y + 24.0 * s, ww, 34.0 * s, TA_LEFT, true, false);
	if (v->confirm_remaining > 0) {
		char cd[48];
		snprintf(cd, sizeof(cd), "Cancels in %d s", v->confirm_remaining);
		draw_text(cr, cd, fam, 12.5 * s, 600, false, th->accent, 0.95,
			x, c.y + 30.0 * s, ww, 22.0 * s, TA_RIGHT, true, false);
	}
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
	draw_text(cr, "Confirm", fam, 14.0 * s, 700, false, th->bg, 1.0,
		ok.x, ok.y + (ok.h - 19.0 * s) / 2.0, ok.w, 19.0 * s, TA_CENTER, true, false);
	cairo_restore(cr);
	if (!direct) {
		cairo_pop_group_to_source(cr);
		cairo_paint_with_alpha(cr, 0.15 + 0.85 * e);
	}
	cairo_restore(cr);
}

/* ---- top-level -------------------------------------------------------- */

static void draw_brand(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	double bx = l->brand_x + 14.0 * s;
	double by = l->brand_y + 15.0 * s;
	draw_star(cr, bx, by, 12.0 * s, 3.4 * s, 8, th->accent, 0.95);
	draw_star(cr, bx, by, 4.2 * s, 1.5 * s, 4, th->fg, 0.9);
	draw_text(cr, "Polaris", fam, 17.0 * s, 600, false, th->fg, 0.94,
		l->brand_x + 34.0 * s, l->brand_y + 3.0 * s, 220.0 * s, 26.0 * s,
		TA_LEFT, true, false);
}

/* Tagline with thin rules on either side, under the date. */
static void draw_tagline(cairo_t *cr, const struct lock_layout *l,
		const struct lock_view *v) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;
	double x0 = l->clock_x - l->tag_w / 2.0;
	draw_text(cr, LOCK_TAGLINE, fam, 17.0 * s, 400, true, th->fg, 0.80,
		x0, l->tag_y, l->tag_w, 24.0 * s, TA_CENTER, true, false);
	double ly = l->tag_y + 13.0 * s;
	set_source(th->fg, 0.28, cr);
	cairo_set_line_width(cr, 1.0 * s);
	cairo_move_to(cr, x0 - 64.0 * s, ly);
	cairo_line_to(cr, x0 - 14.0 * s, ly);
	cairo_move_to(cr, x0 + l->tag_w + 14.0 * s, ly);
	cairo_line_to(cr, x0 + l->tag_w + 64.0 * s, ly);
	cairo_stroke(cr);
}

bool lock_stats_region(int w, int h, double ui_scale, struct lock_rect *out) {
	if (!out || w < 1 || h < 1)
		return false;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, ui_scale, &l);
	if (!l.side || l.s <= 0.0 || l.monitor.w <= 0.0 || l.monitor.h <= 0.0)
		return false;
	/* Card border stroke and rounded corners sit just outside the rect. */
	double x0 = floor(l.monitor.x - 3.0 * l.s);
	double y0 = floor(l.monitor.y - 3.0 * l.s);
	double x1 = ceil(l.monitor.x + l.monitor.w + 3.0 * l.s);
	double y1 = ceil(l.monitor.y + l.monitor.h + 3.0 * l.s);
	if (x0 < 0.0) x0 = 0.0;
	if (y0 < 0.0) y0 = 0.0;
	if (x1 > (double)w) x1 = (double)w;
	if (y1 > (double)h) y1 = (double)h;
	if (x1 <= x0 || y1 <= y0)
		return false;
	out->x = x0;
	out->y = y0;
	out->w = x1 - x0;
	out->h = y1 - y0;
	return true;
}

/* Redraws the background plus the SYSTEM card only; the caller's clip is
 * narrowed to lock_stats_region() so nothing else in the still layer or the
 * output buffer is disturbed. */
void lock_draw_stats(cairo_t *cr, int w, int h, const struct lock_bg *bg,
		const struct lock_view *v) {
	if (!cr || !v || !v->cfg || !v->theme || w < 1 || h < 1)
		return;
	g_lock_font_scale = v->font_scale > 0.0 ? v->font_scale : 1.0;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, v->cfg->ui_scale, &l);
	if (!l.side || !v->show_monitor || l.monitor.w <= 0.0 ||
			lock_prompt_focused(v))
		return;
	struct lock_rect reg;
	if (!lock_stats_region(w, h, v->cfg->ui_scale, &reg))
		return;
	cairo_save(cr);
	cairo_rectangle(cr, reg.x, reg.y, reg.w, reg.h);
	cairo_clip(cr);
	if (bg && bg->bg && bg->w == w && bg->h == h) {
		/* Glass cards sample the small blurred backdrop under the same
		 * region, so the card looks identical to a full frame. */
		cairo_set_source_surface(cr, bg->bg, 0, 0);
		cairo_paint(cr);
	} else {
		set_source(v->theme->bg, 1.0, cr);
		cairo_paint(cr);
	}
	/* Replay the accent glow under the card so the partial repaint matches
	 * what a full scene draws there. */
	draw_seal_glow(cr, &l, v);
	draw_monitor_card(cr, &l, v, bg);
	cairo_restore(cr);
}

/* Background, brand, clock stack, seal halo, side cards and power button:
 * everything that sits behind the password prompt. */
static void draw_scene(cairo_t *cr, int w, int h, const struct lock_bg *bg,
		const struct lock_view *v, const struct lock_layout *l,
		bool small_bg) {
	double s = l->s;
	const struct ptheme *th = v->theme;
	const char *fam = v->cfg->font;

	/* Cached background, or a live theme fallback if it is missing. When
	 * rendering the 1/12-scale blur source, sample the 1/8-scale blurred
	 * backdrop instead of downscaling the full-resolution image (which is
	 * the most expensive part of building a focus frame). */
	if (small_bg && bg && bg->blur && bg->w == w && bg->h == h &&
			bg->bw > 0 && bg->bh > 0) {
		cairo_pattern_t *pat = cairo_pattern_create_for_surface(bg->blur);
		cairo_save(cr);
		if (pat) {
			cairo_pattern_set_filter(pat, CAIRO_FILTER_BILINEAR);
			cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
			cairo_matrix_t m;
			cairo_matrix_init_scale(&m, (double)bg->bw / (double)w,
				(double)bg->bh / (double)h);
			cairo_pattern_set_matrix(pat, &m);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			cairo_pattern_destroy(pat);
		} else {
			set_source(th->bg, 1.0, cr);
			cairo_paint(cr);
		}
		cairo_restore(cr);
	} else if (bg && bg->bg && bg->w == w && bg->h == h) {
		cairo_save(cr);
		cairo_set_source_surface(cr, bg->bg, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	} else {
		set_source(th->bg, 1.0, cr);
		cairo_paint(cr);
	}

	draw_brand(cr, l, v);

	/* Clock, date and tagline, top-centre like the reference. The date
	 * sits below the clock's cap height rather than its line box, so it
	 * can never collide with the digits. */
	draw_text(cr, v->clock, fam, 130.0 * s, 300, false, th->fg, 0.97,
		l->clock_x - 460.0 * s, l->clock_y, 920.0 * s, l->clock_h, TA_CENTER,
		false, false);
	draw_text(cr, v->date, fam, 22.0 * s, 500, false, th->fg, 0.92,
		l->clock_x - 420.0 * s, l->date_y, 840.0 * s, 30.0 * s, TA_CENTER, true, false);
	draw_tagline(cr, l, v);

	/* Seal halo; the animated seal parts are drawn on top by
	 * lock_draw_seal_motion(). */
	draw_seal_glow(cr, l, v);

	/* Side cards: system monitor, quote and session by default; a user
	 * layout file can move or hide any of them and add the media card. */
	if (l->side && v->show_monitor && l->monitor.w > 0.0 && l->monitor.h > 0.0)
		draw_monitor_card(cr, l, v, bg);
	if (l->side && l->quote_card.w > 0.0 && l->quote_card.h > 0.0)
		draw_quote_card(cr, l, v, bg);
	if (l->side && v->show_session && l->session.w > 0.0 && l->session.h > 0.0)
		draw_session_card(cr, l, v, bg);
	draw_media_card(cr, l, v, bg);
	draw_custom_cards(cr, l, v, bg);
	draw_power_button(cr, l, v, bg);
}

/* Darkens the whole screen with the theme background so the prompt card is
 * the only thing that reads as active. */
static void dim_screen(cairo_t *cr, int w, int h, const struct ptheme *th,
		double alpha) {
	(void)w; (void)h;
	cairo_save(cr);
	set_source(th->bg, alpha, cr);
	cairo_paint(cr);
	cairo_restore(cr);
}

/* Draws the scene blurred: rendered at 1/12 scale, then upscaled with
 * bilinear filtering in two steps (1/12 -> 1/3 -> full). That reads as a
 * soft blur, runs only when the prompt opens or a key is typed, and the
 * result is cached in the still layer. Falls back to an unblurred dim if
 * the scratch surfaces cannot be allocated. */
static void draw_scene_blurred(cairo_t *cr, int w, int h,
		const struct lock_bg *bg, const struct lock_view *v,
		const struct lock_layout *l) {
	int bw = w / 12, bh = h / 12;
	if (bw < 8)
		bw = 8;
	if (bh < 8)
		bh = 8;
	int mw = w / 3, mh = h / 3;
	if (mw < bw)
		mw = bw;
	if (mh < bh)
		mh = bh;
	cairo_surface_t *small = new_surface(bw, bh);
	cairo_surface_t *mid = new_surface(mw, mh);
	if (!small || !mid ||
			cairo_surface_status(small) != CAIRO_STATUS_SUCCESS ||
			cairo_surface_status(mid) != CAIRO_STATUS_SUCCESS) {
		if (small)
			cairo_surface_destroy(small);
		if (mid)
			cairo_surface_destroy(mid);
		draw_scene(cr, w, h, bg, v, l, false);
		return;
	}

	cairo_t *sc = cairo_create(small);
	if (cairo_status(sc) == CAIRO_STATUS_SUCCESS) {
		cairo_scale(sc, (double)bw / (double)w, (double)bh / (double)h);
		draw_scene(sc, w, h, bg, v, l, true);
	}
	cairo_destroy(sc);
	cairo_surface_flush(small);

	/* small -> mid at mid's native resolution. */
	cairo_t *mc = cairo_create(mid);
	if (cairo_status(mc) == CAIRO_STATUS_SUCCESS) {
		cairo_pattern_t *pat = cairo_pattern_create_for_surface(small);
		if (pat) {
			cairo_pattern_set_filter(pat, CAIRO_FILTER_BILINEAR);
			cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
			cairo_matrix_t m;
			cairo_matrix_init_scale(&m, (double)bw / (double)mw,
				(double)bh / (double)mh);
			cairo_pattern_set_matrix(pat, &m);
			cairo_set_source(mc, pat);
			cairo_paint(mc);
			cairo_pattern_destroy(pat);
		} else {
			set_source(v->theme->bg, 1.0, mc);
			cairo_paint(mc);
		}
	}
	cairo_destroy(mc);
	cairo_surface_flush(mid);

	/* mid -> full, in the caller's logical coordinates. */
	cairo_save(cr);
	cairo_pattern_t *pat = cairo_pattern_create_for_surface(mid);
	if (pat) {
		cairo_pattern_set_filter(pat, CAIRO_FILTER_BILINEAR);
		cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
		cairo_matrix_t m;
		cairo_matrix_init_scale(&m, (double)mw / (double)w, (double)mh / (double)h);
		cairo_pattern_set_matrix(pat, &m);
		cairo_set_source(cr, pat);
		cairo_paint(cr);
		cairo_pattern_destroy(pat);
	} else {
		set_source(v->theme->bg, 1.0, cr);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	cairo_surface_destroy(mid);
	cairo_surface_destroy(small);
}

void lock_draw_static(cairo_t *cr, int w, int h, const struct lock_bg *bg,
		const struct lock_view *v) {
	if (!cr || !v || !v->cfg || !v->theme || w < 1 || h < 1)
		return;
	g_lock_font_scale = v->font_scale > 0.0 ? v->font_scale : 1.0;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, v->cfg->ui_scale, &l);

	/* Password input open: blur and dim the scene, keep only the prompt
	 * and its hint/chevron sharp. Popups always draw over a sharp scene. */
	if (lock_prompt_focused(v)) {
		draw_scene_blurred(cr, w, h, bg, v, &l);
		dim_screen(cr, w, h, v->theme, 0.46);
		draw_prompt(cr, &l, v, bg);
		return;
	}

	draw_scene(cr, w, h, bg, v, &l, false);
	draw_prompt(cr, &l, v, bg);
	draw_power_menu(cr, &l, v, bg);
	draw_confirm(cr, w, h, &l, v, bg);
}

/* Repaints the static scene clipped to one animated image card's region.
 * Replaying the scene in z-order (instead of only the card) keeps any other
 * element that overlaps the card correct in the still layer. */
void lock_draw_anim_card(cairo_t *cr, int w, int h, const struct lock_bg *bg,
		const struct lock_view *v, const struct lock_rect *reg) {
	if (!cr || !v || !v->cfg || !v->theme || !reg || w < 1 || h < 1 ||
			reg->w <= 0.0 || reg->h <= 0.0)
		return;
	g_lock_font_scale = v->font_scale > 0.0 ? v->font_scale : 1.0;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, v->cfg->ui_scale, &l);
	cairo_save(cr);
	cairo_rectangle(cr, reg->x, reg->y, reg->w, reg->h);
	cairo_clip(cr);
	draw_scene(cr, w, h, bg, v, &l, false);
	cairo_restore(cr);
}

void lock_draw_screen(cairo_t *cr, int w, int h, const struct lock_bg *bg,
		const struct lock_view *v) {
	if (!cr || !v || !v->cfg || !v->theme || w < 1 || h < 1)
		return;
	lock_draw_static(cr, w, h, bg, v);
	lock_draw_seal_motion(cr, w, h, v);
}

/* Focus mode, split in two so the client can cache the expensive part:
 * lock_draw_focus_base() fills dst (logical w x h, ARGB32) with the blurred,
 * dimmed scene and nothing else; lock_draw_focus_prompt() then draws only the
 * prompt card, hint/error line and chevron over it. The base does not depend
 * on the reveal progress, typed dots or the error line, so it is built once
 * per focus session and every later frame is a blit plus the prompt. */
bool lock_draw_focus_base(cairo_surface_t *dst, int w, int h,
		const struct lock_bg *bg, const struct lock_view *v) {
	if (!dst || !v || !v->cfg || !v->theme || w < 1 || h < 1)
		return false;
	if (cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS ||
			cairo_image_surface_get_width(dst) != w ||
			cairo_image_surface_get_height(dst) != h)
		return false;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, v->cfg->ui_scale, &l);
	cairo_t *cr = cairo_create(dst);
	if (cairo_status(cr) != CAIRO_STATUS_SUCCESS) {
		cairo_destroy(cr);
		return false;
	}
	draw_scene_blurred(cr, w, h, bg, v, &l);
	dim_screen(cr, w, h, v->theme, 0.46);
	cairo_destroy(cr);
	cairo_surface_flush(dst);
	return true;
}

void lock_draw_focus_prompt(cairo_t *cr, int w, int h,
		const struct lock_bg *bg, const struct lock_view *v) {
	if (!cr || !v || !v->cfg || !v->theme || w < 1 || h < 1)
		return;
	if (!lock_prompt_focused(v))
		return;
	struct lock_layout l;
	lock_layout_compute((double)w, (double)h, v->cfg->ui_scale, &l);
	draw_prompt(cr, &l, v, bg);
}
