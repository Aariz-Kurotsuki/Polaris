#include "icons.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <librsvg/rsvg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define ICON_MAX_ENTRIES 256
#define ICON_MAX_PX 256
/* Refuse absurdly large icon files (decoding is one-time but must stay bounded). */
#define ICON_MAX_FILE_BYTES (8u * 1024u * 1024u)

struct icon_entry {
	char *key;
	cairo_surface_t *surface; /* NULL after a cached miss */
};

struct pui_icon_cache {
	struct icon_entry entries[ICON_MAX_ENTRIES];
	int count;
};

static void entry_clear(struct icon_entry *e) {
	if (!e)
		return;
	free(e->key);
	if (e->surface)
		cairo_surface_destroy(e->surface);
	e->key = NULL;
	e->surface = NULL;
}

struct pui_icon_cache *pui_icon_cache_create(void) {
	return xcalloc(1, sizeof(struct pui_icon_cache));
}

void pui_icon_cache_clear(struct pui_icon_cache *cache) {
	if (!cache)
		return;
	for (int i = 0; i < cache->count; i++)
		entry_clear(&cache->entries[i]);
	cache->count = 0;
}

void pui_icon_cache_destroy(struct pui_icon_cache *cache) {
	if (!cache)
		return;
	pui_icon_cache_clear(cache);
	free(cache);
}

static bool file_ok(const char *path) {
	if (!path || !*path)
		return false;
	struct stat sb;
	if (stat(path, &sb) != 0)
		return false;
	if (!S_ISREG(sb.st_mode) || sb.st_size <= 0)
		return false;
	if ((unsigned long long)sb.st_size > (unsigned long long)ICON_MAX_FILE_BYTES)
		return false;
	return access(path, R_OK) == 0;
}

static bool has_ext(const char *name, const char *ext) {
	if (!name || !ext)
		return false;
	size_t n = strlen(name), m = strlen(ext);
	return n > m && strcasecmp(name + n - m, ext) == 0;
}

/* Categories searched in priority order for an icon name. App icons live in
 * "apps"; status/tray glyphs in "status"/"devices". */
static const char *const icon_categories[] = {
	"apps", "status", "devices", "actions", "places", "categories", "mimetypes",
};

/* Standard freedesktop size directories, largest first so we can scale down
 * once instead of scaling tiny bitmaps up on every paint. */
static const char *const icon_px_sizes[] = {
	"256x256", "128x128", "96x96", "64x64", "48x48", "32x32", "24x24", "22x22", "16x16",
};

/* Compact "<theme>/<size>/<category>/<name>" layouts used by Breeze and Tela. */
static const char *const icon_compact_sizes[] = {
	"64", "48", "32", "24", "22", "16",
};

static bool theme_has_dir(const char *root, const char *theme) {
	char dir[1024];
	int n = snprintf(dir, sizeof(dir), "%s/%s", root, theme);
	if (n < 0 || (size_t)n >= sizeof(dir))
		return false;
	DIR *d = opendir(dir);
	if (!d)
		return false;
	closedir(d);
	return true;
}

static bool probe_file(const char *path, char *out, size_t cap) {
	if (!file_ok(path))
		return false;
	snprintf(out, cap, "%s", path);
	return true;
}

