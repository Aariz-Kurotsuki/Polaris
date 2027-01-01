#include "theme.h"
#include "config.h"
#include "util.h"
#include "log.h"
#include "wallpaper.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define THEME_MAX_FILE (64 * 1024)
#define THEME_MAX_STATE (64)

struct ptheme_builtin {
	const char *name;
	uint32_t bg, bg_alt, fg, fg_dim, accent, urgent, border, selection;
};

/* Appearance bases. */
static const struct ptheme_builtin base_white = {
	"white", 0xf6f7f9ff, 0xeceef2ff, 0x1d2129ff, 0x5c6472ff,
	0x2f6fedff, 0xd92d4bff, 0xd7dbe3ff, 0xd9e4fbff
};
static const struct ptheme_builtin base_black = {
	"black", 0x0e1014ff, 0x171a21ff, 0xeef0f4ff, 0x949badff,
	0x7aa2f7ff, 0xf7768eff, 0x262b36ff, 0x232d45ff
};

/* Palettes ("pellets"). "default" follows the White/Black base; every other
 * palette carries its own light and dark colour sets. Order is display order. */
struct ptheme_palette {
	const char *name;
	const char *label;
	struct ptheme_builtin light;
	struct ptheme_builtin dark;
};

static const struct ptheme_palette palettes[] = {
	{ "default", "Default", { NULL }, { NULL } },
	{ "cobalt", "Cobalt",
	  { "cobalt", 0xf7f9fdff, 0xe8eef8ff, 0x142033ff, 0x526582ff,
	    0x1b4ed8ff, 0xd6334fff, 0xcfdcf1ff, 0xd3e2fcff },
	  { "cobalt", 0x0a1424ff, 0x11223aff, 0xe8f1ffff, 0x8ba6c9ff,
	    0x3d8bfdff, 0xff6b81ff, 0x1f3a5fff, 0x1b3f6eff } },
	{ "bloom", "Bloom",
	  { "bloom", 0xfdf7fdff, 0xf2e1f4ff, 0x3d1545ff, 0x8a5a8fff,
	    0xdb2777ff, 0xe11d48ff, 0xead2ecff, 0xf6d5e8ff },
	  { "bloom", 0x1a151fff, 0x251d2cff, 0xf9f5fbff, 0xc3a9c9ff,
	    0xf472b6ff, 0xfb7185ff, 0x3a2c44ff, 0x452a4fff } },
	{ "ember", "Ember",
	  { "ember", 0xfdf9f4ff, 0xf5ebddff, 0x2b2117ff, 0x7a6650ff,
	    0xd97706ff, 0xdc2626ff, 0xecdcc6ff, 0xfbe3c2ff },
	  { "ember", 0x17130eff, 0x221c15ff, 0xf7f1e8ff, 0xb3a38fff,
	    0xf59e0bff, 0xf87171ff, 0x3a2f22ff, 0x45351fff } },
	{ "moss", "Moss",
	  { "moss", 0xf6faf5ff, 0xe6f0e4ff, 0x1b2a1cff, 0x5b6f5dff,
	    0x16803cff, 0xd33a3aff, 0xd3e3d0ff, 0xcfe8d3ff },
	  { "moss", 0x0d1510ff, 0x15221aff, 0xeef6efff, 0x90a894ff,
	    0x4ade80ff, 0xf87171ff, 0x23382bff, 0x1f4230ff } },
	{ "deepblack", "Deep Black",
	  { "deepblack", 0xf2f2f2ff, 0xe4e4e4ff, 0x0a0a0aff, 0x555555ff,
	    0x111111ff, 0xd92626ff, 0xc8c8c8ff, 0xd6d6d6ff },
	  { "deepblack", 0x000000ff, 0x0b0b0bff, 0xf5f5f5ff, 0x9b9b9bff,
	    0xf5f5f5ff, 0xff4d4dff, 0x1e1e1eff, 0x242424ff } },
	/* Deep Red: the lock backdrop fallback (#380808) as a selectable palette.
	 * The dark selection colour is exactly that fallback; the accent is a
	 * brighter deep red so text stays readable on the near-black red surface. */
	{ "deepred", "Deep Red",
	  { "deepred", 0xfdf6f6ff, 0xf5e4e4ff, 0x2b0e0eff, 0x7d5656ff,
	    0xa8181fff, 0xc62828ff, 0xe8c7c7ff, 0xf3d2d2ff },
	  { "deepred", 0x110505ff, 0x1a0808ff, 0xf6ebebff, 0xb59a9aff,
	    0xd9363eff, 0xff7a7aff, 0x3d1414ff, 0x380808ff } },
};
#define THEME_NPALETTE ((int)(sizeof(palettes) / sizeof(palettes[0])))

static void builtin_copy(struct ptheme *t, const struct ptheme_builtin *b) {
	if (!t || !b)
		return;
	memset(t, 0, sizeof(*t));
	snprintf(t->name, sizeof(t->name), "%s", b->name ? b->name : "black");
	t->bg = b->bg;
	t->bg_alt = b->bg_alt;
	t->fg = b->fg;
	t->fg_dim = b->fg_dim;
	t->accent = b->accent;
	t->urgent = b->urgent;
	t->border = b->border;
	t->selection = b->selection;
}

void ptheme_defaults(struct ptheme *t) {
	/* Black base. */
	if (t)
		builtin_copy(t, &base_black);
}

/* ------------------------------------------------------------ system scheme */

static char *system_appearance_path(void) {
	char *dir = polaris_state_dir();
	if (!dir)
		return NULL;
	char *p = path_join(dir, "system-appearance");
	free(dir);
	return p;
}

bool ptheme_set_system_appearance(const char *scheme) {
	if (!scheme)
		return false;
	const char *norm = NULL;
	if (strcasecmp(scheme, "light") == 0 || strcasecmp(scheme, "white") == 0)
		norm = "light\n";
	else if (strcasecmp(scheme, "dark") == 0 || strcasecmp(scheme, "black") == 0)
		norm = "dark\n";
	if (!norm)
		return false;
	char *dir = polaris_state_dir();
	if (!dir)
		return false;
	(void)mkdir_p(dir, 0700);
	free(dir);
	char *path = system_appearance_path();
	if (!path)
		return false;
	bool ok = write_file_atomic_str(path, norm);
	free(path);
	return ok;
}

