#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "state.h"
#include "theme.h"
#include "desktop.h"
#include "ipc.h"
#include "icons.h"
#include "shellstyle.h"

#include <ctype.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pwd.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#define L_MAX_RESULTS 256
#define L_MAX_PINS 32
#define L_MAX_RECENT 4
#define L_ID_LEN 256
#define L_QUERY_LEN 128
#define L_SETTINGS_ID "polaris-settings.desktop"
#define L_SETTINGS_NAME "Settings"

struct pin_hit {
	double x, y, w, h;
	int index;
};

struct power_hit {
	double x, y, w, h;
	int action;
};

struct recent_hit {
	double x, y, w, h;
	int index;
};

struct ctx_hit {
	double x, y, w, h;
	int action;
};

enum l_req_kind {
	L_REQ_NONE = 0,
	L_REQ_PINS,
	L_REQ_LAUNCH,
	L_REQ_PIN,
	L_REQ_DRAG_ARM,
	L_REQ_POWER,
};

struct launcher_state {
	bool data_loaded;
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	struct pui_glass glass;
	struct pui_icon_cache *icons;
	struct desktop_list desktops;
	bool menu;
	char query[L_QUERY_LEN];
	int results[L_MAX_RESULTS];
	int nresults;
	int selected;
	int scroll_top;
	int hover;

	char pins[L_MAX_PINS][L_ID_LEN];
	int npins;
	struct pin_hit pin_hits[L_MAX_PINS];
	int npin_hits;
	struct power_hit power_hits[4];
	int npower_hits;
	int hover_pin;
	int hover_power;

	/* Recent items (most recent first) shown in the Nova start menu. */
	char recent[L_MAX_RECENT][L_ID_LEN];
	int nrecent;
	struct recent_hit recent_hits[L_MAX_RECENT];
	int nrecent_hits;
	int hover_recent;

	/* Nova right-click context menu for an application item. */
	bool ctx_open;
	char ctx_id[L_ID_LEN];
	char ctx_name[96];
	double ctx_ax, ctx_ay;
	double ctx_x, ctx_y, ctx_w, ctx_h;
	int ctx_hover;
	struct ctx_hit ctx_hits[2];
	int nctx_hits;

	/* Nova left press waiting to become a click or a drag-to-taskbar pin. */
	bool drag_pending;
	char drag_id[L_ID_LEN];
	double drag_press_x, drag_press_y;

	/* Nova footer user chip bounds. */
	double user_x, user_y, user_w, user_h;

	/* Layout of the last painted frame, in logical pixels. */
	double list_x, list_y, list_w, row_h;
	int vis_rows;

	char message[160];
	bool message_ok;

	/* Inline calculator result for the current arithmetic query. */
	char calc_result[64];
	bool calc_valid;
	double calc_x, calc_y, calc_w, calc_h;

	/* Config file path plus the stat signature of the last load, so the
	 * configure handler only re-reads config/theme when the file changed. */
	char *cfgpath;
	bool cfg_stat_valid;
	dev_t cfg_dev;
	ino_t cfg_ino;
	off_t cfg_size;
	struct timespec cfg_mtime;

	/* Synthetic "Settings" entry added when no desktop file provides one. */
	bool settings_synthetic;
	char settings_exec[512];

	/* Asynchronous compositor IPC: at most one request is in flight, watched
	 * by the UI event loop through pui_app_set_extra_fd. Clicking, redrawing
	 * and typing never wait for a reply or a timeout. */
	int req_fd;
	struct ipc_reader req_reader;
	int req_kind;
	int64_t req_deadline_ms;
	bool req_pin_want;
	char req_id[L_ID_LEN];
	char req_name[96];
	double req_press_x, req_press_y;
	/* Left button was released while a drag-arm request was still in flight;
	 * treat it as a click once the reply arrives. */
	bool drag_released;
};

static bool cfg_stat(const char *path, struct stat *st) {
	return path && path[0] && stat(path, st) == 0 && S_ISREG(st->st_mode);
}

static bool cfg_same(const struct launcher_state *st, const struct stat *now) {
	return st->cfg_stat_valid && st->cfg_dev == now->st_dev && st->cfg_ino == now->st_ino &&
		st->cfg_size == now->st_size && st->cfg_mtime.tv_sec == now->st_mtim.tv_sec &&
		st->cfg_mtime.tv_nsec == now->st_mtim.tv_nsec;
}

/* Loads config and derived theme. With only_if_changed the disk is only touched
 * when the config file appeared, vanished or changed since the last load. */
static void reload_config(struct launcher_state *st, bool only_if_changed) {
	struct stat sb;
	bool have = cfg_stat(st->cfgpath, &sb);
	if (only_if_changed) {
		if (have && cfg_same(st, &sb))
			return;
		if (!have && !st->cfg_stat_valid)
			return;
	}
	pconfig_defaults(&st->config);
	if (st->cfgpath)
		pconfig_load(&st->config, st->cfgpath);
	ptheme_load_shell_config(&st->theme, &st->config);
	if (have) {
		st->cfg_dev = sb.st_dev;
		st->cfg_ino = sb.st_ino;
		st->cfg_size = sb.st_size;
		st->cfg_mtime = sb.st_mtim;
		st->cfg_stat_valid = true;
	} else {
		st->cfg_stat_valid = false;
	}
}

static double ui_scale(const struct launcher_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

/* Effective start-menu style, mirroring start_menu_is_nova() in the compositor:
 * "nova" is the default Menu 11 layout; "auto" picks Nova when the taskbar is
 * at the bottom, Orbit otherwise. */
static bool start_menu_nova(const struct launcher_state *st) {
	if (!st || !st->menu)
		return false;
	if (strcmp(st->config.start_menu_style, "nova") == 0)
		return true;
	if (strcmp(st->config.start_menu_style, "orbit") == 0)
		return false;
	return strcmp(st->config.bar_position, "bottom") == 0;
}

static const char *entry_name(const struct desktop_entry *e) {
	if (!e)
		return "";
	if (e->name && *e->name)
		return e->name;
	return e->id ? e->id : "";
}

static void id_display(const char *id, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!id)
		return;
	size_t n = strlen(id);
	if (n > 8 && strcmp(id + n - 8, ".desktop") == 0)
		n -= 8;
	if (n >= cap)
		n = cap - 1;
	memcpy(out, id, n);
	out[n] = 0;
}

/* ------------------------------------------------------------------ calculator */

struct calc_parser {
	const char *p;
	bool err;
};

static void calc_skip(struct calc_parser *c) {
	while (*c->p == ' ' || *c->p == '\t')
		c->p++;
}

static double calc_expr(struct calc_parser *c);

static double calc_primary(struct calc_parser *c) {
	calc_skip(c);
	if (*c->p == '(') {
		c->p++;
		double v = calc_expr(c);
		calc_skip(c);
		if (*c->p != ')') {
			c->err = true;
			return 0.0;
		}
		c->p++;
		return v;
	}
	if (!(isdigit((unsigned char)*c->p) || *c->p == '.')) {
		c->err = true;
		return 0.0;
	}
	char *end = NULL;
	errno = 0;
	double v = strtod(c->p, &end);
	if (end == c->p || !isfinite(v)) {
		c->err = true;
		return 0.0;
	}
	c->p = end;
	return v;
}

static double calc_power(struct calc_parser *c) {
	calc_skip(c);
	if (*c->p == '+' || *c->p == '-') {
		char op = *c->p++;
		double v = calc_power(c);
		return op == '-' ? -v : v;
	}
	double base = calc_primary(c);
	calc_skip(c);
	if (*c->p == '^') {
		c->p++;
		double e = calc_power(c);
		if (c->err) return 0.0;
		double r = pow(base, e);
		if (!isfinite(r)) {
			c->err = true;
			return 0.0;
		}
		return r;
	}
	return base;
}

static double calc_term(struct calc_parser *c) {
	double v = calc_power(c);
	while (!c->err) {
		calc_skip(c);
		char op = *c->p;
		if (op != '*' && op != '/' && op != '%')
			break;
		c->p++;
		double r = calc_power(c);
		if (c->err)
			break;
		if ((op == '/' || op == '%') && r == 0.0) {
			c->err = true;
			break;
		}
		if (op == '*')
			v *= r;
		else if (op == '/')
			v /= r;
		else
			v = fmod(v, r);
		if (!isfinite(v)) {
			c->err = true;
			break;
		}
	}
	return v;
}

static double calc_expr(struct calc_parser *c) {
	double v = calc_term(c);
	while (!c->err) {
		calc_skip(c);
		char op = *c->p;
		if (op != '+' && op != '-')
			break;
		c->p++;
		double r = calc_term(c);
		if (c->err)
			break;
		v = op == '+' ? v + r : v - r;
		if (!isfinite(v)) {
			c->err = true;
			break;
		}
	}
	return v;
}

/* Evaluates a pure arithmetic expression. Returns false for ordinary search
 * text (no operator), syntax errors, division by zero or non-finite results. */
