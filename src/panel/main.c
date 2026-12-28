#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#define P_MAX_BTNS 16

enum {
	PB_NONE = 0,
	PB_SETTINGS,
	PB_SHOWDESK,
	PB_SWITCH_QS,
	PB_SWITCH_CAL,
	PB_POWER,
	PB_PREV,
	PB_NEXT,
	PB_TODAY,
};

struct panel_btn {
	double x, y, w, h;
	int kind;
	int arg;
};

static const struct {
	const char *action;
	const char *label;
} power_actions[] = {
	{ "logout", "Log out" },
	{ "suspend", "Suspend" },
	{ "reboot", "Reboot" },
	{ "poweroff", "Power off" },
};

struct panel_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	bool calendar;
	int pref_w, pref_h;

	/* Wall clock. */
	time_t last_time;
	char time_hm[8];
	char date_line[64];

	/* Browsed month for the calendar (0-based month). */
	int view_year;
	int view_month;

	/* Lightweight status snapshot refreshed every few seconds. */
	int vol_pct;
	bool vol_muted;
	int bat_pct;
	bool bat_ok;
	char bat_state[24];
	char net_iface[32];
	char net_kind[16];
	bool net_up;
	bool net_known;
	int64_t next_status_at;

	/* Buttons of the last painted frame. */
	struct panel_btn btns[P_MAX_BTNS];
	int nbtns;
	int hover;

	/* Two-step power confirmation (armed first activation, dispatch on second). */
	char confirm_action[24];
	int64_t confirm_until;
	char msg[128];
	int msg_kind; /* 0 info, 1 error */
	int64_t msg_until;
};

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double ui_scale_of(const struct panel_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static bool panel_ipc(const char *line) {
	if (!line || !*line)
		return false;
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	bool ok = ipc_send_line(fd, "%s", line);
	close(fd);
	return ok;
}

static void set_msg(struct panel_state *st, int kind, const char *fmt, ...)
		__attribute__((format(printf, 3, 4)));
static void set_msg(struct panel_state *st, int kind, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(st->msg, sizeof(st->msg), fmt, ap);
	va_end(ap);
	st->msg_kind = kind;
	st->msg_until = now_ms() + 4000;
}

static bool confirm_active(const struct panel_state *st) {
	return st->confirm_action[0] != 0 && now_ms() < st->confirm_until;
}

/* ------------------------------------------------------------------ status */

static void refresh_time(struct panel_state *st) {
	time_t t = time(NULL);
	struct tm tmv;
	localtime_r(&t, &tmv);
	strftime(st->time_hm, sizeof(st->time_hm), "%H:%M", &tmv);
	strftime(st->date_line, sizeof(st->date_line), "%a, %d %b %Y", &tmv);
	st->last_time = t;
}

static bool read_trim(const char *path, char *out, size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	char *data = read_file(path, 4096, NULL);
	if (!data)
		return false;
	char *t = trim_inplace(data);
	snprintf(out, cap, "%s", t);
	free(data);
	return true;
}

static const char *sysfs_root(void) {
	const char *r = getenv("POLARIS_SYSFS");
	return (r && *r) ? r : "/sys";
}

static void refresh_volume(struct panel_state *st) {
	st->vol_pct = -1;
	st->vol_muted = false;
	char out[256];
	char *argv_wp[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
	if (pui_run_capture(argv_wp, out, sizeof(out), 300)) {
		char *vp = strstr(out, "Volume:");
		if (vp) {
			double v = atof(vp + 7);
			if (v < 0)
				v = 0;
			if (v > 2)
				v = 2;
			st->vol_pct = (int)lround(v * 100.0);
			st->vol_muted = strstr(out, "MUTED") != NULL;
		}
		return;
	}
	char *argv_pa[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
	if (pui_run_capture(argv_pa, out, sizeof(out), 300)) {
		char *pct = strchr(out, '%');
		if (pct) {
			char *d = pct;
			while (d > out && isdigit((unsigned char)d[-1]))
				d--;
			int pv = atoi(d);
			if (pv < 0)
				pv = 0;
			if (pv > 200)
				pv = 200;
			st->vol_pct = pv;
			char out2[128];
			char *argv_mute[] = { "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL };
			if (pui_run_capture(argv_mute, out2, sizeof(out2), 300))
				st->vol_muted = strstr(out2, "yes") != NULL;
		}
	}
}

static void refresh_battery(struct panel_state *st) {
	st->bat_pct = -1;
	st->bat_ok = false;
	st->bat_state[0] = 0;
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/power_supply", sysfs_root());
	DIR *dir = opendir(dirpath);
	if (!dir)
		return;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (strncmp(de->d_name, "BAT", 3) != 0)
			continue;
		char path[1408];
		snprintf(path, sizeof(path), "%s/%s/capacity", dirpath, de->d_name);
		char cap[32];
		if (!read_trim(path, cap, sizeof(cap)))
			continue;
		int pct = atoi(cap);
		if (pct < 0)
			pct = 0;
		if (pct > 100)
			pct = 100;
		snprintf(path, sizeof(path), "%s/%s/status", dirpath, de->d_name);
		char status[32] = "";
		read_trim(path, status, sizeof(status));
		if (strcmp(status, "Charging") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "Charging");
		else if (strcmp(status, "Full") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "Fully charged");
		else if (strcmp(status, "Not charging") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "Plugged in");
		else if (strcmp(status, "Discharging") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "On battery");
		else
			snprintf(st->bat_state, sizeof(st->bat_state), "Battery");
		st->bat_pct = pct;
		st->bat_ok = true;
		break;
	}
	closedir(dir);
}

static void refresh_network(struct panel_state *st) {
	st->net_up = false;
	st->net_known = false;
	st->net_iface[0] = 0;
	st->net_kind[0] = 0;
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/net", sysfs_root());
	DIR *dir = opendir(dirpath);
	if (!dir)
		return;
	st->net_known = true;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (de->d_name[0] == '.' || strcmp(de->d_name, "lo") == 0)
			continue;
		char path[1408];
		snprintf(path, sizeof(path), "%s/%s/operstate", dirpath, de->d_name);
		char state[32] = "";
		read_trim(path, state, sizeof(state));
		if (strcmp(state, "up") != 0 && strcmp(state, "unknown") != 0)
			continue;
		snprintf(path, sizeof(path), "%s/%s/carrier", dirpath, de->d_name);
		char carrier[8] = "";
		if (read_trim(path, carrier, sizeof(carrier)) && strcmp(carrier, "0") == 0)
			continue;
		snprintf(st->net_iface, sizeof(st->net_iface), "%.31s", de->d_name);
		snprintf(path, sizeof(path), "%s/%s/wireless", dirpath, de->d_name);
		bool wireless = access(path, F_OK) == 0 || strncmp(de->d_name, "wl", 2) == 0;
		snprintf(st->net_kind, sizeof(st->net_kind), "%s", wireless ? "Wi-Fi" : "Ethernet");
		st->net_up = true;
		break;
	}
	closedir(dir);
}

static void refresh_status(struct panel_state *st) {
	refresh_time(st);
	refresh_volume(st);
	refresh_battery(st);
	refresh_network(st);
}

/* ------------------------------------------------------------------ drawing */

static void add_button(struct panel_state *st, int kind, int arg,
		double x, double y, double w, double h) {
	if (st->nbtns >= P_MAX_BTNS)
		return;
	struct panel_btn *b = &st->btns[st->nbtns++];
	b->x = x;
	b->y = y;
	b->w = w;
	b->h = h;
	b->kind = kind;
	b->arg = arg;
}

static void fill_tinted(cairo_t *cr, uint32_t color, double alpha) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void draw_card(struct panel_state *st, cairo_t *cr, int width, int height, double sc) {
	double radius = 12.0 * sc;
	pui_rgba(cr, st->theme.bg);
	pui_rrect(cr, 0, 0, width, height, radius);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, 0.5 * sc, 0.5 * sc, width - sc, height - sc, radius);
	cairo_stroke(cr);
}

static void draw_button(cairo_t *cr, const struct panel_state *st, const char *font, double sc,
		int idx, double x, double y, double w, double h, const char *label,
		bool armed) {
	bool hover = st->hover == idx && !armed;
	double radius = 8.0 * sc;
	if (armed)
		fill_tinted(cr, st->theme.urgent, 0.24);
	else
		pui_rgba(cr, hover ? st->theme.selection : st->theme.bg_alt);
	pui_rrect(cr, x, y, w, h, radius);
	cairo_fill(cr);
	if (armed)
		pui_rgba(cr, st->theme.urgent);
	else if (hover)
		pui_rgba(cr, st->theme.accent);
	else
		pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, (hover || armed ? 1.4 : 1.0) * sc);
	pui_rrect(cr, x + 0.5 * sc, y + 0.5 * sc, w - sc, h - sc, radius);
	cairo_stroke(cr);
	pui_draw_text(cr, font, sc, label, x + 4.0 * sc, y, w - 8.0 * sc, h,
		armed ? st->theme.urgent : st->theme.fg, 1, true);
}

