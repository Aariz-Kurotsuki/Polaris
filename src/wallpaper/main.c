#define _XOPEN_SOURCE 700
#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "shellstyle.h"
#include "ipc.h"
#include "wallpaper.h"
#include "wallpaper_pix.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#define WP_MAX_IMAGES 400
#define WP_COLS 3
#define WP_MAX_THUMBS 36

struct wp_item {
	char *path;
	char *label;
	cairo_surface_t *thumb;
	uint64_t used;
	bool tried;
};

struct wp_hit {
	double x, y, w, h;
	int kind; /* 0 item, 1 fit */
	int arg;
};

struct wp_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	struct pui_glass glass;
	double sc;
	int pref_w, pref_h;

	struct wp_item *items; /* index 0 is the built-in default */
	int count;
	cairo_surface_t *builtin_thumb;
	int thumbs_loaded;
	uint64_t thumb_seq;

	int sel;       /* selected item index */
	int scroll_row;
	int hover_hit;
	int fit_hover;

	struct wp_hit hits[32];
	int nhits;

	char msg[128];
	int msg_kind;
	int64_t msg_until;
};

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void set_msg(struct wp_state *st, int kind, const char *fmt, ...)
		__attribute__((format(printf, 3, 4)));
static void set_msg(struct wp_state *st, int kind, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(st->msg, sizeof(st->msg), fmt, ap);
	va_end(ap);
	st->msg_kind = kind;
	st->msg_until = now_ms() + 3000;
}

/* ------------------------------------------------------------------ IPC */

static bool ipc_request_ok(const char *line) {
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	bool sent = ipc_send_line(fd, "%s", line);
	bool ok = false;
	if (sent) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		if (poll(&pfd, 1, 800) > 0) {
			struct ipc_reader r;
			ipc_reader_init(&r, fd);
			char reply[256];
			for (;;) {
				int n = ipc_reader_line(&r, reply, sizeof(reply));
				if (n < 0)
					break;
				if (strcmp(reply, "ok") == 0) {
					ok = true;
					break;
				}
				if (strcmp(reply, "err") == 0 || strncmp(reply, "err ", 4) == 0)
					break;
			}
		}
	}
	close(fd);
	return ok;
}

/* ------------------------------------------------------------------ items */

static const char *basename_noext(const char *path, char *out, size_t cap) {
	const char *base = strrchr(path, '/');
	base = base ? base + 1 : path;
	snprintf(out, cap, "%s", base);
	char *dot = strrchr(out, '.');
	if (dot && dot != out)
		*dot = 0;
	return out;
}

static void items_free(struct wp_state *st) {
	if (!st->items)
		return;
	free(st->items[0].label);
	for (int i = 1; i < st->count; i++) {
		free(st->items[i].path);
		free(st->items[i].label);
		if (st->items[i].thumb)
			cairo_surface_destroy(st->items[i].thumb);
	}
	free(st->items);
	st->items = NULL;
	st->count = 0;
	st->thumbs_loaded = 0;
}

static void load_library(struct wp_state *st) {
	items_free(st);
	st->items = xcalloc(WP_MAX_IMAGES + 1, sizeof(*st->items));
	if (!st->items)
		return;
	st->items[0].label = xstrdup("Built-in default");
	st->items[0].tried = true;
	st->count = 1;
	char *dir = pwall_mira_library_dir();
	if (!dir)
		return;
	int n = 0;
	char **imgs = pwall_scan_images(dir, WP_MAX_IMAGES, &n);
	free(dir);
	if (!imgs)
		return;
	st->items[0].thumb = st->builtin_thumb;
	for (int i = 0; i < n && st->count < WP_MAX_IMAGES + 1; i++) {
		char label[128];
		basename_noext(imgs[i], label, sizeof(label));
		struct wp_item *it = &st->items[st->count++];
		it->path = imgs[i];
		it->label = xstrdup(label);
		imgs[i] = NULL;
	}
	pwall_list_free(imgs, n);
}

