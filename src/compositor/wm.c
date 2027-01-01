#include "server.h"
#include "util.h"
#include "log.h"

#include <linux/input-event-codes.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <wlr/util/edges.h>
#include <wlr/xwayland.h>

static int64_t mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ helpers */

static void wm_focus_rise_cancel(struct polaris_server *s);
static void wm_focus_rise_forget(struct polaris_server *s, struct polaris_toplevel *t);
static void wm_focus_raise_now(struct polaris_toplevel *t);

/* ------------------------------------------------------------------ configure helpers
 * wlroots 0.20 requires the surface to be "initialized" (after the client's first,
 * buffer-less commit) before any configure is scheduled. All xdg setters go through
 * these helpers so early calls (client requests before the initial commit, or our own
 * pre-map arrangement) are simply replayed from issue_initial_configure() on commit. */

static bool toplevel_ready(struct polaris_toplevel *t) {
	return t && t->xdg && t->xdg->base && t->xdg->base->initialized;
}

static bool toplevel_x11(struct polaris_toplevel *t) {
	return t && t->is_x11 && t->xsurface;
}

static struct wlr_surface *toplevel_surface(struct polaris_toplevel *t) {
	if (!t)
		return NULL;
	if (t->is_x11)
		return (t->xsurface && t->xsurface->surface) ? t->xsurface->surface : NULL;
	if (t->xdg && t->xdg->base)
		return t->xdg->base->surface;
	return NULL;
}

const char *wm_toplevel_app_id(struct polaris_toplevel *t) {
	if (!t)
		return "";
	if (t->is_bar)
		return "polaris-bar";
	if (t->is_launcher)
		return "polaris-launcher";
	if (t->is_settings)
		return "polaris-settings";
	if (t->is_clip)
		return "polaris-clip";
	if (t->is_picker)
		return "polaris-wallpaper";
	if (t->is_panel)
		return "polaris-panel";
	if (t->is_desktop)
		return "polaris-desktop";
	if (t->xdg)
		return t->xdg->app_id ? t->xdg->app_id : "";
	if (t->xsurface) {
		if (t->xsurface->class && t->xsurface->class[0])
			return t->xsurface->class;
		if (t->xsurface->instance && t->xsurface->instance[0])
			return t->xsurface->instance;
		return "xwayland";
	}
	return "";
}

static void toplevel_set_size_g(struct polaris_toplevel *t, int w, int h) {
	if (toplevel_ready(t))
		wlr_xdg_toplevel_set_size(t->xdg, w, h);
}
static void toplevel_set_tiled_g(struct polaris_toplevel *t, uint32_t edges) {
	if (toplevel_ready(t))
		wlr_xdg_toplevel_set_tiled(t->xdg, edges);
}
static void toplevel_set_maximized_g(struct polaris_toplevel *t, bool on) {
	if (toplevel_x11(t)) {
		wlr_xwayland_surface_set_maximized(t->xsurface, on, on);
		return;
	}
	if (toplevel_ready(t))
		wlr_xdg_toplevel_set_maximized(t->xdg, on);
}
static void toplevel_set_fullscreen_g(struct polaris_toplevel *t, bool on) {
	if (toplevel_x11(t)) {
		wlr_xwayland_surface_set_fullscreen(t->xsurface, on);
		return;
	}
	if (toplevel_ready(t))
		wlr_xdg_toplevel_set_fullscreen(t->xdg, on);
}
static void toplevel_set_activated_g(struct polaris_toplevel *t, bool on) {
	if (toplevel_x11(t)) {
		if (t->xsurface->surface)
			wlr_xwayland_surface_activate(t->xsurface, on);
		return;
	}
	if (toplevel_ready(t))
		wlr_xdg_toplevel_set_activated(t->xdg, on);
}
static void toplevel_set_suspended_g(struct polaris_toplevel *t, bool on) {
	if (toplevel_x11(t)) {
		wlr_xwayland_surface_set_minimized(t->xsurface, on);
		return;
	}
	if (toplevel_ready(t))
		wlr_xdg_toplevel_set_suspended(t->xdg, on);
}
static void toplevel_set_resizing_g(struct polaris_toplevel *t, bool on) {
	if (toplevel_ready(t))
		wlr_xdg_toplevel_set_resizing(t->xdg, on);
}
/* Do not echo xdg->parent back through wlr_xdg_toplevel_set_parent(): that
 * emits xdg->events.set_parent again and recurses without bound. The client
 * owns the parent relationship; we only react to the event. */
static void toplevel_schedule_configure(struct polaris_toplevel *t) {
	if (toplevel_ready(t))
		wlr_xdg_surface_schedule_configure(t->xdg->base);
}

static struct polaris_output *toplevel_output(struct polaris_toplevel *t) {
	struct polaris_server *s = t->server;
	struct wlr_output *wo = server_output_for_box(s, &t->geom);
	return wo ? server_output_of(s, wo) : server_primary_output(s);
}

static struct polaris_toplevel *topmost_in_workspace(struct polaris_server *s, int ws, struct polaris_toplevel *skip);

static uint32_t snap_edges(int zone) {
	switch (zone) {
	case SNAP_LEFT: return WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT;
	case SNAP_RIGHT: return WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT;
	case SNAP_TOP: return WLR_EDGE_TOP | WLR_EDGE_LEFT | WLR_EDGE_RIGHT;
	case SNAP_BOTTOM: return WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT;
	case SNAP_TOPLEFT: return WLR_EDGE_TOP | WLR_EDGE_LEFT;
	case SNAP_TOPRIGHT: return WLR_EDGE_TOP | WLR_EDGE_RIGHT;
	case SNAP_BOTTOMLEFT: return WLR_EDGE_BOTTOM | WLR_EDGE_LEFT;
	case SNAP_BOTTOMRIGHT: return WLR_EDGE_BOTTOM | WLR_EDGE_RIGHT;
	default: return 0;
	}
}

/* Effective state limits. For xdg-shell the min/max size covers the client
 * window geometry (CSD included, server-side title bar excluded); X11 size
 * hints likewise describe the client window, so both are content sizes. */
static void toplevel_size_limits(const struct polaris_toplevel *t,
		int *min_w, int *min_h, int *max_w, int *max_h) {
	int minw = 0, minh = 0, maxw = 0, maxh = 0;
	if (t && t->xdg) {
		const struct wlr_xdg_toplevel_state *st = &t->xdg->current;
		minw = st->min_width;
		minh = st->min_height;
		maxw = st->max_width;
		maxh = st->max_height;
	} else if (t && t->is_x11 && t->xsurface && t->xsurface->size_hints) {
		const xcb_size_hints_t *h = t->xsurface->size_hints;
		if (h->flags & XCB_ICCCM_SIZE_HINT_P_MIN_SIZE) {
			minw = h->min_width;
			minh = h->min_height;
		}
		if (h->flags & XCB_ICCCM_SIZE_HINT_P_MAX_SIZE) {
			maxw = h->max_width;
			maxh = h->max_height;
		}
	}
	if (minw < 0)
		minw = 0;
	if (minh < 0)
		minh = 0;
	if (maxw < 0)
		maxw = 0;
	if (maxh < 0)
		maxh = 0;
	/* Ignore nonsensical bounds (e.g. INT32_MAX from toolkits) and max
	 * smaller than the matching minimum. */
	if (maxw > 32767)
		maxw = 0;
	if (maxh > 32767)
		maxh = 0;
	if (maxw > 0 && maxw < minw)
		maxw = 0;
	if (maxh > 0 && maxh < minh)
		maxh = 0;
	if (min_w)
		*min_w = minw;
	if (min_h)
		*min_h = minh;
	if (max_w)
		*max_w = maxw;
	if (max_h)
		*max_h = maxh;
}

/* Height of the compositor title bar that would be shown for an outer width. */
static int toplevel_title_height_for(const struct polaris_toplevel *t, int outer_width) {
	if (!t || !t->server)
		return 0;
	struct polaris_server *s = t->server;
	bool show = false;
	if (!s->config.window_titlebar || t->csd || t->hide_titlebar || t->fullscreen)
		show = false;
	else if (t->maximized)
		show = true;
	else if (t->tiled && !t->floating)
		show = false;
	else
		show = true;
	if (!show)
		return 0;
	int th = titlebar_height(s);
	if (outer_width < 3 * th + 20)
		return 0;
	return th;
}

/* Clamp outer frame geometry (title bar included) to the client's content
 * min/max limits. */
static void toplevel_clamp_outer(const struct polaris_toplevel *t, int *w, int *h) {
	if (!t || !w || !h)
		return;
	int minw = 0, minh = 0, maxw = 0, maxh = 0;
	toplevel_size_limits(t, &minw, &minh, &maxw, &maxh);
	if (*w < 1)
		*w = 1;
	if (*h < 1)
		*h = 1;
	if (minw > 0 && *w < minw)
		*w = minw;
	if (maxw > 0 && *w > maxw)
		*w = maxw;
	int th = toplevel_title_height_for(t, *w);
	int ch = *h - th;
	if (ch < 1)
		ch = 1;
	if (minh > 0 && ch < minh)
		ch = minh;
	if (maxh > 0 && ch > maxh)
		ch = maxh;
	*h = ch + th;
}

/* Outer min/max frame size for interactive edge resizing (0 = unbounded). */
void wm_toplevel_resize_limits(const struct polaris_toplevel *t,
		int *min_w, int *min_h, int *max_w, int *max_h) {
	int minw = 0, minh = 0, maxw = 0, maxh = 0;
	if (t)
		toplevel_size_limits(t, &minw, &minh, &maxw, &maxh);
	int th = t ? t->title_offset : 0;
	int ominw = minw > 120 ? minw : 120;
	int ominh = (minh > 0 ? minh + th : 0);
	if (ominh < 80)
		ominh = 80;
	int omaxw = maxw;
	int omaxh = maxh > 0 ? maxh + th : 0;
	if (omaxw > 0 && omaxw < ominw)
		omaxw = ominw;
	if (omaxh > 0 && omaxh < ominh)
		omaxh = ominh;
	if (min_w)
		*min_w = ominw;
	if (min_h)
		*min_h = ominh;
	if (max_w)
		*max_w = omaxw;
	if (max_h)
		*max_h = omaxh;
}

struct wlr_box wm_toplevel_box(struct polaris_toplevel *t) {
	if (!t)
		return (struct wlr_box){0};
	struct polaris_server *s = t->server;
	struct polaris_output *po = toplevel_output(t);
	struct wlr_output *wo = po ? po->wlr_output : NULL;
	if (t->is_bar) {
		/* The bar surface spans its output's width and includes the transparent
		 * tooltip strip on the inner side; it is flush with the output edge. */
		struct polaris_output *bpo = server_bar_output(s, t);
		struct wlr_output *bwo = bpo ? bpo->wlr_output : NULL;
		if (!bwo)
			return (struct wlr_box){0};
		struct wlr_box ob = server_output_box(s, bwo);
		int h = s->bar_height_px > 0 ? s->bar_height_px : t->bar_h;
		if (h < 8)
			h = 8;
		const char *pos = server_toplevel_bar_edge(s, t);
		if (strcmp(pos, "left") == 0 || strcmp(pos, "right") == 0) {
			int bx = strcmp(pos, "left") == 0 ? ob.x : ob.x + ob.width - h;
		{ struct polaris_bar *bslot = server_bar_slot_for_toplevel(s, t); int off = (bslot && !bslot->hidden) ? bslot->vis_offset : 0; if (off) bx += (strcmp(pos, "left") == 0 ? -off : off); }
			return (struct wlr_box){ .x = bx, .y = ob.y, .width = h,
				.height = ob.height };
		}
		int tip = h >= 12 ? server_bar_tip_px(s) : 0;
		int sh = h + tip;
		int by = server_bar_edge_is_top(pos) ? ob.y : ob.y + ob.height - sh;
		{ struct polaris_bar *bslot = server_bar_slot_for_toplevel(s, t); int off = (bslot && !bslot->hidden) ? bslot->vis_offset : 0; if (off) by += (server_bar_edge_is_top(pos) ? -off : off); }
		return (struct wlr_box){ .x = ob.x, .y = by, .width = ob.width,
			.height = sh };
	}
	if (t->fullscreen && wo)
		return server_output_box(s, wo);
	if (t->maximized && wo)
		return server_work_area(s, wo);
	if (t->tiled && !t->floating)
		return t->tile_geom;
	return t->geom;
}

/* Resize borders for a normal floating window at output coordinates lx/ly.
 * The outer top border stays grabbable across the titlebar (except over the
 * window buttons) so a window with a Polaris title bar can be resized from
 * above; the right border inside the titlebar is left to the buttons, and the
 * other borders are always grabbable. */
uint32_t wm_toplevel_edges_at(struct polaris_toplevel *t, double lx, double ly) {
	if (!t || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop ||
		t->override_redirect || !t->floating || t->fullscreen)
		return 0;
	struct wlr_box b = wm_toplevel_box(t);
	if (b.width <= 0 || b.height <= 0)
		return 0;
	if (lx < b.x || lx >= b.x + b.width || ly < b.y || ly >= b.y + b.height)
		return 0;
	int bd = POLARIS_BORDER_GRAB;
	bool in_title = t->title_offset > 0 && ly < b.y + t->title_offset;
	uint32_t edges = 0;
	if (lx < b.x + bd)
		edges |= WLR_EDGE_LEFT;
	else if (!in_title && lx >= b.x + b.width - bd)
		edges |= WLR_EDGE_RIGHT;
	if (ly < b.y + bd) {
		bool top_ok = !in_title;
		if (in_title) {
			int order[3];
			int nbtn = titlebar_button_order(t->server ? &t->server->config : NULL, order);
			int tw = t->title_w > 0 ? t->title_w : b.width;
			top_ok = nbtn <= 0 || lx < b.x + tw - nbtn * t->title_offset;
		}
		if (top_ok)
			edges |= WLR_EDGE_TOP;
	}
	if (ly >= b.y + b.height - bd)
		edges |= WLR_EDGE_BOTTOM;
	return edges;
}

/* Hit-test a window frame (including titlebar and borders that have no client
 * surface under the pointer). Falls back to the topmost visible window on the
 * current workspace whose outer box contains the point. */
struct polaris_toplevel *wm_toplevel_frame_at(struct polaris_server *s, double lx, double ly,
		uint32_t *edges_out) {
	if (edges_out)
		*edges_out = 0;
	if (!s)
		return NULL;
	struct wlr_surface *surface = NULL;
	double sx = 0, sy = 0;
	struct polaris_toplevel *t = wm_toplevel_at(s, lx, ly, &surface, &sx, &sy);
	if (t && (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop))
		return t;
	if (!t) {
		struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
		struct polaris_toplevel *it;
		wl_list_for_each_reverse(it, &ws->windows, ws_link) {
			if (!it->mapped || !it->visible || it->minimized || it->is_bar ||
				it->is_launcher || it->is_panel || it->is_desktop)
				continue;
			struct wlr_box b = wm_toplevel_box(it);
			if (lx >= b.x && lx < b.x + b.width && ly >= b.y && ly < b.y + b.height) {
				t = it;
				break;
			}
		}
	}
	if (t && edges_out)
		*edges_out = wm_toplevel_edges_at(t, lx, ly);
	return t;
}

/* client_content is true when t->geom still holds the size the client asked
 * for (its initial buffer / xdg window geometry), which excludes the
 * server-side title bar added to the frame here. Other callers pass an
 * already-outer geometry. */
static void cascade_geom(struct polaris_server *s, struct polaris_toplevel *t,
		bool client_content) {
	struct polaris_output *po = server_primary_output(s);
	struct wlr_box wa = po ? server_work_area(s, po->wlr_output)
		: (struct wlr_box){0, 0, 1280, 800};
	if (client_content) {
		int th = toplevel_title_height_for(t, t->geom.width);
		if (th > 0)
			t->geom.height += th;
	}
	int n = 0;
	struct polaris_toplevel *o;
	wl_list_for_each(o, &s->toplevels, link) {
		if (o != t && o->mapped && !o->is_bar && !o->is_launcher &&
			!o->is_panel && !o->is_desktop &&
			o->workspace == t->workspace)
			n++;
	}
	int maxw = wa.width - 20;
	int maxh = wa.height - 20;
	if (t->geom.width < 120 || t->geom.width > maxw)
		t->geom.width = maxw > 800 ? 800 : maxw;
	if (t->geom.height < 80 || t->geom.height > maxh)
		t->geom.height = maxh > 560 ? 560 : maxh;
	if (t->geom.width < 1)
		t->geom.width = 1;
	if (t->geom.height < 1)
		t->geom.height = 1;
	toplevel_clamp_outer(t, &t->geom.width, &t->geom.height);
	bool centered = strcmp(s->config.new_window_placement, "center") == 0;
	int step = 28;
	int ox = wa.x + (wa.width - t->geom.width) / 2 - (centered ? 0 : 2 * step);
	int oy = wa.y + (wa.height - t->geom.height) / 2 - (centered ? 0 : 2 * step);
	int k = centered ? 0 : n % 6;
	t->geom.x = ox + k * step;
	t->geom.y = oy + k * step;
	if (t->geom.x < wa.x)
		t->geom.x = wa.x;
	if (t->geom.y < wa.y)
		t->geom.y = wa.y;
	if (t->geom.x + t->geom.width > wa.x + wa.width)
		t->geom.x = wa.x + wa.width - t->geom.width;
	if (t->geom.y + t->geom.height > wa.y + wa.height)
		t->geom.y = wa.y + wa.height - t->geom.height;
	if (t->geom.x < wa.x)
		t->geom.x = wa.x;
	if (t->geom.y < wa.y)
		t->geom.y = wa.y;
}

/* ------------------------------------------------------------------ geometry */

bool server_bar_is_top(struct polaris_server *s) {
	return s && strcmp(s->config.bar_position, "top") == 0;
}

int server_bar_tip_px(struct polaris_server *s) {
	double sc = s ? s->config.ui_scale : 1.0;
	if (sc < 0.5)
		sc = 0.5;
	if (sc > 2.0)
		sc = 2.0;
	int t = (int)lround(28.0 * sc);
	if (t < 12)
		t = 12;
	return t;
}

/* Effective start-menu style shared with polaris-launcher: "auto" uses Nova
 * when the taskbar is at the bottom (menu attached above/near the start
 * button) and Orbit otherwise (floating centred launcher). */
static bool start_menu_is_nova(const struct polaris_server *s) {
	if (!s)
		return false;
	if (strcmp(s->config.start_menu_style, "nova") == 0)
		return true;
	if (strcmp(s->config.start_menu_style, "orbit") == 0)
		return false;
	return strcmp(s->config.bar_position, "bottom") == 0;
}

bool wm_bar_start_rect(struct polaris_server *s, struct wlr_box *out) {
	if (!s || !out)
		return false;
	struct polaris_bar *slot = server_bar_primary_slot(s);
	if (!slot || !slot->has_start_anchor || !slot->toplevel ||
			!slot->toplevel->mapped || slot->start_w <= 0 || slot->start_h <= 0)
		return false;
	struct wlr_box bb = wm_toplevel_box(slot->toplevel);
	if (bb.width <= 0 || bb.height <= 0)
		return false;
	struct wlr_box r = {
		.x = bb.x + slot->start_x,
		.y = bb.y + slot->start_y,
		.width = slot->start_w,
		.height = slot->start_h,
	};
	if (r.width <= 0 || r.height <= 0)
		return false;
	*out = r;
	return true;
}