static void draw_tile(cairo_t *cr, const struct panel_state *st, const char *font, double sc,
		double x, double y, double w, double h, const char *label,
		const char *value, const char *sub) {
	double radius = 10.0 * sc;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, x, y, w, h, radius);
	cairo_fill(cr);
	double pad = 11.0 * sc;
	pui_draw_text(cr, font, sc * 0.85, label, x + pad, y + 8.0 * sc, w - 2.0 * pad, 18.0 * sc,
		st->theme.fg_dim, 0, true);
	pui_draw_text(cr, font, sc * 1.25, value, x + pad, y + 26.0 * sc, w - 2.0 * pad, 34.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 0.8, sub, x + pad, y + h - 26.0 * sc, w - 2.0 * pad, 18.0 * sc,
		st->theme.fg_dim, 0, true);
}

static void draw_footer(struct panel_state *st, cairo_t *cr, const char *font, double sc,
		double x, double y, double w, double h, const char *confirm_label) {
	if (confirm_label && *confirm_label) {
		char line[128];
		snprintf(line, sizeof(line), "Click \"%s\" again to confirm", confirm_label);
		pui_draw_text(cr, font, sc, line, x, y, w - 96.0 * sc, h, st->theme.urgent, 0, true);
		pui_draw_text(cr, font, sc, "Esc closes", x + w - 96.0 * sc, y, 96.0 * sc, h,
			st->theme.fg_dim, 2, false);
		return;
	}
	if (st->msg[0]) {
		pui_draw_text(cr, font, sc, st->msg, x, y, w, h,
			st->msg_kind == 1 ? st->theme.urgent : st->theme.accent, 0, true);
		return;
	}
	pui_draw_text(cr, font, sc, "Power actions need a second click", x, y, w, h,
		st->theme.fg_dim, 0, true);
}

