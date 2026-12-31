#include "wallpaper_pix.h"
#include "wallpaper.h"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <stdlib.h>
#include <sys/stat.h>

cairo_surface_t *pwall_load_image(const char *path, int max_dim) {
	return pwall_load_image_bounded(path, max_dim, 0, 0);
}

cairo_surface_t *pwall_load_image_bounded(const char *path, int max_dim,
		size_t max_file, int max_src_dim) {
	if (!path || !*path)
		return NULL;
	if (max_file == 0 || max_file > PWALL_IMAGE_MAX_FILE)
		max_file = PWALL_IMAGE_MAX_FILE;
	if (max_src_dim <= 0 || max_src_dim > PWALL_IMAGE_MAX_DIM)
		max_src_dim = PWALL_IMAGE_MAX_DIM;
	/* Never hand an unbounded or non-regular file to an image decoder. */
	struct stat st;
	if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
			(unsigned long long)st.st_size > (unsigned long long)max_file)
		return NULL;
	if (max_dim <= 0 || max_dim > PWALL_IMAGE_MAX_DIM)
		max_dim = PWALL_IMAGE_MAX_DIM;
	int png_w = 0, png_h = 0;
	int png = pwall_png_dimensions(path, &png_w, &png_h);
	/* A PNG declaring absurd dimensions must never reach a decoder. */
	if (png == 0)
		return NULL;
	if (png == 1 && (png_w > max_src_dim || png_h > max_src_dim))
		return NULL;
	GError *err = NULL;
	GdkPixbuf *pb = NULL;
	int ow = 0, oh = 0;
	if (gdk_pixbuf_get_file_info(path, &ow, &oh) && ow > 0 && oh > 0) {
		if (ow > max_src_dim || oh > max_src_dim)
			return NULL;
		if (ow > max_dim || oh > max_dim) {
			double s = (double)max_dim / (double)(ow > oh ? ow : oh);
			int nw = (int)(ow * s + 0.5);
			int nh = (int)(oh * s + 0.5);
			if (nw < 1) nw = 1;
			if (nh < 1) nh = 1;
			pb = gdk_pixbuf_new_from_file_at_scale(path, nw, nh, TRUE, &err);
		} else {
			pb = gdk_pixbuf_new_from_file(path, &err);
		}
	} else if (png == 1) {
		/* gdk-pixbuf could not identify it; let cairo handle a small PNG. */
		pb = NULL;
	}
	if (!pb) {
		if (err) {
			g_error_free(err);
			err = NULL;
		}
		if (png != 1)
			return NULL;
		cairo_surface_t *pngsurf = cairo_image_surface_create_from_png(path);
		if (pngsurf && cairo_surface_status(pngsurf) == CAIRO_STATUS_SUCCESS) {
			int cw = cairo_image_surface_get_width(pngsurf);
			int ch = cairo_image_surface_get_height(pngsurf);
			if (cw < 1 || ch < 1 || cw > max_src_dim || ch > max_src_dim) {
				cairo_surface_destroy(pngsurf);
				return NULL;
			}
			return pngsurf;
		}
		if (pngsurf)
			cairo_surface_destroy(pngsurf);
		return NULL;
	}
	int w = gdk_pixbuf_get_width(pb);
	int h = gdk_pixbuf_get_height(pb);
	if (w < 1 || h < 1 || w > max_src_dim || h > max_src_dim) {
		g_object_unref(pb);
		return NULL;
	}
	if (w > max_dim || h > max_dim) {
		double s = (double)max_dim / (double)(w > h ? w : h);
		int nw = (int)(w * s + 0.5);
		int nh = (int)(h * s + 0.5);
		if (nw < 1) nw = 1;
		if (nh < 1) nh = 1;
		GdkPixbuf *scaled = gdk_pixbuf_scale_simple(pb, nw, nh, GDK_INTERP_BILINEAR);
		if (scaled) {
			g_object_unref(pb);
			pb = scaled;
			w = nw;
			h = nh;
		}
	}
	int nc = gdk_pixbuf_get_n_channels(pb);
	int rs = gdk_pixbuf_get_rowstride(pb);
	gboolean has_alpha = gdk_pixbuf_get_has_alpha(pb);
	const guchar *px = gdk_pixbuf_read_pixels(pb);
	if (!px || nc < 3) {
		g_object_unref(pb);
		return NULL;
	}
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		g_object_unref(pb);
		return NULL;
	}
	unsigned char *dst = cairo_image_surface_get_data(surf);
	int ds = cairo_image_surface_get_stride(surf);
	for (int y = 0; y < h; y++) {
		const guchar *srow = px + (size_t)y * (size_t)rs;
		unsigned char *drow = dst + (size_t)y * (size_t)ds;
		for (int x = 0; x < w; x++) {
			const guchar *sp = srow + (size_t)x * (size_t)nc;
			unsigned int a = (has_alpha && nc >= 4) ? sp[3] : 255;
			unsigned int r = sp[0], g = sp[1], b = sp[2];
			unsigned char *dp = drow + (size_t)x * 4;
			dp[0] = (unsigned char)((b * a + 127) / 255);
			dp[1] = (unsigned char)((g * a + 127) / 255);
			dp[2] = (unsigned char)((r * a + 127) / 255);
			dp[3] = (unsigned char)a;
		}
	}
	cairo_surface_mark_dirty(surf);
	g_object_unref(pb);
	return surf;
}
