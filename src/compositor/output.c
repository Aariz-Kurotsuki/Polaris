#include "server.h"
#include "stall.h"
#include "util.h"
#include "log.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int64_t output_mono_ns(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

struct polaris_output *server_output_of(struct polaris_server *s, struct wlr_output *out) {
	if (!s || !out)
		return NULL;
	struct polaris_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		if (o->wlr_output == out)
			return o;
	}
	return NULL;
}

struct polaris_output *server_primary_output(struct polaris_server *s) {
	if (!s || wl_list_empty(&s->outputs))
		return NULL;
	struct polaris_output *first = wl_container_of(s->outputs.next, first, link);
	return first;
}

struct wlr_box server_output_box(struct polaris_server *s, struct wlr_output *out) {
	struct wlr_box box = {0};
	if (!s || !s->output_layout || !out)
		return box;
	wlr_output_layout_get_box(s->output_layout, out, &box);
	return box;
}

/* Output box minus each present bar edge on this output (primary + extras).
 * When reserve_non_always is false, non-always visibility modes keep the full
 * output so hiding the bar never resizes or reflows windows. */
static struct wlr_box work_area_with_bar(struct polaris_server *s, struct wlr_output *out,
		bool reserve_non_always) {
	struct wlr_box box = server_output_box(s, out);
	if (!s || !out)
		return box;
	if (!reserve_non_always && !wm_bar_mode_is_always(s))
		return box;
	struct polaris_output *oo = server_output_of(s, out);
	if (!oo || !server_output_has_bar(s, oo))
		return box;
	int h = server_bar_height_px(s);
	const char *name = out->name ? out->name : "";
	int res_top = 0, res_bot = 0, res_left = 0, res_right = 0;
	for (int i = 0; i < s->nbars; i++) {
		struct polaris_bar *slot = &s->bars[i];
		if (!(slot->pid > 0 || (slot->toplevel && slot->toplevel->mapped))) continue;
		bool match = s->config.bar_per_screen ? strcmp(slot->output, name)==0 : true;
		if (s->config.bar_per_screen && slot->output[0]==0) match = (oo == server_primary_output(s));
		if (!match) continue;
		const char *e = slot->edge[0] ? slot->edge : s->config.bar_position;
		if (!strcmp(e,"top")) res_top = h; else if (!strcmp(e,"left")) res_left = h; else if (!strcmp(e,"right")) res_right = h; else res_bot = h;
	}
	if (box.width > res_left+res_right+64) { box.x += res_left; box.width -= res_left+res_right; }
	if (box.height > res_top+res_bot+64) { box.y += res_top; box.height -= res_top+res_bot; }
	if (box.width < 1) box.width = 1;
	if (box.height < 1) box.height = 1;
	return box;
}

/* Area for windows: only Always visible reserves the bar edge. */
struct wlr_box server_work_area(struct polaris_server *s, struct wlr_output *out) {
	return work_area_with_bar(s, out, false);
}

/* Area for compositor-drawn overlays (launcher, panels, notifications, OSD,
 * context menus, confirm card and desktop icons). The bar edge is always
 * reserved while a bar exists there, even in Auto-hide/Dodge/Windows go below
 * modes, so overlays never appear underneath or behind the taskbar. Windows
 * still use server_work_area() and are not reflowed when the bar hides. */
struct wlr_box server_overlay_area(struct polaris_server *s, struct wlr_output *out) {
	return work_area_with_bar(s, out, true);
}

struct wlr_output *server_output_for_box(struct polaris_server *s, const struct wlr_box *box) {
	if (!s || wl_list_empty(&s->outputs))
		return NULL;
	if (!box)
		return server_primary_output(s)->wlr_output;
	double cx = box->x + box->width / 2.0;
	double cy = box->y + box->height / 2.0;
	struct polaris_output *best = NULL;
	double best_d = 1e30;
	struct polaris_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_box ob = server_output_box(s, o->wlr_output);
		if (ob.width <= 0 || ob.height <= 0)
			continue;
		if (cx >= ob.x && cx < ob.x + ob.width && cy >= ob.y && cy < ob.y + ob.height)
			return o->wlr_output;
		double dx = cx - (ob.x + ob.width / 2.0);
		double dy = cy - (ob.y + ob.height / 2.0);
		double d = dx * dx + dy * dy;
		if (d < best_d) {
			best_d = d;
			best = o;
		}
	}
	return best ? best->wlr_output : server_primary_output(s)->wlr_output;
}