static bool calc_try(const char *q, double *out) {
	if (!q || !*q)
		return false;
	bool has_op = false;
	for (const char *p = q; *p; p++) {
		char ch = *p;
		if (ch == '+' || ch == '-' || ch == '*' || ch == '/' || ch == '%' ||
				ch == '^' || ch == '(')
			has_op = true;
		else if (!(isdigit((unsigned char)ch) || ch == '.' || ch == ')' ||
				ch == ' ' || ch == '\t'))
			return false;
	}
	if (!has_op)
		return false;
	struct calc_parser c = { .p = q, .err = false };
	double v = calc_expr(&c);
	calc_skip(&c);
	if (c.err || *c.p != 0 || !isfinite(v))
		return false;
	if (fabs(v) < 1e-12)
		v = 0.0;
	*out = v;
	return true;
}

static void calc_update(struct launcher_state *st) {
	st->calc_valid = false;
	st->calc_result[0] = 0;
	if (!st->config.launcher_calculator)
		return;
	double v = 0.0;
	if (!calc_try(st->query, &v))
		return;
	snprintf(st->calc_result, sizeof(st->calc_result), "%.10g", v);
	st->calc_valid = true;
}

/* Sends the displayed result to the Wayland clipboard via wl-copy. The child
 * gets the result on stdin; we never wait for the clipboard owner to exit. */
static void copy_calc_result(struct pui_app *app, struct launcher_state *st) {
	if (!st->calc_valid || !st->calc_result[0]) {
		pui_app_quit(app);
		return;
	}
	int fds[2];
	if (pipe(fds) == 0) {
		pid_t pid = fork();
		if (pid == 0) {
			dup2(fds[0], STDIN_FILENO);
			close(fds[0]);
			close(fds[1]);
			execlp("wl-copy", "wl-copy", (char *)NULL);
			_exit(127);
		}
		close(fds[0]);
		if (pid > 0) {
			const char *s = st->calc_result;
			size_t len = strlen(s);
			size_t off = 0;
			while (off < len) {
				ssize_t n = write(fds[1], s + off, len - off);
				if (n < 0) {
					if (errno == EINTR)
						continue;
					break;
				}
				off += (size_t)n;
			}
		}
		close(fds[1]);
	}
	pui_app_quit(app);
}

static void refresh_results(struct launcher_state *st, bool reset_selection) {
	calc_update(st);
	st->nresults = desktop_search(&st->desktops, st->query, st->results, L_MAX_RESULTS);
	if (st->nresults < 0)
		st->nresults = 0;
	if (reset_selection)
		st->selected = st->nresults > 0 ? 0 : -1;
	if (st->nresults == 0)
		st->selected = -1;
	else if (st->selected < 0)
		st->selected = 0;
	else if (st->selected >= st->nresults)
		st->selected = st->nresults - 1;
	if (st->selected >= 0) {
		if (st->selected < st->scroll_top)
			st->scroll_top = st->selected;
		if (st->vis_rows > 0 && st->selected >= st->scroll_top + st->vis_rows)
			st->scroll_top = st->selected - st->vis_rows + 1;
	}
	if (st->scroll_top < 0)
		st->scroll_top = 0;
	st->hover = -1;
}

/* ------------------------------------------------------------------ async IPC */

/* Pending compositor requests time out instead of hanging the UI. Replies are
 * normally immediate (the compositor no longer blocks in its own IPC), so this
 * only covers a wedged or vanished compositor. */
#define L_REQ_TIMEOUT_MS 1500

static void launch_desktop(struct launcher_state *st, const char *id);

static int64_t l_now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void req_drop(struct launcher_state *st) {
	if (!st)
		return;
	if (st->req_fd >= 0)
		close(st->req_fd);
	st->req_fd = -1;
	st->req_kind = L_REQ_NONE;
	st->req_deadline_ms = 0;
	if (st->app)
		pui_app_set_extra_fd(st->app, -1, NULL, NULL);
}

static bool action_busy(const struct launcher_state *st) {
	return st && st->req_kind != L_REQ_NONE && st->req_kind != L_REQ_PINS;
}

static void req_extra_cb(void *user);

static bool req_send(struct launcher_state *st, int kind, const char *fmt, ...)
	__attribute__((format(printf, 3, 4)));
static bool req_send(struct launcher_state *st, int kind, const char *fmt, ...) {
	if (!st || !st->app)
		return false;
	if (st->req_fd >= 0)
		req_drop(st);
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	va_list ap;
	va_start(ap, fmt);
	char *body = xvasprintf(fmt, ap);
	va_end(ap);
	bool sent = body && ipc_send_line(fd, "%s", body);
	free(body);
	if (!sent || !set_nonblock(fd)) {
		close(fd);
		return false;
	}
	st->req_fd = fd;
	ipc_reader_init(&st->req_reader, fd);
	st->req_kind = kind;
	st->req_deadline_ms = l_now_ms() + L_REQ_TIMEOUT_MS;
	pui_app_set_extra_fd(st->app, fd, req_extra_cb, st);
	return true;
}

static void fetch_pins(struct launcher_state *st);

static void req_complete(struct launcher_state *st, bool ok, const char *err) {
	int kind = st ? st->req_kind : L_REQ_NONE;
	if (!st || kind == L_REQ_NONE)
		return;
	char id[L_ID_LEN];
	snprintf(id, sizeof(id), "%s", st->req_id);
	char name[96];
	snprintf(name, sizeof(name), "%s", st->req_name);
	bool pin_want = st->req_pin_want;
	double px = st->req_press_x, py = st->req_press_y;
	bool was_released = st->drag_released;
	req_drop(st);
	switch (kind) {
	case L_REQ_PINS:
		/* Pins were parsed line by line as they arrived. */
		refresh_results(st, false);
		if (st->app)
			pui_app_request_redraw(st->app);
		break;
	case L_REQ_LAUNCH:
		if (ok) {
			if (st->app)
				pui_app_quit(st->app);
		} else {
			snprintf(st->message, sizeof(st->message), "%.150s",
				err && *err ? err : "Could not launch");
			st->message_ok = false;
			if (st->app)
				pui_app_request_redraw(st->app);
		}
		break;
	case L_REQ_PIN:
		if (ok) {
			if (pin_want)
				snprintf(st->message, sizeof(st->message), "Pinned %.80s to taskbar", name);
			else
				snprintf(st->message, sizeof(st->message), "Unpinned %.80s", name);
			st->message_ok = true;
			/* Refresh the pin list in the background. */
			if (st->menu)
				fetch_pins(st);
		} else {
			snprintf(st->message, sizeof(st->message), "%.120s",
				err && *err ? err : (pin_want ? "Could not pin" : "Could not unpin"));
			st->message_ok = false;
		}
		if (st->app)
			pui_app_request_redraw(st->app);
		break;
	case L_REQ_DRAG_ARM:
		st->drag_released = false;
		if (!ok || was_released) {
			/* Cannot arm a drag, or the button was released before the
			 * reply arrived: treat the press as a plain click launch. */
			launch_desktop(st, id);
		} else {
			st->drag_pending = true;
			snprintf(st->drag_id, sizeof(st->drag_id), "%s", id);
			st->drag_press_x = px;
			st->drag_press_y = py;
			if (st->app)
				pui_app_request_redraw(st->app);
		}
		break;
	case L_REQ_POWER:
		if (ok) {
			if (st->app)
				pui_app_quit(st->app);
		} else {
			snprintf(st->message, sizeof(st->message), "%.150s",
				err && *err ? err : "Could not run power action");
			st->message_ok = false;
			if (st->app)
				pui_app_request_redraw(st->app);
		}
		break;
	default:
		break;
	}
}

/* Parses one "pins id,id,..." reply line into st->pins. */
static void parse_pins_line(struct launcher_state *st, char *p) {
	while (*p == ' ')
		p++;
	while (*p && st->npins < L_MAX_PINS) {
		char *comma = strchr(p, ',');
		if (comma)
			*comma = 0;
		while (*p == ' ')
			p++;
		size_t len = strlen(p);
		while (len > 0 && p[len - 1] == ' ')
			p[--len] = 0;
		if (len > 0 && len < L_ID_LEN)
			snprintf(st->pins[st->npins++], L_ID_LEN, "%.*s", L_ID_LEN - 1, p);
		if (!comma)
			break;
		p = comma + 1;
	}
}

static void req_extra_cb(void *user) {
	struct launcher_state *st = user;
	if (!st || st->req_fd < 0)
		return;
	char line[4096];
	for (;;) {
		int n = ipc_reader_line(&st->req_reader, line, sizeof(line));
		if (n == -1) {
			req_complete(st, false, "no reply from Polaris");
			return;
		}
		if (n == -2) {
			req_complete(st, false, "reply too long");
			return;
		}
		if (n == 0)
			return; /* partial line; wait for more data */
		if (st->req_kind == L_REQ_PINS && strncmp(line, "pins", 4) == 0 &&
				(line[4] == ' ' || line[4] == 0)) {
			parse_pins_line(st, line + 4);
			continue;
		}
		if (strcmp(line, "ok") == 0) {
			req_complete(st, true, NULL);
			return;
		}
		if (strncmp(line, "err", 3) == 0 && (line[3] == ' ' || line[3] == 0)) {
			req_complete(st, false, line[4] ? line + 4 : NULL);
			return;
		}
	}
}

