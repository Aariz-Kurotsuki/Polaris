#include "glass.h"
#include "wallpaper.h"
#include "util.h"
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

bool pglass_gpu_enabled(void) {
	const char *v = getenv("POLARIS_GPU_GLASS");
	return v && v[0] == '1' && v[1] == 0;
}

void pglass_dir(char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	char *dir = polaris_runtime_dir();
	snprintf(out, cap, "%s", dir ? dir : "");
	free(dir);
}

static bool write_atomic(const char *path, const void *data, size_t len) {
	char tmp[640];
	snprintf(tmp, sizeof(tmp), "%s.tmp.%ld", path, (long)getpid());
	int fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
	if (fd < 0)
		return false;
	const unsigned char *p = data;
	size_t off = 0;
	bool ok = true;
	while (off < len) {
		ssize_t n = write(fd, p + off, len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			ok = false;
			break;
		}
		off += (size_t)n;
	}
	if (close(fd) < 0)
		ok = false;
	if (!ok) {
		unlink(tmp);
		return false;
	}
	if (rename(tmp, path) < 0) {
		unlink(tmp);
		return false;
	}
	return true;
}

static void box_blur_h(const unsigned char *src, unsigned char *dst, int w, int h, int r) {
	int win = 2 * r + 1;
	size_t stride = (size_t)w * 4;
	for (int y = 0; y < h; y++) {
		const unsigned char *s = src + (size_t)y * stride;
		unsigned char *d = dst + (size_t)y * stride;
		unsigned int sum[4] = { 0, 0, 0, 0 };
		for (int x = -r; x <= r; x++) {
			int cx = x < 0 ? 0 : (x >= w ? w - 1 : x);
			for (int c = 0; c < 4; c++)
				sum[c] += s[cx * 4 + c];
		}
		for (int x = 0; x < w; x++) {
			for (int c = 0; c < 4; c++)
				d[x * 4 + c] = (unsigned char)((sum[c] + (unsigned)win / 2) / (unsigned)win);
			int add = x + r + 1;
			if (add >= w)
				add = w - 1;
			int sub = x - r;
			if (sub < 0)
				sub = 0;
			for (int c = 0; c < 4; c++)
				sum[c] = sum[c] - s[sub * 4 + c] + s[add * 4 + c];
		}
	}
}

static void box_blur_v(const unsigned char *src, unsigned char *dst, int w, int h, int r) {
	int win = 2 * r + 1;
	for (int x = 0; x < w; x++) {
		const unsigned char *s = src + (size_t)x * 4;
		unsigned char *d = dst + (size_t)x * 4;
		size_t stride = (size_t)w * 4;
		unsigned int sum[4] = { 0, 0, 0, 0 };
		for (int y = -r; y <= r; y++) {
			int cy = y < 0 ? 0 : (y >= h ? h - 1 : y);
			for (int c = 0; c < 4; c++)
				sum[c] += s[(size_t)cy * stride + c];
		}
		for (int y = 0; y < h; y++) {
			for (int c = 0; c < 4; c++)
				d[(size_t)y * stride + c] = (unsigned char)((sum[c] + (unsigned)win / 2) / (unsigned)win);
			int add = y + r + 1;
			if (add >= h)
				add = h - 1;
			int sub = y - r;
			if (sub < 0)
				sub = 0;
			for (int c = 0; c < 4; c++)
				sum[c] = sum[c] - s[(size_t)sub * stride + c] + s[(size_t)add * stride + c];
		}
	}
}

