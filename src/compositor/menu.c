#include "server.h"
#include "util.h"
#include "log.h"
#include "shellstyle.h"
#include "tray.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <xkbcommon/xkbcommon.h>

#define MENU_PI 3.14159265358979323846
#define MENU_PI_2 1.57079632679489661923
#define MENU_TRAY_PAGE_MAX 18

/* Compositor-drawn right-click menus for the taskbar, pinned/running app tiles and
 * window title bars. Drawn into a small CPU buffer on the overlay layer so the
 * bar/taskbar surfaces stay tiny and third-party windows need no special code. */

enum {
	ACT_NONE = 0,
	ACT_OPEN_PIN,
	ACT_UNPIN,
	ACT_FOCUS_WIN,
	ACT_MIN_WIN,
	ACT_MAX_WIN,
	ACT_FULL_WIN,
	ACT_FLOAT_WIN,
	ACT_CLOSE_WIN,
	ACT_START_MENU,
	ACT_SHOW_DESKTOP,
	ACT_QUICKSETTINGS,
	ACT_CALENDAR,
	ACT_SETTINGS,
	ACT_TERMINAL,
	ACT_CLEAR_NOTIF,
	ACT_EDIT_TASKBAR,
	ACT_TASKBAR_SETTINGS,
	ACT_TRAY_ACTIVATE,
	ACT_TRAY_MENU,
};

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

static double menu_scale(const struct polaris_server *s) {
	double sc = s ? s->config.ui_scale : 1.0;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static void set_source_hex(cairo_t *cr, uint32_t color, double alpha_mul) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha_mul);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	if (r > w / 2.0)
		r = w / 2.0;
	if (r > h / 2.0)
		r = h / 2.0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -MENU_PI_2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, MENU_PI_2);
	cairo_arc(cr, x + r, y + h - r, r, MENU_PI_2, MENU_PI);
	cairo_arc(cr, x + r, y + r, r, MENU_PI, 3.0 * MENU_PI_2);
	cairo_close_path(cr);
}

static const char *menu_font(const struct polaris_server *s) {
	return (s && s->config.font[0]) ? s->config.font : "Sans 10";
}

static double item_height(const struct polaris_menu_item *it, double sc) {
	if (it->sep)
		return 7.0 * sc;
	return 30.0 * sc;
}

static double menu_total_height(const struct polaris_menu *m, double sc) {
	double h = 10.0 * sc;
	for (int i = 0; i < m->count; i++)
		h += item_height(&m->items[i], sc);
	return h;
}

static double menu_width(const struct polaris_menu *m, double sc) {
	(void)m;
	return 232.0 * sc;
}

#define MENU_FADE_MS 120

static int64_t menu_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static int menu_fade_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct polaris_menu *m = &s->menu;
	if (!m->open || !m->buffer) {
		if (m->fade_timer)
			wl_event_source_timer_update(m->fade_timer, 0);
		return 0;
	}
	int64_t elapsed = menu_now_ms() - m->fade_start_ms;
	double t = (double)elapsed / (double)MENU_FADE_MS;
	if (t >= 1.0) {
		wlr_scene_buffer_set_opacity(m->buffer, 1.0f);
		fx_blur_alpha(m->blur, 1.0f);
		fx_shadow_alpha(m->shadow, 1.0f);
		wl_event_source_timer_update(m->fade_timer, 0);
		return 0;
	}
	if (t < 0)
		t = 0;
	/* Ease-out quadratic: quick, calm settle. */
	double ease = 1.0 - (1.0 - t) * (1.0 - t);
	wlr_scene_buffer_set_opacity(m->buffer, (float)ease);
	fx_blur_alpha(m->blur, (float)ease);
	fx_shadow_alpha(m->shadow, (float)ease);
	wl_event_source_timer_update(m->fade_timer, 16);
	return 0;
}

