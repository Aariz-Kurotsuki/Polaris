#ifndef POLARIS_CONFIG_H
#define POLARIS_CONFIG_H

#include <stdbool.h>
#include <stddef.h>

#define PCONFIG_MAX_FILE (256 * 1024)
#define PCONFIG_MAX_LINE 1024
#define PCONFIG_MAX_LAYOUTS 4
#define PCONFIG_LAYOUT_LEN 16
#define PCONFIG_MAX_RULES 32
#define PCONFIG_RULE_PAT 128
#define PCONFIG_ARRANGEMENT_LEN 256

/* One KDE-style window rule parsed from `window_rules`.
 * Syntax: rules separated by ';', clauses by ','.
 *   app_id=firefox, float, x=40, y=30, w=900, h=600;
 *   title=*Picture in Picture*, float, no-titlebar, opacity=90
 * Match keys: app_id, title, role (case-insensitive glob with * and ?).
 * Action keys: float, tile, maximize, no-titlebar, opacity=10..100,
 *   transparency=0..80 (percent transparent), blur=on|off,
 *   workspace=1..9, x, y (from work-area origin), w, h.
 * Later matching rules override earlier ones. */
struct pwindow_rule {
	bool has_match;
	char app_id[PCONFIG_RULE_PAT];
	char title[PCONFIG_RULE_PAT];
	char role[64];
	int floating;      /* -1 unset, 0 tile, 1 float */
	int maximize;      /* -1 unset, 1 maximize */
	bool hide_titlebar;
	int focus;          /* -1 unset, 0 do not focus on map, 1 force focus on map */
	int opacity;       /* -1 unset, 10..100 percent opaque */
	int transparency;  /* -1 unset, 0..80 percent transparent */
	int blur;          /* -1 unset, 0 off, 1 on */
	int workspace;     /* -1 unset, 1..9 */
	bool has_x, has_y, has_w, has_h;
	int x, y, w, h;
};