static void draw_quicksettings(struct panel_state *st, cairo_t *cr, int width, int height,
		double sc, const char *font) {
	double pad = 18.0 * sc;
	double inner = width - 2.0 * pad;

	/* Header. */
	pui_draw_text(cr, font, sc * 1.35, "Quick settings", pad, pad, inner - 60.0 * sc, 28.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 0.85, "Esc", width - pad - 60.0 * sc, pad, 60.0 * sc, 28.0 * sc,
		st->theme.fg_dim, 2, false);
	char when[96];
	snprintf(when, sizeof(when), "%s  \xe2\x80\xa2  %s", st->date_line, st->time_hm);
	pui_draw_text(cr, font, sc, when, pad, pad + 32.0 * sc, inner, 20.0 * sc,
		st->theme.fg_dim, 0, true);

	/* Status tiles. */
	double ty = pad + 62.0 * sc;
	double tile_h = 86.0 * sc;
	double gap = 8.0 * sc;
	double tile_w = (inner - 2.0 * gap) / 3.0;
	char vbuf[32], sbuf[64];
	if (st->vol_pct >= 0) {
		if (st->vol_muted)
			snprintf(vbuf, sizeof(vbuf), "Muted");
		else
			snprintf(vbuf, sizeof(vbuf), "%d%%", st->vol_pct);
		snprintf(sbuf, sizeof(sbuf), "%s", st->vol_muted ? "Audio muted" : "Audio output");
	} else {
		snprintf(vbuf, sizeof(vbuf), "--");
		snprintf(sbuf, sizeof(sbuf), "No audio");
	}
	draw_tile(cr, st, font, sc, pad, ty, tile_w, tile_h, "Volume", vbuf, sbuf);
	if (!st->net_known) {
		snprintf(vbuf, sizeof(vbuf), "Unknown");
		sbuf[0] = 0;
	} else if (st->net_up) {
		snprintf(vbuf, sizeof(vbuf), "Online");
		snprintf(sbuf, sizeof(sbuf), "%s %s", st->net_kind, st->net_iface);
	} else {
		snprintf(vbuf, sizeof(vbuf), "Offline");
		snprintf(sbuf, sizeof(sbuf), "No connection");
	}
	draw_tile(cr, st, font, sc, pad + tile_w + gap, ty, tile_w, tile_h, "Network", vbuf, sbuf);
	if (st->bat_ok) {
		snprintf(vbuf, sizeof(vbuf), "%d%%", st->bat_pct);
		snprintf(sbuf, sizeof(sbuf), "%s", st->bat_state);
	} else {
		snprintf(vbuf, sizeof(vbuf), "--");
		snprintf(sbuf, sizeof(sbuf), "No battery");
	}
	draw_tile(cr, st, font, sc, pad + 2.0 * (tile_w + gap), ty, tile_w, tile_h, "Battery", vbuf, sbuf);

	/* Quick action buttons. */
	double qy = ty + tile_h + 14.0 * sc;
	double qh = 42.0 * sc;
	double qgap = 8.0 * sc;
	double qw = (inner - 2.0 * qgap) / 3.0;
	struct { int kind; const char *label; } quick[3] = {
		{ PB_SHOWDESK, "Show desktop" },
		{ PB_SWITCH_CAL, "Calendar" },
		{ PB_SETTINGS, "Settings" },
	};
	for (int i = 0; i < 3; i++) {
		int idx = st->nbtns;
		double bx = pad + i * (qw + qgap);
		add_button(st, quick[i].kind, 0, bx, qy, qw, qh);
		draw_button(cr, st, font, sc, idx, bx, qy, qw, qh, quick[i].label, false);
	}

	/* Power section. */
	double py = qy + qh + 18.0 * sc;
	pui_draw_text(cr, font, sc * 0.85, "Power", pad, py, inner, 18.0 * sc,
		st->theme.fg_dim, 0, false);
	double ppy = py + 20.0 * sc;
	double ph = 44.0 * sc;
	double pgap = 8.0 * sc;
	int npow = (int)(sizeof(power_actions) / sizeof(power_actions[0]));
	double pw = (inner - (npow - 1) * pgap) / npow;
	const char *confirm_label = NULL;
	bool confirm_on = confirm_active(st);
	for (int i = 0; i < npow; i++) {
		bool armed = confirm_on && strcmp(st->confirm_action, power_actions[i].action) == 0;
		if (armed)
			confirm_label = power_actions[i].label;
		int idx = st->nbtns;
		double bx = pad + i * (pw + pgap);
		add_button(st, PB_POWER, i, bx, ppy, pw, ph);
		draw_button(cr, st, font, sc, idx, bx, ppy, pw, ph, power_actions[i].label, armed);
	}

	/* Footer. */
	double fy = height - pad - 26.0 * sc;
	draw_footer(st, cr, font, sc, pad, fy, inner, 26.0 * sc, confirm_label);
}