static struct wlr_box launcher_geometry(struct polaris_server *s, struct wlr_box from_client) {
	(void)from_client;
	double sc = s->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	bool nova = s->launcher_menu && start_menu_is_nova(s);
	/* Nova start menu (Menu 11 layout, default): compact two-column card
	 * (search, pinned grid, recent and all-apps columns, user/power footer).
	 * Orbit floats centred; the compact apps launcher keeps 620x400. */
	int w = nova ? (int)lround(640.0 * sc) : (int)lround(620.0 * sc);
	int h = nova ? (int)lround(440.0 * sc)
		: (int)lround((s->launcher_menu ? 480.0 : 400.0) * sc);
	struct polaris_output *po = server_primary_output(s);
	struct wlr_box ob = po ? server_output_box(s, po->wlr_output)
		: (struct wlr_box){0, 0, 1280, 800};
	struct wlr_box wa = po ? server_overlay_area(s, po->wlr_output) : ob;
	/* Fit inside the work area (not just the output): at a large ui_scale
	 * the menu would otherwise overlap the taskbar or run off the edge. */
	if (wa.width > 20 && w > wa.width - 20)
		w = wa.width - 20;
	if (wa.height > 20 && h > wa.height - 20)
		h = wa.height - 20;
	if (ob.width > 20 && w > ob.width - 20)
		w = ob.width - 20;
	if (ob.height > 20 && h > ob.height - 20)
		h = ob.height - 20;
	if (w < 200)
		w = 200;
	if (h < 120)
		h = 120;
	if (nova) {
		/* Attach to the start button along the bar edge: horizontally centred
		 * over the real button for top/bottom bars, and vertically centred on it
		 * for side bars. Clamp to the work area so the card stops at the screen
		 * border when the start button/icon sits near an edge and never overlaps
		 * the taskbar. Without a reported button rect, fall back to the bar-edge
		 * corner. */
		int margin = (int)lround(8.0 * sc);
		const char *pos = s->config.bar_position;
		bool vertical = strcmp(pos, "left") == 0 || strcmp(pos, "right") == 0;
		struct wlr_box start = {0};
		bool have_start = wm_bar_start_rect(s, &start);
		int x = wa.x + margin;
		int y = wa.y + wa.height - h - margin;
		if (vertical) {
			if (strcmp(pos, "right") == 0)
				x = wa.x + wa.width - w - margin;
			if (have_start)
				y = start.y + start.height / 2 - h / 2;
		} else {
			if (strcmp(pos, "top") == 0)
				y = wa.y + margin;
			if (have_start)
				x = start.x + start.width / 2 - w / 2;
		}
		if (x < wa.x)
			x = wa.x;
		if (y < wa.y)
			y = wa.y;
		if (x + w > wa.x + wa.width)
			x = wa.x + wa.width - w;
		if (y + h > wa.y + wa.height)
			y = wa.y + wa.height - h;
		if (x < wa.x)
			x = wa.x;
		if (y < wa.y)
			y = wa.y;
		return (struct wlr_box){ .x = x, .y = y, .width = w, .height = h };
	}
	/* Orbit: float centred in the work area so the taskbar never covers it. */
	return (struct wlr_box){
		.x = wa.x + (wa.width - w) / 2,
		.y = wa.y + (wa.height - h) / 2,
		.width = w,
		.height = h,
	};
}

/* Panels (quick settings, calendar, notifications, docked clipboard) are anchored
 * to the bottom-right corner of the work area, just above the taskbar (or below a
 * top taskbar). */
static struct wlr_box panel_geometry(struct polaris_server *s, struct wlr_box from_client) {
	double sc = s->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	int w = from_client.width > 0 ? from_client.width : (int)lround(380.0 * sc);
	int h = from_client.height > 0 ? from_client.height : (int)lround(440.0 * sc);
	struct polaris_output *po = server_primary_output(s);
	if (!po)
		return (struct wlr_box){0, 0, w, h};
	struct wlr_box wa = server_overlay_area(s, po->wlr_output);
	int margin = (int)lround(8.0 * sc);
	if (w > wa.width - 2 * margin)
		w = wa.width - 2 * margin;
	if (h > wa.height - 2 * margin)
		h = wa.height - 2 * margin;
	if (w < 160)
		w = 160;
	if (h < 120)
		h = 120;
	int x = wa.x + wa.width - w - margin;
	int y = wa.y + wa.height - h - margin;
	if (x < wa.x)
		x = wa.x;
	if (y < wa.y)
		y = wa.y;
	return (struct wlr_box){ .x = x, .y = y, .width = w, .height = h };
}

static struct wlr_box desktop_geometry(struct polaris_server *s) {
	struct polaris_output *po = s ? server_primary_output(s) : NULL;
	if (po && po->wlr_output)
		return server_overlay_area(s, po->wlr_output);
	return (struct wlr_box){0, 0, 1280, 800};
}

#define POLARIS_FX_WINDOW_RADIUS 10.0
#define POLARIS_FX_CARD_RADIUS 12.0

static double fx_ui_scale(const struct polaris_server *s) {
	double sc = s ? s->config.ui_scale : 1.0;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

/* Effective scene opacity for a toplevel (shell UI stays opaque; normal windows
 * follow window_transparency / per-window rules). */
static float toplevel_opacity_value(const struct polaris_toplevel *t) {
	if (!t || !t->server)
		return 1.0f;
	const struct polaris_server *s = t->server;
	if (t->fullscreen && s->config.window_solid_fullscreen)
		return 1.0f;
	float opacity = 1.0f;
	if (!t->override_redirect && !t->is_bar && !t->is_launcher && !t->is_panel &&
			!t->is_desktop && !t->is_settings && !t->is_picker && !t->is_clip) {
		if (t->rule_opacity >= 0) {
			opacity = (float)t->rule_opacity / 100.0f;
		} else if (t->rule_transparency >= 0) {
			opacity = (float)(1.0 - (double)t->rule_transparency / 100.0);
		} else {
			int pct = s->config.window_transparency;
			if (pct < 0)
				pct = 0;
			if (pct > 80)
				pct = 80;
			opacity = (float)(1.0 - (double)pct / 100.0);
		}
	}
	return opacity;
}

static int toplevel_fx_radius(const struct polaris_toplevel *t) {
	if (!t || t->fx_glass)
		return 0;
	if (t->is_desktop || t->is_bar)
		return 0;
	int r = t->server ? t->server->config.window_radius : 10;
	if (r < 0)
		r = 0;
	if (r > 32)
		r = 32;
	double sc = fx_ui_scale(t->server);
	return (int)lround((double)r * sc);
}

static bool toplevel_blur_enabled(const struct polaris_toplevel *t) {
	if (!t || !t->server)
		return false;
	if (t->fullscreen && t->server->config.window_solid_fullscreen)
		return false;
	if (t->is_desktop || t->override_redirect)
		return false;
	/* Shell surfaces use the independent shell glass/blur settings and are
	 * never affected by the window glass switch or per-window rules. */
	if (t->is_bar || t->is_launcher || t->is_panel || t->is_picker ||
			t->is_settings || t->fx_glass) {
		if (!pshell_config_blur(&t->server->config))
			return false;
		if (t->is_bar)
			return true;
		return t->fx_mask != NULL;
	}
	/* Per-window rules win over the global window glass switch; "blur=on" can give
	 * an opaque window a blurred backdrop, "blur=off" disables an otherwise
	 * blurred translucent one. */
	if (t->rule_blur == 0)
		return false;
	if (t->rule_blur == 1)
		return t->fx_blur != NULL;
	if (!t->server->config.glass)
		return false;
	if (t->fx_glass)
		return t->fx_mask != NULL;
	return toplevel_opacity_value(t) < 0.999f;
}

static bool toplevel_shadow_enabled(const struct polaris_toplevel *t) {
	if (!t || !t->server || t->is_desktop || t->is_bar || t->override_redirect)
		return false;
	if (t->fullscreen)
		return false;
	if (t->fx_glass)
		return true;
	if (!t->server->config.window_shadows)
		return false;
	return t->floating && !t->maximized;
}

static void wm_toplevel_fx_update_enabled(struct polaris_toplevel *t) {
	if (!t)
		return;
	if (t->fx_blur)
		wlr_scene_node_set_enabled(&t->fx_blur->node, toplevel_blur_enabled(t));
	if (t->fx_shadow)
		wlr_scene_node_set_enabled(&t->fx_shadow->node, toplevel_shadow_enabled(t));
}

/* Keep effects beside the frame content, clipped to the same rounded shape. */
static void wm_toplevel_fx_sync(struct polaris_toplevel *t, int w, int h) {
	if (!t || (!t->fx_blur && !t->fx_shadow))
		return;
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	int radius = toplevel_fx_radius(t);
	if (radius < 0)
		radius = 0;
	/* Normal windows blur the full rounded frame (title bar included) so a
	 * translucent title bar matches the body. Shell glass clients keep their
	 * client-drawn alpha and are shaped by their transparency mask instead. */
	struct fx_corner_radii bc = radius > 0 ? corner_radii_all(radius)
		: corner_radii_none();
	fx_blur_sync_corners(t->fx_blur, 0, 0, w, h, bc);
	int srad = t->fx_glass ? (int)lround(POLARIS_FX_CARD_RADIUS * fx_ui_scale(t->server)) : radius;
	fx_shadow_sync(t->fx_shadow, 0, 0, w, h, srad, 0.0f);
	wm_toplevel_fx_update_enabled(t);
}

struct fx_corner_data {
	struct fx_corner_radii corners;
};

static void fx_set_corners_cb(struct wlr_scene_buffer *buffer, int sx, int sy, void *data) {
	(void)sx;
	(void)sy;
	struct fx_corner_data *d = data;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(buffer);
	if (!ss)
		return;
	if (wlr_subsurface_try_from_wlr_surface(ss->surface))
		return;
	wlr_scene_buffer_set_corner_radii(buffer, d->corners);
}

static void wm_toplevel_fx_apply_corners(struct polaris_toplevel *t) {
	if (!t)
		return;
	int radius = toplevel_fx_radius(t);
	if (t->titlebar) {
		struct fx_corner_radii tc = t->title_offset > 0 && radius > 0
			? corner_radii_top(radius) : corner_radii_none();
		wlr_scene_buffer_set_corner_radii(t->titlebar, tc);
	}
	if (!t->scene_tree)
		return;
	struct fx_corner_data d;
	if (radius > 0)
		d.corners = t->title_offset > 0 ? corner_radii_bottom(radius)
			: corner_radii_all(radius);
	else
		d.corners = corner_radii_none();
	wlr_scene_node_for_each_buffer(&t->scene_tree->node, fx_set_corners_cb, &d);
}

static void toplevel_border_color(const struct polaris_toplevel *t, float color[4]) {
	double c[4] = { 0.5, 0.5, 0.5, 1.0 };
	if (t && t->server)
		ptheme_rgba(t->server->theme.border, &c[0], &c[1], &c[2], &c[3]);
	for (int i = 0; i < 4; i++)
		color[i] = (float)c[i];
}

static void wm_toplevel_borders_create(struct polaris_toplevel *t) {
	if (!t || !t->frame_tree || !t->server)
		return;
	float col[4];
	toplevel_border_color(t, col);
	for (int i = 0; i < 4; i++) {
		t->fx_border[i] = wlr_scene_rect_create(t->frame_tree, 1, 1, col);
		if (!t->fx_border[i])
			continue;
		t->fx_border[i]->accepts_input = false;
		wlr_scene_node_set_enabled(&t->fx_border[i]->node, false);
		wlr_scene_node_raise_to_top(&t->fx_border[i]->node);
	}
}

static void wm_toplevel_border_sync(struct polaris_toplevel *t, int w, int h) {
	if (!t || !t->fx_border[0])
		return;
	const struct polaris_server *s = t->server;
	bool on = s && s->config.window_borders && !t->fx_glass &&
		!t->is_bar && !t->is_desktop && !t->is_panel && !t->is_launcher &&
		!t->override_redirect && !t->fullscreen && w > 2 && h > 2;
	for (int i = 0; i < 4; i++)
		wlr_scene_node_set_enabled(&t->fx_border[i]->node, on);
	if (!on)
		return;
	int r = toplevel_fx_radius(t);
	if (r > w / 2)
		r = w / 2;
	if (r > h / 2)
		r = h / 2;
	int hlen = w - 2 * r;
	if (hlen < 1)
		hlen = 1;
	int vlen = h - 2 * r;
	if (vlen < 1)
		vlen = 1;
	/* top, bottom, left, right; corners are left to the rounded frame shape. */
	wlr_scene_rect_set_size(t->fx_border[0], hlen, 1);
	wlr_scene_node_set_position(&t->fx_border[0]->node, r, 0);
	wlr_scene_rect_set_size(t->fx_border[1], hlen, 1);
	wlr_scene_node_set_position(&t->fx_border[1]->node, r, h - 1);
	wlr_scene_rect_set_size(t->fx_border[2], 1, vlen);
	wlr_scene_node_set_position(&t->fx_border[2]->node, 0, r);
	wlr_scene_rect_set_size(t->fx_border[3], 1, vlen);
	wlr_scene_node_set_position(&t->fx_border[3]->node, w - 1, r);
}

/* Short open fade: config.window_animation_ms with a quadratic ease-out. The
 * timer only exists while a freshly mapped window is fading in. */
static float toplevel_anim_factor(const struct polaris_toplevel *t) {
	if (!t || !t->animating || t->anim_ms <= 0)
		return 1.0f;
	int64_t elapsed = mono_ms() - t->anim_start_ms;
	if (elapsed <= 0)
		return 0.0f;
	if (elapsed >= t->anim_ms)
		return 1.0f;
	double p = (double)elapsed / (double)t->anim_ms;
	double inv = 1.0 - p;
	return (float)(1.0 - inv * inv);
}

static void wm_toplevel_anim_cancel(struct polaris_toplevel *t) {
	if (!t)
		return;
	if (t->anim_timer) {
		wl_event_source_remove(t->anim_timer);
		t->anim_timer = NULL;
	}
	if (t->animating) {
		t->animating = false;
		wm_toplevel_apply_opacity(t);
	}
}

static int wm_toplevel_anim_cb(void *data) {
	struct polaris_toplevel *t = data;
	if (!t || !t->animating)
		return 0;
	if (!t->mapped || mono_ms() - t->anim_start_ms >= t->anim_ms) {
		if (t->anim_timer) {
			wl_event_source_remove(t->anim_timer);
			t->anim_timer = NULL;
		}
		t->animating = false;
		wm_toplevel_apply_opacity(t);
		return 0;
	}
	wm_toplevel_apply_opacity(t);
	if (t->anim_timer)
		wl_event_source_timer_update(t->anim_timer, 16);
	return 0;
}

static void wm_toplevel_anim_start(struct polaris_toplevel *t) {
	if (!t || !t->server || !t->mapped)
		return;
	struct polaris_server *s = t->server;
	if (!s->config.animations || s->config.window_animation_ms <= 0)
		return;
	if (t->is_bar || t->is_desktop || t->is_panel || t->is_launcher ||
			t->override_redirect)
		return;
	if (t->anim_timer) {
		wl_event_source_remove(t->anim_timer);
		t->anim_timer = NULL;
	}
	int ms = s->config.window_animation_ms;
	if (ms < 1)
		ms = 1;
	if (ms > 1000)
		ms = 1000;
	t->anim_ms = ms;
	t->anim_start_ms = mono_ms();
	t->animating = true;
	t->anim_timer = wl_event_loop_add_timer(s->loop, wm_toplevel_anim_cb, t);
	if (t->anim_timer)
		wl_event_source_timer_update(t->anim_timer, 16);
	wm_toplevel_apply_opacity(t);
}

struct fx_mask_find {
	struct polaris_toplevel *t;
};

static void fx_mask_find_cb(struct wlr_scene_buffer *buffer, int sx, int sy, void *data) {
	(void)sx;
	(void)sy;
	struct fx_mask_find *f = data;
	if (f->t->fx_mask)
		return;
	struct wlr_scene_surface *ss = wlr_scene_surface_try_from_buffer(buffer);
	if (!ss)
		return;
	if (wlr_subsurface_try_from_wlr_surface(ss->surface))
		return;
	f->t->fx_mask = buffer;
	if (f->t->fx_blur)
		wlr_scene_blur_set_transparency_mask_source(f->t->fx_blur, buffer);
}

static void wm_toplevel_fx_refresh_mask(struct polaris_toplevel *t) {
	if (!t || !t->scene_tree || !t->fx_glass)
		return;
	/* Shell glass clients draw their own rounded/alpha artwork; use the first
	 * root surface buffer's alpha to shape the backdrop blur. Normal windows
	 * use the full-frame rounded blur geometry instead. */
	if (t->fx_mask)
		return;
	struct fx_mask_find f = { .t = t };
	wlr_scene_node_for_each_buffer(&t->scene_tree->node, fx_mask_find_cb, &f);
}

void wm_apply_geometry(struct polaris_toplevel *t) {
	if (!t || (!t->xdg && !t->is_x11))
		return;
	if (!t->mapped && !(t->is_bar || t->is_launcher || t->is_panel || t->is_desktop))
		return;
	struct polaris_server *s = t->server;

	if (t->override_redirect) {
		/* Unmanaged X11 popup/menu: the client positions itself. */
		if (!t->xsurface)
			return;
		wlr_scene_node_set_position(&t->frame_tree->node, t->xsurface->x, t->xsurface->y);
		if (t->scene_tree)
			wlr_scene_node_set_position(&t->scene_tree->node, 0, 0);
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
		t->title_offset = 0;
		t->title_w = t->title_h = 0;
		wm_toplevel_fx_sync(t, t->geom.width, t->geom.height);
		wm_toplevel_fx_apply_corners(t);
		return;
	}

	if (t->is_bar) {
		struct polaris_output *po = server_bar_output(s, t);
		if (!po)
			return;
		struct wlr_box ob = server_output_box(s, po->wlr_output);
		int h = s->bar_height_px > 0 ? s->bar_height_px : t->bar_h;
		if (h < 8)
			h = 8;
		const char *pos = server_toplevel_bar_edge(s, t);
		if (strcmp(pos, "left") == 0 || strcmp(pos, "right") == 0) {
			int bx = strcmp(pos, "left") == 0 ? ob.x : ob.x + ob.width - h;
			wlr_scene_node_set_position(&t->frame_tree->node, bx, ob.y);
			wlr_scene_node_set_position(&t->scene_tree->node, 0, 0);
			wlr_scene_node_set_enabled(&t->titlebar->node, false);
			t->title_offset = 0;
			t->title_w = t->title_h = 0;
			t->bar_w = h;
			t->bar_h = h;
			if (ob.height > 0 && (h != t->last_pw || ob.height != t->last_ph)) {
				t->last_pw = h;
				t->last_ph = ob.height;
				toplevel_set_size_g(t, h, ob.height);
			}
			wm_toplevel_fx_sync(t, h, ob.height);
			wm_toplevel_fx_apply_corners(t);
			return;
		}
		/* The bar surface is the taskbar strip plus a transparent tooltip strip on
		 * the inner side; the compositor reserves only the taskbar strip in the
		 * work area and positions the surface flush with the output edge. */
		int tip = h >= 12 ? server_bar_tip_px(s) : 0;
		int sh = h + tip;
		int by = server_bar_edge_is_top(pos) ? ob.y : ob.y + ob.height - sh;
		wlr_scene_node_set_position(&t->frame_tree->node, ob.x, by);
		wlr_scene_node_set_position(&t->scene_tree->node, 0, 0);
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
		t->title_offset = 0;
		t->title_w = t->title_h = 0;
		t->bar_w = ob.width;
		t->bar_h = h;
		if (ob.width > 0 && (ob.width != t->last_pw || sh != t->last_ph)) {
			t->last_pw = ob.width;
			t->last_ph = sh;
			toplevel_set_size_g(t, ob.width, sh);
		}
		wm_toplevel_fx_sync(t, ob.width, sh);
		wm_toplevel_fx_apply_corners(t);
		return;
	}

	if (t->is_desktop) {
		struct wlr_box b = desktop_geometry(s);
		wlr_scene_node_set_position(&t->frame_tree->node, b.x, b.y);
		wlr_scene_node_set_position(&t->scene_tree->node, 0, 0);
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
		t->title_offset = 0;
		t->title_w = t->title_h = 0;
		if (b.width > 0 && b.height > 0 && (b.width != t->last_pw || b.height != t->last_ph)) {
			t->last_pw = b.width;
			t->last_ph = b.height;
			toplevel_set_size_g(t, b.width, b.height);
		}
		wm_toplevel_fx_sync(t, b.width, b.height);
		wm_toplevel_fx_apply_corners(t);
		return;
	}

	if (t->is_panel) {
		struct wlr_box b = t->geom;
		if (b.width <= 0 || b.height <= 0)
			return;
		wlr_scene_node_set_position(&t->frame_tree->node, b.x, b.y);
		wlr_scene_node_set_position(&t->scene_tree->node, 0, 0);
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
		t->title_offset = 0;
		t->title_w = t->title_h = 0;
		if (b.width != t->last_pw || b.height != t->last_ph) {
			t->last_pw = b.width;
			t->last_ph = b.height;
			toplevel_set_size_g(t, b.width, b.height);
		}
		wm_toplevel_fx_sync(t, b.width, b.height);
		wm_toplevel_fx_apply_corners(t);
		return;
	}

	if (t->is_launcher) {
		struct wlr_box b = t->geom;
		wlr_scene_node_set_position(&t->frame_tree->node, b.x, b.y);
		wlr_scene_node_set_position(&t->scene_tree->node, 0, 0);
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
		t->title_offset = 0;
		t->title_w = t->title_h = 0;
		if (b.width > 0 && b.height > 0 && (b.width != t->last_pw || b.height != t->last_ph)) {
			t->last_pw = b.width;
			t->last_ph = b.height;
			toplevel_set_size_g(t, b.width, b.height);
		}
		wm_toplevel_fx_sync(t, b.width, b.height);
		wm_toplevel_fx_apply_corners(t);
		return;
	}

	struct wlr_box box = wm_toplevel_box(t);
	if (box.width < 1)
		box.width = 1;
	if (box.height < 1)
		box.height = 1;

	/* Honor client min/max size constraints on free floating windows. */
	if (t->floating && !t->maximized && !t->fullscreen && !t->snap_zone) {
		int cw0 = box.width, ch0 = box.height;
		toplevel_clamp_outer(t, &cw0, &ch0);
		if (cw0 != box.width || ch0 != box.height) {
			box.width = cw0;
			box.height = ch0;
			t->geom.width = cw0;
			t->geom.height = ch0;
		}
	}

	int th = toplevel_title_height_for(t, box.width);
	bool show_title = th > 0;

	wlr_scene_node_set_position(&t->frame_tree->node, box.x, box.y);
	wlr_scene_node_set_position(&t->scene_tree->node, 0, th);
	t->title_offset = th;
	if (show_title) {
		wlr_scene_node_set_enabled(&t->titlebar->node, true);
		wlr_scene_node_set_position(&t->titlebar->node, 0, 0);
		/* Resizing redraws the titlebar only every ~24 px of width change;
		 * wm_end_interactive() draws the exact final size. */
		bool throttle = s->cursor_mode == CUR_RESIZE && s->grabbed == t &&
			t->title_w > 0 && abs(box.width - t->title_w) < 24;
		if (!throttle)
			titlebar_update(t, box.width, th);
	} else {
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
		wlr_scene_buffer_set_buffer(t->titlebar, NULL);
		t->title_w = t->title_h = 0;
	}

	int cw = box.width;
	int ch = box.height - th;
	if (ch < 1)
		ch = 1;
	if (toplevel_x11(t)) {
		if (cw != t->last_pw || ch != t->last_ph || box.x != t->cfg_x || box.y != t->cfg_y) {
			t->last_pw = cw;
			t->last_ph = ch;
			t->cfg_x = box.x;
			t->cfg_y = box.y;
			int cx = box.x, cy = box.y + th;
			if (cx < -32000)
				cx = -32000;
			if (cx > 32000)
				cx = 32000;
			if (cy < -32000)
				cy = -32000;
			if (cy > 32000)
				cy = 32000;
			if (cw > 32767)
				cw = 32767;
			if (ch > 32767)
				ch = 32767;
			wlr_xwayland_surface_configure(t->xsurface, (int16_t)cx, (int16_t)cy,
				(uint16_t)cw, (uint16_t)ch);
		}
	} else if (cw != t->last_pw || ch != t->last_ph) {
		t->last_pw = cw;
		t->last_ph = ch;
		toplevel_set_size_g(t, cw, ch);
	}

	uint32_t edges = 0;
	if (t->tiled && !t->floating)
		edges = WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT;
	else if (t->snap_zone)
		edges = snap_edges(t->snap_zone);
	if (edges != t->last_tiled_edges) {
		t->last_tiled_edges = edges;
		toplevel_set_tiled_g(t, edges);
	}
	wm_toplevel_fx_sync(t, box.width, box.height);
	wm_toplevel_fx_apply_corners(t);
	wm_toplevel_border_sync(t, box.width, box.height);
}

/* ------------------------------------------------------------------ create / destroy */

static bool toplevel_alive(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t)
		return false;
	struct polaris_toplevel *it;
	wl_list_for_each(it, &s->toplevels, link) {
		if (it == t)
			return true;
	}
	return false;
}

