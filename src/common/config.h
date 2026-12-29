#ifndef POLARIS_CONFIG_H
#define POLARIS_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#define PCONFIG_MAX_FILE (256 * 1024)
#define PCONFIG_MAX_LINE 1024
#define PCONFIG_MAX_LAYOUTS 4
#define PCONFIG_LAYOUT_LEN 16

struct pconfig {
	char modifier[16];          /* auto | super | alt */
	char terminal[256];
	/* Default applications: command lines (argv is split without a shell).
	 * Empty means unset, so open-path falls back to xdg-open. */
	char default_browser[256];
	char default_file_manager[256];
	char default_editor[256];
	int bar_height;
	char bar_position[8];       /* bottom | top */
	char bar_alignment[8];      /* center | left | right */
	char taskbar_style[16];     /* modern | classic */
	char font[128];
	double ui_scale;
	int gaps;
	bool tiling;
	char theme[64];             /* system | white | black */
	char palette[32];           /* default | cobalt | bloom | ember | moss | <theme file> */
	char wallpaper[512];
	char wallpaper_fit[16];     /* cover | contain | stretch | center | tile */
	char pinned[1024];
	char autostart[1024];
	char keybinds[512];          /* optional action=key;... overrides */
	double output_scale;
	bool mouse_natural_scroll;
	double pointer_speed;        /* -1.0..1.0, 0 = device default */
	char pointer_accel[16];      /* adaptive | flat */
	double scroll_factor;        /* 0.25..2.0, 1.0 = unscaled */
	bool touchpad_natural_scroll;
	bool touchpad_tap_to_click;
	bool touchpad_tap_drag;
	bool touchpad_dwt;           /* disable touchpad while typing */
	char keyboard_layout[128];
	int keyboard_repeat_rate;
	int keyboard_repeat_delay;
	char xwayland[16];
	bool lock_enabled;
	int idle_timeout;
	char lid_action[16];
	bool notifications_dnd;
	int notifications_timeout;          /* seconds, 0 = never, 5 default */
	char notifications_position[16];    /* top-right | top-left | bottom-right | bottom-left */
	char notifications_style[16];       /* card | compact */
	char notifications_urgency[16];     /* all | normal | critical */
	/* Look: blurred-wallpaper glass cards, glass tint strength (0 opaque..100 clear,
	 * 50 = the classic tint), window content opacity and short UI animations. */
	bool glass;
	int glass_strength;
	int window_transparency;     /* 0..80 percent transparent */
	bool animations;
	/* Night light: warm colour overlay, optional and off by default. */
	char night_light[8];         /* off | on | auto */
	int night_light_temp;        /* Kelvin, 1500..6500 */
	char night_light_from[8];    /* "HH:MM" local time */
	char night_light_to[8];      /* "HH:MM" local time */
};

void pconfig_defaults(struct pconfig *c);
/* Applies key/value. Returns true if the key is known. Value is validated/clamped. */
bool pconfig_apply_kv(struct pconfig *c, const char *key, const char *value);
/* Loads defaults then the file (if any). Never fails hard; returns false only if the
 * file existed but could not be read. Logs warnings for bad lines/values. */
bool pconfig_load(struct pconfig *c, const char *path);
/* Formats value for storage ("on"/"off" for booleans, %.2f for reals). */
bool pconfig_format_value(const struct pconfig *c, const char *key, char *out, size_t cap);
/* Updates key in an existing config file text, preserving comments/other lines. */
bool pconfig_write_key(const char *path, const char *key, const char *value);
/* Splits "Sans 10" into family ("Sans") and size (10). Returns default size when absent. */
void pconfig_parse_font(const char *spec, char *family, size_t family_cap, double *size_out);
/* Keyboard layout lists: "us" or "us,de" (comma separated, up to PCONFIG_MAX_LAYOUTS).
 * count returns 0 for an invalid/empty spec; at copies the name at index (0-based). */
int pconfig_layout_count(const char *spec);
bool pconfig_layout_at(const char *spec, int index, char *out, size_t cap);
/* Parses "HH:MM" (0-23 : 00-59) into minutes since local midnight. */
bool pconfig_parse_time(const char *spec, int *minutes_out);
/* Auto-schedule helpers. from/to/now are minutes since midnight (0..1439).
 * The window wraps midnight when from > to; from == to never activates. */
bool pconfig_night_active(int from_min, int to_min, int now_min);
/* Whether a notification popup of this urgency (0 low, 1 normal, 2 critical)
 * should be shown under notifications_urgency. */
bool pconfig_notification_shown(const struct pconfig *c, int urgency);
/* Seconds from now (now_min:now_sec) until the next schedule boundary, or -1
 * when there is no boundary (from == to). Always >= 1. */
int pconfig_night_next_change(int from_min, int to_min, int now_min, int now_sec);

#endif