static void trim_thumbs(struct wp_state *st) {
	while (st->thumbs_loaded >= WP_MAX_THUMBS) {
		int victim = -1;
		uint64_t oldest = UINT64_MAX;
		for (int i = 1; i < st->count; i++) {
			if (!st->items[i].thumb)
				continue;
			if (st->items[i].used < oldest) {
				oldest = st->items[i].used;
				victim = i;
			}
		}
		if (victim < 0)
			break;
		cairo_surface_destroy(st->items[victim].thumb);
		st->items[victim].thumb = NULL;
		st->items[victim].tried = false;
		st->thumbs_loaded--;
	}
}

static cairo_surface_t *item_thumb(struct wp_state *st, int i, int maxpx) {
	if (i < 0 || i >= st->count)
		return NULL;
	struct wp_item *it = &st->items[i];
	it->used = ++st->thumb_seq;
	if (it->thumb)
		return it->thumb;
	if (i == 0)
		return st->builtin_thumb;
	if (it->tried || !it->path)
		return NULL;
	it->tried = true;
	cairo_surface_t *surf = pwall_load_image(it->path, maxpx > 0 ? maxpx : 256);
	if (!surf || cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		if (surf)
			cairo_surface_destroy(surf);
		return NULL;
	}
	trim_thumbs(st);
	it->thumb = surf;
	st->thumbs_loaded++;
	return surf;
}

/* ------------------------------------------------------------------ layout */

struct wp_geom {
	double pad, header_h, fit_y, fit_h, grid_y, footer_h, gap;
	double tile_w, tile_h, label_h, cell_h;
	int cols, visible_rows;
};

static struct wp_geom wp_geom_of(const struct wp_state *st, int width, int height) {
	double sc = st->sc;
	struct wp_geom g;
	g.pad = 18.0 * sc;
	g.header_h = 46.0 * sc;
	g.fit_y = 10.0 * sc + g.header_h;
	g.fit_h = 32.0 * sc;
	g.grid_y = g.fit_y + g.fit_h + 12.0 * sc;
	g.footer_h = 34.0 * sc;
	g.gap = 10.0 * sc;
	g.label_h = 18.0 * sc;
	g.cols = WP_COLS;
	double grid_w = (double)width - 2.0 * g.pad;
	g.tile_w = (grid_w - (g.cols - 1) * g.gap) / g.cols;
	if (g.tile_w < 60.0 * sc)
		g.tile_w = 60.0 * sc;
	g.tile_h = g.tile_w * 9.0 / 16.0;
	g.cell_h = g.tile_h + g.label_h + g.gap;
	double avail = (double)height - g.grid_y - g.footer_h - 4.0 * sc;
	g.visible_rows = (int)(avail / g.cell_h);
	if (g.visible_rows < 1)
		g.visible_rows = 1;
	return g;
}

static void clamp_scroll(struct wp_state *st, const struct wp_geom *g) {
	int rows = (st->count + g->cols - 1) / g->cols;
	int max_scroll = rows > g->visible_rows ? rows - g->visible_rows : 0;
	if (st->scroll_row > max_scroll)
		st->scroll_row = max_scroll;
	if (st->scroll_row < 0)
		st->scroll_row = 0;
	if (st->sel >= st->count)
		st->sel = st->count > 0 ? st->count - 1 : 0;
	if (st->sel < 0)
		st->sel = 0;
	int sel_row = st->sel / g->cols;
	if (sel_row < st->scroll_row)
		st->scroll_row = sel_row;
	if (sel_row >= st->scroll_row + g->visible_rows)
		st->scroll_row = sel_row - g->visible_rows + 1;
}

/* ------------------------------------------------------------------ drawing */

static void add_hit(struct wp_state *st, int kind, int arg,
		double x, double y, double w, double h) {
	if (st->nhits >= (int)(sizeof(st->hits) / sizeof(st->hits[0])))
		return;
	struct wp_hit *hit = &st->hits[st->nhits++];
	hit->kind = kind;
	hit->arg = arg;
	hit->x = x;
	hit->y = y;
	hit->w = w;
	hit->h = h;
}

