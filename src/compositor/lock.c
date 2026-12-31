#include "server.h"
#include "log.h"
#include "util.h"

#include <errno.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

/* ext-session-lock-v1 support for Polaris.
 *
 * The lock manager global is only advertised when lock_enabled = on at
 * startup. While locked, all compositor layers are hidden behind an opaque
 * backdrop and lock surfaces; input and IPC are restricted to the locker and
 * read-only queries. If the locker dies while locked the session stays locked
 * on a dark red backdrop so a replacement locker can take over. */

#define LOCK_RETRY_MS 400
#define LOCK_RETRY_MAX 3
#define LOCK_CONNECT_TIMEOUT_MS 4000

static void lock_schedule_retry(struct polaris_server *s, int delay_ms);

static uint32_t lock_now_msec(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void lock_set_bg(struct polaris_server *s, float r, float g, float b) {
	if (!s || !s->lock.bg)
		return;
	float color[4] = { r, g, b, 1.0f };
	wlr_scene_rect_set_color(s->lock.bg, color);
}

static void lock_focus_keyboard(struct polaris_server *s, struct wlr_surface *surface) {
	if (!s || !s->seat || !surface)
		return;
	struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
	if (kb)
		wlr_seat_keyboard_notify_enter(s->seat, surface,
			kb->keycodes, kb->num_keycodes, &kb->modifiers);
	else
		wlr_seat_keyboard_notify_enter(s->seat, surface, NULL, 0, NULL);
}

static struct polaris_lock_surface *lock_surface_at(struct polaris_server *s,
		double lx, double ly) {
	if (!s)
		return NULL;
	struct polaris_lock_surface *ls;
	wl_list_for_each(ls, &s->lock.surfaces, link) {
		if (!ls->mapped || !ls->surface || !ls->output)
			continue;
		struct wlr_box ob = server_output_box(s, ls->output);
		if (ob.width > 0 && ob.height > 0 &&
				wlr_box_contains_point(&ob, lx, ly))
			return ls;
	}
	return NULL;
}

static struct polaris_lock_surface *lock_surface_for_wl_surface(
		struct polaris_server *s, struct wlr_surface *surface) {
	if (!s || !surface)
		return NULL;
	struct polaris_lock_surface *ls;
	wl_list_for_each(ls, &s->lock.surfaces, link) {
		if (ls->surface == surface)
			return ls;
	}
	return NULL;
}

/* True when @surface is a lock surface owned by the active lock client. */
bool lock_owns_surface(struct polaris_server *s, struct wlr_surface *surface) {
	return lock_surface_for_wl_surface(s, surface) != NULL;
}

static struct polaris_lock_surface *lock_first_mapped(
		struct polaris_server *s, struct polaris_lock_surface *except) {
	if (!s)
		return NULL;
	struct polaris_lock_surface *ls;
	wl_list_for_each(ls, &s->lock.surfaces, link) {
		if (ls == except || !ls->mapped || !ls->surface)
			continue;
		return ls;
	}
	return NULL;
}

/* The scene subsurface tree destroys itself when its wl_surface goes away;
 * clear our pointer so detach() never touches freed scene memory. */
static void lock_surface_handle_tree_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_lock_surface *ls = wl_container_of(listener, ls, tree_destroy);
	if (!ls)
		return;
	wl_list_remove(&ls->tree_destroy.link);
	ls->tree = NULL;
}

static void lock_surface_detach(struct polaris_lock_surface *ls) {
	if (!ls)
		return;
	struct polaris_server *s = ls->server;
	struct wlr_surface *surface = ls->surface;
	if (ls->lock_surface)
		wl_list_remove(&ls->destroy.link);
	if (surface) {
		wl_list_remove(&ls->map.link);
		wl_list_remove(&ls->unmap.link);
	}
	if (ls->tree) {
		wl_list_remove(&ls->tree_destroy.link);
		wlr_scene_node_destroy(&ls->tree->node);
		ls->tree = NULL;
	}
	wl_list_remove(&ls->link);
	if (s && s->seat && surface) {
		bool was_kb = s->seat->keyboard_state.focused_surface == surface;
		bool was_pt = s->seat->pointer_state.focused_surface == surface;
		if (was_pt)
			wlr_seat_pointer_notify_clear_focus(s->seat);
		if (was_kb) {
			struct polaris_lock_surface *next = session_lock_active(s)
				? lock_first_mapped(s, ls) : NULL;
			if (next)
				lock_focus_keyboard(s, next->surface);
			else
				wlr_seat_keyboard_notify_clear_focus(s->seat);
		}
	}
	free(ls);
}

