#include "server.h"
#include "util.h"
#include "log.h"

#include <libinput.h>
#include <wlr/backend/libinput.h>
#include <wlr/interfaces/wlr_keyboard.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-names.h>

/* A Super (or Alt in nested mode) tap opens the launcher only when pressed and
 * released within this window. Holding the modifier does nothing on release,
 * so users can hold Super for a shortcut or while clicking without the launcher
 * popping up unexpectedly. */
#define POLARIS_MOD_TAP_MS 250

/* ------------------------------------------------------------------ modifier helpers */

bool server_mod_active(struct polaris_server *s, struct wlr_keyboard *kb) {
	if (!s || !kb || !kb->xkb_state)
		return false;
	const char *name = s->use_alt ? XKB_MOD_NAME_ALT : XKB_MOD_NAME_LOGO;
	return xkb_state_mod_name_is_active(kb->xkb_state, name, XKB_STATE_MODS_EFFECTIVE) > 0;
}

bool server_shift_active(struct wlr_keyboard *kb) {
	if (!kb || !kb->xkb_state)
		return false;
	return xkb_state_mod_name_is_active(kb->xkb_state, XKB_MOD_NAME_SHIFT,
		XKB_STATE_MODS_EFFECTIVE) > 0;
}

/* ------------------------------------------------------------------ consumed keys */

static bool consumed_remove(struct polaris_server *s, uint32_t keycode) {
	for (int i = 0; i < s->consumed_count; i++) {
		if (s->consumed_keys[i] == keycode) {
			s->consumed_keys[i] = s->consumed_keys[--s->consumed_count];
			return true;
		}
	}
	return false;
}

static void consumed_add(struct polaris_server *s, uint32_t keycode) {
	for (int i = 0; i < s->consumed_count; i++)
		if (s->consumed_keys[i] == keycode)
			return;
	if (s->consumed_count >= (int)(sizeof(s->consumed_keys) / sizeof(s->consumed_keys[0])))
		return;
	s->consumed_keys[s->consumed_count++] = keycode;
}

/* ------------------------------------------------------------------ cursor image */

static void cursor_surface_destroy(struct wl_listener *listener, void *data);

void server_cursor_reset(struct polaris_server *s) {
	if (!s || !s->cursor)
		return;
	if (s->cursor_surface_listener_set) {
		wl_list_remove(&s->cursor_surface_destroy.link);
		s->cursor_surface_listener_set = false;
	}
	s->client_cursor_active = false;
	s->client_cursor_surface = NULL;
	s->client_cursor_hotspot_x = s->client_cursor_hotspot_y = 0;
	s->cursor_edge_override = false;
	s->cursor_name[0] = 0;
	/* Drop a client cursor surface left behind by a closed app, then restore
	 * the compositor cursor (the cleared cache forces set_xcursor). */
	wlr_cursor_set_surface(s->cursor, NULL, 0, 0);
	server_cursor_update(s);
}

static void cursor_surface_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, cursor_surface_destroy);
	if (!s)
		return;
	if (s->cursor_surface_listener_set) {
		wl_list_remove(&s->cursor_surface_destroy.link);
		s->cursor_surface_listener_set = false;
	}
	s->client_cursor_active = false;
	s->client_cursor_surface = NULL;
	s->client_cursor_hotspot_x = s->client_cursor_hotspot_y = 0;
	s->cursor_edge_override = false;
	s->cursor_name[0] = 0;
	server_cursor_update(s);
}

static const char *cursor_name_for_edges(uint32_t e) {
	if ((e & WLR_EDGE_LEFT) && (e & WLR_EDGE_TOP))
		return "top_left_corner";
	if ((e & WLR_EDGE_RIGHT) && (e & WLR_EDGE_TOP))
		return "top_right_corner";
	if ((e & WLR_EDGE_LEFT) && (e & WLR_EDGE_BOTTOM))
		return "bottom_left_corner";
	if ((e & WLR_EDGE_RIGHT) && (e & WLR_EDGE_BOTTOM))
		return "bottom_right_corner";
	if (e & WLR_EDGE_LEFT)
		return "left_side";
	if (e & WLR_EDGE_RIGHT)
		return "right_side";
	if (e & WLR_EDGE_TOP)
		return "top_side";
	if (e & WLR_EDGE_BOTTOM)
		return "bottom_side";
	return "left_ptr";
}

/* Keep XCURSOR_THEME/XCURSOR_SIZE in the compositor environment so every
 * spawned app and the D-Bus activation environment use the same cursor. */
static void cursor_export_env(const char *theme, uint32_t size) {
	if (theme && theme[0])
		setenv("XCURSOR_THEME", theme, 1);
	char buf[16];
	snprintf(buf, sizeof(buf), "%u", size);
	setenv("XCURSOR_SIZE", buf, 1);
}

void server_cursor_reload(struct polaris_server *s) {
	if (!s || !s->cursor)
		return;
	const char *theme = s->config.cursor_theme[0] ? s->config.cursor_theme : NULL;
	uint32_t size = s->config.cursor_size > 0 ? (uint32_t)s->config.cursor_size : 24;
	if (s->cursor_mgr && s->cursor_size_applied == (int)size &&
	    strcmp(s->cursor_theme_applied, theme ? theme : "") == 0)
		return;
	struct wlr_xcursor_manager *mgr = wlr_xcursor_manager_create(theme, size);
	if (!mgr) {
		LOG_WARN("could not load cursor theme '%s'", theme ? theme : "default");
		return;
	}
	wlr_xcursor_manager_load(mgr, 1);
	struct wlr_xcursor_manager *old = s->cursor_mgr;
	s->cursor_mgr = mgr;
	s->cursor_name[0] = 0;
	if (!s->client_cursor_active) {
		wlr_cursor_set_surface(s->cursor, NULL, 0, 0);
		wlr_cursor_set_xcursor(s->cursor, mgr, "left_ptr");
	}
	if (old)
		wlr_xcursor_manager_destroy(old);
	snprintf(s->cursor_theme_applied, sizeof(s->cursor_theme_applied), "%s",
		theme ? theme : "");
	s->cursor_size_applied = (int)size;
	cursor_export_env(theme, size);
	LOG_INFO("cursor theme: %s @ %u", theme ? theme : "default", size);
}

void server_cursor_update(struct polaris_server *s) {
	if (!s || !s->cursor || !s->cursor_mgr)
		return;
	bool was_override = s->cursor_edge_override;
	if (session_lock_active(s)) {
		const char *lname = "left_ptr";
		s->cursor_edge_override = false;
		if (s->client_cursor_active)
			return;
		if (strcmp(s->cursor_name, lname) != 0) {
			snprintf(s->cursor_name, sizeof(s->cursor_name), "%s", lname);
			wlr_cursor_set_surface(s->cursor, NULL, 0, 0);
			wlr_cursor_set_xcursor(s->cursor, s->cursor_mgr, lname);
		}
		return;
	}
	const char *name = "left_ptr";
	bool edge_hover = false;
	if (pin_drag_dragging(s)) {
		name = "grabbing";
	} else if (s->cursor_mode == CUR_MOVE) {
		name = "grabbing";
	} else if (s->cursor_mode == CUR_RESIZE) {
		name = cursor_name_for_edges(s->grab_edges);
	} else if (s->cursor) {
		double lx = s->cursor->x, ly = s->cursor->y;
		uint32_t edges = 0;
		struct polaris_toplevel *t = wm_toplevel_frame_at(s, lx, ly, &edges);
		if (t && !t->is_bar && !t->is_launcher && !t->is_panel && !t->is_desktop) {
			if (edges) {
				name = cursor_name_for_edges(edges);
				edge_hover = true;
			} else if (t->title_offset > 0 && !t->fullscreen &&
					ly < t->frame_tree->node.y + t->title_offset)
				name = "default";
			else
				name = "left_ptr";
		}
	}
	/* A window border gets the compositor's resize cursor even when the app
	 * under the pointer has set its own cursor surface. */
	s->cursor_edge_override = edge_hover && s->cursor_mode == CUR_NORMAL;
	if (!s->cursor_edge_override && s->cursor_mode == CUR_NORMAL &&
			s->client_cursor_active) {
		if (was_override) {
			s->cursor_name[0] = 0;
			if (s->client_cursor_surface)
				wlr_cursor_set_surface(s->cursor, s->client_cursor_surface,
					s->client_cursor_hotspot_x, s->client_cursor_hotspot_y);
			else
				wlr_cursor_set_surface(s->cursor, NULL, 0, 0);
		}
		return; /* the focused client owns the cursor image */
	}
	if (strcmp(s->cursor_name, name) != 0) {
		snprintf(s->cursor_name, sizeof(s->cursor_name), "%s", name);
		wlr_cursor_set_surface(s->cursor, NULL, 0, 0);
		wlr_cursor_set_xcursor(s->cursor, s->cursor_mgr, name);
	}
}

/* ------------------------------------------------------------------ pointer motion */