static void menu_draw(struct polaris_server *s) {
	struct polaris_menu *m = &s->menu;
	if (!s->menu.buffer)
		return;
	double sc = menu_scale(s);
	int w = (int)lround(menu_width(m, sc));
	int h = (int)lround(menu_total_height(m, sc));
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	struct soft_buffer *sb = soft_buffer_create(w, h);
	cairo_surface_t *surf = cairo_image_surface_create_for_data(sb->data,
		CAIRO_FORMAT_ARGB32, w, h, (int)sb->stride);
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
		double pad = 5.0 * sc;
		double mr = (double)s->config.menu_radius * sc;
		if (mr < 0.0)
			mr = 0.0;
		double menu_base = (double)s->config.menu_opacity / 100.0;
		if (menu_base < 0.3)
			menu_base = 0.3;
		if (menu_base > 1.0)
			menu_base = 1.0;
		/* Polaris Shell menu card: taskbar Look background/opacity/blur and
		 * global glass settings apply here too; backdrop aligned to the menu
		 * position (buffer pixels are ui_scale times layout pixels). */
		struct pshell_style shell_style;
		pshell_style_resolve_config(&shell_style, &s->config, menu_base);
		cairo_save(cr);
		rounded_rect(cr, 0.5, 0.5, w - 1.0, h - 1.0, mr);
		cairo_clip(cr);
		pshell_style_fill(&shell_style, &s->look.glass, cr, m->x, m->y, sc,
			s->shell_theme.bg_alt, s->look.glass.ok);
		cairo_restore(cr);
		rounded_rect(cr, 0.5, 0.5, w - 1.0, h - 1.0, mr);
		set_source_hex(cr, s->shell_theme.border, 1.0);
		cairo_set_line_width(cr, 1.0 * sc);
		cairo_stroke(cr);

		char family[128];
		double fsize = 10.0;
		pconfig_parse_font(menu_font(s), family, sizeof(family), &fsize);
		if (fsize < 4)
			fsize = 10;
		double y = pad;
		for (int i = 0; i < m->count; i++) {
			struct polaris_menu_item *it = &m->items[i];
			double ih = item_height(it, sc);
			if (it->sep) {
				set_source_hex(cr, s->shell_theme.border, 1.0);
				cairo_rectangle(cr, 10.0 * sc, y + ih / 2.0, w - 20.0 * sc, 1.0 * sc);
				cairo_fill(cr);
				y += ih;
				continue;
			}
			bool hovered = (m->hover == i && it->enabled && !it->header);
			if (hovered) {
				rounded_rect(cr, pad, y + 1.0 * sc, w - 2.0 * pad, ih - 2.0 * sc,
					5.0 * sc);
				set_source_hex(cr, it->danger ? s->shell_theme.urgent : s->shell_theme.selection,
					0.95);
				cairo_fill(cr);
			}
			PangoLayout *layout = pango_cairo_create_layout(cr);
			PangoFontDescription *desc = pango_font_description_new();
			pango_font_description_set_family(desc, family[0] ? family : "Sans");
			pango_font_description_set_size(desc,
				(int)(fsize * sc * PANGO_SCALE));
			if (it->header)
				pango_font_description_set_weight(desc, PANGO_WEIGHT_SEMIBOLD);
			pango_layout_set_font_description(layout, desc);
			pango_font_description_free(desc);
			pango_layout_set_text(layout, it->label, -1);
			double label_w = w - (it->submenu ? 42.0 : 32.0) * sc;
			if (label_w < 8.0 * sc)
				label_w = 8.0 * sc;
			pango_layout_set_width(layout, (int)(label_w * PANGO_SCALE));
			pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
			pango_layout_set_single_paragraph_mode(layout, TRUE);
			int pw = 0, ph = 0;
			pango_layout_get_pixel_size(layout, &pw, &ph);
			uint32_t col;
			double alpha = 1.0;
			if (it->header)
				col = s->shell_theme.fg_dim;
			else if (!it->enabled) {
				col = s->shell_theme.fg_dim;
				alpha = 0.55;
			} else if (it->danger)
				col = s->shell_theme.urgent;
			else
				col = s->shell_theme.fg;
			set_source_hex(cr, col, alpha);
			cairo_move_to(cr, 12.0 * sc, y + (ih - ph) / 2.0);
			pango_cairo_show_layout(cr, layout);
			g_object_unref(layout);
			if (it->submenu) {
				double ax = w - 15.0 * sc, ay = y + ih / 2.0;
				set_source_hex(cr, col, alpha);
				cairo_set_line_width(cr, fmax(1.0, 1.35 * sc));
				cairo_move_to(cr, ax - 3.5 * sc, ay - 4.0 * sc);
				cairo_line_to(cr, ax + 0.5 * sc, ay);
				cairo_line_to(cr, ax - 3.5 * sc, ay + 4.0 * sc);
				cairo_stroke(cr);
			}
			y += ih;
		}
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	struct wlr_scene_buffer *node = s->menu.buffer;
	wlr_scene_buffer_set_buffer(node, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(node, w, h);
	int px = (int)lround(m->x);
	int py = (int)lround(m->y);
	wlr_scene_node_set_position(&node->node, px, py);
	wlr_scene_node_set_enabled(&node->node, true);
	m->width = w;
	m->height = h;
	if (m->shadow) {
		int radius = (int)lround(9.0 * sc);
		fx_shadow_sync(m->shadow, px, py, w, h, radius, 0.0f);
		wlr_scene_node_set_enabled(&m->shadow->node, true);
		fx_shadow_alpha(m->shadow, 1.0f);
	}
	if (m->blur) {
		fx_blur_sync(m->blur, px, py, w, h, 0);
		bool on = pshell_config_blur(&s->config);
		wlr_scene_node_set_enabled(&m->blur->node, on);
		fx_blur_alpha(m->blur, 1.0f);
	}
	fx_raise(m->shadow, pshell_config_blur(&s->config) ? m->blur : NULL, node);
}

static int menu_item_at(struct polaris_server *s, double lx, double ly) {
	struct polaris_menu *m = &s->menu;
	if (!m->open)
		return -1;
	double sc = menu_scale(s);
	double pad = 5.0 * sc;
	if (lx < m->x + pad || lx >= m->x + m->width - pad ||
			ly < m->y + pad || ly >= m->y + m->height - pad)
		return -1;
	double y = m->y + pad;
	for (int i = 0; i < m->count; i++) {
		double ih = item_height(&m->items[i], sc);
		if (ly >= y && ly < y + ih) {
			struct polaris_menu_item *it = &m->items[i];
			if (it->sep || it->header || !it->enabled)
				return -1;
			return i;
		}
		y += ih;
	}
	return -1;
}

void wm_menu_close(struct polaris_server *s) {
	if (!s)
		return;
	if (s->menu.open)
		LOG_DEBUG("menu closed");
	s->menu.open = false;
	{
		for (int i = 0; i < s->nbars; i++)
			s->bars[i].vis_deadline_ms = 0;
	}
	s->menu.hover = -1;
	s->menu.count = 0;
	s->menu.target_id = 0;
	s->menu.arg[0] = 0;
	s->menu.tray_mode = false;
	s->menu.tray_service[0] = 0;
	s->menu.tray_parent = 0;
	s->menu.tray_depth = 0;
	if (s->menu.fade_timer)
		wl_event_source_timer_update(s->menu.fade_timer, 0);
	if (s->menu.buffer) {
		wlr_scene_buffer_set_opacity(s->menu.buffer, 1.0f);
		wlr_scene_node_set_enabled(&s->menu.buffer->node, false);
		wlr_scene_buffer_set_buffer(s->menu.buffer, NULL);
	}
	if (s->menu.shadow)
		wlr_scene_node_set_enabled(&s->menu.shadow->node, false);
	if (s->menu.blur)
		wlr_scene_node_set_enabled(&s->menu.blur->node, false);
	if (s->menu.fade_timer) {
		fx_blur_alpha(s->menu.blur, 1.0f);
		fx_shadow_alpha(s->menu.shadow, 1.0f);
	}
	wm_bar_visibility_changed(s);
}

void wm_menu_fini(struct polaris_server *s) {
	if (!s)
		return;
	wm_menu_close(s);
	if (s->menu.buffer) {
		wlr_scene_node_destroy(&s->menu.buffer->node);
		s->menu.buffer = NULL;
	}
	if (s->menu.blur) {
		wlr_scene_node_destroy(&s->menu.blur->node);
		s->menu.blur = NULL;
	}
	if (s->menu.shadow) {
		wlr_scene_node_destroy(&s->menu.shadow->node);
		s->menu.shadow = NULL;
	}
	if (s->menu.fade_timer) {
		wl_event_source_remove(s->menu.fade_timer);
		s->menu.fade_timer = NULL;
	}
}

bool wm_menu_is_open(struct polaris_server *s) {
	return s && s->menu.open;
}

/* Re-render an open menu after a config/theme change (e.g. glass toggle) so
 * its cached buffer and blur/shadow nodes match the current settings. */
void wm_menu_redraw(struct polaris_server *s) {
	if (!s || !s->menu.open || !s->menu.buffer)
		return;
	menu_draw(s);
}

static void menu_reset(struct polaris_server *s) {
	struct polaris_menu *m = &s->menu;
	m->count = 0;
	m->hover = -1;
	m->target_id = 0;
	m->arg[0] = 0;
	m->tray_mode = false;
	m->tray_service[0] = 0;
	m->tray_parent = 0;
	m->tray_depth = 0;
}

static struct polaris_menu_item *menu_add(struct polaris_server *s, const char *label,
		int action, bool enabled, bool danger) {
	struct polaris_menu *m = &s->menu;
	if (m->count >= (int)(sizeof(m->items) / sizeof(m->items[0])))
		return NULL;
	struct polaris_menu_item *it = &m->items[m->count++];
	memset(it, 0, sizeof(*it));
	snprintf(it->label, sizeof(it->label), "%s", label ? label : "");
	it->action = action;
	it->enabled = enabled;
	it->danger = danger;
	return it;
}

static void menu_add_sep(struct polaris_server *s) {
	struct polaris_menu *m = &s->menu;
	if (m->count >= (int)(sizeof(m->items) / sizeof(m->items[0])))
		return;
	struct polaris_menu_item *it = &m->items[m->count++];
	memset(it, 0, sizeof(*it));
	it->sep = true;
}

static void menu_add_header(struct polaris_server *s, const char *title) {
	struct polaris_menu_item *it = menu_add(s, title, ACT_NONE, false, false);
	if (it)
		it->header = true;
}

static void menu_show(struct polaris_server *s) {
	struct polaris_menu *m = &s->menu;
	if (!s->layer_overlay)
		return;
	if (!m->buffer) {
		m->buffer = wlr_scene_buffer_create(s->layer_overlay, NULL);
		if (!m->buffer) {
			m->open = false;
			return;
		}
		m->shadow = fx_shadow_create(s->layer_overlay, 0.0f);
		m->blur = fx_blur_create(s->layer_overlay, m->buffer);
	}
	double sc = menu_scale(s);
	int w = (int)lround(menu_width(m, sc));
	int h = (int)lround(menu_total_height(m, sc));
	int ox = 0, oy = 0, ow = 1280, oh = 800;
	struct polaris_output *po = server_primary_output(s);
	if (po && po->wlr_output) {
		struct wlr_box box = server_overlay_area(s, po->wlr_output);
		ox = box.x;
		oy = box.y;
		ow = box.width;
		oh = box.height;
	}
	double x = s->cursor ? s->cursor->x : m->x;
	double y = s->cursor ? s->cursor->y : m->y;
	if (x + w > ox + ow - 4)
		x = ox + ow - w - 4;
	if (y + h > oy + oh - 4)
		y = oy + oh - h - 4;
	if (x < ox + 4)
		x = ox + 4;
	if (y < oy + 4)
		y = oy + 4;
	m->x = x;
	m->y = y;
	m->open = true;
	m->hover = -1;
	if (s->launcher_open)
		server_close_launcher(s);
	if (s->panel_open)
		server_close_panel(s);
	if (s->seat)
		wlr_seat_pointer_notify_clear_focus(s->seat);
	wlr_scene_node_raise_to_top(&m->buffer->node);
	menu_draw(s);
	if (s->config.animations) {
		if (!m->fade_timer)
			m->fade_timer = wl_event_loop_add_timer(s->loop, menu_fade_cb, s);
		if (m->fade_timer) {
			m->fade_start_ms = menu_now_ms();
			wlr_scene_buffer_set_opacity(m->buffer, 0.0f);
			wl_event_source_timer_update(m->fade_timer, 16);
		}
	} else {
		wlr_scene_buffer_set_opacity(m->buffer, 1.0f);
	}
	LOG_DEBUG("menu open (%d items) at %.0f,%.0f", m->count, m->x, m->y);
}

/* ----------------------------------------------------- dbusmenu dropdown pages */

static bool menu_fill_tray_page(struct polaris_server *s, const char *service,
		int32_t parent) {
	struct polaris_menu *m = &s->menu;
	struct tray_menu_entry ents[MENU_TRAY_PAGE_MAX];
	int total = 0;
	if (!tray_menu_page(s, service, parent, ents, MENU_TRAY_PAGE_MAX, &total))
		return false;
	m->count = 0;
	m->hover = -1;
	m->target_id = 0;
	m->arg[0] = 0;
	int cap = (int)(sizeof(m->items) / sizeof(m->items[0]));
	int limit = total < MENU_TRAY_PAGE_MAX ? total : MENU_TRAY_PAGE_MAX;
	if (limit > cap - 1)
		limit = cap - 1;
	int added = 0;
	for (int i = 0; i < limit; i++) {
		if (total > limit && m->count >= cap - 1)
			break;
		if (m->count >= cap)
			break;
		struct tray_menu_entry *e = &ents[i];
		if (e->sep) {
			menu_add_sep(s);
			added++;
			continue;
		}
		char label[160];
		if (e->toggle)
			snprintf(label, sizeof(label), "%s%s",
				e->checked ? "\xe2\x9c\x93 " : "   ", e->label);
		else
			snprintf(label, sizeof(label), "%s", e->label);
		struct polaris_menu_item *it = menu_add(s, label,
			e->submenu ? ACT_NONE : ACT_TRAY_MENU, e->enabled, false);
		if (!it)
			break;
		it->menu_id = e->id;
		it->submenu = e->submenu;
		snprintf(it->arg, sizeof(it->arg), "%s", service);
		added++;
	}
	if (total > added && m->count < cap) {
		char more[48];
		snprintf(more, sizeof(more), "+%d more", total - added);
		menu_add(s, more, ACT_NONE, false, false);
	}
	return true;
}

static bool menu_tray_enter(struct polaris_server *s, int idx) {
	struct polaris_menu *m = &s->menu;
	if (!m->tray_mode || idx < 0 || idx >= m->count)
		return false;
	struct polaris_menu_item *it = &m->items[idx];
	if (!it->submenu || m->tray_depth >= POLARIS_MENU_TRAY_STACK)
		return false;
	int32_t old_parent = m->tray_parent;
	int32_t child = it->menu_id;
	char service[sizeof(m->tray_service)];
	memcpy(service, m->tray_service, sizeof(service));
	if (!menu_fill_tray_page(s, service, child))
		return false;
	m->tray_stack[m->tray_depth++] = old_parent;
	m->tray_parent = child;
	menu_draw(s);
	return true;
}

static bool menu_tray_back(struct polaris_server *s) {
	struct polaris_menu *m = &s->menu;
	if (!m->tray_mode || m->tray_depth <= 0)
		return false;
	int32_t parent = m->tray_stack[m->tray_depth - 1];
	char service[sizeof(m->tray_service)];
	memcpy(service, m->tray_service, sizeof(service));
	if (!menu_fill_tray_page(s, service, parent))
		return false;
	m->tray_depth--;
	m->tray_parent = parent;
	menu_draw(s);
	return true;
}

bool wm_menu_open_tray_root(struct polaris_server *s, const char *service) {
	if (!s || !service || !*service ||
			strlen(service) >= sizeof(s->menu.tray_service))
		return false;
	struct polaris_menu *m = &s->menu;
	menu_reset(s);
	if (!menu_fill_tray_page(s, service, 0) || m->count <= 0)
		return false;
	snprintf(m->tray_service, sizeof(m->tray_service), "%s", service);
	m->tray_mode = true;
	m->tray_parent = 0;
	m->tray_depth = 0;
	menu_show(s);
	return true;
}

void wm_menu_tray_removed(struct polaris_server *s, const char *service) {
	if (!s || !service)
		return;
	struct polaris_menu *m = &s->menu;
	if (m->tray_mode && strcmp(m->tray_service, service) == 0)
		wm_menu_close(s);
}

static bool win_target_valid(struct polaris_toplevel *t) {
	return t && t->mapped && !t->is_bar && !t->is_launcher && !t->is_panel &&
		!t->is_desktop && !t->override_redirect;
}

static void menu_add_window_header(struct polaris_server *s, struct polaris_toplevel *t) {
	char title[120];
	const char *src = t->title[0] ? t->title : wm_toplevel_app_id(t);
	if (!src || !*src)
		src = "Window";
	snprintf(title, sizeof(title), "%.*s", 48, src);
	menu_add_header(s, title);
	menu_add_sep(s);
}

void wm_menu_open_pin(struct polaris_server *s, const char *id) {
	if (!s || !id || !*id)
		return;
	menu_reset(s);
	snprintf(s->menu.arg, sizeof(s->menu.arg), "%s", id);
	menu_add(s, "Open", ACT_OPEN_PIN, true, false);
	menu_add_sep(s);
	menu_add(s, "Unpin from taskbar", ACT_UNPIN, true, false);
	menu_show(s);
}

void wm_menu_open_window(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !win_target_valid(t))
		return;
	menu_reset(s);
	s->menu.target_id = t->id;
	menu_add_window_header(s, t);
	menu_add(s, t->minimized ? "Restore & Focus" : "Focus", ACT_FOCUS_WIN, true, false);
	menu_add(s, t->minimized ? "Restore Window" : "Minimize", ACT_MIN_WIN, true, false);
	menu_add(s, t->maximized ? "Restore Size" : "Maximize", ACT_MAX_WIN, true, false);
	menu_add(s, t->fullscreen ? "Leave Fullscreen" : "Fullscreen", ACT_FULL_WIN, true, false);
	menu_add(s, t->floating ? "Tile" : "Float", ACT_FLOAT_WIN, true, false);
	menu_add_sep(s);
	menu_add(s, "Close", ACT_CLOSE_WIN, true, true);
	menu_show(s);
}