static void lock_surface_place(struct polaris_server *s, struct polaris_lock_surface *ls) {
	if (!s || !ls || !ls->lock_surface || !ls->output)
		return;
	struct wlr_box ob = server_output_box(s, ls->output);
	if (ls->tree && ob.width > 0 && ob.height > 0)
		wlr_scene_node_set_position(&ls->tree->node, ob.x, ob.y);
	uint32_t w = 0, h = 0;
	int ew = 0, eh = 0;
	wlr_output_effective_resolution(ls->output, &ew, &eh);
	if (ew > 0 && eh > 0) {
		w = (uint32_t)ew;
		h = (uint32_t)eh;
	}
	if (w == 0 || h == 0) {
		w = ob.width > 0 ? (uint32_t)ob.width : 1;
		h = ob.height > 0 ? (uint32_t)ob.height : 1;
	}
	ls->last_w = w;
	ls->last_h = h;
	wlr_session_lock_surface_v1_configure(ls->lock_surface, w, h);
}

static void lock_surface_handle_map(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_lock_surface *ls = wl_container_of(listener, ls, map);
	if (!ls || !ls->server || !ls->surface)
		return;
	struct polaris_server *s = ls->server;
	ls->mapped = true;
	if (!session_lock_active(s) || !s->seat)
		return;
	struct wlr_surface *focused = s->seat->keyboard_state.focused_surface;
	if (!focused || !lock_surface_for_wl_surface(s, focused))
		lock_focus_keyboard(s, ls->surface);
	if (s->cursor)
		lock_pointer_motion(s, s->cursor->x, s->cursor->y, lock_now_msec());
}

static void lock_surface_handle_unmap(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_lock_surface *ls = wl_container_of(listener, ls, unmap);
	if (!ls || !ls->server || !ls->surface)
		return;
	struct polaris_server *s = ls->server;
	ls->mapped = false;
	if (!s->seat || !session_lock_active(s))
		return;
	if (s->seat->keyboard_state.focused_surface == ls->surface) {
		struct polaris_lock_surface *next = lock_first_mapped(s, ls);
		if (next)
			lock_focus_keyboard(s, next->surface);
		else
			wlr_seat_keyboard_notify_clear_focus(s->seat);
	}
	if (s->seat->pointer_state.focused_surface == ls->surface)
		wlr_seat_pointer_notify_clear_focus(s->seat);
}

static void lock_surface_handle_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_lock_surface *ls = wl_container_of(listener, ls, destroy);
	lock_surface_detach(ls);
}

static void lock_handle_new_surface(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, lock.new_surface);
	struct wlr_session_lock_surface_v1 *lsurf = data;
	if (!s || !lsurf || !lsurf->surface || !lsurf->output)
		return;
	if (lock_surface_for_wl_surface(s, lsurf->surface)) {
		LOG_WARN("lock: duplicate lock surface for a wl_surface");
		return;
	}
	struct polaris_lock_surface *ls = xcalloc(1, sizeof(*ls));
	if (!ls) {
		LOG_ERR("lock: out of memory for lock surface");
		return;
	}
	ls->server = s;
	ls->lock_surface = lsurf;
	ls->surface = lsurf->surface;
	ls->output = lsurf->output;
	ls->mapped = lsurf->surface->mapped;
	ls->destroy.notify = lock_surface_handle_destroy;
	wl_signal_add(&lsurf->events.destroy, &ls->destroy);
	ls->map.notify = lock_surface_handle_map;
	wl_signal_add(&ls->surface->events.map, &ls->map);
	ls->unmap.notify = lock_surface_handle_unmap;
	wl_signal_add(&ls->surface->events.unmap, &ls->unmap);
	wl_list_insert(&s->lock.surfaces, &ls->link);
	if (s->layer_lock)
		ls->tree = wlr_scene_subsurface_tree_create(s->layer_lock, ls->surface);
	if (ls->tree) {
		ls->tree_destroy.notify = lock_surface_handle_tree_destroy;
		wl_signal_add(&ls->tree->node.events.destroy, &ls->tree_destroy);
	}
	lock_surface_place(s, ls);
	LOG_DEBUG("lock: new lock surface on output %s",
		ls->output->name ? ls->output->name : "?");
}

