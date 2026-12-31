#ifndef POLARIS_UI_H
#define POLARIS_UI_H

#include <stdbool.h>
#include <stdint.h>
#include <cairo.h>
#include <xkbcommon/xkbcommon.h>
#include <wayland-client.h>
#include "glass.h"

/* Small Wayland client toolkit shared by polaris-bar, polaris-launcher and
 * polaris-settings: xdg-shell toplevel, wl_shm + cairo buffer, pango text,
 * pointer/keyboard input and text drawing helpers. Rendering is logical-pixel
 * based; the buffer is scaled by the output scale. */

struct pui_app;

struct pui_callbacks {
	/* Paint the whole surface in logical coordinates. */
	void (*draw)(struct pui_app *app, cairo_t *cr, int width, int height, void *user);
	void (*pointer_motion)(struct pui_app *app, double x, double y, void *user);
	void (*pointer_button)(struct pui_app *app, double x, double y,
		uint32_t button, bool pressed, void *user);
	void (*pointer_axis)(struct pui_app *app, double x, double y,
		uint32_t axis, double value, void *user);
	/* The pointer left the surface (no position arguments). */
	void (*pointer_leave)(struct pui_app *app, void *user);
	/* sym is the xkb keysym, text is UTF-8 (may be empty), mods is the effective
	 * modifier mask (XKB_STATE_MODS_EFFECTIVE). */
	void (*key)(struct pui_app *app, xkb_keysym_t sym, const char *text,
		uint32_t mods, bool pressed, void *user);
	void (*configure)(struct pui_app *app, int width, int height, void *user);
	void (*closed)(struct pui_app *app, void *user);
};

struct pui_app *pui_app_create(const char *app_id, const char *title,
	int pref_width, int pref_height, const struct pui_callbacks *cb, void *user);
void pui_app_destroy(struct pui_app *app);

/* Blocking loop until closed or pui_app_quit(). Returns 0 on clean exit. */
int pui_app_run(struct pui_app *app);
/* One poll iteration for clients that multiplex their own fds. timeout_ms < 0 waits
 * forever. Returns 0 on success/timeout, -1 if the connection failed or app quit. */
int pui_app_iterate(struct pui_app *app, int timeout_ms);
void pui_app_quit(struct pui_app *app);
bool pui_app_should_quit(const struct pui_app *app);
bool pui_app_closed(const struct pui_app *app);
bool pui_app_configured(const struct pui_app *app);
bool pui_app_maximized(const struct pui_app *app);
bool pui_app_fullscreen(const struct pui_app *app);
/* True while the compositor reports the toplevel suspended (e.g. minimized):
 * keep timers running but skip repaints and animations until it clears. */
bool pui_app_suspended(const struct pui_app *app);
int pui_app_width(const struct pui_app *app);
int pui_app_height(const struct pui_app *app);
double pui_app_scale(const struct pui_app *app);
void pui_app_request_redraw(struct pui_app *app);
void pui_app_set_title(struct pui_app *app, const char *title);
/* Ask the compositor not to shrink the window below w x h logical pixels.
 * Pass 0 to clear a bound. */
void pui_app_set_min_size(struct pui_app *app, int w, int h);
/* Optional extra fd polled alongside the Wayland connection (for example an IPC
 * socket). cb is called with user_data when the fd is readable or hung up. Pass
 * fd < 0 to remove it. */
void pui_app_set_extra_fd(struct pui_app *app, int fd, void (*cb)(void *user), void *user_data);
/* Restrict pointer input to one rectangle in logical (surface) coordinates. Pass
 * w <= 0 or h <= 0 to accept input on the whole surface again. */
void pui_app_set_input_rect(struct pui_app *app, int x, int y, int w, int h);

/* Drawing helpers. font is a pango font spec such as "Sans 10". */
void pui_rgba(cairo_t *cr, uint32_t color);
void pui_rrect(cairo_t *cr, double x, double y, double w, double h, double r);
void pui_draw_text(cairo_t *cr, const char *font, double scale, const char *text,
	double x, double y, double w, double h, uint32_t color, int align, bool ellipsize);
double pui_text_width(cairo_t *cr, const char *font, double scale, const char *text);
double pui_text_height(cairo_t *cr, const char *font, double scale);
/* Truncates/ellipsizes text to roughly max_width pixels. Returns bytes in out. */
void pui_ellipsize(cairo_t *cr, const char *font, double scale, const char *text,
	double max_width, char *out, size_t cap);

/* Blurred-wallpaper glass backdrop for helper windows (bar, launcher, panel).
 * sync() asks the compositor for the layout rect of app_id (borderless windows:
 * the surface origin) and reloads the published blurred wallpaper cache. It is
 * throttled internally (rect ~150 ms, cache ~1 s); force bypasses the throttle.
 * Returns true when the rect or the cache changed since the previous call. */
struct pui_glass {
	struct pglass g;
	bool have_rect;
	int x, y, w, h;
	time_t queried;
	int64_t rect_ms;
};

bool pui_glass_sync(struct pui_glass *gs, const char *app_id, bool force);
void pui_glass_free(struct pui_glass *gs);

/* Runs argv (no shell), capturing stdout into out (NUL terminated, trimmed of the
 * final newline). Returns true when the program ran and exited 0 within timeout_ms. */
bool pui_run_capture(char *const argv[], char *out, size_t cap, int timeout_ms);

#endif
