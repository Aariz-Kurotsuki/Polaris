#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xdg-shell-client-protocol.h>

#define POLARIS_PI 3.14159265358979323846

#define PUI_MAX_BUFFERS 3

struct pui_buffer {
	struct wl_buffer *wl;
	struct wl_buffer_listener release;
	struct pui_app *app;
	void *data;
	size_t size;
	int fd;
};

struct pui_app {
	struct wl_display *display;
	struct wl_registry *registry;
	struct wl_compositor *compositor;
	struct wl_shm *shm;
	struct xdg_wm_base *wm_base;
	struct wl_seat *seat;
	struct wl_pointer *pointer;
	struct wl_keyboard *keyboard;
	struct wl_output *output;
	struct wl_surface *surface;
	struct xdg_surface *xdg_surface;
	struct xdg_toplevel *toplevel;


	struct xkb_context *xkb_ctx;
	struct xkb_keymap *xkb_keymap;
	struct xkb_state *xkb_state;

	int extra_fd;
	void (*extra_cb)(void *user);
	void *extra_user;

	int pref_w, pref_h;
	int pending_w, pending_h;
	bool pending_maximized, pending_fullscreen, pending_suspended;
	bool maximized, fullscreen, suspended;
	int width, height;
	int scale;
	bool configured;
	bool dirty;
	bool closed;
	bool quit;
	bool failed;
	struct pui_buffer *buffers[PUI_MAX_BUFFERS];

	double pointer_x, pointer_y;
	bool pointer_inside;
	bool has_input_rect;
	int input_x, input_y, input_w, input_h;

	const struct pui_callbacks *cb;
	void *user;
	char app_id[64];
	char title[256];
};

static int next_shm_counter = 0;

/* ------------------------------------------------------------------ shm buffer */

static void buffer_destroy(struct pui_buffer *b) {
	if (!b)
		return;
	if (b->wl)
		wl_buffer_destroy(b->wl);
	if (b->data && b->size)
		munmap(b->data, b->size);
	if (b->fd >= 0)
		close(b->fd);
	free(b);
}

static void buffer_release_cb(void *data, struct wl_buffer *wl_buffer) {
	(void)wl_buffer;
	struct pui_buffer *b = data;
	struct pui_app *app = b->app;
	if (app) {
		for (int i = 0; i < PUI_MAX_BUFFERS; i++) {
			if (app->buffers[i] == b)
				app->buffers[i] = NULL;
		}
		b->app = NULL;
		buffer_destroy(b);
		if (app->dirty && !app->closed && !app->failed)
			pui_app_request_redraw(app);
	}
}

