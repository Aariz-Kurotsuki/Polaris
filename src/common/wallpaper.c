#define _XOPEN_SOURCE 700
#include "wallpaper.h"
#include "util.h"
#include "log.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

#define PWALL_BUILTIN_VERSION 1
#define PWALL_BUILTIN_W 1920
#define PWALL_BUILTIN_H 1080

static const char *const fit_names[PWALL_FIT_COUNT] = {
	"cover", "contain", "stretch", "center", "tile"
};
static const char *const fit_labels[PWALL_FIT_COUNT] = {
	"Cover", "Contain", "Stretch", "Center", "Tile"
};

const char *pwall_fit_name(int fit) {
	if (fit < 0 || fit >= PWALL_FIT_COUNT)
		return fit_names[PWALL_FIT_COVER];
	return fit_names[fit];
}

const char *pwall_fit_label(int fit) {
	if (fit < 0 || fit >= PWALL_FIT_COUNT)
		return fit_labels[PWALL_FIT_COVER];
	return fit_labels[fit];
}

int pwall_fit_from_name(const char *name) {
	if (!name || !*name)
		return -1;
	for (int i = 0; i < PWALL_FIT_COUNT; i++)
		if (strcasecmp(name, fit_names[i]) == 0)
			return i;
	return -1;
}

/* Maps user space (destination rect) to pattern space (source pixels): a source
 * pixel scale of 1/s placed at user-space origin (x0, y0). */
static void pat_scale(cairo_pattern_t *pat, double s, double x0, double y0) {
	if (s <= 0.0)
		s = 1.0;
	cairo_matrix_t m;
	cairo_matrix_init(&m, 1.0 / s, 0, 0, 1.0 / s, -x0 / s, -y0 / s);
	cairo_pattern_set_matrix(pat, &m);
}

void pwall_draw_fit(cairo_t *cr, cairo_surface_t *img, int sw, int sh,
		double x, double y, double w, double h, int fit) {
	if (!cr || !img || sw < 1 || sh < 1 || w <= 0 || h <= 0)
		return;
	cairo_save(cr);
	cairo_rectangle(cr, x, y, w, h);
	cairo_clip(cr);
	cairo_pattern_t *pat = cairo_pattern_create_for_surface(img);
	if (pat) {
		cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
		switch (fit) {
		case PWALL_FIT_CONTAIN: {
			double s = w / sw < h / sh ? w / sw : h / sh;
			double dw = sw * s, dh = sh * s;
			double dx = x + (w - dw) / 2.0, dy = y + (h - dh) / 2.0;
			/* Clip to the drawn image so the letterbox keeps the background colour
			 * instead of being filled with edge-extended pixels. */
			cairo_save(cr);
			cairo_rectangle(cr, dx, dy, dw, dh);
			cairo_clip(cr);
			pat_scale(pat, s, dx, dy);
			cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			cairo_restore(cr);
			break;
		}
		case PWALL_FIT_STRETCH: {
			double sx = w / sw, sy = h / sh;
			cairo_matrix_t m;
			cairo_matrix_init(&m, 1.0 / sx, 0, 0, 1.0 / sy, -x / sx, -y / sy);
			cairo_pattern_set_matrix(pat, &m);
			cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			break;
		}
		case PWALL_FIT_CENTER: {
			double dx = x + (w - sw) / 2.0, dy = y + (h - sh) / 2.0;
			cairo_save(cr);
			cairo_rectangle(cr, dx, dy, sw, sh);
			cairo_clip(cr);
			pat_scale(pat, 1.0, dx, dy);
			cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			cairo_restore(cr);
			break;
		}
		case PWALL_FIT_TILE:
			pat_scale(pat, 1.0, x, y);
			cairo_pattern_set_extend(pat, CAIRO_EXTEND_REPEAT);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			break;
		case PWALL_FIT_COVER:
		default: {
			double s = w / sw > h / sh ? w / sw : h / sh;
			double dw = sw * s, dh = sh * s;
			pat_scale(pat, s, x + (w - dw) / 2.0, y + (h - dh) / 2.0);
			cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
			cairo_set_source(cr, pat);
			cairo_paint(cr);
			break;
		}
		}
		cairo_pattern_destroy(pat);
	}
	cairo_restore(cr);
}

