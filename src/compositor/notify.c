#include "server.h"
#include "util.h"
#include "log.h"
#include "shellstyle.h"

#include <cairo/cairo.h>
#include <ctype.h>
#include <drm_fourcc.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <scenefx/types/wlr_scene.h>

#define NOTIF_VISIBLE 3
#define NOTIF_PI 3.14159265358979323846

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

static int64_t mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double ui_scale(const struct polaris_server *s) {
	double sc = s ? s->config.ui_scale : 1.0;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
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
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -NOTIF_PI / 2.0, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, NOTIF_PI / 2.0);
	cairo_arc(cr, x + r, y + h - r, r, NOTIF_PI / 2.0, NOTIF_PI);
	cairo_arc(cr, x + r, y + r, r, NOTIF_PI, 3.0 * NOTIF_PI / 2.0);
	cairo_close_path(cr);
}

struct card_text {
	char app[64];
	char title[128];
	char body[256];
	const unsigned char *thumb;
	int thumb_w, thumb_h;
	bool has_thumb;
};

static PangoLayout *make_layout(cairo_t *cr, const char *font, PangoWeight weight,
		double size_pt, double width_px, int max_lines) {
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc = pango_font_description_from_string(
		font && *font ? font : "Sans 10");
	if (desc) {
		if (pango_font_description_get_size(desc) <= 0)
			pango_font_description_set_size(desc, (int)(10 * PANGO_SCALE));
		/* Keep the configured family but use fixed semibold/bold weights. */
		pango_font_description_set_weight(desc, weight);
		pango_font_description_free(desc);
	}
	(void)size_pt;
	pango_layout_set_width(layout, (int)(width_px * PANGO_SCALE));
	pango_layout_set_wrap(layout, PANGO_WRAP_WORD_CHAR);
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	if (max_lines > 0)
		pango_layout_set_height(layout, -max_lines);
	return layout;
}

static double measure_layout(cairo_t *cr, const char *text, const char *font,
		PangoWeight weight, double size_pt, double width_px, int max_lines) {
	if (!text || !*text)
		return 0;
	PangoLayout *layout = make_layout(cr, font, weight, size_pt, width_px, max_lines);
	pango_layout_set_text(layout, text, -1);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	g_object_unref(layout);
	return th;
}

#define NOTIF_CARD_W 336.0
#define NOTIF_COMPACT_W 264.0
#define NOTIF_SLIDE_MS 150
#define NOTIF_SLIDE_PX 22.0

static double card_width_for(const struct pconfig *cfg, bool compact, double sc) {
	if (cfg && cfg->notifications_width > 0) {
		double w = cfg->notifications_width * sc;
		if (w < 200.0 * sc)
			w = 200.0 * sc;
		return w;
	}
	return (compact ? NOTIF_COMPACT_W : NOTIF_CARD_W) * sc;
}

static void card_thumb_size(const struct card_text *ct, double twidth, double sc,
		double *pw, double *ph) {
	*pw = 0;
	*ph = 0;
	if (!ct || !ct->has_thumb || ct->thumb_w <= 0 || ct->thumb_h <= 0)
		return;
	double w = twidth;
	double h = w * (double)ct->thumb_h / (double)ct->thumb_w;
	double max_h = 112.0 * sc;
	if (h > max_h) {
		h = max_h;
		w = h * (double)ct->thumb_w / (double)ct->thumb_h;
	}
	if (w > twidth) {
		w = twidth;
		h = w * (double)ct->thumb_h / (double)ct->thumb_w;
	}
	if (w < 1.0)
		w = 1.0;
	if (h < 1.0)
		h = 1.0;
	*pw = w;
	*ph = h;
}

