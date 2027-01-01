#define _GNU_SOURCE
/* polaris-lock: native ext-session-lock-v1 client for Polaris.
 *
 * One process renders every output, authenticates through PAM in a worker
 * thread, and draws Polaris Shell glass cards from the active theme and
 * wallpaper. The full scene is cached as a "still" layer; while locked, the
 * seal emblem animates at a low frame rate and each idle frame repaints only
 * the seal's small region. Reveal, power menu and confirmation transitions
 * are short 30 fps runs. System stats refresh every 0.5 s.
 * SPDX-License-Identifier: MIT */
#include "auth.h"
#include "draw.h"
#include "lockcore.h"
#include "stats.h"

#include "config.h"
#include "ipc.h"
#include "log.h"
#include "mediameta.h"
#include "shellstyle.h"
#include "theme.h"
#include "util.h"
#include "wallpaper.h"
#include "wallpaper_pix.h"

#include <cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <poll.h>
#include <pthread.h>
#include <pwd.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/utsname.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include <xkbcommon/xkbcommon.h>

#include "ext-session-lock-v1-client-protocol.h"

#ifndef MFD_CLOEXEC
#define MFD_CLOEXEC 0x0001U
#endif
#ifndef SYS_memfd_create
#error "memfd_create syscall is required"
#endif

#define REVEAL_SECONDS 0.45
#define STATS_INTERVAL 0.5
#define MENU_SECONDS 0.18
#define CONFIRM_SECONDS 0.20
#define LOCK_CONFIRM_SECONDS 15.0
#define FRAME_PERIOD (1.0 / 30.0)     /* transitions run at 30 fps */
/* Idle seal motion runs on an integer number of output vblanks per frame
 * (two at 60 Hz = 30 fps) so every tick lands on the same phase of the
 * display refresh instead of slipping against it. The timer deadline is
 * advanced by whole periods and resynced from wl_surface.frame callbacks. */
#define AMBIENT_TARGET_FPS 30.0
#define AMBIENT_LEAD 0.004
#define DEFAULT_REFRESH_HZ 60
#define MIN_REFRESH_HZ 24
#define MAX_REFRESH_HZ 360
#define MAX_PASS 255

struct lock_app;
struct lock_output;

struct lock_buf {
	struct wl_buffer *buffer;
	void *data;
	size_t size;
	int w, h;
	bool busy;
	struct lock_output *out;
};

struct lock_output {
	struct wl_list link;
	struct lock_app *app;
	uint32_t global_name;
	char name[48];
	struct wl_output *wl_output;
	struct wl_surface *surface;
	struct ext_session_lock_surface_v1 *lock_surface;
	int scale;
	uint32_t w, h;
	bool configured;
	bool dirty;          /* full redraw needed */
	bool stats_due;      /* repaint only the SYSTEM card region */
	bool ambient_due;    /* ambient-only repaint of the seal region */
	bool prompt_due;     /* focused prompt-only repaint */
	bool anim_due;       /* animated image card frame(s) */
	int refresh_hz;      /* current mode refresh rate, 0 = unknown */
	struct wl_callback *frame_cb; /* pending wl_surface.frame callback */
	struct lock_buf *buf;
	struct lock_bg bg;
	bool bg_valid;
	cairo_surface_t *still; /* logical-size static scene (no seal motion) */
	bool still_valid;
	/* While the prompt is focused out->still holds the cached blurred and
	 * dimmed backdrop ("focus base") instead of the still layer, and
	 * still_valid stays false. The base is kept for the whole focus
	 * session and only rebuilt when the output size changes. */
	bool focus_valid;
};

struct auth_result {
	int code;
	char msg[128];
};

struct auth_job {
	struct lock_auth_ctx ctx;
	int write_fd;
};

struct lock_app {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	uint32_t compositor_version;
	struct wl_shm *shm;
	struct wl_seat *seat;
	uint32_t seat_version;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct ext_session_lock_manager_v1 *manager;
	struct ext_session_lock_v1 *lock;
	struct wl_list outputs;
	bool locked;
	bool quit;
	int exit_code;

	/* input and presentation state */
	enum lock_phase phase;
	enum lock_popup popup;
	int pending_action;
	int hover_item;
	int hover_confirm;
	bool power_hover;
	struct lock_output *ptr_out;
	double ptr_x, ptr_y;
	double reveal_start;
	bool relayout;
	double anim_start;      /* monotonic reference for the ambient seal clock */
	double next_anim;       /* deadline of the next ambient frame */
	double ambient_period;  /* vblank-aligned ambient frame period */
	int refresh_hz;         /* best known output refresh rate */
	double menu_start;      /* power menu open animation start */
	double confirm_start;   /* confirmation dialog open animation start */
	int confirm_remaining;  /* seconds until the confirmation auto-cancels */
	bool menu_done;         /* final menu frame drawn */
	bool confirm_done;      /* final confirmation frame drawn */

	/* keyboard: key-down bitmap detects compositor-injected repeats */
	struct xkb_context *xkb_ctx;
	struct xkb_keymap *xkb_keymap;
	struct xkb_state *xkb_state;
	uint32_t key_down[32]; /* bit per evdev keycode (0..1023) */

	/* password: transient memory only, wiped on submit/cancel/exit */
	char pass[MAX_PASS + 1];
	size_t pass_len;
	int pass_chars;
	char error[128];
	char status[64];

	/* configuration, theme and wallpaper */
	struct pconfig cfg;
	struct ptheme theme;
	const char *quote;
	char user[64];
	char host[128];
	char pam_service[64];
	char pam_confdir[512];
	cairo_surface_t *wall;
	int wall_w, wall_h;
	char wall_key_path[1024]; /* resolved image path keying the colour cache */
	bool lock_bg_custom;    /* separate lock background loaded successfully */

	/* session/clock/stats */
	char clock[16];
	char date[64];
	long long minute_key;
	struct lock_stats stats;
	double next_stats;

	/* PAM worker */
	bool checking;
	int auth_rfd;
	pthread_t auth_thread;
	int fail_count;
	double cooldown_until;
	bool caps_on;
	char layout[24];
	bool low_battery;

	/* Inline notes editor: double-click a notes custom card to edit it. */
	bool note_editing;
	int note_index;
	char note_text[LOCKLAYOUT_CUSTOM_CONTENT_MAX];
	size_t note_len;
	size_t note_cursor;
	char note_error[64];
	double last_card_click;
	int last_card_click_idx;

	/* Optional user lock layout (cards, style) and media snapshot. */
	struct locklayout llayout;
	bool has_llayout;
	bool media_active;
	char media_title[MEDIAMETA_TITLE_MAX];
	char media_artist[MEDIAMETA_ARTIST_MAX];
	char media_status[MEDIAMETA_STATUS_MAX];
	char media_art[MEDIAMETA_ARTFILE_MAX];
	cairo_surface_t *media_art_surf;
};

static void mark_all_dirty(struct lock_app *app);
static void lock_media_refresh(struct lock_app *app, bool force);
static void lock_media_cmd(const char *cmd);
static void render_output(struct lock_output *out);
static void submit_password(struct lock_app *app);
static void handle_auth_result(struct lock_app *app);
static void press_key(struct lock_app *app, xkb_keycode_t keycode, bool is_repeat);
static void update_clock(struct lock_app *app, bool force);

/* ---- small helpers ---------------------------------------------------- */

static double mono_now(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0.0;
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static void wipe_password(struct lock_app *app) {
	lock_wipe(app->pass, sizeof(app->pass));
	app->pass_len = 0;
	app->pass_chars = 0;
}

static void mark_all_dirty(struct lock_app *app) {
	if (!app)
		return;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link)
		out->dirty = true;
}

/* True while the blurred prompt is on screen (REVEAL, INPUT or CHECKING). */
static bool app_prompt_focused(const struct lock_app *app) {
	if (!app || app->popup != LOCK_POPUP_NONE)
		return false;
	return app->phase == LOCK_PHASE_REVEAL || app->phase == LOCK_PHASE_INPUT ||
		app->phase == LOCK_PHASE_CHECKING;
}

/* Marks a state change that only touches the focused prompt: when the
 * blurred base is already cached this becomes a small partial repaint. */
static void mark_prompt_dirty(struct lock_app *app) {
	if (!app)
		return;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link) {
		if (out->dirty)
			continue;
		if (app_prompt_focused(app))
			out->prompt_due = true;
		else
			out->dirty = true;
	}
}

/* Requests a cheap partial frame (seal region only) on every output that is
 * not already scheduled for a full redraw. */
static void mark_ambient(struct lock_app *app) {
	if (!app)
		return;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link)
		if (!out->dirty)
			out->ambient_due = true;
}

/* Requests a partial frame for animated image cards on every output. */
static void mark_anim_cards(struct lock_app *app) {
	if (!app)
		return;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link)
		if (!out->dirty)
			out->anim_due = true;
}

/* True when some output can accept a frame right now. A buffer still held by
 * the compositor means that surface is not being consumed (for example a
 * blanked output), so ambient animation must not wake the process for it. */
static bool any_output_ready(struct lock_app *app) {
	if (!app)
		return false;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link) {
		if (!out->configured || !out->surface)
			continue;
		if (!out->buf || !out->buf->busy)
			return true;
	}
	return false;
}

/* Requests a SYSTEM-card-only frame after a stats sample. */
static void mark_stats(struct lock_app *app) {
	if (!app)
		return;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link)
		if (!out->dirty)
			out->stats_due = true;
}

/* Ambient frame period: the smallest whole number of output vblanks that
 * does not exceed the 30 fps target (2 vblanks at 60 Hz, 4 at 120 Hz). */
static double ambient_period_for_hz(int hz) {
	if (hz < MIN_REFRESH_HZ)
		hz = MIN_REFRESH_HZ;
	if (hz > MAX_REFRESH_HZ)
		hz = MAX_REFRESH_HZ;
	int step = (int)((double)hz / AMBIENT_TARGET_FPS + 0.5);
	if (step < 1)
		step = 1;
	return (double)step / (double)hz;
}

static struct lock_output *output_for_surface(struct lock_app *app,
		struct wl_surface *surface) {
	if (!app || !surface)
		return NULL;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link)
		if (out->surface == surface)
			return out;
	return NULL;
}

/* ---- buffers and rendering -------------------------------------------- */

static void buffer_release(void *data, struct wl_buffer *buffer) {
	(void)buffer;
	struct lock_buf *b = data;
	if (!b)
		return;
	b->busy = false;
	if (!b->out)
		return;
	/* A late release must not replay a missed ambient frame on top of the
	 * next scheduled tick: drop it and let the regular timer paint the
	 * next one. Full redraws and stats updates are still never lost. */
	if (!b->out->dirty && !b->out->stats_due && !b->out->prompt_due)
		b->out->ambient_due = false;
	if (b->out->dirty || b->out->stats_due || b->out->prompt_due)
		render_output(b->out);
}

static const struct wl_buffer_listener buffer_listener = {
	.release = buffer_release,
};

static void buffer_free(struct lock_buf *b, bool send_destroy) {
	if (!b)
		return;
	if (send_destroy && b->buffer)
		wl_buffer_destroy(b->buffer);
	if (b->data && b->size > 0)
		munmap(b->data, b->size);
	free(b);
}