static int days_in_month(int year, int month) {
	static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (month < 0 || month > 11)
		return 30;
	if (month == 1) {
		bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
		return 28 + (leap ? 1 : 0);
	}
	return dm[month];
}

static void draw_calendar(struct panel_state *st, cairo_t *cr, int width, int height,
		double sc, const char *font) {
	static const char *months[12] = {
		"January", "February", "March", "April", "May", "June",
		"July", "August", "September", "October", "November", "December",
	};
	static const char *wdays[7] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
	double pad = 18.0 * sc;
	double inner = width - 2.0 * pad;

	time_t t = time(NULL);
	struct tm now;
	localtime_r(&t, &now);

	/* Header: month title and current time. */
	char title[64];
	snprintf(title, sizeof(title), "%s %d", months[st->view_month], st->view_year);
	pui_draw_text(cr, font, sc * 1.35, title, pad, pad, inner - 90.0 * sc, 30.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 1.35, st->time_hm, width - pad - 90.0 * sc, pad, 90.0 * sc, 30.0 * sc,
		st->theme.accent, 2, false);

	/* Month navigation: < Today >. */
	double ny = pad + 40.0 * sc;
	double nh = 28.0 * sc;
	int idx = st->nbtns;
	add_button(st, PB_PREV, 0, pad, ny, 30.0 * sc, nh);
	draw_button(cr, st, font, sc, idx, pad, ny, 30.0 * sc, nh, "<", false);
	idx = st->nbtns;
	add_button(st, PB_TODAY, 0, pad + 36.0 * sc, ny, 56.0 * sc, nh);
	draw_button(cr, st, font, sc, idx, pad + 36.0 * sc, ny, 56.0 * sc, nh, "Today", false);
	idx = st->nbtns;
	add_button(st, PB_NEXT, 0, pad + 98.0 * sc, ny, 30.0 * sc, nh);
	draw_button(cr, st, font, sc, idx, pad + 98.0 * sc, ny, 30.0 * sc, nh, ">", false);
	pui_draw_text(cr, font, sc * 0.85, "Esc", width - pad - 50.0 * sc, ny, 50.0 * sc, nh,
		st->theme.fg_dim, 2, false);

	/* Weekday header. */
	double wy = pad + 78.0 * sc;
	double cell_w = inner / 7.0;
	for (int c = 0; c < 7; c++) {
		pui_draw_text(cr, font, sc * 0.85, wdays[c], pad + c * cell_w, wy, cell_w, 22.0 * sc,
			st->theme.fg_dim, 1, false);
	}

	/* Month grid. */
	struct tm first;
	memset(&first, 0, sizeof(first));
	first.tm_year = st->view_year - 1900;
	first.tm_mon = st->view_month;
	first.tm_mday = 1;
	first.tm_hour = 12;
	first.tm_isdst = -1;
	mktime(&first);
	int start_col = (first.tm_wday + 6) % 7; /* Monday first */
	int ndays = days_in_month(st->view_year, st->view_month);

	double footer_h = 42.0 * sc;
	double footer_y = height - pad - footer_h;
	double grid_top = wy + 28.0 * sc;
	double grid_bottom = footer_y - 10.0 * sc;
	double row_h = (grid_bottom - grid_top) / 6.0;
	if (row_h < 20.0 * sc)
		row_h = 20.0 * sc;
	bool is_current_month = (st->view_year == now.tm_year + 1900 &&
		st->view_month == now.tm_mon);
	for (int d = 1; d <= ndays; d++) {
		int pos = start_col + d - 1;
		int row = pos / 7;
		int col = pos % 7;
		if (row >= 6)
			break;
		double cx = pad + col * cell_w;
		double cy = grid_top + row * row_h;
		bool is_today = is_current_month && d == now.tm_mday;
		if (is_today) {
			double rad = fmin(cell_w, row_h) * 0.40;
			double ccx = cx + cell_w / 2.0;
			double ccy = cy + row_h / 2.0;
			pui_rgba(cr, st->theme.accent);
			cairo_arc(cr, ccx, ccy, rad, 0, 6.283185307179586);
			cairo_fill(cr);
			char num[16];
			snprintf(num, sizeof(num), "%d", d);
			pui_draw_text(cr, font, sc, num, cx, cy, cell_w, row_h, st->theme.bg, 1, false);
		} else {
			char num[16];
			snprintf(num, sizeof(num), "%d", d);
			bool weekend = (col >= 5);
			pui_draw_text(cr, font, sc, num, cx, cy, cell_w, row_h,
				weekend ? st->theme.fg_dim : st->theme.fg, 1, false);
		}
	}

	/* Footer buttons. */
	double fgap = 8.0 * sc;
	double fw = (inner - fgap) / 2.0;
	idx = st->nbtns;
	add_button(st, PB_SWITCH_QS, 0, pad, footer_y, fw, footer_h);
	draw_button(cr, st, font, sc, idx, pad, footer_y, fw, footer_h, "Quick settings", false);
	idx = st->nbtns;
	add_button(st, PB_SETTINGS, 0, pad + fw + fgap, footer_y, fw, footer_h);
	draw_button(cr, st, font, sc, idx, pad + fw + fgap, footer_y, fw, footer_h, "Settings", false);
}

