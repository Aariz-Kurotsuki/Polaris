#ifndef POLARIS_WALLPAPER_H
#define POLARIS_WALLPAPER_H

#include <stdbool.h>
#include <stddef.h>
#include <cairo.h>

/* Wallpaper helpers shared by the compositor, the glass cache, the wallpaper
 * picker and Settings:
 *  - fit modes and how the image is drawn into the output layout;
 *  - the built-in default image (always available, deterministic);
 *  - read-only readers for Mira (atlas-bg): cache dir, library dir, active
 *    wallpaper, live-scene state and status.json.
 * No function here writes outside the Polaris cache directory or touches Mira. */

enum {
	PWALL_FIT_COVER = 0,
	PWALL_FIT_CONTAIN,
	PWALL_FIT_STRETCH,
	PWALL_FIT_CENTER,
	PWALL_FIT_TILE,
	PWALL_FIT_COUNT
};

/* "cover" | "contain" | "stretch" | "center" | "tile" */
const char *pwall_fit_name(int fit);
int pwall_fit_from_name(const char *name); /* -1 when unknown */
const char *pwall_fit_label(int fit);      /* "Cover", "Contain", ... */

/* Draws img (sw x sh pixels) into the rect x,y,w,h using fit, clipped to the rect.
 * The caller paints the background first (letterbox colour for contain/center/tile).
 * Works in cairo units of the target surface. */
void pwall_draw_fit(cairo_t *cr, cairo_surface_t *img, int sw, int sh,
	double x, double y, double w, double h, int fit);

/* Built-in default wallpaper: a calm procedural polar night sky (aurora curtains,
 * stars, a north star and low hills). Deterministic, no external assets. Returns a
 * new ARGB32 surface (caller destroys) or NULL on failure. */
cairo_surface_t *pwall_builtin_surface(int w, int h);

/* Path (heap-allocated) to the built-in wallpaper cached as a PNG under
 * $XDG_CACHE_HOME/polaris (generated once with an atomic write). NULL when the
 * cache directory cannot be used. */
char *pwall_builtin_png(void);

/* ---- Mira (atlas-bg) read-only interface ---- */
char *pwall_mira_cache_dir(void);   /* MIRA_CACHE_DIR, ATLAS_CACHE_DIR/atlas-bg, XDG cache */
char *pwall_mira_config_dir(void);  /* MIRA_CONFIG_DIR, XDG_CONFIG_HOME/atlas-bg, ~/.config/atlas-bg */
char *pwall_mira_library_dir(void); /* Mira config wallpaper_dir (absolute) or ~/Pictures/Wallpapers */
/* Active wallpaper from the mango-theme/wallpaper pointer (XDG cache roots) or
 * status.json "wallpaper"; only returned when it is an existing regular file. */
char *pwall_mira_active(void);
/* True when Mira's live.pid points at a running atlas-bg/Mira --live process. */
bool pwall_mira_live_active(void);

struct pwall_mira_state {
	bool present;
	bool live;           /* "state":"live" */
	char state[16];
	char live_scene[32];
	char *wallpaper;     /* status.json "wallpaper" (heap) or NULL */
};
void pwall_mira_read_status(struct pwall_mira_state *out);
void pwall_mira_state_free(struct pwall_mira_state *st);

/* Image file name check (extensions Mira indexes, case-insensitive). */
bool pwall_is_image_name(const char *path);

/* Image decode safety limits (shared by the loader and the UI picker). */
#define PWALL_IMAGE_MAX_FILE (64u * 1024u * 1024u)
#define PWALL_IMAGE_MAX_DIM 16384
/* Reads PNG IHDR dimensions without decoding the image. Returns 1 for a PNG
 * within PWALL_IMAGE_MAX_DIM, 0 for a PNG with out-of-range dimensions, and
 * -1 for non-PNG, unreadable or malformed files. w/h receive 0 when unknown. */
int pwall_png_dimensions(const char *path, int *w, int *h);

/* Walks root (depth <= 3, like Mira's library scan) and returns an alphabetically
 * sorted heap array of image paths (up to max_files). count receives the number.
 * Non-recursive errors are ignored. Free with pwall_list_free. */
char **pwall_scan_images(const char *root, int max_files, int *count);
void pwall_list_free(char **list, int count);

#endif