void wm_menu_open_titlebar(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !win_target_valid(t))
		return;
	menu_reset(s);
	s->menu.target_id = t->id;
	menu_add_window_header(s, t);
	menu_add(s, t->minimized ? "Restore Window" : "Minimize", ACT_MIN_WIN, true, false);
	menu_add(s, t->maximized ? "Restore Size" : "Maximize", ACT_MAX_WIN, true, false);
	menu_add(s, t->fullscreen ? "Leave Fullscreen" : "Fullscreen", ACT_FULL_WIN, true, false);
	menu_add(s, t->floating ? "Tile" : "Float", ACT_FLOAT_WIN, true, false);
	menu_add_sep(s);
	menu_add(s, "Close", ACT_CLOSE_WIN, true, true);
	menu_show(s);
}

void wm_menu_open_taskbar(struct polaris_server *s) {
	if (!s)
		return;
	menu_reset(s);
	menu_add(s, "Start Menu", ACT_START_MENU, true, false);
	menu_add(s, "Quick Settings", ACT_QUICKSETTINGS, true, false);
	menu_add(s, "Calendar", ACT_CALENDAR, true, false);
	menu_add(s, s->showdesktop ? "Restore Windows" : "Show Desktop", ACT_SHOW_DESKTOP, true, false);
	menu_add(s, s->bar_edit ? "Done Editing Taskbar" : "Edit Taskbar", ACT_EDIT_TASKBAR, true, false);
	menu_add(s, "Taskbar Settings...", ACT_TASKBAR_SETTINGS, true, false);
	menu_add_sep(s);
	menu_add(s, "Settings", ACT_SETTINGS, true, false);
	menu_add(s, "Open Terminal", ACT_TERMINAL, true, false);
	menu_show(s);
}