static void draw_picker(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct wp_state *st = user;
	if (width <= 0 || height <= 0)
		return;
	st->nhits = 0;
	double sc = st->sc;
	const char *font = st->config.font[0] ? st->config.font : "Sans 10";
	struct wp_geom g = wp_geom_of(st, width, height);
	clamp_scroll(st, &g);

	/* Polaris Shell card background (independent shell glass settings). */
	struct pshell_style shell_style;
	pshell_style_resolve_config(&shell_style, &st->config, 0.74);
	if (shell_style.glass)
		pui_glass_sync(&st->glass, "polaris-wallpaper", false);
	double radius = 12.0 * sc;
	cairo_save(cr);
	pui_rrect(cr, 0, 0, width, height, radius);
	cairo_clip(cr);
	pshell_style_fill_water(&shell_style, &st->glass.g, cr, st->glass.x, st->glass.y, 1.0,
		st->theme.bg, st->glass.have_rect, &st->config, &st->theme,
		pshell_flow_time(&st->config));
	cairo_restore(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, 0.5 * sc, 0.5 * sc, width - sc, height - sc, radius);
	cairo_stroke(cr);

	double pad = g.pad;
	/* Header. */
	pui_draw_text(cr, font, sc * 1.25, "Wallpaper", pad, 10.0 * sc,
		width - 2.0 * pad, 26.0 * sc, st->theme.fg, 0, true);
	char sub[128];
	snprintf(sub, sizeof(sub), "Fit: %s · %d image%s",
		pwall_fit_label(pwall_fit_from_name(st->config.wallpaper_fit)),
		st->count > 1 ? st->count - 1 : 0, st->count == 2 ? "" : "s");
	pui_draw_text(cr, font, sc * 0.80, sub, pad, 33.0 * sc,
		width - 2.0 * pad, 18.0 * sc, st->theme.fg_dim, 0, true);

	/* Fit chips. */
	int active_fit = pwall_fit_from_name(st->config.wallpaper_fit);
	const char *fit_label = "Fit";
	double label_w = 34.0 * sc;
	pui_draw_text(cr, font, sc * 0.85, fit_label, pad, g.fit_y,
		label_w, g.fit_h, st->theme.fg_dim, 0, false);
	double cx = pad + label_w;
	double chip_gap = 6.0 * sc;
	for (int i = 0; i < PWALL_FIT_COUNT; i++) {
		double cw = 74.0 * sc;
		double ch = g.fit_h - 4.0 * sc;
		double cy = g.fit_y + 2.0 * sc;
		int idx = st->nhits;
		add_hit(st, 1, i, cx, cy, cw, ch);
		bool active = (i == active_fit);
		bool hover = (st->hover_hit == idx);
		double rad = ch / 2.0;
		if (active)
			pui_rgba(cr, st->theme.accent);
		else if (hover)
			pui_rgba(cr, st->theme.selection);
		else
			pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, cx, cy, cw, ch, rad);
		cairo_fill(cr);
		if (!active) {
			pui_rgba(cr, hover ? st->theme.accent : st->theme.border);
			cairo_set_line_width(cr, 1.0 * sc);
			pui_rrect(cr, cx + 0.5 * sc, cy + 0.5 * sc, cw - sc, ch - sc, rad);
			cairo_stroke(cr);
		}
		uint32_t fg = active ? st->theme.bg : st->theme.fg;
		pui_draw_text(cr, font, sc * 0.82, pwall_fit_label(i), cx, cy, cw, ch,
			fg, 1, false);
		cx += cw + chip_gap;
	}

	/* Grid of tiles. */
	int first_row = st->scroll_row;
	int last_row = first_row + g.visible_rows;
	double grid_h = (double)height - g.grid_y - g.footer_h;

	if (st->count <= 1) {
		char *lib = pwall_mira_library_dir();
		char hint[512];
		snprintf(hint, sizeof(hint), "No images found in %s",
			lib ? lib : "~/Pictures/Wallpapers");
		free(lib);
		pui_draw_text(cr, font, sc * 0.95, hint, pad, g.grid_y + 20.0 * sc,
			width - 2.0 * pad, 24.0 * sc, st->theme.fg_dim, 0, true);
	}
	int thumb_px = (int)(g.tile_w * sc);
	if (thumb_px > 640)
		thumb_px = 640;
	cairo_save(cr);
	cairo_rectangle(cr, 0, g.grid_y, width, grid_h);
	cairo_clip(cr);
	for (int row = first_row; row < last_row; row++) {
		for (int col = 0; col < g.cols; col++) {
			int i = row * g.cols + col;
			if (i >= st->count)
				break;
			double tx = pad + (double)col * (g.tile_w + g.gap);
			double ty = g.grid_y + (double)(row - first_row) * g.cell_h;
			int hit_idx = st->nhits;
			add_hit(st, 0, i, tx, ty, g.tile_w, g.tile_h);
			bool selected = (i == st->sel);
			bool hover = (st->hover_hit == hit_idx);
			double tray = 8.0 * sc;
			cairo_save(cr);
			pui_rrect(cr, tx, ty, g.tile_w, g.tile_h, tray);
			cairo_clip(cr);
			pui_rgba(cr, st->theme.bg_alt);
			cairo_paint(cr);
			cairo_surface_t *thumb = item_thumb(st, i, thumb_px);
			if (thumb) {
				int tw = cairo_image_surface_get_width(thumb);
				int th = cairo_image_surface_get_height(thumb);
				pwall_draw_fit(cr, thumb, tw, th, tx, ty, g.tile_w,
					g.tile_h, PWALL_FIT_COVER);
			} else if (i > 0) {
				pui_draw_text(cr, font, sc * 0.8,
					st->items[i].tried ? "Unreadable" : "Loading…",
					tx, ty, g.tile_w, g.tile_h, st->theme.fg_dim, 1, true);
			}
			cairo_restore(cr);
			pui_rgba(cr, selected ? st->theme.accent
				: (hover ? st->theme.accent : st->theme.border));
			cairo_set_line_width(cr, (selected || hover ? 1.8 : 1.0) * sc);
			pui_rrect(cr, tx + 0.5 * sc, ty + 0.5 * sc,
				g.tile_w - sc, g.tile_h - sc, tray);
			cairo_stroke(cr);
			pui_draw_text(cr, font, sc * 0.80, st->items[i].label ? st->items[i].label : "",
				tx + 2.0 * sc, ty + g.tile_h + 1.0 * sc,
				g.tile_w - 4.0 * sc, g.label_h,
				selected ? st->theme.fg : st->theme.fg_dim, 0, true);
		}
	}
	cairo_restore(cr);

	/* Footer hint / status message. */
	const char *hint = "Click to apply · Arrows move · Enter applies · Esc closes";
	uint32_t hint_color = st->theme.fg_dim;
	if (st->msg[0]) {
		hint = st->msg;
		hint_color = st->msg_kind == 1 ? st->theme.urgent : st->theme.accent;
	}
	pui_draw_text(cr, font, sc * 0.78, hint, pad,
		(double)height - g.footer_h, width - 2.0 * pad, g.footer_h,
		hint_color, 0, true);
}

