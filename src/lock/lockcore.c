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

static struct locklayout g_layout_cfg;
static bool g_layout_has;

const struct locklayout *lock_layout_config(void) {
	return g_layout_has ? &g_layout_cfg : NULL;
}

void lock_layout_set_config(const struct locklayout *cfg) {
	if (!cfg) {
		g_layout_has = false;
		return;
	}
	g_layout_cfg = *cfg;
	g_layout_has = true;
}

static void apply_rect(double cx, double cy, double cw, double ch, bool visible,
		double pw, double ph, struct lock_rect *r) {
	if (!r)
		return;
	if (!visible || !(cw > 0.0) || !(ch > 0.0)) {
		memset(r, 0, sizeof(*r));
		return;
	}
	double x = floor(cx * pw + 0.5);
	double y = floor(cy * ph + 0.5);
	double x2 = floor((cx + cw) * pw + 0.5);
	double y2 = floor((cy + ch) * ph + 0.5);
	if (x2 <= x)
		x2 = x + 1.0;
	if (y2 <= y)
		y2 = y + 1.0;
	r->x = x;
	r->y = y;
	r->w = x2 - x;
	r->h = y2 - y;
}

static void apply_card(const struct locklayout_card *c, double pw, double ph,
		struct lock_rect *r) {
	if (!c || !r)
		return;
	apply_rect(c->x, c->y, c->w, c->h, c->visible, pw, ph, r);
}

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

	/* Reference layout: a small brand mark top-left, the clock/date/tagline
	 * stack top-centre, the seal low-centre with the hint/chevron under it,
	 * and compact cards in the two side columns (system + quote on the
	 * left, session bottom-right). */
	out->brand_x = LOCK_CARD_MARGIN * s;
	out->brand_y = 32.0 * s;
	out->clock_x = cx * s;
	out->clock_y = V * 0.09 * s;
	out->clock_h = 150.0 * s;
	out->date_y = out->clock_y + 180.0 * s;
	out->tag_y = out->date_y + 44.0 * s;
	out->tag_w = 420.0 * s;

	out->seal_x = cx * s;
	out->seal_y = V * 0.73 * s;
	out->seal_r = 72.0 * s;

	/* Left column: SYSTEM card in the upper-middle, quote card at the
	 * bottom. Right column: SESSION card at the bottom with the power
	 * button in its lower-right corner. The card areas never cross the
	 * centre column, so the prompt/seal can never overlap them. */
	double quote_y = V - LOCK_CARD_BOTTOM - LOCK_CARD_QUOTE_H;
	double mon_y = V * 0.31;
	if (mon_y + LOCK_CARD_MONITOR_H > quote_y - 10.0)
		mon_y = quote_y - 10.0 - LOCK_CARD_MONITOR_H;
	if (mon_y < 96.0)
		mon_y = 96.0;
	out->monitor = rect_units(LOCK_CARD_MARGIN, mon_y,
		LOCK_CARD_W, LOCK_CARD_MONITOR_H, s);
	out->quote_card = rect_units(LOCK_CARD_MARGIN, quote_y,
		LOCK_CARD_W, LOCK_CARD_QUOTE_H, s);
	out->session = rect_units(U - LOCK_CARD_MARGIN - LOCK_CARD_W,
		V - LOCK_CARD_BOTTOM - LOCK_CARD_SESSION_H, LOCK_CARD_W,
		LOCK_CARD_SESSION_H, s);

	/* Password prompt opens under the seal; when it is hidden the hint
	 * sits directly under the seal instead (drawn from hint_seal_y). */
	double pw = fmin(480.0, U - 48.0);
	out->prompt = rect_units(cx - pw / 2.0,
		(V * 0.73 + 72.0 + 30.0), pw, 62.0, s);
	out->hint_seal_y = (V * 0.73 + 72.0 + 12.0) * s;
	out->hint_y = out->prompt.y + out->prompt.h + 8.0 * s;
	out->chevron_y = out->hint_y + 26.0 * s;
	out->chevron_seal_y = out->hint_seal_y + 26.0 * s;

	/* Optional user layout: card rectangles are normalized to the surface,
	 * so the same file keeps cards in place across resolutions. Hidden cards
	 * get a zero rect and are not drawn or hit-tested. */
	if (g_layout_has) {
		apply_card(&g_layout_cfg.cards[LOCKLAYOUT_CARD_MONITOR], w, h,
			&out->monitor);
		apply_card(&g_layout_cfg.cards[LOCKLAYOUT_CARD_SESSION], w, h,
			&out->session);
		apply_card(&g_layout_cfg.cards[LOCKLAYOUT_CARD_QUOTE], w, h,
			&out->quote_card);
		apply_card(&g_layout_cfg.cards[LOCKLAYOUT_CARD_MEDIA], w, h,
			&out->media_card);
		out->custom_count = g_layout_cfg.custom_count;
		for (int i = 0; i < g_layout_cfg.custom_count &&
				i < LOCKLAYOUT_MAX_CUSTOM; i++) {
			const struct locklayout_custom_card *cc = &g_layout_cfg.custom[i];
			apply_rect(cc->x, cc->y, cc->w, cc->h, cc->visible, w, h,
				&out->custom[i]);
		}
		out->side = true;
	}

	/* Power button in the session card's bottom-right corner. It keeps the
	 * same anchor when the session card is hidden so the layout stays stable. */
	double pb_x = U - LOCK_CARD_MARGIN - 14.0 - LOCK_POWER_BTN;
	double pb_y = V - LOCK_CARD_BOTTOM - 14.0 - LOCK_POWER_BTN;
	if (out->session.w > 0.0 && out->session.h > 0.0 && s > 0.0) {
		pb_x = (out->session.x + out->session.w) / s - 14.0 - LOCK_POWER_BTN;
		pb_y = (out->session.y + out->session.h) / s - 14.0 - LOCK_POWER_BTN;
	}
	out->power_btn = rect_units(pb_x, pb_y, LOCK_POWER_BTN, LOCK_POWER_BTN, s);

	double menu_h = LOCK_MENU_ITEMS * LOCK_MENU_ITEM_H;
	double mx = U - LOCK_CARD_MARGIN - LOCK_MENU_W;
	double my = (pb_y - 14.0) - menu_h;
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