static void process_cursor_motion(struct polaris_server *s, uint32_t time) {
	if (!s || !s->cursor || !s->seat)
		return;
	server_activity(s);
	if (session_lock_active(s)) {
		lock_pointer_motion(s, s->cursor->x, s->cursor->y, time);
		server_cursor_update(s);
		return;
	}
	if (s->cursor_mode == CUR_MOVE && s->grabbed) {
		struct polaris_toplevel *t = s->grabbed;
		int nx = (int)lround(s->cursor->x - s->grab_x);
		int ny = (int)lround(s->cursor->y - s->grab_y);
		wm_toplevel_move_to(t, nx, ny);
		return;
	}
	if (s->cursor_mode == CUR_RESIZE && s->grabbed) {
		struct polaris_toplevel *t = s->grabbed;
		double dx = s->cursor->x - s->grab_x;
		double dy = s->cursor->y - s->grab_y;
		int x = s->grab_geobox.x;
		int y = s->grab_geobox.y;
		int w = s->grab_geobox.width;
		int h = s->grab_geobox.height;
		if (s->grab_edges & WLR_EDGE_RIGHT)
			w = (int)lround(s->grab_geobox.width + dx);
		if (s->grab_edges & WLR_EDGE_BOTTOM)
			h = (int)lround(s->grab_geobox.height + dy);
		if (s->grab_edges & WLR_EDGE_LEFT) {
			int nx = (int)lround(s->grab_geobox.x + dx);
			w = s->grab_geobox.width - (nx - s->grab_geobox.x);
			x = nx;
		}
		if (s->grab_edges & WLR_EDGE_TOP) {
			int ny = (int)lround(s->grab_geobox.y + dy);
			h = s->grab_geobox.height - (ny - s->grab_geobox.y);
			y = ny;
		}
		int minw = 120, minh = 80, maxw = 0, maxh = 0;
		wm_toplevel_resize_limits(t, &minw, &minh, &maxw, &maxh);
		if (maxw > 0 && w > maxw) {
			if (s->grab_edges & WLR_EDGE_LEFT)
				x += w - maxw;
			w = maxw;
		}
		if (maxh > 0 && h > maxh) {
			if (s->grab_edges & WLR_EDGE_TOP)
				y += h - maxh;
			h = maxh;
		}
		if (w < minw) {
			if (s->grab_edges & WLR_EDGE_LEFT)
				x -= minw - w;
			w = minw;
		}
		if (h < minh) {
			if (s->grab_edges & WLR_EDGE_TOP)
				y -= minh - h;
			h = minh;
		}
		wm_toplevel_move_to(t, x, y);
		wm_toplevel_resize_to(t, w, h);
		return;
	}
	double lx = s->cursor->x;
	double ly = s->cursor->y;
	if (pin_drag_motion(s, lx, ly)) {
		wlr_seat_pointer_notify_clear_focus(s->seat);
		s->pointer_hover = NULL;
		server_cursor_update(s);
		return;
	}
	if (extras_overlay_active(s)) {
		extras_pointer_motion(s, lx, ly);
		wlr_seat_pointer_notify_clear_focus(s->seat);
		s->pointer_hover = NULL;
		server_cursor_update(s);
		return;
	}
	wm_bar_autohide_motion(s, lx, ly);
	if (confirm_pointer_motion(s, lx, ly)) {
		wlr_seat_pointer_notify_clear_focus(s->seat);
		s->pointer_hover = NULL;
		server_cursor_update(s);
		return;
	}
	if (screenshot_area_active(s)) {
		screenshot_area_motion(s, lx, ly);
		wlr_seat_pointer_notify_clear_focus(s->seat);
		s->pointer_hover = NULL;
		server_cursor_update(s);
		return;
	}
	if (wm_menu_is_open(s)) {
		wm_menu_pointer_motion(s, lx, ly);
		s->pointer_hover = NULL;
		server_cursor_update(s);
		return;
	}
	extras_hot_corner_motion(s, lx, ly);
	if (extras_overlay_active(s)) {
		extras_pointer_motion(s, lx, ly);
		wlr_seat_pointer_notify_clear_focus(s->seat);
		s->pointer_hover = NULL;
		server_cursor_update(s);
		return;
	}
	struct wlr_surface *surface = NULL;
	double sx = 0, sy = 0;
	struct polaris_toplevel *t = wm_toplevel_at(s, lx, ly, &surface, &sx, &sy);
	if (!t || !surface) {
		s->pointer_hover = NULL;
		wlr_seat_pointer_notify_clear_focus(s->seat);
		server_cursor_update(s);
		return;
	}
	/* Follow focus is entry-based: focus changes only when the pointer
	 * enters a different toplevel. A new popup that took focus therefore
	 * keeps it while the cursor moves inside the window it was already on;
	 * moving onto another window (or back onto the popup) switches focus. */
	bool entered = s->pointer_hover != t;
	s->pointer_hover = t;
	if (strcmp(s->config.focus_policy, "follow") == 0 && entered &&
			t != s->focused &&
			!t->is_bar && !t->is_launcher && !t->is_panel && !t->is_desktop &&
			!t->override_redirect && !s->launcher_open && !s->panel_open)
		wm_focus(s, t);
	wlr_seat_pointer_notify_enter(s->seat, surface, sx, sy);
	wlr_seat_pointer_notify_motion(s->seat, time, sx, sy);
	server_cursor_update(s);
}

static void cursor_motion(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, cursor_motion);
	struct wlr_pointer_motion_event *ev = data;
	if (!ev)
		return;
	wlr_cursor_move(s->cursor, &ev->pointer->base, ev->delta_x, ev->delta_y);
	process_cursor_motion(s, ev->time_msec);
}

static void cursor_motion_absolute(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, cursor_motion_absolute);
	struct wlr_pointer_motion_absolute_event *ev = data;
	if (!ev)
		return;
	wlr_cursor_warp_absolute(s->cursor, &ev->pointer->base, ev->x, ev->y);
	process_cursor_motion(s, ev->time_msec);
}

static void cursor_axis(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, cursor_axis);
	server_activity(s);
	struct wlr_pointer_axis_event *ev = data;
	if (!ev || !s->seat)
		return;
	if (session_lock_active(s)) {
		double ax = s->cursor ? s->cursor->x : 0;
		double ay = s->cursor ? s->cursor->y : 0;
		lock_pointer_axis(s, ax, ay, ev->time_msec, ev->orientation,
			ev->delta, ev->delta_discrete, ev->source, ev->relative_direction);
		return;
	}
	if (confirm_active(s))
		return;
	/* Scroll events are always forwarded to the focused client. Natural scroll
	 * for real mice/touchpads is applied per device in libinput (apply_pointer_dev);
	 * non-libinput pointers (virtual test devices) keep the old mouse flip. */
	double factor = s->config.scroll_factor;
	if (!(factor >= 0.25))
		factor = 0.25;
	if (factor > 2.0)
		factor = 2.0;
	double delta = ev->delta * factor;
	int32_t discrete = ev->delta_discrete;
	if (factor != 1.0)
		discrete = 0; /* fractional scaling cannot be expressed in steps */
	bool libinput = ev->pointer && wlr_input_device_is_libinput(&ev->pointer->base);
	if (!libinput && s->config.mouse_natural_scroll)
		delta = -delta;
	wlr_seat_pointer_notify_axis(s->seat, ev->time_msec, ev->orientation, delta,
		discrete, ev->source, ev->relative_direction);
}

static void cursor_frame(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, cursor_frame);
	if (s->seat)
		wlr_seat_pointer_notify_frame(s->seat);
}

/* ------------------------------------------------------------------ pointer buttons */

static bool titlebar_click(struct polaris_toplevel *t, double lx, double ly) {
	if (!t || t->title_offset <= 0 || !t->frame_tree)
		return false;
	double fx = t->frame_tree->node.x;
	double fy = t->frame_tree->node.y;
	int th = t->title_offset;
	/* Hit zones match the drawn titlebar width (buttons are the rightmost 3*th). */
	int tw = t->title_w > 0 ? t->title_w : t->last_pw;
	if (tw <= 0 || ly < fy || ly >= fy + th || lx < fx || lx >= fx + tw)
		return false;
	double bx = lx - fx;
	int order[3];
	int nbtn = titlebar_button_order(t->server ? &t->server->config : NULL, order);
	if (nbtn > 0 && bx >= tw - nbtn * th) {
		int slot = (int)((tw - bx) / th);
		if (slot < 0)
			slot = 0;
		if (slot >= nbtn)
			slot = nbtn - 1;
		int kind = order[nbtn - 1 - slot];
		if (kind == TITLEBAR_BTN_CLOSE)
			wm_toplevel_close(t);
		else if (kind == TITLEBAR_BTN_MAX)
			wm_toplevel_set_maximized(t, !t->maximized);
		else
			wm_toplevel_minimize(t, true);
		return true;
	}
	wm_begin_interactive(t, CUR_MOVE, 0);
	return true;
}

