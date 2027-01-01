#define _POSIX_C_SOURCE 200809L
#include "water.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>

#define PW_PI 3.14159265358979323846
#define INK_W 256
#define INK_H 256
/* Fill starts half full and approaches full exponentially: fairly quick at
 * first, then slower, taking hours to cover. */
#define INK_TAU_SEC 3600.0
#define INK_START 0.5

struct prgb { double r, g, b; };

static struct prgb rgb_from(uint32_t c) {
	struct prgb v;
	v.r = (double)((c >> 24) & 0xff) / 255.0;
	v.g = (double)((c >> 16) & 0xff) / 255.0;
	v.b = (double)((c >> 8) & 0xff) / 255.0;
	return v;
}

static struct prgb rgb_mix(struct prgb a, struct prgb b, double t) {
	struct prgb v;
	v.r = a.r + (b.r - a.r) * t;
	v.g = a.g + (b.g - a.g) * t;
	v.b = a.b + (b.b - a.b) * t;
	return v;
}

static struct prgb rgb_scale(struct prgb a, double s) {
	struct prgb v;
	v.r = a.r * s; v.g = a.g * s; v.b = a.b * s;
	return v;
}

double pwater_now(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0.0;
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

double pwater_fill_fraction(double t_sec) {
	if (!isfinite(t_sec) || t_sec < 0.0)
		t_sec = 0.0;
	double f = INK_START + (1.0 - INK_START) * (1.0 - exp(-t_sec / INK_TAU_SEC));
	if (f < INK_START) f = INK_START;
	if (f > 1.0) f = 1.0;
	return f;
}

/* ---- one ink-density tile, generated once and reused ------------------ */

static cairo_surface_t *g_ink_tile;
static bool g_tiles_ready;

static uint32_t rng_next(uint32_t *s) {
	*s = *s * 1664525u + 1013904223u;
	return *s;
}

static double rng_unit(uint32_t *s) {
	return (double)(rng_next(s) >> 8) / 16777216.0;
}

/* Periodic smooth value noise on a gw x gh lattice, sampled at (u,v). */
static double vnoise(const double *g, int gw, int gh, double u, double v) {
	double x = u * gw, y = v * gh;
	int x0 = (int)floor(x), y0 = (int)floor(y);
	double fx = x - (double)x0, fy = y - (double)y0;
	fx = fx * fx * (3.0 - 2.0 * fx);
	fy = fy * fy * (3.0 - 2.0 * fy);
	int x1 = ((x0 + 1) % gw + gw) % gw;
	int y1 = ((y0 + 1) % gh + gh) % gh;
	x0 = ((x0 % gw) + gw) % gw;
	y0 = ((y0 % gh) + gh) % gh;
	double a = g[y0 * gw + x0], b = g[y0 * gw + x1];
	double c = g[y1 * gw + x0], d = g[y1 * gw + x1];
	return (a + (b - a) * fx) * (1.0 - fy) + (c + (d - c) * fx) * fy;
}

static double fbm3(const double *g1, int w1, int h1, const double *g2, int w2, int h2,
		const double *g3, int w3, int h3, double u, double v) {
	return 0.5 * vnoise(g1, w1, h1, u, v) + 0.31 * vnoise(g2, w2, h2, u, v) +
		0.19 * vnoise(g3, w3, h3, u, v);
}

static void blur_a8(unsigned char *d, unsigned char *tmp, int w, int h, int stride) {
	for (int pass = 0; pass < 2; pass++) {
		for (int y = 0; y < h; y++) {
			const unsigned char *row = d + (size_t)y * (size_t)stride;
			unsigned char *out = tmp + (size_t)y * (size_t)w;
			for (int x = 0; x < w; x++) {
				int xl = (x + w - 1) % w, xr = (x + 1) % w;
				out[x] = (unsigned char)((row[xl] + row[x] * 2 + row[xr] + 2) / 4);
			}
		}
		for (int x = 0; x < w; x++) {
			for (int y = 0; y < h; y++) {
				int yu = (y + h - 1) % h, yd = (y + 1) % h;
				d[(size_t)y * (size_t)stride + (size_t)x] = (unsigned char)(
					(tmp[(size_t)yu * (size_t)w + (size_t)x] +
					 tmp[(size_t)y * (size_t)w + (size_t)x] * 2 +
					 tmp[(size_t)yd * (size_t)w + (size_t)x] + 2) / 4);
			}
		}
	}
}

static double clamp01(double v) {
	if (v < 0.0) return 0.0;
	if (v > 1.0) return 1.0;
	return v;
}

static double smooth01(double v) {
	v = clamp01(v);
	return v * v * (3.0 - 2.0 * v);
}

/* Ink density: domain-warped, vertically stretched fBm so wisps hang down
 * from the top like ink in water. Density is strongest near the top of the
 * tile and fades downward; the paint step additionally masks by fill height. */
static cairo_surface_t *make_ink_tile(void) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, INK_W, INK_H);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(s);
		return NULL;
	}
	int stride = cairo_image_surface_get_stride(s);
	unsigned char *data = cairo_image_surface_get_data(s);
	if (!data || stride < INK_W) {
		cairo_surface_destroy(s);
		return NULL;
	}
	uint32_t st = 0x51ab3f9du;
	double g1[8 * 8], g2[16 * 16], g3[4 * 4];
	double w1g[6 * 6], w2g[3 * 3];
	for (int i = 0; i < 8 * 8; i++) g1[i] = rng_unit(&st);
	for (int i = 0; i < 16 * 16; i++) g2[i] = rng_unit(&st);
	for (int i = 0; i < 4 * 4; i++) g3[i] = rng_unit(&st);
	for (int i = 0; i < 6 * 6; i++) w1g[i] = rng_unit(&st);
	for (int i = 0; i < 3 * 3; i++) w2g[i] = rng_unit(&st);
	for (int y = 0; y < INK_H; y++) {
		double v = ((double)y + 0.5) / (double)INK_H;
		double topness = exp(-v * 2.4);
		for (int x = 0; x < INK_W; x++) {
			double u = ((double)x + 0.5) / (double)INK_W;
			double wx = vnoise(w1g, 6, 6, u, v) - 0.5;
			double wy = vnoise(w2g, 3, 3, u + 0.37, v + 0.11) - 0.5;
			double su = u + 0.22 * wx;
			double sv = v + 0.22 * wy;
			/* Anisotropic sampling: more cells across than down stretches
			 * the features vertically into hanging tendrils. */
			double n = fbm3(g1, 8, 8, g2, 16, 16, g3, 4, 4, su * 3.0, sv * 1.1);
			double tendril = smooth01((n - 0.38) / 0.34);
			double a = tendril * (0.30 + 0.70 * topness);
			a += smooth01((n - 0.55) / 0.30) * 0.25 * topness;
			a = clamp01(a);
			data[(size_t)y * (size_t)stride + (size_t)x] =
				(unsigned char)(a * 255.0 + 0.5);
		}
	}
	unsigned char *tmp = malloc((size_t)INK_W * (size_t)INK_H);
	if (tmp) {
		blur_a8(data, tmp, INK_W, INK_H, stride);
		free(tmp);
	}
	cairo_surface_mark_dirty(s);
	return s;
}

