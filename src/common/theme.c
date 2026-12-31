#include "theme.h"
#include "config.h"
#include "util.h"
#include "log.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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
}

static void load_resolved(struct ptheme *t, bool dark, const char *palette,
		bool glass, const char *accent) {
	const char *pal = (palette && palette[0]) ? palette : "default";
	if (strcasecmp(pal, "default") == 0) {
		builtin_copy(t, dark ? &base_black : &base_white);
		apply_glass_text_lift(t, dark, glass);
		apply_accent_override(t, accent);
		return;
	}
	/* Built-in palettes win over same-named user files (the pellets list only
	 * offers user files for non-built-in names). */
	if (ptheme_palette_apply(t, pal, dark)) {
		apply_glass_text_lift(t, dark, glass);
		apply_accent_override(t, accent);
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
			apply_accent_override(t, accent);
			return;
		}
	}
	/* Unknown palette: fall back to the base theme. */
	builtin_copy(t, dark ? &base_black : &base_white);
	apply_glass_text_lift(t, dark, glass);
	apply_accent_override(t, accent);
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
	load_resolved(t, ptheme_config_shell_dark(cfg), cfg->shell_palette,
		cfg->shell_glass, cfg->shell_accent_color);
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

bool appearance_write(const struct ptheme *t, const char *font, double ui_scale) {
	if (!t)
		return false;
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "{\n  \"version\": 1,\n  \"source\": \"polaris\",\n  \"theme\": ");
	strbuf_append_json_string(&sb, t->name);
	strbuf_append(&sb, ",\n  \"font\": ");
	strbuf_append_json_string(&sb, font ? font : "Sans 10");
	strbuf_appendf(&sb, ",\n  \"ui_scale\": %.2f,\n  \"colors\": {\n", ui_scale);
	strbuf_appendf(&sb, "    \"background\": \"#%08x\",\n    \"foreground\": \"#%08x\",\n",
		t->bg, t->fg);
	strbuf_appendf(&sb, "    \"accent\": \"#%08x\",\n    \"urgent\": \"#%08x\"\n  }\n}\n",
		t->accent, t->urgent);
	char *path = appearance_path();
	bool ok = write_file_atomic(path, sb.data ? sb.data : "", sb.len);
	free(path);
	strbuf_free(&sb);
	return ok;
}
