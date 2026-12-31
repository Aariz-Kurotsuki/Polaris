#ifndef POLARIS_LOCKLAYOUT_H
#define POLARIS_LOCKLAYOUT_H

#include <stdbool.h>
#include <stddef.h>

/* Persistent, validated lock-screen layout for Polaris.
 *
 * File: ${XDG_CONFIG_HOME:-$HOME/.config}/polaris/lock-layout.json
 * Format: JSON, version 1. Unknown keys are ignored. Missing or corrupt files
 * fall back to locklayout_defaults().
 *
 * Coordinates are normalized top-left card positions: x and y are the card's
 * top-left corner as fractions of the surface width and height, while w and h
 * are fractions of the surface width and height. A card must stay fully on
 * screen: 0 <= x <= 1 - w and 0 <= y <= 1 - h. Card sizes are 0.02..1.0.
 */

#define LOCKLAYOUT_VERSION 1
#define LOCKLAYOUT_CARD_COUNT 4
#define LOCKLAYOUT_CARD_ID_MAX 16
#define LOCKLAYOUT_MAX_CUSTOM 8
#define LOCKLAYOUT_CUSTOM_ID_MAX 24
#define LOCKLAYOUT_CUSTOM_TYPE_MAX 16
#define LOCKLAYOUT_CUSTOM_TITLE_MAX 64
#define LOCKLAYOUT_CUSTOM_CONTENT_MAX 512
#define LOCKLAYOUT_CUSTOM_CARD_MIN_H 0.04
#define LOCKLAYOUT_COLOR_MAX 8
#define LOCKLAYOUT_MAX_FILE (64u * 1024u)
#define LOCKLAYOUT_PATH_MAX 4096

#define LOCKLAYOUT_CARD_MIN_SIZE 0.02
#define LOCKLAYOUT_CARD_MAX_SIZE 1.0
#define LOCKLAYOUT_OPACITY_MIN 0.4
#define LOCKLAYOUT_OPACITY_MAX 1.0
#define LOCKLAYOUT_RADIUS_MIN 0.0
#define LOCKLAYOUT_RADIUS_MAX 40.0
#define LOCKLAYOUT_FONT_SCALE_MIN 0.75
#define LOCKLAYOUT_FONT_SCALE_MAX 1.5
#define LOCKLAYOUT_GRID_SNAP_MIN 0.01
#define LOCKLAYOUT_GRID_SNAP_MAX 0.10

/* Fixed card slots, in serialization order. */
enum locklayout_card_slot {
	LOCKLAYOUT_CARD_MONITOR = 0,
	LOCKLAYOUT_CARD_SESSION = 1,
	LOCKLAYOUT_CARD_QUOTE = 2,
	LOCKLAYOUT_CARD_MEDIA = 3,
};

struct locklayout_card {
	char id[LOCKLAYOUT_CARD_ID_MAX]; /* monitor | session | quote | media */
	bool visible;
	double x, y; /* normalized top-left corner, 0..1 */
	double w, h; /* normalized width/height, 0.02..1.0 */
};

/* User-defined cards. Types: text, quote, notes (text content), image
 * (content = image/GIF path), clock (title, content = "time"|"date"|"both"),
 * stat (content = cpu|memory|disk|battery|uptime|net), countdown (content =
 * "YYYY-MM-DD HH:MM" or "HH:MM:SS" target; optional title), weather (manual
 * text, no network) and notifications (unread count from Polaris state).
 * Content is plain text only - never commands, scripts or markup. */
struct locklayout_custom_card {
	char id[LOCKLAYOUT_CUSTOM_ID_MAX];
	char type[LOCKLAYOUT_CUSTOM_TYPE_MAX];
	char title[LOCKLAYOUT_CUSTOM_TITLE_MAX];
	char content[LOCKLAYOUT_CUSTOM_CONTENT_MAX];
	bool visible;
	double x, y, w, h;
	char color[LOCKLAYOUT_COLOR_MAX]; /* "" = theme fg, else #rrggbb */
	double opacity;     /* 0.4..1.0 */
	bool blur;          /* soften the backdrop behind this card */
	double radius;      /* 0..40 */
	double font_scale;  /* 0.75..1.5 */
};

struct locklayout_style {
	char bg_color[LOCKLAYOUT_COLOR_MAX];     /* "#rrggbb" */
	char fg_color[LOCKLAYOUT_COLOR_MAX];     /* "#rrggbb" */
	char accent_color[LOCKLAYOUT_COLOR_MAX]; /* "#rrggbb" */
	double opacity;     /* 0.4..1.0 */
	double radius;      /* 0..40 corner radius */
	double font_scale;  /* 0.75..1.5 */
	double grid_snap;   /* 0.01..0.10 normalized */
	bool show_media;
	bool show_caps;
	bool show_stats;
};

struct locklayout {
	int version; /* always LOCKLAYOUT_VERSION (1) */
	struct locklayout_card cards[LOCKLAYOUT_CARD_COUNT];
	int custom_count; /* 0..LOCKLAYOUT_MAX_CUSTOM */
	struct locklayout_custom_card custom[LOCKLAYOUT_MAX_CUSTOM];
	struct locklayout_style style;
	bool dirty; /* set by locklayout_card_set; load/defaults clear it */
};

/* Fills out with built-in defaults (all four cards, media hidden). Safe on NULL. */
void locklayout_defaults(struct locklayout *out);

/* Resolves the config path into buf. Returns buf on success, or NULL when buf
 * is too small or neither an absolute XDG_CONFIG_HOME nor HOME is available. */
const char *locklayout_path(char *buf, size_t cap);

/* Loads the config file. Always fills out (defaults first). Returns false and
 * leaves defaults when the file is missing, unreadable, a symlink, oversized,
 * invalid JSON, or has an unsupported version. */
bool locklayout_load(struct locklayout *out);

/* Atomically writes the config: mode-0600 temp file in the same directory via
 * openat(O_EXCL|O_NOFOLLOW), write, fsync, close, renameat, directory fsync.
 * Replaces a symlink at the destination rather than following it. The final
 * polaris directory is created 0700 when missing and must be owned by the
 * effective user and not group/other-writable; it is opened with O_NOFOLLOW,
 * so a symlinked config directory is refused. Parent directories are used as
 * provided by the user's XDG/HOME configuration. Does not mutate l (dirty
 * stays as supplied). Returns true only after the directory fsync succeeds;
 * after the rename commits, a directory fsync failure returns false even
 * though the new file is already in place. */
bool locklayout_save(const struct locklayout *l);

/* Returns the fixed slot for id, or -1 when id is NULL/unknown. Case-sensitive. */
int locklayout_card_index(const char *id);

/* Validates and updates one card. id must be known and all numbers finite and
 * in bounds, including x+w <= 1 and y+h <= 1 (a 1e-9 rounding tolerance is
 * absorbed). Returns false and leaves l untouched on invalid input. On success
 * marks l->dirty = true. */
bool locklayout_card_set(struct locklayout *l, const char *id, bool visible,
	double x, double y, double w, double h);

/* Parses JSON into out. Always fills out defaults first. On any syntax or
 * structural error (or unsupported version) returns false with defaults.
 * Out-of-range finite numbers are clamped, invalid colors/cards are ignored,
 * and unknown keys are skipped. Does not allocate persistent state. */
bool locklayout_parse(const char *json, struct locklayout *out);

/* Serializes a validated copy of l (clamping out-of-range fields) as
 * heap-allocated JSON. Caller frees. Returns NULL on allocation failure or
 * when l is NULL. */
char *locklayout_to_json(const struct locklayout *l);

#endif
