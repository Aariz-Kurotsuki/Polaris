#include "server.h"
#include "util.h"
#include "log.h"
#include "shellstyle.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <scenefx/types/wlr_scene.h>
#include <xkbcommon/xkbcommon-keysyms.h>

/* Compositor-owned "Keep these display changes?" prompt. It is drawn in a
 * small CPU buffer on the overlay scene tree (above every window and layer) and
 * keeps a constant physical size at every output scale: the buffer is allocated
 * in physical pixels and scaled to integer logical geometry, so text stays
 * crisp and fully on-screen from scale 0.5 up to 4.0. The compositor owns the
 * backup of the applied display keys and rolls them back itself if the user
 * does not press Keep before the countdown expires. */

#define CONF_PI 3.14159265358979323846
#define CONF_PI_2 1.57079632679489661923

/* Base layout, in units that map to physical pixels at ui_scale = 1. */
#define CONF_BASE_W 472.0
#define CONF_BASE_H 188.0
#define CONF_PANEL_X 8.0
#define CONF_PANEL_Y 8.0
#define CONF_PANEL_W 456.0
#define CONF_PANEL_H 164.0
#define CONF_TITLE_X 30.0
#define CONF_TITLE_Y 24.0
#define CONF_TITLE_W 412.0
#define CONF_TITLE_H 26.0
#define CONF_SUB_X 30.0
#define CONF_SUB_Y 50.0
#define CONF_SUB_W 412.0
#define CONF_SUB_H 20.0
#define CONF_BAR_X 30.0
#define CONF_BAR_Y 80.0
#define CONF_BAR_W 412.0
#define CONF_BAR_H 4.0
#define CONF_BTN_Y 118.0
#define CONF_BTN_H 34.0
#define CONF_KEEP_X 330.0
#define CONF_KEEP_W 112.0
#define CONF_REVERT_X 220.0
#define CONF_REVERT_W 100.0

struct soft_buffer {
	struct wlr_buffer base;
	unsigned char *data;
	size_t stride;
	int width, height;
};

static void soft_buffer_destroy(struct wlr_buffer *buf) {
	struct soft_buffer *sb = wl_container_of(buf, sb, base);
	free(sb->data);
	free(sb);
}

static bool soft_buffer_begin_access(struct wlr_buffer *buf, uint32_t flags,
	void **data, uint32_t *format, size_t *stride) {
	(void)flags;
	struct soft_buffer *sb = wl_container_of(buf, sb, base);
	*data = sb->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = sb->stride;
	return true;
}

static void soft_buffer_end_access(struct wlr_buffer *buf) {
	(void)buf;
}

static const struct wlr_buffer_impl soft_buffer_impl = {
	.destroy = soft_buffer_destroy,
	.begin_data_ptr_access = soft_buffer_begin_access,
	.end_data_ptr_access = soft_buffer_end_access,
};

static struct soft_buffer *soft_buffer_create(int w, int h) {
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (w > 4096)
		w = 4096;
	if (h > 4096)
		h = 4096;
	struct soft_buffer *sb = xcalloc(1, sizeof(*sb));
	sb->stride = (size_t)w * 4;
	sb->data = xcalloc((size_t)h, sb->stride);
	sb->width = w;
	sb->height = h;
	wlr_buffer_init(&sb->base, &soft_buffer_impl, w, h);
	return sb;
}

static int64_t confirm_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void set_source_hex(cairo_t *cr, uint32_t color, double alpha) {
	double r = 0, g = 0, b = 0, a = 1;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	if (r > w / 2.0)
		r = w / 2.0;
	if (r > h / 2.0)
		r = h / 2.0;
	if (r < 0)
		r = 0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -CONF_PI_2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, CONF_PI_2);
	cairo_arc(cr, x + r, y + h - r, r, CONF_PI_2, CONF_PI);
	cairo_arc(cr, x + r, y + r, r, CONF_PI, 3.0 * CONF_PI_2);
	cairo_close_path(cr);
}

