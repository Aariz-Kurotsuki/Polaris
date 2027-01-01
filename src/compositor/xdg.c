#include "server.h"
#include "util.h"
#include "log.h"

#include <stdlib.h>
#include <string.h>

/* ------------------------------------------------------------------ decorations */

struct deco_ctx {
	struct wlr_xdg_toplevel_decoration_v1 *deco;
	struct wl_listener request_mode;
	struct wl_listener commit;
	struct wl_listener destroy;
	bool commit_attached;
	bool mode_sent;
	enum wlr_xdg_toplevel_decoration_v1_mode last_mode;
};

static bool deco_ready(struct deco_ctx *ctx) {
	if (!ctx || !ctx->deco || !ctx->deco->toplevel || !ctx->deco->toplevel->base)
		return false;
	return ctx->deco->toplevel->base->initialized;
}

static struct polaris_toplevel *deco_toplevel(struct deco_ctx *ctx) {
	if (!ctx || !ctx->deco || !ctx->deco->toplevel || !ctx->deco->toplevel->base)
		return NULL;
	return ctx->deco->toplevel->base->data;
}

/* True when the client's attached surface is larger than the window geometry it
 * declared: it draws its own decoration or shadow margins around the content.
 * GTK3 header-bar apps do this without binding xdg-decoration, so this is how
 * CSD is recognised automatically for clients that never ask for it. */
bool xdg_surface_has_csd_margins(struct wlr_xdg_surface *base) {
	if (!base || !base->surface || !wlr_surface_has_buffer(base->surface))
		return false;
	int sw = base->surface->current.width;
	int sh = base->surface->current.height;
	const struct wlr_box *g = &base->geometry;
	if (sw <= 0 || sh <= 0 || g->width <= 0 || g->height <= 0)
		return false;
	return sw > g->width || sh > g->height;
}

/* Explicit server-side requests (Qt, Electron, terminals) keep Polaris's title
 * bar. Explicit client-side requests and clients that draw CSD margins (GTK
 * header-bar apps) draw their own header, so Polaris hides its title bar.
 * Polaris shell apps always stay server-side (their title bars are hidden by
 * role). */
static enum wlr_xdg_toplevel_decoration_v1_mode deco_mode_for(struct deco_ctx *ctx) {
	if (!ctx || !ctx->deco)
		return WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
	struct polaris_toplevel *t = deco_toplevel(ctx);
	if (t && (t->is_bar || t->is_launcher || t->is_settings || t->is_panel ||
			t->is_desktop || t->is_clip || t->is_picker))
		return WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
	if (ctx->deco->requested_mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE)
		return WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
	if (ctx->deco->requested_mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE ||
			(ctx->deco->toplevel &&
			 xdg_surface_has_csd_margins(ctx->deco->toplevel->base)))
		return WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE;
	return WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_SERVER_SIDE;
}

static void deco_sync_csd(struct deco_ctx *ctx, enum wlr_xdg_toplevel_decoration_v1_mode mode) {
	struct polaris_toplevel *t = deco_toplevel(ctx);
	if (!t)
		return;
	bool want = (mode == WLR_XDG_TOPLEVEL_DECORATION_V1_MODE_CLIENT_SIDE);
	if (t->csd == want)
		return;
	t->csd = want;
	t->title_dirty = true;
	if (t->mapped) {
		wm_apply_geometry(t);
		if (t->server)
			server_notify_changed(t->server);
	}
}

/* Announce a mode only when it changes: set_mode schedules a configure, so
 * re-sending the same answer on every commit would spam the client. */
static void deco_push_mode(struct deco_ctx *ctx) {
	if (!ctx || !ctx->deco)
		return;
	/* wlroots 0.20 asserts surface->initialized inside set_mode ->
	 * schedule_configure. Until the toplevel's first commit has landed, the
	 * answer is staged and sent from deco_commit(). */
	if (!deco_ready(ctx))
		return;
	enum wlr_xdg_toplevel_decoration_v1_mode mode = deco_mode_for(ctx);
	bool changed = !ctx->mode_sent || ctx->last_mode != mode;
	if (changed) {
		ctx->mode_sent = true;
		ctx->last_mode = mode;
		wlr_xdg_toplevel_decoration_v1_set_mode(ctx->deco, mode);
	}
	deco_sync_csd(ctx, mode);
}