static struct lock_buf *buffer_create(struct lock_output *out, int pw, int ph) {
	if (!out || !out->app || !out->app->shm)
		return NULL;
	if (pw < 1 || ph < 1 || pw > 16384 || ph > 16384)
		return NULL;
	size_t stride = (size_t)pw * 4;
	if ((size_t)ph > (size_t)INT32_MAX / stride)
		return NULL;
	size_t size = stride * (size_t)ph;
	if (size > (size_t)INT32_MAX)
		return NULL;
	int fd = (int)syscall(SYS_memfd_create, "polaris-lock", (unsigned int)MFD_CLOEXEC);
	if (fd < 0)
		return NULL;
	if (ftruncate(fd, (off_t)size) != 0) {
		close(fd);
		return NULL;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(out->app->shm, fd, (int32_t)size);
	if (!pool) {
		munmap(data, size);
		close(fd);
		return NULL;
	}
	struct lock_buf *b = calloc(1, sizeof(*b));
	if (!b) {
		wl_shm_pool_destroy(pool);
		munmap(data, size);
		close(fd);
		return NULL;
	}
	b->buffer = wl_shm_pool_create_buffer(pool, 0, pw, ph, (int32_t)stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	if (!b->buffer) {
		munmap(data, size);
		free(b);
		return NULL;
	}
	b->data = data;
	b->size = size;
	b->w = pw;
	b->h = ph;
	b->out = out;
	wl_buffer_add_listener(b->buffer, &buffer_listener, b);
	return b;
}

static void fill_view(struct lock_app *app, struct lock_view *v) {
	memset(v, 0, sizeof(*v));
	v->cfg = &app->cfg;
	v->theme = &app->theme;
	v->quote = app->quote;
	v->user = app->user;
	v->host = app->host;
	v->error = app->error;
	v->status = app->status;
	snprintf(v->clock, sizeof(v->clock), "%s", app->clock);
	snprintf(v->date, sizeof(v->date), "%s", app->date);
	v->phase = app->phase;
	v->popup = app->popup;
	v->pending_action = app->pending_action;
	v->hover_item = app->hover_item;
	v->hover_confirm = app->hover_confirm;
	v->power_hover = app->power_hover;
	double now = mono_now();
	v->reveal = 0.0;
	if (app->phase == LOCK_PHASE_REVEAL) {
		double t = (now - app->reveal_start) / REVEAL_SECONDS;
		if (t < 0.0) t = 0.0;
		if (t > 1.0) t = 1.0;
		v->reveal = 1.0 - pow(1.0 - t, 3.0);
	} else if (app->phase != LOCK_PHASE_SEAL) {
		v->reveal = 1.0;
	}
	v->t = now - app->anim_start;
	if (v->t < 0.0)
		v->t = 0.0;
	v->menu_t = 0.0;
	if (app->popup == LOCK_POPUP_MENU) {
		double t = (now - app->menu_start) / MENU_SECONDS;
		if (t < 0.0) t = 0.0;
		if (t > 1.0) t = 1.0;
		v->menu_t = 1.0 - pow(1.0 - t, 3.0);
	}
	v->confirm_t = 0.0;
	v->confirm_remaining = 0;
	if (app->popup == LOCK_POPUP_CONFIRM) {
		double t = (now - app->confirm_start) / CONFIRM_SECONDS;
		if (t < 0.0) t = 0.0;
		if (t > 1.0) t = 1.0;
		v->confirm_t = 1.0 - pow(1.0 - t, 3.0);
		double left = app->confirm_start + LOCK_CONFIRM_SECONDS - now;
		if (left < 0.0) left = 0.0;
		v->confirm_remaining = (int)ceil(left);
	}
	v->pass_chars = app->pass_chars;
	v->stats = &app->stats;
	v->show_monitor = app->cfg.lock_show_monitor;
	v->show_session = app->cfg.lock_show_session;
	v->show_power = app->cfg.lock_show_power;
	v->caps_on = app->caps_on;
	v->low_battery = app->low_battery;
	snprintf(v->layout, sizeof(v->layout), "%s", app->layout);
	v->card_radius = app->has_llayout ? app->llayout.style.radius : -1.0;
	v->font_scale = app->has_llayout ? app->llayout.style.font_scale : 1.0;
	v->media_art = app->media_art_surf;
	v->media_active = app->media_active;
	snprintf(v->media_title, sizeof(v->media_title), "%s", app->media_title);
	snprintf(v->media_artist, sizeof(v->media_artist), "%s", app->media_artist);
	snprintf(v->media_status, sizeof(v->media_status), "%s", app->media_status);
	v->edit_card = app->note_editing ? app->note_index : -1;
	v->edit_text = app->note_text;
	v->edit_cursor = app->note_cursor;
	v->edit_error = app->note_error;
	/* Shared Polaris Shell styling (taskbar Look + global glass). Side cards
	 * are quiet glass; menus and confirmation dialogs are denser so their
	 * text always stays readable over any wallpaper. */
	const struct pconfig *c = &app->cfg;
	/* Shell surfaces follow shell_* (legacy bar_* keys mirror into them). */
	pshell_style_resolve(&v->card_style, c->shell_background, c->shell_opacity,
		c->shell_glass, c->shell_blur, c->shell_glass_strength, 0.62);
	pshell_style_resolve(&v->menu_style, c->shell_background, c->shell_opacity,
		c->shell_glass, c->shell_blur, c->shell_glass_strength, 0.88);
	pshell_style_resolve(&v->confirm_style, c->shell_background, c->shell_opacity,
		c->shell_glass, c->shell_blur, c->shell_glass_strength, 0.94);
	/* User lock-layout opacity applies to the side cards (prompt, menu and
	 * confirm stay dense so text remains readable). */
	if (app->has_llayout) {
		double op = app->llayout.style.opacity;
		if (op < LOCKLAYOUT_OPACITY_MIN)
			op = LOCKLAYOUT_OPACITY_MIN;
		if (op > LOCKLAYOUT_OPACITY_MAX)
			op = LOCKLAYOUT_OPACITY_MAX;
		if (v->card_style.glass)
			v->card_style.glass_alpha = op;
		else
			v->card_style.opacity = op;
	}
	/* Menus and dialogs float above the side cards, and the lock client's
	 * synthetic backdrop only holds the wallpaper, so the card text would
	 * bleed through a taskbar-level opacity. Keep them dense either way. */
	if (v->menu_style.glass)
		v->menu_style.glass_alpha = fmax(v->menu_style.glass_alpha, 0.94);
	else
		v->menu_style.opacity = fmax(v->menu_style.opacity, 0.97);
	if (v->confirm_style.glass)
		v->confirm_style.glass_alpha = fmax(v->confirm_style.glass_alpha, 0.96);
	else
		v->confirm_style.opacity = fmax(v->confirm_style.opacity, 0.98);
}

/* Damages a logical rect on the output surface. Returns true when any pixel
 * was damaged so the caller knows a full-surface damage is not needed. */
static bool damage_rect(struct lock_output *out, const struct lock_rect *r,
		int scale, int pw, int ph, uint32_t compositor_version) {
	if (!out || !out->surface || !r || r->w <= 0 || r->h <= 0)
		return false;
	int dx = (int)floor(r->x * scale), dy = (int)floor(r->y * scale);
	int ex = (int)ceil((r->x + r->w) * scale);
	int ey = (int)ceil((r->y + r->h) * scale);
	if (dx < 0) dx = 0;
	if (dy < 0) dy = 0;
	if (ex > pw) ex = pw;
	if (ey > ph) ey = ph;
	if (ex <= dx || ey <= dy)
		return false;
	if (compositor_version >= 4) {
		wl_surface_damage_buffer(out->surface, dx, dy, ex - dx, ey - dy);
	} else {
		wl_surface_damage(out->surface, (int32_t)floor(r->x),
			(int32_t)floor(r->y), (int32_t)ceil(r->w),
			(int32_t)ceil(r->h));
	}
	return true;
}

static const struct wl_callback_listener frame_callback_listener;

static void output_request_frame(struct lock_output *out) {
	if (!out || !out->surface)
		return;
	if (out->frame_cb) {
		wl_callback_destroy(out->frame_cb);
		out->frame_cb = NULL;
	}
	out->frame_cb = wl_surface_frame(out->surface);
	if (out->frame_cb)
		wl_callback_add_listener(out->frame_cb, &frame_callback_listener, out);
}

static void frame_handle_done(void *data, struct wl_callback *callback, uint32_t time) {
	(void)time;
	struct lock_output *out = data;
	if (out && out->frame_cb == callback)
		out->frame_cb = NULL;
	if (callback)
		wl_callback_destroy(callback);
	if (!out || !out->app)
		return;
	struct lock_app *app = out->app;
	if (!app->locked || app->popup != LOCK_POPUP_NONE ||
			app->phase != LOCK_PHASE_SEAL)
		return;
	/* Resync the next ambient frame to the compositor's refresh phase so
	 * timer drift and late releases cannot push frames across vblanks. */
	double now = mono_now();
	double target = now + app->ambient_period - AMBIENT_LEAD;
	if (target > now)
		app->next_anim = target;
}

static const struct wl_callback_listener frame_callback_listener = {
	.done = frame_handle_done,
};

static void render_output(struct lock_output *out) {
	if (!out || !out->app)
		return;
	struct lock_app *app = out->app;
	if (!out->configured || !out->surface || !out->lock_surface)
		return;
	if (out->w < 1 || out->h < 1 || out->w > 16384 || out->h > 16384)
		return;
	/* A buffer still held by the compositor: keep the scheduled flags for
	 * the release callback, but skip this ambient frame. The next tick
	 * paints on schedule instead of bursting after a late release. */
	if (out->buf && out->buf->busy) {
		if (!out->dirty && !out->stats_due && !out->prompt_due) {
			out->ambient_due = false;
			out->anim_due = false;
		}
		return;
	}
	int iw = (int)out->w, ih = (int)out->h;
	struct lock_view v;
	fill_view(app, &v);
	bool focused = lock_prompt_focused(&v);
	bool size_match = out->still &&
		cairo_image_surface_get_width(out->still) == iw &&
		cairo_image_surface_get_height(out->still) == ih;
	bool focus_ok = out->focus_valid && size_match;
	bool still_ok = out->still_valid && size_match;
	bool do_full = out->dirty || (focused ? !focus_ok : !still_ok);
	bool do_stats = !focused && !do_full && out->stats_due && still_ok;
	if (!do_full && !do_stats && !out->ambient_due && !out->anim_due &&
			!(focused && out->prompt_due))
		return;
	if (!out->bg_valid || out->bg.w != iw || out->bg.h != ih) {
		lock_bg_free(&out->bg);
		if (!lock_bg_build(&out->bg, iw, ih, app->wall, app->wall_w,
				app->wall_h, &app->cfg, &app->theme,
				app->lock_bg_custom)) {
			LOG_WARN("could not build lock background (%dx%d)", iw, ih);
			out->bg_valid = false;
		} else {
			out->bg_valid = true;
		}
	}
	int scale = out->scale > 0 ? out->scale : 1;
	if (scale > 8)
		scale = 8;
	if (iw > 16384 / scale || ih > 16384 / scale)
		return;
	int pw = iw * scale;
	int ph = ih * scale;
	if (!out->buf || out->buf->w != pw || out->buf->h != ph ||
			out->buf->size != (size_t)pw * (size_t)ph * 4) {
		/* The old buffer may still be busy; the compositor keeps its pool
		 * mapping alive until it is done with the buffer. */
		buffer_free(out->buf, true);
		out->buf = buffer_create(out, pw, ph);
		if (!out->buf) {
			LOG_WARN("could not allocate lock buffer (%dx%d)", pw, ph);
			return;
		}
	}
	const struct lock_bg *bgp = out->bg_valid ? &out->bg : NULL;

	/* Focus mode (prompt open, no popup): the blurred, dimmed backdrop is
	 * the expensive part of a frame (tens of ms on CPU) but it is identical
	 * for the whole focus session. It is built once into out->still
	 * (guarded by focus_valid) and kept until focus ends or the output
	 * size changes. Later frames either blit the whole base (dirty) or
	 * repaint only the prompt region and draw the prompt over it. */
	if (focused) {
		bool base_was_ok = focus_ok;
		if (!base_was_ok) {
			if (out->still && !size_match) {
				cairo_surface_destroy(out->still);
				out->still = NULL;
			}
			if (!out->still)
				out->still = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw, ih);
			out->focus_valid = false;
			if (out->still && lock_draw_focus_base(out->still, iw, ih, bgp, &v))
				out->focus_valid = true;
		}
		if (out->focus_valid && out->still) {
			bool full = do_full || !base_was_ok;
			if (!full && !out->prompt_due) {
				out->stats_due = false;
				out->ambient_due = false;
				out->prompt_due = false;
				out->anim_due = false;
				return;
			}
			struct lock_rect pr;
			bool have_pr = lock_prompt_region(iw, ih, app->cfg.ui_scale, &pr);
			cairo_surface_t *surf = cairo_image_surface_create_for_data(out->buf->data,
				CAIRO_FORMAT_ARGB32, pw, ph, pw * 4);
			if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
				cairo_surface_destroy(surf);
				return;
			}
			cairo_t *cr = cairo_create(surf);
			if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
				cairo_scale(cr, (double)scale, (double)scale);
				if (full || !have_pr) {
					cairo_set_source_surface(cr, out->still, 0, 0);
					cairo_paint(cr);
					lock_draw_focus_prompt(cr, iw, ih, bgp, &v);
				} else {
					cairo_save(cr);
					cairo_rectangle(cr, pr.x, pr.y, pr.w, pr.h);
					cairo_clip(cr);
					cairo_set_source_surface(cr, out->still, 0, 0);
					cairo_paint(cr);
					lock_draw_focus_prompt(cr, iw, ih, bgp, &v);
					cairo_restore(cr);
				}
			}
			cairo_destroy(cr);
			cairo_surface_flush(surf);
			cairo_surface_destroy(surf);
			bool damaged_partial = !full && have_pr &&
				damage_rect(out, &pr, scale, pw, ph, app->compositor_version);
			output_request_frame(out);
			wl_surface_attach(out->surface, out->buf->buffer, 0, 0);
			if (!damaged_partial) {
				if (app->compositor_version >= 4)
					wl_surface_damage_buffer(out->surface, 0, 0, pw, ph);
				else
					wl_surface_damage(out->surface, 0, 0, iw, ih);
			}
			wl_surface_commit(out->surface);
			out->buf->busy = true;
			out->still_valid = false; /* holds the focus base, not the still layer */
			out->dirty = false;
			out->stats_due = false;
			out->ambient_due = false;
			out->prompt_due = false;
			out->anim_due = false;
			return;
		}
		/* Base could not be built: fall through to the generic path, whose
		 * lock_draw_static() call has its own fallback. */
	}

	/* Still layer: the complete static scene at logical size, rebuilt only
	 * for full redraws. Ambient and stats frames reuse it. The surface is
	 * reused across redraws so dirty frames do not re-fault a fresh mapping. */
	if (do_full) {
		out->focus_valid = false;
		if (!out->still ||
				cairo_image_surface_get_width(out->still) != iw ||
				cairo_image_surface_get_height(out->still) != ih) {
			if (out->still)
				cairo_surface_destroy(out->still);
			out->still = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, iw, ih);
		}
		if (out->still && cairo_surface_status(out->still) != CAIRO_STATUS_SUCCESS) {
			cairo_surface_destroy(out->still);
			out->still = NULL;
		}
		if (out->still) {
			cairo_t *scr = cairo_create(out->still);
			if (cairo_status(scr) == CAIRO_STATUS_SUCCESS)
				lock_draw_static(scr, iw, ih, bgp, &v);
			cairo_destroy(scr);
			cairo_surface_flush(out->still);
			out->still_valid = true;
		} else {
			out->still_valid = false;
		}
	}
	bool use_still = out->still_valid && out->still &&
		cairo_image_surface_get_width(out->still) == iw &&
		cairo_image_surface_get_height(out->still) == ih;
	struct lock_rect amb, stats_reg;
	bool have_amb = lock_seal_ambient_rect(iw, ih, app->cfg.ui_scale, &amb);
	bool have_stats = use_still && do_stats && app->cfg.lock_show_monitor &&
		app->popup != LOCK_POPUP_CONFIRM &&
		lock_stats_region(iw, ih, app->cfg.ui_scale, &stats_reg);
	/* Animated image cards: partial frames repaint only each card's outer
	 * rectangle. The GIF is paused while the prompt is focused, a popup is
	 * open or the battery is low (the caller does not set anim_due then). */
	struct lock_rect anim_regs[LOCKLAYOUT_MAX_CUSTOM];
	int nanim = use_still ? lock_custom_anim_regions(iw, ih,
		app->cfg.ui_scale, anim_regs, LOCKLAYOUT_MAX_CUSTOM) : 0;
	/* Partial frames: stats-only, ambient-only, animated cards, or any
	 * combination when their deadlines land on the same tick. */
	bool partial_stats = !do_full && use_still && have_stats;
	bool partial_amb = !do_full && use_still && have_amb && out->ambient_due;
	bool partial_anim = !do_full && use_still && out->anim_due && nanim > 0;
	if (!do_full && !partial_stats && !partial_amb && !partial_anim) {
		out->stats_due = false;
		out->ambient_due = false;
		out->prompt_due = false;
		out->anim_due = false;
		return;
	}
	/* Stats tick: refresh the SYSTEM card region inside the still layer
	 * first so later copies from the still pick up the new values. */
	if (have_stats) {
		cairo_t *scr = cairo_create(out->still);
		if (cairo_status(scr) == CAIRO_STATUS_SUCCESS) {
			cairo_save(scr);
			cairo_rectangle(scr, stats_reg.x, stats_reg.y,
				stats_reg.w, stats_reg.h);
			cairo_clip(scr);
			lock_draw_stats(scr, iw, ih, bgp, &v);
			cairo_restore(scr);
		}
		cairo_destroy(scr);
		cairo_surface_flush(out->still);
	}
	/* Refresh each animated card's region inside the still layer so the
	 * copies below pick up the new frame. Replaying the scene z-ordered and
	 * clipped keeps overlapping elements and card borders exact. */
	if (partial_anim) {
		cairo_t *scr = cairo_create(out->still);
		if (cairo_status(scr) == CAIRO_STATUS_SUCCESS) {
			for (int i = 0; i < nanim; i++)
				lock_draw_anim_card(scr, iw, ih, bgp, &v, &anim_regs[i]);
		}
		cairo_destroy(scr);
		cairo_surface_flush(out->still);
	}

	cairo_surface_t *surf = cairo_image_surface_create_for_data(out->buf->data,
		CAIRO_FORMAT_ARGB32, pw, ph, pw * 4);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		return;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_scale(cr, (double)scale, (double)scale);
		if (!use_still) {
			lock_draw_screen(cr, iw, ih, bgp, &v);
		} else if (partial_stats || partial_amb || partial_anim) {
			if (partial_stats) {
				cairo_save(cr);
				cairo_rectangle(cr, stats_reg.x, stats_reg.y,
					stats_reg.w, stats_reg.h);
				cairo_clip(cr);
				cairo_set_source_surface(cr, out->still, 0, 0);
				cairo_paint(cr);
				cairo_restore(cr);
			}
			if (partial_anim) {
				for (int i = 0; i < nanim; i++) {
					cairo_save(cr);
					cairo_rectangle(cr, anim_regs[i].x, anim_regs[i].y,
						anim_regs[i].w, anim_regs[i].h);
					cairo_clip(cr);
					cairo_set_source_surface(cr, out->still, 0, 0);
					cairo_paint(cr);
					cairo_restore(cr);
				}
			}
			if (partial_amb) {
				cairo_save(cr);
				cairo_rectangle(cr, amb.x, amb.y, amb.w, amb.h);
				cairo_clip(cr);
				cairo_set_source_surface(cr, out->still, 0, 0);
				cairo_paint(cr);
				cairo_restore(cr);
				cairo_save(cr);
				cairo_rectangle(cr, amb.x, amb.y, amb.w, amb.h);
				cairo_clip(cr);
				lock_draw_seal_motion(cr, iw, ih, &v);
				cairo_restore(cr);
			}
		} else {
			/* Full frame (dirty), or an ambient tick without a known
			 * seal rect: paint the whole still and the seal motion. */
			cairo_set_source_surface(cr, out->still, 0, 0);
			cairo_paint(cr);
			lock_draw_seal_motion(cr, iw, ih, &v);
		}
	}
	cairo_destroy(cr);
	cairo_surface_flush(surf);
	cairo_surface_destroy(surf);

	bool damaged_partial = false;
	if (partial_stats || partial_amb || partial_anim) {
		if (partial_stats && damage_rect(out, &stats_reg, scale, pw, ph,
				app->compositor_version))
			damaged_partial = true;
		if (partial_amb && damage_rect(out, &amb, scale, pw, ph,
				app->compositor_version))
			damaged_partial = true;
		if (partial_anim) {
			for (int i = 0; i < nanim; i++)
				if (damage_rect(out, &anim_regs[i], scale, pw, ph,
						app->compositor_version))
					damaged_partial = true;
		}
	}
	wl_surface_attach(out->surface, out->buf->buffer, 0, 0);
	if (!damaged_partial) {
		if (app->compositor_version >= 4)
			wl_surface_damage_buffer(out->surface, 0, 0, pw, ph);
		else
			wl_surface_damage(out->surface, 0, 0, iw, ih);
	}
	output_request_frame(out);
	wl_surface_commit(out->surface);
	out->buf->busy = true;
	out->dirty = false;
	out->stats_due = false;
	out->ambient_due = false;
	out->prompt_due = false;
	out->anim_due = false;
}