static void cursor_button(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, cursor_button);
	struct wlr_pointer_button_event *ev = data;
	if (!ev || !s->seat || !s->cursor)
		return;
	server_activity(s);
	double clx = s->cursor->x;
	double cly = s->cursor->y;
	if (session_lock_active(s)) {
		lock_pointer_button(s, clx, cly, ev->time_msec, ev->button,
			ev->state == WL_POINTER_BUTTON_STATE_PRESSED);
		return;
	}
	if (pin_drag_active(s)) {
		bool pressed = ev->state == WL_POINTER_BUTTON_STATE_PRESSED;
		if (ev->button == BTN_LEFT && !pressed) {
			if (pin_drag_release(s)) {
				server_cursor_update(s);
				return;
			}
			/* Plain click: drag state cleared, forward release to launcher. */
		} else if (pin_drag_dragging(s)) {
			return; /* consume other buttons while dragging to pin */
		}
	}
	if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED && !s->use_alt &&
			s->super_pressed)
		s->super_used = true; /* Super+click is not a Super tap */
	if (confirm_pointer_button(s, clx, cly, ev->button,
			ev->state == WL_POINTER_BUTTON_STATE_PRESSED))
		return;
	if (screenshot_area_active(s)) {
		screenshot_area_pointer_button(s, ev->button,
			ev->state == WL_POINTER_BUTTON_STATE_PRESSED);
		return;
	}
	if (extras_overlay_active(s)) {
		extras_pointer_button(s, clx, cly, ev->button,
			ev->state == WL_POINTER_BUTTON_STATE_PRESSED);
		return;
	}
	if (ev->state == WL_POINTER_BUTTON_STATE_PRESSED && ev->button == BTN_LEFT &&
			notifications_ui_click(s, clx, cly))
		return;
	if (wm_menu_is_open(s) || s->menu.grab_release) {
		bool pressed = ev->state == WL_POINTER_BUTTON_STATE_PRESSED;
		if (wm_menu_pointer_button(s, clx, cly, ev->button, pressed))
			return;
	}
	wlr_seat_pointer_notify_button(s->seat, ev->time_msec, ev->button, ev->state);
	if (ev->state == WL_POINTER_BUTTON_STATE_RELEASED) {
		if (s->cursor_mode != CUR_NORMAL && ev->button == s->grab_button)
			wm_end_interactive(s);
		return;
	}
	if (s->cursor_mode != CUR_NORMAL)
		return; /* already dragging/resizing */
	double lx = s->cursor->x;
	double ly = s->cursor->y;
	uint32_t hit_edges = 0;
	struct polaris_toplevel *t = wm_toplevel_frame_at(s, lx, ly, &hit_edges);
	/* Clicking outside the launcher dismisses it. */
	if (s->launcher_open && (!t || !t->is_launcher)) {
		server_close_launcher(s);
	}
	/* Clicking outside an open panel dismisses it. Clicks on the bar are left to the
	 * bar so its tray buttons can toggle panels without a close/reopen flicker. */
	if (s->panel_toplevel && s->panel_open && t != s->panel_toplevel && (!t || !t->is_bar)) {
		server_close_panel(s);
		if (t == s->panel_toplevel)
			t = NULL;
	}
	if (!t)
		return;
	if (t->is_bar)
		return; /* bar handles its own clicks */
	if (t->is_panel) {
		wm_focus(s, t);
		return;
	}
	if (t->is_desktop) {
		wm_focus(s, t);
		return;
	}
	if (t->is_launcher) {
		wm_focus(s, t);
		return;
	}
	/* Modifier + drag works on any normal window, including tiled/maximized ones:
	 * modifier+left moves, modifier+right resizes from the nearest corner. */
	struct wlr_keyboard *mod_kb = wlr_seat_get_keyboard(s->seat);
	bool mod_drag = mod_kb && server_mod_active(s, mod_kb);
	if (mod_drag && (ev->button == BTN_LEFT || ev->button == BTN_RIGHT)) {
		if (!s->use_alt && s->super_pressed)
			s->super_used = true;
		wm_focus(s, t);
		s->grab_button = ev->button;
		if (ev->button == BTN_LEFT) {
			wm_begin_interactive(t, CUR_MOVE, 0);
		} else {
			struct wlr_box b = wm_toplevel_box(t);
			uint32_t edges = 0;
			if (lx < b.x + b.width / 2.0)
				edges |= WLR_EDGE_LEFT;
			else
				edges |= WLR_EDGE_RIGHT;
			if (ly < b.y + b.height / 2.0)
				edges |= WLR_EDGE_TOP;
			else
				edges |= WLR_EDGE_BOTTOM;
			wm_begin_interactive(t, CUR_RESIZE, edges);
		}
		server_cursor_update(s);
		return;
	}
	wm_focus(s, t);
	if (ev->button == BTN_RIGHT && ev->state == WL_POINTER_BUTTON_STATE_PRESSED &&
			t->title_offset > 0 && !t->fullscreen && t->frame_tree) {
		double fx = t->frame_tree->node.x;
		double fy = t->frame_tree->node.y;
		int tw = t->title_w > 0 ? t->title_w : t->last_pw;
		if (lx >= fx && lx < fx + tw && ly >= fy && ly < fy + t->title_offset) {
			wm_menu_open_titlebar(s, t);
			return;
		}
	}
	if (ev->button != BTN_LEFT)
		return;
	if (hit_edges) {
		wm_begin_interactive(t, CUR_RESIZE, hit_edges);
		server_cursor_update(s);
		return;
	}
	if (t->title_offset > 0 && !t->fullscreen) {
		if (titlebar_click(t, lx, ly)) {
			server_cursor_update(s);
			return;
		}
	}
	server_cursor_update(s);
}

/* ------------------------------------------------------------------ seat requests */

static void seat_request_set_cursor(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, seat_request_set_cursor);
	struct wlr_seat_pointer_request_set_cursor_event *ev = data;
	if (!ev || !s->seat || !s->cursor)
		return;
	if (ev->seat_client != s->seat->pointer_state.focused_client)
		return;
	if (s->cursor_surface_listener_set) {
		wl_list_remove(&s->cursor_surface_destroy.link);
		s->cursor_surface_listener_set = false;
	}
	if (ev->surface) {
		/* Remember that the client owns the cursor; if it disappears (app
		 * closed/crashed) or focus moves away, restore the compositor cursor. */
		s->client_cursor_active = true;
		s->client_cursor_surface = ev->surface;
		s->client_cursor_hotspot_x = ev->hotspot_x;
		s->client_cursor_hotspot_y = ev->hotspot_y;
		s->cursor_surface_destroy.notify = cursor_surface_destroy;
		wl_signal_add(&ev->surface->events.destroy, &s->cursor_surface_destroy);
		s->cursor_surface_listener_set = true;
		if (s->cursor_mode == CUR_NORMAL && s->cursor_edge_override)
			return; /* keep the resize cursor until the pointer leaves the edge */
		s->cursor_name[0] = 0;
		wlr_cursor_set_surface(s->cursor, ev->surface, ev->hotspot_x, ev->hotspot_y);
	} else {
		s->client_cursor_active = false;
		s->client_cursor_surface = NULL;
		s->client_cursor_hotspot_x = s->client_cursor_hotspot_y = 0;
		if (s->cursor_mode == CUR_NORMAL && s->cursor_edge_override)
			return;
		s->cursor_name[0] = 0;
		wlr_cursor_set_surface(s->cursor, NULL, 0, 0);
		server_cursor_update(s);
	}
}

static void seat_request_set_selection(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, seat_request_set_selection);
	struct wlr_seat_request_set_selection_event *ev = data;
	if (ev && s->seat)
		wlr_seat_set_selection(s->seat, ev->source, ev->serial);
}

/* Fires after any selection change, including Xwayland's direct
 * wlr_seat_set_selection() calls that bypass request_set_selection. */
static void seat_set_selection(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, seat_set_selection);
	if (s->seat)
		services_clipboard_selection(s, s->seat->selection_source);
}

static void seat_request_set_primary_selection(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, seat_request_set_primary_selection);
	struct wlr_seat_request_set_primary_selection_event *ev = data;
	if (ev && s->seat)
		wlr_seat_set_primary_selection(s->seat, ev->source, ev->serial);
}

/* ------------------------------------------------------------------ keyboard */

static void keyboard_modifiers(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_keyboard *pk = wl_container_of(listener, pk, modifiers);
	struct polaris_server *s = pk->server;
	if (!s || !s->running || s->terminating || !s->seat || !pk->wlr_keyboard)
		return;
	wlr_seat_set_keyboard(s->seat, pk->wlr_keyboard);
	wlr_seat_keyboard_notify_modifiers(s->seat, &pk->wlr_keyboard->modifiers);
}


/* Opens (or focuses) the clipboard history panel. Shared by the keybind, the
 * `clipboard-show` IPC command used by the opt-in Quick Settings button and the
 * `clipboard-toggle` command used by the bar button. The clipboard is docked
 * through the same panel slot as Quick Settings, so it sits anchored above the
 * bar in the overlay layer, closes on outside click/Escape and returns focus.
 */