/* ------------------------------------------------------------ built-in wallpaper */

static double rnd01(unsigned int *st) {
	*st = *st * 1664525u + 1013904223u;
	return (double)(*st >> 8) / 16777216.0;
}

static void paint_sky(cairo_t *cr, double W, double H) {
	cairo_pattern_t *sky = cairo_pattern_create_linear(0, 0, 0, H);
	if (!sky)
		return;
	cairo_pattern_add_color_stop_rgb(sky, 0.00, 0.020, 0.031, 0.094);
	cairo_pattern_add_color_stop_rgb(sky, 0.34, 0.039, 0.071, 0.157);
	cairo_pattern_add_color_stop_rgb(sky, 0.60, 0.071, 0.137, 0.282);
	cairo_pattern_add_color_stop_rgb(sky, 0.82, 0.106, 0.208, 0.345);
	cairo_pattern_add_color_stop_rgb(sky, 1.00, 0.149, 0.267, 0.388);
	cairo_set_source(cr, sky);
	cairo_paint(cr);
	cairo_pattern_destroy(sky);

	/* Soft glow near the horizon. */
	cairo_pattern_t *glow = cairo_pattern_create_radial(W * 0.5, H * 1.08, 0,
		W * 0.5, H * 1.08, W * 0.62);
	if (glow) {
		cairo_pattern_add_color_stop_rgba(glow, 0.0, 0.36, 0.62, 0.92, 0.26);
		cairo_pattern_add_color_stop_rgba(glow, 0.55, 0.24, 0.45, 0.78, 0.09);
		cairo_pattern_add_color_stop_rgba(glow, 1.0, 0.0, 0.0, 0.0, 0.0);
		cairo_set_source(cr, glow);
		cairo_rectangle(cr, 0, 0, W, H);
		cairo_fill(cr);
		cairo_pattern_destroy(glow);
	}
}

static void paint_stars(cairo_t *cr, double W, double H) {
	unsigned int seed = 0x9e3779b9u;
	double unit = (W + H) / 3840.0;
	for (int i = 0; i < 520; i++) {
		double x = rnd01(&seed) * W;
		double v = rnd01(&seed);
		double y = pow(v, 1.35) * H * 0.84;
		double m = rnd01(&seed);
		double rad = (0.55 + m * m * m * 2.0) * unit;
		if (rad < 0.4)
			rad = 0.4;
		double alpha = (0.26 + 0.62 * rnd01(&seed)) * (1.0 - 0.5 * y / H);
		double tint = rnd01(&seed);
		if (tint < 0.55)
			cairo_set_source_rgba(cr, 0.93, 0.96, 1.0, alpha);
		else if (tint < 0.85)
			cairo_set_source_rgba(cr, 0.78, 0.86, 1.0, alpha);
		else
			cairo_set_source_rgba(cr, 1.0, 0.90, 0.78, alpha);
		cairo_arc(cr, x, y, rad, 0, 2 * M_PI);
		cairo_fill(cr);
		if (m > 0.94) {
			double gr = rad * 7.0;
			cairo_pattern_t *g = cairo_pattern_create_radial(x, y, 0, x, y, gr);
			if (g) {
				cairo_pattern_add_color_stop_rgba(g, 0.0, 0.92, 0.95, 1.0, alpha * 0.42);
				cairo_pattern_add_color_stop_rgba(g, 1.0, 0.92, 0.95, 1.0, 0.0);
				cairo_set_source(cr, g);
				cairo_arc(cr, x, y, gr, 0, 2 * M_PI);
				cairo_fill(cr);
				cairo_pattern_destroy(g);
			}
		}
	}
}

