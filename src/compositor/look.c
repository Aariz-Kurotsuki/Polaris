#define _XOPEN_SOURCE 700
#include "server.h"
#include "wallpaper.h"
#include "wallpaper_pix.h"
#include "glass.h"
#include "theme.h"
#include "log.h"
#include "stall.h"
#include "util.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <scenefx/types/wlr_scene.h>

/* Phase F "look": the wallpaper image shown behind everything (config path, Mira's
 * active wallpaper or the built-in default) and the blurred copy published as the
 * glass backdrop (see src/common/glass.h). */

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

const char *look_source_name(int source) {
	switch (source) {
	case LOOK_SRC_CONFIG: return "config";
	case LOOK_SRC_MIRA: return "mira";
	case LOOK_SRC_BUILTIN: return "builtin";
	case LOOK_SRC_NONE:
	default: return "none";
	}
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

static bool look_blur_cache_wanted(const struct polaris_server *s) {
	if (!s)
		return false;
	if (strcmp(s->config.blur_mode, "cached") == 0)
		return true;
	return strcmp(s->config.blur_mode, "hybrid") == 0 &&
		s->look.blur_interactive;
}

/* Keeps the optimized wallpaper blur node and the blur nodes' cached mode in
 * sync with blur_mode. Only real content/geometry changes re-dirty the cache;
 * the 2 s wallpaper poll leaves an unchanged cache untouched. */
static void look_blur_update(struct polaris_server *s, bool content_dirty) {
	if (!s || !s->scene)
		return;
	struct look_state *lk = &s->look;
	bool want = look_blur_cache_wanted(s);
	if (lk->optimized_blur) {
		if (want) {
			int rw = lk->rw > 0 ? lk->rw : 1;
			int rh = lk->rh > 0 ? lk->rh : 1;
			bool was_enabled = lk->optimized_blur->node.enabled;
			wlr_scene_optimized_blur_set_size(lk->optimized_blur, rw, rh);
			wlr_scene_node_set_position(&lk->optimized_blur->node, lk->rx, lk->ry);
			if (!was_enabled)
				wlr_scene_node_set_enabled(&lk->optimized_blur->node, true);
			if (!was_enabled || !lk->blur_cached || content_dirty)
				wlr_scene_optimized_blur_mark_dirty(lk->optimized_blur);
			fx_set_blur_mode(s->scene, true);
			lk->blur_cached = true;
		} else {
			if (lk->optimized_blur->node.enabled)
				wlr_scene_node_set_enabled(&lk->optimized_blur->node, false);
			if (lk->blur_cached) {
				fx_set_blur_mode(s->scene, false);
				lk->blur_cached = false;
			}
		}
	} else if (lk->blur_cached) {
		fx_set_blur_mode(s->scene, false);
		lk->blur_cached = false;
	}
}

void server_blur_config_apply(struct polaris_server *s) {
	if (!s)
		return;
	fx_set_blur_data(s->scene, s->config.blur_passes, s->config.blur_radius);
	if (s->look.have_geom)
		look_blur_update(s, false);
}

void server_blur_set_interactive(struct polaris_server *s, bool active) {
	if (!s || strcmp(s->config.blur_mode, "hybrid") != 0)
		return;
	if (s->look.blur_interactive == active)
		return;
	s->look.blur_interactive = active;
	if (s->look.have_geom)
		look_blur_update(s, false);
}

char *server_blur_status_text(struct polaris_server *s, bool json) {
	if (!s)
		return NULL;
	struct fx_blur_stats st;
	fx_blur_stats(s->scene, &st);
	const char *active = s->look.blur_cached ? "cached" : "live";
	struct strbuf sb;
	strbuf_init(&sb);
	if (json) {
		strbuf_append(&sb, "{\"mode\":");
		strbuf_append_json_string(&sb, s->config.blur_mode);
		strbuf_appendf(&sb, ",\"cache\":%s,\"active\":\"%s\",\"passes\":%d,"
			"\"radius\":%d,\"nodes\":%d,\"enabled\":%d,\"cached_nodes\":%d,"
			"\"live_nodes\":%d,\"optimized\":%s,\"interactive\":%s,\"wallpaper\":",
			s->look.blur_cached ? "true" : "false", active, s->config.blur_passes,
			s->config.blur_radius, st.total, st.enabled, st.cached, st.live,
			s->look.optimized_blur ? "true" : "false",
			s->look.blur_interactive ? "true" : "false");
		strbuf_append_json_string(&sb, s->look.wp_resolved);
		strbuf_append(&sb, ",\"fit\":");
		strbuf_append_json_string(&sb, pwall_fit_name(s->look.wp_fit));
		strbuf_append(&sb, "}");
	} else {
		strbuf_appendf(&sb, "mode %s\ncache %s\nactive %s\npasses %d\nradius %d\n"
			"nodes %d enabled %d cached %d live %d\noptimized %s\ninteractive %s\n"
			"wallpaper %s fit %s\n",
			s->config.blur_mode, s->look.blur_cached ? "on" : "off", active,
			s->config.blur_passes, s->config.blur_radius, st.total, st.enabled,
			st.cached, st.live, s->look.optimized_blur ? "yes" : "no",
			s->look.blur_interactive ? "yes" : "no",
			s->look.wp_resolved[0] ? s->look.wp_resolved : "none",
			pwall_fit_name(s->look.wp_fit));
	}
	return sb.data;
}

static void look_expand(const char *in, char *out, size_t cap) {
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

/* One wallpaper candidate (source + resolved path + change identity). */
struct wp_cand {
	int source;
	char path[600];
	char id[800];
	bool builtin;
};

#define WP_MAX_CAND 3

static bool look_stat_ok(const char *path) {
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0;
}

static void look_make_id(const char *tag, const char *path, char *id, size_t cap) {
	struct stat st;
	if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
		snprintf(id, cap, "%s|%s|%lld|%lld.%ld", tag, path, (long long)st.st_size,
			(long long)st.st_mtim.tv_sec, st.st_mtim.tv_nsec);
	} else {
		snprintf(id, cap, "%s|%s|0", tag, path);
	}
}

static int look_build_candidates(struct polaris_server *s, struct wp_cand *c, int max) {
	int n = 0;
	const char *cfg = s->config.wallpaper;
	bool force_default = cfg && strcmp(cfg, "default") == 0;

	if (!force_default && cfg && cfg[0] && n < max) {
		char ex[600];
		look_expand(cfg, ex, sizeof(ex));
		if (look_stat_ok(ex)) {
			char *rp = realpath(ex, NULL);
			const char *p = rp ? rp : ex;
			struct wp_cand *w = &c[n];
			memset(w, 0, sizeof(*w));
			w->source = LOOK_SRC_CONFIG;
			snprintf(w->path, sizeof(w->path), "%s", p);
			look_make_id("F", w->path, w->id, sizeof(w->id));
			n++;
			free(rp);
		} else {
			char key[720];
			snprintf(key, sizeof(key), "cfg|%s", cfg);
			if (strcmp(key, s->look.warn_key) != 0) {
				snprintf(s->look.warn_key, sizeof(s->look.warn_key), "%s", key);
				LOG_WARN("wallpaper '%s' is missing or unreadable", cfg);
			}
		}
	}

	if (!force_default && n < max) {
		char *mira = pwall_mira_active();
		if (mira) {
			if (look_stat_ok(mira)) {
				struct wp_cand *w = &c[n];
				memset(w, 0, sizeof(*w));
				w->source = LOOK_SRC_MIRA;
				snprintf(w->path, sizeof(w->path), "%s", mira);
				look_make_id("F", w->path, w->id, sizeof(w->id));
				n++;
			}
			free(mira);
		}
	}

	if (n < max) {
		/* The built-in sky is procedural: render it directly at layout size
		 * instead of generating/decoding a PNG on startup. */
		struct wp_cand *w = &c[n];
		memset(w, 0, sizeof(*w));
		w->source = LOOK_SRC_BUILTIN;
		w->builtin = true;
		w->path[0] = 0;
		snprintf(w->id, sizeof(w->id), "B|mem|%dx%d", s->look.rw, s->look.rh);
		n++;
	}
	return n;
}

/* Loads one candidate into the scene node and (when enabled) publishes the glass
 * backdrop from the same decoded image. Returns false when decoding failed. */
static bool look_load_candidate(struct polaris_server *s, const struct wp_cand *cand,
		int rx, int ry, int rw, int rh, int fit, uint32_t bg_rgb, bool live) {
	struct look_state *lk = &s->look;
	cairo_surface_t *img = NULL;
	if (cand->builtin) {
		/* Render at layout size (capped so huge multi-output layouts stay small);
		 * pwall_draw_fit scales it to the layout box. */
		int maxd = rw > rh ? rw : rh;
		double sc = maxd > 2560 ? 2560.0 / (double)maxd : 1.0;
		int bw = (int)(rw * sc + 0.5), bh = (int)(rh * sc + 0.5);
		img = pwall_builtin_surface(bw, bh);
	} else {
		img = pwall_load_image(cand->path, 4096);
	}
	if (!img || cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) {
		if (img)
			cairo_surface_destroy(img);
		/* Remember file candidates so the next candidate is used without retrying
		 * a broken file every poll; a rebuilt cache PNG gets one more chance. */
		if (cand->builtin && cand->path[0]) {
			unlink(cand->path);
		} else {
			snprintf(lk->failed_id, sizeof(lk->failed_id), "%s", cand->id);
		}
		if (strcmp(lk->warn_key, cand->id) != 0) {
			snprintf(lk->warn_key, sizeof(lk->warn_key), "%s", cand->id);
			if (cand->builtin)
				LOG_WARN("built-in wallpaper could not be rendered");
			else
				LOG_WARN("wallpaper '%s' could not be decoded", cand->path);
		}
		return false;
	}
	int sw = cairo_image_surface_get_width(img);
	int sh = cairo_image_surface_get_height(img);
	if (sw < 1 || sh < 1) {
		cairo_surface_destroy(img);
		snprintf(lk->failed_id, sizeof(lk->failed_id), "%s", cand->id);
		return false;
	}

	/* Seed the wallpaper-derived theme cache from the decoded image so shell
	 * apps (which do not decode JPEG/WebP) can pick up its colours. Done once
	 * per path/mtime/size so fit changes do not rewrite the cache file. */
	if (!cand->builtin && cand->path[0]) {
		struct stat tst;
		char seed[1024];
		if (stat(cand->path, &tst) == 0 && S_ISREG(tst.st_mode))
			snprintf(seed, sizeof(seed), "%s|%lld|%ld|%lld", cand->path,
				(long long)tst.st_mtim.tv_sec, (long)tst.st_mtim.tv_nsec,
				(long long)tst.st_size);
		else
			snprintf(seed, sizeof(seed), "%s", cand->path);
		if (strcmp(seed, lk->theme_seeded) != 0) {
			struct ptheme tw;
			if (ptheme_wallpaper_from_surface(&tw, cand->path, img, NULL))
				snprintf(lk->theme_seeded, sizeof(lk->theme_seeded), "%s", seed);
		}
	}

	struct look_buffer *lb = look_buffer_create(rw, rh);
	if (!lb) {
		cairo_surface_destroy(img);
		snprintf(lk->failed_id, sizeof(lk->failed_id), "%s", cand->id);
		return false;
	}
	cairo_surface_t *surf = cairo_image_surface_create_for_data(lb->data,
		CAIRO_FORMAT_ARGB32, rw, rh, (int)lb->stride);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&lb->base);
		cairo_surface_destroy(img);
		snprintf(lk->failed_id, sizeof(lk->failed_id), "%s", cand->id);
		return false;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgb(cr, (double)((bg_rgb >> 16) & 0xff) / 255.0,
			(double)((bg_rgb >> 8) & 0xff) / 255.0,
			(double)(bg_rgb & 0xff) / 255.0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		pwall_draw_fit(cr, img, sw, sh, 0, 0, rw, rh, fit);
	}
	cairo_destroy(cr);
	cairo_surface_flush(surf);
	cairo_surface_destroy(surf);

	if (lk->wallpaper_node) {
		wlr_scene_buffer_set_buffer(lk->wallpaper_node, &lb->base);
		wlr_scene_buffer_set_dest_size(lk->wallpaper_node, rw, rh);
		wlr_scene_node_set_position(&lk->wallpaper_node->node, rx, ry);
		wlr_scene_node_set_enabled(&lk->wallpaper_node->node, !live);
	}
	wlr_buffer_drop(&lb->base);

	lk->wp_valid = true;
	lk->live_hidden = live;
	lk->wp_source = cand->source;
	lk->wp_fit = fit;
	lk->bg_color = bg_rgb;
	if (cand->builtin)
		snprintf(lk->wp_resolved, sizeof(lk->wp_resolved), "builtin");
	else
		snprintf(lk->wp_resolved, sizeof(lk->wp_resolved), "%s", cand->path);
	snprintf(lk->wp_loaded, sizeof(lk->wp_loaded), "%s", cand->id);

	/* Publish the blurred backdrop from the same fitted image, unless the
	 * compositor provides real GPU backdrop blur (SceneFX). */
	if (pshell_config_blur(&s->config) && !pglass_gpu_enabled()) {
		char dir[256];
		pglass_dir(dir, sizeof(dir));
		bool ok = pglass_publish(img, rx, ry, rw, rh, fit, PGLASS_DEFAULT_BLUR, bg_rgb, dir);
		lk->glass_published = ok;
		lk->want_glass = true;
		pglass_refresh(&lk->glass, true);
	} else if (pshell_config_blur(&s->config)) {
		lk->glass_published = false;
		lk->want_glass = true;
		pglass_refresh(&lk->glass, true);
	} else {
		lk->want_glass = false;
	}
	cairo_surface_destroy(img);
	return true;
}

