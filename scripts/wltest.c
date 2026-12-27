#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/mman.h>
#include <fcntl.h>
#include <wayland-client.h>
#include "xdg-shell-client-protocol.h"

static struct wl_compositor *comp;
static struct wl_shm *shm;
static struct xdg_wm_base *wm;
static struct wl_seat *seat;

static void wm_ping(void *d, struct xdg_wm_base *w, uint32_t serial) { (void)d; xdg_wm_base_pong(w, serial); }
static const struct xdg_wm_base_listener wm_l = { .ping = wm_ping };
static void reg_glob(void *d, struct wl_registry *r, uint32_t name, const char *iface, uint32_t ver) {
    (void)d; (void)ver;
    if (!strcmp(iface, "wl_compositor")) comp = wl_registry_bind(r, name, &wl_compositor_interface, 4);
    else if (!strcmp(iface, "wl_shm")) shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
    else if (!strcmp(iface, "xdg_wm_base")) { wm = wl_registry_bind(r, name, &xdg_wm_base_interface, 1); xdg_wm_base_add_listener(wm, &wm_l, NULL); }
    else if (!strcmp(iface, "wl_seat")) seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
}
static void reg_rm(void *d, struct wl_registry *r, uint32_t n) { (void)d; (void)r; (void)n; }
static const struct wl_registry_listener reg_l = { reg_glob, reg_rm };
static void xdg_cfg(void *d, struct xdg_surface *s, uint32_t serial) { (void)d; xdg_surface_ack_configure(s, serial); }
static const struct xdg_surface_listener xdg_l = { xdg_cfg };
static void tl_cfg(void *d, struct xdg_toplevel *t, int32_t w, int32_t h, struct wl_array *st) { (void)d;(void)t;(void)w;(void)h;(void)st; }
static void tl_close(void *d, struct xdg_toplevel *t) { (void)d;(void)t; exit(0); }
static const struct xdg_toplevel_listener tl_l = { tl_cfg, tl_close };

int main(int argc, char **argv) {
    const char *fmtname = argc > 1 ? argv[1] : "xrgb";
    uint32_t fmt = strcmp(fmtname, "argb") == 0 ? WL_SHM_FORMAT_ARGB8888 : WL_SHM_FORMAT_XRGB8888;
    struct wl_display *dp = wl_display_connect(NULL);
    if (!dp) { fprintf(stderr, "no display\n"); return 1; }
    struct wl_registry *reg = wl_display_get_registry(dp);
    wl_registry_add_listener(reg, &reg_l, NULL);
    wl_display_roundtrip(dp);
    struct wl_surface *surf = wl_compositor_create_surface(comp);
    struct xdg_surface *xs = xdg_wm_base_get_xdg_surface(wm, surf);
    xdg_surface_add_listener(xs, &xdg_l, NULL);
    struct xdg_toplevel *tl = xdg_surface_get_toplevel(xs);
    xdg_toplevel_add_listener(tl, &tl_l, NULL);
    xdg_toplevel_set_title(tl, "WlTest");
    xdg_toplevel_set_app_id(tl, "wltest");
    wl_surface_commit(surf);
    wl_display_roundtrip(dp);
    int W = 400, H = 300, stride = W * 4;
    int fd = memfd_create("buf", 0);
    ftruncate(fd, stride * H);
    unsigned char *data = mmap(NULL, stride * H, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    for (int i = 0; i < W * H; i++) { const char *hx = getenv("WLFILL"); ((uint32_t *)data)[i] = hx ? (uint32_t)strtoul(hx, NULL, 16) : 0x00d0d0d0; }
    struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, stride * H);
    struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, W, H, stride, fmt);
    wl_surface_attach(surf, buf, 0, 0);
    wl_surface_commit(surf);
    wl_display_roundtrip(dp);
    for (int i = 0; i < 200; i++) { wl_display_dispatch_pending(dp); usleep(20000); }
    return 0;
}