static int create_shm_file(size_t size) {
	char name[64];
	unsigned seed = (unsigned)getpid() * 2654435761u + (unsigned)(next_shm_counter++);
	snprintf(name, sizeof(name), "/polaris-ui-%d-%u", (int)getpid(), seed & 0xffffff);
	int fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
	if (fd < 0)
		return -1;
	shm_unlink(name);
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

void pui_app_request_redraw(struct pui_app *app) {
	if (!app || app->closed || app->failed)
		return;
	app->dirty = true;
}

void pui_app_quit(struct pui_app *app) {
	if (app)
		app->quit = true;
}

bool pui_app_should_quit(const struct pui_app *app) {
	return !app || app->quit || app->failed;
}

bool pui_app_closed(const struct pui_app *app) {
	return !app || app->closed || app->failed;
}

bool pui_app_configured(const struct pui_app *app) {
	return app && app->configured;
}

bool pui_app_maximized(const struct pui_app *app) {
	return app && app->maximized;
}

bool pui_app_fullscreen(const struct pui_app *app) {
	return app && app->fullscreen;
}

bool pui_app_suspended(const struct pui_app *app) {
	return app && app->suspended;
}

int pui_app_width(const struct pui_app *app) {
	return app ? app->width : 0;
}

int pui_app_height(const struct pui_app *app) {
	return app ? app->height : 0;
}

double pui_app_scale(const struct pui_app *app) {
	return app && app->scale > 0 ? (double)app->scale : 1.0;
}

void pui_app_set_extra_fd(struct pui_app *app, int fd, void (*cb)(void *user), void *user_data) {
	if (!app)
		return;
	app->extra_fd = fd;
	app->extra_cb = cb;
	app->extra_user = user_data;
}

void pui_app_set_min_size(struct pui_app *app, int w, int h) {
	if (!app || !app->toplevel)
		return;
	xdg_toplevel_set_min_size(app->toplevel, w > 0 ? w : 0, h > 0 ? h : 0);
}

void pui_app_set_title(struct pui_app *app, const char *title) {
	if (!app || !app->toplevel || !title)
		return;
	snprintf(app->title, sizeof(app->title), "%s", title);
	xdg_toplevel_set_title(app->toplevel, app->title);
}

void pui_app_set_input_rect(struct pui_app *app, int x, int y, int w, int h) {
	if (!app)
		return;
	if (w <= 0 || h <= 0) {
		app->has_input_rect = false;
		app->input_x = app->input_y = app->input_w = app->input_h = 0;
	} else {
		app->has_input_rect = true;
		app->input_x = x;
		app->input_y = y;
		app->input_w = w;
		app->input_h = h;
	}
	pui_app_request_redraw(app);
}

static void render_and_commit(struct pui_app *app) {
	if (!app || app->closed || app->failed)
		return;
	app->dirty = false;
	if (!app->configured || app->width <= 0 || app->height <= 0 || !app->shm ||
		!app->compositor || !app->surface)
		return;
	int slot = -1;
	for (int i = 0; i < PUI_MAX_BUFFERS; i++) {
		if (!app->buffers[i]) {
			slot = i;
			break;
		}
	}
	if (slot < 0) {
		/* All buffers are still held by the compositor; redraw on release. */
		app->dirty = true;
		return;
	}
	int scale = app->scale < 1 ? 1 : app->scale;
	int pw = app->width * scale;
	int ph = app->height * scale;
	size_t stride = (size_t)pw * 4;
	size_t size = stride * (size_t)ph;
	if (size == 0 || size > 128u * 1024u * 1024u)
		return;
	int fd = create_shm_file(size);
	if (fd < 0)
		return;
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return;
	}
	struct wl_shm_pool *pool = wl_shm_create_pool(app->shm, fd, (int32_t)size);
	if (!pool) {
		munmap(data, size);
		close(fd);
		return;
	}
	struct wl_buffer *wl = wl_shm_pool_create_buffer(pool, 0, pw, ph, (int32_t)stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	if (!wl) {
		munmap(data, size);
		close(fd);
		return;
	}
	cairo_surface_t *cs = cairo_image_surface_create_for_data(data, CAIRO_FORMAT_ARGB32,
		pw, ph, (int)stride);
	if (cairo_surface_status(cs) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(cs);
		wl_buffer_destroy(wl);
		munmap(data, size);
		close(fd);
		return;
	}
	cairo_t *cr = cairo_create(cs);
	cairo_scale(cr, scale, scale);
	cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
	cairo_set_source_rgba(cr, 0, 0, 0, 0);
	cairo_paint(cr);
	cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
	if (app->cb && app->cb->draw)
		app->cb->draw(app, cr, app->width, app->height, app->user);
	cairo_destroy(cr);
	cairo_surface_flush(cs);
	cairo_surface_destroy(cs);

	struct pui_buffer *b = xcalloc(1, sizeof(*b));
	if (!b) {
		wl_buffer_destroy(wl);
		munmap(data, size);
		close(fd);
		return;
	}
	b->wl = wl;
	b->data = data;
	b->size = size;
	b->fd = fd;
	b->release.release = buffer_release_cb;
	b->app = app;
	wl_buffer_add_listener(wl, &b->release, b);
	app->buffers[slot] = b;
	wl_surface_set_buffer_scale(app->surface, scale);
	if (app->has_input_rect && app->input_w > 0 && app->input_h > 0) {
		struct wl_region *reg = wl_compositor_create_region(app->compositor);
		if (reg) {
			wl_region_add(reg, app->input_x, app->input_y, app->input_w, app->input_h);
			wl_surface_set_input_region(app->surface, reg);
			wl_region_destroy(reg);
		}
	} else {
		wl_surface_set_input_region(app->surface, NULL);
	}
	wl_surface_attach(app->surface, wl, 0, 0);
	wl_surface_damage_buffer(app->surface, 0, 0, pw, ph);
	wl_surface_commit(app->surface);
	if (app->display)
		wl_display_flush(app->display);
}

static void maybe_redraw(struct pui_app *app) {
	if (app && app->dirty)
		render_and_commit(app);
}

/* ------------------------------------------------------------------ xdg shell */

static void wm_ping_cb(void *data, struct xdg_wm_base *wm, uint32_t serial) {
	(void)data;
	xdg_wm_base_pong(wm, serial);
}

static const struct xdg_wm_base_listener wm_listener = {
	.ping = wm_ping_cb,
};

static void tl_configure_cb(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h,
		struct wl_array *states) {
	(void)tl;
	struct pui_app *app = data;
	app->pending_w = w;
	app->pending_h = h;
	app->pending_maximized = false;
	app->pending_fullscreen = false;
	app->pending_suspended = false;
	if (states && states->data) {
		size_t n = states->size / sizeof(uint32_t);
		const uint32_t *st = states->data;
		for (size_t i = 0; i < n; i++) {
			if (st[i] == XDG_TOPLEVEL_STATE_MAXIMIZED)
				app->pending_maximized = true;
			else if (st[i] == XDG_TOPLEVEL_STATE_FULLSCREEN)
				app->pending_fullscreen = true;
			else if (st[i] == XDG_TOPLEVEL_STATE_SUSPENDED)
				app->pending_suspended = true;
		}
	}
}

static void tl_close_cb(void *data, struct xdg_toplevel *tl) {
	(void)tl;
	struct pui_app *app = data;
	app->closed = true;
	app->quit = true;
	if (app->cb && app->cb->closed)
		app->cb->closed(app, app->user);
}

static void tl_bounds_cb(void *data, struct xdg_toplevel *tl, int32_t w, int32_t h) {
	(void)data; (void)tl; (void)w; (void)h;
}

static void tl_caps_cb(void *data, struct xdg_toplevel *tl, struct wl_array *caps) {
	(void)data; (void)tl; (void)caps;
}

static const struct xdg_toplevel_listener tl_listener = {
	.configure = tl_configure_cb,
	.close = tl_close_cb,
	.configure_bounds = tl_bounds_cb,
	.wm_capabilities = tl_caps_cb,
};

static void xs_configure_cb(void *data, struct xdg_surface *xs, uint32_t serial) {
	struct pui_app *app = data;
	xdg_surface_ack_configure(xs, serial);
	int nw = app->pending_w > 0 ? app->pending_w : app->pref_w;
	int nh = app->pending_h > 0 ? app->pending_h : app->pref_h;
	if (nw < 1)
		nw = 1;
	if (nh < 1)
		nh = 1;
	bool changed = (nw != app->width || nh != app->height);
	app->width = nw;
	app->height = nh;
	app->maximized = app->pending_maximized;
	app->fullscreen = app->pending_fullscreen;
	app->suspended = app->pending_suspended;
	app->configured = true;
	app->dirty = true;
	if (changed && app->cb && app->cb->configure)
		app->cb->configure(app, nw, nh, app->user);
	render_and_commit(app);
}

static const struct xdg_surface_listener xs_listener = {
	.configure = xs_configure_cb,
};

/* ------------------------------------------------------------------ output */

static void out_geometry_cb(void *data, struct wl_output *o, int32_t x, int32_t y,
		int32_t pw, int32_t ph, int32_t subpixel, const char *make, const char *model,
		int32_t transform) {
	(void)data; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)subpixel;
	(void)make; (void)model; (void)transform;
}
static void out_mode_cb(void *data, struct wl_output *o, uint32_t flags, int32_t w,
		int32_t h, int32_t refresh) {
	(void)data; (void)o; (void)flags; (void)w; (void)h; (void)refresh;
}
static void out_done_cb(void *data, struct wl_output *o) {
	(void)data; (void)o;
}
static void out_scale_cb(void *data, struct wl_output *o, int32_t factor) {
	(void)o;
	struct pui_app *app = data;
	int s = factor < 1 ? 1 : factor;
	if (s != app->scale) {
		app->scale = s;
		if (app->surface)
			wl_surface_set_buffer_scale(app->surface, s);
		app->dirty = true;
	}
}
static void out_name_cb(void *data, struct wl_output *o, const char *name) {
	(void)data; (void)o; (void)name;
}
static void out_desc_cb(void *data, struct wl_output *o, const char *desc) {
	(void)data; (void)o; (void)desc;
}
static const struct wl_output_listener out_listener = {
	.geometry = out_geometry_cb,
	.mode = out_mode_cb,
	.done = out_done_cb,
	.scale = out_scale_cb,
	.name = out_name_cb,
	.description = out_desc_cb,
};