static void lock_update_layers(struct polaris_server *s, bool hide) {
	struct wlr_scene_tree *layers[7] = {
		s->layer_bg, s->layer_bottom, s->layer_desktop,
		s->layer_windows, s->layer_top, s->layer_fullscreen,
		s->layer_overlay,
	};
	for (int i = 0; i < 7; i++) {
		if (!layers[i])
			continue;
		if (hide) {
			s->lock.saved_layers[i] = layers[i]->node.enabled;
			wlr_scene_node_set_enabled(&layers[i]->node, false);
		} else {
			wlr_scene_node_set_enabled(&layers[i]->node,
				s->lock.saved_layers[i]);
		}
	}
}

static void lock_engage(struct polaris_server *s) {
	if (!s || s->lock.active)
		return;
	s->lock.active = true;
	/* Dismiss transient compositor UI before hiding the layers. */
	if (confirm_active(s))
		confirm_revert(s);
	if (wm_menu_is_open(s) || s->menu.grab_release)
		wm_menu_close(s);
	screenshot_area_cancel(s);
	screenshot_fx_cancel(s);
	pin_drag_cancel(s);
	extras_close(s);
	server_close_launcher(s);
	server_close_panel(s);
	wm_end_interactive(s);
	s->consumed_count = 0;
	s->super_pressed = false;
	s->super_used = false;
	s->super_combo = false;
	lock_update_layers(s, true);
	s->lock.saved_layers_valid = true;
	if (s->night_rect)
		wlr_scene_node_set_enabled(&s->night_rect->node, false);
	if (s->layer_lock) {
		wlr_scene_node_raise_to_top(&s->layer_lock->node);
		wlr_scene_node_set_enabled(&s->layer_lock->node, true);
	}
	/* Hide any OSD left over from before the lock; media keys re-show it. */
	if (s->layer_osd)
		wlr_scene_node_set_enabled(&s->layer_osd->node, false);
	lock_set_bg(s, 0.0f, 0.0f, 0.0f);
	lock_update_geometry(s);
	if (s->seat) {
		/* Drop any pointer/keyboard/touch grab started by clients before the
		 * lock so a grab (dnd, menu, region select, ...) cannot keep
		 * receiving input behind the lock surface. */
		wlr_seat_pointer_end_grab(s->seat);
		wlr_seat_keyboard_end_grab(s->seat);
		wlr_seat_touch_end_grab(s->seat);
		/* A held key from before the lock must not repeat into the password
		 * prompt; the lock client arms its own repeats only for keys pressed
		 * while locked. */
		server_keyboards_repeat_stop(s);
		wlr_seat_keyboard_notify_clear_focus(s->seat);
		wlr_seat_pointer_notify_clear_focus(s->seat);
	}
	server_cursor_reset(s);
}