/* ------------------------------------------------------------------ actions */

static int hit_at(const struct wp_state *st, double px, double py) {
	for (int i = st->nhits - 1; i >= 0; i--) {
		const struct wp_hit *h = &st->hits[i];
		if (px >= h->x && px < h->x + h->w && py >= h->y && py < h->y + h->h)
			return i;
	}
	return -1;
}

static void apply_item(struct wp_state *st, int i) {
	if (i < 0 || i >= st->count)
		return;
	char line[1024];
	if (i == 0) {
		snprintf(line, sizeof(line), "set-config wallpaper default");
	} else {
		char *rp = realpath(st->items[i].path, NULL);
		const char *p = rp ? rp : st->items[i].path;
		snprintf(line, sizeof(line), "set-config wallpaper %s", p);
		free(rp);
	}
	if (ipc_request_ok(line)) {
		pui_app_quit(st->app);
		return;
	}
	set_msg(st, 1, "Could not apply that wallpaper");
	pui_app_request_redraw(st->app);
}

static void set_fit(struct wp_state *st, int fit) {
	const char *name = pwall_fit_name(fit);
	char line[64];
	snprintf(line, sizeof(line), "set-config wallpaper_fit %s", name);
	if (!ipc_request_ok(line)) {
		set_msg(st, 1, "Could not set the fit mode");
		pui_app_request_redraw(st->app);
		return;
	}
	pconfig_apply_kv(&st->config, "wallpaper_fit", name);
	st->msg[0] = 0;
	pui_app_request_redraw(st->app);
}