/* ------------------------------------------------------------------ pointer */

static void ptr_enter_cb(void *data, struct wl_pointer *p, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
	(void)p; (void)serial; (void)surface;
	struct pui_app *app = data;
	app->pointer_inside = true;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	if (app->cb && app->cb->pointer_motion)
		app->cb->pointer_motion(app, app->pointer_x, app->pointer_y, app->user);
}
static void ptr_leave_cb(void *data, struct wl_pointer *p, uint32_t serial,
		struct wl_surface *surface) {
	(void)p; (void)serial; (void)surface;
	struct pui_app *app = data;
	app->pointer_inside = false;
	if (app->cb && app->cb->pointer_leave)
		app->cb->pointer_leave(app, app->user);
}
static void ptr_motion_cb(void *data, struct wl_pointer *p, uint32_t time,
		wl_fixed_t sx, wl_fixed_t sy) {
	(void)p; (void)time;
	struct pui_app *app = data;
	app->pointer_x = wl_fixed_to_double(sx);
	app->pointer_y = wl_fixed_to_double(sy);
	if (app->cb && app->cb->pointer_motion)
		app->cb->pointer_motion(app, app->pointer_x, app->pointer_y, app->user);
}
static void ptr_button_cb(void *data, struct wl_pointer *p, uint32_t serial, uint32_t time,
		uint32_t button, uint32_t state) {
	(void)p; (void)serial; (void)time;
	struct pui_app *app = data;
	if (app->cb && app->cb->pointer_button)
		app->cb->pointer_button(app, app->pointer_x, app->pointer_y, button,
			state == WL_POINTER_BUTTON_STATE_PRESSED, app->user);
}
static void ptr_axis_cb(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis,
		wl_fixed_t value) {
	(void)p; (void)time;
	struct pui_app *app = data;
	if (app->cb && app->cb->pointer_axis)
		app->cb->pointer_axis(app, app->pointer_x, app->pointer_y, axis,
			wl_fixed_to_double(value), app->user);
}
static void ptr_frame_cb(void *data, struct wl_pointer *p) { (void)data; (void)p; }
static void ptr_axis_source_cb(void *data, struct wl_pointer *p, uint32_t src) {
	(void)data; (void)p; (void)src;
}
static void ptr_axis_stop_cb(void *data, struct wl_pointer *p, uint32_t time, uint32_t axis) {
	(void)data; (void)p; (void)time; (void)axis;
}
static void ptr_axis_discrete_cb(void *data, struct wl_pointer *p, uint32_t axis,
		int32_t discrete) {
	(void)data; (void)p; (void)axis; (void)discrete;
}
static void ptr_axis_value120_cb(void *data, struct wl_pointer *p, uint32_t axis,
		int32_t v) {
	(void)data; (void)p; (void)axis; (void)v;
}
static const struct wl_pointer_listener ptr_listener = {
	.enter = ptr_enter_cb,
	.leave = ptr_leave_cb,
	.motion = ptr_motion_cb,
	.button = ptr_button_cb,
	.axis = ptr_axis_cb,
	.frame = ptr_frame_cb,
	.axis_source = ptr_axis_source_cb,
	.axis_stop = ptr_axis_stop_cb,
	.axis_discrete = ptr_axis_discrete_cb,
	.axis_value120 = ptr_axis_value120_cb,
};