/* Give focus back to prev when it is still a usable normal window, otherwise to the
 * topmost window of the current workspace. */
void wm_focus_panel_return(struct polaris_server *s, struct polaris_toplevel *prev) {
	if (!s)
		return;
	struct polaris_toplevel *back = NULL;
	if (prev && toplevel_alive(s, prev) && prev->mapped && prev->visible &&
		!prev->minimized && !prev->is_bar && !prev->is_launcher &&
		!prev->is_panel && !prev->is_desktop)
		back = prev;
	if (!back)
		back = topmost_in_workspace(s, s->current_workspace, NULL);
	wm_focus(s, back);
}

/* Detach a closing panel from the server state and hand focus back to the window
 * that was focused before it opened. */
static void panel_detach(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t || !t->is_panel || s->panel_toplevel != t)
		return;
	s->panel_toplevel = NULL;
	s->panel_open = false;
	struct polaris_toplevel *prev = s->panel_prev_focus;
	s->panel_prev_focus = NULL;
	if (s->focused == t) {
		s->focused = NULL;
		wm_focus_panel_return(s, prev);
	}
	server_notify_changed(s);
}

static const char *bar_vis_mode(struct polaris_server *s);

void wm_toplevel_destroy(struct polaris_toplevel *t) {
	if (!t)
		return;
	struct polaris_server *s = t->server;
	if (s->pointer_hover == t)
		s->pointer_hover = NULL;
	if (t->is_launcher)
		pin_drag_launcher_unmap(s, t);
	wm_focus_rise_forget(s, t);
	wm_toplevel_anim_cancel(t);
	foreign_toplevel_unmap(t);
	if (s->grabbed == t) {
		s->cursor_mode = CUR_NORMAL;
		s->grabbed = NULL;
		s->grab_edges = 0;
	}
	bool was_focused = (s->focused == t);
	bool was_normal_mapped = t->mapped && !t->is_bar && !t->is_launcher &&
		!t->is_panel && !t->is_desktop && !t->override_redirect;
	panel_detach(s, t);
	if (t->is_x11) {
		if (t->x11_meta_listeners && t->xsurface) {
			wl_list_remove(&t->x11_associate.link);
			wl_list_remove(&t->x11_dissociate.link);
			wl_list_remove(&t->x11_destroy.link);
			wl_list_remove(&t->x11_set_title.link);
			wl_list_remove(&t->x11_set_class.link);
			wl_list_remove(&t->x11_set_decorations.link);
			wl_list_remove(&t->x11_set_size_hints.link);
			wl_list_remove(&t->x11_request_configure.link);
			wl_list_remove(&t->x11_request_move.link);
			wl_list_remove(&t->x11_request_resize.link);
			wl_list_remove(&t->x11_request_maximize.link);
			wl_list_remove(&t->x11_request_fullscreen.link);
			wl_list_remove(&t->x11_request_minimize.link);
			wl_list_remove(&t->x11_request_close.link);
		}
		if (t->x11_surface_attached) {
			wl_list_remove(&t->map.link);
			wl_list_remove(&t->unmap.link);
		}
		if (t->xsurface && t->xsurface->data == t)
			t->xsurface->data = NULL;
		t->xsurface = NULL;
		t->scene_surface = NULL;
	} else {
		if (t->xdg && t->xdg->base)
			t->xdg->base->data = NULL;
		wl_list_remove(&t->map.link);
		wl_list_remove(&t->unmap.link);
		wl_list_remove(&t->commit.link);
		wl_list_remove(&t->destroy.link);
		wl_list_remove(&t->request_move.link);
		wl_list_remove(&t->request_resize.link);
		wl_list_remove(&t->request_maximize.link);
		wl_list_remove(&t->request_fullscreen.link);
		wl_list_remove(&t->request_minimize.link);
		wl_list_remove(&t->set_title.link);
		wl_list_remove(&t->set_app_id.link);
		wl_list_remove(&t->set_parent.link);
		wl_list_remove(&t->new_popup.link);
	}
	t->mapped = false;
	if (t->in_ws_list) {
		wl_list_remove(&t->ws_link);
		t->in_ws_list = false;
	}
	if (t->in_tile_list) {
		wl_list_remove(&t->tile_link);
		t->in_tile_list = false;
	}
	wl_list_remove(&t->link);
	if (was_focused && !t->is_panel) {
		s->focused = NULL;
		server_cursor_reset(s);
		if (was_normal_mapped && !s->launcher_open) {
			struct polaris_toplevel *best = topmost_in_workspace(s, s->current_workspace, NULL);
			if (best)
				wm_focus(s, best);
		}
		if (!was_normal_mapped || s->focused == NULL)
			server_notify_changed(s);
	}
	if (t->frame_tree)
		wlr_scene_node_destroy(&t->frame_tree->node);
	if (t->is_bar)
		server_bar_detach_toplevel(s, t);
	if (s->desktop_toplevel == t)
		s->desktop_toplevel = NULL;
	if (t->is_launcher) {
		s->launcher_open = false;
		s->launcher_menu = false;
		/* The launcher process may still be tearing down after its window is
		 * gone; forget it now so a quick close/open always spawns a fresh one. */
		if (s->launcher_pid > 0)
			s->launcher_pid = 0;
		if (strcmp(bar_vis_mode(s), "autohide") == 0 && s->cursor)
			wm_bar_autohide_motion(s, s->cursor->x, s->cursor->y);
		wm_bar_visibility_changed(s);
	}
	/* The picker process may still be tearing down after its window is gone;
	 * forget it now so a new "Choose wallpaper..." always spawns a fresh window. */
	if (t->is_picker && s->wallpaper_picker_pid > 0)
		s->wallpaper_picker_pid = 0;
	if (s->panel_prev_focus == t)
		s->panel_prev_focus = NULL;
	if (t->server)
		extras_session_save(t->server);
	if (was_normal_mapped)
		wm_bar_visibility_changed(s);
	free(t);
}

void wm_toplevel_unmap(struct polaris_toplevel *t) {
	if (!t || !t->mapped)
		return;
	struct polaris_server *s = t->server;
	if (s->pointer_hover == t)
		s->pointer_hover = NULL;
	if (t->is_launcher)
		pin_drag_launcher_unmap(s, t);
	wm_focus_rise_forget(s, t);
	wm_toplevel_anim_cancel(t);
	t->mapped = false;
	t->configure_sent = false;
	t->last_pw = t->last_ph = 0;
	t->last_tiled_edges = 0;
	foreign_toplevel_unmap(t);
	if (s->grabbed == t)
		wm_end_interactive(s);
	if (t->is_bar) {
		server_bar_detach_toplevel(s, t);
		wm_update_bar(s);
		return;
	}
	if (t->is_desktop) {
		s->desktop_toplevel = NULL;
		if (s->focused == t)
			wm_focus(s, NULL);
		server_notify_changed(s);
		return;
	}
	if (t->is_panel) {
		panel_detach(s, t);
		return;
	}
	if (t->is_launcher) {
		s->launcher_open = false;
		s->launcher_menu = false;
		if (strcmp(bar_vis_mode(s), "autohide") == 0 && s->cursor)
			wm_bar_autohide_motion(s, s->cursor->x, s->cursor->y);
		wm_bar_visibility_changed(s);
		server_close_launcher(s);
		if (s->focused == t) {
			s->focused = NULL;
			struct polaris_toplevel *best = topmost_in_workspace(s, s->current_workspace, NULL);
			wm_focus(s, best);
		}
		return;
	}
	if (t->in_ws_list) {
		wl_list_remove(&t->ws_link);
		wl_list_init(&t->ws_link);
		t->in_ws_list = false;
	}
	if (t->in_tile_list) {
		wl_list_remove(&t->tile_link);
		wl_list_init(&t->tile_link);
		t->in_tile_list = false;
	}
	/* Reset volatile state so a re-map starts clean. */
	t->minimized = false;
	t->snap_zone = SNAP_NONE;
	if (s->focused == t) {
		s->focused = NULL;
		server_cursor_reset(s);
	}
	wm_update_visibility(s);
	if (!s->focused) {
		struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
		struct polaris_toplevel *best = NULL;
		struct polaris_toplevel *it;
		wl_list_for_each(it, &ws->windows, ws_link) {
			if (it->visible && !it->minimized && !it->is_bar && !it->is_launcher &&
				!it->is_panel && !it->is_desktop)
				best = it;
		}
		if (best)
			wm_focus(s, best);
	}
	if (t->workspace == s->current_workspace)
		wm_arrange(s);
	wm_bar_visibility_changed(s);
	server_notify_changed(s);
	extras_session_unmap(t);
}

/* ------------------------------------------------------------------ listeners */

static void handle_map(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, map);
	wm_toplevel_fx_refresh_mask(t);
	wm_toplevel_map(t);
	wm_toplevel_fx_refresh_mask(t);
	wm_toplevel_apply_opacity(t);
	wm_toplevel_fx_apply_corners(t);
}

static void handle_unmap(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, unmap);
	wm_toplevel_unmap(t);
}

static void handle_commit(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, commit);
	wm_toplevel_commit(t);
}

static void handle_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, destroy);
	wm_toplevel_destroy(t);
}

static void handle_request_move(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, request_move);
	struct wlr_xdg_toplevel_move_event *ev = data;
	struct polaris_server *s = t->server;
	if (!ev || !s->seat)
		return;
	if (!wlr_seat_validate_pointer_grab_serial(s->seat, t->xdg ? t->xdg->base->surface : NULL, ev->serial)) {
		LOG_DEBUG("invalid move serial");
		return;
	}
	if (!t->override_redirect)
		wm_begin_interactive(t, CUR_MOVE, 0);
}

static void handle_request_resize(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, request_resize);
	struct wlr_xdg_toplevel_resize_event *ev = data;
	struct polaris_server *s = t->server;
	if (!ev || !s->seat)
		return;
	if (!wlr_seat_validate_pointer_grab_serial(s->seat, t->xdg ? t->xdg->base->surface : NULL, ev->serial)) {
		LOG_DEBUG("invalid resize serial");
		return;
	}
	if (!t->override_redirect)
		wm_begin_interactive(t, CUR_RESIZE, ev->edges);
}

static void handle_request_maximize(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, request_maximize);
	if (!t->xdg)
		return;
	if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop) {
		toplevel_schedule_configure(t);
		return;
	}
	bool want = t->xdg->requested.maximized;
	if (want == t->maximized) {
		/* The protocol requires a configure in response even when unchanged. */
		toplevel_set_maximized_g(t, t->maximized);
		return;
	}
	wm_toplevel_set_maximized(t, want);
}

static void handle_request_fullscreen(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, request_fullscreen);
	if (!t->xdg)
		return;
	if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop) {
		toplevel_schedule_configure(t);
		return;
	}
	bool want = t->xdg->requested.fullscreen;
	if (want == t->fullscreen) {
		toplevel_set_fullscreen_g(t, t->fullscreen);
		return;
	}
	wm_toplevel_set_fullscreen(t, want);
}

static void handle_request_minimize(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, request_minimize);
	if (!t->xdg)
		return;
	if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop) {
		toplevel_schedule_configure(t);
		return;
	}
	wm_toplevel_minimize(t, t->xdg->requested.minimized);
}

static void handle_set_title(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, set_title);
	const char *title = t->xdg && t->xdg->title ? t->xdg->title : "";
	snprintf(t->title, sizeof(t->title), "%s", title);
	t->title_dirty = true;
	if (t->mapped && t->title_offset > 0)
		titlebar_update(t, t->title_w, t->title_offset);
	foreign_toplevel_sync(t);
	server_notify_changed(t->server);
}

static void handle_set_app_id(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, set_app_id);
	if (t->mapped) {
		/* Late app_id changes are rare; re-check the reserved names. */
		const char *app_id = t->xdg && t->xdg->app_id ? t->xdg->app_id : "";
		if (!t->is_bar && strncmp(app_id, "polaris-bar", 11) == 0 &&
				(app_id[11] == 0 || app_id[11] == ':'))
			LOG_DEBUG("toplevel %d became bar after map", t->id);
	}
	foreign_toplevel_sync(t);
	server_notify_changed(t->server);
}

static void handle_set_parent(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, set_parent);
	if (!t->xdg)
		return;
	if (t->xdg->parent) {
		/* Keep transient dialogs floating above their parent. */
		if (!t->floating && !t->fullscreen) {
			t->floating = true;
			t->tiled = false;
			if (t->mapped) {
				t->tile_geom = (struct wlr_box){0};
				cascade_geom(t->server, t, false);
				wm_arrange(t->server);
				wm_apply_geometry(t);
			}
		}
	}
}

static void handle_new_popup(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, new_popup);
	struct wlr_xdg_popup *popup = data;
	if (!t || !popup || !popup->base)
		return;
	struct polaris_server *s = t->server;
	struct wlr_output *wo = server_output_for_box(s, &t->geom);
	if (!wo) {
		struct polaris_output *po = server_primary_output(s);
		wo = po ? po->wlr_output : NULL;
	}
	if (!wo)
		return;
	struct wlr_box ob = server_output_box(s, wo);
	int sx = 0, sy = 0;
	if (t->scene_tree)
		wlr_scene_node_coords(&t->scene_tree->node, &sx, &sy);
	/* Constraint box in the root toplevel's surface coordinate space. */
	struct wlr_box box = {
		.x = ob.x - sx,
		.y = ob.y - sy,
		.width = ob.width,
		.height = ob.height,
	};
	server_popup_new_ex(s, popup, &box, t->scene_tree, t->is_bar);
}

struct polaris_toplevel *wm_toplevel_create(struct polaris_server *s, struct wlr_xdg_toplevel *xdg) {
	if (!s || !xdg || !xdg->base)
		return NULL;
	struct polaris_toplevel *t = xcalloc(1, sizeof(*t));
	t->server = s;
	t->xdg = xdg;
	t->id = s->next_id++;
	t->workspace = s->current_workspace;
	t->floating = !s->workspaces[t->workspace].tiling;
	t->tiled = !t->floating;
	t->geom = (struct wlr_box){0, 0, 800, 560};
	t->title_dirty = true;
	t->rule_opacity = -1;
	t->rule_transparency = -1;
	t->rule_blur = -1;
	xdg->base->data = t;
	if (xdg->app_id) {
		if (strncmp(xdg->app_id, "polaris-", 8) == 0)
			LOG_DEBUG("toplevel create with app_id: %s", xdg->app_id);
		if (strncmp(xdg->app_id, "polaris-bar", 11) == 0 &&
				(xdg->app_id[11] == 0 || xdg->app_id[11] == ':')) {
			t->is_bar = true;
			{ const char *rest = xdg->app_id[11] == ':' ? xdg->app_id + 12 : ""; const char *barp = strchr(rest, '|'); if (barp) { snprintf(t->bar_output, sizeof(t->bar_output), "%.*s", (int)(barp-rest), rest); snprintf(t->bar_edge, sizeof(t->bar_edge), "%s", barp+1); } else snprintf(t->bar_output, sizeof(t->bar_output), "%s", rest); }
		}
		else if (strcmp(xdg->app_id, "polaris-launcher") == 0)
			t->is_launcher = true;
		else if (strcmp(xdg->app_id, "polaris-settings") == 0)
			t->is_settings = true;
		else if (strcmp(xdg->app_id, "polaris-clip") == 0)
			t->is_clip = true;
		else if (strcmp(xdg->app_id, "polaris-wallpaper") == 0)
			t->is_picker = true;
		if (t->is_bar ||
				strcmp(xdg->app_id, "polaris-launcher") == 0 ||
				strcmp(xdg->app_id, "polaris-panel") == 0 ||
				strcmp(xdg->app_id, "polaris-settings") == 0 ||
				strcmp(xdg->app_id, "polaris-clock") == 0 ||
				strcmp(xdg->app_id, "polaris-wallpaper") == 0)
			t->fx_glass = true;
	}

	t->frame_tree = wlr_scene_tree_create(s->layer_windows);
	if (!t->frame_tree) {
		LOG_ERR("failed to create scene tree for toplevel");
		free(t);
		return NULL;
	}
	t->frame_tree->node.data = t;
	/* Effect nodes stay below the surface/titlebar so they provide the
	 * backdrop blur and drop shadow behind the frame. */
	t->fx_shadow = fx_shadow_create(t->frame_tree, 0.0f);
	t->fx_blur = fx_blur_create(t->frame_tree, NULL);
	t->scene_tree = wlr_scene_xdg_surface_create(t->frame_tree, xdg->base);
	if (!t->scene_tree) {
		LOG_ERR("failed to create xdg scene surface");
		wlr_scene_node_destroy(&t->frame_tree->node);
		free(t);
		return NULL;
	}
	t->titlebar = wlr_scene_buffer_create(t->frame_tree, NULL);
	if (t->titlebar) {
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
	}
	wlr_scene_node_set_enabled(&t->frame_tree->node, false);
	/* The title bar node must sit above the content. */
	if (t->titlebar)
		wlr_scene_node_raise_to_top(&t->titlebar->node);
	wm_toplevel_borders_create(t);

