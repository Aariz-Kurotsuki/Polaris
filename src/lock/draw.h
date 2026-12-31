#ifndef POLARIS_LOCK_DRAW_H
#define POLARIS_LOCK_DRAW_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <cairo.h>

#include "config.h"
#include "shellstyle.h"
#include "theme.h"
#include "stats.h"
#include "lockcore.h"

enum lock_phase {
	LOCK_PHASE_SEAL = 0,   /* emblem only; click or start typing */
	LOCK_PHASE_REVEAL,     /* constellation reveal animation */
	LOCK_PHASE_INPUT,      /* password prompt active */
	LOCK_PHASE_CHECKING,   /* PAM worker running */
};

enum lock_popup {
	LOCK_POPUP_NONE = 0,
	LOCK_POPUP_MENU,
	LOCK_POPUP_CONFIRM,
};

/* Per-output cached background. The full image is kept at logical surface
 * resolution; the small copy is sampled under glass cards as their backdrop. */
struct lock_bg {
	int w, h;
	int bw, bh;
	cairo_surface_t *bg;
	cairo_surface_t *blur;
};

struct lock_view {
	const struct pconfig *cfg;
	const struct ptheme *theme;
	struct pshell_style card_style;
	struct pshell_style menu_style;
	struct pshell_style confirm_style;
	const char *quote;
	const char *user;
	const char *host;
	const char *error;
	const char *status;
	char clock[16];
	char date[64];
	enum lock_phase phase;
	enum lock_popup popup;
	int pending_action;
	int hover_item;       /* menu item hover, -1 none */
	int hover_confirm;    /* 0 none, 1 cancel, 2 confirm */
	bool power_hover;
	double reveal;        /* eased 0..1 for the constellation reveal */
	double t;             /* ambient time in seconds (seal motion) */
	double menu_t;        /* eased 0..1 power menu open progress */
	double confirm_t;     /* eased 0..1 confirmation dialog open progress */
	int confirm_remaining; /* seconds until the confirmation auto-cancels */
	int pass_chars;       /* number of password characters (never the text) */
	const struct lock_stats *stats;
	bool show_monitor;
	bool show_session;
	bool show_power;
	bool caps_on;
	bool low_battery;
	char layout[24];
	double card_radius;   /* < 0: per-card default */
	double font_scale;    /* <= 0: 1.0 */
	cairo_surface_t *media_art; /* cached local cover art, or NULL */
	bool media_active;
	char media_title[256];
	char media_artist[256];
	char media_status[16];
	/* Inline notes editor: index of the notes custom card being edited (-1
	 * when none), the working text, caret byte offset and a save error. */
	int edit_card;
	const char *edit_text;
	size_t edit_cursor;
	const char *edit_error;
};

/* Builds bg and blur from the wallpaper (or the built-in sky when wall is
 * NULL) and the active theme. Returns false when allocation fails. */
bool lock_bg_build(struct lock_bg *b, int w, int h, cairo_surface_t *wall,
	int wall_w, int wall_h, const struct pconfig *cfg, const struct ptheme *th,
	bool lock_fit_override);
void lock_bg_free(struct lock_bg *b);

/* Draws the complete lock screen in logical surface coordinates (static
 * scene plus the seal motion for v->t). */
void lock_draw_screen(cairo_t *cr, int w, int h, const struct lock_bg *bg,
	const struct lock_view *v);

/* Draws everything except the animated seal motion. The client caches this
 * as its "still" layer so ambient frames only repaint the seal region. */
void lock_draw_static(cairo_t *cr, int w, int h, const struct lock_bg *bg,
	const struct lock_view *v);

/* Draws only the animated parts of the seal (orbit rings, markers,
 * constellation, star) using v->t and v->reveal. Nothing outside the
 * rectangle reported by lock_seal_ambient_rect is touched. */
void lock_draw_seal_motion(cairo_t *cr, int w, int h, const struct lock_view *v);
bool lock_seal_ambient_rect(int w, int h, double ui_scale, struct lock_rect *out);

/* Repaints only the cached background and the SYSTEM monitor card inside
 * lock_stats_region(). Used on the 0.5 s stats tick so the rest of the
 * still layer and the output buffer stay untouched. */
void lock_draw_stats(cairo_t *cr, int w, int h, const struct lock_bg *bg,
	const struct lock_view *v);
bool lock_stats_region(int w, int h, double ui_scale, struct lock_rect *out);

/* True while the password prompt is open (REVEAL, INPUT or CHECKING) and no
 * popup is up: the scene is drawn blurred/dimmed and only the prompt is sharp. */
bool lock_prompt_focused(const struct lock_view *v);

/* Focus mode in two halves for the client's frame cache. The base fills dst
 * (logical w x h) with the blurred, dimmed scene; the prompt draws only the
 * prompt card, hint/error line and chevron over an existing frame. */
bool lock_draw_focus_base(cairo_surface_t *dst, int w, int h,
	const struct lock_bg *bg, const struct lock_view *v);
void lock_draw_focus_prompt(cairo_t *cr, int w, int h, const struct lock_bg *bg,
	const struct lock_view *v);

/* Bounding rectangle of everything the prompt (card, hint/error line and
 * chevron) can touch for any reveal progress, used for partial focus frames. */
bool lock_prompt_region(int w, int h, double ui_scale, struct lock_rect *out);

/* Animated (GIF) image cards. lock_custom_anim_next() returns the earliest
 * CLOCK_MONOTONIC frame deadline among visible animated image cards, or -1
 * when none is scheduled. lock_custom_anim_tick() advances every due frame
 * and returns true when a displayed frame changed. lock_custom_anim_regions()
 * lists the outer rectangles of visible animated cards for partial frames,
 * and lock_draw_anim_card() repaints the still-layer scene clipped to one
 * such rectangle using the current frames. */
double lock_custom_anim_next(void);
bool lock_custom_anim_tick(double now);
int lock_custom_anim_regions(int w, int h, double ui_scale,
	struct lock_rect *out, int max);
void lock_draw_anim_card(cairo_t *cr, int w, int h, const struct lock_bg *bg,
	const struct lock_view *v, const struct lock_rect *reg);

#endif