/* Asks the compositor for the pin list without blocking; the reply fills
 * st->pins in req_extra_cb and the list repaints when it is complete. */
static void fetch_pins(struct launcher_state *st) {
	if (!st || !st->menu || !st->app)
		return;
	if (action_busy(st))
		return;
	st->npins = 0;
	(void)req_send(st, L_REQ_PINS, "pinned");
}

static void fetch_recent(struct launcher_state *st) {
	st->nrecent = 0;
	if (!st->menu)
		return;
	struct pinned_list rec;
	if (!recent_load(&rec))
		return;
	for (int i = 0; i < rec.count && st->nrecent < L_MAX_RECENT; i++) {
		const char *id = rec.ids[i];
		if (!id || !*id || !desktop_list_find(&st->desktops, id))
			continue;
		snprintf(st->recent[st->nrecent++], L_ID_LEN, "%s", id);
	}
	pinned_list_free(&rec);
}

static void launch_desktop(struct launcher_state *st, const char *id) {
	if (!st || !id || !*id)
		return;
	if (action_busy(st))
		return;
	st->message[0] = 0;
	/* The synthetic Settings entry has no .desktop file for the compositor to
	 * resolve, so start its executable directly; everything else keeps using
	 * the regular desktop-entry path. */
	bool synthetic = st->settings_synthetic && st->settings_exec[0] &&
		strcmp(id, L_SETTINGS_ID) == 0;
	bool sent = synthetic
		? req_send(st, L_REQ_LAUNCH, "spawn %s", st->settings_exec)
		: req_send(st, L_REQ_LAUNCH, "spawn-desktop %s", id);
	if (!sent) {
		snprintf(st->message, sizeof(st->message), "Cannot reach Polaris");
		st->message_ok = false;
		if (st->app)
			pui_app_request_redraw(st->app);
	}
}

/* Whether the desktop id matches an entry in the pinned list, tolerating a
 * missing or present ".desktop" suffix on either side. */
static bool app_is_pinned(const struct launcher_state *st, const char *id) {
	if (!st || !id || !*id)
		return false;
	size_t li = strlen(id);
	for (int i = 0; i < st->npins; i++) {
		const char *p = st->pins[i];
		if (strcmp(p, id) == 0)
			return true;
		size_t lp = strlen(p);
		if (li + 8 == lp && strncmp(p, id, li) == 0 &&
				strcmp(p + li, ".desktop") == 0)
			return true;
		if (lp + 8 == li && strncmp(id, p, lp) == 0 &&
				strcmp(id + lp, ".desktop") == 0)
			return true;
	}
	return false;
}

static void app_display_name(struct launcher_state *st, const char *id,
		char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	struct desktop_entry *e = desktop_list_find(&st->desktops, id);
	const char *label = entry_name(e);
	if (e && label && *label) {
		snprintf(out, cap, "%.*s", (int)cap - 1, label);
		return;
	}
	char buf[L_ID_LEN];
	id_display(id, buf, sizeof(buf));
	snprintf(out, cap, "%.*s", (int)cap - 1, buf);
}

/* ------------------------------------------------------------------ power footer */

static bool entry_is_settings(const struct desktop_entry *e);

static const char *const power_action_ids[4] = { "logout", "suspend", "reboot", "poweroff" };
static const char *const power_action_labels[4] = { "Log out", "Suspend", "Reboot", "Power off" };

static void run_power(struct launcher_state *st, int action) {
	if (!st || action < 0 || action >= 4)
		return;
	if (action_busy(st))
		return;
	st->message[0] = 0;
	/* Ask the compositor to show its centred power confirmation card; the
	 * action only runs when the user activates Confirm there. */
	if (!req_send(st, L_REQ_POWER, "power %s --ask", power_action_ids[action])) {
		snprintf(st->message, sizeof(st->message), "Cannot reach Polaris");
		st->message_ok = false;
		if (st->app)
			pui_app_request_redraw(st->app);
	}
}

/* ------------------------------------------------------------------ drawing */

static void badge_letter_of(const char *name, char out[8]) {
	snprintf(out, 8, "?");
	if (!name || !*name)
		return;
	unsigned char c0 = (unsigned char)name[0];
	size_t cl = c0 < 0x80 ? 1 : ((c0 & 0xE0) == 0xC0 ? 2 : ((c0 & 0xF0) == 0xE0 ? 3 : 4));
	if (cl > strlen(name))
		return;
	memcpy(out, name, cl);
	out[cl] = 0;
	if (c0 >= 'a' && c0 <= 'z')
		out[0] = (char)(c0 - 'a' + 'A');
}

/* Draws the desktop entry's real application icon centred at cx,cy with a
 * logical edge of size. Returns false when the entry has no icon or the icon
 * theme cannot supply one, so callers keep the letter badge fallback. */
static bool launcher_draw_app_icon(struct launcher_state *st, cairo_t *cr,
		const struct desktop_entry *e, double cx, double cy, double size) {
	if (!st || !st->icons || !e || !e->icon || !e->icon[0] || size <= 0.0)
		return false;
	double asc = st->app ? pui_app_scale(st->app) : 1.0;
	int px = (int)ceil(size * asc - 0.5);
	if (px < 8)
		px = 8;
	cairo_surface_t *ic = pui_icon_cache_get(st->icons, e->icon, px);
	if (!ic)
		return false;
	int iw = cairo_image_surface_get_width(ic);
	int ih = cairo_image_surface_get_height(ic);
	if (iw <= 0 || ih <= 0)
		return false;
	double k = size / (double)(iw > ih ? iw : ih);
	double dw = iw * k, dh = ih * k;
	cairo_save(cr);
	cairo_translate(cr, cx - dw / 2.0, cy - dh / 2.0);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, ic, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
	return true;
}

/* Nova left column: pinned applications in a compact grid. Returns the y after
 * the grid. */
static double nova_draw_pins(struct launcher_state *st, cairo_t *cr, const char *font,
		double sc, double x, double y, double w, int max_shown) {
	double header_h = 18.0 * sc;
	char hdr[64];
	if (st->npins > max_shown)
		snprintf(hdr, sizeof(hdr), "Pinned (%d)", st->npins);
	else
		snprintf(hdr, sizeof(hdr), "Pinned");
	pui_draw_text(cr, font, sc * 0.82, hdr, x + 2.0 * sc, y,
		w - 4.0 * sc, 16.0 * sc, st->theme.fg_dim, 0, true);
	y += header_h;

	int cols = 4;
	double tgap = 7.0 * sc;
	double th = 52.0 * sc;
	double tw = (w - (double)(cols - 1) * tgap) / (double)cols;
	int shown = st->npins < max_shown ? st->npins : max_shown;
	if (shown <= 0) {
		pui_draw_text(cr, font, sc * 0.82, "No pinned applications",
			x + 2.0 * sc, y, w - 4.0 * sc, th * 0.5,
			st->theme.fg_dim, 0, true);
		return y + th * 0.5 + 6.0 * sc;
	}
	if (tw < 20.0 * sc)
		return y;
	int rows = (shown + cols - 1) / cols;
	double badge = 22.0 * sc;
	for (int i = 0; i < shown; i++) {
		int rr = i / cols;
		int cc = i % cols;
		double px = x + (double)cc * (tw + tgap);
		double py = y + (double)rr * (th + 5.0 * sc);
		struct desktop_entry *e = desktop_list_find(&st->desktops, st->pins[i]);
		const char *label = entry_name(e);
		char idbuf[L_ID_LEN];
		if (!e || !label[0]) {
			id_display(st->pins[i], idbuf, sizeof(idbuf));
			label = idbuf;
		}
		bool hov = st->hover_pin == i;
		pui_rgba(cr, hov ? st->theme.selection : st->theme.bg_alt);
		pui_rrect(cr, px, py, tw, th, 7.0 * sc);
		cairo_fill(cr);
		double bx = px + (tw - badge) / 2.0;
		double by = py + 6.0 * sc;
		if (!launcher_draw_app_icon(st, cr, e, bx + badge / 2.0, by + badge / 2.0,
				badge)) {
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, bx, by, badge, badge, 5.0 * sc);
			cairo_fill(cr);
			char letter[8];
			badge_letter_of(label, letter);
			pui_draw_text(cr, font, sc * 0.85, letter, bx, by, badge, badge,
				ptheme_ink_on(st->theme.accent), 1, false);
		}
		pui_draw_text(cr, font, sc * 0.78, label, px + 4.0 * sc, py + 30.0 * sc,
			tw - 8.0 * sc, 17.0 * sc, st->theme.fg, 1, true);
		if (st->npin_hits < L_MAX_PINS) {
			struct pin_hit *h = &st->pin_hits[st->npin_hits++];
			h->x = px;
			h->y = py;
			h->w = tw;
			h->h = th;
			h->index = i;
		}
	}
	return y + (double)rows * (th + 5.0 * sc) - 5.0 * sc;
}

