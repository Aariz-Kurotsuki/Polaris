#define _POSIX_C_SOURCE 200809L
#include "water.h"

#include <math.h>
#include <string.h>
#include <time.h>

#define PW_PI 3.14159265358979323846
#define CAUS_W 128
#define CAUS_H 96

struct prgb {
	double r, g, b;
};

static struct prgb rgb_from(uint32_t c) {
	struct prgb v;
	v.r = (double)((c >> 24) & 0xff) / 255.0;
	v.g = (double)((c >> 16) & 0xff) / 255.0;
	v.b = (double)((c >> 8) & 0xff) / 255.0;
	return v;
}

/* mix a -> b by t (0 = a, 1 = b). */
static struct prgb rgb_mix(struct prgb a, struct prgb b, double t) {
	struct prgb v;
	v.r = a.r + (b.r - a.r) * t;
	v.g = a.g + (b.g - a.g) * t;
	v.b = a.b + (b.b - a.b) * t;
	return v;
}

double pwater_now(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0.0;
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1000000000.0;
}

/* ---- caustic tiles ---------------------------------------------------- */

static cairo_surface_t *g_tiles[2];
static bool g_tiles_ready;

static uint32_t rng_next(uint32_t *s) {
	*s = *s * 1664525u + 1013904223u;
	return *s;
}

static double rng_unit(uint32_t *s) {
	return (double)(rng_next(s) >> 8) / 16777216.0;
}