static void paint_aurora(cairo_t *cr, double W, double H, int kind) {
	double r, g, b;
	if (kind == 0) { r = 0.22; g = 0.88; b = 0.74; }
	else if (kind == 1) { r = 0.47; g = 0.44; b = 0.96; }
	else { r = 0.24; g = 0.62; b = 0.96; }
	double base = H * (0.17 + 0.12 * kind);
	double amp = H * (0.065 + 0.022 * kind);
	double f1 = 4.2 + kind * 1.1, f2 = 9.0 + kind * 1.7;
	double p1 = 0.6 + kind * 1.3, p2 = 0.3 + kind * 2.1;
	double height = H * (0.27 - 0.045 * kind);
	double step = 3.0 * W / 1920.0;
	if (step < 1.5)
		step = 1.5;
	unsigned int seed = 0x51ed270bu + (unsigned int)kind * 7919u;
	cairo_save(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_ADD);
	for (double x = -step; x <= W + step; x += step) {
		double t = x / W;
		double yc = base + amp * sin(t * f1 + p1) + amp * 0.42 * sin(t * f2 + p2);
		double jitter = (rnd01(&seed) - 0.5) * H * 0.045;
		double top = yc - height * (0.72 + 0.34 * sin(t * 14.0 + p2)) + jitter;
		double a = 0.15 + 0.055 * sin(t * 23.0 + kind * 1.9);
		if (yc - top < 4.0)
			continue;
		cairo_pattern_t *p = cairo_pattern_create_linear(0, top, 0, yc);
		if (!p)
			continue;
		cairo_pattern_add_color_stop_rgba(p, 0.0, r, g, b, 0.0);
		cairo_pattern_add_color_stop_rgba(p, 0.45, r, g, b, a * 0.35);
		cairo_pattern_add_color_stop_rgba(p, 0.88, r, g, b, a);
		cairo_pattern_add_color_stop_rgba(p, 1.0, r, g, b, a * 0.55);
		cairo_set_source(cr, p);
		cairo_rectangle(cr, x, top, step + 0.7, (yc - top) + H * 0.035);
		cairo_fill(cr);
		cairo_pattern_destroy(p);
	}
	cairo_restore(cr);
}

static void paint_north_star(cairo_t *cr, double H, double cx, double cy) {
	double glow_r = H * 0.115;
	cairo_pattern_t *g = cairo_pattern_create_radial(cx, cy, 0, cx, cy, glow_r);
	if (g) {
		cairo_pattern_add_color_stop_rgba(g, 0.0, 0.86, 0.93, 1.0, 0.42);
		cairo_pattern_add_color_stop_rgba(g, 0.35, 0.66, 0.80, 1.0, 0.14);
		cairo_pattern_add_color_stop_rgba(g, 1.0, 0.5, 0.7, 1.0, 0.0);
		cairo_set_source(cr, g);
		cairo_arc(cr, cx, cy, glow_r, 0, 2 * M_PI);
		cairo_fill(cr);
		cairo_pattern_destroy(g);
	}
	for (int k = 0; k < 4; k++) {
		double angle = k * M_PI / 4.0;
		double len = (k < 2 ? 0.040 : 0.021) * H;
		double wid = (k < 2 ? 0.0052 : 0.0036) * H;
		cairo_save(cr);
		cairo_translate(cr, cx, cy);
		cairo_rotate(cr, angle);
		cairo_move_to(cr, -len, 0);
		cairo_line_to(cr, 0, -wid);
		cairo_line_to(cr, len, 0);
		cairo_line_to(cr, 0, wid);
		cairo_close_path(cr);
		cairo_set_source_rgba(cr, 1.0, 0.975, 0.90, k < 2 ? 0.88 : 0.62);
		cairo_fill(cr);
		cairo_restore(cr);
	}
	cairo_set_source_rgba(cr, 1.0, 0.99, 0.95, 0.96);
	cairo_arc(cr, cx, cy, H * 0.0065, 0, 2 * M_PI);
	cairo_fill(cr);
}

static void paint_hill(cairo_t *cr, double W, double H, double base, double amp,
		double ph, double r, double g, double b, double a) {
	double step = W / 160.0;
	cairo_move_to(cr, 0, H);
	for (double x = 0; x <= W + step; x += step) {
		double t = x / W;
		double y = base + amp * (sin(t * 5.1 + ph) * 0.55 +
			sin(t * 11.7 + ph * 1.7) * 0.22 + sin(t * 2.3 + ph * 0.4) * 0.45);
		cairo_line_to(cr, x, y);
	}
	cairo_line_to(cr, W + step, H);
	cairo_close_path(cr);
	cairo_set_source_rgba(cr, r, g, b, a);
	cairo_fill(cr);
}

