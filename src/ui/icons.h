#ifndef POLARIS_UI_ICONS_H
#define POLARIS_UI_ICONS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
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
/* Resolves the Start button icon: an explicit path (~ expanded), otherwise
 * <config>/polaris/appearance/{app-icon,app_icon}.{svg,png}, otherwise a theme
 * icon name when spec is non-empty. Empty out when nothing is available. */
bool pui_app_icon_find(const char *spec, char *out, size_t cap);
/* Bundled Iconoir icons (assets/icons/iconoir, installed under
 * share/polaris/icons/iconoir; MIT, see assets/icons/iconoir/LICENSE). Looks up
 * a semantic name (settings, search, apps, folder, document, speaker-mute,
 * speaker-0/1/2, wifi-1..4, wifi-off, ethernet, battery-2/5/8/10,
 * battery-charge, bluetooth, gauge, bell, bell-off, quick, desktop, calendar,
 * clock, logout, suspend, reboot, poweroff, user, trash, close, check) and
 * renders it as a monochrome mask in color (0xRRGGBBAA) at px×px. Cache-owned
 * surface, or NULL when unavailable. */
bool pui_icon_builtin_find(const char *name, char *out, size_t cap);
cairo_surface_t *pui_icon_cache_get_builtin(struct pui_icon_cache *cache,
	const char *name, int px, uint32_t color);

/* Loads and renders one icon at px×px (ARGB32 image surface, caller owns). */
cairo_surface_t *pui_icon_load_file(const char *path, int px);

/* Drops the cached config icon_theme so the next lookup re-reads the file. */
void pui_icon_reload_theme(void);

#endif