/* ------------------------------------------------------------------ keyboard */

static void kb_keymap_cb(void *data, struct wl_keyboard *kb, uint32_t format, int32_t fd,
		uint32_t size) {
	(void)kb;
	struct pui_app *app = data;
	if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1 || fd < 0) {
		if (fd >= 0)
			close(fd);
		return;
	}
	void *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return;
	struct xkb_keymap *km = xkb_keymap_new_from_string(app->xkb_ctx, map,
		XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	if (!km)
		return;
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
}
static void kb_enter_cb(void *data, struct wl_keyboard *kb, uint32_t serial,
		struct wl_surface *surface, struct wl_array *keys) {
	(void)data; (void)kb; (void)serial; (void)surface; (void)keys;
}
static void kb_leave_cb(void *data, struct wl_keyboard *kb, uint32_t serial,
		struct wl_surface *surface) {
	(void)data; (void)kb; (void)serial; (void)surface;
}
static void kb_key_cb(void *data, struct wl_keyboard *kb, uint32_t serial, uint32_t time,
		uint32_t key, uint32_t state) {
	(void)kb; (void)serial; (void)time;
	struct pui_app *app = data;
	if (!app->xkb_state)
		return;
	xkb_keycode_t kc = key + 8;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(app->xkb_state, kc);
	char buf[32] = "";
	int n = xkb_state_key_get_utf8(app->xkb_state, kc, buf, sizeof(buf));
	uint32_t mods = xkb_state_serialize_mods(app->xkb_state, XKB_STATE_MODS_EFFECTIVE);
	if (n < 0)
		buf[0] = 0;
	if (app->cb && app->cb->key)
		app->cb->key(app, sym, buf, mods, state == WL_KEYBOARD_KEY_STATE_PRESSED,
			app->user);
}
static void kb_mods_cb(void *data, struct wl_keyboard *kb, uint32_t serial,
		uint32_t depressed, uint32_t latched, uint32_t locked, uint32_t group) {
	(void)kb; (void)serial;
	struct pui_app *app = data;
	if (app->xkb_state)
		xkb_state_update_mask(app->xkb_state, depressed, latched, locked, 0, 0, group);
}
static void kb_repeat_cb(void *data, struct wl_keyboard *kb, int32_t rate, int32_t delay) {
	(void)data; (void)kb; (void)rate; (void)delay;
}
static const struct wl_keyboard_listener kb_listener = {
	.keymap = kb_keymap_cb,
	.enter = kb_enter_cb,
	.leave = kb_leave_cb,
	.key = kb_key_cb,
	.modifiers = kb_mods_cb,
	.repeat_info = kb_repeat_cb,
};

/* ------------------------------------------------------------------ seat */