static void draw_builtin(cairo_t *cr, double W, double H) {
	paint_sky(cr, W, H);
	paint_stars(cr, W, H);
	paint_aurora(cr, W, H, 0);
	paint_aurora(cr, W, H, 1);
	paint_aurora(cr, W, H, 2);
	paint_north_star(cr, H, W * 0.755, H * 0.215);
	paint_hill(cr, W, H, H * 0.885, H * 0.036, 0.8, 0.028, 0.052, 0.100, 0.88);
	paint_hill(cr, W, H, H * 0.940, H * 0.028, 2.4, 0.016, 0.030, 0.062, 0.95);

	/* Soft vignette to settle the corners. */
	double vr = (W > H ? W : H) * 0.78;
	cairo_pattern_t *v = cairo_pattern_create_radial(W * 0.5, H * 0.44, vr * 0.35,
		W * 0.5, H * 0.44, vr);
	if (v) {
		cairo_pattern_add_color_stop_rgba(v, 0.0, 0.0, 0.0, 0.0, 0.0);
		cairo_pattern_add_color_stop_rgba(v, 0.65, 0.0, 0.0, 0.0, 0.0);
		cairo_pattern_add_color_stop_rgba(v, 1.0, 0.0, 0.0, 0.02, 0.34);
		cairo_set_source(cr, v);
		cairo_rectangle(cr, 0, 0, W, H);
		cairo_fill(cr);
		cairo_pattern_destroy(v);
	}
}

cairo_surface_t *pwall_builtin_surface(int w, int h) {
	if (w < 16)
		w = 16;
	if (h < 16)
		h = 16;
	if (w > 8192 || h > 8192)
		return NULL;
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (!surf)
		return NULL;
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		return NULL;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgb(cr, 0.02, 0.03, 0.09);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		draw_builtin(cr, (double)w, (double)h);
	}
	cairo_destroy(cr);
	cairo_surface_flush(surf);
	return surf;
}

char *pwall_builtin_png(void) {
	char *dir = polaris_cache_dir();
	if (!dir || !*dir) {
		free(dir);
		return NULL;
	}
	if (!mkdir_p(dir, 0700)) {
		LOG_DEBUG("wallpaper: cannot create cache dir %s", dir);
		free(dir);
		return NULL;
	}
	char name[64];
	snprintf(name, sizeof(name), "default-wallpaper-v%d.png", PWALL_BUILTIN_VERSION);
	char *path = path_join(dir, name);
	free(dir);
	if (!path)
		return NULL;
	struct stat st;
	if (lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 512)
		return path;
	cairo_surface_t *surf = pwall_builtin_surface(PWALL_BUILTIN_W, PWALL_BUILTIN_H);
	if (!surf) {
		free(path);
		return NULL;
	}
	bool ok = write_png_atomic(path, surf);
	cairo_surface_destroy(surf);
	if (!ok) {
		free(path);
		return NULL;
	}
	return path;
}

/* ------------------------------------------------------------ Mira (atlas-bg) readers */

static char *env_nonempty(const char *key) {
	const char *v = getenv(key);
	return (v && *v) ? xstrdup(v) : NULL;
}

char *pwall_mira_cache_dir(void) {
	char *root = env_nonempty("MIRA_CACHE_DIR");
	if (root)
		return root;
	root = env_nonempty("ATLAS_CACHE_DIR");
	if (root) {
		char *p = path_join(root, "atlas-bg");
		free(root);
		return p;
	}
	root = env_nonempty("XDG_CACHE_HOME");
	if (root) {
		char *p = path_join(root, "atlas-bg");
		free(root);
		return p;
	}
	char *home = env_nonempty("HOME");
	if (!home)
		return NULL;
	char *base = path_join(home, ".cache");
	free(home);
	if (!base)
		return NULL;
	char *p = path_join(base, "atlas-bg");
	free(base);
	return p;
}

char *pwall_mira_config_dir(void) {
	char *root = env_nonempty("MIRA_CONFIG_DIR");
	if (root)
		return root;
	root = env_nonempty("XDG_CONFIG_HOME");
	if (root) {
		char *p = path_join(root, "atlas-bg");
		free(root);
		return p;
	}
	char *home = env_nonempty("HOME");
	if (!home)
		return NULL;
	char *base = path_join(home, ".config");
	free(home);
	if (!base)
		return NULL;
	char *p = path_join(base, "atlas-bg");
	free(base);
	return p;
}