static double card_height(cairo_t *cr, const struct card_text *ct,
		const char *font, double sc, bool compact, double card_wd) {
	double pad = (compact ? 9.0 : 12.0) * sc;
	double badge = compact ? 0.0 : 28.0 * sc;
	double gap_x = (compact ? 6.0 : 10.0) * sc;
	double twidth = card_wd - pad * 2.0 - badge - gap_x;
	double h = pad;
	double ah = measure_layout(cr, ct->app, font, PANGO_WEIGHT_MEDIUM, 8.0 * sc, twidth, 1);
	double th = measure_layout(cr, ct->title, font, PANGO_WEIGHT_BOLD, 10.5 * sc, twidth, compact ? 1 : 2);
	double bh = measure_layout(cr, ct->body, font, PANGO_WEIGHT_NORMAL, 9.5 * sc, twidth, compact ? 2 : 4);
	if (ah > 0)
		h += ah + 1.0 * sc;
	h += th;
	if (bh > 0)
		h += 2.0 * sc + bh;
	if (ct->has_thumb) {
		double pw = 0, ph = 0;
		card_thumb_size(ct, twidth, sc, &pw, &ph);
		if (ph > 0)
			h += 6.0 * sc + ph;
	}
	h += pad;
	double minh = (compact ? 40.0 : 52.0) * sc;
	if (h < minh)
		h = minh;
	return h;
}

static void draw_text(cairo_t *cr, const char *text, const char *font,
		PangoWeight weight, double size_pt, double x, double y, double width_px,
		int max_lines, uint32_t color, double alpha) {
	if (!text || !*text)
		return;
	PangoLayout *layout = make_layout(cr, font, weight, size_pt, width_px, max_lines);
	pango_layout_set_text(layout, text, -1);
	set_source_hex(cr, color, alpha);
	cairo_move_to(cr, x, y);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

static void notif_ui_update_timer(struct polaris_server *s);

static int notif_timeout_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	bool closed = false;
	int64_t now = mono_ms();
	for (int i = 0; i < s->notification_count; i++) {
		struct polaris_notification *n = &s->notifications[i];
		if (!n->popup || n->popup_deadline_ms <= 0)
			continue;
		if (n->popup_deadline_ms <= now) {
			n->popup = false;
			n->popup_deadline_ms = 0;
			notifications_emit_closed(s, n->id, 1);
			closed = true;
		}
	}
	if (closed) {
		notifications_ui_sync(s);
		server_notify_changed(s);
	} else {
		notif_ui_update_timer(s);
	}
	return 0;
}

static void notif_ui_update_timer(struct polaris_server *s) {
	struct notification_ui *ui = &s->notif_ui;
	if (!ui->timer)
		return;
	int64_t now = mono_ms();
	int64_t next = 0;
	for (int i = 0; i < s->notification_count; i++) {
		struct polaris_notification *n = &s->notifications[i];
		if (!n->popup || n->popup_deadline_ms <= 0)
			continue;
		if (next == 0 || n->popup_deadline_ms < next)
			next = n->popup_deadline_ms;
	}
	if (next == 0) {
		wl_event_source_timer_update(ui->timer, 0);
		return;
	}
	int64_t delay = next - now;
	if (delay < 1)
		delay = 1;
	if (delay > 600000)
		delay = 600000;
	wl_event_source_timer_update(ui->timer, (int)delay);
}

static void notify_fx_move(struct polaris_server *s, int x, int y, float alpha) {
	struct notification_ui *ui = &s->notif_ui;
	if (ui->shadow) {
		fx_shadow_sync(ui->shadow, x, y, ui->w, ui->h, ui->fx_radius, 0.0f);
		fx_shadow_alpha(ui->shadow, alpha);
		wlr_scene_node_set_enabled(&ui->shadow->node, s->config.notifications_shadow);
	}
	if (ui->blur) {
		fx_blur_sync(ui->blur, x, y, ui->w, ui->h, 0);
		fx_blur_alpha(ui->blur, alpha);
		wlr_scene_node_set_enabled(&ui->blur->node, pshell_config_blur(&s->config));
	}
}