static void seat_caps_cb(void *data, struct wl_seat *seat, uint32_t caps) {
	struct pui_app *app = data;
	bool has_ptr = (caps & WL_SEAT_CAPABILITY_POINTER) != 0;
	bool has_kb = (caps & WL_SEAT_CAPABILITY_KEYBOARD) != 0;
	if (has_ptr && !app->pointer) {
		app->pointer = wl_seat_get_pointer(seat);
		if (app->pointer)
			wl_pointer_add_listener(app->pointer, &ptr_listener, app);
	} else if (!has_ptr && app->pointer) {
		wl_pointer_destroy(app->pointer);
		app->pointer = NULL;
		app->pointer_inside = false;
	}
	if (has_kb && !app->keyboard) {
		app->keyboard = wl_seat_get_keyboard(seat);
		if (app->keyboard)
			wl_keyboard_add_listener(app->keyboard, &kb_listener, app);
	} else if (!has_kb && app->keyboard) {
		wl_keyboard_destroy(app->keyboard);
		app->keyboard = NULL;
	}
}

static void seat_name_cb(void *data, struct wl_seat *seat, const char *name) {
	(void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener seat_listener = {
	.capabilities = seat_caps_cb,
	.name = seat_name_cb,
};

/* ------------------------------------------------------------------ registry */

static void registry_global_cb(void *data, struct wl_registry *reg, uint32_t name,
		const char *iface, uint32_t version) {
	struct pui_app *app = data;
	if (strcmp(iface, wl_compositor_interface.name) == 0) {
		uint32_t v = version < 4 ? version : 4;
		app->compositor = wl_registry_bind(reg, name, &wl_compositor_interface, v);
	} else if (strcmp(iface, wl_shm_interface.name) == 0) {
		app->shm = wl_registry_bind(reg, name, &wl_shm_interface, 1);
	} else if (strcmp(iface, xdg_wm_base_interface.name) == 0) {
		/* v6 adds the toplevel suspended state, used for minimize. */
		uint32_t v = version < 6 ? version : 6;
		app->wm_base = wl_registry_bind(reg, name, &xdg_wm_base_interface, v);
		if (app->wm_base)
			xdg_wm_base_add_listener(app->wm_base, &wm_listener, app);
	} else if (strcmp(iface, wl_seat_interface.name) == 0) {
		uint32_t v = version < 5 ? version : 5;
		app->seat = wl_registry_bind(reg, name, &wl_seat_interface, v);
		if (app->seat)
			wl_seat_add_listener(app->seat, &seat_listener, app);
	} else if (strcmp(iface, wl_output_interface.name) == 0 && !app->output) {
		uint32_t v = version < 4 ? version : 4;
		if (v < 2)
			v = 2;
		app->output = wl_registry_bind(reg, name, &wl_output_interface, v);
		if (app->output)
			wl_output_add_listener(app->output, &out_listener, app);
	}
}

static void registry_global_remove_cb(void *data, struct wl_registry *reg, uint32_t name) {
	(void)data; (void)reg; (void)name;
}

static const struct wl_registry_listener registry_listener = {
	.global = registry_global_cb,
	.global_remove = registry_global_remove_cb,
};

/* ------------------------------------------------------------------ lifecycle */

struct pui_app *pui_app_create(const char *app_id, const char *title, int pref_width,
		int pref_height, const struct pui_callbacks *cb, void *user) {
	struct pui_app *app = xcalloc(1, sizeof(*app));
	if (!app)
		return NULL;
	app->extra_fd = -1;
	app->pref_w = pref_width > 0 ? pref_width : 320;
	app->pref_h = pref_height > 0 ? pref_height : 240;
	app->scale = 1;
	app->dirty = true;
	app->cb = cb;
	app->user = user;
	snprintf(app->app_id, sizeof(app->app_id), "%s", app_id ? app_id : "polaris-ui");
	snprintf(app->title, sizeof(app->title), "%s", title ? title : app->app_id);

	app->display = wl_display_connect(NULL);
	if (!app->display) {
		LOG_ERR("cannot connect to Wayland display");
		free(app);
		return NULL;
	}
	app->xkb_ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	app->registry = wl_display_get_registry(app->display);
	if (!app->registry) {
		pui_app_destroy(app);
		return NULL;
	}
	wl_registry_add_listener(app->registry, &registry_listener, app);
	if (wl_display_roundtrip(app->display) < 0) {
		pui_app_destroy(app);
		return NULL;
	}
	if (!app->compositor || !app->shm || !app->wm_base) {
		LOG_ERR("compositor is missing wl_compositor/wl_shm/xdg_wm_base");
		pui_app_destroy(app);
		return NULL;
	}
	/* Second roundtrip picks up output scale, seat capabilities and keymap. */
	wl_display_roundtrip(app->display);

	app->surface = wl_compositor_create_surface(app->compositor);
	if (!app->surface) {
		pui_app_destroy(app);
		return NULL;
	}
	app->xdg_surface = xdg_wm_base_get_xdg_surface(app->wm_base, app->surface);
	if (!app->xdg_surface) {
		pui_app_destroy(app);
		return NULL;
	}
	xdg_surface_add_listener(app->xdg_surface, &xs_listener, app);
	app->toplevel = xdg_surface_get_toplevel(app->xdg_surface);
	if (!app->toplevel) {
		pui_app_destroy(app);
		return NULL;
	}
	xdg_toplevel_add_listener(app->toplevel, &tl_listener, app);
	xdg_toplevel_set_app_id(app->toplevel, app->app_id);
	xdg_toplevel_set_title(app->toplevel, app->title);
	wl_surface_commit(app->surface);
	return app;
}

void pui_app_destroy(struct pui_app *app) {
	if (!app)
		return;
	for (int i = 0; i < PUI_MAX_BUFFERS; i++) {
		struct pui_buffer *b = app->buffers[i];
		if (!b)
			continue;
		app->buffers[i] = NULL;
		b->app = NULL;
		buffer_destroy(b);
	}
	if (app->keyboard)
		wl_keyboard_destroy(app->keyboard);
	if (app->pointer)
		wl_pointer_destroy(app->pointer);
	if (app->seat)
		wl_seat_destroy(app->seat);
	if (app->output)
		wl_output_destroy(app->output);
	if (app->toplevel)
		xdg_toplevel_destroy(app->toplevel);
	if (app->xdg_surface)
		xdg_surface_destroy(app->xdg_surface);
	if (app->surface)
		wl_surface_destroy(app->surface);
	if (app->wm_base)
		xdg_wm_base_destroy(app->wm_base);
	if (app->shm)
		wl_shm_destroy(app->shm);
	if (app->compositor)
		wl_compositor_destroy(app->compositor);
	if (app->registry)
		wl_registry_destroy(app->registry);
	if (app->xkb_state)
		xkb_state_unref(app->xkb_state);
	if (app->xkb_keymap)
		xkb_keymap_unref(app->xkb_keymap);
	if (app->xkb_ctx)
		xkb_context_unref(app->xkb_ctx);
	if (app->display) {
		wl_display_flush(app->display);
		wl_display_disconnect(app->display);
	}
	free(app);
}

int pui_app_iterate(struct pui_app *app, int timeout_ms) {
	if (!app || app->failed)
		return -1;
	if (app->quit && !app->dirty)
		return -1;
	struct wl_display *dpy = app->display;
	while (wl_display_prepare_read(dpy) != 0) {
		if (wl_display_dispatch_pending(dpy) < 0) {
			app->failed = true;
			return -1;
		}
	}
	if (wl_display_flush(dpy) < 0 && errno != EAGAIN) {
		wl_display_cancel_read(dpy);
		app->failed = true;
		return -1;
	}
	/* Apply any pending redraw before sleeping so animations settle. */
	maybe_redraw(app);
	struct pollfd pfds[2] = {
		{ .fd = wl_display_get_fd(dpy), .events = POLLIN, .revents = 0 },
		{ .fd = app->extra_fd, .events = POLLIN, .revents = 0 },
	};
	nfds_t nfds = app->extra_fd >= 0 ? 2 : 1;
	int pr = poll(pfds, nfds, timeout_ms < 0 ? -1 : timeout_ms);
	if (pr < 0) {
		wl_display_cancel_read(dpy);
		if (errno == EINTR)
			return 0;
		app->failed = true;
		return -1;
	}
	if (pr > 0 && (pfds[0].revents & POLLIN)) {
		if (wl_display_read_events(dpy) < 0) {
			app->failed = true;
			return -1;
		}
		if (wl_display_dispatch_pending(dpy) < 0) {
			app->failed = true;
			return -1;
		}
	} else {
		wl_display_cancel_read(dpy);
		if (pr > 0 && (pfds[0].revents & (POLLERR | POLLHUP | POLLNVAL))) {
			app->failed = true;
			return -1;
		}
	}
	if (pr > 0 && nfds > 1 && (pfds[1].revents & (POLLIN | POLLHUP | POLLERR | POLLNVAL))) {
		if (app->extra_cb)
			app->extra_cb(app->extra_user);
	}
	maybe_redraw(app);
	return app->failed ? -1 : 0;
}

int pui_app_run(struct pui_app *app) {
	if (!app)
		return -1;
	/* Flush the initial commit so the compositor can configure us. */
	wl_display_flush(app->display);
	while (!app->failed && !(app->quit && !app->dirty)) {
		if (pui_app_iterate(app, -1) < 0)
			break;
	}
	return app->failed ? 1 : 0;
}

/* ------------------------------------------------------------------ drawing */

void pui_rgba(cairo_t *cr, uint32_t color) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a);
}