char *pwall_mira_library_dir(void) {
	char *dir = pwall_mira_config_dir();
	if (dir) {
		char *path = path_join(dir, "config.conf");
		free(dir);
		if (path) {
			char *data = read_file(path, 64 * 1024, NULL);
			free(path);
			if (data) {
				char *lib = NULL;
				char *save = NULL;
				for (char *line = strtok_r(data, "\n", &save); line;
						line = strtok_r(NULL, "\n", &save)) {
					char *t = trim_inplace(line);
					if (!*t || *t == '#' || *t == ';')
						continue;
					char *eq = strchr(t, '=');
					if (!eq)
						continue;
					*eq = 0;
					char *k = trim_inplace(t);
					char *v = trim_inplace(eq + 1);
					if (strcmp(k, "wallpaper_dir") == 0 && v[0] == '/')
						lib = xstrdup(v);
				}
				free(data);
				if (lib)
					return lib;
			}
		}
	}
	char *home = env_nonempty("HOME");
	if (!home)
		return NULL;
	char *p = path_join(home, "Pictures/Wallpapers");
	free(home);
	return p;
}

/* Extracts a JSON string field into out (NUL terminated). Handles the standard
 * escapes; unknown escapes are kept literally. Returns false when absent. */
static bool json_get_string(const char *json, const char *key, char *out, size_t cap) {
	if (!json || !key || !out || cap == 0)
		return false;
	out[0] = 0;
	char pat[64];
	int pn = snprintf(pat, sizeof(pat), "\"%s\"", key);
	if (pn <= 0 || (size_t)pn >= sizeof(pat))
		return false;
	const char *p = json;
	while ((p = strstr(p, pat)) != NULL) {
		const char *q = p + pn;
		while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')
			q++;
		if (*q != ':') {
			p += pn;
			continue;
		}
		q++;
		while (*q == ' ' || *q == '\t' || *q == '\n' || *q == '\r')
			q++;
		if (*q != '"') {
			p += pn;
			continue;
		}
		q++;
		size_t used = 0;
		while (*q && *q != '"') {
			unsigned char ch = (unsigned char)*q++;
			char tmp[8];
			size_t n = 0;
			if (ch == '\\' && *q) {
				char e = *q++;
				switch (e) {
				case '"': tmp[n++] = '"'; break;
				case '\\': tmp[n++] = '\\'; break;
				case '/': tmp[n++] = '/'; break;
				case 'b': tmp[n++] = '\b'; break;
				case 'f': tmp[n++] = '\f'; break;
				case 'n': tmp[n++] = '\n'; break;
				case 'r': tmp[n++] = '\r'; break;
				case 't': tmp[n++] = '\t'; break;
				case 'u': {
					unsigned int cp = 0;
					int ok = 1;
					for (int i = 0; i < 4; i++) {
						char h = q[i];
						if (!isxdigit((unsigned char)h)) {
							ok = 0;
							break;
						}
						cp = cp * 16 + (unsigned int)(isdigit((unsigned char)h) ?
							h - '0' : tolower((unsigned char)h) - 'a' + 10);
					}
					if (ok) {
						q += 4;
						if (cp < 0x80) {
							tmp[n++] = (char)cp;
						} else if (cp < 0x800) {
							tmp[n++] = (char)(0xc0 | (cp >> 6));
							tmp[n++] = (char)(0x80 | (cp & 0x3f));
						} else {
							tmp[n++] = (char)(0xe0 | (cp >> 12));
							tmp[n++] = (char)(0x80 | ((cp >> 6) & 0x3f));
							tmp[n++] = (char)(0x80 | (cp & 0x3f));
						}
					} else {
						tmp[n++] = '?';
					}
					break;
				}
				default: tmp[n++] = e; break;
				}
			} else {
				tmp[n++] = (char)ch;
			}
			for (size_t i = 0; i < n && used + 1 < cap; i++)
				out[used++] = tmp[i];
		}
		out[used] = 0;
		return *q == '"';
	}
	return false;
}