static void look_refresh(struct polaris_server *s) {
	if (!s || !s->look.wallpaper_node)
		return;
	struct look_state *lk = &s->look;
	int rx, ry, rw, rh;
	look_layout_box(s, &rx, &ry, &rw, &rh);
	bool geom_changed = !lk->have_geom || lk->rx != rx || lk->ry != ry ||
		lk->rw != rw || lk->rh != rh;

	int fit = pwall_fit_from_name(s->config.wallpaper_fit);
	if (fit < 0)
		fit = PWALL_FIT_COVER;
	uint32_t bg_rgb = s->theme.bg & 0xFFFFFFu;
	bool live = pwall_mira_live_active();
	bool glass_on = pshell_config_blur(&s->config);

	lk->rx = rx; lk->ry = ry; lk->rw = rw; lk->rh = rh;
	lk->have_geom = true;

	struct wp_cand cands[WP_MAX_CAND];
	int ncand = look_build_candidates(s, cands, WP_MAX_CAND);

	bool fit_changed = fit != lk->wp_fit;
	bool bg_changed = bg_rgb != lk->bg_color;
	bool glass_newly_on = glass_on && !lk->want_glass;
	bool was_valid = lk->wp_valid;
	bool reloaded = false;
	bool shown = false;
	for (int i = 0; i < ncand; i++) {
		struct wp_cand *cand = &cands[i];
		if (lk->failed_id[0] && strcmp(cand->id, lk->failed_id) == 0)
			continue;
		bool same = lk->wp_valid && strcmp(cand->id, lk->wp_loaded) == 0;
		bool need_load = !same || geom_changed || fit_changed || bg_changed ||
			glass_newly_on;
		if (need_load) {
			if (!look_load_candidate(s, cand, rx, ry, rw, rh, fit, bg_rgb, live))
				continue; /* failed_id set; try the next candidate */
			reloaded = true;
		} else {
			lk->live_hidden = live;
			if (lk->wallpaper_node)
				wlr_scene_node_set_enabled(&lk->wallpaper_node->node, !live);
		}
		shown = true;
		break;
	}

	char dir[256];
	pglass_dir(dir, sizeof(dir));
	if (!shown) {
		/* Nothing could be displayed: keep the theme background only. */
		if (lk->wallpaper_node) {
			wlr_scene_buffer_set_buffer(lk->wallpaper_node, NULL);
			wlr_scene_node_set_enabled(&lk->wallpaper_node->node, false);
		}
		lk->wp_valid = false;
		lk->wp_source = LOOK_SRC_NONE;
		lk->wp_resolved[0] = 0;
		lk->wp_loaded[0] = 0;
		lk->live_hidden = live;
		lk->wp_fit = fit;
		lk->bg_color = bg_rgb;
		lk->want_glass = glass_on;
		if (lk->glass_published || glass_on) {
			pglass_remove_cache(dir);
			lk->glass_published = false;
			pglass_refresh(&lk->glass, true);
		}
	} else {
		if (!glass_on) {
			lk->want_glass = false;
			if (lk->glass_published) {
				pglass_remove_cache(dir);
				lk->glass_published = false;
				pglass_refresh(&lk->glass, true);
			} else {
				pglass_refresh(&lk->glass, false);
			}
		} else {
			lk->want_glass = true;
			pglass_refresh(&lk->glass, geom_changed || fit_changed ||
				bg_changed || glass_newly_on);
		}
	}

	if (!shown && was_valid)
		reloaded = true;
	/* Keep the cached wallpaper blur in step with content/geometry/mode. */
	look_blur_update(s, geom_changed || fit_changed || bg_changed || reloaded);

	/* Notify listeners when the published wallpaper description changed. */
	if (lk->notified_source != lk->wp_source || lk->notified_fit != lk->wp_fit ||
			lk->notified_live != lk->live_hidden ||
			strcmp(lk->notified_resolved, lk->wp_resolved) != 0) {
		lk->notified_source = lk->wp_source;
		lk->notified_fit = lk->wp_fit;
		lk->notified_live = lk->live_hidden;
		snprintf(lk->notified_resolved, sizeof(lk->notified_resolved), "%s",
			lk->wp_resolved);
		server_notify_changed(s);
	}
}