struct pconfig {
	char modifier[16];          /* auto | super | alt */
	char terminal[256];
	/* Default applications: command lines (argv is split without a shell).
	 * Empty means unset, so open-path falls back to xdg-open. */
	char default_browser[256];
	char default_file_manager[256];
	char default_editor[256];
	int bar_height;
	char bar_position[8];       /* bottom | top | left | right */
	char bar_alignment[8];      /* center | left | right */
	char taskbar_style[16];     /* modern | classic */
	char bar_length_mode[8];    /* fill | fit | custom (Plasma panel length) */
	char bar_background[16];    /* default | opaque | translucent (Plasma panel opacity) */
	char bar_extra_edges[24];   /* extra panel edges on same screens, e.g. "top" or "top,left" */
	bool bar_floating;
	bool bar_blur;
	bool bar_autohide; /* legacy: derived from bar_visibility == autohide */
	char bar_visibility[16]; /* always | autohide | dodge | below */
	int bar_hide_delay_ms; /* autohide/dodge hide delay, also show delay before reveal in dodge */
	bool window_solid_fullscreen;
	bool bar_labels;
	bool bar_grouping;
	bool bar_per_screen;
	int bar_length;             /* px along the edge, 0 = full length */
	int bar_margin;
	int bar_radius;
	int bar_opacity;            /* 0..100 */
	int bar_icon_size;          /* px, 0 = automatic from bar height */
	int bar_spacing;
	char bar_arrangement[PCONFIG_ARRANGEMENT_LEN]; /* left:...;center:...;right:... */
	bool bar_show_start;
	bool bar_show_showdesk;
	bool bar_show_apps;
	bool bar_show_clock;
	bool bar_show_tray_volume;
	bool bar_show_tray_network;
	bool bar_show_tray_battery;
	bool bar_show_notifications;
	bool bar_show_mesh;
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
	char keybinds[4096];         /* optional action=key;... overrides */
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
	/* Native lock screen: quote under the clock and optional cards. */
	char lock_quote[240];        /* empty = built-in default quote */
	bool lock_show_monitor;      /* system monitor card on the left */
	bool lock_show_session;      /* session card on the right */
	bool lock_show_power;        /* power button and confirmed power menu */
	/* Separate lock-screen background image and presentation. Empty path uses
	 * the desktop wallpaper; fit applies only when the image loads. */
	char lock_background[512];
	char lock_background_fit[16]; /* cover | contain | stretch | center | tile */
	int lock_background_dim;       /* 0..90 percent darkening */
	bool lock_background_blur;     /* soften the lock background */
	int idle_timeout;
	int blank_timeout;            /* idle seconds before display blanking, 0 = lock fallback */
	int suspend_timeout;          /* idle seconds before suspend, 0 = never */
	char lid_action[16];
	bool notifications_dnd;
	int notifications_timeout;          /* seconds, 0 = never, 5 default */
	char notifications_position[16];    /* top-right | top-left | bottom-right | bottom-left */
	char notifications_style[16];       /* card | compact */
	char notifications_urgency[16];     /* all | normal | critical */
	int notifications_opacity;          /* 30..100, card tint opacity */
	int notifications_width;            /* logical px, 0 = automatic (336 card / 264 compact) */
	int notifications_radius;           /* 0..32 logical corner radius */
	bool notifications_shadow;          /* soft card drop shadow */
	/* Opt-in Clipboard quick action in the Quick Settings panel. */
	bool quicksettings_clipboard;
	/* Volume/brightness on-screen display. */
	bool osd;                           /* show the OSD on media-key changes */
	int osd_opacity;                    /* 30..100, card tint opacity */
	int osd_radius;                     /* 0..32 logical corner radius */
	/* Look: blurred-wallpaper glass cards, glass tint strength (0 opaque..100 clear,
	 * 50 = the classic tint), window content opacity and short UI animations. */
	bool glass;
	int glass_strength;
	int window_transparency;     /* 0..80 percent transparent */
	int blur_passes;             /* 1..6 SceneFX blur passes */
	int blur_radius;             /* 1..32 SceneFX blur radius */
	char blur_mode[8];           /* live | cached | hybrid */
	bool frame_log;              /* periodically log aggregate frame timings */
	bool animations;
	bool reduced_motion;         /* instant clock digit changes, no flip animation */
	bool clock_seconds;          /* show the seconds chip in polaris-clock */
	/* Night light: warm colour overlay, optional and off by default. */
	char night_light[8];         /* off | on | auto */
	int night_light_temp;        /* Kelvin, 1500..6500 */
	char night_light_from[8];    /* "HH:MM" local time */
	char night_light_to[8];      /* "HH:MM" local time */
	bool window_titlebar;
	char window_button_order[32]; /* comma list: min, max, close */
	int window_radius;
	bool window_shadows;
	bool window_borders;
	int window_animation_ms;     /* 0..1000 */
	char focus_policy[16];       /* click | follow */
	bool focus_new_windows;      /* focus newly mapped normal windows */
	bool focus_popups;           /* new popups take focus until the pointer enters another window */
	char focus_stealing[16];     /* off | low | high (prevent focus stealing) */
	int focus_rise_delay_ms;     /* 0..2000 ms before a focused window rises */
	bool desktop_icons;
	int desktop_icon_size;
	bool desktop_auto_arrange;
	bool settings_advanced;
	/* Per-window rules; see struct pwindow_rule for the syntax. */
	char window_rules[1024];
	/* Tiling and tiled-window layout. */
	char tiling_layout[16];      /* dwindle | master-stack | columns | grid */
	int tiling_master_size;      /* 25..75 percent of the area for the master */
	char new_window_placement[16]; /* smart | center */
	/* Appearance: icon/cursor themes, accent override, menus. */
	char icon_theme[64];         /* icon theme name, empty = auto */
	char app_icon[256];          /* Start button icon: path, appearance file or theme name */
	char cursor_theme[64];       /* Xcursor theme name, empty = system default */
	int cursor_size;             /* 16..64 */
	char accent_color[16];       /* "" = palette accent, else #rrggbb */
	/* Independent Polaris Shell look (taskbar, panels, launcher, menus,
	 * notifications, OSD, Settings, power screens). Never follows the
	 * system/window theme; shell_theme is white|black only. */
	char shell_theme[16];        /* white | black */
	char shell_palette[32];      /* default | preset | <theme file> */
	char shell_accent_color[16]; /* "" = palette accent, else #rrggbb */
	bool shell_glass;            /* glass surfaces for the shell */
	bool shell_blur;             /* backdrop blur behind shell surfaces */
	int shell_glass_strength;    /* 0..100, 0 opaque .. 100 clear */
	int shell_opacity;           /* 0..100 shell surface opacity */
	char shell_background[16];   /* default | opaque | translucent */
	bool shell_flow;             /* deep-water flow look on shell surfaces */
	int menu_radius;             /* 0..24 logical corner radius */
	int menu_opacity;            /* 30..100 percent menu surface opacity */
	/* Opt-in desktop extras; all allocate only while in use. */
	bool alt_tab_previews;       /* screenshot card switcher on Alt/Super+Tab */
	bool snap_layout_picker;     /* on-screen snap zone picker */
	bool workspace_overview;     /* workspace grid overview */
	bool workspace_switcher;     /* bar workspace switcher widget */
	bool hot_corners;            /* top-left overview, top-right launcher */
	bool touchpad_gestures;      /* 3-finger swipe workspace/overview */
	bool session_restore;        /* reopen windows on next login */
	bool launcher_calculator;    /* inline arithmetic in the launcher */
	char start_menu_style[16];   /* auto | nova (default) | orbit */
};

/* File identity stamp for cheap config change detection: includes nanosecond
 * mtime, size and inode so same-second atomic rewrites are not missed. */
struct pconfig_stamp {
	bool exists;
	long long sec;
	long nsec;
	long long size;
	unsigned long long ino;
};
void pconfig_stamp_get(const char *path, struct pconfig_stamp *out);
bool pconfig_stamp_same(const struct pconfig_stamp *a, const struct pconfig_stamp *b);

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
/* Updates several keys with one atomic rewrite (one fsync) instead of one write per
 * key; used by config migration to keep startup cheap. All keys are validated first;
 * returns false without touching the file if any is invalid. */
bool pconfig_write_keys(const char *path, const char *const *keys,
	const char *const *values, int count);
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

/* Parses `window_rules` into out (at most max entries). Invalid rules are skipped
 * with a warning; returns the number of valid rules stored (0 for empty/invalid). */
int pconfig_parse_window_rules(const char *spec, struct pwindow_rule *out, int max);
/* Case-insensitive glob match supporting '*' and '?'. Empty pattern matches all. */
bool pconfig_glob_match(const char *pattern, const char *text);
/* True when every non-empty match pattern of the rule matches the window. */
bool pconfig_window_rule_matches(const struct pwindow_rule *r, const char *app_id,
	const char *title, const char *role);

#endif