/* Nova right column: recent applications (most recent first). Returns the y
 * below the recent block so the all-apps list can continue underneath. */
static double nova_draw_recent(struct launcher_state *st, cairo_t *cr, const char *font,
		double sc, double x, double y, double w, double bottom) {
	double header_h = 18.0 * sc;
	pui_draw_text(cr, font, sc * 0.82, "Recent", x + 2.0 * sc, y,
		w - 4.0 * sc, 16.0 * sc, st->theme.fg_dim, 0, true);
	y += header_h;
	if (st->nrecent <= 0) {
		pui_draw_text(cr, font, sc * 0.82, "No recent applications",
			x + 2.0 * sc, y, w - 4.0 * sc, 22.0 * sc,
			st->theme.fg_dim, 0, true);
		return y + 26.0 * sc;
	}
	double row_h = 29.0 * sc;
	double gap = 2.0 * sc;
	double reserve = 18.0 * sc;
	for (int i = 0; i < st->nrecent; i++) {
		if (y + row_h + reserve > bottom)
			break;
		struct desktop_entry *e = desktop_list_find(&st->desktops, st->recent[i]);
		const char *label = entry_name(e);
		char idbuf[L_ID_LEN];
		if (!e || !label[0]) {
			id_display(st->recent[i], idbuf, sizeof(idbuf));
			label = idbuf;
		}
		bool hov = st->hover_recent == i;
		if (hov) {
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, x, y, w, row_h, 6.0 * sc);
			cairo_fill(cr);
		}
		double badge = 19.0 * sc;
		double bx = x + 6.0 * sc;
		double by = y + (row_h - badge) / 2.0;
		if (!launcher_draw_app_icon(st, cr, e, bx + badge / 2.0, by + badge / 2.0,
				badge)) {
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, bx, by, badge, badge, 4.0 * sc);
			cairo_fill(cr);
			char letter[8];
			badge_letter_of(label, letter);
			pui_draw_text(cr, font, sc * 0.74, letter, bx, by, badge, badge,
				ptheme_ink_on(st->theme.accent), 1, false);
		}
		pui_draw_text(cr, font, sc * 0.88, label, bx + badge + 8.0 * sc, y,
			w - (bx - x) - badge - 16.0 * sc, row_h, st->theme.fg, 0, true);
		if (st->nrecent_hits < L_MAX_RECENT) {
			struct recent_hit *h = &st->recent_hits[st->nrecent_hits++];
			h->x = x;
			h->y = y;
			h->w = w;
			h->h = row_h;
			h->index = i;
		}
		y += row_h + gap;
	}
	return y + 4.0 * sc;
}

/* Nova right-click context menu anchored near the click, clamped inside the
 * window. Two rows: Open and Pin to taskbar / Unpin from taskbar. */
static void draw_ctx_menu(struct launcher_state *st, cairo_t *cr, const char *font,
		double sc, int width, int height) {
	st->nctx_hits = 0;
	if (!st->ctx_open)
		return;
	bool pinned = app_is_pinned(st, st->ctx_id);
	const char *labels[2] = { "Open", pinned ? "Unpin from taskbar" : "Pin to taskbar" };
	double item_h = 30.0 * sc;
	double menu_pad = 5.0 * sc;
	double side_pad = 10.0 * sc;
	double maxw = 0.0;
	for (int i = 0; i < 2; i++) {
		double tw = pui_text_width(cr, font, sc * 0.9, labels[i]);
		if (tw > maxw)
			maxw = tw;
	}
	double mw = maxw + side_pad * 2.0 + 10.0 * sc;
	if (mw < 176.0 * sc)
		mw = 176.0 * sc;
	if (mw > width - 12.0 * sc)
		mw = width - 12.0 * sc;
	if (mw < 40.0 * sc)
		return;
	double mh = menu_pad * 2.0 + item_h * 2.0;
	double margin = 6.0 * sc;
	double mx = st->ctx_ax + 4.0 * sc;
	double my = st->ctx_ay + 4.0 * sc;
	if (mx + mw > width - margin)
		mx = width - margin - mw;
	if (mx < margin)
		mx = margin;
	if (my + mh > height - margin)
		my = height - margin - mh;
	if (my < margin)
		my = margin;
	st->ctx_x = mx;
	st->ctx_y = my;
	st->ctx_w = mw;
	st->ctx_h = mh;

	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, mx, my, mw, mh, 8.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, mx + 0.5 * sc, my + 0.5 * sc, mw - sc, mh - sc, 8.0 * sc);
	cairo_stroke(cr);

	double iy = my + menu_pad;
	for (int i = 0; i < 2; i++) {
		double ix = mx + menu_pad;
		double iw = mw - menu_pad * 2.0;
		bool hov = st->ctx_hover == i;
		if (hov) {
			pui_rgba(cr, st->theme.selection);
			pui_rrect(cr, ix, iy, iw, item_h, 6.0 * sc);
			cairo_fill(cr);
		}
		pui_draw_text(cr, font, sc * 0.9, labels[i], ix + side_pad * 0.5, iy,
			iw - side_pad, item_h, st->theme.fg, 0, true);
		if (st->nctx_hits < 2) {
			struct ctx_hit *h = &st->ctx_hits[st->nctx_hits++];
			h->x = ix;
			h->y = iy;
			h->w = iw;
			h->h = item_h;
			h->action = i;
		}
		iy += item_h;
	}
}