static void draw_panel(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct panel_state *st = user;
	if (width <= 0 || height <= 0)
		return;
	/* Layout the whole frame before painting. Button order is deterministic for a
	 * given mode, so the persistent hover index stays valid; clamp it if the layout
	 * ever shrinks. */
	st->nbtns = 0;
	double sc = ui_scale_of(st);
	const char *font = st->config.font[0] ? st->config.font : "Sans 10";
	draw_card(st, cr, width, height, sc);
	if (st->calendar)
		draw_calendar(st, cr, width, height, sc, font);
	else
		draw_quicksettings(st, cr, width, height, sc, font);
	if (st->hover >= st->nbtns)
		st->hover = -1;
}

/* ------------------------------------------------------------------ input */

static int button_at(const struct panel_state *st, double px, double py) {
	for (int i = st->nbtns - 1; i >= 0; i--) {
		const struct panel_btn *b = &st->btns[i];
		if (px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h)
			return i;
	}
	return -1;
}

static void clear_confirm(struct panel_state *st) {
	st->confirm_action[0] = 0;
	st->confirm_until = 0;
}

static void power_press(struct panel_state *st, int arg) {
	if (arg < 0 || arg >= (int)(sizeof(power_actions) / sizeof(power_actions[0])))
		return;
	const char *act = power_actions[arg].action;
	const char *label = power_actions[arg].label;
	if (confirm_active(st) && strcmp(st->confirm_action, act) == 0) {
		char line[64];
		snprintf(line, sizeof(line), "power %s --yes", act);
		bool ok = panel_ipc(line);
		clear_confirm(st);
		if (!ok) {
			set_msg(st, 1, "No compositor reachable for %s", label);
			pui_app_request_redraw(st->app);
			return;
		}
		st->msg[0] = 0;
		pui_app_quit(st->app);
		return;
	}
	snprintf(st->confirm_action, sizeof(st->confirm_action), "%s", act);
	st->confirm_until = now_ms() + 5000;
	st->msg[0] = 0;
	pui_app_request_redraw(st->app);
}