bool server_clipboard_open(struct polaris_server *s) {
	if (!s)
		return false;
	bool clip_mode = strcmp(s->panel_mode, "clipboard") == 0;
	if (clip_mode && s->panel_open) {
		struct polaris_toplevel *t = s->panel_toplevel;
		if (t && t->mapped) {
			wm_focus(s, t);
			return true;
		}
		/* A previous launch may still be starting up; do not stack copies. */
		if (s->clip_pid > 0 && kill(s->clip_pid, 0) == 0)
			return true;
	}
	/* Opening clipboard replaces any other open panel. */
	if (s->panel_open || s->panel_toplevel)
		server_close_panel(s);
	/* A stale/closing clip process must not block a fresh open. */
	if (s->clip_pid > 0) {
		if (kill(s->clip_pid, 0) == 0)
			kill(s->clip_pid, SIGTERM);
		s->clip_pid = 0;
	}
	if (!s->clip_path || access(s->clip_path, X_OK) != 0) {
		LOG_WARN("clipboard binary not available at %s",
			s->clip_path ? s->clip_path : "?");
		return false;
	}
	snprintf(s->panel_mode, sizeof(s->panel_mode), "clipboard");
	s->panel_open = true;
	s->panel_toplevel = NULL;
	s->panel_prev_focus = NULL;
	char *argv[] = { s->clip_path, NULL };
	if (!server_spawn_argv(s, argv, &s->clip_pid)) {
		s->panel_open = false;
		LOG_WARN("clipboard: failed to start polaris-clip");
		server_notify_changed(s);
		return false;
	}
	server_notify_changed(s);
	return true;
}

bool server_clipboard_toggle(struct polaris_server *s) {
	if (!s)
		return false;
	if (s->panel_open && strcmp(s->panel_mode, "clipboard") == 0) {
		server_close_panel(s);
		return true;
	}
	return server_clipboard_open(s);
}

/* ---------------------------------------------------------- configurable keybinds */

enum bind_action {
	BA_TERMINAL, BA_LAUNCHER, BA_CLOSE, BA_TILING, BA_FULLSCREEN, BA_RELOAD, BA_QUIT,
	BA_LOCK, BA_SCREENSHOT, BA_SCREENSHOT_AREA, BA_CLIPBOARD, BA_KEYBOARD_LAYOUT,
	BA_OVERVIEW, BA_SNAP_PICKER, BA_FOCUS_LEFT, BA_FOCUS_RIGHT, BA_FOCUS_UP,
	BA_FOCUS_DOWN, BA_SWAP_LEFT, BA_SWAP_RIGHT, BA_SWAP_UP, BA_SWAP_DOWN,
	BA_SWITCH_WINDOWS, BA_SAME_APP, BA_TASKBAR_1, BA_TASKBAR_9 = BA_TASKBAR_1 + 8,
	BA_COUNT
};

static const char *const bind_action_names[BA_COUNT] = {
	"terminal", "launcher", "close", "tiling", "fullscreen", "reload", "quit",
	"lock", "screenshot", "screenshot-area", "clipboard", "keyboard-layout",
	"overview", "snap-picker", "focus-left", "focus-right", "focus-up",
	"focus-down", "swap-left", "swap-right", "swap-up", "swap-down",
	"switch-windows", "same-app",
	"taskbar-1", "taskbar-2", "taskbar-3", "taskbar-4", "taskbar-5",
	"taskbar-6", "taskbar-7", "taskbar-8", "taskbar-9"
};
static const char *const bind_action_defaults[BA_COUNT] = {
	"Return", "d", "q", "t", "f", "Shift+r", "Shift+e", "Shift+l", "Print", "Shift+Print", "v", "space",
	"Super+Tab", "p", "Super+Alt+Left", "Super+Alt+Right", "Super+Alt+Up",
	"Super+Alt+Down", "Shift+Left", "Shift+Right", "Shift+Up", "Shift+Down",
	"Alt+Tab", "Super+grave",
	"Super+Ctrl+1", "Super+Ctrl+2", "Super+Ctrl+3", "Super+Ctrl+4", "Super+Ctrl+5",
	"Super+Ctrl+6", "Super+Ctrl+7", "Super+Ctrl+8", "Super+Ctrl+9"
};

/* Modifier bits used by keybind specs. "Implicit" specs without Ctrl/Alt/Super
 * (and non-Print keys) require the primary modifier: Super normally, Alt in
 * nested / modifier = alt runs. Explicit chords are matched absolutely. */
enum {
	BM_SHIFT = 1u << 0,
	BM_CTRL = 1u << 1,
	BM_ALT = 1u << 2,
	BM_SUPER = 1u << 3,
};

static bool bind_parse_spec(const char *spec, bool use_alt, uint32_t *mods,
		xkb_keysym_t *sym) {
	if (!spec || !*spec || !mods || !sym)
		return false;
	uint32_t m = 0;
	const char *p = spec;
	for (;;) {
		const char *plus = strchr(p, '+');
		if (!plus || plus == p)
			break;
		size_t n = (size_t)(plus - p);
		uint32_t bit = 0;
		if (n == 5 && strncasecmp(p, "Shift", n) == 0)
			bit = BM_SHIFT;
		else if ((n == 4 && strncasecmp(p, "Ctrl", n) == 0) ||
				(n == 7 && strncasecmp(p, "Control", n) == 0))
			bit = BM_CTRL;
		else if (n == 3 && strncasecmp(p, "Alt", n) == 0)
			bit = BM_ALT;
		else if ((n == 5 && strncasecmp(p, "Super", n) == 0) ||
				(n == 4 && strncasecmp(p, "Logo", n) == 0) ||
				(n == 3 && strncasecmp(p, "Win", n) == 0) ||
				(n == 4 && strncasecmp(p, "Meta", n) == 0))
			bit = BM_SUPER;
		else
			break;
		m |= bit;
		p = plus + 1;
	}
	if (!*p)
		return false;
	xkb_keysym_t ks = xkb_keysym_from_name(p, XKB_KEYSYM_NO_FLAGS);
	if (ks == XKB_KEY_NoSymbol)
		return false;
	/* PrintScreen bindings are global; implicit specs take the primary modifier
	 * unless Ctrl/Alt/Super was written explicitly. */
	bool is_print = ks == XKB_KEY_Print || ks == XKB_KEY_Sys_Req;
	if (!is_print && (m & ~BM_SHIFT) == 0)
		m |= use_alt ? BM_ALT : BM_SUPER;
	*mods = m;
	*sym = ks;
	return true;
}

static bool bind_mod_active(struct wlr_keyboard *kb, const char *name) {
	return kb && kb->xkb_state &&
		xkb_state_mod_name_is_active(kb->xkb_state, name,
			XKB_STATE_MODS_EFFECTIVE) > 0;
}

static uint32_t bind_active_mods(struct wlr_keyboard *kb) {
	uint32_t m = 0;
	if (server_shift_active(kb))
		m |= BM_SHIFT;
	if (bind_mod_active(kb, XKB_MOD_NAME_CTRL))
		m |= BM_CTRL;
	if (bind_mod_active(kb, XKB_MOD_NAME_ALT))
		m |= BM_ALT;
	if (bind_mod_active(kb, XKB_MOD_NAME_LOGO))
		m |= BM_SUPER;
	return m;
}

/* Actions whose Shift variant reverses the cycle. */
static bool bind_action_reverses(int act) {
	return act == BA_SWITCH_WINDOWS || act == BA_SAME_APP;
}

/* Find one action's override in the compact "action=key;..." config string
 * without allocating on the key path. */
static bool bind_config_lookup(const char *cfg, const char *action,
		char *out, size_t cap) {
	if (!cfg || !*cfg || !out || cap == 0)
		return false;
	size_t alen = strlen(action);
	const char *p = cfg;
	while (*p) {
		const char *end = strchr(p, ';');
		if (!end)
			end = p + strlen(p);
		const char *eq = memchr(p, '=', (size_t)(end - p));
		if (eq) {
			const char *ns = p, *ne = eq;
			while (ns < ne && (*ns == ' ' || *ns == '\t')) ns++;
			while (ne > ns && (ne[-1] == ' ' || ne[-1] == '\t')) ne--;
			if ((size_t)(ne - ns) == alen && memcmp(ns, action, alen) == 0) {
				const char *vs = eq + 1, *ve = end;
				while (vs < ve && (*vs == ' ' || *vs == '\t')) vs++;
				while (ve > vs && (ve[-1] == ' ' || ve[-1] == '\t')) ve--;
				size_t vlen = (size_t)(ve - vs);
				if (vlen > 0) {
					if (vlen >= cap)
						vlen = cap - 1;
					memcpy(out, vs, vlen);
					out[vlen] = 0;
					return true;
				}
			}
		}
		p = *end ? end + 1 : end;
	}
	return false;
}