static bool try_in_theme(const char *root, const char *theme, const char *name,
	char *out, size_t cap) {
	if (!theme_has_dir(root, theme))
		return false;
	char path[1400];
	int n;
	size_t n_px = sizeof(icon_px_sizes) / sizeof(icon_px_sizes[0]);
	size_t n_compact = sizeof(icon_compact_sizes) / sizeof(icon_compact_sizes[0]);
	for (size_t c = 0; c < sizeof(icon_categories) / sizeof(icon_categories[0]); c++) {
		const char *cat = icon_categories[c];
		/* Scalable SVG/PNG first: crisp at every size and cheap to render. */
		n = snprintf(path, sizeof(path), "%s/%s/scalable/%s/%s.svg", root, theme, cat, name);
		if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
			return true;
		n = snprintf(path, sizeof(path), "%s/%s/scalable/%s/%s.png", root, theme, cat, name);
		if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
			return true;
		/* Breeze-style layout: <theme>/<category>/<size>/<name>. */
		for (size_t s = 0; s < n_compact; s++) {
			n = snprintf(path, sizeof(path), "%s/%s/%s/%s/%s.svg",
				root, theme, cat, icon_compact_sizes[s], name);
			if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
				return true;
			n = snprintf(path, sizeof(path), "%s/%s/%s/%s/%s.png",
				root, theme, cat, icon_compact_sizes[s], name);
			if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
				return true;
		}
		/* Standard freedesktop/Tela layout: <theme>/<size>/<category>/<name>. */
		for (size_t s = 0; s < n_px; s++) {
			n = snprintf(path, sizeof(path), "%s/%s/%s/%s/%s.svg",
				root, theme, icon_px_sizes[s], cat, name);
			if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
				return true;
			n = snprintf(path, sizeof(path), "%s/%s/%s/%s/%s.png",
				root, theme, icon_px_sizes[s], cat, name);
			if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
				return true;
		}
		for (size_t s = 0; s < n_compact; s++) {
			n = snprintf(path, sizeof(path), "%s/%s/%s/%s/%s.svg",
				root, theme, icon_compact_sizes[s], cat, name);
			if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
				return true;
			n = snprintf(path, sizeof(path), "%s/%s/%s/%s/%s.png",
				root, theme, icon_compact_sizes[s], cat, name);
			if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
				return true;
		}
		if (strcmp(cat, "apps") == 0) {
			/* Legacy layouts kept by a few older icon themes. */
			static const char *const legacy[] = {
				"%s/%s/apps/scalable/%s.svg", "%s/%s/apps/scalable/%s.png",
				"%s/%s/apps/64/%s.png", "%s/%s/apps/48/%s.png", "%s/%s/apps/32/%s.png",
			};
			for (size_t l = 0; l < sizeof(legacy) / sizeof(legacy[0]); l++) {
				n = snprintf(path, sizeof(path), legacy[l], root, theme, name);
				if (n > 0 && (size_t)n < sizeof(path) && probe_file(path, out, cap))
					return true;
			}
		}
	}
	return false;
}

/* Reads the desktop's configured icon theme (GTK settings.ini or KDE
 * kdeglobals) once per process so the theme the user actually chose is
 * searched first instead of after every other installed theme. */
static const char *preferred_theme(void) {
	static bool loaded = false;
	static char theme[96];
	if (loaded)
		return theme[0] ? theme : NULL;
	loaded = true;
	char base[700];
	const char *cfg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (cfg && *cfg)
		snprintf(base, sizeof(base), "%s", cfg);
	else if (home && *home)
		snprintf(base, sizeof(base), "%s/.config", home);
	else
		return NULL;
	static const char *const files[] = {
		"/gtk-3.0/settings.ini", "/kdeglobals", "/gtk-4.0/settings.ini",
	};
	char path[1024];
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		snprintf(path, sizeof(path), "%s%s", base, files[i]);
		char *data = read_file(path, 128 * 1024, NULL);
		if (!data)
			continue;
		bool kde = strcmp(files[i], "/kdeglobals") == 0;
		bool in_icons = false;
		char *p = data;
		while (*p) {
			char *nl = strchr(p, '\n');
			if (nl)
				*nl = 0;
			char *line = trim_inplace(p);
			if (*line == '[') {
				in_icons = kde && strncmp(line, "[Icons]", 7) == 0;
			} else if (*line && *line != '#') {
				const char *v = NULL;
				if (strncasecmp(line, "gtk-icon-theme-name=", 20) == 0)
					v = trim_inplace(line + 20);
				else if (kde && in_icons && strncasecmp(line, "Theme=", 6) == 0)
					v = trim_inplace(line + 6);
				if (v && *v) {
					snprintf(theme, sizeof(theme), "%s", v);
					break;
				}
			}
			if (!nl)
				break;
			p = nl + 1;
		}
		free(data);
		if (theme[0])
			break;
	}
	return theme[0] ? theme : NULL;
}