static void confirm_text(cairo_t *cr, const char *family, double fsize,
		PangoWeight weight, uint32_t color, double alpha, double x, double y,
		double w, double h, int align, const char *text) {
	if (!cr || !text || !*text)
		return;
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc = pango_font_description_new();
	pango_font_description_set_family(desc, family && *family ? family : "Sans");
	pango_font_description_set_size(desc, (int)lround(fsize * PANGO_SCALE));
	pango_font_description_set_weight(desc, weight);
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	double tx = x;
	if (align == 1)
		tx = x + (w - (double)tw) / 2.0;
	else if (align == 2)
		tx = x + w - (double)tw;
	if (tx < x)
		tx = x;
	double ty = y + (h - (double)th) / 2.0;
	set_source_hex(cr, color, alpha);
	cairo_move_to(cr, tx, ty);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

static bool confirm_inside(const struct display_confirm *c, double lx, double ly,
		double x, double y, double w, double h) {
	(void)c;
	return lx >= x && lx < x + w && ly >= y && ly < y + h;
}

static int confirm_timer_cb(void *data);

static void confirm_schedule(struct polaris_server *s) {
	struct display_confirm *c = &s->confirm;
	if (!c->timer)
		c->timer = wl_event_loop_add_timer(s->loop, confirm_timer_cb, s);
	if (!c->timer)
		return;
	int64_t now = confirm_now_ms();
	int64_t left = c->deadline_ms - now;
	if (left <= 0) {
		wl_event_source_timer_update(c->timer, 1);
		return;
	}
	int rem = (int)((left + 999) / 1000);
	c->remaining = rem;
	int64_t wait = left - (int64_t)(rem - 1) * 1000;
	if (wait < 1)
		wait = 1;
	if (wait > 1000)
		wait = 1000;
	wl_event_source_timer_update(c->timer, (int)wait);
}

static void confirm_hide_buffer(struct display_confirm *c) {
	if (c->buffer) {
		wlr_scene_node_set_enabled(&c->buffer->node, false);
		wlr_scene_buffer_set_buffer(c->buffer, NULL);
	}
	if (c->shadow)
		wlr_scene_node_set_enabled(&c->shadow->node, false);
	if (c->backdrop_blur)
		wlr_scene_node_set_enabled(&c->backdrop_blur->node, false);
	if (c->backdrop_dim)
		wlr_scene_node_set_enabled(&c->backdrop_dim->node, false);
}

static void confirm_restore_focus(struct polaris_server *s) {
	if (!s)
		return;
	if (s->seat)
		wlr_seat_pointer_notify_clear_focus(s->seat);
	wm_focus(s, s->focused);
	server_cursor_update(s);
}

void confirm_redraw(struct polaris_server *s) {
	if (!s || !s->confirm.active)
		return;
	struct display_confirm *c = &s->confirm;
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output || !s->layer_overlay)
		return;
	struct wlr_box wa = server_overlay_area(s, po->wlr_output);
	if (wa.width < 1 || wa.height < 1)
		return;
	double out_sc = po->wlr_output->scale;
	if (out_sc < 0.5)
		out_sc = 0.5;
	if (out_sc > 4.0)
		out_sc = 4.0;
	double ui_sc = s->config.ui_scale;
	if (ui_sc < 0.75)
		ui_sc = 0.75;
	if (ui_sc > 2.0)
		ui_sc = 2.0;
	/* Constant physical size, clamped to the available work area. */
	double avail_w = (double)wa.width * out_sc;
	double avail_h = (double)wa.height * out_sc;
	double fit = 1.0;
	if (avail_w > 24.0) {
		double fw = (avail_w - 24.0) / (CONF_BASE_W * ui_sc);
		if (fw < fit)
			fit = fw;
	}
	if (avail_h > 24.0) {
		double fh = (avail_h - 24.0) / (CONF_BASE_H * ui_sc);
		if (fh < fit)
			fit = fh;
	}
	if (fit < 0.15)
		fit = 0.15;
	if (fit > 1.0)
		fit = 1.0;
	double phys_w = CONF_BASE_W * ui_sc * fit;
	double phys_h = CONF_BASE_H * ui_sc * fit;
	int lw = (int)lround(phys_w / out_sc);
	int lh = (int)lround(phys_h / out_sc);
	if (lw < 1)
		lw = 1;
	if (lh < 1)
		lh = 1;
	int buf_w = (int)lround((double)lw * out_sc);
	int buf_h = (int)lround((double)lh * out_sc);
	if (buf_w < 1)
		buf_w = 1;
	if (buf_h < 1)
		buf_h = 1;
	double box_x = wa.x + ((double)wa.width - (double)lw) / 2.0;
	double box_y = wa.y + ((double)wa.height - (double)lh) / 2.0;
	if (box_x < wa.x)
		box_x = wa.x;
	if (box_y < wa.y)
		box_y = wa.y;

	struct soft_buffer *sb = soft_buffer_create(buf_w, buf_h);
	cairo_surface_t *surf = cairo_image_surface_create_for_data(sb->data,
		CAIRO_FORMAT_ARGB32, buf_w, buf_h, (int)sb->stride);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&sb->base);
		return;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgba(cr, 0, 0, 0, 0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		cairo_scale(cr, (double)buf_w / CONF_BASE_W, (double)buf_h / CONF_BASE_H);

		char family[128];
		double fsize = 10.0;
		pconfig_parse_font(s->config.font[0] ? s->config.font : "Sans 10", family,
			sizeof(family), &fsize);
		if (fsize < 6)
			fsize = 10;

		/* Soft shadow that stays inside the buffer. */
		for (int k = 3; k >= 1; k--) {
			double d = (double)k * 1.5;
			rounded_rect(cr, CONF_PANEL_X - d, CONF_PANEL_Y + d * 0.5,
				CONF_PANEL_W + d * 2.0, CONF_PANEL_H + d * 2.0, 16.0 + d);
			cairo_set_source_rgba(cr, 0, 0, 0, 0.055);
			cairo_fill(cr);
		}

		/* Polaris Shell confirm card: a dense flat card with no backdrop
		 * blur, so a modal power/display confirmation always stays readable
		 * over any window or wallpaper and never blurs the desktop behind
		 * it, whatever the Shell glass/blur settings are. */
		rounded_rect(cr, CONF_PANEL_X, CONF_PANEL_Y, CONF_PANEL_W, CONF_PANEL_H, 16.0);
		cairo_save(cr);
		cairo_clip(cr);
		struct pshell_style shell_style;
		pshell_style_resolve_config(&shell_style, &s->config, 0.94);
		shell_style.glass = false;
		shell_style.opacity = 0.94;
		pshell_style_fill(&shell_style, NULL, cr, box_x, box_y,
			CONF_BASE_W / (double)lw, s->shell_theme.bg_alt, false);
		cairo_restore(cr);
		rounded_rect(cr, CONF_PANEL_X + 0.75, CONF_PANEL_Y + 0.75,
			CONF_PANEL_W - 1.5, CONF_PANEL_H - 1.5, 16.0);
		set_source_hex(cr, s->shell_theme.border, 1.0);
		cairo_set_line_width(cr, 1.1);
		cairo_stroke(cr);

		bool power = c->mode == CONFIRM_MODE_POWER;
		char title[128], sub[192];
		int rem = c->remaining > 0 ? c->remaining : 0;
		if (power) {
			const char *label = "power action";
			if (strcmp(c->action, "logout") == 0)
				label = "Log out";
			else if (strcmp(c->action, "suspend") == 0)
				label = "Suspend";
			else if (strcmp(c->action, "reboot") == 0)
				label = "Restart";
			else if (strcmp(c->action, "poweroff") == 0)
				label = "Power off";
			snprintf(title, sizeof(title), "%s?", label);
			if (rem > 0)
				snprintf(sub, sizeof(sub), "Cancelling in %d s unless you confirm", rem);
			else
				snprintf(sub, sizeof(sub), "Cancelling now");
		} else {
			snprintf(title, sizeof(title), "Keep these display changes?");
			if (rem > 0)
				snprintf(sub, sizeof(sub), "Reverting in %d s unless you keep them", rem);
			else
				snprintf(sub, sizeof(sub), "Reverting now unless you keep them");
		}
		confirm_text(cr, family, fsize + 2.0, PANGO_WEIGHT_SEMIBOLD, s->shell_theme.fg, 1.0,
			CONF_TITLE_X, CONF_TITLE_Y, CONF_TITLE_W, CONF_TITLE_H, 0, title);
		confirm_text(cr, family, fsize, PANGO_WEIGHT_NORMAL, s->shell_theme.accent, 1.0,
			CONF_SUB_X, CONF_SUB_Y, CONF_SUB_W, CONF_SUB_H, 0, sub);

		/* Countdown progress bar. */
		rounded_rect(cr, CONF_BAR_X, CONF_BAR_Y, CONF_BAR_W, CONF_BAR_H,
			CONF_BAR_H / 2.0);
		set_source_hex(cr, s->shell_theme.selection, 1.0);
		cairo_fill(cr);
		double frac = c->timeout_ms > 0 ? (double)c->remaining * 1000.0 /
			(double)c->timeout_ms : 0.0;
		if (frac < 0.0)
			frac = 0.0;
		if (frac > 1.0)
			frac = 1.0;
		if (frac > 0.0) {
			double fw = CONF_BAR_W * frac;
			if (fw < CONF_BAR_H)
				fw = CONF_BAR_H;
			rounded_rect(cr, CONF_BAR_X, CONF_BAR_Y, fw, CONF_BAR_H,
				CONF_BAR_H / 2.0);
			set_source_hex(cr, s->shell_theme.accent, 1.0);
			cairo_fill(cr);
		}

		/* Revert button (outlined). */
		rounded_rect(cr, CONF_REVERT_X, CONF_BTN_Y, CONF_REVERT_W, CONF_BTN_H, 8.0);
		set_source_hex(cr, c->hover_revert ? s->shell_theme.selection : s->shell_theme.bg, 1.0);
		cairo_fill_preserve(cr);
		set_source_hex(cr, s->shell_theme.border, 1.0);
		cairo_set_line_width(cr, 1.0);
		cairo_stroke(cr);
		confirm_text(cr, family, fsize, PANGO_WEIGHT_SEMIBOLD, s->shell_theme.fg, 1.0,
			CONF_REVERT_X, CONF_BTN_Y, CONF_REVERT_W, CONF_BTN_H, 1,
			power ? "Cancel  Esc" : "Revert  Esc");

		/* Keep button (accent filled). */
		rounded_rect(cr, CONF_KEEP_X, CONF_BTN_Y, CONF_KEEP_W, CONF_BTN_H, 8.0);
		set_source_hex(cr, c->hover_keep ? s->shell_theme.fg : s->shell_theme.accent, 1.0);
		cairo_fill(cr);
		confirm_text(cr, family, fsize, PANGO_WEIGHT_SEMIBOLD, s->shell_theme.bg, 1.0,
			CONF_KEEP_X, CONF_BTN_Y, CONF_KEEP_W, CONF_BTN_H, 1,
			power ? "Confirm" : "Keep  Enter");
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	if (!c->buffer) {
		c->buffer = wlr_scene_buffer_create(s->layer_overlay, NULL);
		if (c->buffer) {
			c->shadow = fx_shadow_create(s->layer_overlay, 0.0f);
			c->backdrop_blur = fx_blur_create(s->layer_overlay, NULL);
			if (c->backdrop_blur)
				fx_blur_force_live(c->backdrop_blur);
			float dim[4] = { 0.0f, 0.0f, 0.0f, 0.45f };
			c->backdrop_dim = wlr_scene_rect_create(s->layer_overlay, 1280, 800, dim);
		}
	}
	if (!c->buffer) {
		wlr_buffer_drop(&sb->base);
		return;
	}
	c->box_x = box_x;
	c->box_y = box_y;
	c->box_w = lw;
	c->box_h = lh;
	double sx = (double)lw / CONF_BASE_W;
	double sy = (double)lh / CONF_BASE_H;
	c->keep_x = box_x + CONF_KEEP_X * sx;
	c->keep_y = box_y + CONF_BTN_Y * sy;
	c->keep_w = CONF_KEEP_W * sx;
	c->keep_h = CONF_BTN_H * sy;
	c->revert_x = box_x + CONF_REVERT_X * sx;
	c->revert_y = box_y + CONF_BTN_Y * sy;
	c->revert_w = CONF_REVERT_W * sx;
	c->revert_h = CONF_BTN_H * sy;
	wlr_scene_buffer_set_buffer(c->buffer, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(c->buffer, lw, lh);
	int px = (int)lround(box_x);
	int py = (int)lround(box_y);
	wlr_scene_node_set_position(&c->buffer->node, px, py);
	wlr_scene_node_set_enabled(&c->buffer->node, true);
	double pxs = CONF_PANEL_X * sx;
	double pys = CONF_PANEL_Y * sy;
	int psw = (int)lround(CONF_PANEL_W * sx);
	int psh = (int)lround(CONF_PANEL_H * sy);
	int prad = (int)lround(16.0 * sx);
	fx_shadow_sync(c->shadow, px + (int)lround(pxs), py + (int)lround(pys),
		psw, psh, prad, 0.0f);
	wlr_scene_node_set_enabled(&c->shadow->node, true);
	/* Power confirmations blur and dim the whole screen behind the card.
	 * The display-change card deliberately keeps the plain flat look (it is
	 * a safety prompt, not a modal power dialog). Geometry follows the
	 * primary output's overlay area; nodes sit under this card but above
	 * everything else on layer_overlay. */
	/* The backdrop covers the WHOLE primary output (including the strip
	 * behind the bar), not just the bar-free overlay area. */
	struct wlr_box full = wa;
	{
		struct wlr_box ob = server_output_box(s, po->wlr_output);
		if (ob.width > 0 && ob.height > 0)
			full = ob;
	}
	if (c->mode == CONFIRM_MODE_POWER) {
		if (c->backdrop_blur) {
			fx_blur_sync(c->backdrop_blur, full.x, full.y, full.width, full.height, 0);
			fx_blur_alpha(c->backdrop_blur, 1.0f);
			wlr_scene_node_set_enabled(&c->backdrop_blur->node, true);
		}
		if (c->backdrop_dim) {
			wlr_scene_rect_set_size(c->backdrop_dim, full.width, full.height);
			wlr_scene_node_set_position(&c->backdrop_dim->node, full.x, full.y);
			wlr_scene_node_set_enabled(&c->backdrop_dim->node, true);
		}
	} else {
		if (c->backdrop_blur)
			wlr_scene_node_set_enabled(&c->backdrop_blur->node, false);
		if (c->backdrop_dim)
			wlr_scene_node_set_enabled(&c->backdrop_dim->node, false);
	}
	fx_raise(c->shadow, NULL, c->buffer);
	if (c->mode == CONFIRM_MODE_POWER) {
		if (c->backdrop_blur)
			wlr_scene_node_raise_to_top(&c->backdrop_blur->node);
		if (c->backdrop_dim)
			wlr_scene_node_raise_to_top(&c->backdrop_dim->node);
		/* card (and its shadow) must stay above the backdrop */
		if (c->shadow)
			wlr_scene_node_raise_to_top(&c->shadow->node);
		wlr_scene_node_raise_to_top(&c->buffer->node);
	}
}

static int confirm_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->confirm.active)
		return 0;
	struct display_confirm *c = &s->confirm;
	int64_t now = confirm_now_ms();
	if (now >= c->deadline_ms) {
		/* confirm_revert() cancels power prompts and reverts display changes. */
		confirm_revert(s);
		return 0;
	}
	int64_t left = c->deadline_ms - now;
	int rem = (int)((left + 999) / 1000);
	if (rem != c->remaining) {
		c->remaining = rem;
		confirm_redraw(s);
	}
	confirm_schedule(s);
	return 0;
}

