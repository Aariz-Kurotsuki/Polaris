/* Minimal xdg-shell test client that logs key events it receives.
 * Usage: keyclient APP_ID TITLE [LOGFILE]
 * Build with a scanner-generated xdg-shell client header (see scripts/test-keybinds.sh).
 * SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include "xdg-shell-client-protocol.h"

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_seat *seat;
static struct wl_keyboard *kbd;
static struct xkb_context *xctx;
static struct xkb_keymap *xmap;
static struct xkb_state *xstate;
static FILE *keylog;

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	(void)d; (void)ver;
	if (strcmp(iface, wl_compositor_interface.name) == 0)
		comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (strcmp(iface, wl_shm_interface.name) == 0)
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (strcmp(iface, xdg_wm_base_interface.name) == 0)
		wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
	else if (strcmp(iface, wl_seat_interface.name) == 0 && !seat)
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t n) {
	(void)d; (void)r; (void)n;
}
static const struct wl_registry_listener regl = { reg_global, reg_remove };
static void ping(void *d, struct xdg_wm_base *b, uint32_t serial) {
	(void)d; xdg_wm_base_pong(b, serial);
}
static const struct xdg_wm_base_listener wml = { ping };
static void xcfg(void *d, struct xdg_surface *s, uint32_t serial) {
	(void)d; xdg_surface_ack_configure(s, serial);
}
static const struct xdg_surface_listener xsl = { xcfg };
static void tcfg(void *d, struct xdg_toplevel *t, int32_t w, int32_t h,
		struct wl_array *st) { (void)d; (void)t; (void)w; (void)h; (void)st; }
static void tclose(void *d, struct xdg_toplevel *t) { (void)d; (void)t; }
static const struct xdg_toplevel_listener tll = { tcfg, tclose };

static void kb_keymap(void *d, struct wl_keyboard *k, uint32_t fmt, int32_t fd,
		uint32_t size) {
	(void)d; (void)k;
	if (fmt != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
		close(fd);
		return;
	}
	char *map = mmap(NULL, size, PROT_READ, MAP_PRIVATE, fd, 0);
	close(fd);
	if (map == MAP_FAILED)
		return;
	struct xkb_keymap *km = xkb_keymap_new_from_string(xctx, map,
		XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
	munmap(map, size);
	if (!km)
		return;
	struct xkb_state *st = xkb_state_new(km);
	if (!st) {
		xkb_keymap_unref(km);
		return;
	}
	if (xstate)
		xkb_state_unref(xstate);
	if (xmap)
		xkb_keymap_unref(xmap);
	xmap = km;
	xstate = st;
}
static void kb_enter(void *d, struct wl_keyboard *k, uint32_t serial,
		struct wl_surface *s, struct wl_array *keys) {
	(void)d; (void)k; (void)serial; (void)s; (void)keys;
}
static void kb_leave(void *d, struct wl_keyboard *k, uint32_t serial,
		struct wl_surface *s) {
	(void)d; (void)k; (void)serial; (void)s;
}
static void kb_key(void *d, struct wl_keyboard *k, uint32_t serial,
		uint32_t time, uint32_t key, uint32_t state) {
	(void)d; (void)k; (void)serial; (void)time;
	if (!keylog || !xstate)
		return;
	xkb_keysym_t sym = xkb_state_key_get_one_sym(xstate, key + 8);
	char name[64] = "";
	xkb_keysym_get_name(sym, name, sizeof(name));
	fprintf(keylog, "%s %s\n", name[0] ? name : "?", state ? "press" : "release");
	fflush(keylog);
}
static void kb_mods(void *d, struct wl_keyboard *k, uint32_t serial,
		uint32_t dep, uint32_t lat, uint32_t lock, uint32_t group) {
	(void)d; (void)k; (void)serial;
	if (xstate)
		xkb_state_update_mask(xstate, dep, lat, lock, 0, 0, group);
}
static const struct wl_keyboard_listener kbl = {
	kb_keymap, kb_enter, kb_leave, kb_key, kb_mods
};
static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d;
	if ((caps & WL_SEAT_CAPABILITY_KEYBOARD) && !kbd) {
		kbd = wl_seat_get_keyboard(s);
		wl_keyboard_add_listener(kbd, &kbl, NULL);
	}
}
static void seat_name(void *d, struct wl_seat *s, const char *name) {
	(void)d; (void)s; (void)name;
}
static const struct wl_seat_listener seatl = { seat_caps, seat_name };

int main(int argc, char **argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: keyclient APP_ID TITLE [LOGFILE]\n");
		return 2;
	}
	const char *app_id = argv[1];
	const char *title = argv[2];
	if (argc > 3) {
		keylog = fopen(argv[3], "a");
		if (keylog)
			setvbuf(keylog, NULL, _IOLBF, 0);
	}
	xctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	struct wl_display *dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, "keyclient: cannot connect\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &regl, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !shm || !wm) {
		fprintf(stderr, "keyclient: missing globals\n");
		return 1;
	}
	xdg_wm_base_add_listener(wm, &wml, NULL);
	if (seat)
		wl_seat_add_listener(seat, &seatl, NULL);
	struct wl_surface *surf = wl_compositor_create_surface(comp);
	struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, surf);
	xdg_surface_add_listener(xs, &xsl, NULL);
	struct xdg_toplevel *tl = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(tl, &tll, NULL);
	xdg_toplevel_set_title(tl, title);
	xdg_toplevel_set_app_id(tl, app_id);
	wl_surface_commit(surf);
	wl_display_roundtrip(dpy);
	int w = 320, h = 200, stride = w * 4;
	int size = stride * h;
	int fd = memfd_create("keybuf", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) != 0) return 1;
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) return 1;
	uint32_t *px = p;
	uint32_t fill = 0xff506070u;
	if (strcmp(app_id, "alpha") == 0) fill = 0xff5a7a5eu;
	else if (strcmp(app_id, "beta") == 0) fill = 0xff7a5a6eu;
	else if (strcmp(app_id, "gamma") == 0) fill = 0xff5a6e7au;
	for (int i = 0; i < w * h; i++)
		px[i] = fill;
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, size);
	struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, w, h, stride,
		WL_SHM_FORMAT_ARGB8888);
	wl_surface_attach(surf, buf, 0, 0);
	wl_surface_damage(surf, 0, 0, w, h);
	wl_surface_commit(surf);
	wl_display_roundtrip(dpy);
	for (;;) {
		if (wl_display_dispatch(dpy) < 0) break;
	}
	return 0;
}