	wl_list_insert(s->toplevels.prev, &t->link);
	wl_list_init(&t->ws_link);
	wl_list_init(&t->tile_link);

	t->map.notify = handle_map;
	wl_signal_add(&xdg->base->surface->events.map, &t->map);
	t->unmap.notify = handle_unmap;
	wl_signal_add(&xdg->base->surface->events.unmap, &t->unmap);
	t->commit.notify = handle_commit;
	wl_signal_add(&xdg->base->surface->events.commit, &t->commit);
	t->destroy.notify = handle_destroy;
	wl_signal_add(&xdg->events.destroy, &t->destroy);
	t->request_move.notify = handle_request_move;
	wl_signal_add(&xdg->events.request_move, &t->request_move);
	t->request_resize.notify = handle_request_resize;
	wl_signal_add(&xdg->events.request_resize, &t->request_resize);
	t->request_maximize.notify = handle_request_maximize;
	wl_signal_add(&xdg->events.request_maximize, &t->request_maximize);
	t->request_fullscreen.notify = handle_request_fullscreen;
	wl_signal_add(&xdg->events.request_fullscreen, &t->request_fullscreen);
	t->request_minimize.notify = handle_request_minimize;
	wl_signal_add(&xdg->events.request_minimize, &t->request_minimize);
	t->set_title.notify = handle_set_title;
	wl_signal_add(&xdg->events.set_title, &t->set_title);
	t->set_app_id.notify = handle_set_app_id;
	wl_signal_add(&xdg->events.set_app_id, &t->set_app_id);
	t->set_parent.notify = handle_set_parent;
	wl_signal_add(&xdg->events.set_parent, &t->set_parent);
	t->new_popup.notify = handle_new_popup;
	wl_signal_add(&xdg->base->events.new_popup, &t->new_popup);

	if (xdg->title)
		snprintf(t->title, sizeof(t->title), "%s", xdg->title);
	LOG_DEBUG("new toplevel id=%d app_id=%s", t->id, xdg->app_id ? xdg->app_id : "(null)");
	return t;
}

struct wm_rule_decision {
	int floating;      /* -1 unset, 0 tile, 1 float */
	int maximize;      /* -1 unset, 1 maximize */
	bool hide_titlebar;
	int focus;          /* -1 unset, 0 no focus on map, 1 force focus on map */
	int opacity;       /* -1 unset, 10..100 */
	int transparency;  /* -1 unset, 0..80 */
	int blur;          /* -1 unset, 0 off, 1 on */
	int workspace;     /* -1 unset, 0-based */
	bool has_x, has_y, has_w, has_h;
	int x, y, w, h;
};

static bool rule_eligible_toplevel(struct polaris_toplevel *t) {
	if (!t || t->override_redirect)
		return false;
	return !t->is_bar && !t->is_launcher && !t->is_settings && !t->is_panel &&
		!t->is_desktop && !t->is_clip && !t->is_picker;
}

static struct wm_rule_decision wm_eval_rules(struct polaris_server *s,
		struct polaris_toplevel *t) {
	struct wm_rule_decision d = {
		.floating = -1, .maximize = -1, .focus = -1, .opacity = -1,
		.transparency = -1, .blur = -1, .workspace = -1 };
	if (!s || !t || s->nrules <= 0 || !rule_eligible_toplevel(t))
		return d;
	const char *app_id = wm_toplevel_app_id(t);
	const char *title = t->title;
	const char *role = (t->is_x11 && t->xsurface && t->xsurface->role)
		? t->xsurface->role : "";
	for (int i = 0; i < s->nrules; i++) {
		const struct pwindow_rule *r = &s->rules[i];
		if (!pconfig_window_rule_matches(r, app_id, title, role))
			continue;
		if (r->floating >= 0)
			d.floating = r->floating;
		if (r->maximize >= 0)
			d.maximize = r->maximize;
		if (r->hide_titlebar)
			d.hide_titlebar = true;
		if (r->focus >= 0)
			d.focus = r->focus;
		if (r->opacity >= 0) {
			d.opacity = r->opacity;
			d.transparency = -1;
		}
		if (r->transparency >= 0) {
			d.transparency = r->transparency;
			d.opacity = -1;
		}
		if (r->blur >= 0)
			d.blur = r->blur;
		if (r->workspace >= 1)
			d.workspace = r->workspace - 1;
		if (r->has_x) { d.has_x = true; d.x = r->x; }
		if (r->has_y) { d.has_y = true; d.y = r->y; }
		if (r->has_w) { d.has_w = true; d.w = r->w; }
		if (r->has_h) { d.has_h = true; d.h = r->h; }
	}
	return d;
}

static void wm_arrange_ws(struct polaris_server *s, int wsi);

void wm_toplevel_map(struct polaris_toplevel *t) {
	if (!t || t->mapped)
		return;
	struct polaris_server *s = t->server;
	t->mapped = true;
	struct wlr_box g = {0};
	bool have_client_size = false;
	if (t->xdg) {
		const char *app_id = t->xdg->app_id ? t->xdg->app_id : "";
		if (strncmp(app_id, "polaris-bar", 11) == 0 && (app_id[11] == 0 || app_id[11] == ':')) {
			t->is_bar = true;
			{ const char *rest = app_id[11] == ':' ? app_id + 12 : ""; const char *barp = strchr(rest, '|'); if (barp) { snprintf(t->bar_output, sizeof(t->bar_output), "%.*s", (int)(barp-rest), rest); snprintf(t->bar_edge, sizeof(t->bar_edge), "%s", barp+1); } else snprintf(t->bar_output, sizeof(t->bar_output), "%s", rest); }
		}
		else if (strcmp(app_id, "polaris-launcher") == 0)
			t->is_launcher = true;
		else if (strcmp(app_id, "polaris-settings") == 0)
			t->is_settings = true;
		else if (strcmp(app_id, "polaris-clip") == 0) {
			/* Clipboard history is a docked panel: same overlay placement as
			 * Quick Settings, anchored to the bar by panel_geometry(). */
			t->is_clip = true;
			t->is_panel = true;
		}
		else if (strcmp(app_id, "polaris-wallpaper") == 0)
			t->is_picker = true;
		else if (strcmp(app_id, "polaris-panel") == 0)
			t->is_panel = true;
		else if (strcmp(app_id, "polaris-desktop") == 0)
			t->is_desktop = true;
		if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
			LOG_INFO("shell mapped: %s", app_id);
		if (t->is_bar ||
				strcmp(app_id, "polaris-launcher") == 0 ||
				strcmp(app_id, "polaris-panel") == 0 ||
				strcmp(app_id, "polaris-settings") == 0 ||
				strcmp(app_id, "polaris-clock") == 0 ||
				strcmp(app_id, "polaris-wallpaper") == 0)
			t->fx_glass = true;
		if (t->xdg->title) {
			snprintf(t->title, sizeof(t->title), "%s", t->xdg->title);
			t->title_dirty = true;
		}
		g = t->xdg->base->geometry;
		if (g.width > 0 && g.height > 0) {
			t->geom.width = g.width;
			t->geom.height = g.height;
			have_client_size = true;
		}
	} else if (t->is_x11 && t->xsurface) {
		const char *title = t->xsurface->title;
		if (title) {
			snprintf(t->title, sizeof(t->title), "%s", title);
			t->title_dirty = true;
		}
		if (t->xsurface->width >= 100 && t->xsurface->height >= 80) {
			t->geom.width = t->xsurface->width;
			t->geom.height = t->xsurface->height;
			have_client_size = true;
		}
		if (t->override_redirect) {
			t->workspace = -1;
			t->floating = true;
			t->tiled = false;
			t->visible = true;
			wlr_scene_node_set_enabled(&t->frame_tree->node, true);
			t->last_pw = t->last_ph = 0;
			wm_apply_geometry(t);
			if (wlr_xwayland_surface_override_redirect_wants_focus(t->xsurface))
				wm_focus(s, t);
			server_notify_changed(s);
			return;
		}
	}

	if (t->is_bar) {
		wlr_scene_node_reparent(&t->frame_tree->node, strcmp(s->config.bar_visibility, "below") == 0 ? s->layer_desktop : s->layer_top);
		t->visible = true;
		server_bar_attach_toplevel(s, t);
		wlr_scene_node_set_enabled(&t->frame_tree->node, true);
		t->workspace = -1;
		t->last_pw = t->last_ph = 0;
		wm_update_bar(s);
		wm_bar_visibility_changed(s);
		server_notify_changed(s);
		return;
	}

	if (t->is_desktop) {
		wlr_scene_node_reparent(&t->frame_tree->node, s->layer_desktop);
		t->visible = true;
		wlr_scene_node_set_enabled(&t->frame_tree->node, true);
		t->workspace = -1;
		t->floating = false;
		t->tiled = false;
		t->geom = desktop_geometry(s);
		t->last_pw = t->last_ph = 0;
		struct polaris_toplevel *old_desktop = s->desktop_toplevel;
		if (old_desktop && old_desktop != t) {
			s->desktop_toplevel = NULL;
			wm_toplevel_close(old_desktop);
		}
		s->desktop_toplevel = t;
		wm_apply_geometry(t);
		server_notify_changed(s);
		return;
	}

	if (t->is_panel) {
		wlr_scene_node_reparent(&t->frame_tree->node, s->layer_overlay);
		t->visible = true;
		wlr_scene_node_set_enabled(&t->frame_tree->node, true);
		t->workspace = -1;
		t->floating = true;
		t->tiled = false;
		t->geom = panel_geometry(s, g);
		t->last_pw = t->last_ph = 0;
		struct polaris_toplevel *old_panel = s->panel_toplevel;
		if (old_panel && old_panel != t) {
			s->panel_toplevel = NULL;
			wm_toplevel_close(old_panel);
		}
		if (t->is_clip)
			snprintf(s->panel_mode, sizeof(s->panel_mode), "clipboard");
		s->panel_toplevel = t;
		s->panel_open = true;
		if (s->focused && s->focused != t && !s->focused->is_panel &&
			!s->focused->is_bar && !s->focused->is_launcher)
			s->panel_prev_focus = s->focused;
		wm_apply_geometry(t);
		wm_focus(s, t);
		wm_bar_reveal(s);
		server_notify_changed(s);
		return;
	}

	if (t->is_launcher) {
		wlr_scene_node_reparent(&t->frame_tree->node, s->layer_overlay);
		t->visible = true;
		wlr_scene_node_set_enabled(&t->frame_tree->node, true);
		t->workspace = -1;
		t->floating = true;
		t->tiled = false;
		t->geom = launcher_geometry(s, g);
		t->last_pw = t->last_ph = 0;
		wm_apply_geometry(t);
		wm_focus(s, t);
		s->launcher_open = true;
		wm_bar_reveal(s);
		server_notify_changed(s);
		return;
	}

	/* Normal window (or settings). */
	bool rule_ok = rule_eligible_toplevel(t);
	struct wm_rule_decision rd = wm_eval_rules(s, t);
	t->workspace = s->current_workspace;
	if (rd.workspace >= 0 && rd.workspace < POLARIS_WORKSPACES)
		t->workspace = rd.workspace;
	struct polaris_workspace *ws = &s->workspaces[t->workspace];
	bool transient = t->xdg ? (t->xdg->parent != NULL)
		: (t->xsurface && t->xsurface->parent != NULL);
	bool floating = t->is_settings || t->is_clip || t->is_picker || transient ||
		!ws->tiling;
	bool has_rule_geom = rd.has_x || rd.has_y || rd.has_w || rd.has_h;
	if (rule_ok) {
		if (rd.floating == 1)
			floating = true;
		else if (rd.floating == 0 && ws->tiling)
			floating = false;
		if (has_rule_geom && rd.floating != 0 && rd.maximize != 1)
			floating = true;
	}
	if (floating) {
		t->floating = true;
		t->tiled = false;
	} else {
		t->floating = false;
		t->tiled = true;
	}
	t->hide_titlebar = rd.hide_titlebar;
	t->rule_opacity = rd.opacity;
	t->rule_transparency = rd.transparency;
	t->rule_blur = rd.blur;
	wl_list_insert(ws->windows.prev, &t->ws_link);
	t->in_ws_list = true;
	wl_list_insert(ws->tiles.prev, &t->tile_link);
	t->in_tile_list = true;
	t->visible = true;
	wlr_scene_node_set_enabled(&t->frame_tree->node, true);
	if (t->floating) {
		if (t->is_settings || t->is_clip || t->is_picker) {
			struct polaris_output *po = server_primary_output(s);
			struct wlr_box wa = po ? server_work_area(s, po->wlr_output)
				: (struct wlr_box){0, 0, 1280, 800};
			double sc = s->config.ui_scale;
			if (sc < 0.75)
				sc = 0.75;
			if (sc > 2.0)
				sc = 2.0;
			int w, h;
			if (t->is_settings && have_client_size &&
					t->geom.width > 1 && t->geom.height > 1) {
				/* Settings remembers its size, so honor the client's
				 * preferred content size instead of the default. */
				w = t->geom.width;
				h = t->geom.height + toplevel_title_height_for(t, w);
			} else {
				w = (int)lround((t->is_picker ? 820.0 : (t->is_clip ? 420.0 : 760.0)) * sc);
				h = (int)lround((t->is_picker ? 560.0 : (t->is_clip ? 480.0 : 560.0)) * sc);
			}
			if (w > wa.width - 20)
				w = wa.width - 20;
			if (h > wa.height - 20)
				h = wa.height - 20;
			if (w < 200)
				w = 200;
			if (h < 120)
				h = 120;
			if (t->is_settings)
				toplevel_clamp_outer(t, &w, &h);
			t->geom = (struct wlr_box){
				.x = wa.x + (wa.width - w) / 2,
				.y = wa.y + (wa.height - h) / 2,
				.width = w,
				.height = h,
			};
		} else {
			cascade_geom(s, t, have_client_size);
			if (rule_ok && has_rule_geom && rd.floating != 0 && rd.maximize != 1) {
				struct polaris_output *po = server_primary_output(s);
				struct wlr_box wa = po ? server_work_area(s, po->wlr_output)
					: (struct wlr_box){0, 0, 1280, 800};
				if (rd.has_w) {
					int w = rd.w;
					if (w > wa.width) w = wa.width;
					if (w < 50) w = 50;
					t->geom.width = w;
				}
				if (rd.has_h) {
					int h = rd.h;
					if (h > wa.height) h = wa.height;
					if (h < 40) h = 40;
					t->geom.height = h;
				}
				if (rd.has_x) {
					int maxx = wa.width - t->geom.width;
					if (maxx < 0) maxx = 0;
					int x = rd.x < 0 ? 0 : (rd.x > maxx ? maxx : rd.x);
					t->geom.x = wa.x + x;
				}
				if (rd.has_y) {
					int maxy = wa.height - t->geom.height;
					if (maxy < 0) maxy = 0;
					int y = rd.y < 0 ? 0 : (rd.y > maxy ? maxy : rd.y);
					t->geom.y = wa.y + y;
				}
				toplevel_clamp_outer(t, &t->geom.width, &t->geom.height);
			}
		}
	}
	t->last_pw = t->last_ph = 0;
	if (t->workspace == s->current_workspace) {
		wm_arrange(s);
		wm_apply_geometry(t);
	} else {
		wm_arrange_ws(s, t->workspace);
		if (t->floating || t->maximized || t->fullscreen)
			wm_apply_geometry(t);
	}
	if (rule_ok && rd.maximize == 1)
		wm_toplevel_set_maximized(t, true);
	bool want_focus = t->workspace == s->current_workspace;
	bool is_helper = t->is_settings || t->is_clip || t->is_picker;
	if (want_focus && rule_ok && rd.focus == 0)
		want_focus = false;
	if (want_focus && !s->config.focus_new_windows && !transient &&
			!is_helper && !(rule_ok && rd.focus == 1))
		want_focus = false;
	struct polaris_toplevel *cur = s->focused;
	bool cur_window = cur && cur != t && cur->mapped && !cur->is_bar &&
		!cur->is_launcher && !cur->is_panel && !cur->is_desktop &&
		cur->workspace == t->workspace;
	/* focus_popups: a newly opened window/popup takes focus and keeps it
	 * until the pointer enters another window (follow focus is entry-based,
	 * see input.c). This is an explicit choice, so it overrides focus
	 * stealing prevention; focus_new_windows still decides whether plain
	 * new windows are focused at all. With focus_popups off, focus_stealing
	 * applies as before. */
	if (want_focus && cur_window && !transient && !is_helper &&
			!(rule_ok && rd.focus == 1) && !s->config.focus_popups) {
		const char *fs = s->config.focus_stealing[0] ? s->config.focus_stealing
			: "off";
		if (strcmp(fs, "low") == 0 && cur->fullscreen)
			want_focus = false;
		else if (strcmp(fs, "high") == 0)
			want_focus = false;
	}
	if (want_focus)
		wm_focus(s, t);
	wm_toplevel_anim_start(t);
	wm_update_visibility(s);
	wm_bar_visibility_changed(s);
	foreign_toplevel_map(t);
	server_notify_changed(s);
	extras_session_map(t);
}

static void issue_initial_configure(struct polaris_toplevel *t) {
	if (!toplevel_ready(t) || t->configure_sent)
		return;
	if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop) {
		LOG_DEBUG("issue_initial_configure: shell role (bar=%d launcher=%d panel=%d desktop=%d) primary=%p",
			t->is_bar, t->is_launcher, t->is_panel, t->is_desktop, (void *)server_primary_output(t->server));
		if (!server_primary_output(t->server))
			return; /* retried on the next commit */
		t->configure_sent = true;
		t->last_pw = t->last_ph = 0;
		t->last_tiled_edges = 0;
		wm_apply_geometry(t);
	} else {
		/* Let normal clients map at their own preferred size; the compositor
		 * takes over geometry once the window is mapped. */
		t->configure_sent = true;
		wlr_xdg_toplevel_set_size(t->xdg, 0, 0);
	}
	toplevel_set_maximized_g(t, t->maximized);
	toplevel_set_fullscreen_g(t, t->fullscreen);
	toplevel_set_suspended_g(t, t->minimized);
	toplevel_set_activated_g(t, t && t->server->focused == t);
}

/* Called when an output appears: any shell toplevel that was waiting for a
 * primary output before its initial configure gets it now. */
void wm_configure_pending_shell(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (t->configure_sent)
			continue;
		if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
			issue_initial_configure(t);
	}
}

/* Scene-graph opacity is per buffer, so walk the toplevel frame tree (title bar
 * buffer, surface buffer and child subsurface trees) and set it on every
 * buffer. Shell clients and override-redirect surfaces keep full opacity. */
static void scene_node_set_opacity(struct wlr_scene_node *node, float opacity) {
	if (!node)
		return;
	if (node->type == WLR_SCENE_NODE_BUFFER) {
		wlr_scene_buffer_set_opacity(wlr_scene_buffer_from_node(node), opacity);
	} else if (node->type == WLR_SCENE_NODE_TREE) {
		struct wlr_scene_tree *tree = wlr_scene_tree_from_node(node);
		struct wlr_scene_node *child;
		wl_list_for_each(child, &tree->children, link)
			scene_node_set_opacity(child, opacity);
	}
}

void wm_toplevel_apply_opacity(struct polaris_toplevel *t) {
	if (!t || !t->frame_tree || !t->server)
		return;
	float opacity = toplevel_opacity_value(t);
	if (t->animating)
		opacity *= toplevel_anim_factor(t);
	scene_node_set_opacity(&t->frame_tree->node, opacity);
	wm_toplevel_fx_update_enabled(t);
}

static void wm_apply_shell_glass(struct polaris_server *s) {
	bool on = pshell_config_blur(&s->config);
	struct polaris_menu *m = &s->menu;
	if (m->open && m->buffer)
		wm_menu_redraw(s);
	struct notification_ui *ui = &s->notif_ui;
	if (ui->buffer && ui->buffer->buffer && ui->count > 0) {
		if (ui->blur)
			wlr_scene_node_set_enabled(&ui->blur->node, on);
		fx_raise(ui->shadow, on ? ui->blur : NULL, ui->buffer);
	}
	struct osd_state *o = &s->osd;
	if (o->visible && o->buffer) {
		if (o->blur)
			wlr_scene_node_set_enabled(&o->blur->node, on);
		fx_raise(o->shadow, on ? o->blur : NULL, o->buffer);
	}
	struct display_confirm *c = &s->confirm;
	if (c->active && c->buffer)
		fx_raise(c->shadow, NULL, c->buffer);
}