static void lock_unlock_session(struct polaris_server *s) {
	if (!s || !s->lock.active)
		return;
	s->lock.active = false;
	s->lock.locker_pid = 0;
	services_screen_wake(s);
	if (s->seat) {
		server_keyboards_repeat_stop(s);
		wlr_seat_keyboard_notify_clear_focus(s->seat);
		wlr_seat_pointer_notify_clear_focus(s->seat);
	}
	if (s->layer_lock)
		wlr_scene_node_set_enabled(&s->layer_lock->node, false);
	if (s->layer_osd)
		wlr_scene_node_set_enabled(&s->layer_osd->node, false);
	/* An OSD raised above the lock layer returns below night light now. */
	if (s->night_rect)
		wlr_scene_node_raise_to_top(&s->night_rect->node);
	if (s->lock.saved_layers_valid) {
		lock_update_layers(s, false);
		s->lock.saved_layers_valid = false;
	}
	server_cursor_reset(s);
	nightlight_apply(s);
	wm_focus(s, s->focused);
}

static void lock_handle_unlock(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, lock.unlock);
	if (!s)
		return;
	if (s->lock.lock) {
		wl_list_remove(&s->lock.new_surface.link);
		wl_list_remove(&s->lock.unlock.link);
		wl_list_remove(&s->lock.destroy.link);
		s->lock.lock = NULL;
	}
	s->lock.locker_pid = 0;
	s->lock.requested = false;
	s->lock.fallback = false;
	s->lock.retry_count = 0;
	if (s->lock.retry_timer) {
		wl_event_source_remove(s->lock.retry_timer);
		s->lock.retry_timer = NULL;
	}
	if (s->lock.active) {
		lock_unlock_session(s);
		LOG_INFO("lock: session unlocked");
		server_notify_changed(s);
	}
}

static void lock_handle_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, lock.destroy);
	if (!s)
		return;
	wl_list_remove(&s->lock.new_surface.link);
	wl_list_remove(&s->lock.unlock.link);
	wl_list_remove(&s->lock.destroy.link);
	s->lock.lock = NULL;
	s->lock.locker_pid = 0;
	if (s->lock.active) {
		lock_set_bg(s, 0.22f, 0.03f, 0.03f);
		LOG_WARN("lock: locker disconnected; session remains locked; scheduling recovery");
		server_notify_changed(s);
	}
	if (s->lock.requested && s->running && !s->terminating)
		lock_schedule_retry(s, LOCK_RETRY_MS);
}

static void lock_handle_new_lock(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, lock.new_lock);
	struct wlr_session_lock_v1 *lock = data;
	if (!s || !lock)
		return;
	if (s->lock.active && s->lock.lock) {
		LOG_WARN("lock: rejecting session lock; another locker is active");
		wlr_session_lock_v1_destroy(lock);
		return;
	}
	bool replacing = s->lock.active;
	s->lock.lock = lock;
	/* Remember which process owns the lock. Confirmed power actions over IPC
	 * are only accepted from that client while the session is locked. */
	pid_t locker_pid = 0;
	if (lock->resource) {
		struct wl_client *client = wl_resource_get_client(lock->resource);
		uid_t uid = 0;
		gid_t gid = 0;
		if (client)
			wl_client_get_credentials(client, &locker_pid, &uid, &gid);
	}
	s->lock.locker_pid = locker_pid;
	s->lock.requested = true;
	s->lock.fallback = false;
	/* Recovery budget is per episode: once a locker is in, reset retries. */
	s->lock.retry_count = 0;
	if (s->lock.retry_timer) {
		wl_event_source_remove(s->lock.retry_timer);
		s->lock.retry_timer = NULL;
	}
	s->lock.new_surface.notify = lock_handle_new_surface;
	wl_signal_add(&lock->events.new_surface, &s->lock.new_surface);
	s->lock.unlock.notify = lock_handle_unlock;
	wl_signal_add(&lock->events.unlock, &s->lock.unlock);
	s->lock.destroy.notify = lock_handle_destroy;
	wl_signal_add(&lock->events.destroy, &s->lock.destroy);
	if (!replacing) {
		lock_engage(s);
	} else {
		if (s->layer_lock) {
			wlr_scene_node_raise_to_top(&s->layer_lock->node);
			wlr_scene_node_set_enabled(&s->layer_lock->node, true);
		}
		lock_set_bg(s, 0.0f, 0.0f, 0.0f);
		lock_update_geometry(s);
	}
	wlr_session_lock_v1_send_locked(lock);
	LOG_INFO("lock: %s session lock", replacing ? "replaced abandoned" : "engaged");
	server_notify_changed(s);
}

