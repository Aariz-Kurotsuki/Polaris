#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"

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

#define CLIP_MAX_ENTRIES 64
#define CLIP_REFRESH_MS 1500

enum {
	CH_ROW = 1,
	CH_CLEAR,
};

struct clip_entry {
	int index;
	size_t len;
	char *text;
};

struct clip_hit {
	double x, y, w, h;
	int kind;
	int arg;
};

struct clip_geom {
	double pad;
	double row_h;
	double gap;
	double list_y;
	double list_h;
	double footer_y;
	double footer_h;
	int visible;
};

struct clip_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	double sc;
	int pref_w, pref_h;

	struct clip_entry entries[CLIP_MAX_ENTRIES];
	int count;
	bool reachable;
	int sel;
	int scroll;
	int hover_hit;

	struct clip_hit hits[CLIP_MAX_ENTRIES + 4];
	int nhits;

	char msg[96];
	int msg_kind; /* 0 info, 1 error */
	int64_t msg_until;
};

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void set_msg(struct clip_state *st, int kind, const char *fmt, ...)
		__attribute__((format(printf, 3, 4)));
static void set_msg(struct clip_state *st, int kind, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(st->msg, sizeof(st->msg), fmt, ap);
	va_end(ap);
	st->msg_kind = kind;
	st->msg_until = now_ms() + 3000;
}

/* ------------------------------------------------------------------ IPC */

static void entries_free(struct clip_state *st) {
	for (int i = 0; i < st->count; i++) {
		free(st->entries[i].text);
		st->entries[i].text = NULL;
	}
	st->count = 0;
}

static void refresh_entries(struct clip_state *st, bool keep_sel) {
	int prev_sel = st->sel;
	entries_free(st);
	int fd = ipc_connect();
	if (fd < 0) {
		st->reachable = false;
		st->sel = 0;
		st->scroll = 0;
		return;
	}
	st->reachable = true;
	if (!ipc_send_line(fd, "clipboard-view")) {
		close(fd);
		st->reachable = false;
		st->sel = 0;
		return;
	}
	struct pollfd pfd = { .fd = fd, .events = POLLIN };
	if (poll(&pfd, 1, 800) > 0) {
		struct ipc_reader r;
		ipc_reader_init(&r, fd);
		char line[4096];
		for (;;) {
			int n = ipc_reader_line(&r, line, sizeof(line));
			if (n < 0)
				break;
			if (strcmp(line, "ok") == 0)
				break;
			if (strcmp(line, "err") == 0 || strncmp(line, "err ", 4) == 0)
				break;
			char *t1 = strchr(line, '\t');
			if (!t1)
				continue;
			*t1 = 0;
			char *t2 = strchr(t1 + 1, '\t');
			if (!t2)
				continue;
			*t2 = 0;
			if (st->count >= CLIP_MAX_ENTRIES)
				continue;
			char *end = NULL;
			long idx = strtol(line, &end, 10);
			if (!end || *end)
				continue;
			unsigned long len = strtoul(t1 + 1, NULL, 10);
			char *text = xstrdup(t2 + 1);
			if (!text)
				continue;
			struct clip_entry *e = &st->entries[st->count++];
			e->index = (int)idx;
			e->len = (size_t)len;
			e->text = text;
		}
	}
	close(fd);
	if (keep_sel && prev_sel >= 0 && prev_sel < st->count)
		st->sel = prev_sel;
	else if (!keep_sel)
		st->sel = 0;
	if (st->sel >= st->count)
		st->sel = st->count > 0 ? st->count - 1 : 0;
	if (st->sel < 0)
		st->sel = 0;
}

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

/* ------------------------------------------------------------------ layout */

static struct clip_geom clip_geom_of(const struct clip_state *st, int width, int height) {
	double sc = st->sc;
	struct clip_geom g;
	g.pad = 16.0 * sc;
	g.row_h = 44.0 * sc;
	g.gap = 6.0 * sc;
	g.footer_h = 50.0 * sc;
	g.list_y = 64.0 * sc;
	g.list_h = (double)height - g.list_y - g.footer_h;
	if (g.list_h < g.row_h)
		g.list_h = g.row_h;
	g.footer_y = (double)height - g.footer_h;
	g.visible = (int)((g.list_h + g.gap) / (g.row_h + g.gap));
	if (g.visible < 1)
		g.visible = 1;
	if (g.visible > CLIP_MAX_ENTRIES)
		g.visible = CLIP_MAX_ENTRIES;
	(void)width;
	return g;
}