void wm_apply_window_transparency(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link)
		wm_toplevel_apply_opacity(t);
	wm_apply_shell_glass(s);
}

/* Window rules that only affect the frame/opacity (no-titlebar, opacity) are
 * refreshed for open windows on config reload; placement actions still apply
 * when a window opens. */
void wm_window_rules_refresh(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->mapped || !rule_eligible_toplevel(t))
			continue;
		struct wm_rule_decision rd = wm_eval_rules(s, t);
		bool old_hide = t->hide_titlebar;
		int old_op = t->rule_opacity;
		int old_tr = t->rule_transparency;
		int old_blur = t->rule_blur;
		t->hide_titlebar = rd.hide_titlebar;
		t->rule_opacity = rd.opacity;
		t->rule_transparency = rd.transparency;
		t->rule_blur = rd.blur;
		if (old_hide != t->hide_titlebar)
			wm_apply_geometry(t);
		if (old_op != t->rule_opacity || old_tr != t->rule_transparency ||
				old_hide != t->hide_titlebar || old_blur != t->rule_blur)
			wm_toplevel_apply_opacity(t);
	}
}

/* Re-apply window appearance keys (titlebar, button order, radius, shadows,
 * borders, animation-independent style) to open windows after config reload. */
void wm_apply_window_style(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->mapped)
			continue;
		if (t->is_bar || t->is_desktop || t->is_panel || t->is_launcher)
			continue;
		t->title_dirty = true;
		wm_apply_geometry(t);
	}
}

/* Clients that never bind xdg-decoration (GTK3 header-bar apps) still draw
 * their own header; recognising the CSD shadow margins they attach hides the
 * Polaris title bar automatically. Clients that negotiated decoration are left
 * to deco_mode_for() so an explicit server-side request always wins. */
static void toplevel_auto_csd(struct polaris_toplevel *t) {
	if (!t || t->has_deco || t->is_x11 || !t->xdg || !rule_eligible_toplevel(t))
		return;
	bool want = xdg_surface_has_csd_margins(t->xdg->base);
	if (want == t->csd)
		return;
	t->csd = want;
	t->title_dirty = true;
	if (t->mapped && toplevel_ready(t)) {
		wm_apply_geometry(t);
		server_notify_changed(t->server);
	}
}

void wm_toplevel_commit(struct polaris_toplevel *t) {
	if (!t || !t->xdg)
		return;
	toplevel_auto_csd(t);
	wm_toplevel_fx_refresh_mask(t);
	wm_toplevel_apply_opacity(t);
	wm_toplevel_fx_apply_corners(t);
	if (!toplevel_ready(t))
		return;
	issue_initial_configure(t);
	/* Client min/max constraints may arrive or change after map; re-clamp once
	 * the new committed state takes effect. */
	if (t->mapped && t->floating && !t->maximized && !t->fullscreen && !t->snap_zone) {
		int w = t->geom.width, h = t->geom.height;
		toplevel_clamp_outer(t, &w, &h);
		if (w != t->geom.width || h != t->geom.height) {
			t->geom.width = w;
			t->geom.height = h;
			wm_apply_geometry(t);
		}
	}
	/* Keep a floating window's size in sync when the client resizes itself? No:
	 * the compositor owns geometry; client-initiated sizes are only accepted at map. */
}

struct polaris_toplevel *server_toplevel_by_id(struct polaris_server *s, int id) {
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (t->id == id)
			return t;
	}
	return NULL;
}

/* ------------------------------------------------------------------ hit testing */

struct polaris_toplevel *wm_toplevel_at(struct polaris_server *s, double lx, double ly,
	struct wlr_surface **surface, double *sx, double *sy) {
	if (surface)
		*surface = NULL;
	if (sx)
		*sx = 0;
	if (sy)
		*sy = 0;
	if (!s)
		return NULL;
	double nx = lx, ny = ly;
	/* The night-light tint and the screenshot flash are full-screen rects drawn
	 * above every layer for visuals only. wlr_scene_node_at() reports any node
	 * under the point, so hide them for the hit test: otherwise they swallow
	 * pointer focus and no client would see clicks while they are shown. */
	struct wlr_scene_rect *visual_only[2] = { s->night_rect, s->shotfx.flash };
	bool hidden[2] = { false, false };
	for (int i = 0; i < 2; i++) {
		if (visual_only[i] && visual_only[i]->node.enabled) {
			wlr_scene_node_set_enabled(&visual_only[i]->node, false);
			hidden[i] = true;
		}
	}
	struct wlr_scene_node *node = wlr_scene_node_at(&s->scene->tree.node, lx, ly, &nx, &ny);
	for (int i = 0; i < 2; i++)
		if (hidden[i])
			wlr_scene_node_set_enabled(&visual_only[i]->node, true);
	if (!node)
		return NULL;
	/* Only accept nodes inside the layers that hold windows/overlays. */
	struct wlr_scene_node *cur = node;
	while (cur) {
		if (cur->data) {
			struct polaris_toplevel *t = cur->data;
			if (cur->type == WLR_SCENE_NODE_TREE && cur == &t->frame_tree->node && t->mapped && t->visible) {
				if (surface) {
					struct wlr_scene_buffer *sb = NULL;
					if (node->type == WLR_SCENE_NODE_BUFFER)
						sb = wlr_scene_buffer_from_node(node);
					struct wlr_scene_surface *ss = sb ? wlr_scene_surface_try_from_buffer(sb) : NULL;
					if (ss) {
						*surface = ss->surface;
						if (sx)
							*sx = nx;
						if (sy)
							*sy = ny;
					}
				}
				return t;
			}
		}
		cur = cur->parent ? &cur->parent->node : NULL;
	}
	/* Root node has no data: no toplevel found. */
	return NULL;
}

/* ------------------------------------------------------------------ focus */

void wm_apply_activation(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
			continue;
		bool active = (t == s->focused);
		if (active != t->last_activated) {
			t->last_activated = active;
			toplevel_set_activated_g(t, active);
		}
		foreign_toplevel_sync(t);
		if (t->title_offset > 0) {
			if (t->title_hash != 0)
				t->title_dirty = true;
			if (t->title_dirty && t->title_w > 0)
				titlebar_update(t, t->title_w, t->title_offset);
		}
	}
}

static void wm_focus_raise_now(struct polaris_toplevel *t) {
	if (!t || !t->server || !t->in_ws_list)
		return;
	struct polaris_server *s = t->server;
	wl_list_remove(&t->ws_link);
	wl_list_insert(s->workspaces[t->workspace].windows.prev, &t->ws_link);
	if (t->frame_tree)
		wlr_scene_node_raise_to_top(&t->frame_tree->node);
}

static int wm_focus_rise_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct polaris_toplevel *t = s->focus_rise_pending;
	s->focus_rise_pending = NULL;
	if (!s->running || s->terminating || !t)
		return 0;
	if (t->mapped && s->focused == t && t->in_ws_list) {
		wm_focus_raise_now(t);
		server_notify_changed(s);
	}
	return 0;
}

static void wm_focus_rise_cancel(struct polaris_server *s) {
	if (!s)
		return;
	s->focus_rise_pending = NULL;
	if (s->focus_rise_timer)
		wl_event_source_timer_update(s->focus_rise_timer, 0);
}

static void wm_focus_rise_forget(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t)
		return;
	if (s->focus_rise_pending == t)
		wm_focus_rise_cancel(s);
}

static void wm_focus_rise_schedule(struct polaris_server *s, struct polaris_toplevel *t) {
	int delay = s ? s->config.focus_rise_delay_ms : 0;
	if (delay < 0)
		delay = 0;
	if (delay > 2000)
		delay = 2000;
	if (delay == 0 || !s->loop) {
		wm_focus_raise_now(t);
		return;
	}
	if (!s->focus_rise_timer)
		s->focus_rise_timer = wl_event_loop_add_timer(s->loop, wm_focus_rise_cb, s);
	if (!s->focus_rise_timer) {
		wm_focus_raise_now(t);
		return;
	}
	s->focus_rise_pending = t;
	wl_event_source_timer_update(s->focus_rise_timer, delay);
}

void wm_bar_vis_fini(struct polaris_server *s) {
	if (!s)
		return;
	if (s->bar_vis_timer) {
		wl_event_source_remove(s->bar_vis_timer);
		s->bar_vis_timer = NULL;
	}
	s->bar_vis_popups = 0;
}

void wm_focus_rise_fini(struct polaris_server *s) {
	if (!s)
		return;
	if (s->focus_rise_timer) {
		wl_event_source_remove(s->focus_rise_timer);
		s->focus_rise_timer = NULL;
	}
	s->focus_rise_pending = NULL;
}

void wm_focus(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || session_lock_active(s))
		return;
	if (t && (!t->mapped || t->is_bar))
		t = NULL;
	if (t && t->is_launcher) {
		/* Launcher grabs keyboard focus but must not change activation. */
	}
	struct polaris_toplevel *old = s->focused;
	s->focused = t;
	wm_focus_rise_cancel(s);
	if (t && t->in_ws_list) {
		wm_focus_rise_schedule(s, t);
	} else if (t && (t->is_launcher || t->is_panel || t->override_redirect) && t->frame_tree) {
		wlr_scene_node_raise_to_top(&t->frame_tree->node);
	}
	if (s->seat) {
		struct wlr_keyboard *kb = wlr_seat_get_keyboard(s->seat);
		struct wlr_surface *fs = toplevel_surface(t);
		if (t && fs) {
			if (kb)
				wlr_seat_keyboard_notify_enter(s->seat, fs,
					kb->keycodes, kb->num_keycodes, &kb->modifiers);
			else
				wlr_seat_keyboard_notify_enter(s->seat, fs, NULL, 0, NULL);
		} else {
			wlr_seat_keyboard_notify_clear_focus(s->seat);
		}
	}
	if (old != t) {
		/* A closed or unfocused client may have left its cursor surface
		 * behind; always restore ours on focus handoff. */
		server_cursor_reset(s);
		wm_apply_activation(s);
		server_notify_changed(s);
	}
}

void wm_focus_next(struct polaris_server *s, bool reverse) {
	if (!s)
		return;
	struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
	int n = wl_list_length(&ws->windows);
	if (n == 0) {
		wm_focus(s, NULL);
		return;
	}
	struct polaris_toplevel *t = s->focused;
	if (!t || !t->in_ws_list || t->workspace != s->current_workspace) {
		t = wl_container_of(ws->windows.prev, t, ws_link);
		if (!reverse) {
			/* start from the tail (topmost) */
		}
		wm_focus(s, t);
		return;
	}
	for (int i = 0; i < n; i++) {
		struct wl_list *node = reverse ? t->ws_link.prev : t->ws_link.next;
		if (node == &ws->windows)
			node = reverse ? ws->windows.prev : ws->windows.next;
		t = wl_container_of(node, t, ws_link);
		if (!t->minimized && t->visible && !t->is_bar && !t->is_launcher &&
			!t->is_panel && !t->is_desktop) {
			wm_focus(s, t);
			return;
		}
	}
}

/* Cycles through windows of the same app_id on the current workspace. */
void wm_focus_next_app(struct polaris_server *s, bool reverse) {
	if (!s || !s->focused)
		return;
	struct polaris_toplevel *f = s->focused;
	if (!f->in_ws_list || f->workspace != s->current_workspace)
		return;
	if (f->is_bar || f->is_launcher || f->is_panel || f->is_desktop)
		return;
	const char *app = wm_toplevel_app_id(f);
	if (!app || !*app)
		return;
	struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
	int n = wl_list_length(&ws->windows);
	if (n <= 1)
		return;
	struct polaris_toplevel *t = f;
	for (int i = 0; i < n; i++) {
		struct wl_list *node = reverse ? t->ws_link.prev : t->ws_link.next;
		if (node == &ws->windows)
			node = reverse ? ws->windows.prev : ws->windows.next;
		t = wl_container_of(node, t, ws_link);
		if (t == f)
			return;
		if (!t->mapped || t->minimized || !t->visible || t->is_bar ||
				t->is_launcher || t->is_panel || t->is_desktop ||
				t->override_redirect)
			continue;
		const char *ta = wm_toplevel_app_id(t);
		if (!ta || !*ta || strcasecmp(ta, app) != 0)
			continue;
		wm_focus(s, t);
		return;
	}
}

/* Taskbar mirror: index counts pinned apps in pin order, then unpinned windows
 * on the current workspace (grouped by app when bar_grouping is on). */
static void taskbar_strip_ext(const char *id, char *out, size_t cap) {
	out[0] = 0;
	if (!id || cap == 0)
		return;
	const char *base = strrchr(id, '/');
	base = base ? base + 1 : id;
	size_t n = strlen(base);
	if (n > 8 && strcasecmp(base + n - 8, ".desktop") == 0)
		n -= 8;
	if (n >= cap)
		n = cap - 1;
	memcpy(out, base, n);
	out[n] = 0;
}

static bool taskbar_app_matches(const char *desktop_id, const char *app_id) {
	if (!desktop_id || !app_id || !*app_id)
		return false;
	char base[128];
	taskbar_strip_ext(desktop_id, base, sizeof(base));
	if (!base[0])
		return false;
	if (strcasecmp(base, app_id) == 0)
		return true;
	const char *dot = strrchr(app_id, '.');
	if (dot && dot[1] && strcasecmp(base, dot + 1) == 0)
		return true;
	char appbase[128];
	taskbar_strip_ext(app_id, appbase, sizeof(appbase));
	return strcasecmp(base, appbase) == 0;
}

static bool taskbar_window_ok(const struct polaris_toplevel *t) {
	return t && t->mapped && !t->is_bar && !t->is_launcher && !t->is_panel &&
		!t->is_desktop;
}

static bool taskbar_window_pinned(struct polaris_server *s, const struct polaris_toplevel *t) {
	const char *app = wm_toplevel_app_id((struct polaris_toplevel *)t);
	for (int i = 0; i < s->pinned.count; i++)
		if (taskbar_app_matches(s->pinned.ids[i], app))
			return true;
	return false;
}

static void taskbar_focus_any(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t)
		return;
	if (t->workspace >= 0 && t->workspace != s->current_workspace)
		wm_workspace_switch(s, t->workspace);
	if (t->minimized)
		wm_toplevel_minimize(t, false);
	else
		wm_focus(s, t);
}

static void taskbar_activate_pin(struct polaris_server *s, const char *id) {
	struct polaris_toplevel *active = NULL, *first = NULL, *any = NULL;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!taskbar_window_ok(t) || !taskbar_app_matches(id, wm_toplevel_app_id(t)))
			continue;
		if (!any)
			any = t;
		if (!first && !t->minimized)
			first = t;
		if (t == s->focused && !t->minimized)
			active = t;
	}
	if (active)
		wm_toplevel_minimize(active, true);
	else if (first)
		taskbar_focus_any(s, first);
	else if (any)
		taskbar_focus_any(s, any);
	else
		server_spawn_desktop(s, id);
}

bool wm_taskbar_activate(struct polaris_server *s, int index) {
	if (!s || index < 0)
		return false;
	int cur = 0;
	for (int p = 0; p < s->pinned.count; p++) {
		const char *id = s->pinned.ids[p];
		if (!id || !*id)
			continue;
		if (cur == index) {
			taskbar_activate_pin(s, id);
			return true;
		}
		cur++;
	}
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!taskbar_window_ok(t) || t->workspace != s->current_workspace ||
				taskbar_window_pinned(s, t))
			continue;
		const char *app = wm_toplevel_app_id(t);
		bool grouped = s->config.bar_grouping && app && *app;
		if (grouped) {
			/* Skip windows that are not the first of their app group. */
			bool seen = false;
			struct polaris_toplevel *u;
			wl_list_for_each(u, &s->toplevels, link) {
				if (u == t)
					break;
				if (!taskbar_window_ok(u) || u->workspace != s->current_workspace ||
						taskbar_window_pinned(s, u))
					continue;
				const char *ua = wm_toplevel_app_id(u);
				if (ua && strcmp(ua, app) == 0) {
					seen = true;
					break;
				}
			}
			if (seen)
				continue;
		}
		if (cur == index) {
			struct polaris_toplevel *active = NULL, *first = NULL, *any = NULL;
			struct polaris_toplevel *m;
			wl_list_for_each(m, &s->toplevels, link) {
				if (!taskbar_window_ok(m) || m->workspace != s->current_workspace ||
						taskbar_window_pinned(s, m))
					continue;
				if (grouped) {
					const char *ma = wm_toplevel_app_id(m);
					if (!ma || strcmp(ma, app) != 0)
						continue;
				} else if (m != t) {
					continue;
				}
				if (!any)
					any = m;
				if (!first && !m->minimized)
					first = m;
				if (m == s->focused && !m->minimized)
					active = m;
			}
			struct polaris_toplevel *rep = active ? active : (first ? first : any);
			if (rep) {
				if (rep == active && rep == s->focused)
					wm_toplevel_minimize(rep, true);
				else
					taskbar_focus_any(s, rep);
			}
			return true;
		}
		cur++;
	}
	/* Index past the end of the taskbar: consume the shortcut without acting. */
	return true;
}

/* ------------------------------------------------------------------ window actions */

void wm_toplevel_close(struct polaris_toplevel *t) {
	if (!t)
		return;
	if (t->is_x11) {
		if (t->xsurface)
			wlr_xwayland_surface_close(t->xsurface);
		return;
	}
	if (!t->xdg)
		return;
	wlr_xdg_toplevel_send_close(t->xdg);
}