int lock_hit_media(const struct lock_layout *l, double x, double y) {
	if (!l || l->media_card.w <= 0.0 || l->media_card.h <= 0.0)
		return 0;
	struct lock_rect c = l->media_card;
	double strip = 38.0 * l->s;
	if (strip > c.h)
		strip = c.h;
	if (x < c.x || x >= c.x + c.w || y < c.y + c.h - strip ||
			y >= c.y + c.h)
		return 0;
	double rel = (x - c.x) / c.w;
	if (rel < 1.0 / 3.0)
		return 1;
	if (rel < 2.0 / 3.0)
		return 2;
	return 3;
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
	static const char *const units[] = { "B/s", "KB/s", "MB/s", "GB/s" };
	double v = bytes_per_sec;
	if (v < 0 || !isfinite(v))
		v = 0;
	int u = 0;
	while (u < 3 && v >= 1024.0) {
		v /= 1024.0;
		u++;
	}
	/* Round with the printed precision first; if that reaches 1024, step
	 * up a unit so "1024 KB/s" never appears in place of "1.0 MB/s". */
	for (;;) {
		bool whole = (u == 0 || v >= 100.0);
		double r = whole ? floor(v + 0.5) : floor(v * 10.0 + 0.5) / 10.0;
		if (r >= 1024.0 && u < 3) {
			v /= 1024.0;
			u++;
			continue;
		}
		if (whole)
			snprintf(out, cap, "%.0f %s", v, units[u]);
		else
			snprintf(out, cap, "%.1f %s", v, units[u]);
		break;
	}
}