static void clamp_scroll(struct clip_state *st, const struct clip_geom *g) {
	int max_scroll = st->count > g->visible ? st->count - g->visible : 0;
	if (st->scroll > max_scroll)
		st->scroll = max_scroll;
	if (st->scroll < 0)
		st->scroll = 0;
	if (st->sel < 0)
		st->sel = 0;
	if (st->sel >= st->count)
		st->sel = st->count > 0 ? st->count - 1 : 0;
	/* Only force the selection into view when it moved outside the window, so
	 * free wheel scrolling is not snapped back on the next frame. */
	if (st->sel < st->scroll)
		st->scroll = st->sel;
	if (st->sel >= st->scroll + g->visible)
		st->scroll = st->sel - g->visible + 1;
	if (st->scroll > max_scroll)
		st->scroll = max_scroll;
	if (st->scroll < 0)
		st->scroll = 0;
}

static void reveal_sel(struct clip_state *st, const struct clip_geom *g) {
	if (st->sel < st->scroll)
		st->scroll = st->sel;
	if (st->sel >= st->scroll + g->visible)
		st->scroll = st->sel - g->visible + 1;
}

/* ------------------------------------------------------------------ drawing */

static void add_hit(struct clip_state *st, int kind, int arg,
		double x, double y, double w, double h) {
	if (st->nhits >= (int)(sizeof(st->hits) / sizeof(st->hits[0])))
		return;
	struct clip_hit *hit = &st->hits[st->nhits++];
	hit->kind = kind;
	hit->arg = arg;
	hit->x = x;
	hit->y = y;
	hit->w = w;
	hit->h = h;
}

static void fill_tinted(cairo_t *cr, uint32_t color, double alpha) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void draw_clip(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct clip_state *st = user;
	if (width <= 0 || height <= 0)
		return;
	st->nhits = 0;
	double sc = st->sc;
	const char *font = st->config.font[0] ? st->config.font : "Sans 10";
	struct clip_geom g = clip_geom_of(st, width, height);
	clamp_scroll(st, &g);
	int n = st->count;

	/* Card background with rounded corners. */
	double radius = 12.0 * sc;
	pui_rgba(cr, st->theme.bg);
	pui_rrect(cr, 0, 0, width, height, radius);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, 0.5 * sc, 0.5 * sc, width - sc, height - sc, radius);
	cairo_stroke(cr);

	double pad = g.pad;
	pui_draw_text(cr, font, sc * 1.25, "Clipboard history", pad, 10.0 * sc,
		width - 2.0 * pad, 30.0 * sc, st->theme.fg, 0, true);
	char sub[96];
	if (!st->reachable)
		snprintf(sub, sizeof(sub), "Compositor not reachable");
	else if (n == 0)
		snprintf(sub, sizeof(sub), "History is empty");
	else
		snprintf(sub, sizeof(sub), "%d %s · newest first", n, n == 1 ? "entry" : "entries");
	pui_draw_text(cr, font, sc * 0.82, sub, pad, 39.0 * sc,
		width - 2.0 * pad, 20.0 * sc, st->theme.fg_dim, 0, true);

	if (n == 0) {
		pui_draw_text(cr, font, sc, st->reachable ? "Nothing copied yet" : "No connection to Polaris",
			pad, g.list_y + g.list_h / 2.0 - 30.0 * sc, width - 2.0 * pad, 24.0 * sc,
			st->theme.fg, 1, true);
		pui_draw_text(cr, font, sc * 0.85,
			st->reachable ? "Copy some text and it will appear here."
				: "Is the compositor running?",
			pad, g.list_y + g.list_h / 2.0, width - 2.0 * pad, 24.0 * sc,
			st->theme.fg_dim, 1, true);
	} else {
		for (int row = 0; row < g.visible; row++) {
			int i = st->scroll + row;
			if (i >= n)
				break;
			double rx = pad;
			double ry = g.list_y + (double)row * (g.row_h + g.gap);
			double rw = (double)width - 2.0 * pad;
			double rad = 8.0 * sc;
			int hit_idx = st->nhits;
			add_hit(st, CH_ROW, i, rx, ry, rw, g.row_h);
			bool selected = (i == st->sel);
			bool hover = (st->hover_hit == hit_idx);
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, rx, ry, rw, g.row_h, rad);
			cairo_fill(cr);
			if (hover) {
				fill_tinted(cr, st->theme.selection, 0.9);
				pui_rrect(cr, rx, ry, rw, g.row_h, rad);
				cairo_fill(cr);
			}
			if (selected) {
				pui_rgba(cr, st->theme.accent);
				cairo_set_line_width(cr, 1.4 * sc);
				pui_rrect(cr, rx + 0.5 * sc, ry + 0.5 * sc, rw - sc, g.row_h - sc, rad);
				cairo_stroke(cr);
			}
			char meta[40];
			snprintf(meta, sizeof(meta), "%zu %s", st->entries[i].len,
				st->entries[i].len == 1 ? "char" : "chars");
			double meta_w = 74.0 * sc;
			pui_draw_text(cr, font, sc * 0.75, meta, rx + rw - meta_w - 12.0 * sc, ry,
				meta_w, g.row_h, st->theme.fg_dim, 2, false);
			const char *preview = st->entries[i].text[0] ? st->entries[i].text : "(blank)";
			pui_draw_text(cr, font, sc, preview, rx + 14.0 * sc, ry,
				rw - meta_w - 36.0 * sc, g.row_h,
				st->entries[i].text[0] ? st->theme.fg : st->theme.fg_dim, 0, true);
		}
	}

	/* Footer: hint/status on the left, Clear all on the right. */
	double bw = 100.0 * sc, bh = 32.0 * sc;
	double bx = (double)width - pad - bw;
	double by = g.footer_y + (g.footer_h - bh) / 2.0 - 2.0 * sc;
	int clear_idx = st->nhits;
	add_hit(st, CH_CLEAR, 0, bx, by, bw, bh);
	bool can_clear = n > 0 && st->reachable;
	bool chov = (st->hover_hit == clear_idx) && can_clear;
	pui_rgba(cr, chov ? st->theme.selection : st->theme.bg_alt);
	pui_rrect(cr, bx, by, bw, bh, 8.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, chov ? st->theme.accent : st->theme.border);
	cairo_set_line_width(cr, (chov ? 1.3 : 1.0) * sc);
	pui_rrect(cr, bx + 0.5 * sc, by + 0.5 * sc, bw - sc, bh - sc, 8.0 * sc);
	cairo_stroke(cr);
	pui_draw_text(cr, font, sc * 0.88, "Clear all", bx, by, bw, bh,
		can_clear ? st->theme.fg : st->theme.fg_dim, 1, false);

	const char *hint = "Up/Down · Enter copies · Esc closes";
	uint32_t hint_color = st->theme.fg_dim;
	if (st->msg[0]) {
		hint = st->msg;
		hint_color = st->msg_kind == 1 ? st->theme.urgent : st->theme.accent;
	}
	pui_draw_text(cr, font, sc * 0.78, hint, pad, g.footer_y,
		bx - pad - 8.0 * sc, g.footer_h, hint_color, 0, true);
}