void server_update_bg(struct polaris_server *s) {
	if (!s || !s->bg_rect)
		return;
	struct wlr_box lb = {0};
	wlr_output_layout_get_box(s->output_layout, NULL, &lb);
	if (lb.width < 1 || lb.height < 1) {
		/* Keep a sane default before the first output arrives. */
		lb.x = 0;
		lb.y = 0;
		lb.width = 1280;
		lb.height = 800;
	}
	wlr_scene_rect_set_size(s->bg_rect, lb.width, lb.height);
	wlr_scene_node_set_position(&s->bg_rect->node, lb.x, lb.y);
	nightlight_update_geometry(s);
	lock_update_geometry(s);
}

void server_output_configure(struct polaris_output *o) {
	if (!o || !o->wlr_output)
		return;
	struct polaris_server *s = o->server;
	double sc = s->config.output_scale;
	if (sc < 0.5)
		sc = 0.5;
	if (sc > 4.0)
		sc = 4.0;
	struct wlr_output_state st;
	wlr_output_state_init(&st);
	wlr_output_state_set_enabled(&st, true);
	if (!wl_list_empty(&o->wlr_output->modes)) {
		struct wlr_output_mode *mode = wlr_output_preferred_mode(o->wlr_output);
		if (mode)
			wlr_output_state_set_mode(&st, mode);
	}
	wlr_output_state_set_scale(&st, (float)sc);
	if (!wlr_output_commit_state(o->wlr_output, &st))
		LOG_WARN("failed to configure output %s", o->wlr_output->name ? o->wlr_output->name : "?");
	wlr_output_state_finish(&st);
}

void server_output_apply_scale(struct polaris_server *s) {
	if (!s)
		return;
	double sc = s->config.output_scale;
	if (sc < 0.5)
		sc = 0.5;
	if (sc > 4.0)
		sc = 4.0;
	struct polaris_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_state_set_scale(&st, (float)sc);
		if (!wlr_output_commit_state(o->wlr_output, &st))
			LOG_WARN("failed to set scale on %s", o->wlr_output->name ? o->wlr_output->name : "?");
		wlr_output_state_finish(&st);
		if (s->cursor_mgr)
			wlr_xcursor_manager_load(s->cursor_mgr, (float)sc);
	}
	wm_update_bar(s);
	wm_update_launcher(s);
	wm_update_desktop(s);
	wm_arrange(s);
	server_update_bg(s);
	server_look_layout(s);
}

static void output_frame(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_output *o = wl_container_of(listener, o, frame);
	if (!o->scene_output || !o->server->running)
		return;
	int64_t t0 = output_mono_ns();
	uint64_t stall_t0 = STALL_BEGIN();
	bool committed = wlr_scene_output_commit(o->scene_output, NULL);
	STALL_END(stall_t0, "output frame commit");
	if (!committed)
		return;
	int64_t t1 = output_mono_ns();
	double cpu_ms = (t1 > t0) ? (double)(t1 - t0) / 1e6 : 0.0;
	double interval_ms = o->last_commit_ns > 0 && t0 > o->last_commit_ns
		? (double)(t0 - o->last_commit_ns) / 1e6 : 0.0;
	o->last_commit_ns = t0;
	if (o->wlr_output) {
		o->pending_seq = o->wlr_output->commit_seq;
		o->pending_commit_ns = t1;
		o->pending_valid = true;
	}
	server_frame_note_commit(o->server, o, cpu_ms, interval_ms);
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	wlr_scene_output_send_frame_done(o->scene_output, &now);
}

static void output_present(struct wl_listener *listener, void *data) {
	struct polaris_output *o = wl_container_of(listener, o, present);
	struct wlr_output_event_present *ev = data;
	if (!o || !o->server || !ev)
		return;
	if (!o->pending_valid || ev->commit_seq != o->pending_seq)
		return;
	o->pending_valid = false;
	int64_t when_ns = (int64_t)ev->when.tv_sec * 1000000000LL + ev->when.tv_nsec;
	double present_ms = (double)(when_ns - o->pending_commit_ns) / 1e6;
	if (present_ms < 0.0)
		present_ms = 0.0;
	server_frame_note_present(o->server, o, present_ms, ev->presented);
}