static void deco_apply(struct deco_ctx *ctx) {
	deco_push_mode(ctx);
}

static void deco_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct deco_ctx *ctx = wl_container_of(listener, ctx, commit);
	/* Clients that never call set_mode (GTK header-bar apps) only reveal their
	 * CSD margins once a buffer is attached, so re-check on each commit. */
	deco_push_mode(ctx);
}

static void deco_request_mode(struct wl_listener *listener, void *data) {
	(void)data;
	struct deco_ctx *ctx = wl_container_of(listener, ctx, request_mode);
	deco_apply(ctx);
}

static void deco_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct deco_ctx *ctx = wl_container_of(listener, ctx, destroy);
	if (ctx->commit_attached)
		wl_list_remove(&ctx->commit.link);
	wl_list_remove(&ctx->request_mode.link);
	wl_list_remove(&ctx->destroy.link);
	free(ctx);
}

void server_decoration_handle(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, new_decoration);
	(void)s;
	struct wlr_xdg_toplevel_decoration_v1 *deco = data;
	if (!deco)
		return;
	struct deco_ctx *ctx = xcalloc(1, sizeof(*ctx));
	if (!ctx)
		return;
	ctx->deco = deco;
	deco->data = ctx;
	struct polaris_toplevel *t = deco_toplevel(ctx);
	if (t)
		t->has_deco = true;
	ctx->request_mode.notify = deco_request_mode;
	wl_signal_add(&deco->events.request_mode, &ctx->request_mode);
	ctx->destroy.notify = deco_destroy;
	wl_signal_add(&deco->events.destroy, &ctx->destroy);
	if (deco->toplevel && deco->toplevel->base && deco->toplevel->base->surface) {
		ctx->commit.notify = deco_commit;
		wl_signal_add(&deco->toplevel->base->surface->events.commit, &ctx->commit);
		ctx->commit_attached = true;
	}
	deco_apply(ctx);
}

/* ------------------------------------------------------------------ layer shell (third-party clients) */

struct layer_ctx {
	struct polaris_server *server;
	struct wlr_layer_surface_v1 *ls;
	struct wlr_scene_layer_surface_v1 *scene;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener new_popup;
};

static struct wlr_scene_tree *layer_tree_for(struct polaris_server *s, uint32_t layer) {
	switch (layer) {
	case ZWLR_LAYER_SHELL_V1_LAYER_BACKGROUND:
		return s->layer_bg;
	case ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM:
		return s->layer_bottom;
	case ZWLR_LAYER_SHELL_V1_LAYER_TOP:
		return s->layer_top;
	case ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY:
	default:
		return s->layer_overlay;
	}
}

struct popup_constrain_ctx {
	struct polaris_server *server;
	struct wlr_box box;
	struct wlr_xdg_popup *popup;
	struct wlr_scene_tree *scene_tree;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener new_popup;
	bool commit_attached;
	bool done;
	bool counted; /* only bar-rooted popups pin the bar visible */
};

static void popup_constrain_destroy(struct wl_listener *listener, void *data);
static void popup_constrain_new_popup(struct wl_listener *listener, void *data);

static void popup_constrain_detach(struct popup_constrain_ctx *ctx) {
	if (ctx->commit_attached) {
		wl_list_remove(&ctx->commit.link);
		ctx->commit_attached = false;
	}
}

static void popup_constrain_apply(struct popup_constrain_ctx *ctx) {
	if (!ctx || ctx->done || !ctx->popup || !ctx->popup->base)
		return;
	if (!ctx->popup->base->initialized)
		return;
	ctx->done = true;
	popup_constrain_detach(ctx);
	if (ctx->box.width > 0 && ctx->box.height > 0)
		wlr_xdg_popup_unconstrain_from_box(ctx->popup, &ctx->box);
}

static void popup_constrain_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct popup_constrain_ctx *ctx = wl_container_of(listener, ctx, commit);
	popup_constrain_apply(ctx);
}

