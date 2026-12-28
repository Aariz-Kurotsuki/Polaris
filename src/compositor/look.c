#include "server.h"
#include "glass.h"
#include "log.h"
#include "util.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/types/wlr_scene.h>

/* Phase E "look": the wallpaper image shown behind everything and the one-time
 * blurred copy published as the glass backdrop (see src/common/glass.h). */

struct look_buffer {
	struct wlr_buffer base;
	unsigned char *data;
	size_t stride;
	int width, height;
};

static void look_buffer_destroy(struct wlr_buffer *buf) {
	struct look_buffer *lb = wl_container_of(buf, lb, base);
	free(lb->data);
	free(lb);
}

static bool look_buffer_begin_access(struct wlr_buffer *buf, uint32_t flags,
		void **data, uint32_t *format, size_t *stride) {
	(void)flags;
	struct look_buffer *lb = wl_container_of(buf, lb, base);
	*data = lb->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = lb->stride;
	return true;
}

static void look_buffer_end_access(struct wlr_buffer *buf) {
	(void)buf;
}

static const struct wlr_buffer_impl look_buffer_impl = {
	.destroy = look_buffer_destroy,
	.begin_data_ptr_access = look_buffer_begin_access,
	.end_data_ptr_access = look_buffer_end_access,
};

static struct look_buffer *look_buffer_create(int w, int h) {
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	/* Keep a single wallpaper at a sane size; a wildly large virtual layout
	 * falls back to the plain background colour instead of exhausting memory. */
	if (w > 8192 || h > 8192 || (long long)w * (long long)h > 40ll * 1024ll * 1024ll)
		return NULL;
	struct look_buffer *lb = xcalloc(1, sizeof(*lb));
	lb->stride = (size_t)w * 4;
	lb->data = xcalloc((size_t)h, lb->stride);
	lb->width = w;
	lb->height = h;
	wlr_buffer_init(&lb->base, &look_buffer_impl, w, h);
	return lb;
}

static void look_layout_box(struct polaris_server *s, int *x, int *y, int *w, int *h) {
	struct wlr_box lb = {0};
	if (s->output_layout)
		wlr_output_layout_get_box(s->output_layout, NULL, &lb);
	if (lb.width < 1 || lb.height < 1) {
		lb.x = 0;
		lb.y = 0;
		lb.width = 1280;
		lb.height = 800;
	}
	*x = lb.x;
	*y = lb.y;
	*w = lb.width;
	*h = lb.height;
}

static void look_resolve_wallpaper(const char *in, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!in || !*in)
		return;
	if (in[0] == '~' && in[1] == '/') {
		const char *home = getenv("HOME");
		if (home && home[0])
			snprintf(out, cap, "%s/%s", home, in + 2);
		else
			snprintf(out, cap, "%s", in);
		return;
	}
	snprintf(out, cap, "%s", in);
}

static bool look_stat_wallpaper(const char *resolved, struct timespec *mtime, long long *size) {
	if (!resolved || !*resolved)
		return false;
	struct stat st;
	if (stat(resolved, &st) < 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
		return false;
	if (mtime)
		*mtime = st.st_mtim;
	if (size)
		*size = (long long)st.st_size;
	return true;
}

static void look_set_wallpaper(struct polaris_server *s, const char *resolved, bool valid) {
	struct look_state *lk = &s->look;
	if (!lk->wallpaper_node)
		return;
	wlr_scene_buffer_set_buffer(lk->wallpaper_node, NULL);
	wlr_scene_node_set_enabled(&lk->wallpaper_node->node, false);
	lk->wp_valid = false;
	if (!valid || !resolved || !*resolved)
		return;
	int rx = lk->rx, ry = lk->ry, rw = lk->rw, rh = lk->rh;
	cairo_surface_t *img = cairo_image_surface_create_from_png(resolved);
	if (!img)
		return;
	if (cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(img);
		return;
	}
	int sw = cairo_image_surface_get_width(img);
	int sh = cairo_image_surface_get_height(img);
	if (sw < 1 || sh < 1) {
		cairo_surface_destroy(img);
		return;
	}
	struct look_buffer *lb = look_buffer_create(rw, rh);
	if (!lb) {
		cairo_surface_destroy(img);
		return;
	}
	cairo_surface_t *surf = cairo_image_surface_create_for_data(lb->data,
		CAIRO_FORMAT_ARGB32, rw, rh, (int)lb->stride);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&lb->base);
		cairo_surface_destroy(img);
		return;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		double br, bg, bb, ba;
		ptheme_rgba(s->theme.bg, &br, &bg, &bb, &ba);
		cairo_set_source_rgba(cr, br, bg, bb, 1.0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		double fx = (double)rw / (double)sw;
		double fy = (double)rh / (double)sh;
		double factor = fx > fy ? fx : fy;
		double dw = (double)sw * factor;
		double dh = (double)sh * factor;
		cairo_save(cr);
		cairo_rectangle(cr, 0, 0, rw, rh);
		cairo_clip(cr);
		cairo_translate(cr, ((double)rw - dw) / 2.0, ((double)rh - dh) / 2.0);
		cairo_scale(cr, factor, factor);
		cairo_set_source_surface(cr, img, 0, 0);
		cairo_pattern_t *pat = cairo_get_source(cr);
		cairo_pattern_set_filter(pat, CAIRO_FILTER_GOOD);
		cairo_pattern_set_extend(pat, CAIRO_EXTEND_PAD);
		cairo_paint(cr);
		cairo_restore(cr);
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);
	cairo_surface_flush(surf);
	cairo_surface_destroy(img);

	wlr_scene_buffer_set_buffer(lk->wallpaper_node, &lb->base);
	wlr_scene_buffer_set_dest_size(lk->wallpaper_node, rw, rh);
	wlr_scene_node_set_position(&lk->wallpaper_node->node, rx, ry);
	wlr_scene_node_set_enabled(&lk->wallpaper_node->node, true);
	wlr_buffer_drop(&lb->base);
	lk->wp_valid = true;
}