void pwall_mira_state_free(struct pwall_mira_state *st) {
	if (!st)
		return;
	free(st->wallpaper);
	st->wallpaper = NULL;
}

void pwall_mira_read_status(struct pwall_mira_state *out) {
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	char *dir = pwall_mira_cache_dir();
	if (!dir)
		return;
	char *path = path_join(dir, "status.json");
	free(dir);
	if (!path)
		return;
	char *data = read_file(path, 64 * 1024, NULL);
	free(path);
	if (!data)
		return;
	out->present = true;
	json_get_string(data, "state", out->state, sizeof(out->state));
	json_get_string(data, "live_scene", out->live_scene, sizeof(out->live_scene));
	out->live = strcmp(out->state, "live") == 0;
	char wb[4096];
	if (json_get_string(data, "wallpaper", wb, sizeof(wb)) && wb[0])
		out->wallpaper = xstrdup(wb);
	free(data);
}

static char *existing_regular(const char *p) {
	if (!p || !*p)
		return NULL;
	struct stat st;
	if (stat(p, &st) != 0 || !S_ISREG(st.st_mode))
		return NULL;
	char *rp = realpath(p, NULL);
	return rp ? rp : xstrdup(p);
}

char *pwall_mira_active(void) {
	char *home = env_nonempty("HOME");
	char *roots[3] = { NULL, NULL, NULL };
	int n = 0;
	roots[n++] = env_nonempty("XDG_CACHE_HOME");
	if (home) {
		roots[n++] = path_join(home, ".cache-mango");
		roots[n++] = path_join(home, ".cache");
	}
	char *found = NULL;
	for (int i = 0; i < n && !found; i++) {
		if (!roots[i])
			continue;
		char *p = path_join(roots[i], "mango-theme/wallpaper");
		if (!p)
			continue;
		char *raw = read_file(p, 8192, NULL);
		free(p);
		if (!raw)
			continue;
		char *t = trim_inplace(raw);
		if (*t)
			found = existing_regular(t);
		free(raw);
	}
	for (int i = 0; i < n; i++)
		free(roots[i]);
	free(home);
	if (found)
		return found;

	/* Fall back to Mira's own last-known wallpaper in status.json. */
	struct pwall_mira_state ms;
	pwall_mira_read_status(&ms);
	if (ms.wallpaper)
		found = existing_regular(ms.wallpaper);
	pwall_mira_state_free(&ms);
	return found;
}

bool pwall_mira_live_active(void) {
	char *dir = pwall_mira_cache_dir();
	if (!dir)
		return false;
	char *pp = path_join(dir, "live.pid");
	free(dir);
	if (!pp)
		return false;
	char *raw = read_file(pp, 64, NULL);
	free(pp);
	if (!raw)
		return false;
	char *t = trim_inplace(raw);
	long pid = strtol(t, NULL, 10);
	free(raw);
	if (pid <= 1 || pid == (long)getpid() || pid > 2147483647L)
		return false;
	char cp[64];
	snprintf(cp, sizeof(cp), "/proc/%ld/cmdline", pid);
	size_t len = 0;
	char *data = read_file(cp, 2048, &len);
	if (!data)
		return false;
	bool is_atlas = false, is_live = false;
	size_t off = 0;
	bool first = true;
	while (off < len) {
		const char *arg = data + off;
		size_t alen = strlen(arg);
		if (first) {
			const char *base = strrchr(arg, '/');
			base = base ? base + 1 : arg;
			if (strcmp(base, "atlas-bg") == 0 || strcmp(base, "Mira") == 0)
				is_atlas = true;
			first = false;
		} else if (strcmp(arg, "--live") == 0) {
			is_live = true;
		}
		off += alen + 1;
	}
	free(data);
	return is_atlas && is_live;
}

/* ------------------------------------------------------------ library scan */

bool pwall_is_image_name(const char *path) {
	if (!path)
		return false;
	const char *dot = strrchr(path, '.');
	if (!dot || !dot[1])
		return false;
	static const char *const exts[] = {
		".png", ".jpg", ".jpeg", ".webp", ".bmp", ".tif", ".tiff", ".gif", NULL
	};
	for (int i = 0; exts[i]; i++)
		if (strcasecmp(dot, exts[i]) == 0)
			return true;
	return false;
}