static void draw_launcher(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct launcher_state *st = user;
	if (width <= 0 || height <= 0)
		return;
	double sc = ui_scale(st);
	const char *font = st->config.font[0] ? st->config.font : "Sans 10";
	double pad = 14.0 * sc;
	bool nova = start_menu_nova(st);
	double radius = (nova ? 14.0 : 10.0) * sc;

	/* Polaris Shell background: taskbar Look background/opacity/blur and the
	 * global glass settings style the launcher too. Until the compositor
	 * reports our layout rect there is no backdrop; the main loop polls for it. */
	struct pshell_style shell_style;
	pshell_style_resolve_config(&shell_style, &st->config, 0.74);
	if (shell_style.glass && st->glass.have_rect)
		pui_glass_sync(&st->glass, "polaris-launcher", false);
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

	/* Search field. */
	double sx = pad;
	double sy = pad;
	double sw = width - pad * 2.0;
	double sh = 40.0 * sc;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, sx, sy, sw, sh, 8.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.selection);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, sx + 0.5 * sc, sy + 0.5 * sc, sw - sc, sh - sc, 8.0 * sc);
	cairo_stroke(cr);
	double tx = sx + 12.0 * sc;
	double tw_avail = sw - 24.0 * sc;
	bool has_query = st->query[0] != 0;
	const char *shown = has_query ? st->query
		: (st->menu ? "Type to search applications" : "Search applications");
	pui_draw_text(cr, font, sc, shown, tx, sy, tw_avail, sh,
		has_query ? st->theme.fg : st->theme.fg_dim, 0, true);
	if (has_query) {
		double qw = pui_text_width(cr, font, sc, st->query);
		double cx = tx + qw + 2.0 * sc;
		if (cx > sx + sw - 14.0 * sc)
			cx = sx + sw - 14.0 * sc;
		pui_rgba(cr, st->theme.accent);
		cairo_rectangle(cr, cx, sy + 10.0 * sc, 1.6 * sc, sh - 20.0 * sc);
		cairo_fill(cr);
	}

	double y = sy + sh + 10.0 * sc;
	st->npin_hits = 0;
	st->npower_hits = 0;
	st->nrecent_hits = 0;
	st->user_x = -1;
	st->user_y = -1;
	st->user_w = 0;
	st->user_h = 0;
	st->calc_x = -1;
	st->calc_y = -1;
	st->calc_w = 0;
	st->calc_h = 0;
	if (st->calc_valid) {
		double ch = 34.0 * sc;
		double cw = width - pad * 2.0;
		pui_rgba(cr, st->theme.selection);
		pui_rrect(cr, pad, y, cw, ch, 8.0 * sc);
		cairo_fill(cr);
		char line[128];
		snprintf(line, sizeof(line), "= %s", st->calc_result);
		double line_w = cw - 24.0 * sc;
		double hint_w = 0.0;
		if (cw > 280.0 * sc) {
			hint_w = 92.0 * sc;
			line_w = cw - 24.0 * sc - hint_w;
			pui_draw_text(cr, font, sc * 0.82, "Enter copies",
				pad + cw - 12.0 * sc - hint_w, y, hint_w, ch,
				st->theme.fg_dim, 2, false);
		}
		pui_draw_text(cr, font, sc, line, pad + 12.0 * sc, y, line_w, ch,
			st->theme.fg, 0, true);
		st->calc_x = pad;
		st->calc_y = y;
		st->calc_w = cw;
		st->calc_h = ch;
		y += ch + 8.0 * sc;
	}

	double foot_h = 26.0 * sc;
	double foot_y = height - foot_h - 6.0 * sc;
	double list_end = foot_y - 6.0 * sc;
	double status_y = 0.0;
	double status_h = 0.0;
	double list_x = pad;
	double list_w = width - pad * 2.0;

	if (nova) {
		/* Nova start menu: user chip + power footer, then pinned grid on the
		 * left and recent items + all apps on the right. Typing hides the
		 * columns and turns the whole body into a search result list. */
		double btn_h = 32.0 * sc;
		double footer_y = height - pad - btn_h;
		status_h = 18.0 * sc;
		status_y = footer_y - 4.0 * sc - status_h;
		list_end = status_y - 6.0 * sc;

		double chip_w = 156.0 * sc;
		double inner_w = width - pad * 2.0;
		if (chip_w > inner_w * 0.32)
			chip_w = inner_w * 0.32;
		const char *uname = getenv("USER");
		if (!uname || !*uname) {
			struct passwd *pw = getpwuid(getuid());
			uname = (pw && pw->pw_name && *pw->pw_name) ? pw->pw_name : "User";
		}
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, pad, footer_y, chip_w, btn_h, 8.0 * sc);
		cairo_fill(cr);
		double av = 22.0 * sc;
		double ax = pad + 6.0 * sc;
		double ay = footer_y + (btn_h - av) / 2.0;
		pui_rgba(cr, st->theme.accent);
		cairo_arc(cr, ax + av / 2.0, ay + av / 2.0, av / 2.0, 0, 6.283185307179586);
		cairo_fill(cr);
		char initial[8] = "?";
		unsigned char u0 = (unsigned char)uname[0];
		if (u0 >= 'a' && u0 <= 'z')
			u0 = (unsigned char)(u0 - 'a' + 'A');
		initial[0] = (char)u0;
		initial[1] = 0;
		pui_draw_text(cr, font, sc * 0.9, initial, ax, ay, av, av,
			ptheme_ink_on(st->theme.accent), 1, false);
		pui_draw_text(cr, font, sc * 0.88, uname, ax + av + 8.0 * sc, footer_y,
			chip_w - av - 18.0 * sc, btn_h, st->theme.fg, 0, true);
		st->user_x = pad;
		st->user_y = footer_y;
		st->user_w = chip_w;
		st->user_h = btn_h;

		double pgap = 6.0 * sc;
		double px0 = pad + chip_w + 10.0 * sc;
		double avail = (width - pad) - px0;
		double bw = (avail - 3.0 * pgap) / 4.0;
		for (int a = 0; a < 4 && bw >= 8.0 * sc; a++) {
			double rx = px0 + (double)a * (bw + pgap);
			bool hov = st->hover_power == a;
			pui_rgba(cr, hov ? st->theme.accent : st->theme.bg_alt);
			pui_rrect(cr, rx, footer_y, bw, btn_h, 6.0 * sc);
			cairo_fill(cr);
			pui_draw_text(cr, font, sc * 0.86, power_action_labels[a], rx, footer_y, bw, btn_h,
				hov ? ptheme_ink_on(st->theme.accent) : st->theme.fg, 1, true);
			if (st->npower_hits < 4) {
				struct power_hit *ph = &st->power_hits[st->npower_hits++];
				ph->x = rx;
				ph->y = footer_y;
				ph->w = bw;
				ph->h = btn_h;
				ph->action = a;
			}
		}

		if (!has_query) {
			double gap = 14.0 * sc;
			double left_w = (inner_w - gap) * 0.54;
			double right_x = pad + left_w + gap;
			double right_w = inner_w - left_w - gap;
			nova_draw_pins(st, cr, font, sc, pad, y, left_w, 12);
			double ry = nova_draw_recent(st, cr, font, sc, right_x, y, right_w, list_end);
			pui_draw_text(cr, font, sc * 0.82, "All apps", right_x + 2.0 * sc, ry,
				right_w - 4.0 * sc, 16.0 * sc, st->theme.fg_dim, 0, true);
			y = ry + 18.0 * sc;
			list_x = right_x;
			list_w = right_w;
		}
	}

	if (st->menu && !nova) {
		/* Start menu layout: reserved status strip + power footer at the bottom. */
		double btn_h = 32.0 * sc;
		double footer_y = height - pad - btn_h;
		status_h = 18.0 * sc;
		status_y = footer_y - 4.0 * sc - status_h;
		list_end = status_y - 6.0 * sc;

		double pgap = 8.0 * sc;
		double label_w = 46.0 * sc;
		double bx0 = pad + label_w + pgap;
		double avail = (width - pad) - bx0;
		double bw = (avail - 3.0 * pgap) / 4.0;
		pui_draw_text(cr, font, sc * 0.85, "Power", pad, footer_y, label_w, btn_h,
			st->theme.fg_dim, 0, true);
		for (int a = 0; a < 4 && bw >= 8.0 * sc; a++) {
			double rx = bx0 + (double)a * (bw + pgap);
			bool hov = st->hover_power == a;
			pui_rgba(cr, hov ? st->theme.selection : st->theme.bg_alt);
			pui_rrect(cr, rx, footer_y, bw, btn_h, 6.0 * sc);
			cairo_fill(cr);
			pui_draw_text(cr, font, sc * 0.86, power_action_labels[a], rx, footer_y, bw, btn_h,
				st->theme.fg, 1, true);
			if (st->npower_hits < 4) {
				struct power_hit *ph = &st->power_hits[st->npower_hits++];
				ph->x = rx;
				ph->y = footer_y;
				ph->w = bw;
				ph->h = btn_h;
				ph->action = a;
			}
		}

		/* Pinned section + All apps header only while the search box is empty. */
		if (!has_query) {
			char hdr[64];
			if (st->npins > 10)
				snprintf(hdr, sizeof(hdr), "Pinned (%d)", st->npins);
			else
				snprintf(hdr, sizeof(hdr), "Pinned");
			pui_draw_text(cr, font, sc * 0.82, hdr, pad + 2.0 * sc, y,
				width - pad * 2.0, 16.0 * sc, st->theme.fg_dim, 0, true);
			y += 18.0 * sc;

			int cols = 5;
			double tgap = 8.0 * sc;
			double th = 54.0 * sc;
			double tw = (width - pad * 2.0 - (double)(cols - 1) * tgap) / (double)cols;
			int shown = st->npins > 10 ? 10 : st->npins;
			if (shown == 0) {
				pui_draw_text(cr, font, sc * 0.82, "No pinned applications",
					pad + 2.0 * sc, y, width - pad * 2.0 - 4.0 * sc, th * 0.6,
					st->theme.fg_dim, 0, true);
				y += th * 0.6 + 8.0 * sc;
			} else {
				int rows = (shown + cols - 1) / cols;
				for (int i = 0; i < shown && tw >= 20.0 * sc; i++) {
					int rr = i / cols;
					int cc = i % cols;
					double px = pad + (double)cc * (tw + tgap);
					double py = y + (double)rr * (th + 6.0 * sc);
					struct desktop_entry *e = desktop_list_find(&st->desktops, st->pins[i]);
					const char *label = entry_name(e);
					char idbuf[L_ID_LEN];
					if (!e || !label[0]) {
						id_display(st->pins[i], idbuf, sizeof(idbuf));
						label = idbuf;
					}
					bool hov = st->hover_pin == i;
					pui_rgba(cr, hov ? st->theme.selection : st->theme.bg_alt);
					pui_rrect(cr, px, py, tw, th, 7.0 * sc);
					cairo_fill(cr);
					double badge = 22.0 * sc;
					double bx = px + (tw - badge) / 2.0;
					double by = py + 7.0 * sc;
					if (!launcher_draw_app_icon(st, cr, e, bx + badge / 2.0,
							by + badge / 2.0, badge)) {
						pui_rgba(cr, st->theme.accent);
						pui_rrect(cr, bx, by, badge, badge, 5.0 * sc);
						cairo_fill(cr);
						char letter[8];
						badge_letter_of(label, letter);
						pui_draw_text(cr, font, sc * 0.85, letter, bx, by, badge, badge,
							ptheme_ink_on(st->theme.accent), 1, false);
					}
					pui_draw_text(cr, font, sc * 0.78, label, px + 4.0 * sc, py + 31.0 * sc,
						tw - 8.0 * sc, 17.0 * sc, st->theme.fg, 1, true);
					if (st->npin_hits < L_MAX_PINS) {
						struct pin_hit *h = &st->pin_hits[st->npin_hits++];
						h->x = px;
						h->y = py;
						h->w = tw;
						h->h = th;
						h->index = i;
					}
				}
				y += (double)rows * (th + 6.0 * sc) - 6.0 * sc;
			}
			y += 10.0 * sc;
			pui_draw_text(cr, font, sc * 0.82, "All apps", pad + 2.0 * sc, y,
				width - pad * 2.0, 16.0 * sc, st->theme.fg_dim, 0, true);
			y += 18.0 * sc;
		}
	}

	/* Results list. */
	double list_h = list_end - y;
	if (list_h < 20.0 * sc)
		list_h = 20.0 * sc;
	double row_h = 42.0 * sc;
	int vis = (int)(list_h / row_h);
	if (vis < 1)
		vis = 1;
	st->row_h = row_h;
	st->vis_rows = vis;
	st->list_x = list_x;
	st->list_y = y;
	st->list_w = list_w;

	if (st->selected < 0)
		st->selected = st->nresults > 0 ? 0 : -1;
	if (st->selected >= 0) {
		if (st->selected < st->scroll_top)
			st->scroll_top = st->selected;
		if (st->selected >= st->scroll_top + vis)
			st->scroll_top = st->selected - vis + 1;
	}
	int max_top = st->nresults > vis ? st->nresults - vis : 0;
	if (st->scroll_top > max_top)
		st->scroll_top = max_top;
	if (st->scroll_top < 0)
		st->scroll_top = 0;

	if (st->nresults == 0) {
		char msg[220];
		if (st->query[0])
			snprintf(msg, sizeof(msg), "No applications match \"%s\"", st->query);
		else
			snprintf(msg, sizeof(msg), "No applications found");
		pui_draw_text(cr, font, sc, msg, st->list_x, y, st->list_w, row_h * 2.0,
			st->theme.fg_dim, 1, true);
	} else {
		double badge = 26.0 * sc;
		for (int r = 0; r < vis; r++) {
			int idx = st->scroll_top + r;
			if (idx >= st->nresults)
				break;
			struct desktop_entry *e = &st->desktops.items[st->results[idx]];
			if (!e)
				continue;
			double ry = y + (double)r * row_h;
			bool sel = idx == st->selected;
			bool hov = idx == st->hover && !sel;
			if (sel || hov) {
				pui_rgba(cr, sel ? st->theme.selection : st->theme.bg_alt);
				pui_rrect(cr, st->list_x, ry + 1.0 * sc, st->list_w, row_h - 2.0 * sc, 6.0 * sc);
				cairo_fill(cr);
			}
			double bx = st->list_x + 8.0 * sc;
			double by = ry + (row_h - badge) / 2.0;
			const char *nm = entry_name(e);
			if (!launcher_draw_app_icon(st, cr, e, bx + badge / 2.0,
					by + badge / 2.0, badge)) {
				pui_rgba(cr, sel ? st->theme.accent : st->theme.bg_alt);
				pui_rrect(cr, bx, by, badge, badge, 6.0 * sc);
				cairo_fill(cr);
				char letter[8] = "?";
				if (nm && *nm) {
					unsigned char c0 = (unsigned char)nm[0];
					size_t cl = c0 < 0x80 ? 1 : ((c0 & 0xE0) == 0xC0 ? 2 : ((c0 & 0xF0) == 0xE0 ? 3 : 4));
					if (cl <= strlen(nm)) {
						memcpy(letter, nm, cl);
						letter[cl] = 0;
					}
					if (c0 >= 'a' && c0 <= 'z')
						letter[0] = (char)(c0 - 'a' + 'A');
				}
				pui_draw_text(cr, font, sc * 0.95, letter, bx, by, badge, badge,
					sel ? ptheme_ink_on(st->theme.accent) : st->theme.accent, 1, false);
			}

			double text_x = bx + badge + 10.0 * sc;
			double text_w = st->list_x + st->list_w - 12.0 * sc - text_x;
			if (text_w > 20.0 * sc) {
				pui_draw_text(cr, font, sc, nm, text_x, ry + row_h * 0.10,
					text_w, row_h * 0.46, st->theme.fg, 0, true);
				char idbuf[L_ID_LEN];
				id_display(e->id, idbuf, sizeof(idbuf));
				pui_draw_text(cr, font, sc * 0.78, idbuf, text_x, ry + row_h * 0.52,
					text_w, row_h * 0.38, st->theme.fg_dim, 0, true);
			}
		}
		if (st->nresults > vis) {
			double track_x = st->list_x + st->list_w - 4.0 * sc;
			double track_y = y + 2.0 * sc;
			double track_h = (double)vis * row_h - 4.0 * sc;
			if (track_h > 4.0 * sc) {
				pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, track_x, track_y, 3.0 * sc, track_h, 1.5 * sc);
				cairo_fill(cr);
				double thumb_h = track_h * (double)vis / (double)st->nresults;
				if (thumb_h < 8.0 * sc)
					thumb_h = 8.0 * sc;
				double denom = st->nresults > vis ? (double)(st->nresults - vis) : 1.0;
				double thumb_y = track_y + (track_h - thumb_h) * (double)st->scroll_top / denom;
				pui_rgba(cr, st->theme.accent);
				pui_rrect(cr, track_x, thumb_y, 3.0 * sc, thumb_h, 1.5 * sc);
				cairo_fill(cr);
			}
		}
	}

	if (st->menu) {
		/* Status strip: message or hints + counter. */
		if (st->message[0]) {
			uint32_t mc = st->message_ok ? st->theme.accent : st->theme.urgent;
			pui_rgba(cr, mc);
			pui_draw_text(cr, font, sc * 0.82, st->message, pad, status_y,
				width - pad * 2.0, status_h, mc, 0, true);
		} else {
			char count[48] = "";
			if (st->nresults > 0)
				snprintf(count, sizeof(count), "%d / %d", st->selected + 1, st->nresults);
			double count_w = count[0] ? pui_text_width(cr, font, sc * 0.82, count) : 0.0;
			if (count[0])
				pui_draw_text(cr, font, sc * 0.82, count, width - pad - count_w, status_y,
					count_w, status_h, st->theme.fg_dim, 2, false);
			double hint_w = width - pad * 2.0 - count_w - 10.0 * sc;
			if (hint_w > 20.0 * sc)
				pui_draw_text(cr, font, sc * 0.82,
					"\xe2\x86\x91\xe2\x86\x93 move   Enter open   Esc close",
					pad, status_y, hint_w, status_h, st->theme.fg_dim, 0, true);
		}
		draw_ctx_menu(st, cr, font, sc, width, height);
		return;
	}

	/* Apps launcher footer: hints on the left, counter or error on the right. */
	char count[48] = "";
	if (st->nresults > 0)
		snprintf(count, sizeof(count), "%d / %d", st->selected + 1, st->nresults);
	double count_w = count[0] ? pui_text_width(cr, font, sc * 0.82, count) : 0.0;
	double msg_w = count_w > 0 ? count_w + 12.0 * sc : 0.0;
	if (st->message[0]) {
		msg_w = width * 0.55;
		pui_rgba(cr, st->theme.urgent);
		pui_draw_text(cr, font, sc * 0.82, st->message, width - pad - msg_w, foot_y,
			msg_w, foot_h, st->theme.urgent, 2, true);
	} else if (count[0]) {
		pui_draw_text(cr, font, sc * 0.82, count, width - pad - msg_w, foot_y,
			msg_w, foot_h, st->theme.fg_dim, 2, false);
	}
	double hint_w = width - pad * 2.0 - msg_w - 8.0 * sc;
	if (hint_w > 20.0 * sc) {
		pui_draw_text(cr, font, sc * 0.82, "\xe2\x86\x91\xe2\x86\x93 move   Enter open   Esc close",
			pad, foot_y, hint_w, foot_h, st->theme.fg_dim, 0, true);
	}
}
/* ------------------------------------------------------------------ input */

