#include "server.h"
#include "util.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

/* wlr-foreign-toplevel-management: publish normal windows (not the bar/launcher or
 * override-redirect surfaces) to external taskbars/panels and honour their requests. */

static void foreign_cleanup(struct polaris_toplevel *t) {
	if (!t)
		return;
	if (!t->foreign)
		return;
	if (t->foreign->data == t)
		t->foreign->data = NULL;
	t->foreign = NULL;
	wl_list_remove(&t->foreign_request_maximize.link);
	wl_list_remove(&t->foreign_request_minimize.link);
	wl_list_remove(&t->foreign_request_activate.link);
	wl_list_remove(&t->foreign_request_fullscreen.link);
	wl_list_remove(&t->foreign_request_close.link);
	wl_list_remove(&t->foreign_destroy.link);
}

void foreign_toplevel_sync(struct polaris_toplevel *t) {
	if (!t || !t->foreign)
		return;
	struct wlr_foreign_toplevel_handle_v1 *h = t->foreign;
	struct polaris_server *s = t->server;
	const char *app = wm_toplevel_app_id(t);
	wlr_foreign_toplevel_handle_v1_set_title(h, t->title);
	wlr_foreign_toplevel_handle_v1_set_app_id(h, app ? app : "");
	wlr_foreign_toplevel_handle_v1_set_maximized(h, t->maximized);
	wlr_foreign_toplevel_handle_v1_set_minimized(h, t->minimized);
	wlr_foreign_toplevel_handle_v1_set_fullscreen(h, t->fullscreen);
	wlr_foreign_toplevel_handle_v1_set_activated(h, s && s->focused == t);
}

static void handle_foreign_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, foreign_destroy);
	/* Do not call destroy again: wlroots is already tearing the handle down. */
	if (!t || !t->foreign)
		return;
	if (t->foreign->data == t)
		t->foreign->data = NULL;
	t->foreign = NULL;
	wl_list_remove(&t->foreign_request_maximize.link);
	wl_list_remove(&t->foreign_request_minimize.link);
	wl_list_remove(&t->foreign_request_activate.link);
	wl_list_remove(&t->foreign_request_fullscreen.link);
	wl_list_remove(&t->foreign_request_close.link);
	wl_list_remove(&t->foreign_destroy.link);
}

static void handle_foreign_request_maximize(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, foreign_request_maximize);
	struct wlr_foreign_toplevel_handle_v1_maximized_event *ev = data;
	if (!t || !t->mapped)
		return;
	wm_toplevel_set_maximized(t, ev ? ev->maximized : false);
}

static void handle_foreign_request_minimize(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, foreign_request_minimize);
	struct wlr_foreign_toplevel_handle_v1_minimized_event *ev = data;
	if (!t || !t->mapped)
		return;
	wm_toplevel_minimize(t, ev ? ev->minimized : true);
}

static void handle_foreign_request_activate(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, foreign_request_activate);
	if (!t || !t->mapped)
		return;
	struct polaris_server *s = t->server;
	if (!s)
		return;
	if (t->minimized)
		wm_toplevel_minimize(t, false);
	if (t->workspace >= 0 && t->workspace < POLARIS_WORKSPACES &&
	    t->workspace != s->current_workspace)
		wm_workspace_switch(s, t->workspace);
	wm_focus(s, t);
}

static void handle_foreign_request_fullscreen(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, foreign_request_fullscreen);
	struct wlr_foreign_toplevel_handle_v1_fullscreen_event *ev = data;
	if (!t || !t->mapped)
		return;
	wm_toplevel_set_fullscreen(t, ev ? ev->fullscreen : false);
}

static void handle_foreign_request_close(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, foreign_request_close);
	if (!t || !t->mapped)
		return;
	wm_toplevel_close(t);
}

void foreign_toplevel_map(struct polaris_toplevel *t) {
	if (!t || t->foreign || !t->mapped)
		return;
	struct polaris_server *s = t->server;
	if (!s || !s->foreign_mgr)
		return;
	if (t->is_bar || t->is_launcher || t->override_redirect)
		return;
	struct wlr_foreign_toplevel_handle_v1 *h =
		wlr_foreign_toplevel_handle_v1_create(s->foreign_mgr);
	if (!h)
		return;
	t->foreign = h;
	h->data = t;
	t->foreign_request_maximize.notify = handle_foreign_request_maximize;
	wl_signal_add(&h->events.request_maximize, &t->foreign_request_maximize);
	t->foreign_request_minimize.notify = handle_foreign_request_minimize;
	wl_signal_add(&h->events.request_minimize, &t->foreign_request_minimize);
	t->foreign_request_activate.notify = handle_foreign_request_activate;
	wl_signal_add(&h->events.request_activate, &t->foreign_request_activate);
	t->foreign_request_fullscreen.notify = handle_foreign_request_fullscreen;
	wl_signal_add(&h->events.request_fullscreen, &t->foreign_request_fullscreen);
	t->foreign_request_close.notify = handle_foreign_request_close;
	wl_signal_add(&h->events.request_close, &t->foreign_request_close);
	t->foreign_destroy.notify = handle_foreign_destroy;
	wl_signal_add(&h->events.destroy, &t->foreign_destroy);

	struct wlr_box box = wm_toplevel_box(t);
	struct wlr_output *wo = server_output_for_box(s, &box);
	if (!wo) {
		struct polaris_output *po = server_primary_output(s);
		if (po)
			wo = po->wlr_output;
	}
	if (wo)
		wlr_foreign_toplevel_handle_v1_output_enter(h, wo);
	foreign_toplevel_sync(t);
}

void foreign_toplevel_unmap(struct polaris_toplevel *t) {
	if (!t || !t->foreign)
		return;
	struct wlr_foreign_toplevel_handle_v1 *h = t->foreign;
	foreign_cleanup(t);
	wlr_foreign_toplevel_handle_v1_destroy(h);
}