static char configured_theme_buf[96];
static bool configured_theme_loaded;

void pui_icon_reload_theme(void) {
	configured_theme_loaded = false;
	configured_theme_buf[0] = 0;
}

/* Reads icon_theme from the Polaris config file (the WM's own setting). */
static const char *configured_theme(void) {
	if (configured_theme_loaded)
		return configured_theme_buf[0] ? configured_theme_buf : NULL;
	configured_theme_loaded = true;
	char path[1024];
	const char *cfg = getenv("XDG_CONFIG_HOME");
	const char *home = getenv("HOME");
	if (cfg && *cfg)
		snprintf(path, sizeof(path), "%s/polaris/config", cfg);
	else if (home && *home)
		snprintf(path, sizeof(path), "%s/.config/polaris/config", home);
	else
		return NULL;
	char *data = read_file(path, 256 * 1024, NULL);
	if (!data)
		return NULL;
	char *p = data;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *line = trim_inplace(p);
		if (*line && *line != '#') {
			char *eq = strchr(line, '=');
			if (eq && line[0] == 'i') {
				*eq = 0;
				char *k = trim_inplace(line);
				char *v = trim_inplace(eq + 1);
				if (strcmp(k, "icon_theme") == 0 && *v && !strchr(v, '/'))
					snprintf(configured_theme_buf,
						sizeof(configured_theme_buf), "%s", v);
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	return configured_theme_buf[0] ? configured_theme_buf : NULL;
}

static bool try_root(const char *root, const char *name, char *out, size_t cap,
		bool scan_others) {
	if (!root || !*root)
		return false;
	const char *env_theme = getenv("POLARIS_ICON_THEME");
	if (env_theme && *env_theme && try_in_theme(root, env_theme, name, out, cap))
		return true;
	const char *cfg_theme = configured_theme();
	if (cfg_theme && (!env_theme || strcmp(cfg_theme, env_theme) != 0) &&
			try_in_theme(root, cfg_theme, name, out, cap))
		return true;
	const char *pref = preferred_theme();
	if (pref && (!env_theme || strcmp(pref, env_theme) != 0) &&
			try_in_theme(root, pref, name, out, cap))
		return true;
	static const char *const themes[] = {
		"hicolor", "breeze", "breeze-dark", "Breeze_Light", "Adwaita",
		"AdwaitaLegacy", "Pop", "Tela-circle", "Tela-circle-dracula",
		"Papirus", "Papirus-Dark", "Cosmic", "elementary", "garuda",
		"Qogir", "Qogir-dark", "HighContrast", "default",
	};
	for (size_t i = 0; i < sizeof(themes) / sizeof(themes[0]); i++) {
		if (pref && strcmp(themes[i], pref) == 0)
			continue;
		if (cfg_theme && strcmp(themes[i], cfg_theme) == 0)
			continue;
		if (env_theme && strcmp(themes[i], env_theme) == 0)
			continue;
		if (try_in_theme(root, themes[i], name, out, cap))
			return true;
	}
	if (!scan_others)
		return false;
	char dir[1024];
	int n = snprintf(dir, sizeof(dir), "%s", root);
	if (n < 0 || (size_t)n >= sizeof(dir))
		return false;
	DIR *d = opendir(dir);
	if (!d)
		return false;
	bool found = false;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.')
			continue;
		if (strstr(de->d_name, "cursor") || strstr(de->d_name, "Cursor") ||
				strstr(de->d_name, "Bibata") || strstr(de->d_name, "catppuccin"))
			continue;
		bool skip = false;
		for (size_t i = 0; i < sizeof(themes) / sizeof(themes[0]); i++)
			if (strcmp(de->d_name, themes[i]) == 0)
				skip = true;
		if (pref && strcmp(de->d_name, pref) == 0)
			skip = true;
		if (env_theme && strcmp(de->d_name, env_theme) == 0)
			skip = true;
		if (cfg_theme && strcmp(de->d_name, cfg_theme) == 0)
			skip = true;
		if (skip)
			continue;
		if (try_in_theme(root, de->d_name, name, out, cap)) {
			found = true;
			break;
		}
	}
	closedir(d);
	return found;
}

static bool try_pixmap_root(const char *root, const char *name, char *out, size_t cap) {
	if (!root || !*root)
		return false;
	char path[1024];
	int n = snprintf(path, sizeof(path), "%s/%s.png", root, name);
	if (n > 0 && (size_t)n < sizeof(path) && file_ok(path)) {
		snprintf(out, cap, "%s", path);
		return true;
	}
	n = snprintf(path, sizeof(path), "%s/%s.svg", root, name);
	if (n > 0 && (size_t)n < sizeof(path) && file_ok(path)) {
		snprintf(out, cap, "%s", path);
		return true;
	}
	return false;
}

bool pui_icon_find(const char *name, char *out, size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	if (!name || !*name)
		return false;
	if (strchr(name, '/')) {
		if (file_ok(name)) {
			snprintf(out, cap, "%s", name);
			return true;
		}
		return false;
	}
	char *name_copy = xstrdup(name);
	if (!name_copy)
		return false;
	char roots[4][700];
	int nroots = 0;
	const char *home = getenv("HOME");
	const char *data_home = getenv("XDG_DATA_HOME");
	if (data_home && *data_home) {
		snprintf(roots[nroots++], sizeof(roots[0]), "%s/icons", data_home);
	} else if (home && *home) {
		snprintf(roots[nroots++], sizeof(roots[0]), "%s/.local/share/icons", home);
	}
	if (home && *home && nroots < 4)
		snprintf(roots[nroots++], sizeof(roots[0]), "%s/.icons", home);
	const char *dirs = getenv("XDG_DATA_DIRS");
	if (!dirs || !*dirs)
		dirs = "/usr/local/share:/usr/share";
	char *copy = xstrdup(dirs);
	char *save = NULL;
	if (copy) {
		for (char *tok = strtok_r(copy, ":", &save); tok; tok = strtok_r(NULL, ":", &save)) {
			if (!*tok || nroots >= 4)
				continue;
			snprintf(roots[nroots++], sizeof(roots[0]), "%s/icons", tok);
		}
		free(copy);
	}

	/* Try likely themes first without directory scanning. */
	for (int r = 0; r < nroots; r++) {
		if (try_root(roots[r], name_copy, out, cap, false)) {
			free(name_copy);
			return true;
		}
	}
	/* Then scan any other installed themes under the roots. */
	for (int r = 0; r < nroots; r++) {
		if (try_root(roots[r], name_copy, out, cap, true)) {
			free(name_copy);
			return true;
		}
	}
	/* Finally /usr/share/pixmaps and XDG pixmaps. */
	static const char *const pixmap_dirs[] = { "/usr/share/pixmaps", "/usr/local/share/pixmaps" };
	for (size_t i = 0; i < sizeof(pixmap_dirs) / sizeof(pixmap_dirs[0]); i++) {
		if (try_pixmap_root(pixmap_dirs[i], name_copy, out, cap)) {
			free(name_copy);
			return true;
		}
	}
	free(name_copy);
	return false;
}

static bool expand_tilde(const char *spec, char *out, size_t cap) {
	if (!spec || !*spec || !out || cap == 0)
		return false;
	if (spec[0] != '~' || (spec[1] != '/' && spec[1] != 0))
		return false;
	const char *home = getenv("HOME");
	if (!home || !*home)
		return false;
	int n = snprintf(out, cap, "%s%s", home, spec + 1);
	return n > 0 && (size_t)n < cap;
}

static bool appearance_icon_find(char *out, size_t cap) {
	char *dir = polaris_config_dir();
	if (!dir)
		return false;
	char *app = path_join(dir, "appearance");
	free(dir);
	if (!app)
		return false;
	static const char *const names[] = {
		"app-icon.svg", "app-icon.png", "app_icon.svg", "app_icon.png",
	};
	bool found = false;
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]) && !found; i++) {
		char *p = path_join(app, names[i]);
		if (p && file_ok(p)) {
			snprintf(out, cap, "%s", p);
			found = true;
		}
		free(p);
	}
	free(app);
	return found;
}