static int match_binding(struct polaris_server *s, struct wlr_keyboard *kb,
		xkb_keysym_t sym) {
	if (!s || !kb)
		return -1;
	uint32_t have = bind_active_mods(kb);
	for (int i = 0; i < BA_COUNT; i++) {
		char override[64];
		const char *spec = bind_action_defaults[i];
		if (bind_config_lookup(s->config.keybinds, bind_action_names[i],
				override, sizeof(override)))
			spec = override;
		uint32_t bmods = 0;
		xkb_keysym_t bsym = XKB_KEY_NoSymbol;
		if (!bind_parse_spec(spec, s->use_alt, &bmods, &bsym))
			bind_parse_spec(bind_action_defaults[i], s->use_alt, &bmods, &bsym);
		if (bsym != sym)
			continue;
		uint32_t cmp = have;
		/* Shift+Tab arrives as ISO_Left_Tab; the caller retries with the
		 * unshifted keysym. Let cycling actions accept an extra Shift. */
		if (bind_action_reverses(i) && (have & BM_SHIFT) && !(bmods & BM_SHIFT))
			cmp &= ~BM_SHIFT;
		if (bmods == cmp)
			return i;
	}
	return -1;
}

/* Directional actions follow Hyprland in a tiled workspace (focus/swap the
 * nearest tile); in floating/untiled workspaces they keep the older
 * snap/maximize/minimize bindings so existing habits keep working. */
static void run_direction_binding(struct polaris_server *s, int dir, bool swap) {
	struct polaris_toplevel *f = s->focused;
	if (!f)
		return;
	struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
	bool tiled = ws->tiling && f->tiled && !f->floating &&
		f->workspace == s->current_workspace;
	if (tiled) {
		if (swap)
			wm_tiling_swap_dir(s, dir);
		else
			wm_tiling_focus_dir(s, dir);
		return;
	}
	if (swap) {
		switch (dir) {
		case POLARIS_DIR_LEFT: wm_toplevel_snap(f, SNAP_LEFT); break;
		case POLARIS_DIR_RIGHT: wm_toplevel_snap(f, SNAP_RIGHT); break;
		case POLARIS_DIR_UP: wm_toplevel_snap(f, SNAP_TOP); break;
		case POLARIS_DIR_DOWN: wm_toplevel_snap(f, SNAP_BOTTOM); break;
		}
		return;
	}
	switch (dir) {
	case POLARIS_DIR_LEFT: wm_toplevel_snap(f, SNAP_LEFT); break;
	case POLARIS_DIR_RIGHT: wm_toplevel_snap(f, SNAP_RIGHT); break;
	case POLARIS_DIR_UP:
		if (f->maximized)
			wm_toplevel_set_maximized(f, false);
		else
			wm_toplevel_set_maximized(f, true);
		break;
	case POLARIS_DIR_DOWN:
		if (f->maximized || f->snap_zone)
			wm_toplevel_restore(f);
		else
			wm_toplevel_minimize(f, true);
		break;
	}
}

static bool run_binding(struct polaris_server *s, int act, bool reverse) {
	struct polaris_toplevel *f = s->focused;
	switch (act) {
	case BA_TERMINAL: {
		char *term = server_default_terminal(s);
		if (term && *term)
			server_spawn_line(s, term, NULL);
		free(term);
		return true;
	}
	case BA_LAUNCHER:
		server_toggle_launcher(s, false);
		return true;
	case BA_CLOSE:
		if (f)
			wm_toplevel_close(f);
		return true;
	case BA_TILING:
		wm_toggle_tiling(s);
		return true;
	case BA_FULLSCREEN:
		if (f)
			wm_toplevel_set_fullscreen(f, !f->fullscreen);
		return true;
	case BA_RELOAD:
		server_reload(s);
		return true;
	case BA_QUIT:
		server_request_quit(s);
		return true;
	case BA_LOCK:
		if (!session_lock_request(s))
			LOG_WARN("lock: request failed");
		return true;
	case BA_SCREENSHOT: {
		char err[128] = "";
		if (!ipc_screenshot_default(s, err, sizeof(err)))
			LOG_WARN("screenshot: %s", err[0] ? err : "failed");
		return true;
	}
	case BA_SCREENSHOT_AREA: {
		char err[128] = "";
		if (!screenshot_area_begin(s, NULL, err, sizeof(err)))
			LOG_WARN("screenshot-area: %s", err[0] ? err : "failed");
		return true;
	}
	case BA_CLIPBOARD:
		server_clipboard_open(s);
		return true;
	case BA_KEYBOARD_LAYOUT:
		server_keyboard_layout_next(s);
		return true;
	case BA_OVERVIEW:
		if (s->extras.active && s->extras.mode == EXTRAS_MODE_OVERVIEW)
			extras_close(s);
		else
			extras_open_overview(s);
		return true;
	case BA_SNAP_PICKER:
		if (s->extras.active && s->extras.mode == EXTRAS_MODE_SNAP)
			extras_close(s);
		else
			extras_open_snap_picker(s);
		return true;
	case BA_FOCUS_LEFT:
		run_direction_binding(s, POLARIS_DIR_LEFT, false);
		return true;
	case BA_FOCUS_RIGHT:
		run_direction_binding(s, POLARIS_DIR_RIGHT, false);
		return true;
	case BA_FOCUS_UP:
		run_direction_binding(s, POLARIS_DIR_UP, false);
		return true;
	case BA_FOCUS_DOWN:
		run_direction_binding(s, POLARIS_DIR_DOWN, false);
		return true;
	case BA_SWAP_LEFT:
		run_direction_binding(s, POLARIS_DIR_LEFT, true);
		return true;
	case BA_SWAP_RIGHT:
		run_direction_binding(s, POLARIS_DIR_RIGHT, true);
		return true;
	case BA_SWAP_UP:
		run_direction_binding(s, POLARIS_DIR_UP, true);
		return true;
	case BA_SWAP_DOWN:
		run_direction_binding(s, POLARIS_DIR_DOWN, true);
		return true;
	case BA_SWITCH_WINDOWS:
		if (s->config.alt_tab_previews)
			extras_open_alt_tab(s, reverse);
		else
			wm_focus_next(s, reverse);
		return true;
	case BA_SAME_APP:
		wm_focus_next_app(s, reverse);
		return true;
	default:
		if (act >= BA_TASKBAR_1 && act <= BA_TASKBAR_9) {
			wm_taskbar_activate(s, act - BA_TASKBAR_1);
			return true;
		}
		return false;
	}
}

static bool handle_binding(struct polaris_server *s, struct wlr_keyboard *kb, xkb_keysym_t sym,
		xkb_keysym_t base_sym, bool *matched) {
	bool shift = server_shift_active(kb);
	struct polaris_toplevel *f = s->focused;
	if (matched)
		*matched = false;
	int act = match_binding(s, kb, sym);
	if (act < 0 && base_sym != sym)
		act = match_binding(s, kb, base_sym);
	if (act >= 0) {
		if (matched)
			*matched = true;
		return run_binding(s, act, shift);
	}
	/* Workspace digits: primary modifier (Super normally) with optional Shift,
	 * and no Ctrl/Alt so explicit chords never fall through here. */
	uint32_t have = bind_active_mods(kb);
	uint32_t primary = s->use_alt ? BM_ALT : BM_SUPER;
	if ((have & primary) && (have & ~(primary | BM_SHIFT)) == 0) {
		if (base_sym >= XKB_KEY_1 && base_sym <= XKB_KEY_9) {
			int ws = (int)(base_sym - XKB_KEY_1);
			if (shift) {
				if (f)
					wm_toplevel_move_to_workspace(f, ws);
			} else {
				wm_workspace_switch(s, ws);
			}
			return true;
		}
		if (sym >= XKB_KEY_KP_1 && sym <= XKB_KEY_KP_9) {
			int ws = (int)(sym - XKB_KEY_KP_1);
			if (shift) {
				if (f)
					wm_toplevel_move_to_workspace(f, ws);
			} else {
				wm_workspace_switch(s, ws);
			}
			return true;
		}
	}
	return false;
}

static int64_t keyboard_mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void keyboard_repeat_stop(struct polaris_keyboard *pk) {
	if (!pk)
		return;
	if (pk->repeat_timer)
		wl_event_source_timer_update(pk->repeat_timer, 0);
	pk->repeat_keycode = 0;
}

void server_keyboards_repeat_stop(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_keyboard *pk;
	wl_list_for_each(pk, &s->keyboards, link)
		keyboard_repeat_stop(pk);
}

static int keyboard_repeat_cb(void *data) {
	struct polaris_keyboard *pk = data;
	if (!pk || !pk->server || !pk->server->running || !pk->wlr_keyboard ||
			!pk->repeat_keycode)
		return 0;
	struct wlr_keyboard_key_event ev = {
		.time_msec = (uint32_t)keyboard_mono_ms(),
		.keycode = pk->repeat_keycode - 8,
		.update_state = false,
		.state = WL_KEYBOARD_KEY_STATE_PRESSED,
	};
	if (pk->repeat_timer && pk->repeat_interval_ms > 0)
		wl_event_source_timer_update(pk->repeat_timer,
			(int)pk->repeat_interval_ms);
	pk->repeat_injected = true;
	if (pk->key.notify)
		pk->key.notify(&pk->key, &ev);
	pk->repeat_injected = false;
	return 0;
}