void lock_update_geometry(struct polaris_server *s) {
	if (!s || !s->lock.bg || !s->output_layout)
		return;
	struct wlr_box lb = {0};
	wlr_output_layout_get_box(s->output_layout, NULL, &lb);
	if (lb.width < 1 || lb.height < 1) {
		lb.x = 0;
		lb.y = 0;
		lb.width = 1280;
		lb.height = 800;
	}
	wlr_scene_rect_set_size(s->lock.bg, lb.width, lb.height);
	wlr_scene_node_set_position(&s->lock.bg->node, lb.x, lb.y);
	struct polaris_lock_surface *ls;
	wl_list_for_each(ls, &s->lock.surfaces, link) {
		if (!ls->lock_surface || !ls->output)
			continue;
		struct wlr_box ob = server_output_box(s, ls->output);
		if (ls->tree && ob.width > 0 && ob.height > 0)
			wlr_scene_node_set_position(&ls->tree->node, ob.x, ob.y);
		uint32_t w = 0, h = 0;
		int ew = 0, eh = 0;
		wlr_output_effective_resolution(ls->output, &ew, &eh);
		if (ew > 0 && eh > 0) {
			w = (uint32_t)ew;
			h = (uint32_t)eh;
		}
		if (w == 0 || h == 0) {
			w = ob.width > 0 ? (uint32_t)ob.width : 0;
			h = ob.height > 0 ? (uint32_t)ob.height : 0;
		}
		if (w == 0 || h == 0)
			continue;
		if (w != ls->last_w || h != ls->last_h) {
			ls->last_w = w;
			ls->last_h = h;
			wlr_session_lock_surface_v1_configure(ls->lock_surface, w, h);
		}
	}
}

void lock_output_removed(struct polaris_server *s, struct wlr_output *output) {
	if (!s || !output)
		return;
	struct polaris_lock_surface *ls, *tmp;
	wl_list_for_each_safe(ls, tmp, &s->lock.surfaces, link) {
		if (ls->output == output)
			lock_surface_detach(ls);
	}
}

void lock_pointer_motion(struct polaris_server *s, double lx, double ly, uint32_t time_msec) {
	if (!s || !s->seat || !session_lock_active(s))
		return;
	struct polaris_lock_surface *ls = lock_surface_at(s, lx, ly);
	if (!ls || !ls->surface) {
		wlr_seat_pointer_notify_clear_focus(s->seat);
		return;
	}
	struct wlr_box ob = server_output_box(s, ls->output);
	double sx = lx - ob.x;
	double sy = ly - ob.y;
	if (sx < 0)
		sx = 0;
	if (sy < 0)
		sy = 0;
	double sw = ls->surface->current.width > 0 ? ls->surface->current.width : ob.width;
	double sh = ls->surface->current.height > 0 ? ls->surface->current.height : ob.height;
	if (sw > 0 && sx > sw)
		sx = sw;
	if (sh > 0 && sy > sh)
		sy = sh;
	if (s->seat->pointer_state.focused_surface != ls->surface)
		wlr_seat_pointer_notify_enter(s->seat, ls->surface, sx, sy);
	wlr_seat_pointer_notify_motion(s->seat, time_msec, sx, sy);
}