void wm_menu_open_tray(struct polaris_server *s, bool clock) {
	if (!s)
		return;
	menu_reset(s);
	if (clock) {
		menu_add(s, "Calendar", ACT_CALENDAR, true, false);
		menu_add(s, "Quick Settings", ACT_QUICKSETTINGS, true, false);
		menu_add_sep(s);
		menu_add(s, "Settings", ACT_SETTINGS, true, false);
	} else {
		menu_add(s, "Quick Settings", ACT_QUICKSETTINGS, true, false);
		menu_add(s, "Calendar", ACT_CALENDAR, true, false);
		menu_add(s, "Clear Notifications", ACT_CLEAR_NOTIF, s->notification_count > 0, false);
		menu_add_sep(s);
		menu_add(s, "Settings", ACT_SETTINGS, true, false);
		/* Constellation peer list (read-only, refreshed when the menu opens). */
		mesh_refresh(s);
		menu_add_sep(s);
		menu_add_header(s, "Constellation");
		int npeers = s->mesh.list.count;
		if (npeers <= 0) {
			menu_add(s, "No peers detected", ACT_NONE, false, false);
		} else {
			int shown = npeers < 6 ? npeers : 6;
			for (int i = 0; i < shown; i++) {
				const struct atlas_mesh_peer *p = &s->mesh.list.peers[i];
				char label[160];
				if (p->summary[0])
					snprintf(label, sizeof(label), "%s \xe2\x80\x94 %s",
						p->label, p->summary);
				else
					snprintf(label, sizeof(label), "%s", p->label);
				menu_add(s, label, ACT_NONE, true, false);
			}
			if (npeers > shown) {
				char more[48];
				snprintf(more, sizeof(more), "+%d more", npeers - shown);
				menu_add(s, more, ACT_NONE, false, false);
			}
		}
	}
	menu_show(s);
}