bool confirm_active(const struct polaris_server *s) {
	return s && s->confirm.active;
}

bool power_confirm_active(const struct polaris_server *s) {
	return s && s->confirm.active && s->confirm.mode == CONFIRM_MODE_POWER;
}

static bool power_action_known(const char *action) {
	return action && (strcmp(action, "logout") == 0 || strcmp(action, "suspend") == 0 ||
		strcmp(action, "reboot") == 0 || strcmp(action, "poweroff") == 0);
}

/* Opens the compositor-owned power confirmation: a centred Polaris Shell card
 * with Confirm and Cancel, a 15 s countdown that cancels if unanswered, and
 * Esc/Enter cancelling. Nothing is executed until Confirm is activated. */
bool power_confirm_start(struct polaris_server *s, const char *action,
		char *err, size_t errcap) {
	if (!s) {
		if (err && errcap)
			snprintf(err, errcap, "no server");
		return false;
	}
	if (!power_action_known(action)) {
		if (err && errcap)
			snprintf(err, errcap, "usage: power logout|suspend|reboot|poweroff --ask");
		return false;
	}
	struct display_confirm *c = &s->confirm;
	if (c->active && c->mode == CONFIRM_MODE_DISPLAY) {
		if (err && errcap)
			snprintf(err, errcap, "display confirmation is active");
		return false;
	}
	const int timeout_ms = 15000;
	struct display_confirm next;
	memset(&next, 0, sizeof(next));
	next.buffer = c->buffer;
	next.shadow = c->shadow;
	next.backdrop_blur = c->backdrop_blur;
	next.backdrop_dim = c->backdrop_dim;
	next.timer = c->timer;
	next.active = true;
	next.mode = CONFIRM_MODE_POWER;
	snprintf(next.action, sizeof(next.action), "%s", action);
	next.timeout_ms = timeout_ms;
	next.deadline_ms = confirm_now_ms() + timeout_ms;
	next.remaining = (timeout_ms + 999) / 1000;
	*c = next;

	if (s->area.active)
		screenshot_area_cancel(s);
	if (s->menu.open)
		wm_menu_close(s);
	if (s->launcher_open)
		server_close_launcher(s);
	if (s->panel_open)
		server_close_panel(s);
	if (s->cursor_mode != CUR_NORMAL && s->grabbed)
		wm_end_interactive(s);
	if (s->seat)
		wlr_seat_pointer_notify_clear_focus(s->seat);
	confirm_schedule(s);
	confirm_redraw(s);
	server_cursor_update(s);
	server_notify_changed(s);
	LOG_INFO("power confirmation started: %s (%d s)", action, timeout_ms / 1000);
	return true;
}