void lock_pointer_button(struct polaris_server *s, double lx, double ly,
		uint32_t time_msec, uint32_t button, bool pressed) {
	if (!s || !s->seat || !session_lock_active(s))
		return;
	lock_pointer_motion(s, lx, ly, time_msec);
	wlr_seat_pointer_notify_button(s->seat, time_msec, button,
		pressed ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
}

void lock_pointer_axis(struct polaris_server *s, double lx, double ly,
		uint32_t time_msec, enum wl_pointer_axis orientation, double delta,
		int32_t delta_discrete, enum wl_pointer_axis_source source,
		enum wl_pointer_axis_relative_direction relative_direction) {
	if (!s || !s->seat || !session_lock_active(s))
		return;
	lock_pointer_motion(s, lx, ly, time_msec);
	wlr_seat_pointer_notify_axis(s->seat, time_msec, orientation, delta,
		delta_discrete, source, relative_direction);
}

/* A client (drag icon, popup menu, region select, ...) may request a seat
 * grab at any time. While locked the lock surface must stay the only input
 * consumer, so cancel the grab the moment it starts. */
static void lock_handle_pointer_grab_begin(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, lock.pointer_grab_begin);
	if (s && s->seat && session_lock_active(s))
		wlr_seat_pointer_end_grab(s->seat);
}

static void lock_handle_keyboard_grab_begin(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, lock.keyboard_grab_begin);
	if (s && s->seat && session_lock_active(s))
		wlr_seat_keyboard_end_grab(s->seat);
}

static void lock_handle_touch_grab_begin(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, lock.touch_grab_begin);
	if (s && s->seat && session_lock_active(s))
		wlr_seat_touch_end_grab(s->seat);
}

void lock_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->lock, 0, sizeof(s->lock));
	wl_list_init(&s->lock.surfaces);
	float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
	s->lock.bg = wlr_scene_rect_create(s->layer_lock ? s->layer_lock : &s->scene->tree,
		1280, 800, black);
	if (s->layer_lock)
		wlr_scene_node_set_enabled(&s->layer_lock->node, false);
	lock_update_geometry(s);
	if (!s->config.lock_enabled) {
		LOG_INFO("lock: screen lock disabled (lock_enabled = off)");
		return;
	}
	s->lock.manager = wlr_session_lock_manager_v1_create(s->display);
	if (!s->lock.manager) {
		LOG_ERR("lock: failed to create ext-session-lock-v1 manager");
		return;
	}
	s->lock.new_lock.notify = lock_handle_new_lock;
	wl_signal_add(&s->lock.manager->events.new_lock, &s->lock.new_lock);
	if (s->seat) {
		s->lock.pointer_grab_begin.notify = lock_handle_pointer_grab_begin;
		wl_signal_add(&s->seat->events.pointer_grab_begin,
			&s->lock.pointer_grab_begin);
		s->lock.keyboard_grab_begin.notify = lock_handle_keyboard_grab_begin;
		wl_signal_add(&s->seat->events.keyboard_grab_begin,
			&s->lock.keyboard_grab_begin);
		s->lock.touch_grab_begin.notify = lock_handle_touch_grab_begin;
		wl_signal_add(&s->seat->events.touch_grab_begin,
			&s->lock.touch_grab_begin);
		s->lock.grab_hooks = true;
	}
	LOG_INFO("lock: screen lock enabled (ext-session-lock-v1)");
}

void lock_fini(struct polaris_server *s) {
	if (!s)
		return;
	if (s->lock.retry_timer) {
		wl_event_source_remove(s->lock.retry_timer);
		s->lock.retry_timer = NULL;
	}
	s->lock.requested = false;
	s->lock.fallback = false;
	s->lock.spawn_pid = 0;
	if (s->lock.grab_hooks && s->seat) {
		wl_list_remove(&s->lock.pointer_grab_begin.link);
		wl_list_remove(&s->lock.keyboard_grab_begin.link);
		wl_list_remove(&s->lock.touch_grab_begin.link);
		s->lock.grab_hooks = false;
	}
	if (s->lock.manager) {
		wl_list_remove(&s->lock.new_lock.link);
		s->lock.manager = NULL;
	}
	if (s->lock.lock) {
		wl_list_remove(&s->lock.new_surface.link);
		wl_list_remove(&s->lock.unlock.link);
		wl_list_remove(&s->lock.destroy.link);
		s->lock.lock = NULL;
	}
	struct polaris_lock_surface *ls, *tmp;
	wl_list_for_each_safe(ls, tmp, &s->lock.surfaces, link)
		lock_surface_detach(ls);
	s->lock.active = false;
	if (s->layer_lock)
		wlr_scene_node_set_enabled(&s->layer_lock->node, false);
}