static const struct ext_session_lock_surface_v1_listener lock_surface_listener;

static void output_attach_lock(struct lock_output *out) {
	struct lock_app *app = out ? out->app : NULL;
	if (!out || !app || !app->lock || !app->compositor || out->lock_surface)
		return;
	out->surface = wl_compositor_create_surface(app->compositor);
	if (!out->surface) {
		LOG_ERR("could not create lock surface for %s", out->name);
		return;
	}
	if (app->compositor_version >= 3)
		wl_surface_set_buffer_scale(out->surface, out->scale > 0 ? out->scale : 1);
	out->lock_surface = ext_session_lock_v1_get_lock_surface(app->lock,
		out->surface, out->wl_output);
	ext_session_lock_surface_v1_add_listener(out->lock_surface,
		&lock_surface_listener, out);
}

static void lock_surface_handle_configure(void *data,
		struct ext_session_lock_surface_v1 *ls, uint32_t serial,
		uint32_t width, uint32_t height) {
	struct lock_output *out = data;
	if (!out || !out->app || !ls)
		return;
	ext_session_lock_surface_v1_ack_configure(ls, serial);
	out->w = width;
	out->h = height;
	out->configured = true;
	out->dirty = true;
	LOG_INFO("lock surface configured: %s %ux%u", out->name, width, height);
}

static const struct ext_session_lock_surface_v1_listener lock_surface_listener = {
	.configure = lock_surface_handle_configure,
};

static void lock_handle_locked(void *data, struct ext_session_lock_v1 *lock) {
	(void)lock;
	struct lock_app *app = data;
	if (!app || app->quit)
		return;
	app->locked = true;
	int count = 0;
	struct lock_output *out;
	wl_list_for_each(out, &app->outputs, link) {
		if (!out->lock_surface)
			output_attach_lock(out);
		count++;
	}
	if (count == 0)
		LOG_WARN("session locked with no outputs");
	app->anim_start = mono_now();
	app->next_anim = app->anim_start + app->ambient_period;
	update_clock(app, true);
	mark_all_dirty(app);
	LOG_INFO("session locked on %d output%s; click the seal or start typing",
		count, count == 1 ? "" : "s");
}

static void lock_handle_finished(void *data, struct ext_session_lock_v1 *lock) {
	(void)lock;
	struct lock_app *app = data;
	if (!app || app->quit)
		return;
	if (app->locked) {
		LOG_INFO("session lock finished by compositor; exiting");
		app->exit_code = 0;
	} else {
		LOG_WARN("session lock request refused; another locker may be active");
		app->exit_code = 1;
	}
	app->quit = true;
}

static const struct ext_session_lock_v1_listener lock_listener = {
	.locked = lock_handle_locked,
	.finished = lock_handle_finished,
};

static void output_free(struct lock_output *out, bool send_requests) {
	if (!out)
		return;
	struct lock_app *app = out->app;
	wl_list_remove(&out->link);
	if (out->frame_cb) {
		if (send_requests)
			wl_callback_destroy(out->frame_cb);
		out->frame_cb = NULL;
	}
	if (send_requests) {
		if (out->lock_surface)
			ext_session_lock_surface_v1_destroy(out->lock_surface);
		if (out->surface)
			wl_surface_destroy(out->surface);
		if (out->wl_output)
			wl_output_destroy(out->wl_output);
		if (out->buf)
			buffer_free(out->buf, true);
	} else {
		if (out->buf) {
			if (out->buf->data && out->buf->size > 0)
				munmap(out->buf->data, out->buf->size);
			free(out->buf);
		}
	}
	lock_bg_free(&out->bg);
	if (out->still)
		cairo_surface_destroy(out->still);
	if (app && app->ptr_out == out)
		app->ptr_out = NULL;
	free(out);
}

static void output_handle_geometry(void *data, struct wl_output *wl_output,
		int32_t x, int32_t y, int32_t pw, int32_t ph, int32_t subpixel,
		const char *make, const char *model, int32_t transform) {
	(void)data; (void)wl_output; (void)x; (void)y; (void)pw; (void)ph;
	(void)subpixel; (void)make; (void)model; (void)transform;
}

static void output_handle_mode(void *data, struct wl_output *wl_output,
		uint32_t flags, int32_t width, int32_t height, int32_t refresh) {
	(void)wl_output;
	struct lock_output *out = data;
	if (!out || !out->app)
		return;
	if ((flags & WL_OUTPUT_MODE_CURRENT) && refresh > 0) {
		int hz = (refresh + 500) / 1000;
		if (hz < MIN_REFRESH_HZ)
			hz = MIN_REFRESH_HZ;
		if (hz > MAX_REFRESH_HZ)
			hz = MAX_REFRESH_HZ;
		out->refresh_hz = hz;
		struct lock_app *app = out->app;
		if (hz > app->refresh_hz)
			app->refresh_hz = hz;
		if (app->refresh_hz > 0)
			app->ambient_period = ambient_period_for_hz(app->refresh_hz);
	}
	(void)width;
	(void)height;
}

static void output_handle_done(void *data, struct wl_output *wl_output) {
	(void)data; (void)wl_output;
}

static void output_handle_scale(void *data, struct wl_output *wl_output, int32_t factor) {
	(void)wl_output;
	struct lock_output *out = data;
	if (!out || !out->app)
		return;
	if (factor < 1)
		factor = 1;
	if (factor == out->scale)
		return;
	out->scale = factor;
	if (out->surface && out->app->compositor_version >= 3)
		wl_surface_set_buffer_scale(out->surface, factor);
	out->dirty = true;
}

static const struct wl_output_listener output_listener = {
	.geometry = output_handle_geometry,
	.mode = output_handle_mode,
	.done = output_handle_done,
	.scale = output_handle_scale,
};

/* ---- inline notes editor ---------------------------------------------- */

static void note_editor_close(struct lock_app *app) {
	if (!app)
		return;
	app->note_editing = false;
	app->note_index = -1;
	app->note_len = 0;
	app->note_cursor = 0;
	app->note_text[0] = 0;
	app->note_error[0] = 0;
}

/* Topmost visible notes card under the pointer, or -1. */
static int note_card_at(struct lock_app *app, struct lock_output *out,
		double x, double y) {
	const struct locklayout *cfg = lock_layout_config();
	if (!app || !out || !cfg)
		return -1;
	struct lock_layout l;
	lock_layout_compute((double)out->w, (double)out->h, app->cfg.ui_scale, &l);
	int n = l.custom_count < cfg->custom_count ? l.custom_count :
		cfg->custom_count;
	if (n > LOCKLAYOUT_MAX_CUSTOM)
		n = LOCKLAYOUT_MAX_CUSTOM;
	for (int i = n - 1; i >= 0; i--) {
		const struct locklayout_custom_card *cc = &cfg->custom[i];
		struct lock_rect c = l.custom[i];
		if (!cc->visible || strcmp(cc->type, "notes") != 0)
			continue;
		if (c.w < 24.0 * l.s || c.h < 16.0 * l.s)
			continue;
		if (x >= c.x && x <= c.x + c.w && y >= c.y && y <= c.y + c.h)
			return i;
	}
	return -1;
}

static void note_editor_open(struct lock_app *app, int idx) {
	const struct locklayout *cfg = lock_layout_config();
	if (!app || !cfg || idx < 0 || idx >= cfg->custom_count)
		return;
	const struct locklayout_custom_card *cc = &cfg->custom[idx];
	if (strcmp(cc->type, "notes") != 0)
		return;
	snprintf(app->note_text, sizeof(app->note_text), "%s", cc->content);
	app->note_len = strlen(app->note_text);
	app->note_cursor = app->note_len;
	app->note_index = idx;
	app->note_editing = true;
	app->note_error[0] = 0;
	LOG_INFO("lock note: editing card %d", idx);
	mark_all_dirty(app);
}