static void trim_utf8(char *s) {
	size_t n = strlen(s);
	if (n == 0)
		return;
	n--;
	while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
		n--;
	s[n] = 0;
}

static void ctx_close(struct launcher_state *st) {
	st->ctx_open = false;
	st->ctx_hover = -1;
	st->nctx_hits = 0;
	st->ctx_id[0] = 0;
	st->ctx_name[0] = 0;
}

static void key_cb(struct pui_app *app, xkb_keysym_t sym, const char *text, uint32_t mods,
		bool pressed, void *user) {
	(void)mods;
	struct launcher_state *st = user;
	if (!pressed)
		return;
	if (st->ctx_open) {
		bool esc = sym == XKB_KEY_Escape;
		ctx_close(st);
		pui_app_request_redraw(app);
		if (esc)
			return;
	}
	st->message[0] = 0;
	switch (sym) {
	case XKB_KEY_Escape:
		pui_app_quit(app);
		return;
	case XKB_KEY_BackSpace:
		if (st->query[0]) {
			trim_utf8(st->query);
			refresh_results(st, true);
			pui_app_request_redraw(app);
		}
		return;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
		if (st->nresults > 0) {
			st->selected = st->selected < 0 ? 0 : (st->selected + 1) % st->nresults;
			pui_app_request_redraw(app);
		}
		return;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
		if (st->nresults > 0) {
			st->selected = st->selected <= 0 ? st->nresults - 1 : st->selected - 1;
			pui_app_request_redraw(app);
		}
		return;
	case XKB_KEY_Page_Down:
		if (st->nresults > 0) {
			int step = st->vis_rows > 1 ? st->vis_rows : 1;
			st->selected += step;
			if (st->selected >= st->nresults)
				st->selected = st->nresults - 1;
			pui_app_request_redraw(app);
		}
		return;
	case XKB_KEY_Page_Up:
		if (st->nresults > 0) {
			int step = st->vis_rows > 1 ? st->vis_rows : 1;
			st->selected -= step;
			if (st->selected < 0)
				st->selected = 0;
			pui_app_request_redraw(app);
		}
		return;
	case XKB_KEY_Home:
		if (st->nresults > 0) {
			st->selected = 0;
			st->scroll_top = 0;
			pui_app_request_redraw(app);
		}
		return;
	case XKB_KEY_End:
		if (st->nresults > 0) {
			st->selected = st->nresults - 1;
			pui_app_request_redraw(app);
		}
		return;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
		if (st->config.launcher_calculator && st->calc_valid) {
			copy_calc_result(app, st);
			return;
		}
		if (st->selected >= 0 && st->selected < st->nresults) {
			struct desktop_entry *e = &st->desktops.items[st->results[st->selected]];
			if (e && e->id)
				launch_desktop(st, e->id);
		}
		return;
	default:
		break;
	}
	if (!text || !*text)
		return;
	unsigned char c0 = (unsigned char)text[0];
	if (c0 < 0x20 || c0 == 0x7f)
		return;
	size_t cur = strlen(st->query);
	size_t add = strlen(text);
	if (cur + add >= sizeof(st->query))
		return;
	memcpy(st->query + cur, text, add + 1);
	refresh_results(st, true);
	pui_app_request_redraw(app);
}

