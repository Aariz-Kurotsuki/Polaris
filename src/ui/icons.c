#include "icons.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <librsvg/rsvg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>

#define ICON_MAX_ENTRIES 256
#define ICON_MAX_PX 256

struct icon_entry {
	char *key;
	cairo_surface_t *surface;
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
	return path && *path && access(path, R_OK) == 0;
}

static bool has_ext(const char *name, const char *ext) {
	if (!name || !ext)
		return false;
	size_t n = strlen(name), m = strlen(ext);
	return n > m && strcasecmp(name + n - m, ext) == 0;
}

static bool try_in_theme(const char *root, const char *theme, const char *name,
	char *out, size_t cap) {
	static const char *const layouts[] = {
		"%s/%s/48x48/apps/%s.png",
		"%s/%s/48x48/apps/%s.svg",
		"%s/%s/64x64/apps/%s.png",
		"%s/%s/64x64/apps/%s.svg",
		"%s/%s/32x32/apps/%s.png",
		"%s/%s/32x32/apps/%s.svg",
		"%s/%s/scalable/apps/%s.svg",
		"%s/%s/scalable/apps/%s.png",
		"%s/%s/128x128/apps/%s.png",
		"%s/%s/128x128/apps/%s.svg",
		"%s/%s/256x256/apps/%s.png",
		"%s/%s/256x256/apps/%s.svg",
		"%s/%s/96x96/apps/%s.png",
		"%s/%s/72x72/apps/%s.png",
		"%s/%s/24x24/apps/%s.png",
		"%s/%s/22x22/apps/%s.png",
		"%s/%s/16x16/apps/%s.png",
		"%s/%s/symbolic/apps/%s.svg",
		"%s/%s/apps/scalable/%s.svg",
		"%s/%s/apps/48/%s.png",
		"%s/%s/apps/64/%s.png",
		"%s/%s/apps/32/%s.png",
	};
	for (size_t i = 0; i < sizeof(layouts) / sizeof(layouts[0]); i++) {
		char path[1200];
		int n = snprintf(path, sizeof(path), layouts[i], root, theme, name);
		if (n > 0 && (size_t)n < sizeof(path) && file_ok(path)) {
			snprintf(out, cap, "%s", path);
			return true;
		}
	}
	return false;
}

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

static bool try_root(const char *root, const char *name, char *out, size_t cap,
		bool scan_others) {
	if (!root || !*root)
		return false;
	const char *env_theme = getenv("POLARIS_ICON_THEME");
	if (env_theme && *env_theme && try_in_theme(root, env_theme, name, out, cap))
		return true;
	static const char *const themes[] = {
		"hicolor", "Adwaita", "breeze", "breeze-dark", "Pop", "Cosmic",
		"elementary", "Tela-circle-dracula", "AdwaitaLegacy", "garuda",
		"HighContrast", "default",
	};
	for (size_t i = 0; i < sizeof(themes) / sizeof(themes[0]); i++) {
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
				strstr(de->d_name, "Bibata"))
			continue;
		bool skip = false;
		for (size_t i = 0; i < sizeof(themes) / sizeof(themes[0]); i++)
			if (strcmp(de->d_name, themes[i]) == 0)
				skip = true;
		if (skip || !theme_has_dir(root, de->d_name))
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
	/* Accept an explicit extension in Icon= by trying it as a literal file name. */
	char roots[4][700];
	int nroots = 0;
	const char *home = getenv("HOME");
	const char *data_home = getenv("XDG_DATA_HOME");
	if (data_home && *data_home) {
		snprintf(roots[nroots++], sizeof(roots[0]), "%s/icons", data_home);
	} else if (home && *home) {
		snprintf(roots[nroots++], sizeof(roots[0]), "%s/.local/share/icons", home);
	}
	if (home && *home)
		snprintf(roots[nroots++], sizeof(roots[0]), "%s/.icons", home);
	const char *dirs = getenv("XDG_DATA_DIRS");
	if (!dirs || !*dirs)
		dirs = "/usr/local/share:/usr/share";
	char *copy = xstrdup(dirs);
	char *save = NULL;
	for (char *tok = strtok_r(copy, ":", &save); tok; tok = strtok_r(NULL, ":", &save)) {
		if (!*tok || nroots >= 4)
			continue;
		snprintf(roots[nroots++], sizeof(roots[0]), "%s/icons", tok);
	}
	free(copy);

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
	return surf;
}

cairo_surface_t *pui_icon_cache_get(struct pui_icon_cache *cache, const char *name, int px) {
	if (!cache || !name || !*name)
		return NULL;
	if (px < 1)
		px = 1;
	if (px > ICON_MAX_PX)
		px = ICON_MAX_PX;
	char key[512];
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
	if (cache->count >= ICON_MAX_ENTRIES) {
		entry_clear(&cache->entries[0]);
		memmove(&cache->entries[0], &cache->entries[1],
			(size_t)(ICON_MAX_ENTRIES - 1) * sizeof(cache->entries[0]));
		cache->count = ICON_MAX_ENTRIES - 1;
	}
	struct icon_entry *e = &cache->entries[cache->count++];
	e->key = xstrdup(key);
	e->surface = surf;
	return surf;
}