/* Commits the working buffer to lock-layout.json. Keeps the editor open and
 * reports the failure when the atomic save does not succeed. */
static void note_editor_save(struct lock_app *app) {
	if (!app || !app->note_editing)
		return;
	int i = app->note_index;
	if (i < 0 || i >= app->llayout.custom_count) {
		note_editor_close(app);
		mark_all_dirty(app);
		return;
	}
	struct locklayout_custom_card *cc = &app->llayout.custom[i];
	if (strcmp(cc->content, app->note_text) != 0) {
		char old[LOCKLAYOUT_CUSTOM_CONTENT_MAX];
		memcpy(old, cc->content, sizeof(old));
		snprintf(cc->content, sizeof(cc->content), "%s", app->note_text);
		app->llayout.dirty = true;
		if (!locklayout_save(&app->llayout)) {
			memcpy(cc->content, old, sizeof(old));
			snprintf(app->note_error, sizeof(app->note_error),
				"Could not save note");
			LOG_WARN("lock note: saving card %d failed", i);
			mark_all_dirty(app);
			return;
		}
		app->llayout.dirty = false;
		lock_layout_set_config(&app->llayout);
		LOG_INFO("lock note: saved card %d", i);
	}
	note_editor_close(app);
	mark_all_dirty(app);
}

static size_t note_prev_char(const char *t, size_t pos) {
	if (pos == 0)
		return 0;
	pos--;
	while (pos > 0 && ((unsigned char)t[pos] & 0xC0) == 0x80)
		pos--;
	return pos;
}

static size_t note_next_char(const char *t, size_t len, size_t pos) {
	if (pos >= len)
		return len;
	pos++;
	while (pos < len && ((unsigned char)t[pos] & 0xC0) == 0x80)
		pos++;
	return pos;
}

static bool note_insert(struct lock_app *app, const char *s, size_t n) {
	if (!n || app->note_len + n >= sizeof(app->note_text))
		return false;
	if (app->note_cursor > app->note_len)
		app->note_cursor = app->note_len;
	memmove(app->note_text + app->note_cursor + n,
		app->note_text + app->note_cursor,
		app->note_len - app->note_cursor + 1);
	memcpy(app->note_text + app->note_cursor, s, n);
	app->note_cursor += n;
	app->note_len += n;
	app->note_error[0] = 0;
	return true;
}

static bool note_delete_back(struct lock_app *app) {
	if (app->note_cursor == 0)
		return false;
	size_t prev = note_prev_char(app->note_text, app->note_cursor);
	size_t span = app->note_cursor - prev;
	memmove(app->note_text + prev, app->note_text + app->note_cursor,
		app->note_len - app->note_cursor + 1);
	app->note_cursor = prev;
	app->note_len -= span;
	app->note_error[0] = 0;
	return true;
}

static bool note_delete_fwd(struct lock_app *app) {
	if (app->note_cursor >= app->note_len)
		return false;
	size_t next = note_next_char(app->note_text, app->note_len,
		app->note_cursor);
	size_t span = next - app->note_cursor;
	memmove(app->note_text + app->note_cursor,
		app->note_text + next, app->note_len - next + 1);
	app->note_len -= span;
	app->note_error[0] = 0;
	return true;
}

/* Moves the caret one visual line up or down, keeping the character column. */
static void note_move_line(struct lock_app *app, int dir) {
	const char *t = app->note_text;
	size_t len = app->note_len;
	size_t cur_start = app->note_cursor;
	while (cur_start > 0 && t[cur_start - 1] != '\n')
		cur_start--;
	size_t col = 0;
	for (size_t p = cur_start; p < app->note_cursor;
			p = note_next_char(t, len, p))
		col++;
	size_t tstart, tend;
	if (dir < 0) {
		if (cur_start == 0)
			return;
		tend = cur_start - 1;
		tstart = tend;
		while (tstart > 0 && t[tstart - 1] != '\n')
			tstart--;
	} else {
		size_t cur_end = app->note_cursor;
		while (cur_end < len && t[cur_end] != '\n')
			cur_end++;
		if (cur_end >= len)
			return;
		tstart = cur_end + 1;
		tend = tstart;
		while (tend < len && t[tend] != '\n')
			tend++;
	}
	size_t p = tstart;
	for (size_t c = 0; c < col && p < tend; c++)
		p = note_next_char(t, tend, p);
	app->note_cursor = p;
}

static void note_editor_key(struct lock_app *app, xkb_keycode_t keycode,
		xkb_keysym_t sym, bool ctrl, bool alt, bool super, bool repeat) {
	(void)alt;
	(void)repeat;
	if (ctrl && !super && (sym == XKB_KEY_Return ||
			sym == XKB_KEY_KP_Enter)) {
		note_editor_save(app);
		return;
	}
	if (super)
		return;
	if (ctrl) {
		if (sym == XKB_KEY_u || sym == XKB_KEY_U) {
			app->note_text[0] = 0;
			app->note_len = 0;
			app->note_cursor = 0;
			app->note_error[0] = 0;
			mark_all_dirty(app);
		}
		return;
	}
	bool changed = false;
	if (sym == XKB_KEY_Escape) {
		LOG_INFO("lock note: edit cancelled card %d", app->note_index);
		note_editor_close(app);
		mark_all_dirty(app);
		return;
	} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		changed = note_insert(app, "\n", 1);
	} else if (sym == XKB_KEY_BackSpace) {
		changed = note_delete_back(app);
	} else if (sym == XKB_KEY_Delete) {
		changed = note_delete_fwd(app);
	} else if (sym == XKB_KEY_Left) {
		app->note_cursor = note_prev_char(app->note_text,
			app->note_cursor);
		changed = true;
	} else if (sym == XKB_KEY_Right) {
		app->note_cursor = note_next_char(app->note_text,
			app->note_len, app->note_cursor);
		changed = true;
	} else if (sym == XKB_KEY_Home) {
		while (app->note_cursor > 0 &&
				app->note_text[app->note_cursor - 1] != '\n')
			app->note_cursor = note_prev_char(app->note_text,
				app->note_cursor);
		changed = true;
	} else if (sym == XKB_KEY_End) {
		while (app->note_cursor < app->note_len &&
				app->note_text[app->note_cursor] != '\n')
			app->note_cursor = note_next_char(app->note_text,
				app->note_len, app->note_cursor);
		changed = true;
	} else if (sym == XKB_KEY_Up) {
		note_move_line(app, -1);
		changed = true;
	} else if (sym == XKB_KEY_Down) {
		note_move_line(app, 1);
		changed = true;
	} else {
		char buf[32];
		int n = xkb_state_key_get_utf8(app->xkb_state, keycode, buf,
			sizeof(buf));
		if (n <= 0 || n >= (int)sizeof(buf))
			return;
		for (int i = 0; i < n; i++) {
			unsigned char c = (unsigned char)buf[i];
			if ((c < 0x20 && c != '\n' && c != '\t') || c == 0x7f)
				return;
		}
		changed = note_insert(app, buf, (size_t)n);
	}
	if (changed)
		mark_all_dirty(app);
}

/* ---- seat, pointer and keyboard --------------------------------------- */

static void pointer_handle_enter(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer; (void)serial;
	struct lock_app *app = data;
	app->ptr_out = output_for_surface(app, surface);
	app->ptr_x = wl_fixed_to_double(sx);
	app->ptr_y = wl_fixed_to_double(sy);
}

static void pointer_handle_leave(void *data, struct wl_pointer *pointer,
		uint32_t serial, struct wl_surface *surface) {
	(void)pointer; (void)serial;
	struct lock_app *app = data;
	if (!app)
		return;
	if (app->ptr_out && app->ptr_out->surface == surface)
		app->ptr_out = NULL;
	if (app->hover_item != -1 || app->hover_confirm != 0 || app->power_hover) {
		app->hover_item = -1;
		app->hover_confirm = 0;
		app->power_hover = false;
		if (!app_prompt_focused(app))
			mark_all_dirty(app);
	}
}

static void update_pointer_hover(struct lock_app *app, struct lock_output *out) {
	if (!app || !out)
		return;
	struct lock_layout l;
	lock_layout_compute((double)out->w, (double)out->h, app->cfg.ui_scale, &l);
	int old_item = app->hover_item, old_confirm = app->hover_confirm;
	bool old_power = app->power_hover;
	app->hover_item = -1;
	app->hover_confirm = 0;
	app->power_hover = false;
	if (app->popup == LOCK_POPUP_CONFIRM) {
		app->hover_confirm = lock_hit_confirm(&l, app->ptr_x, app->ptr_y);
	} else if (app->popup == LOCK_POPUP_MENU) {
		app->hover_item = lock_hit_menu_item(&l, app->ptr_x, app->ptr_y);
		app->power_hover = app->cfg.lock_show_power &&
			lock_hit_power(&l, app->ptr_x, app->ptr_y);
	} else {
		app->power_hover = app->cfg.lock_show_power &&
			lock_hit_power(&l, app->ptr_x, app->ptr_y);
	}
	if ((old_item != app->hover_item || old_confirm != app->hover_confirm ||
			old_power != app->power_hover) && !app_prompt_focused(app))
		mark_all_dirty(app);
}

static void pointer_handle_motion(void *data, struct wl_pointer *pointer,
		uint32_t time, wl_fixed_t sx, wl_fixed_t sy) {
	(void)pointer; (void)time;
	struct lock_app *app = data;
	app->ptr_x = wl_fixed_to_double(sx);
	app->ptr_y = wl_fixed_to_double(sy);
	update_pointer_hover(app, app->ptr_out);
}

static void begin_reveal(struct lock_app *app) {
	if (!app || app->phase != LOCK_PHASE_SEAL)
		return;
	app->phase = LOCK_PHASE_REVEAL;
	app->reveal_start = mono_now();
	app->error[0] = 0;
	LOG_INFO("password prompt revealed");
	mark_all_dirty(app);
}

static void start_power_action(struct lock_app *app);

static void pointer_handle_button(void *data, struct wl_pointer *pointer,
		uint32_t serial, uint32_t time, uint32_t button, uint32_t state) {
	(void)pointer; (void)serial; (void)time; (void)button;
	struct lock_app *app = data;
	if (!app || !app->locked || state != WL_POINTER_BUTTON_STATE_PRESSED)
		return;
	struct lock_output *out = app->ptr_out;
	if (!out || !out->configured)
		return;
	if (app->phase == LOCK_PHASE_CHECKING)
		return;
	struct lock_layout l;
	lock_layout_compute((double)out->w, (double)out->h, app->cfg.ui_scale, &l);
	double x = app->ptr_x, y = app->ptr_y;

	if (app->note_editing) {
		int hit = note_card_at(app, out, x, y);
		if (hit == app->note_index) {
			/* Clicking inside the edited card keeps editing and puts
			 * the caret at the end of the note. */
			app->note_cursor = app->note_len;
			mark_all_dirty(app);
			return;
		}
		/* Clicking anywhere else saves and closes the editor; the click
		 * is consumed so it cannot trigger another control. */
		note_editor_save(app);
		return;
	}

	if (app->popup == LOCK_POPUP_CONFIRM) {
		int hit = lock_hit_confirm(&l, x, y);
		if (hit == 2) {
			start_power_action(app);
		} else if (hit == 1) {
			app->popup = LOCK_POPUP_NONE;
			app->hover_confirm = 0;
			mark_all_dirty(app);
		}
		return;
	}
	if (app->popup == LOCK_POPUP_MENU) {
		if (app->cfg.lock_show_power && lock_hit_power(&l, x, y)) {
			app->popup = LOCK_POPUP_NONE;
			app->hover_item = -1;
			update_pointer_hover(app, out);
			return;
		}
		int item = lock_hit_menu_item(&l, x, y);
		if (item >= 0) {
			app->pending_action = item;
			app->popup = LOCK_POPUP_CONFIRM;
			app->confirm_start = mono_now();
			app->confirm_remaining = (int)LOCK_CONFIRM_SECONDS;
			app->confirm_done = false;
			app->hover_item = -1;
			app->hover_confirm = 0;
			update_pointer_hover(app, out);
			mark_all_dirty(app);
		} else {
			app->popup = LOCK_POPUP_NONE;
			app->hover_item = -1;
			update_pointer_hover(app, out);
		}
		return;
	}
	if (app->cfg.lock_show_power && lock_hit_power(&l, x, y)) {
		app->popup = LOCK_POPUP_MENU;
		app->menu_start = mono_now();
		app->menu_done = false;
		app->hover_item = -1;
		update_pointer_hover(app, out);
		mark_all_dirty(app);
		return;
	}
	if (app->media_active) {
		int mh = lock_hit_media(&l, x, y);
		if (mh > 0) {
			lock_media_cmd(mh == 1 ? "prev" : (mh == 3 ? "next" : "play-pause"));
			return;
		}
	}
	if (app->phase == LOCK_PHASE_SEAL) {
		int card = note_card_at(app, out, x, y);
		double now = mono_now();
		if (card >= 0 && app->last_card_click_idx == card &&
				now - app->last_card_click >= 0.0 &&
				now - app->last_card_click <= 0.48) {
			app->last_card_click_idx = -1;
			note_editor_open(app, card);
			return;
		}
		app->last_card_click_idx = card;
		app->last_card_click = now;
	}
	if (lock_hit_seal(&l, x, y) && app->phase == LOCK_PHASE_SEAL)
		begin_reveal(app);
}