bool session_lock_enabled(const struct polaris_server *s) {
	return s && s->lock.manager != NULL;
}

bool session_lock_active(const struct polaris_server *s) {
	return s && s->lock.active;
}

static bool find_locker(const char *name, char *out, size_t cap) {
	if (!name || !*name || !out || cap == 0)
		return false;
	const char *path = getenv("PATH");
	if (!path || !*path)
		path = "/usr/local/bin:/usr/bin:/bin";
	const char *p = path;
	while (*p) {
		const char *end = strchr(p, ':');
		size_t len = end ? (size_t)(end - p) : strlen(p);
		if (len > 0 && len + strlen(name) + 2 < cap) {
			memcpy(out, p, len);
			out[len] = '/';
			strcpy(out + len + 1, name);
			if (access(out, X_OK) == 0) {
				struct stat st;
				if (stat(out, &st) == 0 && S_ISREG(st.st_mode))
					return true;
			}
		}
		if (!end)
			break;
		p = end + 1;
	}
	return false;
}

/* Launch a locker process and remember its pid so SIGCHLD can log why it died
 * and supervise a replacement. skip_native lets the final retry try an
 * alternative locker if the native one keeps crashing. */
static bool lock_spawn_process(struct polaris_server *s, bool skip_native) {
	if (!s)
		return false;
	char path[512];
	/* Native Polaris lock first; gtklock/swaylock remain a fallback for
	 * installations that have not built or installed polaris-lock yet. */
	bool native = !skip_native && find_locker("polaris-lock", path, sizeof(path));
	bool gtklock = false, swaylock = false;
	if (!native) {
		gtklock = find_locker("gtklock", path, sizeof(path));
		if (!gtklock)
			swaylock = find_locker("swaylock", path, sizeof(path));
	}
	if (!native && !gtklock && !swaylock) {
		if (skip_native)
			LOG_WARN("lock: no fallback locker found (install gtklock or swaylock)");
		else
			LOG_WARN("lock: no locker found (install polaris-lock)");
		return false;
	}
	char *argv_native[] = { path, NULL };
	char *argv_gtk[] = { path, "-d", NULL };
	char *argv_sway[] = { path, NULL };
	pid_t pid = 0;
	bool ok = native ? server_spawn_argv(s, argv_native, &pid)
		: gtklock ? server_spawn_argv(s, argv_gtk, &pid)
		: server_spawn_argv(s, argv_sway, &pid);
	if (!ok) {
		LOG_WARN("lock: failed to launch locker %s", path);
		return false;
	}
	s->lock.spawn_pid = pid;
	LOG_INFO("lock: launched %s (pid %d)%s", path, (int)pid,
		skip_native ? " as fallback" : "");
	return true;
}