bool pui_app_icon_find(const char *spec, char *out, size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	bool have_spec = spec && *spec;
	if (have_spec) {
		bool pathlike = strchr(spec, '/') != NULL || spec[0] == '~';
		if (pathlike) {
			char expanded[PATH_MAX];
			if (spec[0] == '~') {
				if (!expand_tilde(spec, expanded, sizeof(expanded)))
					return false;
			} else {
				snprintf(expanded, sizeof(expanded), "%s", spec);
			}
			if (file_ok(expanded)) {
				snprintf(out, cap, "%s", expanded);
				return true;
			}
			return false;
		}
	}
	if (appearance_icon_find(out, cap))
		return true;
	if (have_spec)
		return pui_icon_find(spec, out, cap);
	return false;
}

/* Scales/fits a decoded bitmap into a px×px ARGB surface once, so repeated
 * frames paint a 1:1 surface instead of resampling a large bitmap every time. */
static cairo_surface_t *surface_fit_square(cairo_surface_t *src, int px) {
	if (!src)
		return NULL;
	int iw = cairo_image_surface_get_width(src);
	int ih = cairo_image_surface_get_height(src);
	if (iw < 1 || ih < 1) {
		cairo_surface_destroy(src);
		return NULL;
	}
	int maxdim = iw > ih ? iw : ih;
	if (maxdim == px)
		return src;
	cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
	if (cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(dst);
		cairo_surface_destroy(src);
		return NULL;
	}
	cairo_t *cr = cairo_create(dst);
	bool ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	if (ok) {
		double k = (double)px / (double)maxdim;
		double dw = (double)iw * k, dh = (double)ih * k;
		cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_translate(cr, (px - dw) / 2.0, (px - dh) / 2.0);
		cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, src, 0, 0);
		cairo_pattern_t *pat = cairo_get_source(cr);
		if (pat)
			cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
		cairo_paint(cr);
		cairo_surface_flush(dst);
		ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	}
	cairo_destroy(cr);
	cairo_surface_destroy(src);
	if (!ok) {
		cairo_surface_destroy(dst);
		return NULL;
	}
	return dst;
}