/* Overflow tray menu: lists every StatusNotifierItem so hidden icons stay
 * reachable; choosing one sends its Activate request. */
void wm_menu_open_sni(struct polaris_server *s) {
	if (!s)
		return;
	menu_reset(s);
	int count = tray_item_count(s);
	if (count <= 0) {
		menu_add(s, "No tray items", ACT_NONE, false, false);
		menu_show(s);
		return;
	}
	menu_add_header(s, "Tray");
	int shown = count < 12 ? count : 12;
	for (int i = 0; i < shown; i++) {
		char service[256], title[160];
		if (!tray_item_info(s, i, service, sizeof(service), title, sizeof(title)))
			continue;
		if (!title[0])
			snprintf(title, sizeof(title), "%.159s", service);
		struct polaris_menu_item *it = menu_add(s, title, ACT_TRAY_ACTIVATE, true, false);
		if (it)
			snprintf(it->arg, sizeof(it->arg), "%.255s", service);
	}
	if (count > shown) {
		char more[48];
		snprintf(more, sizeof(more), "+%d more", count - shown);
		menu_add(s, more, ACT_NONE, false, false);
	}
	menu_show(s);
}

static void start_settings(struct polaris_server *s) {
	if (!s)
		return;
	if (!server_spawn_settings(s))
		LOG_WARN("menu: could not launch Settings");
}