static void output_request_state(struct wl_listener *listener, void *data) {
	struct polaris_output *o = wl_container_of(listener, o, request_state);
	struct wlr_output_event_request_state *ev = data;
	if (!ev || !ev->state)
		return;
	bool enabled = ev->state->enabled;
	wlr_output_commit_state(o->wlr_output, ev->state);
	/* Backends (headless) may ask to disable an output; keep at least one alive. */
	if (!enabled && wl_list_length(&o->server->outputs) <= 1) {
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_state_set_enabled(&st, true);
		wlr_output_commit_state(o->wlr_output, &st);
		wlr_output_state_finish(&st);
	}
}

static void output_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_output *o = wl_container_of(listener, o, destroy);
	struct polaris_server *s = o->server;
	lock_output_removed(s, o->wlr_output);
	wl_list_remove(&o->frame.link);
	wl_list_remove(&o->present.link);
	wl_list_remove(&o->request_state.link);
	wl_list_remove(&o->destroy.link);
	wl_list_remove(&o->link);
	free(o);
	if (s->terminating)
		return;
	server_update_bg(s);
	server_look_layout(s);
	server_sync_bars(s);
	wm_update_bar(s);
	wm_update_launcher(s);
	wm_update_desktop(s);
	wm_arrange(s);
	server_notify_changed(s);
}

void server_handle_new_output(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, new_output);
	struct wlr_output *wo = data;
	if (!s || !wo)
		return;
	if (!wlr_output_init_render(wo, s->allocator, s->renderer)) {
		LOG_ERR("failed to initialize renderer on output");
		return;
	}
	struct polaris_output *o = xcalloc(1, sizeof(*o));
	o->server = s;
	o->wlr_output = wo;

	server_output_configure(o);

	o->layout_output = wlr_output_layout_add_auto(s->output_layout, wo);
	o->scene_output = wlr_scene_output_create(s->scene, wo);
	if (o->scene_output && o->layout_output) {
		wlr_scene_output_layout_add_output(s->scene_output_layout, o->layout_output, o->scene_output);
	} else {
		LOG_WARN("output %s: scene output setup incomplete", wo->name ? wo->name : "?");
	}

	wl_list_insert(s->outputs.prev, &o->link);
	o->frame.notify = output_frame;
	wl_signal_add(&wo->events.frame, &o->frame);
	o->present.notify = output_present;
	wl_signal_add(&wo->events.present, &o->present);
	o->request_state.notify = output_request_state;
	wl_signal_add(&wo->events.request_state, &o->request_state);
	o->destroy.notify = output_destroy;
	wl_signal_add(&wo->events.destroy, &o->destroy);

	if (s->cursor_mgr)
		wlr_xcursor_manager_load(s->cursor_mgr, wo->scale);

	/* Put the pointer in the middle of the first output. */
	if (s->cursor && wl_list_length(&s->outputs) == 1) {
		wlr_cursor_warp_closest(s->cursor, NULL, wo->width / 2.0, wo->height / 2.0);
		server_cursor_update(s);
	}

	server_update_bg(s);
	/* Start the shell clients before the expensive wallpaper/glass build so
	 * their processes come up while the built-in wallpaper is rendered. */
	server_sync_bars(s);
	if (!s->no_desktop)
		server_start_desktop(s);
	wm_configure_pending_shell(s);
	wm_update_bar(s);
	wm_update_launcher(s);
	wm_update_desktop(s);
	wm_arrange(s);
	server_look_layout(s);
	if (s->bg_rect) {
		struct wlr_box lb = {0};
		wlr_output_layout_get_box(s->output_layout, NULL, &lb);
		wlr_scene_rect_set_size(s->bg_rect, lb.width > 0 ? lb.width : 1280,
			lb.height > 0 ? lb.height : 800);
		wlr_scene_node_set_position(&s->bg_rect->node, lb.x, lb.y);
	}
	LOG_INFO("output %s: %dx%d scale %.2f", wo->name ? wo->name : "?", wo->width, wo->height,
		(double)wo->scale);
	server_notify_changed(s);
}
