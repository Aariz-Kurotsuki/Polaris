#ifndef POLARIS_UI_ICONS_H
#define POLARIS_UI_ICONS_H

#include <stdbool.h>
#include <stddef.h>
#include <cairo.h>

/* Lightweight freedesktop icon lookup and caching for Polaris' own UI clients.
 * Icons are resolved from XDG icon roots (the env override or common themes
 * first, then any remaining theme directories) across standard freedesktop and
 * compact (Breeze/Tela) size layouts, as PNG or SVG; SVG is rendered at the
 * requested pixel size through librsvg and bitmaps are fitted once to px×px.
 * Missing icons return NULL so callers can fall back to a drawn glyph/letter
 * badge; misses are cached too, so lookups never rescan the theme on redraw.
 * Surfaces returned by the cache are owned by the cache and remain valid until
 * clear/destroy. */

struct pui_icon_cache;

struct pui_icon_cache *pui_icon_cache_create(void);
void pui_icon_cache_destroy(struct pui_icon_cache *cache);
void pui_icon_cache_clear(struct pui_icon_cache *cache);
cairo_surface_t *pui_icon_cache_get(struct pui_icon_cache *cache, const char *name,
	int px);

/* Finds the file backing an icon name (absolute path, theme icon or pixmap). */
bool pui_icon_find(const char *name, char *out, size_t cap);
/* Loads and renders one icon at px×px (ARGB32 image surface, caller owns). */
cairo_surface_t *pui_icon_load_file(const char *path, int px);

#endif