static void pointer_handle_axis(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis, wl_fixed_t value) {
	(void)pointer; (void)time;
	struct lock_app *app = data;
	if (!app || !app->locked || axis != WL_POINTER_AXIS_VERTICAL_SCROLL)
		return;
	if (app->note_editing)
		return;
	if (value == 0 || app->phase != LOCK_PHASE_SEAL ||
			app->popup != LOCK_POPUP_NONE)
		return;
	/* A vertical scroll (mouse wheel or a two-finger swipe, either
	 * direction) opens the password prompt like clicking the seal. */
	begin_reveal(app);
}

static void pointer_handle_frame(void *data, struct wl_pointer *pointer) {
	(void)data; (void)pointer;
}

static void pointer_handle_axis_source(void *data, struct wl_pointer *pointer,
		uint32_t source) {
	(void)data; (void)pointer; (void)source;
}

static void pointer_handle_axis_stop(void *data, struct wl_pointer *pointer,
		uint32_t time, uint32_t axis) {
	(void)data; (void)pointer; (void)time; (void)axis;
}

static void pointer_handle_axis_discrete(void *data, struct wl_pointer *pointer,
		uint32_t axis, int32_t discrete) {
	(void)data; (void)pointer; (void)axis; (void)discrete;
}

static void pointer_handle_axis_value120(void *data, struct wl_pointer *pointer,
		uint32_t axis, int32_t value120) {
	(void)data; (void)pointer; (void)axis; (void)value120;
}

/* wl_seat is bound at version 5, so wl_pointer sends the v5 frame/axis
 * events; a NULL listener slot makes libwayland drop the connection. */
static const struct wl_pointer_listener pointer_listener = {
	.enter = pointer_handle_enter,
	.leave = pointer_handle_leave,
	.motion = pointer_handle_motion,
	.button = pointer_handle_button,
	.axis = pointer_handle_axis,
	.frame = pointer_handle_frame,
	.axis_source = pointer_handle_axis_source,
	.axis_stop = pointer_handle_axis_stop,
	.axis_discrete = pointer_handle_axis_discrete,
	.axis_value120 = pointer_handle_axis_value120,
};

static bool mod_active(struct lock_app *app, const char *name);

/* Caps Lock and active keyboard layout shown in the hint line. */
static void lock_update_indicators(struct lock_app *app, bool force) {
	if (!app)
		return;
	bool caps = mod_active(app, XKB_MOD_NAME_CAPS);
	char layout[24] = "";
	if (app->xkb_state && app->xkb_keymap) {
		xkb_layout_index_t idx = xkb_state_key_get_layout(app->xkb_state,
			XKB_KEY_d);
		const char *nm = xkb_keymap_layout_get_name(app->xkb_keymap, idx);
		if (nm && *nm) {
			size_t o = 0;
			for (; nm[o] && o + 1 < sizeof(layout); o++) {
				unsigned char c = (unsigned char)nm[o];
				layout[o] = (c >= 'a' && c <= 'z') ? (char)(c - 32) : (char)c;
			}
			layout[o] = 0;
		}
	}
	if (!force && caps == app->caps_on && strcmp(layout, app->layout) == 0)
		return;
	app->caps_on = caps;
	snprintf(app->layout, sizeof(app->layout), "%s", layout);
	if (app->phase == LOCK_PHASE_REVEAL || app->phase == LOCK_PHASE_INPUT ||
			app->phase == LOCK_PHASE_CHECKING)
		mark_prompt_dirty(app);
	else if (app->popup == LOCK_POPUP_NONE)
		mark_all_dirty(app);
}

static void keyboard_handle_keymap(void *data, struct wl_keyboard *keyboard,
		uint32_t format, int32_t fd, uint32_t size) {
	(void)keyboard;
	struct lock_app *app = data;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	void *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	if (map == MAP_FAILED) {
		close(fd);
		return;
	}
	struct xkb_keymap *km = xkb_keymap_new_from_string(app->xkb_ctx, map,
		XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	close(fd);
	if (!km) {
		LOG_WARN("could not compile keyboard keymap");
		return;
	}
	struct xkb_state *st = xkb_state_new(km);
	if (!st) {
		xkb_keymap_unref(km);
		return;
	}
	if (app->xkb_state)
		xkb_state_unref(app->xkb_state);
	if (app->xkb_keymap)
		xkb_keymap_unref(app->xkb_keymap);
	app->xkb_keymap = km;
	app->xkb_state = st;
	lock_update_indicators(app, true);
}

static bool key_is_down(const struct lock_app *app, uint32_t key) {
	if (!app || key >= 1024)
		return false;
	return (app->key_down[key / 32] & (1u << (key % 32))) != 0;
}

static void key_set_down(struct lock_app *app, uint32_t key, bool down) {
	if (!app || key >= 1024)
		return;
	uint32_t mask = 1u << (key % 32);
	if (down)
		app->key_down[key / 32] |= mask;
	else
		app->key_down[key / 32] &= ~mask;
}

static void keyboard_handle_enter(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, struct wl_surface *surface, struct wl_array *keys) {
	(void)keyboard; (void)serial; (void)surface;
	struct lock_app *app = data;
	if (!app)
		return;
	memset(app->key_down, 0, sizeof(app->key_down));
	if (!keys)
		return;
	uint32_t *k;
	int n = 0;
	for (k = keys->data; (char *)k < (char *)keys->data + keys->size; k++) {
		key_set_down(app, *k, true);
		n++;
	}
	(void)n;
}

static void keyboard_handle_leave(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, struct wl_surface *surface) {
	(void)keyboard; (void)serial; (void)surface;
	struct lock_app *app = data;
	if (app)
		memset(app->key_down, 0, sizeof(app->key_down));
}

static void keyboard_handle_key(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, uint32_t time, uint32_t key, uint32_t state) {
	(void)keyboard; (void)serial; (void)time;
	struct lock_app *app = data;
	if (!app || !app->locked || !app->xkb_state || key >= 1024)
		return;
	if (state == WL_KEYBOARD_KEY_STATE_PRESSED) {
		/* The compositor injects key repeats as extra press events with
		 * no release in between; a press of a key already down is one. */
		bool repeat = key_is_down(app, key);
		key_set_down(app, key, true);
		press_key(app, (xkb_keycode_t)(key + 8), repeat);
	} else if (state == WL_KEYBOARD_KEY_STATE_RELEASED) {
		key_set_down(app, key, false);
	}
}

static void keyboard_handle_modifiers(void *data, struct wl_keyboard *keyboard,
		uint32_t serial, uint32_t depressed, uint32_t latched,
		uint32_t locked, uint32_t group) {
	(void)keyboard; (void)serial;
	struct lock_app *app = data;
	if (app->xkb_state)
		xkb_state_update_mask(app->xkb_state, depressed, latched, locked, 0, 0, group);
	lock_update_indicators(app, false);
}

static void keyboard_handle_repeat_info(void *data, struct wl_keyboard *keyboard,
		int32_t rate, int32_t delay) {
	/* Repeat events are generated by the compositor and arrive as ordinary
	 * press events, so the client only needs to detect them, not time them. */
	(void)data; (void)keyboard; (void)rate; (void)delay;
}

static const struct wl_keyboard_listener keyboard_listener = {
	.keymap = keyboard_handle_keymap,
	.enter = keyboard_handle_enter,
	.leave = keyboard_handle_leave,
	.key = keyboard_handle_key,
	.modifiers = keyboard_handle_modifiers,
	.repeat_info = keyboard_handle_repeat_info,
};

static void seat_handle_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
	(void)seat;
	struct lock_app *app = data;
	if (!app)
		return;
	if (!(caps & WL_SEAT_CAPABILITY_POINTER) && app->pointer) {
		if (app->seat_version >= 3)
			wl_pointer_release(app->pointer);
		else
			wl_pointer_destroy(app->pointer);
		app->pointer = NULL;
		app->ptr_out = NULL;
		if (app->hover_item != -1 || app->hover_confirm != 0 ||
				app->power_hover) {
			app->hover_item = -1;
			app->hover_confirm = 0;
			app->power_hover = false;
			if (!app_prompt_focused(app))
				mark_all_dirty(app);
		}
	}
	if (!(caps & WL_SEAT_CAPABILITY_KEYBOARD) && app->keyboard) {
		if (app->seat_version >= 3)
			wl_keyboard_release(app->keyboard);
		else
			wl_keyboard_destroy(app->keyboard);
		app->keyboard = NULL;
		memset(app->key_down, 0, sizeof(app->key_down));
	}
	if ((caps & WL_SEAT_CAPABILITY_POINTER) && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		if (app->pointer)
			wl_pointer_add_listener(app->pointer, &pointer_listener, app);
	}
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !app->keyboard) {
		app->keyboard = wl_seat_get_keyboard(seat);
		if (app->keyboard)
			wl_keyboard_add_listener(app->keyboard, &keyboard_listener, app);
	}
}

static void seat_handle_name(void *data, struct wl_seat *seat, const char *name) {
	(void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_handle_capabilities,
	.name = seat_handle_name,
};

/* ---- registry --------------------------------------------------------- */

static void registry_global(void *data, struct wl_registry *registry,
		uint32_t name, const char *iface, uint32_t version) {
	struct lock_app *app = data;
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		app->compositor_version = version < 4 ? version : 4;
		app->compositor = wl_registry_bind(registry, name,
			&wl_compositor_interface, app->compositor_version);
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		app->shm = wl_registry_bind(registry, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, wl_seat_interface.name) == 0) {
		if (app->seat)
			return;
		app->seat_version = version < 5 ? version : 5;
		app->seat = wl_registry_bind(registry, name, &wl_seat_interface,
			app->seat_version);
		wl_seat_add_listener(app->seat, &seat_listener, app);
	} else if (strcmp(iface, wl_output_interface.name) == 0) {
		struct lock_output *out = calloc(1, sizeof(*out));
		if (!out)
			return;
		out->app = app;
		out->global_name = name;
		out->scale = 1;
		snprintf(out->name, sizeof(out->name), "output-%u", name);
		uint32_t v = version < 2 ? version : 2;
		out->wl_output = wl_registry_bind(registry, name, &wl_output_interface, v);
		wl_list_insert(app->outputs.prev, &out->link);
		wl_output_add_listener(out->wl_output, &output_listener, out);
		if (app->lock)
			output_attach_lock(out);
	} else if (strcmp(iface, ext_session_lock_manager_v1_interface.name) == 0) {
		if (!app->manager)
			app->manager = wl_registry_bind(registry, name,
				&ext_session_lock_manager_v1_interface, 1);
	}
}

static void output_remove_by_name(struct lock_app *app, uint32_t name) {
	struct lock_output *out, *tmp;
	wl_list_for_each_safe(out, tmp, &app->outputs, link) {
		if (out->global_name == name) {
			output_free(out, true);
			return;
		}
	}
}

static void registry_global_remove(void *data, struct wl_registry *registry,
		uint32_t name) {
	(void)registry;
	struct lock_app *app = data;
	output_remove_by_name(app, name);
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global,
	.global_remove = registry_global_remove,
};

/* ---- password input --------------------------------------------------- */

static bool mod_active(struct lock_app *app, const char *name) {
	if (!app->xkb_state)
		return false;
	return xkb_state_mod_name_is_active(app->xkb_state, name,
		XKB_STATE_MODS_EFFECTIVE) > 0;
}

static void remove_last_char(struct lock_app *app) {
	if (app->pass_len == 0)
		return;
	size_t i = app->pass_len - 1;
	while (i > 0 && ((unsigned char)app->pass[i] & 0xC0) == 0x80)
		i--;
	memset(app->pass + i, 0, app->pass_len - i);
	app->pass_len = i;
	if (app->pass_chars > 0)
		app->pass_chars--;
}

static void append_text(struct lock_app *app, const char *text) {
	if (!text || !*text || app->phase == LOCK_PHASE_CHECKING)
		return;
	if (app->phase == LOCK_PHASE_SEAL)
		begin_reveal(app);
	if (app->phase != LOCK_PHASE_REVEAL && app->phase != LOCK_PHASE_INPUT)
		return;
	size_t n = strlen(text);
	if (n == 0 || app->pass_len + n > MAX_PASS)
		return;
	memcpy(app->pass + app->pass_len, text, n);
	app->pass_len += n;
	app->pass[app->pass_len] = 0;
	app->pass_chars++;
	app->error[0] = 0;
	mark_prompt_dirty(app);
}