static int notif_anim_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct notification_ui *ui = &s->notif_ui;
	if (!ui->buffer || !ui->animating || ui->count <= 0) {
		ui->animating = false;
		if (ui->anim_timer)
			wl_event_source_timer_update(ui->anim_timer, 0);
		return 0;
	}
	int64_t elapsed = mono_ms() - ui->anim_start_ms;
	double t = (double)elapsed / (double)NOTIF_SLIDE_MS;
	if (t >= 1.0) {
		ui->animating = false;
		wlr_scene_buffer_set_opacity(ui->buffer, 1.0f);
		wlr_scene_node_set_position(&ui->buffer->node, (int)round(ui->x),
			(int)round(ui->y));
		notify_fx_move(s, (int)round(ui->x), (int)round(ui->y), 1.0f);
		fx_raise(s->config.notifications_shadow ? ui->shadow : NULL,
		pshell_config_blur(&s->config) ? ui->blur : NULL, ui->buffer);
	screenshot_fx_raise(s);
		wl_event_source_timer_update(ui->anim_timer, 0);
		return 0;
	}
	if (t < 0)
		t = 0;
	/* New cards fade in while sliding a short distance into place. */
	double inv = 1.0 - t;
	double ease = 1.0 - inv * inv * inv;
	wlr_scene_buffer_set_opacity(ui->buffer, (float)ease);
	double dx = inv * inv * ui->slide_x;
	double dy = inv * inv * ui->slide_y;
	wlr_scene_node_set_position(&ui->buffer->node, (int)round(ui->x + dx),
		(int)round(ui->y + dy));
	notify_fx_move(s, (int)round(ui->x + dx), (int)round(ui->y + dy), (float)ease);
	fx_raise(s->config.notifications_shadow ? ui->shadow : NULL,
		pshell_config_blur(&s->config) ? ui->blur : NULL, ui->buffer);
	screenshot_fx_raise(s);
	wl_event_source_timer_update(ui->anim_timer, 16);
	return 0;
}

static void notify_ui_hide(struct polaris_server *s) {
	struct notification_ui *ui = &s->notif_ui;
	ui->count = 0;
	ui->w = 0;
	ui->h = 0;
	ui->animating = false;
	for (int i = 0; i < NOTIF_VISIBLE; i++)
		ui->thumb_valid[i] = false;
	if (ui->anim_timer)
		wl_event_source_timer_update(ui->anim_timer, 0);
	if (ui->buffer) {
		wlr_scene_buffer_set_opacity(ui->buffer, 1.0f);
		wlr_scene_node_set_enabled(&ui->buffer->node, false);
		wlr_scene_buffer_set_buffer(ui->buffer, NULL);
	}
	if (ui->shadow)
		wlr_scene_node_set_enabled(&ui->shadow->node, false);
	if (ui->blur)
		wlr_scene_node_set_enabled(&ui->blur->node, false);
	if (ui->timer)
		wl_event_source_timer_update(ui->timer, 0);
}