/* Arm key repeat only for presses actually delivered to a Wayland client.
 * Consumed compositor shortcuts must never repeat into the window that gains
 * focus after the shortcut (e.g. closing an app with Super+Q or switching
 * workspace with Super+1). */
static void keyboard_forward_key(struct polaris_keyboard *pk,
		struct polaris_server *s, struct wlr_keyboard_key_event *ev) {
	if (!pk || !s || !ev)
		return;
	if (ev->state == WL_KEYBOARD_KEY_STATE_PRESSED && !pk->repeat_injected) {
		struct wlr_keyboard *kb = pk->wlr_keyboard;
		xkb_keycode_t rkc = ev->keycode + 8;
		int rate = kb ? kb->repeat_info.rate : 0;
		int delay = kb ? kb->repeat_info.delay : 0;
		bool repeats = kb && kb->keymap &&
			xkb_keymap_key_repeats(kb->keymap, rkc);
		if (repeats && rate > 0) {
			int interval = 1000 / rate;
			if (interval < 1)
				interval = 1;
			pk->repeat_keycode = (uint32_t)rkc;
			pk->repeat_interval_ms = (uint32_t)interval;
			if (!pk->repeat_timer && s->loop)
				pk->repeat_timer = wl_event_loop_add_timer(s->loop,
					keyboard_repeat_cb, pk);
			if (pk->repeat_timer) {
				if (delay < 100)
					delay = 100;
				wl_event_source_timer_update(pk->repeat_timer, delay);
			}
		} else {
			keyboard_repeat_stop(pk);
		}
	}
	wlr_seat_keyboard_notify_key(s->seat, ev->time_msec, ev->keycode, ev->state);
}

static void keyboard_key(struct wl_listener *listener, void *data) {
	struct polaris_keyboard *pk = wl_container_of(listener, pk, key);
	struct polaris_server *s = pk->server;
	struct wlr_keyboard_key_event *ev = data;
	struct wlr_keyboard *kb = pk->wlr_keyboard;
	/* wlr_keyboard_finish() injects release events for held keys during backend
	 * teardown. After shutdown has begun those events must never reach the seat
	 * or its (possibly already destroyed) client grabs. */
	if (!ev || !kb || !kb->xkb_state || !s || !s->seat ||
			!s->running || s->terminating)
		return;
	server_activity(s);
	wlr_seat_set_keyboard(s->seat, kb);
	/* Release always stops a repeat, before any shortcut consumes it. Any new
	 * press also clears a previous repeat; presses arm repeat only in
	 * keyboard_forward_key when actually delivered to a client. */
	if (ev->state == WL_KEYBOARD_KEY_STATE_RELEASED) {
		if (pk->repeat_keycode == ev->keycode + 8)
			keyboard_repeat_stop(pk);
	} else if (!pk->repeat_injected) {
		keyboard_repeat_stop(pk);
	}
	xkb_keycode_t kc = ev->keycode + 8;
	const xkb_keysym_t *syms = NULL;
	int nsyms = xkb_state_key_get_syms(kb->xkb_state, kc, &syms);
	xkb_keysym_t sym = (nsyms > 0 && syms) ? syms[0] : XKB_KEY_NoSymbol;
	/* Unshifted sym of the same key: Shift+2 yields '@', Shift+r yields 'R'. */
	xkb_keysym_t base_sym = sym;
	if (kb->keymap && sym != XKB_KEY_NoSymbol) {
		xkb_layout_index_t layout = xkb_state_key_get_layout(kb->xkb_state, kc);
		const xkb_keysym_t *bsyms = NULL;
		int nb = xkb_keymap_key_get_syms_by_level(kb->keymap, kc, layout, 0, &bsyms);
		if (nb > 0 && bsyms)
			base_sym = bsyms[0];
	}
	bool pressed = ev->state == WL_KEYBOARD_KEY_STATE_PRESSED;

	/* Auto-repeat belongs to the focused client only: never re-trigger
	 * compositor shortcuts, menus or overlays from a synthetic repeat. While
	 * locked the only client that can hold focus is the lock surface, and the
	 * repeat timer is stopped on engage/unlock so a key held from before the
	 * lock can never start typing into the password prompt. */
	if (pk->repeat_injected) {
		if (!session_lock_active(s) ||
				(s->seat->keyboard_state.focused_surface &&
				 lock_owns_surface(s, s->seat->keyboard_state.focused_surface)))
			wlr_seat_keyboard_notify_key(s->seat, ev->time_msec, ev->keycode, ev->state);
		return;
	}

	if (session_lock_active(s)) {
		/* Volume and brightness media keys stay live while locked: the
		 * compositor handles them itself (no shell or locker commands),
		 * and consuming them keeps them out of the password prompt. */
		if (pressed && osd_handle_media_key(s, (uint32_t)sym)) {
			consumed_add(s, ev->keycode);
			return;
		}
		if (!pressed && consumed_remove(s, ev->keycode))
			return;
		keyboard_forward_key(pk, s, ev);
		return;
	}

	if (!pressed) {
		if (consumed_remove(s, ev->keycode))
			return;
	}

	if (confirm_handle_key(s, (uint32_t)sym, pressed)) {
		if (pressed)
			consumed_add(s, ev->keycode);
		return;
	}
	if (screenshot_area_active(s)) {
		if (pressed) {
			if (sym == XKB_KEY_Escape)
				screenshot_area_cancel(s);
			consumed_add(s, ev->keycode);
		}
		return;
	}

	if (wm_menu_is_open(s)) {
		if (pressed) {
			wm_menu_key(s, (uint32_t)sym);
			consumed_add(s, ev->keycode);
		}
		return;
	}

	if (extras_overlay_active(s)) {
		if (extras_handle_key(s, (uint32_t)sym, pressed) && pressed)
			consumed_add(s, ev->keycode);
		return;
	}
	if (pressed && osd_handle_media_key(s, (uint32_t)sym)) {
		consumed_add(s, ev->keycode);
		return;
	}

	bool is_mod = false;
	if (!s->use_alt)
		is_mod = (sym == XKB_KEY_Super_L || sym == XKB_KEY_Super_R);
	else
		is_mod = (sym == XKB_KEY_Alt_L || sym == XKB_KEY_Alt_R);
	if (is_mod) {
		if (pressed) {
			s->super_pressed = true;
			s->super_used = false;
			s->super_combo = false;
			s->super_time = ev->time_msec;
		} else if (s->super_pressed) {
			s->super_pressed = false;
			uint32_t elapsed = ev->time_msec >= s->super_time
				? ev->time_msec - s->super_time : 0;
			if (!s->super_used && !s->super_combo &&
					ev->time_msec >= s->super_time &&
					elapsed <= POLARIS_MOD_TAP_MS)
				server_toggle_launcher(s, true);
			s->super_used = false;
			s->super_combo = false;
		}
		return;
	}

	if (pressed) {
		bool handled = false;
		if (server_mod_active(s, kb))
			s->super_combo = true;
		handled = handle_binding(s, kb, sym, base_sym, NULL);
		if (!handled && sym == XKB_KEY_Escape && s->focused && s->focused->is_panel) {
			server_close_panel(s);
			handled = true;
		}
		if (handled) {
			s->super_used = true;
			consumed_add(s, ev->keycode);
			return;
		}
	}
	keyboard_forward_key(pk, s, ev);
}

static void keyboard_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_keyboard *pk = wl_container_of(listener, pk, destroy);
	struct polaris_server *s = pk->server;
	bool was_active = s->seat && wlr_seat_get_keyboard(s->seat) == pk->wlr_keyboard;
	if (pk->repeat_timer) {
		wl_event_source_remove(pk->repeat_timer);
		pk->repeat_timer = NULL;
	}
	wl_list_remove(&pk->modifiers.link);
	wl_list_remove(&pk->key.link);
	wl_list_remove(&pk->destroy.link);
	wl_list_remove(&pk->link);
	if (s->seat && was_active) {
		struct wlr_keyboard *next = NULL;
		if (!wl_list_empty(&s->keyboards)) {
			struct polaris_keyboard *first = wl_container_of(s->keyboards.next, first, link);
			next = first->wlr_keyboard;
		}
		wlr_seat_set_keyboard(s->seat, next);
	}
	free(pk);
}

void server_input_finish_test_keyboard(struct polaris_server *s) {
	if (!s || !s->test_keyboard)
		return;
	/* Simulates a physical keyboard being finished by backend teardown after
	 * clients and the seat are gone. With the guard/detach fix nothing reaches
	 * the seat; without it keyboard_key() dereferences dead seat state. */
	wlr_keyboard_finish(s->test_keyboard);
	free(s->test_keyboard);
	s->test_keyboard = NULL;
}