static void press_key(struct lock_app *app, xkb_keycode_t keycode, bool is_repeat) {
	if (!app || !app->xkb_state || app->quit)
		return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(app->xkb_state, keycode);
	bool ctrl = mod_active(app, XKB_MOD_NAME_CTRL);
	bool alt = mod_active(app, XKB_MOD_NAME_ALT);
	bool super = mod_active(app, XKB_MOD_NAME_LOGO);

	if (app->note_editing) {
		note_editor_key(app, keycode, sym, ctrl, alt, super, is_repeat);
		return;
	}

	if (is_repeat) {
		/* Repeat events come from the compositor's keyboard repeat. Only
		 * keys that edit the password may repeat; Enter/Escape, shortcuts
		 * and anything while a modal or PAM check is active fire once. */
		if (app->popup != LOCK_POPUP_NONE || app->phase == LOCK_PHASE_SEAL ||
				app->phase == LOCK_PHASE_CHECKING || ctrl || alt || super ||
				sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
				sym == XKB_KEY_Escape)
			return;
	}

	/* Modal dialogs: Enter and Escape cancel, never confirm. */
	if (app->popup == LOCK_POPUP_CONFIRM) {
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			app->popup = LOCK_POPUP_NONE;
			app->hover_confirm = 0;
			mark_all_dirty(app);
		}
		return;
	}
	if (app->popup == LOCK_POPUP_MENU) {
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			app->popup = LOCK_POPUP_NONE;
			app->hover_item = -1;
			app->power_hover = false;
			mark_all_dirty(app);
		}
		return;
	}
	if (app->phase == LOCK_PHASE_CHECKING)
		return;

	if (ctrl || alt || super) {
		if (ctrl && !alt && !super && (sym == XKB_KEY_u || sym == XKB_KEY_U)) {
			if (app->pass_len > 0) {
				wipe_password(app);
				app->error[0] = 0;
				mark_prompt_dirty(app);
			}
		} else if (ctrl && !alt && !super && sym == XKB_KEY_BackSpace) {
			if (app->pass_len > 0) {
				wipe_password(app);
				app->error[0] = 0;
				mark_prompt_dirty(app);
			}
		}
		return;
	}

	if (sym == XKB_KEY_Escape) {
		if (app->phase == LOCK_PHASE_REVEAL) {
			app->phase = LOCK_PHASE_SEAL;
			mark_all_dirty(app);
		} else if (app->phase == LOCK_PHASE_INPUT) {
			if (app->pass_len > 0) {
				wipe_password(app);
				app->error[0] = 0;
				mark_prompt_dirty(app);
			} else {
				app->phase = LOCK_PHASE_SEAL;
				app->error[0] = 0;
				mark_all_dirty(app);
			}
		}
		return;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		if (app->phase == LOCK_PHASE_SEAL) {
			begin_reveal(app);
		} else if ((app->phase == LOCK_PHASE_INPUT ||
				app->phase == LOCK_PHASE_REVEAL) && app->pass_len > 0) {
			/* Enter pressed before the reveal animation finishes still
			 * submits what was typed instead of being dropped. */
			submit_password(app);
		}
		return;
	}
	if (sym == XKB_KEY_BackSpace) {
		if (app->phase == LOCK_PHASE_INPUT && app->pass_len > 0) {
			remove_last_char(app);
			app->error[0] = 0;
			mark_prompt_dirty(app);
		}
		return;
	}

	char buf[32];
	int n = xkb_state_key_get_utf8(app->xkb_state, keycode, buf, sizeof(buf));
	if (n <= 0)
		return;
	/* Control characters are shortcuts, not password text. */
	if ((unsigned char)buf[0] < 0x20 || (unsigned char)buf[0] == 0x7f)
		return;
	append_text(app, buf);
}

/* ---- PAM worker ------------------------------------------------------- */

static void *auth_worker(void *arg) {
	struct auth_job *job = arg;
	struct auth_result res;
	memset(&res, 0, sizeof(res));
	res.code = (int)lock_auth_verify(&job->ctx, res.msg, sizeof(res.msg));
	lock_wipe(job->ctx.password, sizeof(job->ctx.password));
	const char *p = (const char *)&res;
	size_t left = sizeof(res);
	while (left > 0) {
		ssize_t n = write(job->write_fd, p, left);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		p += n;
		left -= (size_t)n;
	}
	close(job->write_fd);
	lock_wipe(&res, sizeof(res));
	free(job);
	return NULL;
}

static void submit_password(struct lock_app *app) {
	if (!app || app->checking || app->phase == LOCK_PHASE_CHECKING)
		return;
	if (app->pass_len == 0)
		return;
	if (mono_now() < app->cooldown_until) {
		snprintf(app->error, sizeof(app->error), "Please wait before trying again");
		mark_prompt_dirty(app);
		return;
	}
	int fds[2];
	if (pipe(fds) != 0) {
		snprintf(app->error, sizeof(app->error), "Authentication unavailable");
		mark_prompt_dirty(app);
		return;
	}
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	struct auth_job *job = calloc(1, sizeof(*job));
	if (!job) {
		close(fds[0]);
		close(fds[1]);
		snprintf(app->error, sizeof(app->error), "Authentication unavailable");
		mark_prompt_dirty(app);
		return;
	}
	snprintf(job->ctx.user, sizeof(job->ctx.user), "%s", app->user);
	snprintf(job->ctx.service, sizeof(job->ctx.service), "%s", app->pam_service);
	snprintf(job->ctx.confdir, sizeof(job->ctx.confdir), "%s", app->pam_confdir);
	memcpy(job->ctx.password, app->pass, app->pass_len);
	job->ctx.password[app->pass_len] = 0;
	job->write_fd = fds[1];
	/* The UI copy is wiped before PAM starts; only the worker holds it. */
	wipe_password(app);
	app->error[0] = 0;
	snprintf(app->status, sizeof(app->status), "Checking\xE2\x80\xA6");
	app->phase = LOCK_PHASE_CHECKING;
	mark_prompt_dirty(app);
	if (pthread_create(&app->auth_thread, NULL, auth_worker, job) != 0) {
		lock_wipe(job->ctx.password, sizeof(job->ctx.password));
		free(job);
		close(fds[0]);
		close(fds[1]);
		app->phase = LOCK_PHASE_INPUT;
		snprintf(app->error, sizeof(app->error), "Authentication unavailable");
		mark_prompt_dirty(app);
		return;
	}
	app->checking = true;
	app->auth_rfd = fds[0];
}

static bool read_full(int fd, void *buf, size_t len) {
	char *p = buf;
	while (len > 0) {
		ssize_t n = read(fd, p, len);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			return false;
		}
		if (n == 0)
			return false;
		p += n;
		len -= (size_t)n;
	}
	return true;
}

static void unlock_session(struct lock_app *app) {
	if (!app || !app->lock)
		return;
	LOG_INFO("authentication succeeded; unlocking session");
	ext_session_lock_v1_unlock_and_destroy(app->lock);
	app->lock = NULL;
	app->locked = false;
	app->popup = LOCK_POPUP_NONE;
	app->quit = true;
	app->exit_code = 0;
}

static void handle_auth_result(struct lock_app *app) {
	if (!app || !app->checking)
		return;
	struct auth_result res;
	memset(&res, 0, sizeof(res));
	bool ok = read_full(app->auth_rfd, &res, sizeof(res));
	close(app->auth_rfd);
	app->auth_rfd = -1;
	pthread_join(app->auth_thread, NULL);
	app->checking = false;
	/* PAM messages are not echoed; only our own generic result messages. */
	if (ok && res.code == LOCK_AUTH_OK && res.msg[0] == 0) {
		lock_wipe(&res, sizeof(res));
		app->fail_count = 0;
		app->cooldown_until = 0.0;
		unlock_session(app);
		return;
	}
	if (app->phase == LOCK_PHASE_CHECKING)
		app->phase = LOCK_PHASE_INPUT;
	if (ok && res.msg[0]) {
		snprintf(app->error, sizeof(app->error), "%s", res.msg);
	} else if (!ok) {
		snprintf(app->error, sizeof(app->error), "Authentication unavailable");
	} else {
		snprintf(app->error, sizeof(app->error), "Incorrect password. Try again.");
	}
	lock_wipe(&res, sizeof(res));
	/* Progressive delay after failed attempts: 0.5 s, 1 s, 2 s, capped at 4 s.
	 * The UI stays locked and input is accepted; only submission is held. */
	if (app->fail_count < 8)
		app->fail_count++;
	double delay = 0.5 * (double)(1 << (app->fail_count - 1));
	if (delay > 4.0)
		delay = 4.0;
	app->cooldown_until = mono_now() + delay;
	snprintf(app->error, sizeof(app->error), "%.70s Wait %.0f s.",
		app->error[0] ? app->error : "Incorrect password.", delay);
	LOG_WARN("authentication failed (attempt %d, delay %.1fs)", app->fail_count, delay);
	mark_prompt_dirty(app);
}

/* ---- power actions through Polaris IPC -------------------------------- */

static int run_power_ipc(const char *action, char *err, size_t errcap) {
	if (err && errcap)
		err[0] = 0;
	int fd = ipc_connect();
	if (fd < 0) {
		snprintf(err, errcap, "Power control is unavailable");
		return -1;
	}
	if (!ipc_send_line(fd, "power %s --yes", action)) {
		close(fd);
		snprintf(err, errcap, "Could not contact the compositor");
		return -1;
	}
	struct ipc_reader r;
	ipc_reader_init(&r, fd);
	char line[512];
	double deadline = mono_now() + 3.0;
	int result = -1;
	for (;;) {
		double left = deadline - mono_now();
		if (left <= 0.0) {
			snprintf(err, errcap, "Power request timed out");
			break;
		}
		struct pollfd p = { .fd = fd, .events = POLLIN, .revents = 0 };
		int pr = poll(&p, 1, (int)(left * 1000.0) + 1);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			snprintf(err, errcap, "Power request failed");
			break;
		}
		if (pr == 0)
			continue;
		for (;;) {
			int n = ipc_reader_line(&r, line, sizeof(line));
			if (n == -1) {
				if (result != 0 && !(err && err[0]))
					snprintf(err, errcap, "Power request failed");
				goto done;
			}
			if (n == -2) {
				snprintf(err, errcap, "Power reply was malformed");
				goto done;
			}
			if (n == 0)
				continue;
			if (strcmp(line, "ok") == 0) {
				result = 0;
				goto done;
			}
			if (strncmp(line, "err", 3) == 0 && (line[3] == ' ' || line[3] == 0)) {
				const char *src = line[3] ? line + 4 : "Power action failed";
				if (err && errcap > 0) {
					size_t el = strlen(src);
					if (el >= errcap)
						el = errcap - 1;
					memcpy(err, src, el);
					err[el] = 0;
				}
				result = -1;
				goto done;
			}
		}
	}
done:
	close(fd);
	return result;
}

static void start_power_action(struct lock_app *app) {
	if (!app || app->popup != LOCK_POPUP_CONFIRM)
		return;
	int act = app->pending_action;
	if (act < 0 || act >= LOCK_MENU_ITEMS)
		act = 0;
	char err[160] = {0};
	int rc = run_power_ipc(lock_power_actions[act], err, sizeof(err));
	app->popup = LOCK_POPUP_NONE;
	app->hover_confirm = 0;
	if (rc == 0) {
		app->error[0] = 0;
		LOG_INFO("power action requested: %s", lock_power_actions[act]);
	} else {
		LOG_WARN("power action %s failed: %s", lock_power_actions[act],
			err[0] ? err : "unknown error");
		if (app->phase == LOCK_PHASE_SEAL) {
			app->phase = LOCK_PHASE_INPUT;
			app->reveal_start = mono_now() - REVEAL_SECONDS;
		}
		snprintf(app->error, sizeof(app->error), "%s",
			err[0] ? err : "Power action failed");
	}
	mark_all_dirty(app);
}

/* ---- timers ----------------------------------------------------------- */

static void update_clock(struct lock_app *app, bool force) {
	time_t now = time(NULL);
	long long key = (long long)now / 60;
	if (!force && key == app->minute_key)
		return;
	app->minute_key = key;
	struct tm tm;
	localtime_r(&now, &tm);
	char cbuf[16] = "00:00", dbuf[64] = "";
	strftime(cbuf, sizeof(cbuf), "%H:%M", &tm);
	strftime(dbuf, sizeof(dbuf), "%A, %B %-d", &tm);
	bool changed = force || strcmp(cbuf, app->clock) != 0 || strcmp(dbuf, app->date) != 0;
	snprintf(app->clock, sizeof(app->clock), "%s", cbuf);
	snprintf(app->date, sizeof(app->date), "%s", dbuf);
	/* While the blurred prompt base is cached the clock is not legible;
	 * the full redraw on leaving focus picks up the new time. */
	if (changed && !app_prompt_focused(app))
		mark_all_dirty(app);
}

static int compute_timeout_ms(struct lock_app *app) {
	if (!app || !app->locked)
		return 1000;
	double now = mono_now();
	double deadline = app->next_stats;
	time_t wall = time(NULL);
	int minute_ms = (int)((60 - (wall % 60)) * 1000);
	if (minute_ms < 50)
		minute_ms = 50;
	if ((double)minute_ms / 1000.0 < deadline - now)
		deadline = now + (double)minute_ms / 1000.0;
	if (app->phase == LOCK_PHASE_INPUT && app->cooldown_until > now &&
			app->cooldown_until - now < deadline - now)
		deadline = app->cooldown_until;
	if (app->phase == LOCK_PHASE_REVEAL) {
		double rem = app->reveal_start + REVEAL_SECONDS - now;
		if (rem < 0.0)
			rem = 0.0;
		/* 30 fps is plenty for this short one-shot reveal. */
		double frame = rem < FRAME_PERIOD ? rem : FRAME_PERIOD;
		if (frame < deadline - now)
			deadline = now + frame;
	}
	/* Power menu and confirmation dialog open transitions. */
	if (app->popup == LOCK_POPUP_MENU && !app->menu_done) {
		double rem = app->menu_start + MENU_SECONDS - now;
		if (rem < 0.0)
			rem = 0.0;
		double frame = rem < FRAME_PERIOD ? rem : FRAME_PERIOD;
		if (frame < deadline - now)
			deadline = now + frame;
	}
	if (app->popup == LOCK_POPUP_CONFIRM && !app->confirm_done) {
		double rem = app->confirm_start + CONFIRM_SECONDS - now;
		if (rem < 0.0)
			rem = 0.0;
		double frame = rem < FRAME_PERIOD ? rem : FRAME_PERIOD;
		if (frame < deadline - now)
			deadline = now + frame;
	}
	/* While the confirmation is open, wake at each countdown second and at
	 * its 15 s auto-cancel deadline. */
	if (app->popup == LOCK_POPUP_CONFIRM) {
		double left = app->confirm_start + LOCK_CONFIRM_SECONDS - now;
		if (left < 0.0)
			left = 0.0;
		int rem = (int)ceil(left);
		double wait = left - (double)(rem > 0 ? rem - 1 : 0);
		if (wait < 0.0)
			wait = 0.0;
		if (now + wait < deadline)
			deadline = now + wait;
	}
	/* Ambient seal motion while locked: one small frame at a time, only
	 * on the sealed screen (the prompt hides the seal; PAM checking does
	 * not need animation frames either). */
	if (!app->low_battery && app->popup == LOCK_POPUP_NONE &&
			app->phase == LOCK_PHASE_SEAL && app->next_anim < deadline &&
			any_output_ready(app))
		deadline = app->next_anim;
	/* Animated lock image cards: wake at the earliest next frame. Paused
	 * while the prompt is focused, a popup is open or the battery is low. */
	if (!app->low_battery && app->popup == LOCK_POPUP_NONE &&
			!app_prompt_focused(app) && any_output_ready(app)) {
		double anim = lock_custom_anim_next();
		if (anim >= 0.0 && anim < deadline)
			deadline = anim;
	}
	double ms = (deadline - now) * 1000.0;
	if (ms < 0.0)
		ms = 0.0;
	if (ms > 60000.0)
		ms = 60000.0;
	return (int)ms + 1;
}