cairo_surface_t *pui_icon_load_file(const char *path, int px) {
	if (!path || !*path || !file_ok(path))
		return NULL;
	if (px < 1)
		px = 1;
	if (px > ICON_MAX_PX)
		px = ICON_MAX_PX;
	if (has_ext(path, ".svg") || has_ext(path, ".svgz")) {
		GError *err = NULL;
		RsvgHandle *handle = rsvg_handle_new_from_file(path, &err);
		if (!handle) {
			if (err)
				g_error_free(err);
			return NULL;
		}
		cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, px, px);
		if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(surf);
			g_object_unref(handle);
			return NULL;
		}
		cairo_t *cr = cairo_create(surf);
		bool ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
		if (ok) {
			cairo_set_operator(cr, CAIRO_OPERATOR_CLEAR);
			cairo_paint(cr);
			cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
			RsvgRectangle viewport = { .x = 0, .y = 0, .width = px, .height = px };
			ok = rsvg_handle_render_document(handle, cr, &viewport, &err);
			if (!ok && err) {
				g_error_free(err);
				err = NULL;
			}
		}
		cairo_destroy(cr);
		g_object_unref(handle);
		if (!ok) {
			cairo_surface_destroy(surf);
			return NULL;
		}
		return surf;
	}
	cairo_surface_t *surf = cairo_image_surface_create_from_png(path);
	if (!surf)
		return NULL;
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		return NULL;
	}
	return surface_fit_square(surf, px);
}