static void test_keyboard_display_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, test_display_destroy);
	server_input_finish_test_keyboard(s);
}

/* Detach and free every keyboard wrapper before clients, seat and backend are
 * torn down. wlroots injects release events from wlr_keyboard_finish() while
 * the backend is destroyed; our listeners must be gone by then. */
void server_input_detach_keyboards(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_keyboard *pk, *tmp;
	wl_list_for_each_safe(pk, tmp, &s->keyboards, link) {
		if (pk->repeat_timer) {
			wl_event_source_remove(pk->repeat_timer);
			pk->repeat_timer = NULL;
		}
		wl_list_remove(&pk->modifiers.link);
		wl_list_remove(&pk->key.link);
		wl_list_remove(&pk->destroy.link);
		wl_list_remove(&pk->link);
		free(pk);
	}
	wl_list_init(&s->keyboards);
}

/* ---------------------------------------------------------------- layouts */

static int kb_layout_count(struct polaris_server *s) {
	int n = s ? pconfig_layout_count(s->config.keyboard_layout) : 0;
	return n > 0 ? n : 1;
}

static int kb_layout_clamped(struct polaris_server *s) {
	int n = kb_layout_count(s);
	if (!s || s->keyboard_layout_index < 0 || s->keyboard_layout_index >= n)
		return 0;
	return s->keyboard_layout_index;
}

int server_keyboard_layout_count(struct polaris_server *s) {
	return kb_layout_count(s);
}

int server_keyboard_layout_current(struct polaris_server *s) {
	return kb_layout_clamped(s);
}

bool server_keyboard_layout_name(struct polaris_server *s, int index, char *out, size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	if (!s)
		return false;
	if (index < 0 || index >= kb_layout_count(s))
		return false;
	if (!pconfig_layout_at(s->config.keyboard_layout, index, out, cap))
		snprintf(out, cap, "us");
	return true;
}

static void setup_keymap(struct polaris_server *s, struct wlr_keyboard *kb) {
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	if (!ctx) {
		LOG_ERR("failed to create xkb context");
		return;
	}
	char layout[PCONFIG_LAYOUT_LEN];
	if (!server_keyboard_layout_name(s, kb_layout_clamped(s), layout, sizeof(layout)))
		snprintf(layout, sizeof(layout), "us");
	struct xkb_keymap *km = xkb_keymap_new_from_names(ctx, &(struct xkb_rule_names){
		.rules = NULL, .model = NULL, .layout = layout, .variant = NULL, .options = NULL,
	}, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (!km) {
		LOG_WARN("keyboard layout '%s' invalid, using 'us'", layout);
		km = xkb_keymap_new_from_names(ctx, &(struct xkb_rule_names){
			.rules = NULL, .model = NULL, .layout = "us", .variant = NULL, .options = NULL,
		}, XKB_KEYMAP_COMPILE_NO_FLAGS);
	}
	if (km)
		wlr_keyboard_set_keymap(kb, km);
	if (km)
		xkb_keymap_unref(km);
	xkb_context_unref(ctx);
	int rate = s->config.keyboard_repeat_rate;
	int delay = s->config.keyboard_repeat_delay;
	if (rate < 1)
		rate = 25;
	if (delay < 100)
		delay = 600;
	wlr_keyboard_set_repeat_info(kb, rate, delay);
}

void server_apply_keyboard_config(struct polaris_server *s) {
	if (!s)
		return;
	int n = kb_layout_count(s);
	if (s->keyboard_layout_index < 0 || s->keyboard_layout_index >= n)
		s->keyboard_layout_index = n > 0 ? n - 1 : 0;
	if (s->keyboard_layout_index < 0)
		s->keyboard_layout_index = 0;
	struct polaris_keyboard *pk;
	wl_list_for_each(pk, &s->keyboards, link) {
		if (!pk->wlr_keyboard)
			continue;
		setup_keymap(s, pk->wlr_keyboard);
	}
}

bool server_keyboard_layout_set(struct polaris_server *s, int index) {
	if (!s)
		return false;
	int n = kb_layout_count(s);
	if (index < 0 || index >= n)
		return false;
	int prev = kb_layout_clamped(s);
	s->keyboard_layout_index = index;
	if (index != prev) {
		char name[PCONFIG_LAYOUT_LEN];
		if (!server_keyboard_layout_name(s, index, name, sizeof(name)))
			snprintf(name, sizeof(name), "us");
		LOG_INFO("keyboard layout: %s (%d/%d)", name, index + 1, n);
		server_apply_keyboard_config(s);
	}
	server_notify_changed(s);
	return true;
}

bool server_keyboard_layout_next(struct polaris_server *s) {
	if (!s)
		return false;
	int n = kb_layout_count(s);
	if (n <= 1)
		return true;
	int cur = kb_layout_clamped(s);
	return server_keyboard_layout_set(s, (cur + 1) % n);
}

static void apply_pointer_dev(struct polaris_server *s, struct wlr_input_device *dev) {
	if (!s || !dev || dev->type != WLR_INPUT_DEVICE_POINTER)
		return;
	if (!wlr_input_device_is_libinput(dev))
		return;
	struct libinput_device *ld = wlr_libinput_get_device_handle(dev);
	if (!ld)
		return;
	bool touchpad = libinput_device_config_tap_get_finger_count(ld) > 0;
	if (touchpad) {
		libinput_device_config_tap_set_enabled(ld, s->config.touchpad_tap_to_click
			? LIBINPUT_CONFIG_TAP_ENABLED : LIBINPUT_CONFIG_TAP_DISABLED);
		libinput_device_config_tap_set_drag_enabled(ld, s->config.touchpad_tap_drag
			? LIBINPUT_CONFIG_DRAG_ENABLED : LIBINPUT_CONFIG_DRAG_DISABLED);
		if (libinput_device_config_dwt_is_available(ld))
			libinput_device_config_dwt_set_enabled(ld, s->config.touchpad_dwt
				? LIBINPUT_CONFIG_DWT_ENABLED : LIBINPUT_CONFIG_DWT_DISABLED);
		libinput_device_config_scroll_set_natural_scroll_enabled(ld,
			s->config.touchpad_natural_scroll);
	} else {
		libinput_device_config_scroll_set_natural_scroll_enabled(ld,
			s->config.mouse_natural_scroll);
	}
	if (libinput_device_config_accel_is_available(ld)) {
		libinput_device_config_accel_set_speed(ld, s->config.pointer_speed);
		uint32_t profiles = libinput_device_config_accel_get_profiles(ld);
		enum libinput_config_accel_profile profile =
			strcmp(s->config.pointer_accel, "flat") == 0
			? LIBINPUT_CONFIG_ACCEL_PROFILE_FLAT
			: LIBINPUT_CONFIG_ACCEL_PROFILE_ADAPTIVE;
		if (profiles & profile)
			libinput_device_config_accel_set_profile(ld, profile);
	}
}

void server_apply_pointer_config(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_pointer *pp;
	wl_list_for_each(pp, &s->pointers, link) {
		if (pp->dev)
			apply_pointer_dev(s, pp->dev);
	}
}

static void pointer_swipe_begin(struct wl_listener *listener, void *data) {
	struct polaris_pointer *pp = wl_container_of(listener, pp, swipe_begin);
	struct wlr_pointer_swipe_begin_event *ev = data;
	if (pp && pp->server && ev)
		extras_swipe_begin(pp->server, ev->fingers);
}

static void pointer_swipe_update(struct wl_listener *listener, void *data) {
	struct polaris_pointer *pp = wl_container_of(listener, pp, swipe_update);
	struct wlr_pointer_swipe_update_event *ev = data;
	if (pp && pp->server && ev)
		extras_swipe_update(pp->server, ev->dx, ev->dy);
}

static void pointer_swipe_end(struct wl_listener *listener, void *data) {
	struct polaris_pointer *pp = wl_container_of(listener, pp, swipe_end);
	struct wlr_pointer_swipe_end_event *ev = data;
	if (pp && pp->server && ev)
		extras_swipe_end(pp->server, ev->cancelled);
}

static void pointer_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_pointer *pp = wl_container_of(listener, pp, destroy);
	wl_list_remove(&pp->destroy.link);
	if (pp->swipe_attached) {
		wl_list_remove(&pp->swipe_begin.link);
		wl_list_remove(&pp->swipe_update.link);
		wl_list_remove(&pp->swipe_end.link);
	}
	wl_list_remove(&pp->link);
	free(pp);
}