static void ensure_tile(void) {
	if (g_tiles_ready)
		return;
	g_tiles_ready = true;
	g_ink_tile = make_ink_tile();
}

/* ---- painting ---------------------------------------------------------- */

bool pwater_paint(cairo_t *cr, uint32_t bg, uint32_t accent, double base_alpha,
		double t_sec, bool dark) {
	if (!cr)
		return false;
	if (!isfinite(base_alpha))
		return false;
	if (base_alpha < 0.0)
		base_alpha = 0.0;
	if (base_alpha > 1.0)
		base_alpha = 1.0;
	if (base_alpha < 0.002)
		return false;
	if (!isfinite(t_sec) || t_sec < 0.0)
		t_sec = 0.0;
	double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
	cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
	double w = x2 - x1, h = y2 - y1;
	if (!isfinite(w) || !isfinite(h) || w <= 0.5 || h <= 0.5)
		return false;

	struct prgb bgc = rgb_from(bg);
	struct prgb acc = rgb_from(accent);
	/* Faint deep shade of the accent only: never a solid accent fill, no
	 * cyan/aqua/white/glints. Darkened accent blended toward the surface. */
	struct prgb deep_acc = rgb_scale(acc, dark ? 0.42 : 0.55);
	struct prgb ink = rgb_mix(bgc, deep_acc, dark ? 0.62 : 0.45);

	cairo_save(cr);
	/* Base fill at exactly the surface alpha budget (mode/glass rules kept). */
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	cairo_set_source_rgba(cr, bgc.r, bgc.g, bgc.b, base_alpha);
	cairo_paint(cr);

	double cs = base_alpha / 0.55;
	if (cs < 0.25) cs = 0.25;
	if (cs > 1.0) cs = 1.0;
	if (!dark) cs *= 0.9;

	ensure_tile();
	if (g_ink_tile) {
		double fill = pwater_fill_fraction(t_sec);
		double feather = h * 0.10;
		if (feather < 6.0) feather = 6.0;
		double ink_h = h * fill;
		double region_h = ink_h + feather;
		if (region_h > h) region_h = h;
		double amax = 0.30 * cs;
		if (!dark) amax *= 0.85;

		cairo_save(cr);
		/* Clip to the filled region (top part plus feather), then ATOP-mask
		 * the ink tile through a vertical gradient that fades at the fill
		 * line. ATOP preserves the destination alpha budget exactly. */
		cairo_rectangle(cr, x1, y1, w, region_h);
		cairo_clip(cr);
		cairo_pattern_t *src = cairo_pattern_create_linear(x1, y1, x1, y1 + region_h);
		if (src && cairo_pattern_status(src) == CAIRO_STATUS_SUCCESS) {
			cairo_pattern_add_color_stop_rgba(src, 0.0, ink.r, ink.g, ink.b, amax);
			cairo_pattern_add_color_stop_rgba(src, 0.82, ink.r, ink.g, ink.b, amax);
			cairo_pattern_add_color_stop_rgba(src, 1.0, ink.r, ink.g, ink.b, 0.0);
			cairo_pattern_t *p = cairo_pattern_create_for_surface(g_ink_tile);
			if (p && cairo_pattern_status(p) == CAIRO_STATUS_SUCCESS) {
				cairo_pattern_set_extend(p, CAIRO_EXTEND_REPEAT);
				cairo_pattern_set_filter(p, CAIRO_FILTER_BILINEAR);
				/* Slow soft swirl: gentle drift down and sideways, wrapped
				 * in pattern space so it never jumps. */
				double s = 2.4;
				double ox = fmod(t_sec * 0.9 + 11.0 + 4.0 * sin(t_sec * 0.11), (double)INK_W);
				double oy = fmod(t_sec * 0.55 + 5.0, (double)INK_H);
				if (ox < 0.0) ox += INK_W;
				if (oy < 0.0) oy += INK_H;
				cairo_matrix_t m;
				cairo_matrix_init(&m, 1.0 / s, 0.0, 0.0, 1.0 / s, ox, oy);
				cairo_pattern_set_matrix(p, &m);
				cairo_set_source(cr, src);
				cairo_set_operator(cr, CAIRO_OPERATOR_ATOP);
				cairo_mask(cr, p);
				cairo_pattern_destroy(p);
			}
			cairo_pattern_destroy(src);
		}
		cairo_restore(cr);
	}
	cairo_restore(cr);
	return true;
}