void wm_toplevel_minimize(struct polaris_toplevel *t, bool minimize) {
	if (!t || !t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
		return;
	struct polaris_server *s = t->server;
	if (minimize && t->fullscreen)
		wm_toplevel_set_fullscreen(t, false);
	if (minimize && t->maximized)
		wm_toplevel_set_maximized(t, false);
	t->minimized = minimize;
	toplevel_set_suspended_g(t, minimize);
	foreign_toplevel_sync(t);
	if (minimize && s->focused == t) {
		struct polaris_toplevel *best = NULL;
		struct polaris_toplevel *it;
		wl_list_for_each(it, &s->workspaces[s->current_workspace].windows, ws_link) {
			if (it != t && it->visible && !it->minimized && !it->is_bar && !it->is_launcher &&
				!it->is_panel && !it->is_desktop)
				best = it;
		}
		wm_focus(s, best);
	}
	wm_update_visibility(s);
	wm_bar_visibility_changed(s);
	if (!minimize && t->workspace == s->current_workspace)
		wm_focus(s, t);
	server_notify_changed(s);
}

void wm_toplevel_set_maximized(struct polaris_toplevel *t, bool maximize) {
	if (!t || (!t->xdg && !t->is_x11) || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
		return;
	struct polaris_server *s = t->server;
	if (maximize) {
		if (t->fullscreen)
			wm_toplevel_set_fullscreen(t, false);
		if (!t->maximized) {
			if (!t->snap_zone)
				t->saved_geom = t->geom;
			t->has_saved = true;
			t->saved_floating = t->floating;
			t->saved_tiled = t->tiled;
			t->snap_zone = SNAP_NONE;
		}
		t->maximized = true;
		t->floating = true;
		t->tiled = false;
		toplevel_set_maximized_g(t, true);
	} else {
		if (!t->maximized) {
			toplevel_set_maximized_g(t, false);
			return;
		}
		t->maximized = false;
		toplevel_set_maximized_g(t, false);
		if (t->has_saved) {
			t->geom = t->saved_geom;
			t->has_saved = false;
		}
		bool want_tiled = t->saved_tiled && t->workspace >= 0 &&
			t->workspace < POLARIS_WORKSPACES &&
			s->workspaces[t->workspace].tiling;
		t->tiled = want_tiled;
		t->floating = !want_tiled;
	}
	wm_arrange(s);
	wm_apply_geometry(t);
	wm_bar_visibility_changed(s);
	foreign_toplevel_sync(t);
	server_notify_changed(s);
}

void wm_toplevel_set_fullscreen(struct polaris_toplevel *t, bool fullscreen) {
	if (!t || (!t->xdg && !t->is_x11) || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
		return;
	struct polaris_server *s = t->server;
	if (fullscreen) {
		if (t->maximized)
			wm_toplevel_set_maximized(t, false);
		if (!t->snap_zone)
			t->saved_geom = t->geom;
		t->has_saved = true;
		t->snap_zone = SNAP_NONE;
		t->fullscreen = true;
		if (t->frame_tree)
			wlr_scene_node_reparent(&t->frame_tree->node, s->layer_fullscreen);
		toplevel_set_fullscreen_g(t, true);
		if (t->frame_tree)
			wlr_scene_node_raise_to_top(&t->frame_tree->node);
	} else {
		if (!t->fullscreen) {
			toplevel_set_fullscreen_g(t, false);
			return;
		}
		t->fullscreen = false;
		toplevel_set_fullscreen_g(t, false);
		if (t->frame_tree) {
			wlr_scene_node_reparent(&t->frame_tree->node, s->layer_windows);
			if (t->in_ws_list)
				wlr_scene_node_raise_to_top(&t->frame_tree->node);
		}
		if (t->has_saved) {
			t->geom = t->saved_geom;
			t->has_saved = false;
		}
	}
	wm_apply_geometry(t);
	wm_toplevel_apply_opacity(t);
	wm_bar_visibility_changed(s);
	foreign_toplevel_sync(t);
	server_notify_changed(s);
}

void wm_toplevel_restore(struct polaris_toplevel *t) {
	if (!t || !t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
		return;
	if (t->fullscreen) {
		wm_toplevel_set_fullscreen(t, false);
		return;
	}
	if (t->maximized) {
		wm_toplevel_set_maximized(t, false);
		return;
	}
	if (t->minimized) {
		wm_toplevel_minimize(t, false);
		return;
	}
	if (t->snap_zone) {
		t->snap_zone = SNAP_NONE;
		if (t->has_saved) {
			t->geom = t->saved_geom;
			t->has_saved = false;
		}
		if (t->xdg)
			toplevel_set_tiled_g(t, 0);
		t->last_tiled_edges = 0;
		wm_apply_geometry(t);
		wm_bar_visibility_changed(t->server);
		server_notify_changed(t->server);
	}
}

void wm_toplevel_snap(struct polaris_toplevel *t, int zone) {
	if (!t || !t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
		return;
	struct polaris_server *s = t->server;
	if (zone == SNAP_NONE) {
		wm_toplevel_restore(t);
		return;
	}
	if (t->fullscreen)
		wm_toplevel_set_fullscreen(t, false);
	if (t->maximized)
		wm_toplevel_set_maximized(t, false);
	struct polaris_output *po = toplevel_output(t);
	struct wlr_output *wo = po ? po->wlr_output : NULL;
	if (!wo)
		return;
	struct wlr_box wa = server_work_area(s, wo);
	if (!t->snap_zone && !t->has_saved) {
		t->saved_geom = t->geom;
		t->has_saved = true;
	}
	struct wlr_box b = wa;
	int hw = wa.width / 2;
	int hh = wa.height / 2;
	switch (zone) {
	case SNAP_LEFT: b.width = hw; break;
	case SNAP_RIGHT: b.x = wa.x + wa.width - hw; b.width = hw; break;
	case SNAP_TOP: b.height = hh; break;
	case SNAP_BOTTOM: b.y = wa.y + wa.height - hh; b.height = hh; break;
	case SNAP_TOPLEFT: b.width = hw; b.height = hh; break;
	case SNAP_TOPRIGHT: b.x = wa.x + wa.width - hw; b.width = hw; b.height = hh; break;
	case SNAP_BOTTOMLEFT: b.width = hw; b.y = wa.y + wa.height - hh; b.height = hh; break;
	case SNAP_BOTTOMRIGHT: b.x = wa.x + wa.width - hw; b.y = wa.y + wa.height - hh; b.width = hw; b.height = hh; break;
	default: return;
	}
	t->snap_zone = zone;
	t->floating = true;
	t->tiled = false;
	t->geom = b;
	wm_arrange(s);
	wm_apply_geometry(t);
	wm_bar_visibility_changed(s);
	foreign_toplevel_sync(t);
	server_notify_changed(s);
}

void wm_toplevel_set_floating(struct polaris_toplevel *t, bool floating) {
	if (!t || !t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
		return;
	struct polaris_server *s = t->server;
	if (floating == t->floating && t->tiled == !floating)
		return;
	struct wlr_box prev = wm_toplevel_box(t);
	if (floating) {
		t->floating = true;
		t->tiled = false;
		if (prev.width > 0 && prev.height > 0) {
			int th = titlebar_height(s);
			t->geom = prev;
			if (t->geom.width > 400 && t->geom.height > 300)
				t->geom.height -= th;
			cascade_geom(s, t, false);
		}
	} else {
		t->floating = false;
		t->tiled = true;
		t->snap_zone = SNAP_NONE;
		t->has_saved = false;
		if (t->xdg)
			toplevel_set_tiled_g(t, 0);
		t->last_tiled_edges = 0;
	}
	wm_arrange(s);
	wm_apply_geometry(t);
	wm_bar_visibility_changed(s);
	server_notify_changed(s);
}

void wm_toplevel_move_to(struct polaris_toplevel *t, int x, int y) {
	if (!t || !t->mapped)
		return;
	if (t->geom.x == x && t->geom.y == y)
		return;
	t->geom.x = x;
	t->geom.y = y;
	wm_bar_visibility_changed(t->server);
	if (!t->floating || t->maximized || t->fullscreen || (t->tiled && !t->floating))
		return;
	wlr_scene_node_set_position(&t->frame_tree->node, t->geom.x, t->geom.y);
	if (toplevel_x11(t)) {
		int th = t->title_offset;
		int cw = t->geom.width > 1 ? t->geom.width : 1;
		int ch = t->geom.height - th > 1 ? t->geom.height - th : 1;
		t->cfg_x = t->geom.x;
		t->cfg_y = t->geom.y;
		t->last_pw = cw;
		t->last_ph = ch;
		wlr_xwayland_surface_configure(t->xsurface, (int16_t)t->geom.x,
			(int16_t)(t->geom.y + th), (uint16_t)cw, (uint16_t)ch);
	}
}

void wm_toplevel_resize_to(struct polaris_toplevel *t, int w, int h) {
	if (!t || !t->mapped)
		return;
	if (w < 50)
		w = 50;
	if (h < 40)
		h = 40;
	if (w > 8192)
		w = 8192;
	if (h > 8192)
		h = 8192;
	toplevel_clamp_outer(t, &w, &h);
	t->geom.width = w;
	t->geom.height = h;
	wm_bar_visibility_changed(t->server);
	if (!t->floating || t->maximized || t->fullscreen || t->snap_zone)
		return;
	wm_apply_geometry(t);
}

/* ------------------------------------------------------------------ workspaces */

void wm_update_visibility(struct polaris_server *s) {
	if (!s)
		return;
	int ws = s->current_workspace;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->frame_tree)
			continue;
		bool vis;
		if (t->is_bar) {
			/* Auto-hidden bars stay hidden across workspace/arrange updates. */
			struct polaris_bar *bs = server_bar_slot_for_toplevel(s, t);
			vis = t->mapped && !(bs && bs->hidden);
		} else if (t->is_launcher || t->is_panel || t->is_desktop) {
			vis = t->mapped;
		} else {
			vis = t->mapped && t->workspace == ws && !t->minimized;
		}
		t->visible = vis;
		wlr_scene_node_set_enabled(&t->frame_tree->node, vis);
	}
}

static struct polaris_toplevel *topmost_in_workspace(struct polaris_server *s, int ws, struct polaris_toplevel *skip) {
	struct polaris_workspace *w = &s->workspaces[ws];
	struct polaris_toplevel *it;
	wl_list_for_each_reverse(it, &w->windows, ws_link) {
		if (it != skip && it->mapped && !it->minimized && !it->is_bar && !it->is_launcher &&
			!it->is_panel && !it->is_desktop)
			return it;
	}
	return NULL;
}

void wm_workspace_switch(struct polaris_server *s, int ws) {
	if (!s || ws < 0 || ws >= POLARIS_WORKSPACES)
		return;
	if (ws == s->current_workspace)
		return;
	s->current_workspace = ws;
	if (s->focused && !s->focused->is_launcher && !s->focused->is_panel) {
		struct polaris_toplevel *f = s->focused;
		if (!f->in_ws_list || f->workspace != ws || f->minimized)
			s->focused = NULL;
	}
	wm_update_visibility(s);
	wm_arrange_ws(s, ws);
	wm_bar_visibility_changed(s);
	if (!s->focused || !s->focused->visible) {
		struct polaris_toplevel *best = topmost_in_workspace(s, ws, NULL);
		wm_focus(s, best);
	}
	LOG_INFO("workspace %d", ws + 1);
	server_notify_changed(s);
	extras_session_save(s);
}

void wm_toplevel_move_to_workspace(struct polaris_toplevel *t, int ws) {
	if (!t || !t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
		return;
	if (ws < 0 || ws >= POLARIS_WORKSPACES || ws == t->workspace)
		return;
	struct polaris_server *s = t->server;
	int old = t->workspace;
	if (t->in_ws_list) {
		wl_list_remove(&t->ws_link);
		wl_list_init(&t->ws_link);
		t->in_ws_list = false;
	}
	if (t->in_tile_list) {
		wl_list_remove(&t->tile_link);
		wl_list_init(&t->tile_link);
		t->in_tile_list = false;
	}
	t->workspace = ws;
	t->minimized = false;
	if (t->xdg)
		toplevel_set_suspended_g(t, false);
	wl_list_insert(s->workspaces[ws].windows.prev, &t->ws_link);
	t->in_ws_list = true;
	wl_list_insert(s->workspaces[ws].tiles.prev, &t->tile_link);
	t->in_tile_list = true;
	/* Adopt the destination workspace's layout mode. */
	struct polaris_workspace *dws = &s->workspaces[ws];
	if (dws->tiling) {
		t->floating = false;
		t->tiled = true;
		t->maximized = false;
		t->fullscreen = false;
		t->snap_zone = SNAP_NONE;
		if (t->xdg) {
			toplevel_set_maximized_g(t, false);
			toplevel_set_fullscreen_g(t, false);
		}
		if (t->frame_tree)
			wlr_scene_node_reparent(&t->frame_tree->node, s->layer_windows);
	} else {
		t->floating = true;
		t->tiled = false;
	}
	if (s->focused == t) {
		s->focused = NULL;
		struct polaris_toplevel *best = topmost_in_workspace(s, old, NULL);
		wm_focus(s, best);
	}
	if (ws == s->current_workspace)
		wm_focus(s, t);
	wm_update_visibility(s);
	if (old == s->current_workspace || ws == s->current_workspace)
		wm_arrange(s);
	if (ws == s->current_workspace && t->workspace == s->current_workspace)
		wm_apply_geometry(t);
	foreign_toplevel_sync(t);
	wm_bar_visibility_changed(s);
	server_notify_changed(s);
	extras_session_save(s);
}

void wm_toggle_tiling(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
	ws->tiling = !ws->tiling;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &ws->windows, ws_link) {
		if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop || !t->mapped)
			continue;
		if (t->fullscreen)
			continue;
		if (ws->tiling) {
			if (t->floating) {
				t->floating = false;
				t->tiled = true;
				t->maximized = false;
				t->snap_zone = SNAP_NONE;
				if (t->xdg)
					toplevel_set_maximized_g(t, false);
			}
		} else {
			if (!t->floating) {
				t->floating = true;
				t->tiled = false;
				struct wlr_box tb = t->tile_geom;
				if (tb.width > 0 && tb.height > 0)
					t->geom = tb;
				cascade_geom(s, t, false);
				if (t->xdg)
					toplevel_set_tiled_g(t, 0);
				t->last_tiled_edges = 0;
			}
		}
	}
	wm_arrange(s);
	wl_list_for_each(t, &ws->windows, ws_link) {
		if (!t->mapped || t->fullscreen)
			continue;
		wm_apply_geometry(t);
	}
	wm_bar_visibility_changed(s);
	server_notify_changed(s);
}

static bool tiling_candidate(const struct polaris_toplevel *t) {
	return t && t->mapped && t->tiled && !t->floating && !t->minimized &&
		!t->fullscreen && !t->is_bar && !t->is_launcher && !t->is_panel &&
		!t->is_desktop;
}

/* Apply a computed tile box only when it changed, avoiding redundant scene
 * updates, effect syncs and client configures on focus-only/layout-neutral work. */
static void tiling_apply_geom(struct polaris_toplevel *t, struct wlr_box box) {
	struct wlr_box old = t->tile_geom;
	t->tile_geom = box;
	uint32_t edges = WLR_EDGE_TOP | WLR_EDGE_BOTTOM | WLR_EDGE_LEFT | WLR_EDGE_RIGHT;
	if (old.x == box.x && old.y == box.y && old.width == box.width &&
			old.height == box.height && t->last_pw == box.width &&
			t->last_ph == box.height && t->title_offset == 0 &&
			t->last_tiled_edges == edges)
		return;
	wm_apply_geometry(t);
}

/* Split a box in half along its longer side, leaving an inner gap. Both halves
 * always keep at least one pixel; when a region is too small for the gap it
 * degrades to a gapless split instead of collapsing windows. */
static void tiling_split_box(struct wlr_box box, int gap, bool vertical,
		struct wlr_box *a, struct wlr_box *b) {
	if (vertical) {
		int g = box.width - gap >= 2 ? gap : 0;
		int avail = box.width - g;
		if (avail < 2) {
			*a = box;
			*b = box;
			return;
		}
		int first = avail / 2;
		int second = avail - first;
		*a = (struct wlr_box){box.x, box.y, first, box.height};
		*b = (struct wlr_box){box.x + first + g, box.y, second, box.height};
	} else {
		int g = box.height - gap >= 2 ? gap : 0;
		int avail = box.height - g;
		if (avail < 2) {
			*a = box;
			*b = box;
			return;
		}
		int first = avail / 2;
		int second = avail - first;
		*a = (struct wlr_box){box.x, box.y, box.width, first};
		*b = (struct wlr_box){box.x, box.y + first + g, box.width, second};
	}
}

/* Consume the next eligible window in list order and assign it `box`. */
static void tiling_next_window(struct wl_list **it, struct wl_list *head,
		struct wlr_box box) {
	while (*it != head) {
		struct wl_list *node = *it;
		*it = node->next;
		struct polaris_toplevel *t = wl_container_of(node, t, tile_link);
		if (!tiling_candidate(t))
			continue;
		tiling_apply_geom(t, box);
		return;
	}
}

/* Dwindle: first window takes the first half of the longer side, the rest
 * share the second half, then repeat. This mirrors Hyprland's default dwindle
 * with focus-follows-new, using one O(n) pass, no allocation, constant stack
 * and the stable tiling order in ws->tiles (unaffected by focus/raise). */
static void tiling_dwindle(struct wl_list **it, struct wl_list *head,
		struct wlr_box box, int n, int gap) {
	while (n > 1) {
		struct wlr_box a, b;
		tiling_split_box(box, gap, box.width >= box.height, &a, &b);
		tiling_next_window(it, head, a);
		box = b;
		n--;
	}
	if (n == 1)
		tiling_next_window(it, head, box);
}

static void wm_arrange_ws(struct polaris_server *s, int wsi) {
	if (!s || wsi < 0 || wsi >= POLARIS_WORKSPACES)
		return;
	struct polaris_workspace *ws = &s->workspaces[wsi];
	struct polaris_toplevel *t;
	int n = 0;
	wl_list_for_each(t, &ws->tiles, tile_link) {
		if (tiling_candidate(t))
			n++;
	}
	if (!ws->tiling || n == 0) {
		wm_bar_visibility_changed(s);
		return;
	}
	struct polaris_output *po = server_primary_output(s);
	if (!po)
		return;
	struct wlr_box area = server_work_area(s, po->wlr_output);
	int gap = s->config.gaps;
	if (gap < 0)
		gap = 0;
	if (gap * 2 + 20 > area.width)
		gap = 0;
	if (gap * 2 + 20 > area.height)
		gap = 0;
	area.x += gap;
	area.y += gap;
	area.width -= 2 * gap;
	area.height -= 2 * gap;
	if (area.width < 20 || area.height < 20) {
		wm_bar_visibility_changed(s);
		return;
	}

	if (n == 1) {
		struct wl_list *it = ws->tiles.next;
		tiling_next_window(&it, &ws->tiles, area);
	} else {
		const char *layout = s->config.tiling_layout[0] ? s->config.tiling_layout
			: "dwindle";
		if (strcmp(layout, "dwindle") == 0) {
			struct wl_list *it = ws->tiles.next;
			tiling_dwindle(&it, &ws->tiles, area, n, gap);
		} else if (strcmp(layout, "columns") == 0) {
			/* Equal-width vertical columns, one linear pass. */
			int avail = area.width - gap * (n - 1);
			if (avail < n * 20)
				avail = n * 20;
			int base = avail / n, rem = avail % n;
			int idx = 0, x = area.x;
			wl_list_for_each(t, &ws->tiles, tile_link) {
				if (!tiling_candidate(t))
					continue;
				int w = base + (idx < rem ? 1 : 0);
				tiling_apply_geom(t, (struct wlr_box){x, area.y, w, area.height});
				x += w + gap;
				idx++;
			}
		} else if (strcmp(layout, "grid") == 0) {
			/* Near-square grid, filled row by row, one linear pass. */
			int cols = 1;
			while (cols * cols < n)
				cols++;
			int rows = (n + cols - 1) / cols;
			int avail_w = area.width - gap * (cols - 1);
			int avail_h = area.height - gap * (rows - 1);
			if (avail_w < cols * 20)
				avail_w = cols * 20;
			if (avail_h < rows * 20)
				avail_h = rows * 20;
			int cw = avail_w / cols, ch = avail_h / rows;
			int idx = 0;
			wl_list_for_each(t, &ws->tiles, tile_link) {
				if (!tiling_candidate(t))
					continue;
				int c = idx % cols, r = idx / cols;
				int w = cw + (c == cols - 1 ? avail_w - cw * cols : 0);
				int h = ch + (r == rows - 1 ? avail_h - ch * rows : 0);
				tiling_apply_geom(t, (struct wlr_box){
					area.x + c * (cw + gap), area.y + r * (ch + gap), w, h});
				idx++;
			}
		} else {
			/* master-stack: one master column on the left, the rest stacked. */
			double ratio = (double)s->config.tiling_master_size / 100.0;
			if (ratio < 0.25)
				ratio = 0.25;
			if (ratio > 0.75)
				ratio = 0.75;
			int master_w = (int)((area.width - gap) * ratio);
			int stack_w = area.width - master_w - gap;
			if (stack_w < 40) {
				master_w = area.width / 2;
				stack_w = area.width - master_w - gap;
			}
			int stack_h_total = area.height - gap * (n - 2);
			int base = stack_h_total / (n - 1);
			int rem = stack_h_total % (n - 1);
			int idx = 0, stack_i = 0, sy = area.y;
			wl_list_for_each(t, &ws->tiles, tile_link) {
				if (!tiling_candidate(t))
					continue;
				if (idx == 0) {
					tiling_apply_geom(t, (struct wlr_box){area.x, area.y,
						master_w, area.height});
				} else {
					int h = base + (stack_i < rem ? 1 : 0);
					tiling_apply_geom(t, (struct wlr_box){
						area.x + master_w + gap, sy, stack_w, h});
					sy += h + gap;
					stack_i++;
				}
				idx++;
			}
		}
	}
	wm_bar_visibility_changed(s);
	/* Re-apply maximized windows (work area may have changed). */
	wl_list_for_each(t, &s->toplevels, link) {
		if (t->mapped && t->maximized && t->workspace == wsi)
			wm_apply_geometry(t);
	}
}

static bool tiling_box_center(const struct wlr_box *b, int *cx, int *cy) {
	if (!b || b->width <= 0 || b->height <= 0)
		return false;
	*cx = b->x + b->width / 2;
	*cy = b->y + b->height / 2;
	return true;
}

/* Nearest tiled window in a direction, based on tile centers. */
static struct polaris_toplevel *tiling_neighbor(struct polaris_server *s,
		struct polaris_toplevel *from, int dir) {
	if (!s || !from)
		return NULL;
	struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
	int fx, fy;
	if (!tiling_box_center(&from->tile_geom, &fx, &fy))
		return NULL;
	struct polaris_toplevel *best = NULL;
	long best_score = 0;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &ws->tiles, tile_link) {
		if (t == from || !tiling_candidate(t))
			continue;
		int cx, cy;
		if (!tiling_box_center(&t->tile_geom, &cx, &cy))
			continue;
		int dx = cx - fx, dy = cy - fy;
		int primary, cross;
		switch (dir) {
		case POLARIS_DIR_LEFT:
			if (dx >= 0) continue;
			primary = -dx; cross = dy < 0 ? -dy : dy;
			break;
		case POLARIS_DIR_RIGHT:
			if (dx <= 0) continue;
			primary = dx; cross = dy < 0 ? -dy : dy;
			break;
		case POLARIS_DIR_UP:
			if (dy >= 0) continue;
			primary = -dy; cross = dx < 0 ? -dx : dx;
			break;
		case POLARIS_DIR_DOWN:
			if (dy <= 0) continue;
			primary = dy; cross = dx < 0 ? -dx : dx;
			break;
		default:
			return NULL;
		}
		long score = (long)primary + (long)cross * 2L;
		if (!best || score < best_score) {
			best = t;
			best_score = score;
		}
	}
	return best;
}

void wm_tiling_focus_dir(struct polaris_server *s, int dir) {
	if (!s)
		return;
	struct polaris_toplevel *f = s->focused;
	struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
	if (!f || f->workspace != s->current_workspace || !ws->tiling ||
			!tiling_candidate(f))
		return;
	struct polaris_toplevel *next = tiling_neighbor(s, f, dir);
	if (next)
		wm_focus(s, next);
}

static void wl_list_swap_nodes(struct wl_list *a, struct wl_list *b) {
	if (!a || !b || a == b)
		return;
	if (a->next == b) {
		struct wl_list *ap = a->prev;
		struct wl_list *bn = b->next;
		ap->next = b;
		b->prev = ap;
		b->next = a;
		a->prev = b;
		a->next = bn;
		bn->prev = a;
	} else if (b->next == a) {
		wl_list_swap_nodes(b, a);
	} else {
		struct wl_list *ap = a->prev, *an = a->next;
		struct wl_list *bp = b->prev, *bn = b->next;
		ap->next = b;
		b->prev = ap;
		b->next = an;
		an->prev = b;
		bp->next = a;
		a->prev = bp;
		a->next = bn;
		bn->prev = a;
	}
}

bool wm_tiling_swap_dir(struct polaris_server *s, int dir) {
	if (!s)
		return false;
	struct polaris_toplevel *f = s->focused;
	struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
	if (!f || f->workspace != s->current_workspace || !ws->tiling ||
			!tiling_candidate(f))
		return false;
	struct polaris_toplevel *other = tiling_neighbor(s, f, dir);
	if (!other)
		return false;
	wl_list_swap_nodes(&f->tile_link, &other->tile_link);
	wm_arrange(s);
	server_notify_changed(s);
	return true;
}
void wm_arrange(struct polaris_server *s) {
	if (!s)
		return;
	wm_arrange_ws(s, s->current_workspace);
}

static int wm_bar_vis_timer_cb(void *data);
bool wm_bar_mode_is_always(struct polaris_server *s) {
	return !s || strcmp(s->config.bar_visibility, "always") == 0;
}

static const char *bar_vis_mode(struct polaris_server *s) {
	if (!s) return "always";
	const char *m = s->config.bar_visibility;
	if (strcmp(m, "autohide") == 0 || strcmp(m, "dodge") == 0 || strcmp(m, "below") == 0)
		return m;
	return "always";
}

static int bar_vis_delay_ms(struct polaris_server *s) {
	int d = s ? s->config.bar_hide_delay_ms : 300;
	if (d < 0) d = 0;
	if (d > 5000) d = 5000;
	return d;
}

static bool bar_vis_keep_visible(struct polaris_server *s) {
	/* The launcher (Nova menu, opened with Super) and the panel are anchored
	 * to the bar, so the bar must stay up while either is open. */
	return s && (wm_menu_is_open(s) || s->bar_vis_popups > 0 ||
		s->launcher_open || s->panel_open);
}

static int bar_vis_travel(struct polaris_server *s, const char *edge) {
	int h = server_bar_height_px(s);
	if (strcmp(edge, "left") == 0 || strcmp(edge, "right") == 0)
		return h;
	int tip = h >= 12 ? server_bar_tip_px(s) : 0;
	return h + tip;
}

static void bar_vis_apply_node(struct polaris_server *s, struct polaris_bar *slot) {
	if (!s || !slot || !slot->toplevel || !slot->toplevel->frame_tree)
		return;
	struct polaris_toplevel *bar = slot->toplevel;
	bool vis = bar->mapped && !slot->hidden;
	wlr_scene_node_set_enabled(&bar->frame_tree->node, vis);
	if (vis && slot->vis_offset != 0)
		wm_apply_geometry(bar);
}


static void bar_vis_ensure_timer(struct polaris_server *s) {
	if (!s || !s->loop || s->bar_vis_timer)
		return;
	s->bar_vis_timer = wl_event_loop_add_timer(s->loop, wm_bar_vis_timer_cb, s);
}

/* Arms the shared visibility timer for the next piece of work: 16 ms while a
 * bar is sliding, otherwise the soonest pending hide deadline. Must be called
 * whenever a deadline or target changes, not only when visibility flipped. */
static void bar_vis_update_timer(struct polaris_server *s) {
	if (!s || !s->bar_vis_timer)
		return;
	int64_t now = mono_ms();
	bool animating = false;
	int64_t soon = 0;
	struct polaris_toplevel *bar;
	wl_list_for_each(bar, &s->toplevels, link) {
		if (!bar->is_bar || !bar->mapped || !bar->frame_tree)
			continue;
		struct polaris_bar *slot = server_bar_slot_for_toplevel(s, bar);
		if (!slot)
			continue;
		const char *edge = slot->edge[0] ? slot->edge : s->config.bar_position;
		int travel = bar_vis_travel(s, edge);
		if (slot->vis_target < 0) {
			if (slot->vis_offset < travel || !slot->hidden)
				animating = true;
		} else if (slot->vis_offset > 0) {
			animating = true;
		}
		if (slot->vis_deadline_ms) {
			int64_t d = slot->vis_deadline_ms - now;
			if (d < 1)
				d = 1;
			if (!soon || d < soon)
				soon = d;
		}
	}
	uint32_t ms = 0;
	if (animating)
		ms = 16;
	else if (soon)
		ms = (uint32_t)soon;
	wl_event_source_timer_update(s->bar_vis_timer, ms);
}
void wm_update_bar(struct polaris_server *s) {
	if (!s)
		return;
	int h = server_bar_height_px(s);
	const char *mode = bar_vis_mode(s);
	bool mode_changed = strcmp(s->bar_visibility_was, mode) != 0;
	if (mode_changed || s->bar_visibility_was[0] == 0) {
		for (int i = 0; i < s->nbars; i++) {
			s->bars[i].vis_deadline_ms = 0;
			s->bars[i].vis_offset = 0;
			s->bars[i].vis_target = strcmp(mode, "autohide") == 0 ? -1 : 0;
			if (strcmp(mode, "autohide") == 0 || strcmp(mode, "dodge") == 0)
				s->bars[i].hidden = strcmp(mode, "autohide") == 0;
			else
				s->bars[i].hidden = false;
		}
	}
	{
		struct polaris_toplevel *bb;
		wl_list_for_each(bb, &s->toplevels, link) {
			if (bb->is_bar && bb->frame_tree)
				wlr_scene_node_reparent(&bb->frame_tree->node, strcmp(mode, "below") == 0 ? s->layer_desktop : s->layer_top);
		}
	}
	snprintf(s->bar_visibility_was, sizeof(s->bar_visibility_was), "%s", mode);
	s->bar_autohide_was_on = s->config.bar_autohide;
	bool any = false;
	for (int i = 0; i < s->nbars; i++) {
		if (s->bars[i].pid > 0 ||
				(s->bars[i].toplevel && s->bars[i].toplevel->mapped))
			any = true;
	}
	struct polaris_toplevel *bar;
	wl_list_for_each(bar, &s->toplevels, link) {
		if (!bar->is_bar || !bar->mapped)
			continue;
		any = true;
		struct polaris_bar *slot = server_bar_slot_for_toplevel(s, bar);
		bar->bar_h = h;
		wm_apply_geometry(bar);
		if (bar->frame_tree)
			wlr_scene_node_set_enabled(&bar->frame_tree->node, !(slot && slot->hidden));
	}
	/* Only always-visible reserves space (server_work_area gates on the mode);
	 * every other mode overlays, so hiding never reflows windows. */
	s->bar_height_px = (!s->no_bar && any) ? h : 0;
	server_bar_sync_mirrors(s);
	/* Bar presence/height/auto-hide can change any output's work area. */
	wm_arrange(s);
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (t->mapped && t->maximized && t->workspace == s->current_workspace)
			wm_apply_geometry(t);
	}
	wm_update_launcher(s);
	wm_update_panel(s);
	wm_update_desktop(s);
}

/* Auto-hide reveal/hide driven by pointer motion. A hidden bar is revealed when
 * the pointer enters a thin strip along its screen edge; a revealed bar hides
 * again once the pointer leaves its box (or its tooltip strip), unless a
 * compositor menu opened from the bar is still active. */
/* ------------------------------------------------------------------
 * Taskbar visibility (bar_visibility). Event-driven: window events call
 * wm_bar_visibility_changed(); pointer motion drives auto-hide; one timer
 * settles pending delays and runs the short slide in/out. Hiding only
 * moves/disables the bar's own scene node, so windows never reflow. */

static bool bar_vis_window_overlaps(const struct polaris_server *s, struct polaris_toplevel *bar) {
	struct polaris_output *bpo = server_bar_output((struct polaris_server *)s, bar);
	if (!bpo || !bpo->wlr_output)
		return false;
	/* wm_toplevel_box() already applies any slide offset. */
	struct wlr_box bb = wm_toplevel_box(bar);
	if (bb.width <= 0 || bb.height <= 0)
		return false;
	int ws = s->current_workspace;
	struct polaris_toplevel *w;
	wl_list_for_each(w, &s->toplevels, link) {
		if (!w->mapped || w->minimized || w->is_bar || w->is_launcher ||
			w->is_panel || w->is_desktop || w->override_redirect)
			continue;
		if (w->workspace != ws)
			continue;
		struct polaris_output *wpo = toplevel_output(w);
		if (wpo != bpo)
			continue;
		struct wlr_box wb = wm_toplevel_box(w);
		if (wb.width <= 0 || wb.height <= 0)
			continue;
		if (wb.x < bb.x + bb.width && wb.x + wb.width > bb.x &&
			wb.y < bb.y + bb.height && wb.y + wb.height > bb.y)
			return true;
	}
	return false;
}

/* Force every bar slot visible now (used when the launcher/panel opens:
 * Nova is anchored to the bar, so an auto-hidden/dodged bar must appear). */
void wm_bar_reveal(struct polaris_server *s) {
	if (!s)
		return;
	bool changed = false;
	struct polaris_toplevel *bar;
	wl_list_for_each(bar, &s->toplevels, link) {
		if (!bar->is_bar || !bar->mapped || !bar->frame_tree)
			continue;
		struct polaris_bar *slot = server_bar_slot_for_toplevel(s, bar);
		if (!slot)
			continue;
		slot->vis_deadline_ms = 0;
		if (slot->vis_target < 0 || slot->hidden || slot->vis_offset > 0) {
			slot->vis_target = 0;
			slot->hidden = false;
			bar_vis_apply_node(s, slot);
			bar_vis_ensure_timer(s);
			changed = true;
		}
	}
	bar_vis_update_timer(s);
	if (changed) {
		server_bar_sync_mirrors(s);
		wm_update_launcher(s);
		wm_update_panel(s);
	}
}

void wm_bar_visibility_changed(struct polaris_server *s) {
	if (!s)
		return;
	const char *mode = bar_vis_mode(s);
	if (strcmp(mode, "dodge") != 0 &&
		!(strcmp(mode, "autohide") == 0 && bar_vis_keep_visible(s)))
		return;
	int64_t now = mono_ms();
	int delay = bar_vis_delay_ms(s);
	bool keep = bar_vis_keep_visible(s);
	bool changed = false;
	struct polaris_toplevel *bar;
	wl_list_for_each(bar, &s->toplevels, link) {
		if (!bar->is_bar || !bar->mapped || !bar->frame_tree)
			continue;
		struct polaris_bar *slot = server_bar_slot_for_toplevel(s, bar);
		if (!slot)
			continue;
		bool overlap = bar_vis_window_overlaps(s, bar);
		if (keep) {
			slot->vis_deadline_ms = 0;
			if (slot->vis_target < 0 || slot->hidden) {
				slot->vis_target = 0;
				slot->hidden = false;
				bar_vis_apply_node(s, slot);
				bar_vis_ensure_timer(s);
			}
			continue;
		}
		if (overlap) {
			if (slot->vis_target < 0)
				continue;
			if (delay == 0) {
				slot->vis_target = -1;
				slot->vis_deadline_ms = 0;
				bar_vis_apply_node(s, slot);
				bar_vis_ensure_timer(s);
				changed = true;
			} else {
				if (!slot->vis_deadline_ms)
					slot->vis_deadline_ms = now + delay;
				bar_vis_ensure_timer(s);
			}
		} else {
			slot->vis_deadline_ms = 0;
			if (slot->vis_target < 0 || slot->hidden) {
				slot->vis_target = 0;
				slot->hidden = false;
				bar_vis_apply_node(s, slot);
				bar_vis_ensure_timer(s);
				changed = true;
			}
		}
	}
	if (changed)
		bar_vis_ensure_timer(s);
	bar_vis_update_timer(s);
}

void wm_bar_popup_delta(struct polaris_server *s, int delta) {
	if (!s)
		return;
	s->bar_vis_popups += delta;
	if (s->bar_vis_popups < 0)
		s->bar_vis_popups = 0;
	if (s->bar_vis_popups == 0)
		wm_bar_visibility_changed(s);
}

static int wm_bar_vis_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->bar_vis_timer)
		return 0;
	const char *mode = bar_vis_mode(s);
	if (strcmp(mode, "always") == 0 || strcmp(mode, "below") == 0) {
		wl_event_source_timer_update(s->bar_vis_timer, 0);
		return 0;
	}
	int64_t now = mono_ms();
	bool animating = false, pending = false;
	struct polaris_toplevel *bar;
	wl_list_for_each(bar, &s->toplevels, link) {
		if (!bar->is_bar || !bar->mapped || !bar->frame_tree)
			continue;
		struct polaris_bar *slot = server_bar_slot_for_toplevel(s, bar);
		if (!slot)
			continue;
		const char *edge = slot->edge[0] ? slot->edge : s->config.bar_position;
		int travel = bar_vis_travel(s, edge);
		bool keep = bar_vis_keep_visible(s);
		if (slot->vis_deadline_ms && now >= slot->vis_deadline_ms) {
			slot->vis_deadline_ms = 0;
			if (!keep)
				slot->vis_target = -1;
		}
		int step = travel;
		if (s->config.animations && travel > 0) {
			step = travel / 10;
			if (step < 2)
				step = 2;
		}
		if (slot->vis_target < 0) {
			int next = slot->vis_offset + step;
			if (next > travel)
				next = travel;
			slot->vis_offset = next;
			if (next < travel)
				animating = true;
			else if (!slot->hidden) { slot->hidden = true; bar->visible = false; }
			bar_vis_apply_node(s, slot);
		} else {
			if (slot->vis_offset > 0) {
				int next = slot->vis_offset - step;
				if (next < 0)
					next = 0;
				slot->vis_offset = next;
				if (next == 0 && slot->hidden)
					slot->hidden = false;
				if (next > 0)
					animating = true;
				bar_vis_apply_node(s, slot);
			}
		}
		if (slot->vis_deadline_ms)
			pending = true;
		if (!slot->hidden && slot->vis_offset > 0)
			animating = true;
		if (slot->hidden && slot->vis_offset < travel)
			animating = true;
	}
	if (animating) {
		wl_event_source_timer_update(s->bar_vis_timer, 16);
	} else if (pending) {
		int64_t soon = 0;
		struct polaris_toplevel *b2;
		wl_list_for_each(b2, &s->toplevels, link) {
			struct polaris_bar *sl2 = server_bar_slot_for_toplevel(s, b2);
			if (sl2 && sl2->vis_deadline_ms) {
				int64_t d = sl2->vis_deadline_ms - now;
				if (d < 1)
					d = 1;
				if (!soon || d < soon)
					soon = d;
			}
		}
		wl_event_source_timer_update(s->bar_vis_timer, soon > 0 ? (uint32_t)soon : 16);
	} else {
		wl_event_source_timer_update(s->bar_vis_timer, 0);
	}
	return 0;
}
void wm_bar_autohide_motion(struct polaris_server *s, double lx, double ly) {
	if (!s || strcmp(bar_vis_mode(s), "autohide") != 0)
		return;
	double sc = s->config.ui_scale;
	if (sc < 0.5)
		sc = 0.5;
	if (sc > 2.0)
		sc = 2.0;
	int strip = (int)lround(3.0 * sc);
	if (strip < 2)
		strip = 2;
	int64_t now = mono_ms();
	int delay = bar_vis_delay_ms(s);
	bool keep = bar_vis_keep_visible(s);
	bool changed = false;
	struct polaris_toplevel *bar;
	wl_list_for_each(bar, &s->toplevels, link) {
		if (!bar->is_bar || !bar->mapped || !bar->frame_tree)
			continue;
		struct polaris_bar *slot = server_bar_slot_for_toplevel(s, bar);
		struct polaris_output *po = server_bar_output(s, bar);
		if (!slot || !po || !po->wlr_output)
			continue;
		const char *pos = server_toplevel_bar_edge(s, bar);
		struct wlr_box ob = server_output_box(s, po->wlr_output);
		if (ob.width <= 0 || ob.height <= 0)
			continue;
		bool in_reveal = false;
		if (strcmp(pos, "left") == 0)
			in_reveal = lx >= ob.x && lx < ob.x + strip &&
				ly >= ob.y && ly < ob.y + ob.height;
		else if (strcmp(pos, "right") == 0)
			in_reveal = lx >= ob.x + ob.width - strip && lx < ob.x + ob.width &&
				ly >= ob.y && ly < ob.y + ob.height;
		else if (server_bar_edge_is_top(pos))
			in_reveal = ly >= ob.y && ly < ob.y + strip &&
				lx >= ob.x && lx < ob.x + ob.width;
		else
			in_reveal = ly >= ob.y + ob.height - strip && ly < ob.y + ob.height &&
				lx >= ob.x && lx < ob.x + ob.width;
		struct wlr_box bb = wm_toplevel_box(bar);
		/* While sliding in, the box is still partly off-screen; count the
		 * revealed part so leaving it again starts the hide delay. */
		bool inside = lx >= bb.x && lx < bb.x + bb.width &&
			ly >= bb.y && ly < bb.y + bb.height;
		bool inside_strip = in_reveal;
		if (slot->hidden && slot->vis_target < 0 && !in_reveal && !inside) {
			slot->vis_deadline_ms = 0;
			continue;
		}
		if (slot->hidden) {
			if (in_reveal && slot->vis_target < 0) {
				slot->vis_target = 0;
				slot->vis_deadline_ms = 0;
				slot->hidden = false;
				bar_vis_apply_node(s, slot);
				bar_vis_ensure_timer(s);
				changed = true;
			}
			continue;
		}
		/* Shown (or sliding in): stay while the pointer is on the bar, in the
		 * edge strip, or a menu/popup opened from it is active. */
		if (inside || inside_strip || keep) {
			slot->vis_deadline_ms = 0;
			if (slot->vis_target < 0) {
				slot->vis_target = 0;
				bar_vis_apply_node(s, slot);
				bar_vis_ensure_timer(s);
				changed = true;
			}
			continue;
		}
		if (slot->vis_target < 0)
			continue;
		if (delay == 0) {
			slot->vis_target = -1;
			slot->vis_deadline_ms = 0;
			bar_vis_apply_node(s, slot);
			bar_vis_ensure_timer(s);
			changed = true;
		} else {
			if (!slot->vis_deadline_ms)
				slot->vis_deadline_ms = now + delay;
			bar_vis_ensure_timer(s);
		}
	}
	if (changed)
		bar_vis_ensure_timer(s);
	bar_vis_update_timer(s);
	if (changed)
		server_bar_sync_mirrors(s);
}
void wm_update_launcher(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->is_launcher || !t->mapped)
			continue;
		t->geom = launcher_geometry(s, t->geom);
		wm_apply_geometry(t);
	}
}