static void notify_ui_render(struct polaris_server *s) {
	struct notification_ui *ui = &s->notif_ui;
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output || !s->layer_overlay) {
		notify_ui_hide(s);
		return;
	}
	struct wlr_box wa = server_overlay_area(s, po->wlr_output);
	if (wa.width < 64 || wa.height < 64) {
		notify_ui_hide(s);
		return;
	}
	double sc = ui_scale(s);
	const char *font = s->config.font[0] ? s->config.font : "Sans 10";
	bool compact = strcmp(s->config.notifications_style, "compact") == 0;
	const char *pos = s->config.notifications_position;
	bool pos_left = strcmp(pos, "top-left") == 0 || strcmp(pos, "bottom-left") == 0;
	bool pos_bottom = strcmp(pos, "bottom-right") == 0 || strcmp(pos, "bottom-left") == 0;

	uint64_t old_ids[NOTIF_VISIBLE] = {0};
	int old_count = ui->count;
	if (old_count > NOTIF_VISIBLE)
		old_count = NOTIF_VISIBLE;
	for (int i = 0; i < old_count; i++)
		old_ids[i] = ui->ids[i];

	struct card_text cards[NOTIF_VISIBLE];
	int ids[NOTIF_VISIBLE];
	int nc = 0;
	for (int i = s->notification_count - 1; i >= 0 && nc < NOTIF_VISIBLE; i--) {
		const struct polaris_notification *n = &s->notifications[i];
		if (!n->popup || !pconfig_notification_shown(&s->config, n->urgency))
			continue;
		struct card_text *ct = &cards[nc];
		memset(ct, 0, sizeof(*ct));
		snprintf(ct->app, sizeof(ct->app), "%s", n->app);
		snprintf(ct->title, sizeof(ct->title), "%s", n->title);
		snprintf(ct->body, sizeof(ct->body), "%s", n->body);
		if (n->thumb && n->thumb_w > 0 && n->thumb_h > 0) {
			ct->has_thumb = true;
			ct->thumb = n->thumb;
			ct->thumb_w = n->thumb_w;
			ct->thumb_h = n->thumb_h;
		}
		ids[nc] = (int)n->id;
		nc++;
	}
	if (nc == 0) {
		notify_ui_hide(s);
		return;
	}

	double card_wd = card_width_for(&s->config, compact, sc);
	int card_w = (int)lround(card_wd);
	for (int i = 0; i < NOTIF_VISIBLE; i++)
		ui->thumb_valid[i] = false;
	double gap = 8.0 * sc;
	cairo_surface_t *scratch = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	cairo_t *scr = cairo_create(scratch);
	double heights[NOTIF_VISIBLE];
	double total = 0;
	for (int i = 0; i < nc; i++) {
		heights[i] = card_height(scr, &cards[i], font, sc, compact, card_wd);
		total += heights[i] + (i ? gap : 0);
	}
	cairo_destroy(scr);
	cairo_surface_destroy(scratch);

	int buf_w = card_w;
	int buf_h = (int)lround(total);
	if (buf_h < 1)
		buf_h = 1;
	double x = pos_left ? wa.x + 12.0 * sc
		: wa.x + wa.width - card_wd - 12.0 * sc;
	double y = pos_bottom ? wa.y + wa.height - buf_h - 12.0 * sc
		: wa.y + 12.0 * sc;
	if (x < wa.x + 4.0)
		x = wa.x + 4.0;
	if (x + card_wd > wa.x + wa.width - 4.0)
		x = wa.x + wa.width - card_wd - 4.0;
	if (y < wa.y + 4.0)
		y = wa.y + 4.0;
	if (y + buf_h > wa.y + wa.height - 4.0)
		y = wa.y + wa.height - buf_h - 4.0;
	struct soft_buffer *sb = soft_buffer_create(buf_w, buf_h);
	cairo_surface_t *surf = cairo_image_surface_create_for_data(sb->data,
		CAIRO_FORMAT_ARGB32, buf_w, buf_h, (int)sb->stride);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&sb->base);
		notify_ui_hide(s);
		return;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgba(cr, 0, 0, 0, 0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		double pad = (compact ? 9.0 : 12.0) * sc;
		double badge = compact ? 0.0 : 28.0 * sc;
		double gap_x = (compact ? 6.0 : 10.0) * sc;
		double twidth = card_w - pad * 2.0 - badge - gap_x;
		double cy = 0;
		for (int i = 0; i < nc; i++) {
			struct card_text *ct = &cards[i];
			double ch = heights[i];
			double rad = s->config.notifications_radius * sc;
			if (rad > (card_w - 2.0) / 2.0)
				rad = (card_w - 2.0) / 2.0;
			if (rad > (ch - 2.0) / 2.0)
				rad = (ch - 2.0) / 2.0;
			if (rad < 0)
				rad = 0;
			uint32_t accent = s->shell_theme.accent;
			const struct polaris_notification *n =
				services_notification_find(s, (uint64_t)ids[i]);
			if (n && n->urgency >= 2)
				accent = s->shell_theme.urgent;

			/* Soft drop shadow: a few widening rounded layers. */
			if (s->config.notifications_shadow) {
				for (int k = 4; k >= 1; k--) {
					rounded_rect(cr, 1.0 + k * 0.5, cy + 2.0 + k * 1.1 * sc,
						card_w - 2.0 - k, ch - 2.0, rad);
					cairo_set_source_rgba(cr, 0, 0, 0, 0.055);
					cairo_fill(cr);
				}
			}
			/* Polaris Shell notification card: taskbar Look background/opacity/
			 * blur and global glass settings apply too. */
			double card_base = s->config.notifications_opacity / 100.0;
			if (card_base < 0.3)
				card_base = 0.3;
			if (card_base > 1.0)
				card_base = 1.0;
			struct pshell_style shell_style;
			pshell_style_resolve_config(&shell_style, &s->config, card_base);
			cairo_save(cr);
			rounded_rect(cr, 1.0, cy + 1.0, card_w - 2.0, ch - 2.0, rad);
			cairo_clip(cr);
			pshell_style_fill(&shell_style, &s->look.glass, cr, x, y, sc,
				s->shell_theme.bg_alt, s->look.glass.ok);
			cairo_restore(cr);
			rounded_rect(cr, 1.0, cy + 1.0, card_w - 2.0, ch - 2.0, rad);
			set_source_hex(cr, s->shell_theme.border, 0.9);
			cairo_set_line_width(cr, 1.0);
			cairo_stroke(cr);

			double tx = pad;
			if (compact) {
				/* Slim accent rail instead of the app badge. */
				double bar_w = 2.5 * sc;
				rounded_rect(cr, pad * 0.45, cy + pad, bar_w,
					ch - pad * 2.0, bar_w * 0.5);
				set_source_hex(cr, accent, 0.9);
				cairo_fill(cr);
				tx = pad + 6.0 * sc;
			} else {
				/* App badge: rounded accent-tinted tile with the first letter. */
				double bx = pad;
				double by = cy + pad;
				double brad = 8.0 * sc;
				rounded_rect(cr, bx, by, badge, badge, brad);
				set_source_hex(cr, accent, 0.20);
				cairo_fill_preserve(cr);
				set_source_hex(cr, accent, 0.55);
				cairo_set_line_width(cr, 1.0);
				cairo_stroke(cr);
				char glyph[8] = "!";
				for (const char *p = ct->app[0] ? ct->app : ct->title; p && *p; p++) {
					unsigned char gch = (unsigned char)*p;
					if (gch > 0x20 && gch < 0x7f && isalnum(gch)) {
						glyph[0] = (char)toupper(gch);
						glyph[1] = 0;
						break;
					}
				}
				PangoLayout *bl = make_layout(cr, font, PANGO_WEIGHT_BOLD, 10.5 * sc,
					badge, 1);
				pango_layout_set_text(bl, glyph, -1);
				int gw = 0, gh = 0;
				pango_layout_get_pixel_size(bl, &gw, &gh);
				set_source_hex(cr, accent, 1.0);
				cairo_move_to(cr, bx + (badge - gw) / 2.0, by + (badge - gh) / 2.0);
				pango_cairo_show_layout(cr, bl);
				g_object_unref(bl);
				tx = pad + badge + gap_x;
			}

			double ty = cy + pad;
			double oh = measure_layout(cr, ct->app, font, PANGO_WEIGHT_MEDIUM,
				8.0 * sc, twidth, 1);
			if (oh > 0) {
				draw_text(cr, ct->app, font, PANGO_WEIGHT_MEDIUM, 8.0 * sc,
					tx, ty, twidth, 1, s->shell_theme.fg_dim, 0.95);
				ty += oh + 1.0 * sc;
			}
			int tlines = compact ? 1 : 2;
			int blines = compact ? 2 : 4;
			double th = measure_layout(cr, ct->title, font, PANGO_WEIGHT_BOLD,
				10.5 * sc, twidth, tlines);
			draw_text(cr, ct->title, font, PANGO_WEIGHT_BOLD, 10.5 * sc,
				tx, ty, twidth, tlines, s->shell_theme.fg, 1.0);
			ty += th;
			double body_h = 0;
			if (ct->body[0]) {
				ty += 2.0 * sc;
				draw_text(cr, ct->body, font, PANGO_WEIGHT_NORMAL, 9.5 * sc,
					tx, ty, twidth, blines, s->shell_theme.fg_dim, 1.0);
				body_h = measure_layout(cr, ct->body, font, PANGO_WEIGHT_NORMAL,
					9.5 * sc, twidth, blines);
			}
			if (ct->has_thumb) {
				double pw = 0, ph = 0;
				card_thumb_size(ct, twidth, sc, &pw, &ph);
				double py = ty + body_h + 6.0 * sc;
				cairo_surface_t *ts = cairo_image_surface_create_for_data(
					(unsigned char *)ct->thumb, CAIRO_FORMAT_ARGB32,
					ct->thumb_w, ct->thumb_h, ct->thumb_w * 4);
				if (ts && cairo_surface_status(ts) == CAIRO_STATUS_SUCCESS) {
					cairo_surface_mark_dirty(ts);
					cairo_save(cr);
					rounded_rect(cr, tx, py, pw, ph, 6.0 * sc);
					cairo_clip(cr);
					cairo_save(cr);
					cairo_translate(cr, tx, py);
					cairo_scale(cr, pw / (double)ct->thumb_w,
						ph / (double)ct->thumb_h);
					cairo_set_source_surface(cr, ts, 0, 0);
					cairo_pattern_set_filter(cairo_get_source(cr),
						CAIRO_FILTER_GOOD);
					cairo_paint(cr);
					cairo_restore(cr);
					cairo_restore(cr);
				}
				if (ts)
					cairo_surface_destroy(ts);
				rounded_rect(cr, tx, py, pw, ph, 6.0 * sc);
				set_source_hex(cr, s->shell_theme.border, 0.65);
				cairo_set_line_width(cr, 1.0);
				cairo_stroke(cr);
				ui->thumb_x[i] = tx;
				ui->thumb_y[i] = cy + (py - cy);
				ui->thumb_w[i] = pw;
				ui->thumb_h[i] = ph;
				ui->thumb_valid[i] = true;
			}
			ui->ids[i] = (uint64_t)ids[i];
			ui->card_y[i] = cy;
			ui->card_h[i] = ch;
			cy += ch + gap;
		}
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	if (!ui->buffer) {
		ui->buffer = wlr_scene_buffer_create(s->layer_overlay, NULL);
		if (ui->buffer) {
			ui->shadow = fx_shadow_create(s->layer_overlay, 0.0f);
			ui->blur = fx_blur_create(s->layer_overlay, ui->buffer);
		}
	}
	if (!ui->buffer) {
		wlr_buffer_drop(&sb->base);
		notify_ui_hide(s);
		return;
	}
	ui->x = x;
	ui->y = y;
	ui->w = buf_w;
	ui->h = buf_h;
	double fxr = s->config.notifications_radius * sc;
	double min_h = (compact ? 40.0 : 52.0) * sc;
	if (fxr > min_h / 2.0)
		fxr = min_h / 2.0;
	if (fxr > card_wd / 2.0)
		fxr = card_wd / 2.0;
	if (fxr < 0)
		fxr = 0;
	ui->fx_radius = (int)lround(fxr);
	ui->count = nc;
	wlr_scene_buffer_set_buffer(ui->buffer, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(ui->buffer, buf_w, buf_h);
	bool has_new = (old_count == 0);
	for (int i = 0; i < nc && !has_new; i++) {
		bool found = false;
		for (int j = 0; j < old_count; j++) {
			if (old_ids[j] == (uint64_t)ids[i]) {
				found = true;
				break;
			}
		}
		if (!found)
			has_new = true;
	}
	ui->slide_x = pos_left ? -NOTIF_SLIDE_PX * sc : (pos_bottom ? 0.0 : NOTIF_SLIDE_PX * sc);
	ui->slide_y = pos_bottom ? NOTIF_SLIDE_PX * sc : 0.0;
	if (s->config.animations && has_new && ui->anim_timer) {
		ui->animating = true;
		ui->anim_start_ms = mono_ms();
		wlr_scene_buffer_set_opacity(ui->buffer, 0.0f);
		wlr_scene_node_set_position(&ui->buffer->node,
			(int)round(x + ui->slide_x), (int)round(y + ui->slide_y));
		notify_fx_move(s, (int)round(x + ui->slide_x),
			(int)round(y + ui->slide_y), 0.0f);
		wl_event_source_timer_update(ui->anim_timer, 16);
	} else {
		ui->animating = false;
		wlr_scene_buffer_set_opacity(ui->buffer, 1.0f);
		wlr_scene_node_set_position(&ui->buffer->node, (int)round(x), (int)round(y));
		notify_fx_move(s, (int)round(x), (int)round(y), 1.0f);
	}
	wlr_scene_node_set_enabled(&ui->buffer->node, true);
	fx_raise(s->config.notifications_shadow ? ui->shadow : NULL,
		pshell_config_blur(&s->config) ? ui->blur : NULL, ui->buffer);
	screenshot_fx_raise(s);
}

void notifications_ui_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->notif_ui, 0, sizeof(s->notif_ui));
	if (s->loop) {
		s->notif_ui.timer = wl_event_loop_add_timer(s->loop, notif_timeout_cb, s);
		s->notif_ui.anim_timer = wl_event_loop_add_timer(s->loop, notif_anim_cb, s);
	}
}