const char *ptheme_system_base(void) {
	const char *env = getenv("POLARIS_SYSTEM_APPEARANCE");
	if (env && *env) {
		if (strcasecmp(env, "light") == 0 || strcasecmp(env, "white") == 0)
			return "white";
		if (strcasecmp(env, "dark") == 0 || strcasecmp(env, "black") == 0)
			return "black";
	}
	char *path = system_appearance_path();
	if (path) {
		size_t len = 0;
		char *data = read_file(path, THEME_MAX_STATE, &len);
		free(path);
		if (data) {
			char *v = trim_inplace(data);
			const char *base = NULL;
			if (strcasecmp(v, "light") == 0 || strcasecmp(v, "white") == 0)
				base = "white";
			else if (strcasecmp(v, "dark") == 0 || strcasecmp(v, "black") == 0)
				base = "black";
			free(data);
			if (base)
				return base;
		}
	}
	return "black";
}

/* ------------------------------------------------------------ bases/palettes */

bool ptheme_base(struct ptheme *t, const char *name) {
	if (!t)
		return false;
	if (!name || !*name)
		name = "system";
	if (strcasecmp(name, "white") == 0) {
		builtin_copy(t, &base_white);
		return true;
	}
	if (strcasecmp(name, "black") == 0) {
		builtin_copy(t, &base_black);
		return true;
	}
	if (strcasecmp(name, "system") == 0) {
		builtin_copy(t, strcmp(ptheme_system_base(), "white") == 0 ? &base_white : &base_black);
		return true;
	}
	return false;
}

bool ptheme_config_dark(const struct pconfig *cfg) {
	if (!cfg)
		return true;
	if (strcasecmp(cfg->theme, "white") == 0)
		return false;
	if (strcasecmp(cfg->theme, "black") == 0)
		return true;
	return strcmp(ptheme_system_base(), "black") == 0;
}

int ptheme_palette_count(void) {
	return THEME_NPALETTE;
}

const char *ptheme_palette_name(int idx) {
	if (idx < 0 || idx >= THEME_NPALETTE)
		return NULL;
	return palettes[idx].name;
}

const char *ptheme_palette_label(int idx) {
	if (idx < 0 || idx >= THEME_NPALETTE)
		return NULL;
	return palettes[idx].label;
}

bool ptheme_palette_apply(struct ptheme *t, const char *palette, bool dark) {
	if (!t)
		return false;
	const char *name = (palette && *palette) ? palette : "default";
	for (int i = 0; i < THEME_NPALETTE; i++) {
		if (strcasecmp(palettes[i].name, name) != 0)
			continue;
		if (i == 0) {
			/* Default palette follows the base appearance. */
			builtin_copy(t, dark ? &base_black : &base_white);
		} else {
			builtin_copy(t, dark ? &palettes[i].dark : &palettes[i].light);
		}
		return true;
	}
	return false;
}

/* ------------------------------------------------------------ files */

bool ptheme_parse_color(const char *s, uint32_t fallback, uint32_t *out) {
	(void)fallback;
	if (!s || !out)
		return false;
	while (*s && isspace((unsigned char)*s))
		s++;
	if (*s != '#')
		return false;
	s++;
	size_t n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		n--;
	if (n != 6 && n != 8)
		return false;
	uint32_t v = 0;
	for (size_t i = 0; i < n; i++) {
		int c = s[i];
		uint32_t d;
		if (c >= '0' && c <= '9') d = (uint32_t)(c - '0');
		else if (c >= 'a' && c <= 'f') d = (uint32_t)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') d = (uint32_t)(c - 'A' + 10);
		else return false;
		v = (v << 4) | d;
	}
	if (n == 6)
		v = (v << 8) | 0xff;
	*out = v;
	return true;
}

void ptheme_rgba(uint32_t color, double *r, double *g, double *b, double *a) {
	/* Colours are stored as 0xRRGGBBAA (#rrggbbaa). */
	if (r) *r = ((color >> 24) & 0xff) / 255.0;
	if (g) *g = ((color >> 16) & 0xff) / 255.0;
	if (b) *b = ((color >> 8) & 0xff) / 255.0;
	if (a) *a = (color & 0xff) / 255.0;
}

