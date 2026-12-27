#include "theme.h"
#include "config.h"
#include "util.h"
#include "log.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define THEME_MAX_FILE (64 * 1024)

void ptheme_defaults(struct ptheme *t) {
	memset(t, 0, sizeof(*t));
	snprintf(t->name, sizeof(t->name), "polestar");
	t->bg = 0x12141aff;
	t->bg_alt = 0x1b1f2aff;
	t->fg = 0xe6e9efff;
	t->fg_dim = 0x8b93a7ff;
	t->accent = 0x7aa2f7ff;
	t->urgent = 0xf7768eff;
	t->border = 0x2a3040ff;
	t->selection = 0x2b3550ff;
}

bool ptheme_parse_color(const char *s, uint32_t fallback, uint32_t *out) {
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
	(void)fallback;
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
	if (!name || !*name || strcmp(name, "polestar") == 0) {
		ptheme_defaults(t);
		/* A user copy of polestar overrides the built-in. */
		char *dir = polaris_config_dir();
		char *themes = path_join(dir, "themes");
		char *file = path_join(themes, "polestar");
		bool ok = ptheme_load_file(t, file);
		if (ok && !t->name[0])
			snprintf(t->name, sizeof(t->name), "polestar");
		if (ok)
			snprintf(t->name, sizeof(t->name), "polestar");
		free(file);
		free(themes);
		free(dir);
		return ok;
	}
	char *path = NULL;
	if (strchr(name, '/')) {
		path = xstrdup(name);
	} else {
		char *dir = polaris_config_dir();
		char *themes = path_join(dir, "themes");
		path = path_join(themes, name);
		free(themes);
		free(dir);
	}
	bool ok = ptheme_load_file(t, path);
	if (ok)
		snprintf(t->name, sizeof(t->name), "%s", name);
	free(path);
	return ok;
}

bool ptheme_write_default_file(const char *path) {
	static const char *text =
		"# Polaris theme — one file for bar, launcher, title bars and settings.\n"
		"name = polestar\n"
		"background = #12141a\n"
		"background_alt = #1b1f2a\n"
		"foreground = #e6e9ef\n"
		"foreground_dim = #8b93a7\n"
		"accent = #7aa2f7\n"
		"urgent = #f7768e\n"
		"border = #2a3040\n"
		"selection = #2b3550\n";
	return write_file_atomic_str(path, text);
}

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
