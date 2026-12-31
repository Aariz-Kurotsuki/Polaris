#ifndef POLARIS_WALLPAPER_PIX_H
#define POLARIS_WALLPAPER_PIX_H

#include <cairo.h>
#include <stddef.h>

/* Loads an image file (PNG/JPEG/WebP/... whatever gdk-pixbuf supports, PNG fallback)
 * as a cairo ARGB32 image surface. When max_dim > 0 and the image is larger, it is
 * scaled down to fit max_dim on its longest side. Returns NULL on failure. */
cairo_surface_t *pwall_load_image(const char *path, int max_dim);

/* Same as pwall_load_image with explicit limits: regular files larger than
 * max_file are rejected before decoding, and images whose declared dimensions
 * exceed max_src_dim are rejected without allocating pixels. Zero max_file or
 * max_src_dim selects the wallpaper defaults (PWALL_IMAGE_MAX_FILE and
 * PWALL_IMAGE_MAX_DIM); values above those defaults are clamped. */
cairo_surface_t *pwall_load_image_bounded(const char *path, int max_dim,
	size_t max_file, int max_src_dim);

#endif
