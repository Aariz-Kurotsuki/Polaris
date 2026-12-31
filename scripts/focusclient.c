/* Minimal xdg-shell test client for focus/follow-focus regression tests.
 * Creates a 64x64 solid-colored toplevel with app_id "focusclient" and stays
 * alive until the compositor closes it. Build with a scanner-generated
 * xdg-shell client header (see scripts/test-focus-popups.sh).
 * SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_surface *surf;
static struct xdg_surface *xs;
static struct xdg_toplevel *tl;

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	(void)d; (void)ver;
	if (strcmp(iface, wl_compositor_interface.name) == 0)
		comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
	else if (strcmp(iface, wl_shm_interface.name) == 0)
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (strcmp(iface, xdg_wm_base_interface.name) == 0)
		wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1);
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

int main(void) {
	struct wl_display *dpy = wl_display_connect(NULL);
	if (!dpy) { fprintf(stderr, "focusclient: cannot connect\n"); return 1; }
	struct wl_registry *reg = wl_display_get_registry(dpy);
	wl_registry_add_listener(reg, &regl, NULL);
	wl_display_roundtrip(dpy);
	if (!comp || !shm || !wm) {
		fprintf(stderr, "focusclient: missing globals\n");
		return 1;
	}
	xdg_wm_base_add_listener(wm, &wml, NULL);
	surf = wl_compositor_create_surface(comp);
	xs = xdg_wm_base_get_xdg_surface(wm, surf);
	xdg_surface_add_listener(xs, &xsl, NULL);
	tl = xdg_surface_get_toplevel(xs);
	xdg_toplevel_add_listener(tl, &tll, NULL);
	xdg_toplevel_set_title(tl, "focusclient");
	xdg_toplevel_set_app_id(tl, "focusclient");
	wl_surface_commit(surf);
	wl_display_roundtrip(dpy);
	int w = 64, h = 64, stride = w * 4;
	int size = stride * h;
	int fd = memfd_create("focusbuf", MFD_CLOEXEC);
	if (fd < 0 || ftruncate(fd, size) != 0) return 1;
	void *p = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (p == MAP_FAILED) return 1;
	memset(p, 0x40, size);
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