static void attach_keyboard(struct polaris_server *s, struct wlr_keyboard *kb, bool configure) {
	if (!s || !kb)
		return;
	struct polaris_keyboard *pk = xcalloc(1, sizeof(*pk));
	if (!pk)
		return;
	pk->server = s;
	pk->wlr_keyboard = kb;
	if (configure)
		setup_keymap(s, kb);
	pk->modifiers.notify = keyboard_modifiers;
	wl_signal_add(&kb->events.modifiers, &pk->modifiers);
	pk->key.notify = keyboard_key;
	wl_signal_add(&kb->events.key, &pk->key);
	pk->destroy.notify = keyboard_destroy;
	wl_signal_add(&kb->base.events.destroy, &pk->destroy);
	wl_list_insert(&s->keyboards, &pk->link);
}

static void attach_input_device(struct polaris_server *s, struct wlr_input_device *dev) {
	if (!s || !dev)
		return;
	switch (dev->type) {
	case WLR_INPUT_DEVICE_KEYBOARD: {
		struct wlr_keyboard *kb = wlr_keyboard_from_input_device(dev);
		attach_keyboard(s, kb, true);
		if (s->seat)
			wlr_seat_set_keyboard(s->seat, kb);
		break;
	}
	case WLR_INPUT_DEVICE_POINTER: {
		struct wlr_pointer *ptr = wlr_pointer_from_input_device(dev);
		if (ptr && s->cursor)
			wlr_cursor_attach_input_device(s->cursor, dev);
		struct polaris_pointer *pp = xcalloc(1, sizeof(*pp));
		if (pp) {
			pp->server = s;
			pp->dev = dev;
			pp->destroy.notify = pointer_destroy;
			wl_signal_add(&dev->events.destroy, &pp->destroy);
			if (ptr) {
				pp->swipe_begin.notify = pointer_swipe_begin;
				wl_signal_add(&ptr->events.swipe_begin, &pp->swipe_begin);
				pp->swipe_update.notify = pointer_swipe_update;
				wl_signal_add(&ptr->events.swipe_update, &pp->swipe_update);
				pp->swipe_end.notify = pointer_swipe_end;
				wl_signal_add(&ptr->events.swipe_end, &pp->swipe_end);
				pp->swipe_attached = true;
			}
			wl_list_insert(&s->pointers, &pp->link);
		}
		apply_pointer_dev(s, dev);
		break;
	}
	case WLR_INPUT_DEVICE_SWITCH:
		services_handle_switch(s, dev);
		break;
	default:
		break;
	}
	/* Advertised capabilities are sticky: shrinking them below KEYBOARD
	 * invalidates existing wl_keyboard resources in wlroots, so e.g. a
	 * pointer arriving before the first keyboard would permanently break
	 * keyboard delivery for clients that already bound wl_keyboard (the
	 * lock client binds at startup). Both capabilities are advertised at
	 * init, so there is nothing to add here either. */
}

static void handle_new_input(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, new_input);
	attach_input_device(s, data);
}

/* Opt-in test path (POLARIS_VIRTUAL_INPUT=1): accept virtual keyboards and pointers. */
static void handle_new_virtual_keyboard(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, new_virtual_keyboard);
	struct wlr_virtual_keyboard_v1 *vk = data;
	if (!s || !vk)
		return;
	/* A virtual keyboard has no keymap yet when it is announced: its client
	 * sends the keymap request next. Make it the seat keyboard on its first
	 * key instead, so the seat broadcasts a usable keymap to focused clients
	 * (keyboard_key() calls wlr_seat_set_keyboard before forwarding). */
	attach_keyboard(s, &vk->keyboard, false);
	if (s->seat && s->focused)
		wm_focus(s, s->focused);
}

static void handle_new_virtual_pointer(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, new_virtual_pointer);
	struct wlr_virtual_pointer_v1_new_pointer_event *ev = data;
	if (!s || !ev || !ev->new_pointer)
		return;
	attach_input_device(s, &ev->new_pointer->pointer.base);
}

void server_input_init(struct polaris_server *s) {
	if (!s)
		return;
	s->seat = wlr_seat_create(s->display, "seat0");
	if (!s->seat) {
		LOG_ERR("failed to create seat");
		return;
	}
	wlr_seat_set_capabilities(s->seat, WL_SEAT_CAPABILITY_POINTER | WL_SEAT_CAPABILITY_KEYBOARD);

	s->cursor = wlr_cursor_create();
	if (s->cursor) {
		wlr_cursor_attach_output_layout(s->cursor, s->output_layout);
		const char *ctheme = s->config.cursor_theme[0] ? s->config.cursor_theme : NULL;
		uint32_t csize = s->config.cursor_size > 0 ? (uint32_t)s->config.cursor_size : 24;
		cursor_export_env(ctheme, csize);
		s->cursor_mgr = wlr_xcursor_manager_create(ctheme, csize);
		if (s->cursor_mgr) {
			wlr_xcursor_manager_load(s->cursor_mgr, 1);
			wlr_cursor_set_xcursor(s->cursor, s->cursor_mgr, "left_ptr");
			snprintf(s->cursor_theme_applied, sizeof(s->cursor_theme_applied), "%s",
				ctheme ? ctheme : "");
			s->cursor_size_applied = (int)csize;
		} else {
			s->cursor_mgr = wlr_xcursor_manager_create(NULL, 24);
			if (s->cursor_mgr) {
				wlr_xcursor_manager_load(s->cursor_mgr, 1);
				wlr_cursor_set_xcursor(s->cursor, s->cursor_mgr, "left_ptr");
				s->cursor_theme_applied[0] = 0;
				s->cursor_size_applied = 24;
			}
		}
		s->cursor_motion.notify = cursor_motion;
		wl_signal_add(&s->cursor->events.motion, &s->cursor_motion);
		s->cursor_motion_absolute.notify = cursor_motion_absolute;
		wl_signal_add(&s->cursor->events.motion_absolute, &s->cursor_motion_absolute);
		s->cursor_button.notify = cursor_button;
		wl_signal_add(&s->cursor->events.button, &s->cursor_button);
		s->cursor_axis.notify = cursor_axis;
		wl_signal_add(&s->cursor->events.axis, &s->cursor_axis);
		s->cursor_frame.notify = cursor_frame;
		wl_signal_add(&s->cursor->events.frame, &s->cursor_frame);
	}

	s->new_input.notify = handle_new_input;
	wl_signal_add(&s->backend->events.new_input, &s->new_input);

	s->seat_request_set_cursor.notify = seat_request_set_cursor;
	wl_signal_add(&s->seat->events.request_set_cursor, &s->seat_request_set_cursor);
	s->seat_request_set_selection.notify = seat_request_set_selection;
	wl_signal_add(&s->seat->events.request_set_selection, &s->seat_request_set_selection);
	s->seat_set_selection.notify = seat_set_selection;
	wl_signal_add(&s->seat->events.set_selection, &s->seat_set_selection);
	s->seat_request_set_primary_selection.notify = seat_request_set_primary_selection;
	wl_signal_add(&s->seat->events.request_set_primary_selection, &s->seat_request_set_primary_selection);

	const char *vinput = getenv("POLARIS_VIRTUAL_INPUT");
	if (vinput && *vinput && strcmp(vinput, "0") != 0) {
		s->virtual_keyboard_mgr = wlr_virtual_keyboard_manager_v1_create(s->display);
		if (s->virtual_keyboard_mgr) {
			s->new_virtual_keyboard.notify = handle_new_virtual_keyboard;
			wl_signal_add(&s->virtual_keyboard_mgr->events.new_virtual_keyboard,
				&s->new_virtual_keyboard);
		}
		s->virtual_pointer_mgr = wlr_virtual_pointer_manager_v1_create(s->display);
		if (s->virtual_pointer_mgr) {
			s->new_virtual_pointer.notify = handle_new_virtual_pointer;
			wl_signal_add(&s->virtual_pointer_mgr->events.new_virtual_pointer,
				&s->new_virtual_pointer);
		}
		LOG_INFO("virtual input enabled (test only)");
	}

	/* Headless regression hook: a synthetic keyboard with a held key that is
	 * finished during shutdown after clients are destroyed, reproducing the
	 * physical-keyboard teardown order from backend destruction. */
	const char *late = getenv("POLARIS_TEST_LATE_KEYBOARD");
	if (late && *late && strcmp(late, "0") != 0 && s->headless && s->seat &&
			!s->test_keyboard) {
		struct wlr_keyboard *kb = xcalloc(1, sizeof(*kb));
		if (kb) {
			wlr_keyboard_init(kb, NULL, "polaris-test-keyboard");
			s->test_keyboard = kb;
			setup_keymap(s, kb);
			attach_keyboard(s, kb, false);
			wlr_seat_set_keyboard(s->seat, kb);
			struct wlr_keyboard_key_event ev = {
				.time_msec = 0,
				.keycode = 28, /* e.g. KEY_ENTER */
				.update_state = true,
				.state = WL_KEYBOARD_KEY_STATE_PRESSED,
			};
			wlr_keyboard_notify_key(kb, &ev);
			s->test_display_destroy.notify = test_keyboard_display_destroy;
			wl_display_add_destroy_listener(s->display, &s->test_display_destroy);
			LOG_INFO("test: late keyboard ready with held key (test only)");
		}
	}
}