/* True when a visible custom card of this type needs the stats tick. */
static bool custom_card_live(const char *type) {
	const struct locklayout *l = lock_layout_config();
	if (!l || !type)
		return false;
	for (int i = 0; i < l->custom_count; i++) {
		const struct locklayout_custom_card *c = &l->custom[i];
		if (c->visible && strcmp(c->type, type) == 0)
			return true;
	}
	return false;
}

static void tick_timers(struct lock_app *app) {
	if (!app || !app->locked)
		return;
	double now = mono_now();
	if (app->cooldown_until > 0.0 && now >= app->cooldown_until) {
		app->cooldown_until = 0.0;
		if (app->phase == LOCK_PHASE_INPUT) {
			snprintf(app->error, sizeof(app->error), "Incorrect password. Try again.");
			mark_prompt_dirty(app);
		}
	}
	if (app->phase == LOCK_PHASE_REVEAL) {
		if (now - app->reveal_start >= REVEAL_SECONDS)
			app->phase = LOCK_PHASE_INPUT;
		mark_prompt_dirty(app);
	}
	if (app->popup == LOCK_POPUP_MENU && !app->menu_done) {
		if (now - app->menu_start >= MENU_SECONDS)
			app->menu_done = true;
		mark_all_dirty(app);
	}
	if (app->popup == LOCK_POPUP_CONFIRM) {
		double left = app->confirm_start + LOCK_CONFIRM_SECONDS - now;
		if (left <= 0.0) {
			/* No answer in 15 s: cancel without acting. */
			app->popup = LOCK_POPUP_NONE;
			app->hover_confirm = 0;
			app->confirm_remaining = 0;
			mark_all_dirty(app);
		} else {
			int rem = (int)ceil(left);
			if (rem != app->confirm_remaining) {
				app->confirm_remaining = rem;
				mark_all_dirty(app);
			}
		}
	}
	if (app->popup == LOCK_POPUP_CONFIRM && !app->confirm_done) {
		if (now - app->confirm_start >= CONFIRM_SECONDS)
			app->confirm_done = true;
		mark_all_dirty(app);
	}
	/* Ambient seal motion: advance the deadline by whole periods and skip
	 * missed ones so a late frame never triggers a burst. Frames are only
	 * requested while the sealed emblem is visible; the frame callback
	 * resyncs the deadline to the display refresh. */
	if (now >= app->next_anim) {
		app->next_anim += app->ambient_period;
		if (app->next_anim <= now) {
			double missed = floor((now - app->next_anim) /
				app->ambient_period) + 1.0;
			app->next_anim += missed * app->ambient_period;
		}
		if (!app->low_battery && app->popup == LOCK_POPUP_NONE &&
				app->phase == LOCK_PHASE_SEAL)
			mark_ambient(app);
	}
	if (now >= app->next_stats) {
		lock_stats_want_notifications(&app->stats,
			custom_card_live("notifications"));
		lock_stats_sample(&app->stats);
		app->next_stats = now + STATS_INTERVAL;
		lock_media_refresh(app, false);
		/* Pause the ambient seal animation on a low battery so the locked
		 * screen stops waking the display while discharging. Never pause
		 * while on AC: a plugged-in laptop with a flat or missing pack is
		 * not discharging. */
		bool low = lock_stats_low_battery(&app->stats);
		if (low != app->low_battery) {
			app->low_battery = low;
			if (!low)
				app->next_anim = now + app->ambient_period;
			LOG_INFO("low battery mode %s", low ? "enabled (animations paused)" : "cleared");
			mark_all_dirty(app);
		}
		/* The fixed SYSTEM card shows sampled values in its own region, so it
		 * is repainted alone twice a second. Custom stat, notification,
		 * countdown and clock cards also change with each sample; while one
		 * is visible the whole still layer is refreshed instead (the custom
		 * image cache keeps that cheap). Skip both while the prompt is
		 * focused or the confirmation dialog is open; leaving focus or
		 * closing the dialog does a full redraw with the latest sample. */
		if (!app_prompt_focused(app) &&
				app->popup != LOCK_POPUP_CONFIRM) {
			if (custom_card_live("stat") ||
					custom_card_live("notifications") ||
					custom_card_live("countdown") ||
					custom_card_live("clock"))
				mark_all_dirty(app);
			else if (app->cfg.lock_show_monitor)
				mark_stats(app);
		}
	}
	/* Animated custom image cards advance only on a plain locked screen; the
	 * prompt, popups and low-battery mode pause them. */
	if (!app->low_battery && app->popup == LOCK_POPUP_NONE &&
			!app_prompt_focused(app) && lock_custom_anim_tick(now))
		mark_anim_cards(app);
	update_clock(app, false);
}

/* ---- startup and main loop -------------------------------------------- */

static void load_wallpaper(struct lock_app *app) {
	char path[1024] = {0};
	const char *w = app->cfg.wallpaper;
	bool force_default = !w || !*w || strcmp(w, "default") == 0;
	if (!force_default) {
		if (w[0] == '~' && w[1] == '/') {
			const char *home = getenv("HOME");
			if (home && *home)
				snprintf(path, sizeof(path), "%s/%s", home, w + 2);
			else
				snprintf(path, sizeof(path), "%s", w);
		} else {
			snprintf(path, sizeof(path), "%s", w);
		}
		struct stat st;
		if (stat(path, &st) != 0 || !S_ISREG(st.st_mode))
			path[0] = 0;
	}
	if (!path[0]) {
		char *mira = pwall_mira_active();
		if (mira) {
			snprintf(path, sizeof(path), "%s", mira);
			free(mira);
		}
	}
	app->wall_key_path[0] = 0;
	if (path[0]) {
		app->wall = pwall_load_image(path, 2560);
		if (app->wall) {
			app->wall_w = cairo_image_surface_get_width(app->wall);
			app->wall_h = cairo_image_surface_get_height(app->wall);
			snprintf(app->wall_key_path, sizeof(app->wall_key_path), "%s", path);
		} else {
			LOG_WARN("could not load wallpaper %s; using built-in sky", path);
		}
	}
	if (!app->wall) {
		app->wall = pwall_builtin_surface(1920, 1080);
		if (app->wall) {
			app->wall_w = cairo_image_surface_get_width(app->wall);
			app->wall_h = cairo_image_surface_get_height(app->wall);
		}
	}
	/* A separate lock-screen background is optional. It is read with the same
	 * bounded image loader as wallpapers; any failure keeps the desktop
	 * wallpaper (or built-in sky) instead of leaving the lock screen blank. */
	app->lock_bg_custom = false;
	const char *lb = app->cfg.lock_background;
	if (lb && *lb) {
		char lbpath[1024] = {0};
		if (lb[0] == '~' && lb[1] == '/') {
			const char *home = getenv("HOME");
			if (home && *home)
				snprintf(lbpath, sizeof(lbpath), "%s/%s", home, lb + 2);
			else
				snprintf(lbpath, sizeof(lbpath), "%s", lb);
		} else {
			snprintf(lbpath, sizeof(lbpath), "%s", lb);
		}
		struct stat st;
		if (stat(lbpath, &st) == 0 && S_ISREG(st.st_mode)) {
			cairo_surface_t *custom =
				pwall_load_image_bounded(lbpath, 2560, 0, 0);
			if (custom) {
				if (app->wall)
					cairo_surface_destroy(app->wall);
				app->wall = custom;
				app->wall_w = cairo_image_surface_get_width(custom);
				app->wall_h = cairo_image_surface_get_height(custom);
				snprintf(app->wall_key_path, sizeof(app->wall_key_path), "%s", lbpath);
				app->lock_bg_custom = true;
			} else {
				LOG_WARN("could not load lock background %s; using desktop wallpaper", lbpath);
			}
		} else {
			LOG_WARN("lock background %s is not a readable regular file; using desktop wallpaper", lbpath);
		}
	}
}

/* Resolves the lock-screen theme after the background image is loaded. With
 * shell_theme = wallpaper the palette is derived from that image (never the
 * system theme), cached by image path/mtime/size, and then lock-layout colour
 * overrides (including the accent) still win. */
static void apply_lock_theme(struct lock_app *app) {
	bool wallpaper_mode = strcmp(app->cfg.shell_theme, "wallpaper") == 0;
	bool derived = false;
	if (wallpaper_mode && app->wall) {
		const char *key = app->wall_key_path[0] ? app->wall_key_path : NULL;
		derived = ptheme_wallpaper_from_surface(&app->theme, key,
			app->wall, app->cfg.shell_accent_color[0] ? app->cfg.shell_accent_color : NULL);
		if (derived)
			LOG_INFO("lock theme: colours derived from wallpaper");
	}
	if (!derived) {
		if (wallpaper_mode) {
			/* Never read the system/window theme in wallpaper mode; use the
			 * dark shell palette, like the other shell apps. */
			ptheme_load_shell_config(&app->theme, &app->cfg);
			LOG_WARN("lock theme: wallpaper colours unavailable; using dark shell palette");
		} else {
			/* The lock screen follows the SHELL theme/accent, not the window one. */
			ptheme_load_shell_config(&app->theme, &app->cfg);
		}
	}
	if (app->has_llayout) {
		/* Empty lock-layout colours follow the shell theme resolved above. */
		uint32_t col;
		if (app->llayout.style.bg_color[0] && ptheme_parse_color(app->llayout.style.bg_color, app->theme.bg, &col))
			app->theme.bg = col;
		if (app->llayout.style.fg_color[0] && ptheme_parse_color(app->llayout.style.fg_color, app->theme.fg, &col))
			app->theme.fg = col;
		if (app->llayout.style.accent_color[0] && ptheme_parse_color(app->llayout.style.accent_color,
				app->theme.accent, &col))
			app->theme.accent = col;
	}
}

static void load_identity(struct lock_app *app) {
	struct passwd *pw = getpwuid(getuid());
	if (pw && pw->pw_name && *pw->pw_name)
		snprintf(app->user, sizeof(app->user), "%s", pw->pw_name);
	else {
		const char *u = getenv("USER");
		snprintf(app->user, sizeof(app->user), "%s", u && *u ? u : "user");
	}
	struct utsname un;
	if (uname(&un) == 0 && un.nodename[0]) {
		char *dot = strchr(un.nodename, '.');
		if (dot)
			*dot = 0;
		snprintf(app->host, sizeof(app->host), "%s", un.nodename);
	} else {
		snprintf(app->host, sizeof(app->host), "polaris");
	}
}

/* Loads the compositor's cached cover PNG with strict on-disk limits. */
static cairo_surface_t *lock_art_load(const char *path) {
	if (!path || path[0] != '/')
		return NULL;
	struct stat st;
	if (lstat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
			(unsigned long long)st.st_size > 4u * 1024u * 1024u)
		return NULL;
	cairo_surface_t *surf = cairo_image_surface_create_from_png(path);
	if (!surf)
		return NULL;
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		return NULL;
	}
	int w = cairo_image_surface_get_width(surf);
	int h = cairo_image_surface_get_height(surf);
	if (w < 1 || h < 1 || w > 1024 || h > 1024) {
		cairo_surface_destroy(surf);
		return NULL;
	}
	return surf;
}

/* Reads the compositor's media snapshot (if any) and repaints only when it
 * changed. Never touches D-Bus, so the lock client gains no new dependency. */
static void lock_media_refresh(struct lock_app *app, bool force) {
	if (!app)
		return;
	struct mediameta m;
	mediameta_read(&m);
	if (!force && m.active == app->media_active &&
			strcmp(m.title, app->media_title) == 0 &&
			strcmp(m.artist, app->media_artist) == 0 &&
			strcmp(m.status, app->media_status) == 0 &&
			strcmp(m.art_file, app->media_art) == 0)
		return;
	bool was_active = app->media_active;
	app->media_active = m.active;
	snprintf(app->media_title, sizeof(app->media_title), "%s", m.title);
	snprintf(app->media_artist, sizeof(app->media_artist), "%s", m.artist);
	snprintf(app->media_status, sizeof(app->media_status), "%s", m.status);
	if (strcmp(m.art_file, app->media_art) != 0) {
		if (app->media_art_surf) {
			cairo_surface_destroy(app->media_art_surf);
			app->media_art_surf = NULL;
		}
		snprintf(app->media_art, sizeof(app->media_art), "%s", m.art_file);
		if (app->media_art[0] == '/')
			app->media_art_surf = lock_art_load(app->media_art);
	}
	if (app->locked && (force || was_active != app->media_active || m.active))
		mark_all_dirty(app);
	else if (app->locked)
		mark_all_dirty(app);
}