static void move_sel(struct wp_state *st, int dx, int dy) {
	if (st->count <= 0)
		return;
	int w = pui_app_width(st->app);
	int h = pui_app_height(st->app);
	if (w <= 0 || h <= 0)
		return;
	struct wp_geom g = wp_geom_of(st, w, h);
	int row = st->sel / g.cols, col = st->sel % g.cols;
	col += dx;
	row += dy;
	if (col < 0)
		col = 0;
	if (col >= g.cols)
		col = g.cols - 1;
	if (row < 0)
		row = 0;
	int idx = row * g.cols + col;
	if (idx >= st->count)
		idx = st->count - 1;
	if (idx != st->sel) {
		st->sel = idx;
		clamp_scroll(st, &g);
		pui_app_request_redraw(st->app);
	}
}

/* ------------------------------------------------------------------ input */

static void picker_pointer_motion(struct pui_app *app, double px, double py, void *user) {
	(void)app;
	struct wp_state *st = user;
	int idx = hit_at(st, px, py);
	if (idx != st->hover_hit) {
		st->hover_hit = idx;
		pui_app_request_redraw(st->app);
	}
}

static void picker_pointer_leave(struct pui_app *app, void *user) {
	struct wp_state *st = user;
	if (st->hover_hit != -1) {
		st->hover_hit = -1;
		pui_app_request_redraw(app);
	}
}

static void picker_pointer_button(struct pui_app *app, double px, double py,
		uint32_t button, bool pressed, void *user) {
	(void)app;
	struct wp_state *st = user;
	if (!pressed || button != BTN_LEFT)
		return;
	int idx = hit_at(st, px, py);
	if (idx < 0)
		return;
	const struct wp_hit *h = &st->hits[idx];
	if (h->kind == 0) {
		st->sel = h->arg;
		apply_item(st, h->arg);
	} else if (h->kind == 1) {
		set_fit(st, h->arg);
	}
}

static void picker_pointer_axis(struct pui_app *app, double px, double py,
		uint32_t axis, double value, void *user) {
	(void)px;
	(void)py;
	struct wp_state *st = user;
	if (axis != 0 || value == 0.0)
		return;
	int w = pui_app_width(app);
	int h = pui_app_height(app);
	if (w <= 0 || h <= 0)
		return;
	struct wp_geom g = wp_geom_of(st, w, h);
	int rows = (st->count + g.cols - 1) / g.cols;
	int max_scroll = rows > g.visible_rows ? rows - g.visible_rows : 0;
	int ns = st->scroll_row + (value > 0 ? -1 : 1);
	if (ns < 0)
		ns = 0;
	if (ns > max_scroll)
		ns = max_scroll;
	if (ns != st->scroll_row) {
		st->scroll_row = ns;
		pui_app_request_redraw(app);
	}
}

