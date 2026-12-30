#include "lockcore.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

const char *const lock_power_actions[LOCK_MENU_ITEMS] = {
	"suspend", "reboot", "poweroff", "logout"
};
const char *const lock_power_labels[LOCK_MENU_ITEMS] = {
	"Suspend", "Restart", "Power off", "Log out"
};

static struct lock_rect rect_units(double x, double y, double w, double h, double s) {
	struct lock_rect r = { x * s, y * s, w * s, h * s };
	return r;
}

static bool rect_contains(const struct lock_rect *r, double x, double y) {
	return r && x >= r->x && y >= r->y && x < r->x + r->w && y < r->y + r->h;
}

void lock_layout_compute(double w, double h, double ui_scale, struct lock_layout *out) {
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (!(w > 0) || !(h > 0))
		return;
	double ui = ui_scale;
	if (!isfinite(ui))
		ui = 1.0;
	if (ui < 0.75)
		ui = 0.75;
	if (ui > 1.25)
		ui = 1.25;
	double s = fmin(w / 1920.0, h / 1080.0) * ui;
	if (s < 0.01)
		s = 0.01;
	double U = w / s, V = h / s;
	out->s = s;
	out->U = U;
	out->V = V;
	out->side = U >= 1500.0;

	double cx = U / 2.0;
	out->seal_x = cx * s;
	out->seal_y = V * 0.49 * s;
	out->seal_r = 72.0 * s;
	/* The clock, date and quote are stacked above the seal with fixed
	 * spacing so the block never collapses into the emblem when the UI
	 * scale grows (V can be as small as 864 design units at ui_scale 1.25).
	 * The constellation reaches 1.42 * seal_r above the seal centre. */
	out->clock_x = cx * s;
	out->clock_y = (V * 0.49 - 330.0) * s;
	out->clock_h = 110.0 * s;
	out->date_y = (V * 0.49 - 218.0) * s;
	out->quote_x = (cx - 330.0) * s;
	out->quote_y = (V * 0.49 - 178.0) * s;
	out->quote_w = 660.0 * s;

	double pw = fmin(560.0, U - 48.0);
	out->prompt = rect_units(cx - pw / 2.0, V * 0.68 - 35.0, pw, 70.0, s);
	out->hint_y = (V * 0.68 + 56.0) * s;

	out->monitor = rect_units(LOCK_CARD_MARGIN, V / 2.0 - 140.0,
		LOCK_CARD_W, LOCK_CARD_H, s);
	out->session = rect_units(U - LOCK_CARD_MARGIN - LOCK_CARD_W,
		V / 2.0 - 140.0, LOCK_CARD_W, LOCK_CARD_H, s);

	/* Power button in the session card's bottom-right corner. It keeps the
	 * same anchor when the session card is hidden so the layout stays stable. */
	double pb_x = U - LOCK_CARD_MARGIN - 48.0;
	double pb_y = V / 2.0 - 140.0 + LOCK_CARD_H - 48.0;
	out->power_btn = rect_units(pb_x - 24.0, pb_y - 24.0, 48.0, 48.0, s);

	double menu_h = LOCK_MENU_ITEMS * LOCK_MENU_ITEM_H;
	double mx = U - LOCK_CARD_MARGIN - LOCK_MENU_W;
	double my = (pb_y - 26.0) - menu_h;
	if (my < 16.0)
		my = 16.0;
	out->menu = rect_units(mx, my, LOCK_MENU_W, menu_h, s);
	for (int i = 0; i < LOCK_MENU_ITEMS; i++)
		out->menu_items[i] = rect_units(mx, my + i * LOCK_MENU_ITEM_H,
			LOCK_MENU_W, LOCK_MENU_ITEM_H, s);

	double cw = fmin(480.0, U - 48.0), ch = 220.0;
	double cx0 = (U - cw) / 2.0, cy0 = (V - ch) / 2.0;
	out->confirm = rect_units(cx0, cy0, cw, ch, s);
	out->confirm_cancel = rect_units(cx0 + cw - 240.0, cy0 + ch - 72.0,
		104.0, 42.0, s);
	out->confirm_ok = rect_units(cx0 + cw - 124.0, cy0 + ch - 72.0,
		104.0, 42.0, s);
}

bool lock_hit_seal(const struct lock_layout *l, double x, double y) {
	if (!l || l->seal_r <= 0)
		return false;
	double dx = x - l->seal_x, dy = y - l->seal_y;
	double r = l->seal_r * 1.18;
	return dx * dx + dy * dy <= r * r;
}

bool lock_hit_power(const struct lock_layout *l, double x, double y) {
	return l && rect_contains(&l->power_btn, x, y);
}

int lock_hit_menu_item(const struct lock_layout *l, double x, double y) {
	if (!l || !rect_contains(&l->menu, x, y))
		return -1;
	for (int i = 0; i < LOCK_MENU_ITEMS; i++)
		if (rect_contains(&l->menu_items[i], x, y))
			return i;
	return -1;
}

int lock_hit_confirm(const struct lock_layout *l, double x, double y) {
	if (!l)
		return 0;
	if (rect_contains(&l->confirm_ok, x, y))
		return 2;
	if (rect_contains(&l->confirm_cancel, x, y))
		return 1;
	return 0;
}

void lock_format_uptime(unsigned long long seconds, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	unsigned long long days = seconds / 86400ULL;
	unsigned long long hours = (seconds % 86400ULL) / 3600ULL;
	unsigned long long mins = (seconds % 3600ULL) / 60ULL;
	if (days > 0)
		snprintf(out, cap, "%llud %lluh %02llum", days, hours, mins);
	else if (hours > 0)
		snprintf(out, cap, "%lluh %02llum", hours, mins);
	else
		snprintf(out, cap, "%llum", mins);
}

void lock_format_rate(double bytes_per_sec, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	const char *unit = "B/s";
	double v = bytes_per_sec;
	if (v < 0 || !isfinite(v))
		v = 0;
	if (v >= 1024.0 * 1024.0) {
		v /= 1024.0 * 1024.0;
		unit = "MB/s";
	} else if (v >= 1024.0) {
		v /= 1024.0;
		unit = "KB/s";
	}
	if (v >= 100.0 || strcmp(unit, "B/s") == 0)
		snprintf(out, cap, "%.0f %s", v, unit);
	else
		snprintf(out, cap, "%.1f %s", v, unit);
}