bool confirm_start(struct polaris_server *s, int timeout_ms, int argc, char **argv,
		char *err, size_t errcap) {
	if (!s) {
		if (err && errcap)
			snprintf(err, errcap, "no server");
		return false;
	}
	if (argc < 2 || (argc % 2) != 0) {
		if (err && errcap)
			snprintf(err, errcap, "usage: confirm-display <timeout_ms> <key> <value> ...");
		return false;
	}
	if (timeout_ms < 500)
		timeout_ms = 500;
	if (timeout_ms > 300000)
		timeout_ms = 300000;
	struct display_confirm *c = &s->confirm;
	struct pconfig tmp = s->config;
	char keys[CONFIRM_MAX_KEYS][32];
	char vals[CONFIRM_MAX_KEYS][64];
	int n = 0;
	for (int i = 0; i + 1 < argc; i += 2) {
		const char *key = argv[i];
		const char *val = argv[i + 1];
		if (!key || !val || !*key) {
			if (err && errcap)
				snprintf(err, errcap, "empty display key");
			return false;
		}
		/* Only output_scale can strand the user blind, so only it gets the
		 * Keep/Revert confirmation. xwayland/modifier apply instantly. */
		if (strcmp(key, "output_scale") != 0) {
			if (err && errcap)
				snprintf(err, errcap, "key is not a display setting: %s", key);
			return false;
		}
		if (n >= CONFIRM_MAX_KEYS) {
			if (err && errcap)
				snprintf(err, errcap, "too many display keys");
			return false;
		}
		if (!pconfig_apply_kv(&tmp, key, val)) {
			if (err && errcap)
				snprintf(err, errcap, "invalid value for %s: %s", key, val);
			return false;
		}
		char formatted[64] = "";
		if (!pconfig_format_value(&tmp, key, formatted, sizeof(formatted))) {
			if (err && errcap)
				snprintf(err, errcap, "cannot format %s", key);
			return false;
		}
		snprintf(keys[n], sizeof(keys[n]), "%s", key);
		snprintf(vals[n], sizeof(vals[n]), "%s", formatted);
		n++;
	}
	if (n <= 0) {
		if (err && errcap)
			snprintf(err, errcap, "no display keys");
		return false;
	}
	if (!s->config_path) {
		if (err && errcap)
			snprintf(err, errcap, "no config path");
		return false;
	}
	/* Merge into an existing pending session: keep the original backup values
	 * so Revert always returns to the last kept configuration. */
	struct display_confirm next;
	memset(&next, 0, sizeof(next));
	next.buffer = c->buffer;
	next.shadow = c->shadow;
	next.backdrop_blur = c->backdrop_blur;
	next.backdrop_dim = c->backdrop_dim;
	next.timer = c->timer;
	next.mode = CONFIRM_MODE_DISPLAY;
	if (c->active && c->mode == CONFIRM_MODE_DISPLAY) {
		next.nkeys = c->nkeys;
		for (int i = 0; i < c->nkeys; i++) {
			snprintf(next.keys[i], sizeof(next.keys[i]), "%s", c->keys[i]);
			snprintf(next.old_values[i], sizeof(next.old_values[i]), "%s", c->old_values[i]);
			snprintf(next.new_values[i], sizeof(next.new_values[i]), "%s", c->new_values[i]);
		}
	}
	for (int i = 0; i < n; i++) {
		int at = -1;
		for (int j = 0; j < next.nkeys; j++)
			if (strcmp(next.keys[j], keys[i]) == 0) {
				at = j;
				break;
			}
		if (at < 0) {
			if (next.nkeys >= CONFIRM_MAX_KEYS) {
				if (err && errcap)
					snprintf(err, errcap, "too many display keys");
				return false;
			}
			at = next.nkeys++;
			snprintf(next.keys[at], sizeof(next.keys[at]), "%.31s", keys[i]);
			char old[64] = "";
			pconfig_format_value(&s->config, keys[i], old, sizeof(old));
			snprintf(next.old_values[at], sizeof(next.old_values[at]), "%.63s", old);
		}
		snprintf(next.new_values[at], sizeof(next.new_values[at]), "%.63s", vals[i]);
	}
	/* Write all keys first; abort cleanly if the config cannot be stored. */
	for (int i = 0; i < next.nkeys; i++) {
		if (!pconfig_write_key(s->config_path, next.keys[i], next.new_values[i])) {
			if (err && errcap)
				snprintf(err, errcap, "cannot write config");
			return false;
		}
	}
	next.active = true;
	next.timeout_ms = timeout_ms;
	next.deadline_ms = confirm_now_ms() + timeout_ms;
	next.remaining = (int)((timeout_ms + 999) / 1000);
	next.result[0] = 0;
	next.hover_keep = false;
	next.hover_revert = false;
	*c = next;

	if (s->area.active)
		screenshot_area_cancel(s);
	if (s->menu.open)
		wm_menu_close(s);
	if (s->launcher_open)
		server_close_launcher(s);
	if (s->panel_open)
		server_close_panel(s);
	if (s->cursor_mode != CUR_NORMAL && s->grabbed)
		wm_end_interactive(s);
	if (s->seat) {
		wlr_seat_pointer_notify_clear_focus(s->seat);
		wlr_seat_keyboard_notify_clear_focus(s->seat);
	}
	server_reload(s);
	confirm_schedule(s);
	confirm_redraw(s);
	server_cursor_update(s);
	server_notify_changed(s);
	LOG_INFO("display confirmation started (%d s)", (timeout_ms + 999) / 1000);
	return true;
}