/* Periodic smooth value noise on a gw x gh lattice, sampled at (u,v) in [0,1). */
static double vnoise(const double *g, int gw, int gh, double u, double v, double off) {
	double x = (u + off) * gw, y = (v + off * 0.37) * gh;
	int x0 = (int)floor(x), y0 = (int)floor(y);
	double fx = x - (double)x0, fy = y - (double)y0;
	fx = fx * fx * (3.0 - 2.0 * fx);
	fy = fy * fy * (3.0 - 2.0 * fy);
	int x1 = ((x0 + 1) % gw + gw) % gw;
	int y1 = ((y0 + 1) % gh + gh) % gh;
	x0 = (x0 % gw + gw) % gw;
	y0 = (y0 % gh + gh) % gh;
	double a = g[y0 * gw + x0], b = g[y0 * gw + x1];
	double c = g[y1 * gw + x0], d = g[y1 * gw + x1];
	return (a + (b - a) * fx) * (1.0 - fy) + (c + (d - c) * fx) * fy;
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

static cairo_surface_t *make_caustic(int seed) {
	cairo_surface_t *s = cairo_image_surface_create(CAIRO_FORMAT_A8, CAUS_W, CAUS_H);
	if (cairo_surface_status(s) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(s);
		return NULL;
	}
	int stride = cairo_image_surface_get_stride(s);
	unsigned char *data = cairo_image_surface_get_data(s);
	if (!data || stride < CAUS_W) {
		cairo_surface_destroy(s);
		return NULL;
	}
	uint32_t st = (uint32_t)seed * 2654435761u + 0x9e3779b9u;
	double g1[12 * 9], g2[22 * 17], g3[5 * 4];
	for (int i = 0; i < 12 * 9; i++)
		g1[i] = rng_unit(&st);
	for (int i = 0; i < 22 * 17; i++)
		g2[i] = rng_unit(&st);
	for (int i = 0; i < 5 * 4; i++)
		g3[i] = rng_unit(&st);
	double o1 = rng_unit(&st), o2 = rng_unit(&st), o3 = rng_unit(&st);
	for (int y = 0; y < CAUS_H; y++) {
		double v = ((double)y + 0.5) / (double)CAUS_H;
		for (int x = 0; x < CAUS_W; x++) {
			double u = ((double)x + 0.5) / (double)CAUS_W;
			double n = 0.50 * vnoise(g1, 12, 9, u, v, o1) +
				0.31 * vnoise(g2, 22, 17, u, v, o2) +
				0.19 * vnoise(g3, 5, 4, u, v, o3);
			/* Soft light patches: upper part of the noise range only. */
			double a = (n - 0.47) / 0.30;
			if (a < 0.0)
				a = 0.0;
			if (a > 1.0)
				a = 1.0;
			a = a * a * (3.0 - 2.0 * a);
			data[(size_t)y * (size_t)stride + (size_t)x] = (unsigned char)(a * 255.0 + 0.5);
		}
	}
	unsigned char tmp[CAUS_W * CAUS_H];
	blur_a8(data, tmp, CAUS_W, CAUS_H, stride);
	cairo_surface_mark_dirty(s);
	return s;
}

static void ensure_tiles(void) {
	if (g_tiles_ready)
		return;
	g_tiles_ready = true;
	g_tiles[0] = make_caustic(7);
	g_tiles[1] = make_caustic(23);
}

/* ---- painting ---------------------------------------------------------- */

static void paint_caustic(cairo_t *cr, cairo_pattern_t *colour, int layer,
		double t) {
	cairo_surface_t *tile = g_tiles[layer];
	if (!tile)
		return;
	cairo_pattern_t *p = cairo_pattern_create_for_surface(tile);
	if (!p || cairo_pattern_status(p) != CAIRO_STATUS_SUCCESS) {
		if (p)
			cairo_pattern_destroy(p);
		return;
	}
	cairo_pattern_set_extend(p, CAIRO_EXTEND_REPEAT);
	cairo_pattern_set_filter(p, CAIRO_FILTER_BILINEAR);
	/* Visible size of one tile: ~2.7x and ~1.75x the 128x96 tile. Offsets are
	 * in pattern pixels, wrapped at the tile size so the drift never jumps. */
	double s = layer == 0 ? 2.7 : 1.75;
	double vx = layer == 0 ? 21.0 : -12.0;
	double vy = layer == 0 ? 7.0 : -5.0;
	double ox = fmod(t * vx + (layer ? 43.0 : 11.0), (double)CAUS_W);
	double oy = fmod(t * vy + 9.0 * sin(t * 0.23 + (double)layer * 1.7) + (layer ? 29.0 : 5.0),
		(double)CAUS_H);
	if (ox < 0.0)
		ox += CAUS_W;
	if (oy < 0.0)
		oy += CAUS_H;
	cairo_matrix_t m;
	cairo_matrix_init(&m, 1.0 / s, 0.0, 0.0, 1.0 / s, ox, oy);
	cairo_pattern_set_matrix(p, &m);
	/* ATOP keeps the destination alpha exactly at the surface's fill alpha
	 * budget while still blending the caustic light into the base colour. */
	cairo_set_source(cr, colour);
	cairo_set_operator(cr, CAIRO_OPERATOR_ATOP);
	cairo_mask(cr, p);
	cairo_pattern_destroy(p);
}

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
	if (!isfinite(t_sec))
		t_sec = 0.0;
	double x1 = 0.0, y1 = 0.0, x2 = 0.0, y2 = 0.0;
	cairo_clip_extents(cr, &x1, &y1, &x2, &y2);
	double w = x2 - x1, h = y2 - y1;
	if (!isfinite(w) || !isfinite(h) || w <= 0.5 || h <= 0.5)
		return false;

	struct prgb bgc = rgb_from(bg);
	struct prgb acc = rgb_from(accent);
	struct prgb cyan = dark ? rgb_from(0x2bd4e6ff) : rgb_from(0x63c6d6ff);
	struct prgb aqua = rgb_mix(acc, cyan, dark ? 0.42 : 0.34);
	struct prgb deep = rgb_mix(bgc, acc, dark ? 0.24 : 0.10);
	struct prgb shallow = rgb_mix(bgc, aqua, dark ? 0.20 : 0.12);

	/* Base fill replaces the flat tint at exactly the same alpha, so the
	 * background mode (default/opaque/translucent), glass strength and
	 * opacity keep deciding how much backdrop shows through. */
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	cairo_pattern_t *base = cairo_pattern_create_linear(x1, y1, x2, y2);
	if (base && cairo_pattern_status(base) == CAIRO_STATUS_SUCCESS) {
		cairo_pattern_add_color_stop_rgba(base, 0.0, deep.r, deep.g, deep.b, base_alpha);
		cairo_pattern_add_color_stop_rgba(base, 0.52, bgc.r, bgc.g, bgc.b, base_alpha);
		cairo_pattern_add_color_stop_rgba(base, 1.0, shallow.r, shallow.g, shallow.b, base_alpha);
		cairo_set_source(cr, base);
		cairo_paint(cr);
	}
	if (base)
		cairo_pattern_destroy(base);

	double cs = base_alpha / 0.55;
	if (cs < 0.25)
		cs = 0.25;
	if (cs > 1.0)
		cs = 1.0;
	if (!dark)
		cs *= 0.9;

	ensure_tiles();
	cairo_pattern_t *cg = cairo_pattern_create_linear(x1, y1, x2, y2);
	if (cg && cairo_pattern_status(cg) == CAIRO_STATUS_SUCCESS) {
		cairo_pattern_add_color_stop_rgba(cg, 0.0, aqua.r, aqua.g, aqua.b, 0.60 * cs);
		cairo_pattern_add_color_stop_rgba(cg, 0.5, acc.r, acc.g, acc.b, 0.44 * cs);
		cairo_pattern_add_color_stop_rgba(cg, 1.0, aqua.r, aqua.g, aqua.b, 0.56 * cs);
		paint_caustic(cr, cg, 0, t_sec);
		paint_caustic(cr, cg, 1, t_sec);
	}
	if (cg)
		cairo_pattern_destroy(cg);

	/* Slow drifting glints: two colour pools plus a faint white sheen. */
	cairo_set_operator(cr, CAIRO_OPERATOR_ATOP);
	for (int i = 0; i < 3; i++) {
		double ph = 0.7 + (double)i * 2.1;
		double fx = 0.5 + 0.24 * sin(t_sec * 0.17 + ph) + (double)(i - 1) * 0.19;
		double fy = 0.46 + 0.22 * cos(t_sec * 0.13 + ph * 1.3);
		double cx = x1 + w * fx, cy = y1 + h * fy;
		double rx = w * (0.24 + 0.04 * (double)i);
		double ry = h * (0.52 + 0.08 * (double)i);
		if (rx < 26.0)
			rx = 26.0;
		if (ry < 18.0)
			ry = 18.0;
		cairo_save(cr);
		cairo_translate(cr, cx, cy);
		cairo_scale(cr, rx, ry);
		cairo_pattern_t *g = cairo_pattern_create_radial(0.0, 0.0, 0.0, 0.0, 0.0, 1.0);
		if (g && cairo_pattern_status(g) == CAIRO_STATUS_SUCCESS) {
			struct prgb c = i == 1 ? acc : aqua;
			if (i == 2) {
				c.r = 1.0;
				c.g = 1.0;
				c.b = 1.0;
			}
			double a = (i == 2 ? 0.16 : 0.32) * cs;
			cairo_pattern_add_color_stop_rgba(g, 0.0, c.r, c.g, c.b, a);
			cairo_pattern_add_color_stop_rgba(g, 0.55, c.r, c.g, c.b, a * 0.42);
			cairo_pattern_add_color_stop_rgba(g, 1.0, c.r, c.g, c.b, 0.0);
			cairo_set_source(cr, g);
			cairo_paint(cr);
		}
		if (g)
			cairo_pattern_destroy(g);
		cairo_restore(cr);
	}
	cairo_restore(cr);
	return true;
}