void pui_rrect(cairo_t *cr, double x, double y, double w, double h, double r) {
	if (w <= 0 || h <= 0)
		return;
	if (r > w / 2)
		r = w / 2;
	if (r > h / 2)
		r = h / 2;
	if (r < 0)
		r = 0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -POLARIS_PI / 2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, POLARIS_PI / 2);
	cairo_arc(cr, x + r, y + h - r, r, POLARIS_PI / 2, POLARIS_PI);
	cairo_arc(cr, x + r, y + r, r, POLARIS_PI, 3 * POLARIS_PI / 2);
	cairo_close_path(cr);
}

static PangoLayout *make_layout(cairo_t *cr, const char *font, double scale,
		const char *text, double max_w, bool ellipsize) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	char family[96] = "Sans";
	double size = 10;
	pconfig_parse_font(font && *font ? font : "Sans 10", family, sizeof(family), &size);
	PangoFontDescription *desc = pango_font_description_from_string(family);
	if (desc) {
		double sc = scale > 0 ? scale : 1.0;
		double sz = size * sc;
		if (sz < 4)
			sz = 4;
		if (sz > 200)
			sz = 200;
		pango_font_description_set_size(desc, (int)lround(sz * PANGO_SCALE));
		pango_layout_set_font_description(layout, desc);
		pango_font_description_free(desc);
	}
	const char *safe = text ? text : "";
	char *fixed = NULL;
	if (safe[0] && !g_utf8_validate(safe, -1, NULL)) {
		fixed = g_utf8_make_valid(safe, -1);
		safe = fixed ? fixed : "";
	}
	pango_layout_set_text(layout, safe, -1);
	g_free(fixed);
	pango_layout_set_wrap(layout, PANGO_WRAP_CHAR);
	if (ellipsize) {
		pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
		pango_layout_set_height(layout, -1);
		if (max_w > 0)
			pango_layout_set_width(layout, (int)(max_w * PANGO_SCALE));
	}
	return layout;
}