bool confirm_keep(struct polaris_server *s) {
	if (!s || !s->confirm.active)
		return false;
	struct display_confirm *c = &s->confirm;
	bool power = c->mode == CONFIRM_MODE_POWER;
	char action[16] = "";
	if (power)
		snprintf(action, sizeof(action), "%s", c->action);
	c->active = false;
	c->hover_keep = false;
	c->hover_revert = false;
	if (c->timer)
		wl_event_source_timer_update(c->timer, 0);
	confirm_hide_buffer(c);
	if (power) {
		snprintf(c->result, sizeof(c->result), "confirmed");
		LOG_INFO("power confirmation confirmed: %s", action);
		confirm_restore_focus(s);
		server_notify_changed(s);
		if (strcmp(action, "logout") == 0) {
			server_request_quit(s);
		} else if (!services_run_power(s, action)) {
			LOG_WARN("power action failed: %s", action);
		}
		return true;
	}
	snprintf(c->result, sizeof(c->result), "kept");
	LOG_INFO("display changes kept");
	confirm_restore_focus(s);
	server_notify_changed(s);
	return true;
}

bool confirm_revert(struct polaris_server *s) {
	if (!s || !s->confirm.active)
		return false;
	struct display_confirm *c = &s->confirm;
	bool power = c->mode == CONFIRM_MODE_POWER;
	c->active = false;
	c->hover_keep = false;
	c->hover_revert = false;
	if (c->timer)
		wl_event_source_timer_update(c->timer, 0);
	confirm_hide_buffer(c);
	if (power) {
		snprintf(c->result, sizeof(c->result), "cancelled");
		LOG_INFO("power confirmation cancelled: %s", c->action);
		confirm_restore_focus(s);
		server_notify_changed(s);
		return true;
	}
	snprintf(c->result, sizeof(c->result), "reverted");
	if (s->config_path) {
		for (int i = 0; i < c->nkeys; i++)
			pconfig_write_key(s->config_path, c->keys[i], c->old_values[i]);
	}
	server_reload(s);
	LOG_INFO("display changes reverted");
	confirm_restore_focus(s);
	server_notify_changed(s);
	return true;
}