static void menu_run(struct polaris_server *s, int action, int target_id, const char *arg,
		int32_t menu_id) {
	struct polaris_toplevel *t = target_id > 0 ? server_toplevel_by_id(s, target_id) : NULL;
	if (t && !win_target_valid(t))
		t = NULL;
	/* Snapshot the values we need; running an action may invalidate the menu/target. */
	char pin_id[sizeof(s->menu.arg)];
	snprintf(pin_id, sizeof(pin_id), "%s", arg ? arg : "");
	wm_menu_close(s);
	switch (action) {
	case ACT_OPEN_PIN:
		if (pin_id[0])
			server_spawn_desktop(s, pin_id);
		break;
	case ACT_UNPIN:
		if (pin_id[0] && pinned_remove(&s->pinned, pin_id)) {
			if (!pinned_save(&s->pinned)) {
				pinned_add(&s->pinned, pin_id);
				LOG_WARN("menu: cannot save pins");
			} else {
				server_notify_changed(s);
			}
		}
		break;
	case ACT_FOCUS_WIN:
		if (t) {
			if (t->workspace >= 0 && t->workspace != s->current_workspace)
				wm_workspace_switch(s, t->workspace);
			if (t->minimized)
				wm_toplevel_minimize(t, false);
			else
				wm_focus(s, t);
		}
		break;
	case ACT_MIN_WIN:
		if (t)
			wm_toplevel_minimize(t, !t->minimized);
		break;
	case ACT_MAX_WIN:
		if (t)
			wm_toplevel_set_maximized(t, !t->maximized);
		break;
	case ACT_FULL_WIN:
		if (t)
			wm_toplevel_set_fullscreen(t, !t->fullscreen);
		break;
	case ACT_FLOAT_WIN:
		if (t)
			wm_toplevel_set_floating(t, !t->floating);
		break;
	case ACT_CLOSE_WIN:
		if (t)
			wm_toplevel_close(t);
		break;
	case ACT_START_MENU:
		server_toggle_launcher(s, true);
		break;
	case ACT_SHOW_DESKTOP:
		wm_show_desktop(s, !s->showdesktop);
		break;
	case ACT_QUICKSETTINGS:
		server_toggle_panel(s, "quicksettings");
		break;
	case ACT_CALENDAR:
		server_toggle_panel(s, "calendar");
		break;
	case ACT_TASKBAR_SETTINGS:
		if (!server_spawn_settings_section(s, "Taskbar"))
		LOG_WARN("menu: could not launch Settings (Taskbar)");
		break;
	case ACT_SETTINGS:
		start_settings(s);
		break;
	case ACT_TERMINAL: {
		char *term = server_default_terminal(s);
		if (term)
			server_spawn_line(s, term, NULL);
		free(term);
		break;
	}
	case ACT_CLEAR_NOTIF:
		services_notifications_clear(s);
		server_notify_changed(s);
		break;
	case ACT_EDIT_TASKBAR:
		s->bar_edit = !s->bar_edit;
		ipc_broadcast_snapshot(s);
		server_notify_changed(s);
		break;
	case ACT_TRAY_ACTIVATE:
		if (pin_id[0]) {
			char cmd[sizeof(s->menu.arg) + 16];
			snprintf(cmd, sizeof(cmd), "activate %.255s", pin_id);
			if (!tray_cmd(s, cmd))
				LOG_DEBUG("menu: tray activate failed for %s", pin_id);
		}
		break;
	case ACT_TRAY_MENU:
		if (pin_id[0]) {
			char cmd[sizeof(s->menu.arg) + 24];
			snprintf(cmd, sizeof(cmd), "menu %.255s %d", pin_id, (int)menu_id);
			if (!tray_cmd(s, cmd))
				LOG_DEBUG("menu: tray item action failed for %s", pin_id);
		}
		break;
	default:
		break;
	}
}