static int hit_pin(struct launcher_state *st, double x, double y) {
	for (int i = 0; i < st->npin_hits; i++) {
		struct pin_hit *h = &st->pin_hits[i];
		if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h)
			return h->index;
	}
	return -1;
}

static int hit_recent(struct launcher_state *st, double x, double y) {
	for (int i = 0; i < st->nrecent_hits; i++) {
		struct recent_hit *h = &st->recent_hits[i];
		if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h)
			return h->index;
	}
	return -1;
}

static bool hit_user(struct launcher_state *st, double x, double y) {
	return st->user_w > 0 && x >= st->user_x && x < st->user_x + st->user_w &&
		y >= st->user_y && y < st->user_y + st->user_h;
}

static int hit_power(struct launcher_state *st, double x, double y) {
	for (int i = 0; i < st->npower_hits; i++) {
		struct power_hit *h = &st->power_hits[i];
		if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h)
			return h->action;
	}
	return -1;
}

static int hit_row(struct launcher_state *st, double x, double y) {
	if (st->row_h <= 0 || st->vis_rows <= 0 || st->nresults <= 0)
		return -1;
	if (x < st->list_x || x >= st->list_x + st->list_w)
		return -1;
	if (y < st->list_y)
		return -1;
	int r = (int)((y - st->list_y) / st->row_h);
	if (r < 0 || r >= st->vis_rows)
		return -1;
	int idx = st->scroll_top + r;
	if (idx < 0 || idx >= st->nresults)
		return -1;
	return idx;
}

/* Returns the desktop id under (x, y) when the Nova start menu is showing an
 * application item: a recent row, a pinned tile, or an all-apps/search row. */
static bool nova_app_item_at(struct launcher_state *st, double x, double y,
		char *id, size_t cap) {
	if (!st->menu || !start_menu_nova(st) || !id || cap == 0)
		return false;
	int rec = hit_recent(st, x, y);
	if (rec >= 0 && rec < st->nrecent) {
		snprintf(id, cap, "%s", st->recent[rec]);
		return true;
	}
	int pin = hit_pin(st, x, y);
	if (pin >= 0 && pin < st->npins) {
		snprintf(id, cap, "%s", st->pins[pin]);
		return true;
	}
	int idx = hit_row(st, x, y);
	if (idx >= 0 && idx < st->nresults) {
		struct desktop_entry *e = &st->desktops.items[st->results[idx]];
		if (e && e->id) {
			snprintf(id, cap, "%s", e->id);
			return true;
		}
	}
	return false;
}

static int hit_ctx(struct launcher_state *st, double x, double y) {
	if (!st->ctx_open)
		return -1;
	for (int i = 0; i < st->nctx_hits; i++) {
		struct ctx_hit *h = &st->ctx_hits[i];
		if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h)
			return h->action;
	}
	return -1;
}

static void ctx_perform(struct pui_app *app, struct launcher_state *st, int action) {
	char id[L_ID_LEN];
	snprintf(id, sizeof(id), "%s", st->ctx_id);
	char name[96];
	snprintf(name, sizeof(name), "%.*s", (int)sizeof(name) - 1,
		st->ctx_name[0] ? st->ctx_name : id);
	bool pinned = app_is_pinned(st, id);
	ctx_close(st);
	if (action == 0) {
		launch_desktop(st, id);
		return;
	}
	bool want_pin = !pinned;
	if (action_busy(st))
		return;
	st->message[0] = 0;
	st->req_pin_want = want_pin;
	snprintf(st->req_name, sizeof(st->req_name), "%s", name);
	if (!req_send(st, L_REQ_PIN, "%s %s", want_pin ? "pin" : "unpin", id)) {
		snprintf(st->message, sizeof(st->message), "Cannot reach Polaris");
		st->message_ok = false;
		if (app)
			pui_app_request_redraw(app);
	}
}

static void pointer_motion_cb(struct pui_app *app, double x, double y, void *user) {
	struct launcher_state *st = user;
	if (st->ctx_open) {
		int ch = hit_ctx(st, x, y);
		if (ch != st->ctx_hover) {
			st->ctx_hover = ch;
			pui_app_request_redraw(app);
		}
		return;
	}
	int idx = hit_row(st, x, y);
	int pin = st->menu ? hit_pin(st, x, y) : -1;
	int pw = st->menu ? hit_power(st, x, y) : -1;
	int rec = st->menu ? hit_recent(st, x, y) : -1;
	if (idx != st->hover || pin != st->hover_pin || pw != st->hover_power ||
			rec != st->hover_recent) {
		st->hover = idx;
		st->hover_pin = pin;
		st->hover_power = pw;
		st->hover_recent = rec;
		pui_app_request_redraw(app);
	}
}

static void pointer_button_cb(struct pui_app *app, double x, double y, uint32_t button,
		bool pressed, void *user) {
	struct launcher_state *st = user;
	if (!pressed) {
		if (button == BTN_LEFT && st->drag_pending) {
			char id[L_ID_LEN];
			snprintf(id, sizeof(id), "%s", st->drag_id);
			st->drag_pending = false;
			st->drag_id[0] = 0;
			launch_desktop(st, id);
		} else if (button == BTN_LEFT && st->req_kind == L_REQ_DRAG_ARM) {
			/* Released before the drag-arm reply arrived: remember it so the
			 * reply completes this press as a plain click launch. */
			st->drag_released = true;
		}
		return;
	}
	if (button == BTN_RIGHT) {
		if (st->menu && start_menu_nova(st)) {
			st->message[0] = 0;
			char id[L_ID_LEN];
			if (nova_app_item_at(st, x, y, id, sizeof(id))) {
				ctx_close(st);
				st->ctx_open = true;
				snprintf(st->ctx_id, sizeof(st->ctx_id), "%s", id);
				app_display_name(st, id, st->ctx_name, sizeof(st->ctx_name));
				st->ctx_ax = x;
				st->ctx_ay = y;
				st->ctx_hover = -1;
			} else if (st->ctx_open) {
				ctx_close(st);
			}
			pui_app_request_redraw(app);
		}
		return;
	}
	if (button != BTN_LEFT)
		return;
	st->drag_pending = false;
	if (st->ctx_open) {
		int action = hit_ctx(st, x, y);
		if (action >= 0)
			ctx_perform(app, st, action);
		else {
			ctx_close(st);
			pui_app_request_redraw(app);
		}
		return;
	}
	if (st->config.launcher_calculator && st->calc_valid && st->calc_x >= 0 &&
			x >= st->calc_x && x < st->calc_x + st->calc_w &&
			y >= st->calc_y && y < st->calc_y + st->calc_h) {
		copy_calc_result(app, st);
		return;
	}
	if (st->menu) {
		int pw = hit_power(st, x, y);
		if (pw >= 0) {
			run_power(st, pw);
			return;
		}
		if (hit_user(st, x, y)) {
			/* User chip opens Settings (or the first settings entry). */
			for (int i = 0; i < st->desktops.count; i++) {
				if (entry_is_settings(&st->desktops.items[i]) &&
						st->desktops.items[i].id) {
					launch_desktop(st, st->desktops.items[i].id);
					return;
				}
			}
			launch_desktop(st, L_SETTINGS_ID);
			return;
		}
		if (start_menu_nova(st)) {
			char id[L_ID_LEN];
			if (nova_app_item_at(st, x, y, id, sizeof(id))) {
				st->message[0] = 0;
				int ridx = hit_row(st, x, y);
				if (ridx >= 0)
					st->selected = ridx;
				st->drag_pending = false;
				st->drag_released = false;
				st->req_press_x = x;
				st->req_press_y = y;
				snprintf(st->req_id, sizeof(st->req_id), "%s", id);
				if (!req_send(st, L_REQ_DRAG_ARM, "drag-arm %s", id))
					launch_desktop(st, id);
				return;
			}
		}
		int rec = hit_recent(st, x, y);
		if (rec >= 0 && rec < st->nrecent) {
			launch_desktop(st, st->recent[rec]);
			return;
		}
		int pin = hit_pin(st, x, y);
		if (pin >= 0 && pin < st->npins) {
			launch_desktop(st, st->pins[pin]);
			return;
		}
	}
	int idx = hit_row(st, x, y);
	if (idx >= 0) {
		st->selected = idx;
		struct desktop_entry *e = &st->desktops.items[st->results[idx]];
		if (e && e->id)
			launch_desktop(st, e->id);
	}
}

