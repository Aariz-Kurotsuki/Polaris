#ifndef POLARIS_SHELLSTYLE_H
#define POLARIS_SHELLSTYLE_H

#include <stdbool.h>
#include <stdint.h>
#include "glass.h"

struct pconfig;
struct ptheme;

/* Polaris Shell surface styling. The taskbar, launcher, Quick Settings and
 * calendar panels, context menus, notification cards, OSD, display confirm card
 * and other Polaris Shell surfaces share one look. The taskbar Look controls
 * (background mode, opacity and backdrop blur) plus the global glass switch and
 * strength therefore apply to every one of these surfaces. */

enum pshell_bg_mode {
	PSHELL_BG_DEFAULT = 0,   /* theme tint at bar_opacity */
	PSHELL_BG_OPAQUE,        /* flat theme tint at bar_opacity, no backdrop blur */
	PSHELL_BG_TRANSLUCENT,   /* opacity capped at 0.55, tint capped at 0.42 */
};

struct pshell_style {
	enum pshell_bg_mode background;
	double opacity;      /* effective flat-fill alpha (bar_opacity after mode rules) */
	double tint;         /* glass tint base before glass_strength mapping */
	double glass_alpha;  /* tint alpha after glass_strength mapping */
	bool glass;          /* backdrop blur should be used when available */
	bool opaque;
	bool translucent;
};

enum pshell_bg_mode pshell_bg_parse(const char *value);

/* Resolves one Polaris Shell surface from the taskbar Look settings and the
 * global glass settings. local_base is the surface's own base tint
 * (0..1): modern bar 0.58 dark / 0.62 light, classic bar 0.68, launcher 0.74,
 * panel 0.72, menu/notifications/OSD opacity, confirm card 0.90. */
void pshell_style_resolve(struct pshell_style *out, const char *background,
	int bar_opacity, bool glass, bool bar_blur, int glass_strength,
	double local_base);

/* Resolves a shell surface from the independent shell_* config keys. Shell
 * surfaces never read the window glass or legacy taskbar-look keys. */
void pshell_style_resolve_config(struct pshell_style *out, const struct pconfig *cfg,
	double local_base);
/* True when shell backdrop blur should be used (shell_glass on, shell_blur on
 * and the background mode not forced opaque). Window blur is unaffected. */
bool pshell_config_blur(const struct pconfig *cfg);

/* Paints the current clip as a Polaris Shell surface: blurred backdrop plus
 * theme tint when style->glass is active and backdrop_ok is true, otherwise a
 * flat theme tint at style->opacity. Returns true when the glass backdrop was
 * used. */
bool pshell_style_fill(const struct pshell_style *st, struct pglass *backdrop,
	cairo_t *cr, double gx, double gy, double local_scale, uint32_t tint,
	bool backdrop_ok);

/* Deep-water flow look (shell_flow). Flow is on by default, animates only when
 * animations are enabled and reduced motion is off, and freezes to a static
 * water fill otherwise. */
#define PSHELL_FLOW_FRAME_MS 1500
bool pshell_flow_active(const struct pconfig *cfg);
bool pshell_flow_animating(const struct pconfig *cfg);
/* Accumulated visible flow seconds: starts at 0, advances only while the
 * flow animates and updates actually run (call this when drawing/visible;
 * between calls it credits elapsed time, capped per call so a long hidden
 * gap does not jump the fill). Static (animations off / reduced motion /
 * flow off / low battery) returns the frozen accumulated value, 0.0 first. */
double pshell_flow_time(const struct pconfig *cfg);
/* True when a battery is discharging at or below 15% (no AC forcing it up
 * counts as discharging). Cheap sysfs read; used to pause ink updates. */
bool pshell_flow_low_battery(void);
/* Accumulated ink seconds for the terminal, which reads appearance.json
 * instead of pconfig: advances under the same rules. */
double pshell_flow_time_for(bool flow_on);
/* Whether ink motion should advance for a caller without pconfig. */
bool pshell_flow_animating_for(bool flow_on);
/* Cadence gate for loop-driven ink redraws: call once per loop iteration
 * with the app's suspend state; true at most once per PSHELL_FLOW_FRAME_MS
 * while animating. Pair with a poll timeout capped at the same value so
 * idle loops sleep instead of spinning. */
bool pshell_flow_tick(const struct pconfig *cfg, bool suspended);

/* Same as pshell_style_fill, but when shell_flow is on and theme is non-NULL the
 * flat tint is replaced by the deep-water fill at exactly the same alpha budget
 * (glass_alpha with glass, style->opacity without), so default, opaque and
 * translucent background modes keep their rules. time_sec should come from
 * pshell_flow_time(). */
bool pshell_style_fill_water(const struct pshell_style *st, struct pglass *backdrop,
	cairo_t *cr, double gx, double gy, double local_scale, uint32_t tint,
	bool backdrop_ok, const struct pconfig *cfg, const struct ptheme *theme,
	double time_sec);

#endif