/* ------------------------------------------------------------------ input */

static int hit_at(const struct clip_state *st, double px, double py) {
	for (int i = st->nhits - 1; i >= 0; i--) {
		const struct clip_hit *h = &st->hits[i];
		if (px >= h->x && px < h->x + h->w && py >= h->y && py < h->y + h->h)
			return i;
	}
	return -1;
}

static void copy_row(struct clip_state *st, int row) {
	if (row < 0 || row >= st->count)
		return;
	char line[64];
	snprintf(line, sizeof(line), "clipboard-set %d", st->entries[row].index);
	if (ipc_request_ok(line)) {
		pui_app_quit(st->app);
		return;
	}
	if (!st->reachable)
		set_msg(st, 1, "Compositor not reachable");
	else
		set_msg(st, 1, "Could not copy that entry");
	pui_app_request_redraw(st->app);
}

static void clear_history(struct clip_state *st) {
	if (st->count == 0)
		return;
	if (!ipc_request_ok("clipboard-clear")) {
		set_msg(st, 1, "Could not clear history");
		pui_app_request_redraw(st->app);
		return;
	}
	refresh_entries(st, false);
	st->hover_hit = -1;
	set_msg(st, 0, "History cleared");
	pui_app_request_redraw(st->app);
}

static void set_sel(struct clip_state *st, int sel) {
	int w = pui_app_width(st->app);
	int h = pui_app_height(st->app);
	if (w <= 0 || h <= 0)
		return;
	struct clip_geom g = clip_geom_of(st, w, h);
	if (st->count <= 0)
		return;
	if (sel < 0)
		sel = 0;
	if (sel >= st->count)
		sel = st->count - 1;
	if (sel == st->sel)
		return;
	st->sel = sel;
	reveal_sel(st, &g);
	pui_app_request_redraw(st->app);
}

static void clip_pointer_motion(struct pui_app *app, double px, double py, void *user) {
	(void)app;
	struct clip_state *st = user;
	int idx = hit_at(st, px, py);
	if (idx != st->hover_hit) {
		st->hover_hit = idx;
		pui_app_request_redraw(st->app);
	}
}

static void clip_pointer_leave(struct pui_app *app, void *user) {
	struct clip_state *st = user;
	if (st->hover_hit != -1) {
		st->hover_hit = -1;
		pui_app_request_redraw(app);
	}
}