static void picker_key(struct pui_app *app, xkb_keysym_t sym, const char *text,
		uint32_t mods, bool pressed, void *user) {
	(void)text;
	(void)mods;
	struct wp_state *st = user;
	if (!pressed)
		return;
	switch (sym) {
	case XKB_KEY_Escape:
		pui_app_quit(app);
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		apply_item(st, st->sel);
		break;
	case XKB_KEY_Left:
		move_sel(st, -1, 0);
		break;
	case XKB_KEY_Right:
		move_sel(st, 1, 0);
		break;
	case XKB_KEY_Up:
		move_sel(st, 0, -1);
		break;
	case XKB_KEY_Down:
		move_sel(st, 0, 1);
		break;
	case XKB_KEY_Home:
		st->sel = 0;
		pui_app_request_redraw(app);
		break;
	case XKB_KEY_End:
		st->sel = st->count > 0 ? st->count - 1 : 0;
		pui_app_request_redraw(app);
		break;
	default:
		break;
	}
}

static void picker_configure(struct pui_app *app, int width, int height, void *user) {
	(void)width;
	(void)height;
	(void)user;
	pui_app_request_redraw(app);
}

static void picker_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static const struct pui_callbacks picker_callbacks = {
	.draw = draw_picker,
	.pointer_motion = picker_pointer_motion,
	.pointer_button = picker_pointer_button,
	.pointer_axis = picker_pointer_axis,
	.pointer_leave = picker_pointer_leave,
	.key = picker_key,
	.configure = picker_configure,
	.closed = picker_closed,
};

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-wallpaper %s\n", POLARIS_VERSION);
			return 0;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf("Usage: polaris-wallpaper [--version]\n");
			return 0;
		}
	}
	struct wp_state *st = xcalloc(1, sizeof(*st));
	if (!st)
		return 1;
	st->hover_hit = -1;
	char *dir = polaris_config_dir();
	char *path = dir ? path_join(dir, "config") : NULL;
	pconfig_defaults(&st->config);
	if (path)
		pconfig_load(&st->config, path);
	free(path);
	free(dir);
	ptheme_load_shell_config(&st->theme, &st->config);

	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	st->sc = sc;
	st->pref_w = (int)lround(820.0 * sc);
	st->pref_h = (int)lround(560.0 * sc);
	st->builtin_thumb = pwall_builtin_surface(480, 270);
	load_library(st);

	st->app = pui_app_create("polaris-wallpaper", "Wallpaper",
		st->pref_w, st->pref_h, &picker_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-wallpaper: cannot create Wayland window");
		items_free(st);
		if (st->builtin_thumb)
			cairo_surface_destroy(st->builtin_thumb);
		free(st);
		return 1;
	}
	pui_app_request_redraw(st->app);
	signal(SIGPIPE, SIG_IGN);
	int64_t next_msg = 0, next_glass = 0;
	while (!pui_app_should_quit(st->app)) {
		int64_t now = now_ms();
		if (st->msg[0] && now >= st->msg_until) {
			st->msg[0] = 0;
			pui_app_request_redraw(st->app);
		}
		if (pshell_config_blur(&st->config) && !st->glass.have_rect && now >= next_glass) {
			if (pui_glass_sync(&st->glass, "polaris-wallpaper", false))
				pui_app_request_redraw(st->app);
			next_glass = now + 150;
		}
		now = now_ms();
		int64_t timeout = 300;
		if (st->msg[0] && st->msg_until - now < timeout)
			timeout = st->msg_until - now;
		if (timeout < 0)
			timeout = 0;
		if (pshell_flow_animating(&st->config) && !pui_app_suspended(st->app)) {
			pui_app_request_redraw(st->app);
			if (timeout > PSHELL_FLOW_FRAME_MS)
				timeout = PSHELL_FLOW_FRAME_MS;
		}
		if (pui_app_iterate(st->app, (int)timeout) < 0)
			break;
	}
	(void)next_msg;
	if (st->app)
		pui_app_destroy(st->app);
	pui_glass_free(&st->glass);
	items_free(st);
	if (st->builtin_thumb)
		cairo_surface_destroy(st->builtin_thumb);
	free(st);
	return 0;
}