/* ---- bundled Fluent UI System Icons (assets/icons/fluent) ---- */

#ifndef PATH_MAX
#define PATH_MAX 4096
#endif

static const struct builtin_icon {
	const char *name;
	const char *file;
} builtin_icons[] = {
	{ "settings", "ic_fluent_settings_24_regular.svg" },
	{ "speaker-mute", "ic_fluent_speaker_mute_24_regular.svg" },
	{ "speaker-0", "ic_fluent_speaker_0_24_regular.svg" },
	{ "speaker-1", "ic_fluent_speaker_1_24_regular.svg" },
	{ "speaker-2", "ic_fluent_speaker_2_24_regular.svg" },
	{ "wifi-1", "ic_fluent_wifi_1_24_regular.svg" },
	{ "wifi-2", "ic_fluent_wifi_2_24_regular.svg" },
	{ "wifi-3", "ic_fluent_wifi_3_24_regular.svg" },
	{ "wifi-4", "ic_fluent_wifi_4_24_regular.svg" },
	{ "wifi-off", "ic_fluent_wifi_off_24_regular.svg" },
	{ "ethernet", "ic_fluent_plug_connected_24_regular.svg" },
	{ "battery-2", "ic_fluent_battery_2_24_regular.svg" },
	{ "battery-5", "ic_fluent_battery_5_24_regular.svg" },
	{ "battery-8", "ic_fluent_battery_8_24_regular.svg" },
	{ "battery-10", "ic_fluent_battery_10_24_regular.svg" },
	{ "battery-charge", "ic_fluent_battery_charge_24_regular.svg" },
	{ "bluetooth", "ic_fluent_bluetooth_24_regular.svg" },
	{ "gauge", "ic_fluent_gauge_24_regular.svg" },
	{ "folder", "ic_fluent_folder_24_regular.svg" },
	{ "document", "ic_fluent_document_24_regular.svg" },
	{ "apps", "ic_fluent_apps_24_regular.svg" },
	{ "search", "ic_fluent_search_24_regular.svg" },
};

static const char *builtin_icon_file(const char *name) {
	if (!name || !*name)
		return NULL;
	for (size_t i = 0; i < sizeof(builtin_icons) / sizeof(builtin_icons[0]); i++)
		if (strcmp(builtin_icons[i].name, name) == 0)
			return builtin_icons[i].file;
	return NULL;
}

bool pui_icon_builtin_find(const char *name, char *out, size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	const char *file = builtin_icon_file(name);
	if (!file)
		return false;
	const char *env = getenv("POLARIS_ICON_DIR");
	if (env && *env) {
		char p[PATH_MAX];
		int n = snprintf(p, sizeof(p), "%s/%s", env, file);
		if (n > 0 && (size_t)n < sizeof(p) && file_ok(p)) {
			snprintf(out, cap, "%s", p);
			return true;
		}
	}
	char exe[PATH_MAX];
	ssize_t r = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (r > 0) {
		exe[r] = 0;
		char *slash = strrchr(exe, '/');
		if (slash) {
			*slash = 0;
			static const char *const rel[] = {
				"%s/../assets/icons/fluent/%s",
				"%s/../share/polaris/icons/fluent/%s",
				"%s/../share/polaris/icons/%s",
			};
			for (size_t i = 0; i < sizeof(rel) / sizeof(rel[0]); i++) {
				char p[PATH_MAX * 2];
				int n = snprintf(p, sizeof(p), rel[i], exe, file);
				if (n > 0 && (size_t)n < sizeof(p) && file_ok(p)) {
					snprintf(out, cap, "%s", p);
					return true;
				}
			}
		}
	}
	return false;
}