static void shift_month(struct panel_state *st, int delta) {
	int m = st->view_month + delta;
	int y = st->view_year;
	while (m < 0) {
		m += 12;
		y--;
	}
	while (m > 11) {
		m -= 12;
		y++;
	}
	if (y < 1970)
		y = 1970;
	if (y > 2200)
		y = 2200;
	st->view_month = m;
	st->view_year = y;
}

static void activate_button(struct panel_state *st, int idx) {
	if (idx < 0 || idx >= st->nbtns)
		return;
	struct panel_btn b = st->btns[idx];
	switch (b.kind) {
	case PB_SETTINGS:
		clear_confirm(st);
		panel_ipc("spawn polaris-settings");
		pui_app_quit(st->app);
		break;
	case PB_SHOWDESK:
		clear_confirm(st);
		if (panel_ipc("showdesktop"))
			set_msg(st, 0, "Show desktop toggled");
		else
			set_msg(st, 1, "No compositor reachable");
		pui_app_request_redraw(st->app);
		break;
	case PB_SWITCH_CAL:
		clear_confirm(st);
		panel_ipc("panel calendar");
		pui_app_quit(st->app);
		break;
	case PB_SWITCH_QS:
		clear_confirm(st);
		panel_ipc("panel quicksettings");
		pui_app_quit(st->app);
		break;
	case PB_POWER:
		power_press(st, b.arg);
		break;
	case PB_PREV:
		clear_confirm(st);
		shift_month(st, -1);
		pui_app_request_redraw(st->app);
		break;
	case PB_NEXT:
		clear_confirm(st);
		shift_month(st, 1);
		pui_app_request_redraw(st->app);
		break;
	case PB_TODAY: {
		clear_confirm(st);
		time_t t = time(NULL);
		struct tm tmv;
		localtime_r(&t, &tmv);
		st->view_year = tmv.tm_year + 1900;
		st->view_month = tmv.tm_mon;
		pui_app_request_redraw(st->app);
		break;
	}
	default:
		break;
	}
}

static void panel_pointer_motion(struct pui_app *app, double px, double py, void *user) {
	(void)app;
	struct panel_state *st = user;
	int idx = button_at(st, px, py);
	if (idx != st->hover) {
		st->hover = idx;
		pui_app_request_redraw(st->app);
	}
}