bool ptheme_load_file(struct ptheme *t, const char *path) {
	if (!t || !path)
		return false;
	ptheme_defaults(t);
	size_t len = 0;
	char *data = read_file(path, THEME_MAX_FILE, &len);
	if (!data)
		return false;
	char *p = data;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *line = trim_inplace(p);
		if (*line && *line != '#') {
			char *eq = strchr(line, '=');
			if (eq) {
				*eq = 0;
				char *k = trim_inplace(line);
				char *v = trim_inplace(eq + 1);
				if (strcmp(k, "name") == 0) {
					snprintf(t->name, sizeof(t->name), "%s", v);
				} else {
					uint32_t *slot = NULL;
					if (strcmp(k, "background") == 0) slot = &t->bg;
					else if (strcmp(k, "background_alt") == 0) slot = &t->bg_alt;
					else if (strcmp(k, "foreground") == 0) slot = &t->fg;
					else if (strcmp(k, "foreground_dim") == 0) slot = &t->fg_dim;
					else if (strcmp(k, "accent") == 0) slot = &t->accent;
					else if (strcmp(k, "urgent") == 0) slot = &t->urgent;
					else if (strcmp(k, "border") == 0) slot = &t->border;
					else if (strcmp(k, "selection") == 0) slot = &t->selection;
					if (slot) {
						uint32_t c;
						if (ptheme_parse_color(v, *slot, &c))
							*slot = c;
						else
							LOG_WARN("theme: bad colour '%s' for %s", v, k);
					}
				}
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	return true;
}

bool ptheme_load(struct ptheme *t, const char *name) {
	if (!t)
		return false;
	if (!name || !*name)
		name = "black";
	if (strchr(name, '/') != NULL)
		return ptheme_load_file(t, name);
	if (strcasecmp(name, "white") == 0 || strcasecmp(name, "black") == 0 ||
	    strcasecmp(name, "system") == 0)
		return ptheme_base(t, name);
	/* A user copy in themes/<name> overrides a built-in palette preset. */
	char *dir = polaris_config_dir();
	char *themes = dir ? path_join(dir, "themes") : NULL;
	char *file = themes ? path_join(themes, name) : NULL;
	bool ok = file && ptheme_load_file(t, file);
	free(file);
	free(themes);
	free(dir);
	if (ok) {
		snprintf(t->name, sizeof(t->name), "%s", name);
		return true;
	}
	/* Built-in palette presets load in their dark variant (a concrete theme
	 * colour set); ptheme_palette_apply() is the light/dark-aware API. */
	for (int i = 1; i < THEME_NPALETTE; i++) {
		if (strcasecmp(palettes[i].name, name) == 0) {
			builtin_copy(t, &palettes[i].dark);
			snprintf(t->name, sizeof(t->name), "%s", palettes[i].name);
			return true;
		}
	}
	if (strcasecmp(name, "default") == 0) {
		builtin_copy(t, &base_black);
		return true;
	}
	return false;
}

/* Text over the blurred backdrop is slightly harder to read than over a flat
 * tint, so built-in themes lift primary/secondary text toward the contrast
 * extreme while glass is on. Custom theme files keep their exact colours. */
static uint32_t theme_lift_channel(uint32_t c, bool dark, double amount) {
	int v = (int)((c >> 24) & 0xff);
	int delta = dark ? (int)lround((255 - v) * amount) : -(int)lround(v * amount);
	v += delta;
	if (v < 0)
		v = 0;
	if (v > 255)
		v = 255;
	return ((uint32_t)v << 24) | (c & 0x00ffffffu);
}

static void apply_glass_text_lift(struct ptheme *t, bool dark, bool glass) {
	if (!t || !glass)
		return;
	t->fg = theme_lift_channel(t->fg, dark, 0.22);
	t->fg_dim = theme_lift_channel(t->fg_dim, dark, 0.22);
}

static double wp_lum(double r, double g, double b);
static double wp_contrast(double l1, double l2);

/* Blends over (accent) onto under (the surface) at alpha 0..1. */
static uint32_t theme_blend(uint32_t over, uint32_t under, double alpha) {
	double o[4], u[4];
	ptheme_rgba(over, &o[0], &o[1], &o[2], &o[3]);
	ptheme_rgba(under, &u[0], &u[1], &u[2], &u[3]);
	double a = alpha < 0.0 ? 0.0 : (alpha > 1.0 ? 1.0 : alpha);
	double r = o[0] * a + u[0] * (1.0 - a);
	double g = o[1] * a + u[1] * (1.0 - a);
	double b = o[2] * a + u[2] * (1.0 - a);
	return ((uint32_t)lround(r * 255.0) << 24) |
		((uint32_t)lround(g * 255.0) << 16) |
		((uint32_t)lround(b * 255.0) << 8) | 0xffu;
}

/* Text/icon ink that stays readable on an accent-filled control: picks near
 * black or white, whichever has the higher WCAG contrast against bg. */
uint32_t ptheme_ink_on(uint32_t bg) {
	double r, g, b, a;
	ptheme_rgba(bg, &r, &g, &b, &a);
	double l = wp_lum(r, g, b);
	double on_dark = wp_contrast(l, wp_lum(0x0e / 255.0, 0x10 / 255.0, 0x14 / 255.0));
	double on_light = wp_contrast(l, 1.0);
	if (on_light >= on_dark)
		return 0xffffffffu;
	return 0x0e1014ffu;
}

/* Selection/hover tint always follows the (final) accent so buttons,
 * toggles, tabs and hover states use the accent for built-in palettes too,
 * not just for a custom shell accent hex. */
static void theme_derive_selection(struct ptheme *t) {
	if (!t) return;
	double br, bg2, bb, ba;
	ptheme_rgba(t->bg, &br, &bg2, &bb, &ba);
	double lum = wp_lum(br, bg2, bb);
	t->selection = theme_blend(t->accent, t->bg, lum < 0.25 ? 0.24 : 0.15);
}

static void apply_accent_override(struct ptheme *t, const char *accent) {
	if (!t || !accent || !accent[0])
		return;
	const char *h = accent;
	if (*h == '#')
		h++;
	if (strlen(h) != 6)
		return;
	unsigned v = 0;
	for (int i = 0; i < 6; i++) {
		char c = h[i];
		unsigned d;
		if (c >= '0' && c <= '9') d = (unsigned)(c - '0');
		else if (c >= 'a' && c <= 'f') d = (unsigned)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F') d = (unsigned)(c - 'A' + 10);
		else return;
		v = (v << 4) | d;
	}
	t->accent = (v << 8) | 0xffu;
	/* Selections are a tint of the accent over the surface, so a custom accent
	 * flows through hover/selection highlights across every shell surface
	 * while keeping foreground text readable. */
	double br, bg, bb, ba;
	ptheme_rgba(t->bg, &br, &bg, &bb, &ba);
	double lum = wp_lum(br, bg, bb);
	t->selection = theme_blend(t->accent, t->bg, lum < 0.25 ? 0.24 : 0.15);
}

static void load_resolved(struct ptheme *t, bool dark, const char *palette,
		bool glass, const char *accent) {
	const char *pal = (palette && palette[0]) ? palette : "default";
	if (strcasecmp(pal, "default") == 0) {
		builtin_copy(t, dark ? &base_black : &base_white);
		apply_glass_text_lift(t, dark, glass);
		apply_accent_override(t, accent); theme_derive_selection(t);
		return;
	}
	/* Built-in palettes win over same-named user files (the pellets list only
	 * offers user files for non-built-in names). */
	if (ptheme_palette_apply(t, pal, dark)) {
		apply_glass_text_lift(t, dark, glass);
		apply_accent_override(t, accent); theme_derive_selection(t);
		return;
	}
	if (strchr(pal, '/') == NULL) {
		char *dir = polaris_config_dir();
		char *themes = dir ? path_join(dir, "themes") : NULL;
		char *file = themes ? path_join(themes, pal) : NULL;
		bool ok = file && ptheme_load_file(t, file);
		free(file);
		free(themes);
		free(dir);
		if (ok) {
			snprintf(t->name, sizeof(t->name), "%s", pal);
			apply_accent_override(t, accent); theme_derive_selection(t);
			return;
		}
	}
	/* Unknown palette: fall back to the base theme. */
	builtin_copy(t, dark ? &base_black : &base_white);
	apply_glass_text_lift(t, dark, glass);
	apply_accent_override(t, accent); theme_derive_selection(t);
}

/* ------------------------------------------------- wallpaper-derived theme */

#define WP_SAMPLE 64
#define WP_HUE_BUCKETS 24
#define WP_CACHE_VERSION 2

static uint64_t wp_fnv1a(const char *s) {
	uint64_t h = 1469598103934665603ULL;
	for (; s && *s; s++) {
		h ^= (unsigned char)*s;
		h *= 1099511628211ULL;
	}
	return h;
}

static void wp_expand_path(const char *in, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!in || !*in)
		return;
	if (in[0] == '~' && in[1] == '/') {
		const char *home = getenv("HOME");
		if (home && *home)
			snprintf(out, cap, "%s/%s", home, in + 2);
		else
			snprintf(out, cap, "%s", in);
	} else {
		snprintf(out, cap, "%s", in);
	}
}

static bool wp_cache_file(const char *path, const char *accent, char *out,
		size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	char meta[1800];
	struct stat st;
	if (path && *path && stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
		snprintf(meta, sizeof(meta), "%d|%s|%lld|%ld|%lld|%s",
			WP_CACHE_VERSION, path, (long long)st.st_mtim.tv_sec,
			(long)st.st_mtim.tv_nsec, (long long)st.st_size,
			accent && *accent ? accent : "");
	} else {
		snprintf(meta, sizeof(meta), "%d|builtin|%s", WP_CACHE_VERSION,
			accent && *accent ? accent : "");
	}
	uint64_t h = wp_fnv1a(meta);
	char *dir = polaris_cache_dir();
	if (!dir)
		return false;
	bool ok = mkdir_p(dir, 0700);
	if (ok)
		snprintf(out, cap, "%s/wallpaper-theme-%016llx.theme", dir,
			(unsigned long long)h);
	free(dir);
	return ok && out[0];
}

static unsigned hex32_or(const char *s, unsigned fallback) {
	if (!s || !*s)
		return fallback;
	char *end = NULL;
	unsigned long v = strtoul(s, &end, 16);
	if (!end || *end || v > 0xffffffffUL)
		return fallback;
	return (unsigned)v;
}

static bool wp_cache_read(const char *path, const char *accent,
		struct ptheme *t) {
	char file[1024];
	if (!wp_cache_file(path, accent, file, sizeof(file)))
		return false;
	char *data = read_file(file, 2048, NULL);
	if (!data)
		return false;
	struct ptheme tmp;
	memset(&tmp, 0, sizeof(tmp));
	bool seen_bg = false, seen_fg = false, seen_accent = false;
	bool seen_bg_alt = false, seen_fg_dim = false, seen_urgent = false;
	bool seen_border = false, seen_selection = false;
	bool valid = true;
	char *save = NULL;
	for (char *line = strtok_r(data, "\n", &save); line;
			line = strtok_r(NULL, "\n", &save)) {
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = 0;
		const char *k = line, *v = eq + 1;
		if (strcmp(k, "version") == 0) {
			if (strcmp(v, "1") != 0 && strcmp(v, "2") != 0)
				valid = false;
		} else if (strcmp(k, "bg") == 0) {
			tmp.bg = hex32_or(v, 0); seen_bg = true;
		} else if (strcmp(k, "bg_alt") == 0) {
			tmp.bg_alt = hex32_or(v, 0); seen_bg_alt = true;
		} else if (strcmp(k, "fg") == 0) {
			tmp.fg = hex32_or(v, 0); seen_fg = true;
		} else if (strcmp(k, "fg_dim") == 0) {
			tmp.fg_dim = hex32_or(v, 0); seen_fg_dim = true;
		} else if (strcmp(k, "accent") == 0) {
			tmp.accent = hex32_or(v, 0); seen_accent = true;
		} else if (strcmp(k, "urgent") == 0) {
			tmp.urgent = hex32_or(v, 0); seen_urgent = true;
		} else if (strcmp(k, "border") == 0) {
			tmp.border = hex32_or(v, 0); seen_border = true;
		} else if (strcmp(k, "selection") == 0) {
			tmp.selection = hex32_or(v, 0); seen_selection = true;
		}
	}
	free(data);
	if (!valid || !seen_bg || !seen_bg_alt || !seen_fg || !seen_fg_dim ||
			!seen_accent || !seen_urgent || !seen_border || !seen_selection)
		return false;
	snprintf(tmp.name, sizeof(tmp.name), "wallpaper");
	*t = tmp;
	return true;
}

static void wp_cache_write(const struct ptheme *t, const char *path,
		const char *accent) {
	char file[1024];
	if (!t || !wp_cache_file(path, accent, file, sizeof(file)))
		return;
	char buf[512];
	snprintf(buf, sizeof(buf),
		"version=%d\nbg=%08x\nbg_alt=%08x\nfg=%08x\nfg_dim=%08x\n"
		"accent=%08x\nurgent=%08x\nborder=%08x\nselection=%08x\n",
		WP_CACHE_VERSION, t->bg, t->bg_alt, t->fg, t->fg_dim, t->accent,
		t->urgent, t->border, t->selection);
	(void)write_file_atomic_nosync_str(file, buf);
}

static double wp_lin(double c) {
	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}

static double wp_lum(double r, double g, double b) {
	return 0.2126 * wp_lin(r) + 0.7152 * wp_lin(g) + 0.0722 * wp_lin(b);
}

static double wp_contrast(double l1, double l2) {
	double hi = l1 > l2 ? l1 : l2;
	double lo = l1 > l2 ? l2 : l1;
	return (hi + 0.05) / (lo + 0.05);
}

static void wp_rgb_to_hsv(double r, double g, double b, double *h,
		double *s, double *v) {
	double mx = fmax(r, fmax(g, b)), mn = fmin(r, fmin(g, b));
	double d = mx - mn;
	*v = mx;
	*s = mx > 0.0001 ? d / mx : 0.0;
	if (d < 0.0001) {
		*h = 0.0;
		return;
	}
	if (mx == r)
		*h = 60.0 * fmod((g - b) / d, 6.0);
	else if (mx == g)
		*h = 60.0 * ((b - r) / d + 2.0);
	else
		*h = 60.0 * ((r - g) / d + 4.0);
	if (*h < 0.0)
		*h += 360.0;
}

static void wp_hsv_to_rgb(double h, double s, double v, double *r,
		double *g, double *b) {
	h = fmod(h, 360.0);
	if (h < 0.0)
		h += 360.0;
	double c = v * s;
	double x = c * (1.0 - fabs(fmod(h / 60.0, 2.0) - 1.0));
	double m = v - c;
	double r1 = 0, g1 = 0, b1 = 0;
	if (h < 60.0) { r1 = c; g1 = x; }
	else if (h < 120.0) { r1 = x; g1 = c; }
	else if (h < 180.0) { g1 = c; b1 = x; }
	else if (h < 240.0) { g1 = x; b1 = c; }
	else if (h < 300.0) { r1 = x; b1 = c; }
	else { r1 = c; b1 = x; }
	*r = r1 + m; *g = g1 + m; *b = b1 + m;
}

static uint32_t wp_pack(double r, double g, double b) {
	int R = (int)lround(fmin(1.0, fmax(0.0, r)) * 255.0);
	int G = (int)lround(fmin(1.0, fmax(0.0, g)) * 255.0);
	int B = (int)lround(fmin(1.0, fmax(0.0, b)) * 255.0);
	return ((uint32_t)R << 24) | ((uint32_t)G << 16) | ((uint32_t)B << 8) | 0xffu;
}

static void wp_ensure_contrast(double *r, double *g, double *b, double bglum,
		bool dark, double target) {
	double h, s, v;
	wp_rgb_to_hsv(*r, *g, *b, &h, &s, &v);
	for (int i = 0; i < 40 && wp_contrast(wp_lum(*r, *g, *b), bglum) < target; i++) {
		v += dark ? 0.04 : -0.04;
		v = fmin(1.0, fmax(0.0, v));
		wp_hsv_to_rgb(h, s, v, r, g, b);
	}
}

bool ptheme_wallpaper_from_surface(struct ptheme *t, const char *path,
		cairo_surface_t *img, const char *accent_override) {
	if (!t || !img || cairo_image_surface_get_width(img) < 1 ||
			cairo_image_surface_get_height(img) < 1)
		return false;
	cairo_format_t fmt = cairo_image_surface_get_format(img);
	if (fmt != CAIRO_FORMAT_ARGB32 && fmt != CAIRO_FORMAT_RGB24)
		return false;
	cairo_surface_flush(img);
	const unsigned char *data = cairo_image_surface_get_data(img);
	if (!data)
		return false;
	int iw = cairo_image_surface_get_width(img);
	int ih = cairo_image_surface_get_height(img);
	int stride = cairo_image_surface_get_stride(img);
	double sum_r = 0, sum_g = 0, sum_b = 0, sum_w = 0, sum_lum = 0;
	double br[WP_HUE_BUCKETS] = {0}, bg[WP_HUE_BUCKETS] = {0};
	double bb[WP_HUE_BUCKETS] = {0}, bw[WP_HUE_BUCKETS] = {0};
	int cols = iw < WP_SAMPLE ? iw : WP_SAMPLE;
	int rows = ih < WP_SAMPLE ? ih : WP_SAMPLE;
	for (int sy = 0; sy < rows; sy++) {
		int y = (int)(((double)sy + 0.5) * (double)ih / (double)rows);
		if (y >= ih) y = ih - 1;
		for (int sx = 0; sx < cols; sx++) {
			int x = (int)(((double)sx + 0.5) * (double)iw / (double)cols);
			if (x >= iw) x = iw - 1;
			const unsigned char *p = data + (size_t)y * (size_t)stride +
				(size_t)x * 4u;
			double b = (double)p[0] / 255.0;
			double g = (double)p[1] / 255.0;
			double r = (double)p[2] / 255.0;
			double a = (double)p[3] / 255.0;
			if (fmt == CAIRO_FORMAT_ARGB32 && a < 1.0) {
				if (a <= 0.0001)
					continue;
				r /= a; g /= a; b /= a;
				r = fmin(1.0, r); g = fmin(1.0, g); b = fmin(1.0, b);
			}
			/* Composite transparent pixels over a neutral dark base so a
			 * mostly transparent image still yields a usable palette. */
			if (fmt == CAIRO_FORMAT_ARGB32 && a < 1.0) {
				r = r * a + 0.06 * (1.0 - a);
				g = g * a + 0.07 * (1.0 - a);
				b = b * a + 0.09 * (1.0 - a);
			}
			sum_r += r; sum_g += g; sum_b += b; sum_w += 1.0;
			sum_lum += wp_lum(r, g, b);
			double h, sat, val;
			wp_rgb_to_hsv(r, g, b, &h, &sat, &val);
			if (sat > 0.08 && val > 0.08) {
				int bi = (int)(h / 360.0 * WP_HUE_BUCKETS);
				bi = bi < 0 ? 0 : (bi >= WP_HUE_BUCKETS ? WP_HUE_BUCKETS - 1 : bi);
				double w = sat * sat * val;
				br[bi] += r * w; bg[bi] += g * w; bb[bi] += b * w;
				bw[bi] += w;
			}
		}
	}
	if (sum_w < 1.0)
		return false;
	double avgr = sum_r / sum_w, avgg = sum_g / sum_w, avgb = sum_b / sum_w;
	double avglum = sum_lum / sum_w;
	bool dark = avglum < 0.38;
	double r, g, b, bg_r, bg_g, bg_b;
	if (dark) {
		bg_r = avgr * 0.16 + 0.035;
		bg_g = avgg * 0.16 + 0.040;
		bg_b = avgb * 0.16 + 0.050;
		double l = wp_lum(bg_r, bg_g, bg_b);
		if (l > 0.085) {
			double k = 0.075 / l;
			bg_r *= k; bg_g *= k; bg_b *= k;
		}
		bg_r = fmin(0.16, fmax(0.02, bg_r));
		bg_g = fmin(0.16, fmax(0.02, bg_g));
		bg_b = fmin(0.20, fmax(0.025, bg_b));
		r = 0.94; g = 0.96; b = 0.99;
	} else {
		bg_r = 0.86 + avgr * 0.10;
		bg_g = 0.86 + avgg * 0.10;
		bg_b = 0.86 + avgb * 0.10;
		double l = wp_lum(bg_r, bg_g, bg_b);
		if (l < 0.86) {
			double k = 0.88 / fmax(0.001, l);
			bg_r = fmin(0.98, bg_r * k);
			bg_g = fmin(0.98, bg_g * k);
			bg_b = fmin(0.98, bg_b * k);
		}
		r = 0.095; g = 0.11; b = 0.145;
	}
	double bg_lum = wp_lum(bg_r, bg_g, bg_b);
	/* Foreground: guarantee AAA-ish primary and AA secondary contrast. */
	double fr = r, fg = g, fb = b;
	wp_ensure_contrast(&fr, &fg, &fb, bg_lum, dark, 7.15);
	double dr = fr, dg = fg, db = fb;
	wp_ensure_contrast(&dr, &dg, &db, bg_lum, dark, 4.65);
	/* Blend secondary text toward the background until it still reads at 4.5:1. */
	for (int i = 0; i < 20; i++) {
		double nr = dr + (bg_r - dr) * 0.04;
		double ng = dg + (bg_g - dg) * 0.04;
		double nb = db + (bg_b - db) * 0.04;
		if (wp_contrast(wp_lum(nr, ng, nb), bg_lum) < 4.55)
			break;
		dr = nr; dg = ng; db = nb;
	}
	/* Accent: dominant vivid hue cluster, lifted/darkened for visibility. */
	int best = -1;
	double bestw = 0;
	for (int i = 0; i < WP_HUE_BUCKETS; i++) {
		if (bw[i] > bestw) { bestw = bw[i]; best = i; }
	}
	double ar = 0.48, ag = 0.64, ab = 0.97;
	if (best >= 0 && bestw > 0.02) {
		ar = br[best] / bw[best];
		ag = bg[best] / bw[best];
		ab = bb[best] / bw[best];
		double h, sat, val;
		wp_rgb_to_hsv(ar, ag, ab, &h, &sat, &val);
		sat = fmax(sat, 0.55);
		val = dark ? fmax(val, 0.72) : fmin(val, 0.62);
		wp_hsv_to_rgb(h, sat, val, &ar, &ag, &ab);
	}
	wp_ensure_contrast(&ar, &ag, &ab, bg_lum, dark, 3.3);
	double ur = dark ? 0.97 : 0.85, ug = dark ? 0.46 : 0.18, ub = dark ? 0.56 : 0.30;
	wp_ensure_contrast(&ur, &ug, &ub, bg_lum, dark, 3.1);
	double brd = 0.22, bsel = 0.30;
	double bgr = bg_r + (fr - bg_r) * brd;
	double bgg = bg_g + (fg - bg_g) * brd;
		double bgb = bg_b + (fb - bg_b) * brd;
	double sr = bg_r + (ar - bg_r) * bsel;
	double sg = bg_g + (ag - bg_g) * bsel;
	double sb = bg_b + (ab - bg_b) * bsel;
	memset(t, 0, sizeof(*t));
	snprintf(t->name, sizeof(t->name), "wallpaper");
	t->bg = wp_pack(bg_r, bg_g, bg_b);
	t->bg_alt = wp_pack(bg_r + (fr - bg_r) * 0.07,
		bg_g + (fg - bg_g) * 0.07, bg_b + (fb - bg_b) * 0.07);
	t->fg = wp_pack(fr, fg, fb);
	t->fg_dim = wp_pack(dr, dg, db);
	t->accent = wp_pack(ar, ag, ab);
	t->urgent = wp_pack(ur, ug, ub);
	t->border = wp_pack(bgr, bgg, bgb);
	t->selection = wp_pack(sr, sg, sb);
	apply_accent_override(t, accent_override);
	wp_cache_write(t, path, accent_override);
	return true;
}

/* Resolves cfg->wallpaper (or Mira's active wallpaper) to an absolute existing
 * regular file. Returns false when neither exists. */
static bool wp_config_path(const struct pconfig *cfg, char *out, size_t cap) {
	out[0] = 0;
	if (cfg && cfg->wallpaper[0] && strcmp(cfg->wallpaper, "default") != 0) {
		char ex[1024];
		wp_expand_path(cfg->wallpaper, ex, sizeof(ex));
		struct stat st;
		if (ex[0] && stat(ex, &st) == 0 && S_ISREG(st.st_mode)) {
			snprintf(out, cap, "%s", ex);
			return true;
		}
	}
	char *mira = pwall_mira_active();
	if (mira) {
		struct stat st;
		if (stat(mira, &st) == 0 && S_ISREG(st.st_mode)) {
			snprintf(out, cap, "%s", mira);
			free(mira);
			return true;
		}
		free(mira);
	}
	return false;
}

bool ptheme_load_wallpaper_config(struct ptheme *t, const struct pconfig *cfg,
		const char *accent_override) {
	if (!t)
		return false;
	char path[1024];
	if (!wp_config_path(cfg, path, sizeof(path)))
		path[0] = 0;
	if (wp_cache_read(path, accent_override, t))
		return true;
	if (!path[0]) {
		/* No configured wallpaper: derive from the built-in sky (small sample). */
		cairo_surface_t *sky = pwall_builtin_surface(96, 54);
		if (!sky)
			return false;
		bool ok = ptheme_wallpaper_from_surface(t, NULL, sky, accent_override);
		cairo_surface_destroy(sky);
		return ok;
	}
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
			(unsigned long long)st.st_size > PWALL_IMAGE_MAX_FILE)
		return false;
	int pw = 0, ph = 0;
	if (pwall_png_dimensions(path, &pw, &ph) != 1 || pw <= 0 || ph <= 0 ||
			pw > 4096 || ph > 4096)
		return false;
	cairo_surface_t *img = cairo_image_surface_create_from_png(path);
	if (!img || cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) {
		if (img) cairo_surface_destroy(img);
		return false;
	}
	bool ok = ptheme_wallpaper_from_surface(t, path, img, accent_override);
	cairo_surface_destroy(img);
	return ok;
}