/* Fire-and-forget media control over the compositor IPC (allowed from the
 * locker process only while locked; see ipc_allowed_while_locked). */
static void lock_media_cmd(const char *cmd) {
	if (!cmd || !*cmd)
		return;
	int fd = ipc_connect();
	if (fd < 0)
		return;
	ipc_send_line(fd, "media %s", cmd);
	close(fd);
}

static void load_settings(struct lock_app *app) {
	pconfig_defaults(&app->cfg);
	char *dir = polaris_config_dir();
	if (dir) {
		char *path = path_join(dir, "config");
		if (path) {
			pconfig_load(&app->cfg, path);
			free(path);
		}
		free(dir);
	}
	app->quote = app->cfg.lock_quote[0] ? app->cfg.lock_quote : LOCK_QUOTE_DEFAULT;
	/* Optional lock-layout file: card positions/visibility, card style and
	 * colours. Missing or corrupt files fall back to the built-in layout. */
	if (locklayout_load(&app->llayout)) {
		app->has_llayout = true;
		lock_layout_set_config(&app->llayout);
		LOG_INFO("lock layout: custom overlay loaded");
	} else {
		app->has_llayout = false;
		lock_layout_set_config(NULL);
	}
	lock_media_refresh(app, true);
}

static int print_layout(double w, double h) {
	struct pconfig cfg;
	pconfig_defaults(&cfg);
	char *dir = polaris_config_dir();
	if (dir) {
		char *path = path_join(dir, "config");
		if (path) {
			pconfig_load(&cfg, path);
			free(path);
		}
		free(dir);
	}
	struct locklayout ll;
	if (locklayout_load(&ll))
		lock_layout_set_config(&ll);
	struct lock_layout l;
	lock_layout_compute(w, h, cfg.ui_scale, &l);
	printf("scale=%.6f\n", l.s);
	printf("side=%d\n", l.side ? 1 : 0);
	printf("seal=%.2f,%.2f\n", l.seal_x, l.seal_y);
	printf("prompt=%.2f,%.2f\n", l.prompt.x + l.prompt.w / 2.0, l.prompt.y + l.prompt.h / 2.0);
	printf("power=%.2f,%.2f\n", l.power_btn.x + l.power_btn.w / 2.0,
		l.power_btn.y + l.power_btn.h / 2.0);
	for (int i = 0; i < LOCK_MENU_ITEMS; i++)
		printf("menu-item-%d=%.2f,%.2f\n", i, l.menu_items[i].x + l.menu_items[i].w / 2.0,
			l.menu_items[i].y + l.menu_items[i].h / 2.0);
	printf("confirm-cancel=%.2f,%.2f\n", l.confirm_cancel.x + l.confirm_cancel.w / 2.0,
		l.confirm_cancel.y + l.confirm_cancel.h / 2.0);
	printf("confirm-ok=%.2f,%.2f\n", l.confirm_ok.x + l.confirm_ok.w / 2.0,
		l.confirm_ok.y + l.confirm_ok.h / 2.0);
	printf("monitor=%.2f,%.2f,%.2f,%.2f\n", l.monitor.x, l.monitor.y, l.monitor.w, l.monitor.h);
	printf("session=%.2f,%.2f,%.2f,%.2f\n", l.session.x, l.session.y, l.session.w, l.session.h);
	printf("quote-card=%.2f,%.2f,%.2f,%.2f\n", l.quote_card.x, l.quote_card.y,
		l.quote_card.w, l.quote_card.h);
	printf("media-card=%.2f,%.2f,%.2f,%.2f\n", l.media_card.x, l.media_card.y,
		l.media_card.w, l.media_card.h);
	printf("clock=%.2f,%.2f\n", l.clock_x, l.clock_y);
	printf("hint=%.2f,%.2f\n", l.seal_x, l.hint_seal_y);
	return 0;
}

static void print_help(void) {
	printf("Usage: polaris-lock [OPTIONS]\n"
		"Native Polaris screen lock (ext-session-lock-v1).\n\n"
		"  --pam-service NAME     PAM service (default: polaris-lock if installed, else login)\n"
		"  --pam-conf-dir DIR     test-only alternate PAM configuration directory\n"
		"  --print-pam-service    print the resolved PAM service and exit\n"
		"  --print-layout W H     print layout hit points for a surface size and exit\n"
		"  --help                 show this help\n");
}

static void usage_error(const char *msg) {
	fprintf(stderr, "polaris-lock: %s\n", msg);
}

static void app_cleanup(struct lock_app *app, bool send_requests) {
	if (!app)
		return;
	/* If the loop exits while PAM is still running, close the result pipe
	 * and detach the worker; its write fails with EPIPE and it exits. */
	if (app->auth_rfd >= 0) {
		close(app->auth_rfd);
		app->auth_rfd = -1;
	}
	if (app->checking) {
		pthread_detach(app->auth_thread);
		app->checking = false;
	}
	struct lock_output *out, *tmp;
	wl_list_for_each_safe(out, tmp, &app->outputs, link)
		output_free(out, send_requests);
}

int main(int argc, char **argv) {
	setlocale(LC_TIME, "");
	setlocale(LC_CTYPE, "");
	signal(SIGPIPE, SIG_IGN);
	plog_set_prog("polaris-lock");
	plog_set_level_from_env();

	struct lock_app app;
	memset(&app, 0, sizeof(app));
	wl_list_init(&app.outputs);
	app.phase = LOCK_PHASE_SEAL;
	app.popup = LOCK_POPUP_NONE;
	app.hover_item = -1;
	app.last_card_click_idx = -1;
	app.auth_rfd = -1;
	app.minute_key = -1;
	app.refresh_hz = DEFAULT_REFRESH_HZ;
	app.ambient_period = ambient_period_for_hz(DEFAULT_REFRESH_HZ);
	const char *pam_arg = NULL;
	bool print_pam = false;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			print_help();
			return 0;
		} else if (strcmp(argv[i], "--print-layout") == 0) {
			if (i + 2 >= argc) {
				usage_error("--print-layout needs WIDTH HEIGHT");
				return 2;
			}
			char *end = NULL;
			double w = strtod(argv[i + 1], &end);
			if (!end || *end || w <= 0) {
				usage_error("invalid layout width");
				return 2;
			}
			double h = strtod(argv[i + 2], &end);
			if (!end || *end || h <= 0) {
				usage_error("invalid layout height");
				return 2;
			}
			return print_layout(w, h);
		} else if (strcmp(argv[i], "--print-pam-service") == 0) {
			print_pam = true;
		} else if (strcmp(argv[i], "--pam-service") == 0) {
			if (i + 1 >= argc) {
				usage_error("--pam-service needs a value");
				return 2;
			}
			pam_arg = argv[++i];
			if (!pam_arg[0] || strlen(pam_arg) >= sizeof(app.pam_service) ||
					strchr(pam_arg, '/') || strstr(pam_arg, "..")) {
				usage_error("invalid PAM service name");
				return 2;
			}
		} else if (strcmp(argv[i], "--pam-conf-dir") == 0) {
			if (i + 1 >= argc) {
				usage_error("--pam-conf-dir needs a value");
				return 2;
			}
			if (argv[i + 1][0] != '/') {
				usage_error("--pam-conf-dir must be an absolute path");
				return 2;
			}
			snprintf(app.pam_confdir, sizeof(app.pam_confdir), "%s", argv[++i]);
		} else {
			usage_error("unknown option (try --help)");
			return 2;
		}
	}

	/* Prefer the optional dedicated service shipped in contrib/ once an
	 * administrator has installed it; otherwise use the system login service.
	 * The build and tests never install PAM files. */
	lock_pam_service_resolve(app.pam_confdir, pam_arg, app.pam_service,
		sizeof(app.pam_service));
	if (print_pam) {
		printf("%s\n", app.pam_service);
		return 0;
	}
	LOG_INFO("lock: PAM service %s", app.pam_service);

	/* The lock client composites its own synthetic blurred backdrop. Make
	 * sure an inherited compositor-only glass hint does not skip it. */
	unsetenv("POLARIS_GPU_GLASS");

	load_identity(&app);
	load_settings(&app);
	load_wallpaper(&app);
	apply_lock_theme(&app);
	lock_stats_init(&app.stats);
	app.anim_start = mono_now();
	app.next_anim = app.anim_start + app.ambient_period;
	app.next_stats = app.anim_start + STATS_INTERVAL;
	update_clock(&app, true);

	app.xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!app.xkb_ctx)
		LOG_WARN("xkbcommon context unavailable; keyboard input disabled");

	app.display = wl_display_connect(NULL);
	if (!app.display) {
		LOG_ERR("cannot connect to Wayland display (%s)",
			getenv("WAYLAND_DISPLAY") ? getenv("WAYLAND_DISPLAY") : "unset");
		return 1;
	}
	app.registry = wl_display_get_registry(app.display);
	wl_registry_add_listener(app.registry, &registry_listener, &app);
	if (wl_display_roundtrip(app.display) < 0) {
		LOG_ERR("Wayland registry roundtrip failed");
		return 1;
	}
	if (!app.compositor || !app.shm) {
		LOG_ERR("compositor is missing wl_compositor or wl_shm");
		return 1;
	}
	if (!app.manager) {
		LOG_ERR("ext-session-lock-v1 manager is unavailable (lock_enabled = off?)");
		return 2;
	}

	app.lock = ext_session_lock_manager_v1_lock(app.manager);
	if (!app.lock) {
		LOG_ERR("could not create session lock object");
		return 1;
	}
	ext_session_lock_v1_add_listener(app.lock, &lock_listener, &app);
	/* Lock surfaces are created when the compositor confirms the lock with
	 * the locked event; rendering waits for the following configure. */
	if (wl_display_roundtrip(app.display) < 0) {
		LOG_ERR("session lock request failed");
		return 1;
	}
	if (app.quit)
		return app.exit_code;

	wl_display_flush(app.display);
	while (!app.quit) {
		/* Standard non-blocking Wayland loop: prepare a read, flush, poll the
		 * display fd plus the PAM result pipe, then dispatch pending events. */
		while (wl_display_prepare_read(app.display) != 0) {
			if (wl_display_dispatch_pending(app.display) < 0) {
				app.quit = true;
				app.exit_code = 1;
				break;
			}
		}
		if (app.quit) {
			wl_display_cancel_read(app.display);
			break;
		}
		if (wl_display_flush(app.display) < 0 && errno != EAGAIN) {
			wl_display_cancel_read(app.display);
			LOG_WARN("Wayland connection lost");
			app.quit = true;
			app.exit_code = 1;
			break;
		}
		struct pollfd pfds[2];
		nfds_t nfds = 1;
		pfds[0].fd = wl_display_get_fd(app.display);
		pfds[0].events = POLLIN;
		pfds[0].revents = 0;
		if (app.checking && app.auth_rfd >= 0) {
			pfds[1].fd = app.auth_rfd;
			pfds[1].events = POLLIN;
			pfds[1].revents = 0;
			nfds = 2;
		}
		int timeout = compute_timeout_ms(&app);
		int pr = poll(pfds, nfds, timeout);
		if (pr < 0) {
			wl_display_cancel_read(app.display);
			if (errno == EINTR)
				continue;
			LOG_WARN("poll failed: %s", strerror(errno));
			break;
		}
		if (pfds[0].revents & POLLIN) {
			if (wl_display_read_events(app.display) < 0) {
				LOG_WARN("Wayland read failed");
				app.quit = true;
				app.exit_code = 1;
				break;
			}
			if (wl_display_dispatch_pending(app.display) < 0) {
				app.quit = true;
				app.exit_code = 1;
				break;
			}
		} else {
			wl_display_cancel_read(app.display);
		}
		if (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
			app.quit = true;
			app.exit_code = 1;
			break;
		}
		if (nfds == 2 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR))) {
			if (app.checking)
				handle_auth_result(&app);
		}
		if (app.quit)
			break;
		tick_timers(&app);
		struct lock_output *o;
		wl_list_for_each(o, &app.outputs, link) {
			/* Ambient and stats ticks only set their partial-frame flags;
			 * without this check those frames would wait for some other
			 * event (a buffer release or dirty input) before painting. */
			if (o->dirty || o->stats_due || o->ambient_due || o->prompt_due ||
					o->anim_due)
				render_output(o);
		}
	}

	wl_display_flush(app.display);
	if (app.exit_code == 0 && !app.lock)
		wl_display_roundtrip(app.display);
	wl_display_disconnect(app.display);
	app_cleanup(&app, false);
	if (app.wall)
		cairo_surface_destroy(app.wall);
	if (app.media_art_surf)
		cairo_surface_destroy(app.media_art_surf);
	if (app.xkb_state)
		xkb_state_unref(app.xkb_state);
	if (app.xkb_keymap)
		xkb_keymap_unref(app.xkb_keymap);
	if (app.xkb_ctx)
		xkb_context_unref(app.xkb_ctx);
	wipe_password(&app);
	LOG_INFO("polaris-lock exiting");
	return app.exit_code;
}