bool pglass_publish(cairo_surface_t *img, int rx, int ry, int rw, int rh, int fit,
		int blur_px, uint32_t bg_rgb, const char *dir) {
	if (!img || !dir || !*dir || rw < 1 || rh < 1)
		return false;
	int sw = cairo_image_surface_get_width(img);
	int sh = cairo_image_surface_get_height(img);
	if (sw < 1 || sh < 1 || cairo_surface_status(img) != CAIRO_STATUS_SUCCESS)
		return false;
	int div = 4;
	while (rw / div > 512 || rh / div > 512)
		div *= 2;
	int iw = rw / div;
	int ih = rh / div;
	if (iw < 8)
		iw = 8;
	if (ih < 8)
		ih = 8;

	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw, ih);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		return false;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgb(cr, (double)((bg_rgb >> 16) & 0xff) / 255.0,
			(double)((bg_rgb >> 8) & 0xff) / 255.0, (double)(bg_rgb & 0xff) / 255.0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		/* Same fit as the displayed wallpaper, applied to the reduced layout copy. */
		pwall_draw_fit(cr, img, sw, sh, 0, 0, iw, ih, fit);
	}
	cairo_destroy(cr);
	cairo_surface_flush(surf);

	unsigned char *src = cairo_image_surface_get_data(surf);
	int stride = cairo_image_surface_get_stride(surf);
	size_t tight = (size_t)iw * (size_t)ih * 4;
	unsigned char *a = xmalloc(tight);
	unsigned char *b = xmalloc(tight);
	if (!a || !b) {
		free(a);
		free(b);
		cairo_surface_destroy(surf);
		return false;
	}
	if (stride == iw * 4) {
		memcpy(a, src, tight);
	} else {
		for (int y = 0; y < ih; y++)
			memcpy(a + (size_t)y * (size_t)iw * 4,
				src + (size_t)y * (size_t)stride, (size_t)iw * 4);
	}
	cairo_surface_destroy(surf);

	int radius = blur_px / div;
	if (radius < 1)
		radius = 1;
	if (radius > 24)
		radius = 24;
	for (int pass = 0; pass < 3; pass++) {
		box_blur_h(a, b, iw, ih, radius);
		box_blur_v(b, a, iw, ih, radius);
	}

	char raw_path[640], meta_path[640];
	snprintf(raw_path, sizeof(raw_path), "%s/glass.raw", dir);
	snprintf(meta_path, sizeof(meta_path), "%s/glass.meta", dir);
	bool ok = write_atomic(raw_path, a, tight);
	if (ok) {
		char meta[256];
		int n = snprintf(meta, sizeof(meta),
			"version=%d\nx=%d\ny=%d\nw=%d\nh=%d\niw=%d\nih=%d\n",
			PGLASS_META_VERSION, rx, ry, rw, rh, iw, ih);
		if (n < 0 || (size_t)n >= sizeof(meta))
			ok = false;
		else
			ok = write_atomic(meta_path, meta, (size_t)n);
	}
	free(a);
	free(b);
	return ok;
}

void pglass_remove_cache(const char *dir) {
	if (!dir || !*dir)
		return;
	char path[640];
	snprintf(path, sizeof(path), "%s/glass.meta", dir);
	unlink(path);
	snprintf(path, sizeof(path), "%s/glass.raw", dir);
	unlink(path);
}

void pglass_free(struct pglass *g) {
	if (!g)
		return;
	if (g->surf) {
		cairo_surface_destroy(g->surf);
		g->surf = NULL;
	}
	free(g->pixels);
	g->pixels = NULL;
	g->ok = false;
}