bool ptheme_config_shell_dark(const struct pconfig *cfg) {
	if (!cfg)
		return true;
	return strcasecmp(cfg->shell_theme, "white") != 0;
}

void ptheme_load_config(struct ptheme *t, const struct pconfig *cfg) {
	if (!t)
		return;
	if (!cfg) {
		ptheme_defaults(t);
		return;
	}
	load_resolved(t, ptheme_config_dark(cfg), cfg->palette, cfg->glass,
		cfg->accent_color);
}

void ptheme_load_shell_config(struct ptheme *t, const struct pconfig *cfg) {
	if (!t)
		return;
	if (!cfg) {
		ptheme_defaults(t);
		return;
	}
	if (strcasecmp(cfg->shell_theme, "wallpaper") == 0) {
		if (ptheme_load_wallpaper_config(t, cfg, cfg->shell_accent_color))
			return;
		/* Never fall back to the system/window theme. If the wallpaper could
		 * not be sampled yet, use the dark palette for readability. */
		load_resolved(t, true, cfg->shell_palette, cfg->shell_glass,
			cfg->shell_accent_color);
		return;
	}
	load_resolved(t, ptheme_config_shell_dark(cfg), cfg->shell_palette,
		cfg->shell_glass, cfg->shell_accent_color);
}