static void popup_constrain_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct popup_constrain_ctx *ctx = wl_container_of(listener, ctx, destroy);
	popup_constrain_detach(ctx);
	wl_list_remove(&ctx->new_popup.link);
	wl_list_remove(&ctx->destroy.link);
	if (ctx->server && ctx->counted)
		wm_bar_popup_delta(ctx->server, -1);
	free(ctx);
}

static void popup_constrain_new_popup(struct wl_listener *listener, void *data) {
	struct popup_constrain_ctx *ctx = wl_container_of(listener, ctx, new_popup);
	struct wlr_xdg_popup *child = data;
	if (!ctx || !child)
		return;
	server_popup_new_ex(ctx->server, child, &ctx->box, ctx->scene_tree, ctx->counted);
}

void server_popup_new_s(struct polaris_server *s, struct wlr_xdg_popup *popup, const struct wlr_box *root_box,
		struct wlr_scene_tree *parent_tree) {
	server_popup_new_ex(s, popup, root_box, parent_tree, false);
}

void server_popup_new_ex(struct polaris_server *s, struct wlr_xdg_popup *popup, const struct wlr_box *root_box,
		struct wlr_scene_tree *parent_tree, bool bar_owned) {
	if (!popup || !popup->base || !popup->base->surface || !root_box)
		return;
	if (root_box->width <= 0 || root_box->height <= 0)
		return;
	struct popup_constrain_ctx *ctx = xcalloc(1, sizeof(*ctx));
	if (!ctx)
		return;
	ctx->popup = popup;
	ctx->box = *root_box;
	ctx->server = s;
	ctx->counted = (s != NULL && bar_owned);
	if (ctx->counted)
		wm_bar_popup_delta(s, 1);
	/* Popups need their own scene node; parent it on the surface that owns
	 * the popup so wlroots positions it relative to that surface. */
	if (parent_tree)
		ctx->scene_tree = wlr_scene_xdg_surface_create(parent_tree, popup->base);
	ctx->destroy.notify = popup_constrain_destroy;
	wl_signal_add(&popup->base->events.destroy, &ctx->destroy);
	ctx->new_popup.notify = popup_constrain_new_popup;
	wl_signal_add(&popup->base->events.new_popup, &ctx->new_popup);
	if (popup->base->initialized) {
		popup_constrain_apply(ctx);
		return;
	}
	ctx->commit.notify = popup_constrain_commit;
	wl_signal_add(&popup->base->surface->events.commit, &ctx->commit);
	ctx->commit_attached = true;
}

static void layer_popup_new(struct wl_listener *listener, void *data) {
	struct layer_ctx *ctx = wl_container_of(listener, ctx, new_popup);
	struct wlr_xdg_popup *popup = data;
	if (!ctx || !ctx->ls || !popup)
		return;
	struct wlr_output *wo = ctx->ls->output;
	if (!wo) {
		struct polaris_output *po = server_primary_output(ctx->server);
		wo = po ? po->wlr_output : NULL;
	}
	if (!wo)
		return;
	struct wlr_box ob = server_output_box(ctx->server, wo);
	int lx = 0, ly = 0;
	if (ctx->scene && ctx->scene->tree)
		wlr_scene_node_coords(&ctx->scene->tree->node, &lx, &ly);
	struct wlr_box box = {
		.x = ob.x - lx, .y = ob.y - ly, .width = ob.width, .height = ob.height,
	};
	server_popup_new_s(ctx->server, popup, &box, ctx->scene ? ctx->scene->tree : NULL);
}

static void layer_configure(struct layer_ctx *ctx) {
	struct polaris_server *s = ctx->server;
	struct wlr_layer_surface_v1 *ls = ctx->ls;
	struct wlr_output *wo = ls->output;
	if (!wo) {
		struct polaris_output *po = server_primary_output(s);
		wo = po ? po->wlr_output : NULL;
	}
	if (!wo)
		return;
	struct wlr_box full = server_output_box(s, wo);
	struct wlr_box usable = full;
	int reserve = 0;
	if (wm_bar_mode_is_always(s)) {
		struct polaris_output *oo = server_output_of(s, wo);
		if (oo && server_output_has_bar(s, oo))
			reserve = server_bar_height_px(s);
	}
	const char *pos = s->config.bar_position;
	if (reserve > 0 && (strcmp(pos, "left") == 0 || strcmp(pos, "right") == 0)) {
		if (reserve < usable.width) {
			usable.width -= reserve;
			if (strcmp(pos, "left") == 0)
				usable.x += reserve;
		}
	} else if (reserve > 0 && reserve < usable.height) {
		usable.height -= reserve;
		if (server_bar_is_top(s))
			usable.y += reserve;
	}
	wlr_scene_layer_surface_v1_configure(ctx->scene, &full, &usable);
}