static void menu_activate(struct polaris_server *s, int idx) {
	if (idx < 0 || idx >= s->menu.count)
		return;
	struct polaris_menu_item *it = &s->menu.items[idx];
	if (it->sep || it->header || !it->enabled)
		return;
	if (it->submenu) {
		if (s->menu.tray_mode)
			(void)menu_tray_enter(s, idx);
		return;
	}
	char arg[sizeof(s->menu.arg)];
	if (it->arg[0])
		snprintf(arg, sizeof(arg), "%s", it->arg);
	else
		memcpy(arg, s->menu.arg, sizeof(arg));
	menu_run(s, it->action, s->menu.target_id, arg, it->menu_id);
}

bool wm_menu_pointer_motion(struct polaris_server *s, double lx, double ly) {
	if (!s || !s->menu.open)
		return false;
	int idx = menu_item_at(s, lx, ly);
	if (idx != s->menu.hover) {
		s->menu.hover = idx;
		menu_draw(s);
	}
	return true;
}

bool wm_menu_pointer_button(struct polaris_server *s, double lx, double ly,
		uint32_t button, bool pressed) {
	struct polaris_menu *m = &s->menu;
	if (!s)
		return false;
	if (!pressed) {
		if (m->grab_release && m->grab_button == button) {
			m->grab_release = false;
			return true;
		}
		return false;
	}
	if (!m->open)
		return false;
	m->grab_release = true;
	m->grab_button = button;
	if (button == BTN_LEFT) {
		int idx = menu_item_at(s, lx, ly);
		if (idx >= 0)
			menu_activate(s, idx);
		else
			wm_menu_close(s);
	} else {
		wm_menu_close(s);
	}
	return true;
}