static cairo_surface_t *tint_mask(cairo_surface_t *src, uint32_t color) {
	if (!src)
		return NULL;
	int w = cairo_image_surface_get_width(src);
	int h = cairo_image_surface_get_height(src);
	if (w < 1 || h < 1) {
		cairo_surface_destroy(src);
		return NULL;
	}
	cairo_surface_t *dst = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(dst) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(dst);
		cairo_surface_destroy(src);
		return NULL;
	}
	cairo_t *cr = cairo_create(dst);
	bool ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	if (ok) {
		cairo_set_source_rgba(cr, ((color >> 24) & 0xff) / 255.0,
			((color >> 16) & 0xff) / 255.0, ((color >> 8) & 0xff) / 255.0,
			(color & 0xff) / 255.0);
		cairo_mask_surface(cr, src, 0, 0);
		cairo_surface_flush(dst);
		ok = cairo_status(cr) == CAIRO_STATUS_SUCCESS;
	}
	cairo_destroy(cr);
	cairo_surface_destroy(src);
	if (!ok) {
		cairo_surface_destroy(dst);
		return NULL;
	}
	return dst;
}

static cairo_surface_t *cache_store(struct pui_icon_cache *cache, const char *key,
		cairo_surface_t *surf) {
	if (cache->count >= ICON_MAX_ENTRIES) {
		entry_clear(&cache->entries[0]);
		memmove(&cache->entries[0], &cache->entries[1],
			(size_t)(ICON_MAX_ENTRIES - 1) * sizeof(cache->entries[0]));
		memset(&cache->entries[ICON_MAX_ENTRIES - 1], 0, sizeof(cache->entries[0]));
		cache->count = ICON_MAX_ENTRIES - 1;
	}
	struct icon_entry *e = &cache->entries[cache->count];
	e->key = xstrdup(key);
	e->surface = surf;
	if (!e->key) {
		if (e->surface)
			cairo_surface_destroy(e->surface);
		e->surface = NULL;
		return NULL;
	}
	cache->count++;
	return surf;
}

cairo_surface_t *pui_icon_cache_get_builtin(struct pui_icon_cache *cache,
		const char *name, int px, uint32_t color) {
	if (!cache || !name || !*name)
		return NULL;
	if (px < 1)
		px = 1;
	if (px > ICON_MAX_PX)
		px = ICON_MAX_PX;
	char key[512];
	int kn = snprintf(key, sizeof(key), "%d	%08x	b	%s", px, (unsigned)color, name);
	if (kn < 0 || (size_t)kn >= sizeof(key))
		return NULL;
	for (int i = 0; i < cache->count; i++)
		if (strcmp(cache->entries[i].key, key) == 0)
			return cache->entries[i].surface;
	cairo_surface_t *surf = NULL;
	char path[1200];
	if (pui_icon_builtin_find(name, path, sizeof(path))) {
		cairo_surface_t *mask = pui_icon_load_file(path, px);
		if (mask)
			surf = tint_mask(mask, color);
	}
	return cache_store(cache, key, surf);
}

cairo_surface_t *pui_icon_cache_get(struct pui_icon_cache *cache, const char *name, int px) {
	if (!cache || !name || !*name)
		return NULL;
	if (px < 1)
		px = 1;
	if (px > ICON_MAX_PX)
		px = ICON_MAX_PX;
	char key[1400];
	int kn = snprintf(key, sizeof(key), "%d\t%s", px, name);
	if (kn < 0 || (size_t)kn >= sizeof(key))
		return NULL;
	for (int i = 0; i < cache->count; i++) {
		if (strcmp(cache->entries[i].key, key) == 0)
			return cache->entries[i].surface;
	}
	char path[1200];
	cairo_surface_t *surf = NULL;
	if (pui_icon_find(name, path, sizeof(path)))
		surf = pui_icon_load_file(path, px);
	/* Store misses as entries with a NULL surface so an unknown icon is only
	 * searched once per size instead of rescanning every theme on every frame. */
	return cache_store(cache, key, surf);
}
