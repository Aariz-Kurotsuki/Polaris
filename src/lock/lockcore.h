#ifndef POLARIS_LOCK_CORE_H
#define POLARIS_LOCK_CORE_H

#include <stdbool.h>
#include <stddef.h>

#include "locklayout.h"

/* Pure layout and small helpers shared by the lock client, its unit tests and
 * the --print-layout test hook. All rectangles are in surface-local pixels;
 * constants are expressed in 1920x1080 design units and multiplied by scale. */

#define LOCK_QUOTE_DEFAULT "Look up. The night is full of quiet light."
#define LOCK_QUOTE_MAX 240
#define LOCK_TAGLINE "Beyond the desktop"
#define LOCK_CARD_W 330.0
#define LOCK_CARD_MONITOR_H 212.0
#define LOCK_CARD_SESSION_H 164.0
#define LOCK_CARD_QUOTE_H 116.0
#define LOCK_CARD_MARGIN 40.0
#define LOCK_CARD_BOTTOM 44.0
#define LOCK_POWER_BTN 42.0
#define LOCK_MENU_W 250.0
#define LOCK_MENU_ITEM_H 46.0
#define LOCK_MENU_ITEMS 4

extern const char *const lock_power_actions[LOCK_MENU_ITEMS];
extern const char *const lock_power_labels[LOCK_MENU_ITEMS];

struct lock_rect {
	double x, y, w, h;
};

struct lock_layout {
	double s;          /* design unit -> surface pixel */
	double U, V;       /* surface size in design units */
	bool side;         /* side cards fit beside the centre column */
	struct lock_rect monitor;
	struct lock_rect session;
	struct lock_rect quote_card;
	struct lock_rect media_card;
	struct lock_rect custom[LOCKLAYOUT_MAX_CUSTOM];
	int custom_count;
	struct lock_rect prompt;
	struct lock_rect power_btn;
	struct lock_rect menu;
	struct lock_rect menu_items[LOCK_MENU_ITEMS];
	struct lock_rect confirm;
	struct lock_rect confirm_cancel;
	struct lock_rect confirm_ok;
	double clock_x, clock_y, clock_h;
	double date_y;
	double tag_y, tag_w; /* single tagline with thin side rules under the date */
	double seal_x, seal_y, seal_r;
	double hint_y, hint_seal_y;
	double chevron_y, chevron_seal_y;
	double brand_x, brand_y;
};

/* ui_scale is the configured UI scale, clamped to 0.75..1.25 for the lock
 * layout so the clock, seal and prompt never collide on unusual sizes. */
void lock_layout_compute(double w, double h, double ui_scale,
	struct lock_layout *out);
/* Applies a user lock-layout file (card positions/visibility) to every
 * subsequent lock_layout_compute() until cleared with NULL. */
void lock_layout_set_config(const struct locklayout *cfg);
/* Active lock-layout config (read-only), or NULL when defaults are used. */
const struct locklayout *lock_layout_config(void);
bool lock_hit_seal(const struct lock_layout *l, double x, double y);
bool lock_hit_power(const struct lock_layout *l, double x, double y);
int lock_hit_menu_item(const struct lock_layout *l, double x, double y); /* 0..3 or -1 */
/* Media card controls: 0 none, 1 previous, 2 play/pause, 3 next. */
int lock_hit_media(const struct lock_layout *l, double x, double y);
int lock_hit_confirm(const struct lock_layout *l, double x, double y); /* 1 cancel, 2 ok, 0 none */

/* Formats into out; always NUL-terminates. */
void lock_format_uptime(unsigned long long seconds, char *out, size_t cap);
void lock_format_rate(double bytes_per_sec, char *out, size_t cap);

#endif
