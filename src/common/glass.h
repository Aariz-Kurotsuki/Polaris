#ifndef POLARIS_GLASS_H
#define POLARIS_GLASS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <time.h>
#include <cairo.h>

/* Glass backdrop ("blurred wallpaper"). The compositor prepares one small blurred
 * copy of the wallpaper once and publishes it in the Polaris runtime directory as
 * glass.meta + glass.raw (premultiplied ARGB32, native cairo order). The compositor's
 * own UI and helper clients sample that image under a rounded translucent card so the
 * glass always lines up with the wallpaper behind it. */

#define PGLASS_META_VERSION 1
#define PGLASS_DEFAULT_BLUR 28

struct pglass {
	bool ok;
	bool tried;
	cairo_surface_t *surf;
	unsigned char *pixels;
	int rx, ry, rw, rh;          /* layout region covered (layout pixels) */
	int iw, ih;                  /* blurred image size in pixels */
	struct timespec mtime;       /* meta mtime of the loaded cache */
	time_t checked;              /* last refresh attempt (seconds) */
};

/* Directory holding glass.meta/glass.raw: $XDG_RUNTIME_DIR/polaris (or /tmp fallback). */
void pglass_dir(char *out, size_t cap);

/* True when the compositor exposes real GPU backdrop blur (POLARIS_GPU_GLASS=1).
 * In that mode clients draw only the translucent tint and let the compositor's
 * SceneFX blur provide the backdrop; the CPU wallpaper cache is not read. */
bool pglass_gpu_enabled(void);

/* Builds the blurred copy of the wallpaper image and writes glass.meta/glass.raw
 * atomically into dir. The image is fitted (fit: PWALL_FIT_*) to the layout region
 * rx,ry,rw,rh over an opaque bg_rgb background and blurred by about blur_px layout
 * pixels. Returns false when the surface or the files cannot be used. */
bool pglass_publish(cairo_surface_t *img, int rx, int ry, int rw, int rh, int fit,
	int blur_px, uint32_t bg_rgb, const char *dir);

/* Removes the published cache files. */
void pglass_remove_cache(const char *dir);

/* Loads or refreshes the cache (at most one stat per second; force skips the limit).
 * Returns g->ok. Never fails hard: a missing or corrupt cache just clears g->ok. */
bool pglass_refresh(struct pglass *g, bool force);
void pglass_free(struct pglass *g);

/* Paints the blurred backdrop into the current clip so that its pixel (0,0) sits at
 * layout point (gx, gy). local_scale is how many local cairo units make one layout
 * pixel (1.0 for layout-pixel drawing, ui_scale for ui_scale-sized buffers). */
void pglass_paint(struct pglass *g, cairo_t *cr, double gx, double gy, double local_scale);

/* Maps a base glass tint alpha (the classic look) by the user's glass_strength
 * (0 = opaque tint, 50 = base unchanged, 100 = half the base alpha, i.e. clear). */
double pglass_tint_alpha(double base, int strength);

/* Fills the current clip with the glass backdrop plus a theme tint (tint is
 * 0xRRGGBBAA; tint_alpha scales its opacity). Falls back to the opaque tint when
 * glass is off or no blurred wallpaper is available. */
void pglass_fill(struct pglass *g, cairo_t *cr, double gx, double gy, double local_scale,
	uint32_t tint, double tint_alpha, bool glass_on);

#endif