bool pglass_refresh(struct pglass *g, bool force) {
	if (!g)
		return false;
	if (pglass_gpu_enabled()) {
		pglass_free(g);
		g->ok = true;
		return true;
	}
	time_t now = time(NULL);
	if (!force && g->checked == now)
		return g->ok;
	g->checked = now;
	char dir[256];
	pglass_dir(dir, sizeof(dir));
	if (!dir[0]) {
		pglass_free(g);
		return false;
	}
	char meta_path[640], raw_path[640];
	snprintf(meta_path, sizeof(meta_path), "%s/glass.meta", dir);
	snprintf(raw_path, sizeof(raw_path), "%s/glass.raw", dir);
	struct stat st;
	if (stat(meta_path, &st) < 0 || !S_ISREG(st.st_mode)) {
		pglass_free(g);
		return false;
	}
	if (g->ok && g->mtime.tv_sec == st.st_mtim.tv_sec &&
			g->mtime.tv_nsec == st.st_mtim.tv_nsec)
		return true;
	size_t mlen = 0;
	char *meta = read_file(meta_path, 4096, &mlen);
	if (!meta) {
		pglass_free(g);
		return false;
	}
	int ver = 0, rx = 0, ry = 0, rw = 0, rh = 0, iw = 0, ih = 0;
	int got = sscanf(meta, "version=%d\nx=%d\ny=%d\nw=%d\nh=%d\niw=%d\nih=%d",
		&ver, &rx, &ry, &rw, &rh, &iw, &ih);
	free(meta);
	if (got != 7 || ver != PGLASS_META_VERSION || rw < 1 || rh < 1 || iw < 1 || ih < 1 ||
			iw > 1024 || ih > 1024) {
		pglass_free(g);
		return false;
	}
	size_t want = (size_t)iw * (size_t)ih * 4;
	if (want > 16u * 1024u * 1024u) {
		pglass_free(g);
		return false;
	}
	int fd = open(raw_path, O_RDONLY | O_CLOEXEC);
	if (fd < 0) {
		pglass_free(g);
		return false;
	}
	struct stat rst;
	if (fstat(fd, &rst) < 0 || !S_ISREG(rst.st_mode) || (size_t)rst.st_size != want) {
		close(fd);
		pglass_free(g);
		return false;
	}
	unsigned char *pixels = xmalloc(want);
	size_t off = 0;
	while (off < want) {
		ssize_t n = read(fd, pixels + off, want - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (n == 0)
			break;
		off += (size_t)n;
	}
	close(fd);
	if (off != want) {
		free(pixels);
		pglass_free(g);
		return false;
	}
	cairo_surface_t *surf = cairo_image_surface_create_for_data(pixels,
		CAIRO_FORMAT_ARGB32, iw, ih, iw * 4);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		free(pixels);
		pglass_free(g);
		return false;
	}
	pglass_free(g);
	g->pixels = pixels;
	g->surf = surf;
	g->rx = rx;
	g->ry = ry;
	g->rw = rw;
	g->rh = rh;
	g->iw = iw;
	g->ih = ih;
	g->mtime = st.st_mtim;
	g->ok = true;
	return true;
}

void pglass_paint(struct pglass *g, cairo_t *cr, double gx, double gy, double local_scale) {
	if (!g || !g->ok || !g->surf || !cr)
		return;
	if (local_scale <= 0.01)
		local_scale = 1.0;
	cairo_save(cr);
	cairo_pattern_t *pat = cairo_pattern_create_for_surface(g->surf);
	if (pat) {
		cairo_matrix_t m;
		double sx = (double)g->iw / ((double)g->rw * local_scale);
		double sy = (double)g->ih / ((double)g->rh * local_scale);
		double tx = (gx - (double)g->rx) * (double)g->iw / (double)g->rw;
		double ty = (gy - (double)g->ry) * (double)g->ih / (double)g->rh;
		cairo_matrix_init(&m, sx, 0, 0, sy, tx, ty);
		cairo_pattern_set_matrix(pat, &m);
		cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
		cairo_set_source(cr, pat);
		cairo_paint(cr);
		cairo_pattern_destroy(pat);
	}
	cairo_restore(cr);
}

double pglass_tint_alpha(double base, int strength) {
	if (strength < 0)
		strength = 0;
	if (strength > 100)
		strength = 100;
	if (base < 0.0)
		base = 0.0;
	if (base > 1.0)
		base = 1.0;
	if (strength <= 50) {
		double t = (double)strength / 50.0;
		return 1.0 + (base - 1.0) * t;
	}
	double t = (double)(strength - 50) / 50.0;
	return base * (1.0 - 0.5 * t);
}

void pglass_fill(struct pglass *g, cairo_t *cr, double gx, double gy, double local_scale,
		uint32_t tint, double tint_alpha, bool glass_on) {
	if (!cr)
		return;
	double r = (double)((tint >> 24) & 0xff) / 255.0;
	double gg = (double)((tint >> 16) & 0xff) / 255.0;
	double b = (double)((tint >> 8) & 0xff) / 255.0;
	double a = (double)(tint & 0xff) / 255.0;
	if (glass_on && pglass_gpu_enabled()) {
		/* Real compositor-side blur draws the backdrop; paint only the tint. */
		cairo_set_source_rgba(cr, r, gg, b, a * tint_alpha);
		cairo_paint(cr);
		return;
	}
	if (glass_on && g && g->ok) {
		pglass_paint(g, cr, gx, gy, local_scale);
		cairo_set_source_rgba(cr, r, gg, b, a * tint_alpha);
	} else {
		cairo_set_source_rgba(cr, r, gg, b, a);
	}
	cairo_paint(cr);
}