static void look_refresh(struct polaris_server *s) {
	if (!s || !s->look.wallpaper_node)
		return;
	struct look_state *lk = &s->look;
	int rx, ry, rw, rh;
	look_layout_box(s, &rx, &ry, &rw, &rh);
	bool geom_changed = !lk->have_geom || lk->rx != rx || lk->ry != ry ||
		lk->rw != rw || lk->rh != rh;
	bool need_publish = geom_changed;

	char resolved[600] = "";
	look_resolve_wallpaper(s->config.wallpaper, resolved, sizeof(resolved));
	struct timespec mtime = {0};
	long long size = 0;
	bool exist = look_stat_wallpaper(resolved, &mtime, &size);
	bool wp_changed = strcmp(resolved, lk->wp_resolved) != 0 || exist != lk->wp_exists ||
		(exist && (mtime.tv_sec != lk->wp_mtime.tv_sec ||
			mtime.tv_nsec != lk->wp_mtime.tv_nsec || size != lk->wp_size));

	lk->rx = rx; lk->ry = ry; lk->rw = rw; lk->rh = rh;
	lk->have_geom = true;
	snprintf(lk->wp_resolved, sizeof(lk->wp_resolved), "%s", resolved);
	lk->wp_exists = exist;
	lk->wp_mtime = mtime;
	lk->wp_size = size;

	if (geom_changed || wp_changed) {
		bool ok = exist;
		if (ok) {
			/* look_set_wallpaper clears wp_valid first, so remember the old state
			 * only for change detection (already captured above). */
			look_set_wallpaper(s, resolved, true);
			ok = lk->wp_valid;
		} else {
			look_set_wallpaper(s, NULL, false);
		}
		if (!ok && exist) {
			static time_t warned_at;
			time_t now = time(NULL);
			if (warned_at != now) {
				warned_at = now;
				LOG_WARN("wallpaper '%s' could not be loaded (PNG expected)", resolved);
			}
		}
		need_publish = true;
	}

	bool want_glass = s->config.glass && lk->wp_valid;
	char dir[256];
	pglass_dir(dir, sizeof(dir));
	if (need_publish || (want_glass && !lk->glass_published)) {
		if (want_glass) {
			bool ok = pglass_publish(resolved, rx, ry, rw, rh, PGLASS_DEFAULT_BLUR, dir);
			lk->glass_published = ok;
			pglass_refresh(&lk->glass, true);
		} else {
			pglass_remove_cache(dir);
			lk->glass_published = false;
			pglass_refresh(&lk->glass, true);
		}
	} else if (!want_glass && lk->glass_published) {
		pglass_remove_cache(dir);
		lk->glass_published = false;
		pglass_refresh(&lk->glass, true);
	} else {
		pglass_refresh(&lk->glass, false);
	}
}

void server_look_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->look, 0, sizeof(s->look));
	if (s->layer_bg) {
		s->look.wallpaper_node = wlr_scene_buffer_create(s->layer_bg, NULL);
		if (s->look.wallpaper_node)
			wlr_scene_node_set_enabled(&s->look.wallpaper_node->node, false);
	}
	look_refresh(s);
}

void server_look_reload(struct polaris_server *s) {
	look_refresh(s);
}

void server_look_layout(struct polaris_server *s) {
	look_refresh(s);
}

void server_look_fini(struct polaris_server *s) {
	if (!s)
		return;
	pglass_free(&s->look.glass);
	if (s->look.wallpaper_node) {
		wlr_scene_node_destroy(&s->look.wallpaper_node->node);
		s->look.wallpaper_node = NULL;
	}
}