bool wm_menu_key(struct polaris_server *s, uint32_t sym) {
	if (!s || !s->menu.open)
		return false;
	struct polaris_menu *m = &s->menu;
	if (sym == XKB_KEY_Escape) {
		if (m->tray_mode && m->tray_depth > 0)
			(void)menu_tray_back(s);
		else
			wm_menu_close(s);
		return true;
	}
	if (sym == XKB_KEY_Right) {
		int i = m->hover;
		if (i >= 0 && i < m->count && m->items[i].submenu && m->tray_mode)
			(void)menu_tray_enter(s, i);
		return true;
	}
	if (sym == XKB_KEY_Left) {
		if (m->tray_mode && m->tray_depth > 0)
			(void)menu_tray_back(s);
		return true;
	}
	if (sym == XKB_KEY_Down || sym == XKB_KEY_Up) {
		int dir = sym == XKB_KEY_Down ? 1 : -1;
		int n = m->count;
		if (n <= 0)
			return true;
		int i = m->hover;
		for (int k = 0; k < n; k++) {
			i = (i + dir + n) % n;
			struct polaris_menu_item *it = &m->items[i];
			if (!it->sep && !it->header && it->enabled) {
				m->hover = i;
				menu_draw(s);
				break;
			}
		}
		return true;
	}
	if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
		int i = m->hover;
		if (i >= 0 && i < m->count)
			menu_activate(s, i);
		return true;
	}
	return false;
}