static void pointer_axis_cb(struct pui_app *app, double x, double y, uint32_t axis,
		double value, void *user) {
	(void)x;
	(void)y;
	if (axis != 0)
		return;
	struct launcher_state *st = user;
	if (st->nresults <= 0)
		return;
	int step = value > 0 ? 1 : -1;
	st->selected += step;
	if (st->selected < 0)
		st->selected = 0;
	if (st->selected >= st->nresults)
		st->selected = st->nresults - 1;
	pui_app_request_redraw(app);
}

static void closed_cb(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

/* Reload appearance on configure so a live ui_scale reload resizes the layout
 * together with the window. Only hits the disk when the config file actually
 * changed, so the first configure paints immediately. */
static void configure_cb(struct pui_app *app, int width, int height, void *user) {
	(void)width;
	(void)height;
	struct launcher_state *st = user;
	reload_config(st, true);
	pui_app_request_redraw(app);
}

static const struct pui_callbacks launcher_callbacks = {
	.draw = draw_launcher,
	.key = key_cb,
	.pointer_motion = pointer_motion_cb,
	.pointer_button = pointer_button_cb,
	.pointer_axis = pointer_axis_cb,
	.configure = configure_cb,
	.closed = closed_cb,
};

/* ------------------------------------------------------------------ settings fallback */

static bool entry_is_settings(const struct desktop_entry *e) {
	if (!e)
		return false;
	if (e->id && (strcasecmp(e->id, L_SETTINGS_ID) == 0 ||
			strcasecmp(e->id, "polaris-settings") == 0))
		return true;
	if (e->name && (strcasecmp(e->name, L_SETTINGS_NAME) == 0 ||
			strcasecmp(e->name, "Polaris Settings") == 0))
		return true;
	if (e->exec && strstr(e->exec, "polaris-settings"))
		return true;
	return false;
}

static bool path_is_executable(const char *path) {
	struct stat sb;
	return path && path[0] && stat(path, &sb) == 0 && S_ISREG(sb.st_mode) &&
		access(path, X_OK) == 0;
}

/* Resolves polaris-settings next to this binary first (works for in-tree builds
 * and installed copies), then /usr/local/bin, then PATH. */
static bool find_settings_exec(char *out, size_t cap) {
	char exe[4096];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n > 0 && (size_t)n < sizeof(exe)) {
		exe[n] = 0;
		char *slash = strrchr(exe, '/');
		if (slash) {
			*slash = 0;
			char *sibling = path_join(exe, "polaris-settings");
			if (sibling && path_is_executable(sibling)) {
				snprintf(out, cap, "%s", sibling);
				free(sibling);
				return true;
			}
			free(sibling);
		}
	}
	if (path_is_executable("/usr/local/bin/polaris-settings")) {
		snprintf(out, cap, "%s", "/usr/local/bin/polaris-settings");
		return true;
	}
	if (desktop_default_resolver("polaris-settings", NULL)) {
		snprintf(out, cap, "%s", "polaris-settings");
		return true;
	}
	return false;
}

/* Adds a last-resort Settings entry when no installed desktop file provides one,
 * so it always appears in the launcher and start menu. */
static void add_synthetic_settings(struct launcher_state *st) {
	for (int i = 0; i < st->desktops.count; i++)
		if (entry_is_settings(&st->desktops.items[i]))
			return;
	char exec[512];
	if (!find_settings_exec(exec, sizeof(exec)))
		return;
	if (!desktop_list_add(&st->desktops, L_SETTINGS_ID, L_SETTINGS_NAME, exec,
			"preferences-system", "Settings;System;"))
		return;
	snprintf(st->settings_exec, sizeof(st->settings_exec), "%s", exec);
	st->settings_synthetic = true;
}

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	bool menu = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-launcher %s\n", POLARIS_VERSION);
			return 0;
		}
		if (strcmp(argv[i], "--menu") == 0)
			menu = true;
		else if (strcmp(argv[i], "--apps") == 0)
			menu = false;
	}
	struct launcher_state *st = xcalloc(1, sizeof(*st));
	if (!st)
		return 1;
	st->menu = menu;
	st->data_loaded = false;
	st->icons = pui_icon_cache_create();
	st->selected = -1;
	st->hover = -1;
	st->hover_pin = -1;
	st->hover_power = -1;
	st->hover_recent = -1;
	char *dir = polaris_config_dir();
	st->cfgpath = dir ? path_join(dir, "config") : NULL;
	free(dir);
	reload_config(st, false);

	/* Create the Wayland window before scanning desktops or talking to the
	 * compositor IPC: the launcher must map immediately, even when the disk or
	 * the compositor is busy at login. The app list and pins load right after
	 * the first frame is committed (see the loop below). */
	double sc = ui_scale(st);
	bool nova = start_menu_nova(st);
	int pref_w = (int)lround((nova ? 640.0 : 620.0) * sc);
	int pref_h = (int)lround((nova ? 440.0 : (menu ? 480.0 : 400.0)) * sc);
	if (pref_w < 200)
		pref_w = 200;
	if (pref_h < 120)
		pref_h = 120;
	st->app = pui_app_create("polaris-launcher", menu ? "Polaris Menu" : "Polaris Launcher",
		pref_w, pref_h, &launcher_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-launcher: cannot create Wayland window");
		desktop_list_free(&st->desktops);
		pui_icon_cache_destroy(st->icons);
		free(st->cfgpath);
		free(st);
		return 1;
	}
	pui_app_request_redraw(st->app);
	while (!pui_app_should_quit(st->app)) {
		if (!st->data_loaded && pui_app_configured(st->app)) {
			/* First frame is already committed/mapped; fill in the app list,
			 * pins and recent items now. */
			desktop_list_load(&st->desktops);
			add_synthetic_settings(st);
			fetch_pins(st);
			fetch_recent(st);
			refresh_results(st, true);
			st->data_loaded = true;
			pui_app_request_redraw(st->app);
		}
		int timeout = -1;
		/* Expire (or wake up in time for) the in-flight compositor request so a
		 * wedged compositor can never leave the launcher waiting forever. */
		if (st->req_kind != L_REQ_NONE) {
			int64_t now = l_now_ms();
			if (now >= st->req_deadline_ms) {
				req_complete(st, false, "no reply from Polaris");
			}
			if (st->req_kind != L_REQ_NONE) {
				int64_t remain = st->req_deadline_ms - l_now_ms();
				int wait_ms = remain <= 0 ? 0 : (remain > 60000 ? 60000 : (int)remain);
				timeout = wait_ms;
			}
		}
		/* While the glass backdrop is still missing, poll until the compositor
		 * reports our rect (forced, short interval) and the blur cache is loaded,
		 * then let the draw callback take over. */
		if (pshell_config_blur(&st->config) &&
				(!st->glass.have_rect || !st->glass.g.ok)) {
			bool changed = pui_glass_sync(&st->glass, "polaris-launcher",
				!st->glass.have_rect);
			if (changed && st->glass.have_rect)
				pui_app_request_redraw(st->app);
			int wait_ms = st->glass.have_rect ? 200 : 16;
			if (timeout < 0 || timeout > wait_ms)
				timeout = wait_ms;
		}
		if (pshell_flow_animating(&st->config) && !pui_app_suspended(st->app)) {
			pui_app_request_redraw(st->app);
			if (timeout < 0 || timeout > PSHELL_FLOW_FRAME_MS)
				timeout = PSHELL_FLOW_FRAME_MS;
		}
		if (pui_app_iterate(st->app, timeout) < 0)
			break;
	}
	req_drop(st);
	pui_app_destroy(st->app);
	pui_glass_free(&st->glass);
	pui_icon_cache_destroy(st->icons);
	desktop_list_free(&st->desktops);
	free(st->cfgpath);
	free(st);
	return 0;
}