static void layer_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct layer_ctx *ctx = wl_container_of(listener, ctx, commit);
	if (!ctx || !ctx->ls || !ctx->ls->surface)
		return;
	if (ctx->ls->initial_commit) {
		layer_configure(ctx);
		return;
	}
	if (ctx->ls->surface->mapped)
		server_notify_changed(ctx->server);
}

static void layer_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct layer_ctx *ctx = wl_container_of(listener, ctx, destroy);
	if (ctx->ls && ctx->ls->surface)
		wl_list_remove(&ctx->commit.link);
	wl_list_remove(&ctx->new_popup.link);
	wl_list_remove(&ctx->destroy.link);
	if (ctx->ls)
		ctx->ls->data = NULL;
	free(ctx);
}

static void handle_new_layer_surface(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, new_layer_surface);
	struct wlr_layer_surface_v1 *ls = data;
	if (!ls)
		return;
	struct layer_ctx *ctx = xcalloc(1, sizeof(*ctx));
	if (!ctx)
		return;
	ctx->server = s;
	ctx->ls = ls;
	ls->data = ctx;
	struct wlr_scene_tree *tree = layer_tree_for(s, ls->pending.layer);
	ctx->scene = wlr_scene_layer_surface_v1_create(tree, ls);
	if (!ctx->scene) {
		LOG_WARN("layer surface: failed to create scene node");
		free(ctx);
		ls->data = NULL;
		wlr_layer_surface_v1_destroy(ls);
		return;
	}
	ctx->commit.notify = layer_commit;
	wl_signal_add(&ls->surface->events.commit, &ctx->commit);
	ctx->new_popup.notify = layer_popup_new;
	wl_signal_add(&ls->events.new_popup, &ctx->new_popup);
	ctx->destroy.notify = layer_destroy;
	wl_signal_add(&ls->events.destroy, &ctx->destroy);
}

/* ------------------------------------------------------------------ xdg shell */

static void handle_new_xdg_toplevel(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, new_xdg_toplevel);
	struct wlr_xdg_toplevel *xdg = data;
	if (!s || !xdg)
		return;
	wm_toplevel_create(s, xdg);
}

void server_xdg_init(struct polaris_server *s) {
	if (!s)
		return;
	s->xdg_shell = wlr_xdg_shell_create(s->display, 6);
	if (!s->xdg_shell) {
		LOG_WARN("xdg-shell v6 unavailable, falling back");
		s->xdg_shell = wlr_xdg_shell_create(s->display, 3);
	}
	if (s->xdg_shell) {
		s->new_xdg_toplevel.notify = handle_new_xdg_toplevel;
		wl_signal_add(&s->xdg_shell->events.new_toplevel, &s->new_xdg_toplevel);
	} else {
		LOG_ERR("failed to create xdg-shell");
	}

	s->layer_shell = wlr_layer_shell_v1_create(s->display, 4);
	if (s->layer_shell) {
		s->new_layer_surface.notify = handle_new_layer_surface;
		wl_signal_add(&s->layer_shell->events.new_surface, &s->new_layer_surface);
	}

	s->xdg_output_mgr = wlr_xdg_output_manager_v1_create(s->display, s->output_layout);
	s->screencopy_mgr = wlr_screencopy_manager_v1_create(s->display);
	if (!s->screencopy_mgr)
		LOG_WARN("failed to create wlr-screencopy manager");
	s->foreign_mgr = wlr_foreign_toplevel_manager_v1_create(s->display);
	if (!s->foreign_mgr)
		LOG_WARN("failed to create wlr-foreign-toplevel manager");
}

void server_popup_new(struct wlr_xdg_popup *popup, const struct wlr_box *root_box,
		struct wlr_scene_tree *parent_tree) {
	server_popup_new_s(NULL, popup, root_box, parent_tree);
}