/* Parses a "r,g,b" triple into a Polaris 0xRRGGBBAA colour. */
static bool kde_parse_rgb(const char *v, uint32_t *out) {
	if (!v || !out)
		return false;
	int r = -1, g = -1, b = -1;
	if (sscanf(v, "%d,%d,%d", &r, &g, &b) != 3)
		return false;
	if (r < 0 || r > 255 || g < 0 || g > 255 || b < 0 || b > 255)
		return false;
	*out = ((uint32_t)r << 24) | ((uint32_t)g << 16) | ((uint32_t)b << 8) | 0xffu;
	return true;
}

/* Reads a KDE colour scheme (.colors, the file format behind Plasma's
 * kcm_colors) into a Polaris theme. Mapping: [Colors:View] supplies the
 * surface colours, [Colors:Window] the alternate background, and
 * DecorationFocus/ForegroundActive the accent. Returns false when the file
 * has no usable [Colors:View] section. KDE schemes cannot be applied
 * natively (they are C++/KF6 KCM data), so Polaris imports the colours into
 * a regular Polaris palette file instead. */
bool ptheme_load_kde_colors(struct ptheme *t, const char *path) {
	if (!t || !path)
		return false;
	size_t len = 0;
	char *data = read_file(path, THEME_MAX_FILE, &len);
	if (!data)
		return false;
	ptheme_defaults(t);
	char section[64] = "";
	bool have_view = false;
	char *p = data;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *line = trim_inplace(p);
		if (*line == '[') {
			char *rb = strchr(line, ']');
			if (rb) {
				*rb = 0;
				snprintf(section, sizeof(section), "%s", line + 1);
			}
		} else if (*line && *line != '#' && *line != ';') {
			char *eq = strchr(line, '=');
			if (eq) {
				*eq = 0;
				char *k = trim_inplace(line);
				char *v = trim_inplace(eq + 1);
				uint32_t c;
				bool view = strcmp(section, "Colors:View") == 0;
				bool win = strcmp(section, "Colors:Window") == 0;
				bool btn = strcmp(section, "Colors:Button") == 0;
				if (view && strcmp(k, "BackgroundNormal") == 0 &&
				    kde_parse_rgb(v, &c)) {
					t->bg = c;
					have_view = true;
				} else if (view && strcmp(k, "BackgroundAlternate") == 0 &&
				    kde_parse_rgb(v, &c)) {
					t->bg_alt = c;
				} else if (view && strcmp(k, "ForegroundNormal") == 0 &&
				    kde_parse_rgb(v, &c)) {
					t->fg = c;
				} else if (view && strcmp(k, "ForegroundInactive") == 0 &&
				    kde_parse_rgb(v, &c)) {
					t->fg_dim = c;
				} else if ((view || win || btn) &&
				    strcmp(k, "DecorationFocus") == 0 &&
				    kde_parse_rgb(v, &c)) {
					t->accent = c;
				} else if ((view || win || btn) &&
				    strcmp(k, "ForegroundNegative") == 0 &&
				    kde_parse_rgb(v, &c)) {
					t->urgent = c;
				} else if (win && strcmp(k, "BackgroundNormal") == 0 &&
				    kde_parse_rgb(v, &c) && !have_view) {
					/* Fall back to the window colours only. */
					t->bg = c;
					have_view = true;
				}
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	if (!have_view)
		return false;
	t->border = theme_blend(t->fg, t->bg, 0.16);
	t->selection = theme_blend(t->accent, t->bg, 0.22);
	return true;
}

/* Imports a KDE colour scheme into $XDG_CONFIG_HOME/polaris/themes/<name>,
 * where the normal palette machinery picks it up. The imported name keeps a
 * "kde-" prefix so it can never shadow a built-in palette. Returns the
 * palette name to select, or NULL on failure. */
char *ptheme_import_kde_colors(const char *path) {
	if (!path || !*path)
		return NULL;
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	char name[64];
	snprintf(name, sizeof(name), "kde-%s", base);
	char *dot = strstr(name, ".colors");
	if (dot)
		*dot = 0;
	for (char *q = name; *q; q++)
		if (*q == ' ' || *q == '/' || *q == ':')
			*q = '-';
	struct ptheme t;
	if (!ptheme_load_kde_colors(&t, path))
		return NULL;
	snprintf(t.name, sizeof(t.name), "%s", name);
	char *dir = polaris_config_dir();
	char *tdir = dir ? path_join(dir, "themes") : NULL;
	free(dir);
	if (!tdir)
		return NULL;
	mkdir_p(tdir, 0700);
	char *file = path_join(tdir, name);
	bool ok = file && ptheme_write_file(&t, file);
	free(file);
	free(tdir);
	if (!ok)
		return NULL;
	return strdup(name);
}

bool ptheme_write_file(const struct ptheme *t, const char *path) {
	if (!t || !path || !*path)
		return false;
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "# Polaris theme - one file for bar, launcher, title bars and settings.\n");
	strbuf_appendf(&sb, "name = %s\n", t->name);
	strbuf_appendf(&sb, "background = #%08x\n", (unsigned)t->bg);
	strbuf_appendf(&sb, "background_alt = #%08x\n", (unsigned)t->bg_alt);
	strbuf_appendf(&sb, "foreground = #%08x\n", (unsigned)t->fg);
	strbuf_appendf(&sb, "foreground_dim = #%08x\n", (unsigned)t->fg_dim);
	strbuf_appendf(&sb, "accent = #%08x\n", (unsigned)t->accent);
	strbuf_appendf(&sb, "urgent = #%08x\n", (unsigned)t->urgent);
	strbuf_appendf(&sb, "border = #%08x\n", (unsigned)t->border);
	strbuf_appendf(&sb, "selection = #%08x\n", (unsigned)t->selection);
	bool ok = write_file_atomic(path, sb.data ? sb.data : "", sb.len);
	strbuf_free(&sb);
	return ok;
}

bool ptheme_write_default_file(const char *path) {
	static const char *text =
		"# Example Polaris custom theme. Save as\n"
		"# $XDG_CONFIG_HOME/polaris/themes/<name> and pick it as a palette.\n"
		"name = custom\n"
		"background = #0e1014\n"
		"background_alt = #171a21\n"
		"foreground = #eef0f4\n"
		"foreground_dim = #949bad\n"
		"accent = #7aa2f7\n"
		"urgent = #f7768e\n"
		"border = #262b36\n"
		"selection = #232d45\n";
	return write_file_atomic_str(path, text);
}

/* ------------------------------------------------------------ appearance.json */

char *appearance_path(void) {
	char *dir = polaris_state_dir();
	char *p = path_join(dir, "appearance.json");
	free(dir);
	return p;
}

bool appearance_write_ex(const struct ptheme *t, const char *font, double ui_scale,
	bool shell_flow, const char *shell_background, bool shell_glass, bool shell_blur,
	int shell_opacity, int shell_glass_strength) {
	if (!t)
		return false;
	double rr, gg, bb, aa;
	ptheme_rgba(t->bg, &rr, &gg, &bb, &aa);
	bool dark = wp_lum(rr, gg, bb) < 0.4;
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "{\n  \"version\": 2,\n  \"source\": \"polaris\",\n  \"theme\": ");
	strbuf_append_json_string(&sb, t->name);
	strbuf_append(&sb, ",\n  \"palette\": ");
	strbuf_append_json_string(&sb, t->name);
	strbuf_appendf(&sb, ",\n  \"appearance\": \"%s\",\n  \"accent\": \"#%08x\",\n  \"font\": ",
		dark ? "dark" : "light", t->accent);
	strbuf_append_json_string(&sb, font ? font : "Sans 10");
	strbuf_appendf(&sb, ",\n  \"ui_scale\": %.2f,\n  \"shell_flow\": %s,\n  \"shell_background\": ",
		ui_scale, shell_flow ? "true" : "false");
	strbuf_append_json_string(&sb, shell_background ? shell_background : "default");
	strbuf_appendf(&sb, ",\n  \"shell_glass\": %s,\n  \"shell_blur\": %s,\n  \"shell_opacity\": %d,\n  \"shell_glass_strength\": %d,\n  \"colors\": {\n",
		shell_glass ? "true" : "false", shell_blur ? "true" : "false",
		shell_opacity, shell_glass_strength);
	strbuf_appendf(&sb, "    \"background\": \"#%08x\",\n", t->bg);
	strbuf_appendf(&sb, "    \"background_alt\": \"#%08x\",\n", t->bg_alt);
	strbuf_appendf(&sb, "    \"foreground\": \"#%08x\",\n", t->fg);
	strbuf_appendf(&sb, "    \"foreground_dim\": \"#%08x\",\n", t->fg_dim);
	strbuf_appendf(&sb, "    \"accent\": \"#%08x\",\n", t->accent);
	strbuf_appendf(&sb, "    \"urgent\": \"#%08x\",\n", t->urgent);
	strbuf_appendf(&sb, "    \"border\": \"#%08x\",\n", t->border);
	strbuf_appendf(&sb, "    \"selection\": \"#%08x\"\n  }\n}\n", t->selection);
	char *path = appearance_path();
	bool ok = write_file_atomic(path, sb.data ? sb.data : "", sb.len);
	free(path);
	strbuf_free(&sb);
	return ok;
}

bool appearance_write(const struct ptheme *t, const char *font, double ui_scale) {
	return appearance_write_ex(t, font, ui_scale, true, "default", true, true, 78, 50);
}
