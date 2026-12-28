#ifndef POLARIS_WALLPAPER_PIX_H
#define POLARIS_WALLPAPER_PIX_H

#include <cairo.h>

/* Loads an image file (PNG/JPEG/WebP/... whatever gdk-pixbuf supports, PNG fallback)
 * as a cairo ARGB32 image surface. When max_dim > 0 and the image is larger, it is
 * scaled down to fit max_dim on its longest side. Returns NULL on failure. */
cairo_surface_t *pwall_load_image(const char *path, int max_dim);

#endif