bool confirm_pointer_motion(struct polaris_server *s, double lx, double ly) {
	if (!s || !s->confirm.active)
		return false;
	struct display_confirm *c = &s->confirm;
	bool hk = confirm_inside(c, lx, ly, c->keep_x, c->keep_y, c->keep_w, c->keep_h);
	bool hr = confirm_inside(c, lx, ly, c->revert_x, c->revert_y, c->revert_w, c->revert_h);
	if (hk != c->hover_keep || hr != c->hover_revert) {
		c->hover_keep = hk;
		c->hover_revert = hr;
		confirm_redraw(s);
	}
	return true;
}

bool confirm_pointer_button(struct polaris_server *s, double lx, double ly,
		uint32_t button, bool pressed) {
	if (!s || !s->confirm.active)
		return false;
	struct display_confirm *c = &s->confirm;
	if (button == BTN_LEFT && pressed) {
		if (confirm_inside(c, lx, ly, c->keep_x, c->keep_y, c->keep_w, c->keep_h))
			confirm_keep(s);
		else if (confirm_inside(c, lx, ly, c->revert_x, c->revert_y,
				c->revert_w, c->revert_h))
			confirm_revert(s);
	}
	return true;
}

bool confirm_handle_key(struct polaris_server *s, uint32_t sym, bool pressed) {
	if (!s || !s->confirm.active)
		return false;
	if (pressed) {
		bool power = s->confirm.mode == CONFIRM_MODE_POWER;
		/* Power prompts never confirm from the keyboard: Enter and Esc both
		 * cancel, so a stray Enter can never suspend, restart or log out. */
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			if (power)
				confirm_revert(s);
			else
				confirm_keep(s);
		} else if (sym == XKB_KEY_Escape) {
			confirm_revert(s);
		}
	}
	return true;
}