void pui_draw_text(cairo_t *cr, const char *font, double scale, const char *text,
		double x, double y, double w, double h, uint32_t color, int align, bool ellipsize) {
	if (!cr || !text)
		return;
	PangoLayout *layout = make_layout(cr, font, scale, text, ellipsize ? w : -1, ellipsize);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	double tx = x;
	if (align == 1)
		tx = x + (w - (double)tw) / 2.0;
	else if (align == 2)
		tx = x + w - (double)tw;
	double ty = y + (h - (double)th) / 2.0;
	(void)th;
	pui_rgba(cr, color);
	cairo_move_to(cr, tx, ty);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

double pui_text_width(cairo_t *cr, const char *font, double scale, const char *text) {
	if (!cr || !text)
		return 0;
	PangoLayout *layout = make_layout(cr, font, scale, text, -1, false);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	g_object_unref(layout);
	return (double)tw;
}

double pui_text_height(cairo_t *cr, const char *font, double scale) {
	if (!cr)
		return 0;
	PangoLayout *layout = make_layout(cr, font, scale, "Ag", -1, false);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	(void)tw;
	g_object_unref(layout);
	return (double)th;
}

/* Copies at most max_bytes of src into out (capacity cap), truncating on a UTF-8
 * character boundary so the result is always valid UTF-8. */
static void copy_utf8_bounded(char *out, size_t cap, const char *src, size_t max_bytes) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!src)
		return;
	size_t total = strlen(src);
	size_t n = total < max_bytes ? total : max_bytes;
	if (n > cap - 1)
		n = cap - 1;
	while (n > 0 && n < total && ((unsigned char)src[n] & 0xc0) == 0x80)
		n--;
	memcpy(out, src, n);
	out[n] = 0;
}

void pui_ellipsize(cairo_t *cr, const char *font, double scale, const char *text,
		double max_width, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!text || !*text)
		return;
	if (max_width <= 0 || pui_text_width(cr, font, scale, text) <= max_width) {
		copy_utf8_bounded(out, cap, text, (size_t)-1);
		return;
	}
	/* Candidate forms are: cut bytes + 3-byte ellipsis + NUL. Reserve 4 bytes so
	 * truncating to cap can never split a character or the ellipsis. */
	if (cap < 5)
		return;
	size_t len = strlen(text);
	size_t max_cut = cap - 4;
	if (max_cut > 508)
		max_cut = 508;
	if (len > max_cut) {
		len = max_cut;
		while (len > 0 && ((unsigned char)text[len] & 0xc0) == 0x80)
			len--;
	}
	while (len > 0) {
		char tmp[512];
		memcpy(tmp, text, len);
		memcpy(tmp + len, "\xe2\x80\xa6", 4); /* ellipsis + NUL */
		if (pui_text_width(cr, font, scale, tmp) <= max_width) {
			size_t n = len + 4;
			if (n > cap)
				n = cap;
			memcpy(out, tmp, n);
			out[cap - 1] = 0;
			return;
		}
		/* Drop one whole UTF-8 character from the end. */
		len--;
		while (len > 0 && ((unsigned char)text[len] & 0xc0) == 0x80)
			len--;
	}
}