static void clip_pointer_button(struct pui_app *app, double px, double py,
		uint32_t button, bool pressed, void *user) {
	(void)app;
	struct clip_state *st = user;
	if (!pressed || button != BTN_LEFT)
		return;
	int idx = hit_at(st, px, py);
	if (idx < 0)
		return;
	const struct clip_hit *h = &st->hits[idx];
	if (h->kind == CH_ROW) {
		st->sel = h->arg;
		copy_row(st, h->arg);
	} else if (h->kind == CH_CLEAR) {
		clear_history(st);
	}
}

static void clip_pointer_axis(struct pui_app *app, double px, double py,
		uint32_t axis, double value, void *user) {
	(void)px;
	(void)py;
	struct clip_state *st = user;
	if (axis != 0 || value == 0.0)
		return;
	int w = pui_app_width(app);
	int h = pui_app_height(app);
	if (w <= 0 || h <= 0)
		return;
	struct clip_geom g = clip_geom_of(st, w, h);
	int max_scroll = st->count > g.visible ? st->count - g.visible : 0;
	int step = value > 0 ? -1 : 1;
	int ns = st->scroll + step;
	if (ns < 0)
		ns = 0;
	if (ns > max_scroll)
		ns = max_scroll;
	if (ns != st->scroll) {
		st->scroll = ns;
		pui_app_request_redraw(app);
	}
}

static void clip_key(struct pui_app *app, xkb_keysym_t sym, const char *text,
		uint32_t mods, bool pressed, void *user) {
	(void)text;
	(void)mods;
	struct clip_state *st = user;
	if (!pressed)
		return;
	switch (sym) {
	case XKB_KEY_Escape:
		pui_app_quit(app);
		break;
	case XKB_KEY_Up:
		if (st->count > 0)
			set_sel(st, st->sel - 1 < 0 ? st->count - 1 : st->sel - 1);
		break;
	case XKB_KEY_Down:
		if (st->count > 0)
			set_sel(st, st->sel + 1 >= st->count ? 0 : st->sel + 1);
		break;
	case XKB_KEY_Home:
		set_sel(st, 0);
		break;
	case XKB_KEY_End:
		set_sel(st, st->count - 1);
		break;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		copy_row(st, st->sel);
		break;
	default:
		break;
	}
}

static void clip_configure(struct pui_app *app, int width, int height, void *user) {
	(void)width;
	(void)height;
	struct clip_state *st = user;
	(void)st;
	pui_app_request_redraw(app);
}

static void clip_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static const struct pui_callbacks clip_callbacks = {
	.draw = draw_clip,
	.pointer_motion = clip_pointer_motion,
	.pointer_button = clip_pointer_button,
	.pointer_axis = clip_pointer_axis,
	.pointer_leave = clip_pointer_leave,
	.key = clip_key,
	.configure = clip_configure,
	.closed = clip_closed,
};

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-clip %s\n", POLARIS_VERSION);
			return 0;
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf("Usage: polaris-clip [--version]\n");
			return 0;
		}
	}
	struct clip_state *st = xcalloc(1, sizeof(*st));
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
	if (!ptheme_load(&st->theme, st->config.theme))
		ptheme_load(&st->theme, "polestar");

	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	st->sc = sc;
	st->pref_w = (int)lround(420.0 * sc);
	st->pref_h = (int)lround(480.0 * sc);
	refresh_entries(st, false);

	st->app = pui_app_create("polaris-clip", "Clipboard",
		st->pref_w, st->pref_h, &clip_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-clip: cannot create Wayland window");
		entries_free(st);
		free(st);
		return 1;
	}
	pui_app_request_redraw(st->app);
	signal(SIGPIPE, SIG_IGN);
	int64_t next_refresh = now_ms() + CLIP_REFRESH_MS;
	while (!pui_app_should_quit(st->app)) {
		int64_t now = now_ms();
		bool redraw = false;
		if (st->msg[0] && now >= st->msg_until) {
			st->msg[0] = 0;
			redraw = true;
		}
		if (now >= next_refresh) {
			refresh_entries(st, true);
			next_refresh = now + CLIP_REFRESH_MS;
			redraw = true;
		}
		if (redraw)
			pui_app_request_redraw(st->app);
		now = now_ms();
		int64_t timeout = next_refresh - now;
		if (st->msg[0] && st->msg_until - now < timeout)
			timeout = st->msg_until - now;
		if (timeout < 0)
			timeout = 0;
		if (timeout > 500)
			timeout = 500;
		if (pui_app_iterate(st->app, (int)timeout) < 0)
			break;
	}
	if (st->app)
		pui_app_destroy(st->app);
	entries_free(st);
	free(st);
	return 0;
}