void confirm_status_line(struct polaris_server *s, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!s)
		return;
	struct display_confirm *c = &s->confirm;
	snprintf(out, cap, "confirm active %d remaining %d result %s",
		c->active ? 1 : 0, c->active ? c->remaining : 0,
		c->result[0] ? c->result : "none");
}

void confirm_append_state_json(struct polaris_server *s, struct strbuf *sb) {
	if (!s || !sb)
		return;
	struct display_confirm *c = &s->confirm;
	strbuf_appendf(sb, ",\"confirm\":{\"active\":%s,\"remaining\":%d,\"result\":\"%s\","
		"\"mode\":\"%s\",\"action\":\"%s\",\"keys\":[",
		c->active ? "true" : "false", c->active ? c->remaining : 0,
		c->result[0] ? c->result : "none",
		c->mode == CONFIRM_MODE_POWER ? "power" : "display",
		c->mode == CONFIRM_MODE_POWER ? c->action : "");
	for (int i = 0; i < c->nkeys; i++) {
		if (i)
			strbuf_append(sb, ",");
		strbuf_append_json_string(sb, c->keys[i]);
	}
	strbuf_append(sb, "]}");
}

void confirm_fini(struct polaris_server *s) {
	if (!s)
		return;
	struct display_confirm *c = &s->confirm;
	c->active = false;
	if (c->timer) {
		wl_event_source_remove(c->timer);
		c->timer = NULL;
	}
	if (c->buffer) {
		wlr_scene_node_destroy(&c->buffer->node);
		c->buffer = NULL;
	}
	if (c->shadow) {
		wlr_scene_node_destroy(&c->shadow->node);
		c->shadow = NULL;
	}
	if (c->backdrop_blur) {
		wlr_scene_node_destroy(&c->backdrop_blur->node);
		c->backdrop_blur = NULL;
	}
	if (c->backdrop_dim) {
		wlr_scene_node_destroy(&c->backdrop_dim->node);
		c->backdrop_dim = NULL;
	}
}