void wm_update_panel(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t = s->panel_toplevel;
	if (!t || !t->mapped)
		return;
	t->geom = panel_geometry(s, t->geom);
	wm_apply_geometry(t);
}

void wm_update_desktop(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t = s->desktop_toplevel;
	if (!t || !t->mapped)
		return;
	t->geom = desktop_geometry(s);
	wm_apply_geometry(t);
}

/* Show desktop: minimize every normal window on the current workspace and remember
 * their ids so the same toggle brings them back. Windows closed in the meantime are
 * skipped on restore. */
void wm_show_desktop(struct polaris_server *s, bool on) {
	if (!s)
		return;
	if (on) {
		if (!s->showdesktop) {
			s->nshowdesk = 0;
			struct polaris_workspace *ws = &s->workspaces[s->current_workspace];
			struct polaris_toplevel *t;
			wl_list_for_each_reverse(t, &ws->windows, ws_link) {
				if (s->nshowdesk >= (int)(sizeof(s->showdesk_ids) / sizeof(s->showdesk_ids[0])))
					break;
				if (!t->mapped || t->minimized || t->is_bar || t->is_launcher ||
					t->is_panel || t->is_desktop || t->override_redirect)
					continue;
				s->showdesk_ids[s->nshowdesk++] = t->id;
			}
		}
		s->showdesktop = true;
		for (int i = 0; i < s->nshowdesk; i++) {
			struct polaris_toplevel *t = server_toplevel_by_id(s, s->showdesk_ids[i]);
			if (t && t->mapped && t->workspace == s->current_workspace && !t->minimized)
				wm_toplevel_minimize(t, true);
		}
	} else {
		s->showdesktop = false;
		for (int i = s->nshowdesk - 1; i >= 0; i--) {
			struct polaris_toplevel *t = server_toplevel_by_id(s, s->showdesk_ids[i]);
			if (t && t->mapped && t->minimized && t->workspace == s->current_workspace)
				wm_toplevel_minimize(t, false);
		}
		s->nshowdesk = 0;
	}
	server_notify_changed(s);
}