void notifications_ui_fini(struct polaris_server *s) {
	if (!s)
		return;
	notify_ui_hide(s);
	if (s->notif_ui.timer) {
		wl_event_source_remove(s->notif_ui.timer);
		s->notif_ui.timer = NULL;
	}
	if (s->notif_ui.anim_timer) {
		wl_event_source_remove(s->notif_ui.anim_timer);
		s->notif_ui.anim_timer = NULL;
	}
	if (s->notif_ui.buffer) {
		wlr_scene_node_destroy(&s->notif_ui.buffer->node);
		s->notif_ui.buffer = NULL;
	}
	if (s->notif_ui.blur) {
		wlr_scene_node_destroy(&s->notif_ui.blur->node);
		s->notif_ui.blur = NULL;
	}
	if (s->notif_ui.shadow) {
		wlr_scene_node_destroy(&s->notif_ui.shadow->node);
		s->notif_ui.shadow = NULL;
	}
}

void notifications_ui_sync(struct polaris_server *s) {
	if (!s)
		return;
	notify_ui_render(s);
	notif_ui_update_timer(s);
}

bool notifications_ui_newest_thumb_rect(struct polaris_server *s,
		double *x, double *y, double *w, double *h) {
	if (!s)
		return false;
	struct notification_ui *ui = &s->notif_ui;
	if (ui->count <= 0 || !ui->thumb_valid[0] ||
			ui->thumb_w[0] <= 0 || ui->thumb_h[0] <= 0)
		return false;
	if (x)
		*x = ui->x + ui->thumb_x[0];
	if (y)
		*y = ui->y + ui->thumb_y[0];
	if (w)
		*w = ui->thumb_w[0];
	if (h)
		*h = ui->thumb_h[0];
	return true;
}