static int lock_retry_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	s->lock.retry_timer = NULL;
	if (!s->running || s->terminating || !s->lock.requested)
		return 0;
	/* A locker is already attached and driving the lock; nothing to do. */
	if (s->lock.lock)
		return 0;
	if (s->lock.retry_count >= LOCK_RETRY_MAX) {
		if (!s->lock.fallback) {
			s->lock.fallback = true;
			/* Exhausted: never fall back to an unlocked session. If no locker
			 * ever connected, engage the lock layers now so the desktop is
			 * hidden and the dark red backdrop is what stays on screen. */
			bool was_active = s->lock.active;
			if (!was_active)
				lock_engage(s);
			lock_set_bg(s, 0.22f, 0.03f, 0.03f);
			if (was_active)
				LOG_ERR("lock: locker could not be restored after %d retries; "
					"session stays locked on the dark red fallback backdrop "
					"(switch to a TTY or power off to recover)", LOCK_RETRY_MAX);
			else
				LOG_ERR("lock: locker could not be started after %d retries; "
					"session stays locked on the dark red fallback backdrop "
					"(switch to a TTY or power off to recover)", LOCK_RETRY_MAX);
			server_notify_changed(s);
		}
		return 0;
	}
	/* A previous attempt that connected far enough to hold the lock object
	 * clears retry_timer in lock_handle_new_lock. If the timer still fires and
	 * the process is alive but never took the lock, treat it as hung. */
	if (s->lock.spawn_pid > 0) {
		LOG_WARN("lock: locker pid %d is still running without taking the lock; stopping it",
			(int)s->lock.spawn_pid);
		kill(s->lock.spawn_pid, SIGTERM);
		s->lock.spawn_pid = 0;
	}
	s->lock.retry_count++;
	bool fallback = s->lock.retry_count >= LOCK_RETRY_MAX;
	LOG_INFO("lock: launching locker (attempt %d/%d%s)", s->lock.retry_count,
		LOCK_RETRY_MAX, fallback ? ", fallback locker" : "");
	bool spawned = lock_spawn_process(s, fallback);
	/* After a successful spawn wait up to the connect timeout for the locker to
	 * take the lock (cancelled by lock_handle_new_lock); after a failed spawn or
	 * a final attempt that never connects, retry shortly so exhaustion is
	 * reported promptly instead of stalling on the full watchdog. */
	lock_schedule_retry(s, spawned ? LOCK_CONNECT_TIMEOUT_MS : LOCK_RETRY_MS);
	return 0;
}

static void lock_schedule_retry(struct polaris_server *s, int delay_ms) {
	if (!s || !s->running || s->terminating || !s->lock.requested || !s->loop)
		return;
	if (!s->lock.retry_timer)
		s->lock.retry_timer = wl_event_loop_add_timer(s->loop, lock_retry_cb, s);
	if (s->lock.retry_timer)
		wl_event_source_timer_update(s->lock.retry_timer, delay_ms > 0 ? delay_ms : 1);
}

void lock_on_locker_exit(struct polaris_server *s, pid_t pid, int status) {
	if (!s || pid <= 0 || pid != s->lock.spawn_pid)
		return;
	s->lock.spawn_pid = 0;
	if (WIFSIGNALED(status))
		LOG_WARN("lock: locker process %d was killed by signal %d", (int)pid,
			WTERMSIG(status));
	else if (WIFEXITED(status))
		LOG_WARN("lock: locker process %d exited with status %d", (int)pid,
			WEXITSTATUS(status));
	else
		LOG_WARN("lock: locker process %d exited (status %d)", (int)pid, status);
	if (!s->running || s->terminating || !s->lock.requested)
		return;
	/* If a lock object is still attached the locker's destroy event will run
	 * next and schedule recovery; do not count the death twice. */
	if (s->lock.active && s->lock.lock)
		return;
	lock_schedule_retry(s, LOCK_RETRY_MS);
}

bool session_lock_request(struct polaris_server *s) {
	if (!s)
		return false;
	if (!session_lock_enabled(s)) {
		LOG_WARN("lock: screen lock is disabled (set lock_enabled = on)");
		return false;
	}
	if (session_lock_active(s)) {
		s->lock.requested = true;
		if (!s->lock.lock) {
			/* Locked on the fallback backdrop with no locker attached: let a
			 * fresh lock request retry the launch instead of doing nothing. */
			LOG_INFO("lock: session is locked on the fallback backdrop; retrying locker launch");
			s->lock.fallback = false;
			s->lock.retry_count = 0;
			if (lock_spawn_process(s, false))
				lock_schedule_retry(s, LOCK_CONNECT_TIMEOUT_MS);
		} else {
			LOG_INFO("lock: session is already locked");
		}
		return true;
	}
	s->lock.requested = true;
	s->lock.fallback = false;
	s->lock.retry_count = 0;
	if (!lock_spawn_process(s, false)) {
		s->lock.requested = false;
		return false;
	}
	/* Watchdog: if this locker never creates a lock object, replace it. */
	lock_schedule_retry(s, LOCK_CONNECT_TIMEOUT_MS);
	return true;
}