static void panel_pointer_leave(struct pui_app *app, void *user) {
	struct panel_state *st = user;
	if (st->hover != -1) {
		st->hover = -1;
		pui_app_request_redraw(app);
	}
}

static void panel_pointer_button(struct pui_app *app, double px, double py,
		uint32_t button, bool pressed, void *user) {
	(void)app;
	struct panel_state *st = user;
	if (!pressed || button != BTN_LEFT)
		return;
	int idx = button_at(st, px, py);
	if (idx < 0)
		return;
	activate_button(st, idx);
}

static void panel_key(struct pui_app *app, xkb_keysym_t sym, const char *text,
		uint32_t mods, bool pressed, void *user) {
	(void)text;
	(void)mods;
	(void)app;
	struct panel_state *st = user;
	if (!pressed || sym != XKB_KEY_Escape)
		return;
	if (confirm_active(st)) {
		clear_confirm(st);
		set_msg(st, 0, "Cancelled");
		pui_app_request_redraw(st->app);
		return;
	}
	pui_app_quit(st->app);
}

static void panel_configure(struct pui_app *app, int width, int height, void *user) {
	(void)app;
	(void)width;
	(void)height;
	struct panel_state *st = user;
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void panel_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static const struct pui_callbacks panel_callbacks = {
	.draw = draw_panel,
	.pointer_motion = panel_pointer_motion,
	.pointer_button = panel_pointer_button,
	.pointer_leave = panel_pointer_leave,
	.key = panel_key,
	.configure = panel_configure,
	.closed = panel_closed,
};

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv) {
	const char *mode = "quicksettings";
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-panel %s\n", POLARIS_VERSION);
			return 0;
		} else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
			mode = argv[++i];
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf("Usage: polaris-panel [--mode quicksettings|calendar] [--version]\n");
			return 0;
		}
	}
	struct panel_state *st = xcalloc(1, sizeof(*st));
	if (!st)
		return 1;
	st->hover = -1;
	st->calendar = strcmp(mode, "calendar") == 0;
	char *dir = polaris_config_dir();
	char *path = dir ? path_join(dir, "config") : NULL;
	pconfig_defaults(&st->config);
	if (path)
		pconfig_load(&st->config, path);
	free(path);
	free(dir);
	if (!ptheme_load(&st->theme, st->config.theme))
		ptheme_load(&st->theme, "polestar");

	time_t tnow = time(NULL);
	struct tm tmv;
	localtime_r(&tnow, &tmv);
	st->view_year = tmv.tm_year + 1900;
	st->view_month = tmv.tm_mon;
	refresh_status(st);
	st->next_status_at = now_ms() + 5000;

	double sc = ui_scale_of(st);
	st->pref_w = (int)lround(380.0 * sc);
	st->pref_h = (int)lround((st->calendar ? 430.0 : 368.0) * sc);
	st->app = pui_app_create("polaris-panel",
		st->calendar ? "Polaris Calendar" : "Polaris Quick Settings",
		st->pref_w, st->pref_h, &panel_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-panel: cannot create Wayland window");
		free(st);
		return 1;
	}
	pui_app_request_redraw(st->app);
	signal(SIGPIPE, SIG_IGN);
	while (!pui_app_should_quit(st->app)) {
		int64_t now = now_ms();
		bool redraw = false;
		if (st->confirm_action[0] && now >= st->confirm_until) {
			clear_confirm(st);
			redraw = true;
		}
		if (st->msg[0] && now >= st->msg_until) {
			st->msg[0] = 0;
			redraw = true;
		}
		if (time(NULL) != st->last_time) {
			refresh_time(st);
			redraw = true;
		}
		if (now >= st->next_status_at) {
			refresh_status(st);
			st->next_status_at = now + 5000;
			redraw = true;
		}
		if (redraw)
			pui_app_request_redraw(st->app);
		now = now_ms();
		int64_t timeout = 1000 - (now % 1000);
		int64_t status_in = st->next_status_at - now;
		if (status_in < timeout)
			timeout = status_in;
		if (timeout < 0)
			timeout = 0;
		if (timeout > 1000)
			timeout = 1000;
		if (pui_app_iterate(st->app, (int)timeout) < 0)
			break;
	}
	if (st->app)
		pui_app_destroy(st->app);
	free(st);
	return 0;
}