/* ------------------------------------------------------------------ process capture */

static int64_t run_capture_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ glass */

static int64_t glass_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static bool glass_query_rect(const char *app_id, int *x, int *y, int *w, int *h) {
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	if (!ipc_send_line(fd, "rect %s", app_id)) {
		close(fd);
		return false;
	}
	struct ipc_reader r;
	ipc_reader_init(&r, fd);
	char line[256];
	bool ok = false;
	int n;
	while ((n = ipc_reader_line(&r, line, sizeof(line))) >= 0) {
		if (sscanf(line, "x %d y %d w %d h %d", x, y, w, h) == 4) {
			ok = true;
		} else if (strcmp(line, "ok") == 0 || strncmp(line, "err", 3) == 0) {
			break;
		}
	}
	close(fd);
	return ok && *w > 0 && *h > 0;
}

bool pui_glass_sync(struct pui_glass *gs, const char *app_id, bool force) {
	if (!gs)
		return false;
	time_t now = time(NULL);
	int64_t now_ms = glass_now_ms();
	bool changed = false;
	bool did_any = false;
	if ((force || now_ms - gs->rect_ms >= 150) && app_id && *app_id) {
		gs->rect_ms = now_ms;
		did_any = true;
		int x, y, w, h;
		if (glass_query_rect(app_id, &x, &y, &w, &h)) {
			if (!gs->have_rect || gs->x != x || gs->y != y || gs->w != w || gs->h != h) {
				gs->have_rect = true;
				gs->x = x;
				gs->y = y;
				gs->w = w;
				gs->h = h;
				changed = true;
			}
		}
	}
	if (force || gs->queried != now) {
		gs->queried = now;
		did_any = true;
		bool had = gs->g.ok;
		struct timespec mt = gs->g.mtime;
		pglass_refresh(&gs->g, force);
		if (had != gs->g.ok)
			changed = true;
		else if (gs->g.ok && (mt.tv_sec != gs->g.mtime.tv_sec ||
				mt.tv_nsec != gs->g.mtime.tv_nsec))
			changed = true;
	}
	(void)did_any;
	return changed;
}

void pui_glass_free(struct pui_glass *gs) {
	if (!gs)
		return;
	pglass_free(&gs->g);
	memset(gs, 0, sizeof(*gs));
}

bool pui_run_capture(char *const argv[], char *out, size_t cap, int timeout_ms) {
	if (out && cap > 0)
		out[0] = 0;
	if (!argv || !argv[0] || !out || cap == 0)
		return false;
	int pipefd[2];
	if (pipe(pipefd) < 0)
		return false;
	pid_t parent = getpid();
	pid_t pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		return false;
	}
	if (pid == 0) {
		/* If the panel/settings process is killed while a tool (bluetoothctl,
		 * nmcli, ...) is blocked, the child must not survive as an orphan.
		 * PDEATHSIG survives execve; the getppid check closes the race where
		 * the parent died between fork() and prctl(). */
		prctl(PR_SET_PDEATHSIG, SIGKILL);
		if (getppid() != parent)
			_exit(127);
		close(pipefd[0]);
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		dup2(pipefd[1], STDOUT_FILENO);
		if (pipefd[1] > 2)
			close(pipefd[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pipefd[1]);
	size_t len = 0;
	int64_t deadline = run_capture_now_ms() + (timeout_ms < 0 ? 0 : timeout_ms);
	struct pollfd pfd = { .fd = pipefd[0], .events = POLLIN, .revents = 0 };
	for (;;) {
		/* Total deadline, not per-read: a tool that dribbles output or hangs
		 * can never hold the caller longer than timeout_ms. */
		int64_t remain = deadline - run_capture_now_ms();
		if (remain <= 0)
			break;
		int pr = poll(&pfd, 1, (int)remain);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0)
			break;
		if (pfd.revents & (POLLIN | POLLHUP)) {
			char chunk[512];
			ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
			if (n <= 0)
				break;
			if (len + 1 < cap) {
				size_t take = (size_t)n;
				if (len + take >= cap)
					take = cap - 1 - len;
				memcpy(out + len, chunk, take);
				len += take;
			}
			if (len + 1 >= cap)
				break;
		} else {
			break;
		}
	}
	close(pipefd[0]);
	/* Reap the child, but never hang on a stuck tool. */
	int status = 0;
	bool exited = false;
	for (int i = 0; i < 20; i++) {
		pid_t w = waitpid(pid, &status, WNOHANG);
		if (w == pid) {
			exited = true;
			break;
		}
		if (w < 0)
			break;
		struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000L };
		nanosleep(&ts, NULL);
	}
	if (!exited) {
		kill(pid, SIGKILL);
		waitpid(pid, &status, 0);
		return false;
	}
	while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' '))
		len--;
	out[len] = 0;
	return exited && WIFEXITED(status) && WEXITSTATUS(status) == 0;
}