/* ------------------------------------------------------------------ interactive move/resize */

void wm_begin_interactive(struct polaris_toplevel *t, enum cursor_mode mode, uint32_t edges) {
	if (!t || !t->mapped || (mode != CUR_MOVE && mode != CUR_RESIZE))
		return;
	if (t->is_bar || t->is_launcher || t->is_panel || t->is_desktop || t->override_redirect)
		return;
	struct polaris_server *s = t->server;
	server_blur_set_interactive(s, true);

	struct wlr_box before = wm_toplevel_box(t);
	double cx = s->cursor ? s->cursor->x : before.x + before.width / 2.0;
	double cy = s->cursor ? s->cursor->y : before.y + before.height / 2.0;
	double rel_x = before.width > 0 ? (cx - before.x) / before.width : 0.5;
	double rel_y = before.height > 0 ? (cy - before.y) / before.height : 0.5;
	if (rel_x < 0)
		rel_x = 0;
	if (rel_x > 1)
		rel_x = 1;
	if (rel_y < 0)
		rel_y = 0;
	if (rel_y > 1)
		rel_y = 1;

	bool special = t->fullscreen || t->maximized || t->snap_zone || (t->tiled && !t->floating);
	if (special) {
		/* Dragging a tiled/maximized/snapped/fullscreen window turns it into a
		 * floating window; the cursor keeps its relative position in the frame. */
		struct wlr_box freeb = before;
		bool have_saved = t->has_saved && t->saved_geom.width >= 160 && t->saved_geom.height >= 100;
		if (have_saved)
			freeb = t->saved_geom;
		struct polaris_output *po = toplevel_output(t);
		struct wlr_box wa = po ? server_work_area(s, po->wlr_output)
			: (struct wlr_box){0, 0, 1280, 800};
		if (!have_saved && t->tiled && !t->floating) {
			if (freeb.width > wa.width * 3 / 4)
				freeb.width = wa.width * 3 / 4;
			if (freeb.height > wa.height * 3 / 4)
				freeb.height = wa.height * 3 / 4;
		}
		if (freeb.width > wa.width)
			freeb.width = wa.width;
		if (freeb.height > wa.height)
			freeb.height = wa.height;
		if (freeb.width < 160)
			freeb.width = 160;
		if (freeb.height < 100)
			freeb.height = 100;
		if (t->fullscreen) {
			t->fullscreen = false;
			toplevel_set_fullscreen_g(t, false);
			if (t->frame_tree) {
				wlr_scene_node_reparent(&t->frame_tree->node, s->layer_windows);
				if (t->in_ws_list)
					wlr_scene_node_raise_to_top(&t->frame_tree->node);
			}
		}
		if (t->maximized) {
			t->maximized = false;
			toplevel_set_maximized_g(t, false);
		}
		t->snap_zone = SNAP_NONE;
		if (t->tiled && !t->floating) {
			t->tiled = false;
			if (t->xdg)
				toplevel_set_tiled_g(t, 0);
			t->last_tiled_edges = 0;
		}
		t->floating = true;
		t->has_saved = false;
		toplevel_clamp_outer(t, &freeb.width, &freeb.height);
		t->geom = freeb;
		t->geom.x = (int)lround(cx - rel_x * t->geom.width);
		t->geom.y = (int)lround(cy - rel_y * t->geom.height);
		wm_apply_geometry(t);
		foreign_toplevel_sync(t);
	}

	struct wlr_box b = wm_toplevel_box(t);
	if (mode == CUR_RESIZE && edges == 0)
		edges = WLR_EDGE_RIGHT | WLR_EDGE_BOTTOM;
	wm_focus(s, t);
	s->grabbed = t;
	s->cursor_mode = mode;
	s->grab_edges = edges;
	if (s->grab_button == 0)
		s->grab_button = BTN_LEFT;
	s->grab_geobox = b;
	if (mode == CUR_MOVE) {
		s->grab_x = cx - b.x;
		s->grab_y = cy - b.y;
	} else {
		s->grab_x = cx;
		s->grab_y = cy;
	}
	if (t->xdg && t->mapped)
		toplevel_set_resizing_g(t, mode == CUR_RESIZE);
	if (special)
		server_notify_changed(s);
}

void wm_end_interactive(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t = s->grabbed;
	enum cursor_mode mode = s->cursor_mode;
	server_blur_set_interactive(s, false);
	s->cursor_mode = CUR_NORMAL;
	s->grabbed = NULL;
	s->grab_edges = 0;
	s->grab_button = 0;
	if (t && t->xdg && t->mapped)
		toplevel_set_resizing_g(t, false);
	if (t && mode == CUR_RESIZE && t->mapped)
		wm_apply_geometry(t);
	if (t && toplevel_x11(t) && t->mapped)
		wm_apply_geometry(t);
	if (s->cursor)
		server_cursor_reset(s);
	if (t && t->mapped) {
		foreign_toplevel_sync(t);
		server_notify_changed(s);
	}
}

/* ------------------------------------------------------------------ theme */

void wm_apply_theme(struct polaris_server *s) {
	if (!s)
		return;
	if (s->bg_rect) {
		double bgd[4];
		ptheme_rgba(s->theme.bg, &bgd[0], &bgd[1], &bgd[2], &bgd[3]);
		float bg[4] = { (float)bgd[0], (float)bgd[1], (float)bgd[2], (float)bgd[3] };
		wlr_scene_rect_set_color(s->bg_rect, bg);
	}
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		float bcol[4];
		toplevel_border_color(t, bcol);
		for (int i = 0; i < 4; i++)
			if (t->fx_border[i])
				wlr_scene_rect_set_color(t->fx_border[i], bcol);
		if (!t->mapped)
			continue;
		t->title_dirty = true;
		if (t->title_w > 0 && t->title_offset > 0)
			titlebar_update(t, t->title_w, t->title_offset);
	}
}

/* ------------------------------------------------------------------ XWayland */

static void x11_sync_title(struct polaris_toplevel *t) {
	const char *title = (t && t->xsurface && t->xsurface->title) ? t->xsurface->title : "";
	snprintf(t->title, sizeof(t->title), "%s", title);
	t->title_dirty = true;
	if (t->mapped && t->title_offset > 0)
		titlebar_update(t, t->title_w, t->title_offset);
	foreign_toplevel_sync(t);
}

static void handle_x11_associate(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_associate);
	struct wlr_xwayland_surface *xs = t->xsurface;
	if (!xs || !xs->surface)
		return;
	if (t->scene_tree) {
		/* SceneFX 0.5's set_transparency_mask_source(blur, NULL) dereferences
		 * the NULL source when a mask is linked. Destroying the scene tree
		 * unlinks the mask through the buffer's own destroy path instead. */
		t->fx_mask = NULL;
		wlr_scene_node_destroy(&t->scene_tree->node);
		t->scene_tree = NULL;
		t->scene_surface = NULL;
	}
	t->scene_tree = wlr_scene_tree_create(t->frame_tree);
	if (!t->scene_tree)
		return;
	t->scene_surface = wlr_scene_surface_create(t->scene_tree, xs->surface);
	if (!t->scene_surface) {
		wlr_scene_node_destroy(&t->scene_tree->node);
		t->scene_tree = NULL;
		return;
	}
	if (t->titlebar)
		wlr_scene_node_raise_to_top(&t->titlebar->node);
	t->map.notify = handle_map;
	wl_signal_add(&xs->surface->events.map, &t->map);
	t->unmap.notify = handle_unmap;
	wl_signal_add(&xs->surface->events.unmap, &t->unmap);
	t->x11_surface_attached = true;
	x11_sync_title(t);
	if (xs->decorations & WLR_XWAYLAND_SURFACE_DECORATIONS_NO_TITLE) {
		t->csd = true;
		t->title_dirty = true;
	}
	if (xs->surface->mapped) {
		wm_toplevel_fx_refresh_mask(t);
		wm_toplevel_map(t);
		wm_toplevel_fx_refresh_mask(t);
		wm_toplevel_apply_opacity(t);
		wm_toplevel_fx_apply_corners(t);
	}
}

static void handle_x11_dissociate(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_dissociate);
	if (t->x11_surface_attached) {
		wl_list_remove(&t->map.link);
		wl_list_remove(&t->unmap.link);
		t->x11_surface_attached = false;
	}
	if (t->mapped)
		wm_toplevel_unmap(t);
	if (t->scene_tree) {
		/* See handle_x11_associate: let scene-tree destruction unlink the mask. */
		t->fx_mask = NULL;
		wlr_scene_node_destroy(&t->scene_tree->node);
		t->scene_tree = NULL;
	}
	t->scene_surface = NULL;
}

static void handle_x11_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_destroy);
	wm_toplevel_destroy(t);
}

static void handle_x11_set_title(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_set_title);
	x11_sync_title(t);
	server_notify_changed(t->server);
}

static void handle_x11_set_class(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_set_class);
	foreign_toplevel_sync(t);
	server_notify_changed(t->server);
}

static void handle_x11_set_decorations(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_set_decorations);
	if (!t || !t->xsurface)
		return;
	bool want = (t->xsurface->decorations & WLR_XWAYLAND_SURFACE_DECORATIONS_NO_TITLE) != 0;
	if (t->csd == want)
		return;
	t->csd = want;
	t->title_dirty = true;
	if (t->mapped) {
		wm_apply_geometry(t);
		server_notify_changed(t->server);
	}
}

static void handle_x11_set_size_hints(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_set_size_hints);
	if (!t || !t->mapped || !t->floating || t->maximized || t->fullscreen || t->snap_zone)
		return;
	int w = t->geom.width, h = t->geom.height;
	toplevel_clamp_outer(t, &w, &h);
	if (w != t->geom.width || h != t->geom.height) {
		t->geom.width = w;
		t->geom.height = h;
		wm_apply_geometry(t);
	}
}

static void handle_x11_request_configure(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_request_configure);
	struct wlr_xwayland_surface_configure_event *ev = data;
	struct wlr_xwayland_surface *xs = t->xsurface;
	if (!xs || !ev)
		return;
	if (t->override_redirect) {
		int x = xs->x, y = xs->y;
		int w = xs->width > 1 ? xs->width : 1;
		int h = xs->height > 1 ? xs->height : 1;
		if (ev->mask & XCB_CONFIG_WINDOW_X)
			x = ev->x;
		if (ev->mask & XCB_CONFIG_WINDOW_Y)
			y = ev->y;
		if (ev->mask & XCB_CONFIG_WINDOW_WIDTH)
			w = ev->width;
		if (ev->mask & XCB_CONFIG_WINDOW_HEIGHT)
			h = ev->height;
		if (w < 1)
			w = 1;
		if (h < 1)
			h = 1;
		if (w > 32767)
			w = 32767;
		if (h > 32767)
			h = 32767;
		wlr_xwayland_surface_configure(xs, (int16_t)x, (int16_t)y, (uint16_t)w, (uint16_t)h);
		t->geom = (struct wlr_box){ x, y, w, h };
		wm_apply_geometry(t);
		return;
	}
	if (t->mapped) {
		/* Answer with our geometry even if it has not changed. */
		t->last_pw = 0;
		t->last_ph = 0;
		wm_apply_geometry(t);
	}
}

static void handle_x11_request_move(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_request_move);
	if (!t->xsurface || t->override_redirect)
		return;
	wm_begin_interactive(t, CUR_MOVE, 0);
}

static void handle_x11_request_resize(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_request_resize);
	struct wlr_xwayland_resize_event *ev = data;
	if (!t->xsurface || t->override_redirect)
		return;
	wm_begin_interactive(t, CUR_RESIZE, ev ? ev->edges : 0);
}

static void handle_x11_request_maximize(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_request_maximize);
	if (t->override_redirect || !t->xsurface)
		return;
	/* Mirror the state the client asked for: the event also fires when an
	 * X11 window clears _NET_WM_STATE_MAXIMIZED_* (for example on unmaximize),
	 * so forcing true here made such windows impossible to restore. */
	bool horz = t->xsurface->maximized_horz;
	bool vert = t->xsurface->maximized_vert;
	bool want = horz || vert;
	if (want != t->maximized)
		wm_toplevel_set_maximized(t, want);
	else
		/* Echo the exact requested atoms: a client clearing one half must not
		 * have it re-added while Polaris still reports the window maximized. */
		wlr_xwayland_surface_set_maximized(t->xsurface, horz, vert);
}

static void handle_x11_request_fullscreen(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_request_fullscreen);
	if (t->override_redirect || !t->xsurface)
		return;
	bool want = t->xsurface->fullscreen;
	if (want != t->fullscreen)
		wm_toplevel_set_fullscreen(t, want);
	else
		wlr_xwayland_surface_set_fullscreen(t->xsurface, t->fullscreen);
}

static void handle_x11_request_minimize(struct wl_listener *listener, void *data) {
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_request_minimize);
	struct wlr_xwayland_minimize_event *ev = data;
	if (t->override_redirect)
		return;
	wm_toplevel_minimize(t, ev ? ev->minimize : true);
}

static void handle_x11_request_close(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_toplevel *t = wl_container_of(listener, t, x11_request_close);
	wm_toplevel_close(t);
}

static void wm_x11_toplevel_create(struct polaris_server *s, struct wlr_xwayland_surface *xs) {
	if (!s || !xs)
		return;
	struct polaris_toplevel *t = xcalloc(1, sizeof(*t));
	t->server = s;
	t->xsurface = xs;
	t->is_x11 = true;
	t->override_redirect = xs->override_redirect;
	t->id = s->next_id++;
	t->workspace = s->current_workspace;
	t->floating = true;
	t->tiled = false;
	t->geom = (struct wlr_box){ 0, 0, 800, 560 };
	if (xs->width > 0 && xs->height > 0) {
		t->geom.width = xs->width;
		t->geom.height = xs->height;
	}
	t->title_dirty = true;
	t->rule_opacity = -1;
	t->rule_transparency = -1;
	t->rule_blur = -1;
	xs->data = t;
	t->frame_tree = wlr_scene_tree_create(t->override_redirect ? s->layer_overlay : s->layer_windows);
	if (!t->frame_tree) {
		xs->data = NULL;
		free(t);
		return;
	}
	t->frame_tree->node.data = t;
	t->fx_shadow = fx_shadow_create(t->frame_tree, 0.0f);
	t->fx_blur = fx_blur_create(t->frame_tree, NULL);
	t->titlebar = wlr_scene_buffer_create(t->frame_tree, NULL);
	if (t->titlebar) {
		wlr_scene_node_set_enabled(&t->titlebar->node, false);
		wlr_scene_node_raise_to_top(&t->titlebar->node);
	}
	wm_toplevel_borders_create(t);
	wlr_scene_node_set_enabled(&t->frame_tree->node, false);
	wl_list_insert(s->toplevels.prev, &t->link);
	wl_list_init(&t->ws_link);
	wl_list_init(&t->tile_link);

	t->x11_associate.notify = handle_x11_associate;
	wl_signal_add(&xs->events.associate, &t->x11_associate);
	t->x11_dissociate.notify = handle_x11_dissociate;
	wl_signal_add(&xs->events.dissociate, &t->x11_dissociate);
	t->x11_destroy.notify = handle_x11_destroy;
	wl_signal_add(&xs->events.destroy, &t->x11_destroy);
	t->x11_set_title.notify = handle_x11_set_title;
	wl_signal_add(&xs->events.set_title, &t->x11_set_title);
	t->x11_set_class.notify = handle_x11_set_class;
	wl_signal_add(&xs->events.set_class, &t->x11_set_class);
	t->x11_set_decorations.notify = handle_x11_set_decorations;
	wl_signal_add(&xs->events.set_decorations, &t->x11_set_decorations);
	t->x11_set_size_hints.notify = handle_x11_set_size_hints;
	wl_signal_add(&xs->events.set_size_hints, &t->x11_set_size_hints);
	t->x11_request_configure.notify = handle_x11_request_configure;
	wl_signal_add(&xs->events.request_configure, &t->x11_request_configure);
	t->x11_request_move.notify = handle_x11_request_move;
	wl_signal_add(&xs->events.request_move, &t->x11_request_move);
	t->x11_request_resize.notify = handle_x11_request_resize;
	wl_signal_add(&xs->events.request_resize, &t->x11_request_resize);
	t->x11_request_maximize.notify = handle_x11_request_maximize;
	wl_signal_add(&xs->events.request_maximize, &t->x11_request_maximize);
	t->x11_request_fullscreen.notify = handle_x11_request_fullscreen;
	wl_signal_add(&xs->events.request_fullscreen, &t->x11_request_fullscreen);
	t->x11_request_minimize.notify = handle_x11_request_minimize;
	wl_signal_add(&xs->events.request_minimize, &t->x11_request_minimize);
	t->x11_request_close.notify = handle_x11_request_close;
	wl_signal_add(&xs->events.request_close, &t->x11_request_close);
	t->x11_meta_listeners = true;
	if (xs->title)
		snprintf(t->title, sizeof(t->title), "%s", xs->title);
	LOG_DEBUG("new x11 toplevel id=%d override=%d", t->id, xs->override_redirect ? 1 : 0);
}

static void handle_xwayland_new_surface(struct wl_listener *listener, void *data) {
	struct polaris_server *s = wl_container_of(listener, s, xwayland_new_surface);
	struct wlr_xwayland_surface *xs = data;
	wm_x11_toplevel_create(s, xs);
}

static void handle_xwayland_ready(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_server *s = wl_container_of(listener, s, xwayland_ready);
	if (!s)
		return;
	const char *name = s->xwayland && s->xwayland->display_name ?
		s->xwayland->display_name : "(unknown)";
	LOG_INFO("XWayland ready (DISPLAY=%s)", name);
	/* Now that DISPLAY is known, publish it for D-Bus-activated services. */
	server_publish_session_env(s);
}

void server_xwayland_init(struct polaris_server *s) {
	if (!s || strcmp(s->config.xwayland, "auto") != 0)
		return;
	struct wlr_xwayland *x = wlr_xwayland_create(s->display, s->compositor, true);
	if (!x) {
		LOG_WARN("XWayland unavailable; continuing without X11 support");
		return;
	}
	s->xwayland = x;
	if (s->seat)
		wlr_xwayland_set_seat(x, s->seat);
	s->xwayland_new_surface.notify = handle_xwayland_new_surface;
	wl_signal_add(&x->events.new_surface, &s->xwayland_new_surface);
	s->xwayland_ready.notify = handle_xwayland_ready;
	wl_signal_add(&x->events.ready, &s->xwayland_ready);
	LOG_INFO("XWayland starting (lazy, DISPLAY=%s)",
		x->display_name ? x->display_name : "(pending)");
}

void server_xwayland_fini(struct polaris_server *s) {
	if (!s || !s->xwayland)
		return;
	wl_list_remove(&s->xwayland_new_surface.link);
	wl_list_remove(&s->xwayland_ready.link);
	wlr_xwayland_destroy(s->xwayland);
	s->xwayland = NULL;
}