struct scan_list {
	char **items;
	int count;
	int cap;
	int limit;
};

static void scan_dir(const char *root, const char *rel, int depth, struct scan_list *out) {
	if (out->count >= out->limit)
		return;
	char *abs = *rel ? path_join(root, rel) : xstrdup(root);
	if (!abs)
		return;
	DIR *d = opendir(abs);
	if (!d) {
		free(abs);
		return;
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (out->count >= out->limit)
			break;
		if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0)
			continue;
		if (de->d_name[0] == '.')
			continue;
		char *child_rel = *rel ? xasprintf("%s/%s", rel, de->d_name) : xstrdup(de->d_name);
		char *child_abs = path_join(root, child_rel);
		if (!child_rel || !child_abs) {
			free(child_rel);
			free(child_abs);
			continue;
		}
		struct stat st;
		if (lstat(child_abs, &st) == 0) {
			if (S_ISDIR(st.st_mode) && depth < 3) {
				scan_dir(root, child_rel, depth + 1, out);
			} else if (S_ISREG(st.st_mode) && pwall_is_image_name(child_abs)) {
				if (out->count >= out->cap) {
					int nc = out->cap ? out->cap * 2 : 64;
					char **ni = realloc(out->items, (size_t)nc * sizeof(char *));
					if (ni) {
						out->items = ni;
						out->cap = nc;
					}
				}
				if (out->count < out->cap)
					out->items[out->count++] = xstrdup(child_abs);
			}
		}
		free(child_rel);
		free(child_abs);
	}
	closedir(d);
	free(abs);
}

static int cmp_str(const void *a, const void *b) {
	const char *const *x = a, *const *y = b;
	return strcmp(*x, *y);
}

int pwall_png_dimensions(const char *path, int *w, int *h) {
	if (w) *w = 0;
	if (h) *h = 0;
	if (!path || !*path)
		return -1;
	int fd = open(path, O_RDONLY | O_CLOEXEC | O_NOFOLLOW);
	if (fd < 0)
		return -1;
	unsigned char hdr[24];
	size_t got = 0;
	while (got < sizeof(hdr)) {
		ssize_t n = read(fd, hdr + got, sizeof(hdr) - got);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			close(fd);
			return -1;
		}
		if (n == 0)
			break;
		got += (size_t)n;
	}
	close(fd);
	static const unsigned char sig[8] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	if (got < sizeof(hdr) || memcmp(hdr, sig, 8) != 0 ||
			memcmp(hdr + 12, "IHDR", 4) != 0)
		return -1;
	/* IHDR length must be 13 for a valid PNG. */
	if (hdr[8] != 0 || hdr[9] != 0 || hdr[10] != 0 || hdr[11] != 13)
		return -1;
	unsigned long pw = ((unsigned long)hdr[16] << 24) | ((unsigned long)hdr[17] << 16) |
		((unsigned long)hdr[18] << 8) | hdr[19];
	unsigned long ph = ((unsigned long)hdr[20] << 24) | ((unsigned long)hdr[21] << 16) |
		((unsigned long)hdr[22] << 8) | hdr[23];
	if (pw == 0 || ph == 0 || pw > 0x7fffffffUL || ph > 0x7fffffffUL)
		return 0;
	if (w) *w = (int)pw;
	if (h) *h = (int)ph;
	return (pw <= (unsigned long)PWALL_IMAGE_MAX_DIM &&
		ph <= (unsigned long)PWALL_IMAGE_MAX_DIM) ? 1 : 0;
}

char **pwall_scan_images(const char *root, int max_files, int *count) {
	if (count)
		*count = 0;
	if (!root || !*root)
		return NULL;
	if (max_files <= 0)
		max_files = 5000;
	struct scan_list sl = { .items = NULL, .count = 0, .cap = 0, .limit = max_files };
	scan_dir(root, "", 0, &sl);
	if (sl.count > 1)
		qsort(sl.items, (size_t)sl.count, sizeof(char *), cmp_str);
	if (count)
		*count = sl.count;
	return sl.items;
}

void pwall_list_free(char **list, int count) {
	if (!list)
		return;
	for (int i = 0; i < count; i++)
		free(list[i]);
	free(list);
}