void notifications_ui_apply_config(struct polaris_server *s) {
	if (!s)
		return;
	if (s->config.notifications_dnd || strcmp(s->config.notifications_urgency, "all") != 0) {
		for (int i = 0; i < s->notification_count; i++) {
			struct polaris_notification *n = &s->notifications[i];
			if (n->popup && (s->config.notifications_dnd ||
					!pconfig_notification_shown(&s->config, n->urgency))) {
				n->popup = false;
				n->popup_deadline_ms = 0;
				notifications_emit_closed(s, n->id, 2);
			}
		}
	}
	notifications_ui_sync(s);
}

void notifications_emit_closed(struct polaris_server *s, uint64_t id, uint32_t reason) {
	if (!s)
		return;
	notif_dbus_emit_closed(s, id, reason);
}

void notifications_dismiss_id(struct polaris_server *s, uint64_t id, uint32_t reason) {
	struct polaris_notification *n = services_notification_find(s, id);
	if (!n)
		return;
	if (!n->popup)
		return;
	n->popup = false;
	n->popup_deadline_ms = 0;
	notifications_emit_closed(s, id, reason);
	notifications_ui_sync(s);
	server_notify_changed(s);
}

void notifications_dismiss_all(struct polaris_server *s, uint32_t reason) {
	if (!s)
		return;
	bool any = false;
	for (int i = 0; i < s->notification_count; i++) {
		struct polaris_notification *n = &s->notifications[i];
		if (!n->popup)
			continue;
		n->popup = false;
		n->popup_deadline_ms = 0;
		notifications_emit_closed(s, n->id, reason);
		any = true;
	}
	if (any) {
		notifications_ui_sync(s);
		server_notify_changed(s);
	}
}

bool notifications_ui_click(struct polaris_server *s, double x, double y) {
	if (!s || s->notif_ui.count <= 0)
		return false;
	struct notification_ui *ui = &s->notif_ui;
	if (x < ui->x || x >= ui->x + ui->w || y < ui->y || y >= ui->y + ui->h)
		return false;
	double ry = y - ui->y;
	for (int i = 0; i < ui->count; i++) {
		if (ry >= ui->card_y[i] && ry < ui->card_y[i] + ui->card_h[i]) {
			notifications_dismiss_id(s, ui->ids[i], 2);
			return true;
		}
	}
	return false;
}