static int look_poll_cb(void *data) {
	struct polaris_server *s = data;
	look_refresh(s);
	if (s->look.poll_timer)
		wl_event_source_timer_update(s->look.poll_timer, 2000);
	return 0;
}

void server_look_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->look, 0, sizeof(s->look));
	if (s->layer_bg) {
		s->look.wallpaper_node = wlr_scene_buffer_create(s->layer_bg, NULL);
		if (s->look.wallpaper_node)
			wlr_scene_node_set_enabled(&s->look.wallpaper_node->node, false);
		/* Sits above the wallpaper/bg rect and below every blur node; only
		 * enabled by cached/hybrid mode. */
		s->look.optimized_blur = wlr_scene_optimized_blur_create(s->layer_bg, 1, 1);
		if (s->look.optimized_blur)
			wlr_scene_node_set_enabled(&s->look.optimized_blur->node, false);
	}
	server_blur_config_apply(s);
	if (s->loop) {
		s->look.poll_timer = wl_event_loop_add_timer(s->loop, look_poll_cb, s);
		if (s->look.poll_timer)
			wl_event_source_timer_update(s->look.poll_timer, 2000);
	}
	/* The first wallpaper/glass load is deferred by main.c until after the
	 * backend starts, so the desktop and bar appear without waiting for a
	 * large image decode. */
}

void server_look_reload(struct polaris_server *s) {
	uint64_t stall_t0 = STALL_BEGIN();
	look_refresh(s);
	STALL_END(stall_t0, "look reload (wallpaper decode)");
}

void server_look_layout(struct polaris_server *s) {
	uint64_t stall_t0 = STALL_BEGIN();
	look_refresh(s);
	STALL_END(stall_t0, "look layout");
}

void server_look_fini(struct polaris_server *s) {
	if (!s)
		return;
	if (s->look.poll_timer) {
		wl_event_source_remove(s->look.poll_timer);
		s->look.poll_timer = NULL;
	}
	pglass_free(&s->look.glass);
	if (s->look.optimized_blur) {
		wlr_scene_node_destroy(&s->look.optimized_blur->node);
		s->look.optimized_blur = NULL;
	}
	s->look.blur_cached = false;
	s->look.blur_interactive = false;
	if (s->look.wallpaper_node) {
		wlr_scene_node_destroy(&s->look.wallpaper_node->node);
		s->look.wallpaper_node = NULL;
	}
}
