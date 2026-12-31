#define _GNU_SOURCE
#include "server.h"
#include "util.h"
#include "log.h"
#include "desktop.h"
#include "state.h"
#include "wallpaper.h"
#include "stall.h"
#include "media.h"
#include "tray.h"

#include <cairo/cairo.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <wlr/render/allocator.h>
#include <wlr/render/drm_format_set.h>
#include <wlr/render/wlr_texture.h>
#include <scenefx/types/wlr_scene.h>
#include <wlr/types/wlr_output.h>

/* ------------------------------------------------------------------ output buffering */


static void client_update_events(struct ipc_client *c) {
	if (!c || !c->source)
		return;
	uint32_t mask;
	if (c->closing) {
		/* A closing client only waits for its own callback to flush any
		 * pending reply and reap it. It is never freed from another
		 * client's callback (see ipc_broadcast_snapshot). */
		mask = WL_EVENT_WRITABLE;
	} else {
		/* While a deferred reply (async screenshot) is outstanding, stop
		 * reading more commands from this client until it is answered. */
		mask = c->pending_shot ? 0 : WL_EVENT_READABLE;
		if (c->outlen > 0)
			mask |= WL_EVENT_WRITABLE;
	}
	wl_event_source_fd_update(c->source, mask);
}

void ipc_client_close(struct ipc_client *c) {
	if (!c)
		return;
	if (c->pending_shot) {
		shot_job_detach(c->pending_shot);
		c->pending_shot = NULL;
	}
	if (c->source) {
		wl_event_source_remove(c->source);
		c->source = NULL;
	}
	if (c->fd >= 0) {
		close(c->fd);
		c->fd = -1;
	}
	wl_list_remove(&c->link);
	free(c);
}

static void client_flush_out(struct ipc_client *c) {
	if (!c || c->fd < 0) {
		if (c) {
			c->closing = true;
			c->outlen = 0;
		}
		return;
	}
	while (c->outlen > 0) {
		ssize_t n = send(c->fd, c->outbuf, c->outlen, MSG_NOSIGNAL);
		if (n > 0) {
			memmove(c->outbuf, c->outbuf + n, c->outlen - (size_t)n);
			c->outlen -= (size_t)n;
			continue;
		}
		if (n < 0 && errno == EINTR)
			continue;
		if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
			break;
		c->closing = true;
		c->outlen = 0;
		break;
	}
	client_update_events(c);
}

static void client_write_raw(struct ipc_client *c, const char *data, size_t len) {
	if (!c || c->closing)
		return;
	while (len > 0) {
		size_t space = sizeof(c->outbuf) - c->outlen;
		if (space == 0) {
			/* Client is not reading; drop it to protect the compositor.
			 * The client is only marked closing here: the callback that
			 * owns it reaps it, so callers never hold a freed pointer. */
			c->closing = true;
			c->outlen = 0;
			client_update_events(c);
			return;
		}
		size_t n = len < space ? len : space;
		memcpy(c->outbuf + c->outlen, data, n);
		c->outlen += n;
		data += n;
		len -= n;
	}
	client_flush_out(c);
}

static void client_reply(struct ipc_client *c, const char *fmt, ...) {
	char buf[4096];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(buf, sizeof(buf), fmt, ap);
	va_end(ap);
	if (n < 0)
		return;
	size_t len = (size_t)n < sizeof(buf) ? (size_t)n : sizeof(buf) - 1;
	client_write_raw(c, buf, len);
}

static void client_ok(struct ipc_client *c) {
	client_write_raw(c, "ok\n", 3);
}

static void client_err(struct ipc_client *c, const char *msg) {
	char buf[512];
	snprintf(buf, sizeof(buf), "err %s\n", msg ? msg : "error");
	client_write_raw(c, buf, strlen(buf));
}

/* ------------------------------------------------------------------ state JSON / text */

static const char *toplevel_app_id(struct polaris_toplevel *t) {
	return wm_toplevel_app_id(t);
}

static const char *toplevel_state_word(struct polaris_toplevel *t) {
	if (t->minimized)
		return "minimized";
	if (t->fullscreen)
		return "fullscreen";
	if (t->maximized)
		return "maximized";
	if (t->snap_zone)
		return "snapped";
	if (t->floating)
		return "floating";
	return "tiled";
}

static void json_append_toplevel(struct strbuf *sb, struct polaris_toplevel *t, bool active) {
	struct wlr_box b = wm_toplevel_box(t);
	char title[256];
	sanitize_line_field(title, sizeof(title), t->title);
	strbuf_appendf(sb, "{\"id\":%d,\"title\":", t->id);
	strbuf_append_json_string(sb, title);
	strbuf_append(sb, ",\"app_id\":");
	strbuf_append_json_string(sb, toplevel_app_id(t));
	strbuf_appendf(sb, ",\"workspace\":%d,\"state\":\"%s\",\"x\":%d,\"y\":%d,"
		"\"width\":%d,\"height\":%d,\"minimized\":%s,\"maximized\":%s,"
		"\"fullscreen\":%s,\"floating\":%s,\"tiled\":%s,\"active\":%s}",
		t->workspace + 1, toplevel_state_word(t), b.x, b.y, b.width, b.height,
		t->minimized ? "true" : "false", t->maximized ? "true" : "false",
		t->fullscreen ? "true" : "false", t->floating ? "true" : "false",
		(!t->floating) ? "true" : "false", active ? "true" : "false");
}

char *ipc_state_json(struct polaris_server *s) {
	if (!s)
		return NULL;
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "{\"version\":1,\"compositor\":\"polaris\",\"version_str\":\"");
	strbuf_append(&sb, POLARIS_VERSION);
	strbuf_appendf(&sb, "\",\"workspace\":%d,\"workspace_count\":%d,\"tiling\":%s,",
		s->current_workspace + 1, POLARIS_WORKSPACES,
		s->workspaces[s->current_workspace].tiling ? "true" : "false");
	strbuf_appendf(&sb, "\"modifier\":\"%s\",\"focused\":%d,\"windows\":[",
		s->use_alt ? "alt" : "super", s->focused ? s->focused->id : -1);
	bool first = true;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
			continue;
		if (!first)
			strbuf_append(&sb, ",");
		first = false;
		json_append_toplevel(&sb, t, t == s->focused);
	}
	strbuf_append(&sb, "],\"outputs\":[");
	first = true;
	struct polaris_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		if (!o->wlr_output)
			continue;
		if (!first)
			strbuf_append(&sb, ",");
		first = false;
		struct wlr_box ob = server_output_box(s, o->wlr_output);
		strbuf_append(&sb, "{\"name\":");
		strbuf_append_json_string(&sb, o->wlr_output->name ? o->wlr_output->name : "");
		strbuf_appendf(&sb, ",\"x\":%d,\"y\":%d,\"width\":%d,\"height\":%d,\"scale\":%.2f}",
			ob.x, ob.y, ob.width, ob.height, (double)o->wlr_output->scale);
	}
	strbuf_appendf(&sb, "],\"bar\":{\"mapped\":%s,\"height\":%d,\"pid\":%d,\"position\":\"%s\",\"alignment\":\"%s\"},",
		s->bar_mapped ? "true" : "false", s->bar_height_px, (int)s->bar_pid,
		s->config.bar_position, s->config.bar_alignment);
	strbuf_append(&sb, "\"launcher_open\":");
	strbuf_append(&sb, s->launcher_open ? "true" : "false");
	strbuf_appendf(&sb, ",\"panel_open\":%s,\"panel_mode\":\"%s\",\"showdesktop\":%s,\"menu_open\":%s",
		s->panel_open ? "true" : "false", s->panel_mode,
		s->showdesktop ? "true" : "false", wm_menu_is_open(s) ? "true" : "false");
	strbuf_appendf(&sb, ",\"lock_enabled\":%s,\"locked\":%s",
		session_lock_enabled(s) ? "true" : "false",
		session_lock_active(s) ? "true" : "false");
	strbuf_append(&sb, ",\"pinned\":[");
	for (int i = 0; i < s->pinned.count; i++) {
		if (i)
			strbuf_append(&sb, ",");
		strbuf_append_json_string(&sb, s->pinned.ids[i]);
	}
	strbuf_append(&sb, "],\"theme\":");
	strbuf_append_json_string(&sb, s->theme.name);
	strbuf_append(&sb, ",\"font\":");
	strbuf_append_json_string(&sb, s->config.font);
	strbuf_appendf(&sb, ",\"ui_scale\":%.2f", s->config.ui_scale);
	char layout_name[PCONFIG_LAYOUT_LEN] = "us";
	server_keyboard_layout_name(s, server_keyboard_layout_current(s), layout_name,
		sizeof(layout_name));
	strbuf_append(&sb, ",\"keyboard_layout\":");
	strbuf_append_json_string(&sb, layout_name);
	strbuf_appendf(&sb, ",\"keyboard_layout_index\":%d,\"keyboard_layout_count\":%d,\"keyboard_layouts\":",
		server_keyboard_layout_current(s) + 1, server_keyboard_layout_count(s));
	strbuf_append_json_string(&sb, s->config.keyboard_layout);
	strbuf_appendf(&sb, ",\"night_light\":\"%s\",\"night_light_active\":%s,"
		"\"night_light_temp\":%d,\"night_light_from\":\"%s\",\"night_light_to\":\"%s\"",
		s->config.night_light, s->night_light_active ? "true" : "false",
		s->config.night_light_temp, s->config.night_light_from, s->config.night_light_to);
	strbuf_append(&sb, ",\"wallpaper\":");
	strbuf_append_json_string(&sb, s->look.wp_resolved);
	strbuf_append(&sb, ",\"wallpaper_source\":");
	strbuf_append_json_string(&sb, look_source_name(s->look.wp_source));
	strbuf_append(&sb, ",\"wallpaper_fit\":");
	strbuf_append_json_string(&sb, pwall_fit_name(s->look.wp_fit));
	strbuf_appendf(&sb, ",\"wallpaper_live\":%s", s->look.live_hidden ? "true" : "false");
	services_append_state_json(s, &sb);
	osd_append_state_json(s, &sb);
	mesh_append_state_json(s, &sb);
	confirm_append_state_json(s, &sb);
	char *mj = media_state_json(s);
	strbuf_append(&sb, ",\"media\":");
	strbuf_append(&sb, mj ? mj : "{}");
	free(mj);
	char *tj = tray_state_json(s);
	strbuf_append(&sb, ",\"tray\":");
	strbuf_append(&sb, tj ? tj : "[]");
	free(tj);
	strbuf_appendf(&sb, ",\"timestamp\":%lld}", (long long)time(NULL));
	return sb.data;
}

char *ipc_status_json(struct polaris_server *s) {
	if (s)
		mesh_refresh(s);
	return ipc_state_json(s);
}

char *ipc_windows_text(struct polaris_server *s) {
	if (!s)
		return NULL;
	struct strbuf sb;
	strbuf_init(&sb);
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
			continue;
		struct wlr_box b = wm_toplevel_box(t);
		char title[256];
		sanitize_line_field(title, sizeof(title), t->title);
		strbuf_appendf(&sb, "%d %d %s %s %dx%d+%d+%d %s%s\n",
			t->id, t->workspace + 1, toplevel_state_word(t), toplevel_app_id(t),
			b.width, b.height, b.x, b.y, title, t == s->focused ? " [active]" : "");
	}
	if (sb.len == 0)
		strbuf_append(&sb, "none\n");
	return sb.data;
}

static char *ipc_snapshot_text(struct polaris_server *s) {
	struct strbuf sb;
	strbuf_init(&sb);
	if (s->pinned.count == 0) {
		strbuf_append(&sb, "pinned\n");
	} else {
		strbuf_append(&sb, "pinned");
		for (int i = 0; i < s->pinned.count; i++) {
			strbuf_appendf(&sb, " %s", s->pinned.ids[i]);
		}
		strbuf_append(&sb, "\n");
	}
	strbuf_appendf(&sb, "workspace %d %d\n", s->current_workspace + 1,
		s->workspaces[s->current_workspace].tiling ? 1 : 0);
	strbuf_appendf(&sb, "edit %d\n", s->bar_edit ? 1 : 0);
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
			continue;
		char title[256];
		sanitize_line_field(title, sizeof(title), t->title);
		strbuf_appendf(&sb, "window %d %d %s%s%s%s%s %s %s\n", t->id,
			t->workspace + 1,
			(!t->floating) ? "tiled," : "floating,",
			t->minimized ? "minimized," : "",
			t->maximized ? "maximized," : "",
			t->fullscreen ? "fullscreen," : "",
			t == s->focused ? "active" : "",
			toplevel_app_id(t), title);
	}
	strbuf_appendf(&sb, "active %d\n", s->focused ? s->focused->id : -1);
	if (s->notification_count > 0) {
		struct polaris_notification *n = &s->notifications[s->notification_count - 1];
		strbuf_appendf(&sb, "notif %d %s\n", s->notification_count, n->title);
	} else {
		strbuf_append(&sb, "notif 0\n");
	}
	mesh_append_snapshot_line(s, &sb);
	/* Media and tray state use JSON on their own lines; the bar buffers up
	 * to 20 KiB per line. Both are empty/false when no session bus exists. */
	char *mj = media_state_json(s);
	if (mj) {
		strbuf_appendf(&sb, "media %s\n", mj);
		free(mj);
	}
	char *tj = tray_state_json(s);
	if (tj) {
		strbuf_appendf(&sb, "tray %s\n", tj);
		free(tj);
	}
	strbuf_append(&sb, "end\n");
	return sb.data;
}

void ipc_broadcast_snapshot(struct polaris_server *s) {
	if (!s)
		return;
	char *snap = ipc_snapshot_text(s);
	if (!snap)
		return;
	/* Broadcasts run inside other clients' command handling (and inside
	 * server_notify_flush), so a slow subscriber must never be freed here:
	 * client_write_raw only marks it closing and its own event callback
	 * reaps it on the next loop iteration. */
	struct ipc_client *c;
	wl_list_for_each(c, &s->ipc_clients, link) {
		if (!c->subscribed)
			continue;
		client_write_raw(c, snap, strlen(snap));
	}
	free(snap);
}

/* ------------------------------------------------------------------ screenshot */

static bool ensure_dir_p(const char *path) {
	char *tmp = xstrdup(path);
	for (char *q = tmp + 1; *q; q++) {
		if (*q != '/')
			continue;
		*q = 0;
		mkdir(tmp, 0755);
		*q = '/';
	}
	bool ok = mkdir(tmp, 0755) == 0;
	if (!ok) {
		struct stat sb;
		ok = stat(tmp, &sb) == 0 && S_ISDIR(sb.st_mode);
	}
	free(tmp);
	return ok;
}

/* Default screenshots folder: ~/Pictures/Screenshots (created on demand). */
static char *default_screenshot_path(void) {
	const char *home = getenv("HOME");
	char *dir = NULL;
	if (home && *home) {
		char *pictures = xasprintf("%s/Pictures", home);
		char *shots = xasprintf("%s/Screenshots", pictures);
		if (ensure_dir_p(shots))
			dir = xstrdup(shots);
		else if (ensure_dir_p(pictures))
			dir = xstrdup(pictures);
		free(pictures);
		free(shots);
	}
	if (!dir)
		dir = xasprintf("%s", (home && *home) ? home : "/tmp");
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	char ts[32];
	strftime(ts, sizeof(ts), "%Y%m%d-%H%M%S", &tmv);
	char *path = NULL;
	for (int i = 0; i < 1000; i++) {
		free(path);
		if (i == 0)
			path = xasprintf("%s/polaris-%s.png", dir, ts);
		else
			path = xasprintf("%s/polaris-%s-%d.png", dir, ts, i);
		struct stat est;
		if (lstat(path, &est) != 0)
			break;
	}
	free(dir);
	return path;
}

char *ipc_screenshot_default_path(void) {
	return default_screenshot_path();
}

bool ipc_screenshot_default(struct polaris_server *s, char *err, size_t errcap) {
	char *path = default_screenshot_path();
	bool ok = ipc_screenshot(s, path, err, errcap);
	free(path);
	return ok;
}

static void screenshot_done_default(void *ctx, bool ok) {
	(void)ctx;
	if (!ok)
		LOG_WARN("screenshot: write failed");
}

static void screenshot_done_client(void *ctx, bool ok) {
	struct ipc_client *c = ctx;
	if (!c)
		return;
	if (c->pending_shot)
		c->pending_shot = NULL;
	if (ok)
		client_ok(c);
	else
		client_err(c, "write failed");
	client_update_events(c);
}

static struct shot_job *ipc_screenshot_start(struct polaris_server *s, const char *path,
		shot_done_fn done, void *ctx, char *err, size_t errcap) {
	if (!s || !path || !*path) {
		snprintf(err, errcap, "missing path");
		return NULL;
	}
	if (session_lock_active(s)) {
		snprintf(err, errcap, "session is locked");
		return NULL;
	}
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output || !po->scene_output) {
		snprintf(err, errcap, "no output");
		return NULL;
	}
	struct wlr_output *wo = po->wlr_output;
	int w = wo->width, h = wo->height;
	if (w <= 0 || h <= 0 || w > 16384 || h > 16384) {
		snprintf(err, errcap, "bad output size");
		return NULL;
	}

	/* wlr_scene_output_build_state renders into the output's swapchain and
	 * publishes the rendered buffer in state.buffer. Warm night light tint is
	 * hidden during capture so screenshots show untinted colours. */
	screenshot_fx_cancel(s);
	struct wlr_output_state state;
	wlr_output_state_init(&state);
	bool hid_night = nightlight_capture_hide(s);
	bool rendered = wlr_scene_output_build_state(po->scene_output, &state, NULL);
	nightlight_capture_restore(s, hid_night);
	if (!rendered || !state.buffer) {
		wlr_output_state_finish(&state);
		snprintf(err, errcap, "render failed");
		return NULL;
	}
	void *data = NULL;
	uint32_t format = 0;
	size_t stride = 0;
	bool owned_data = false;
	if (!wlr_buffer_begin_data_ptr_access(state.buffer, WLR_BUFFER_DATA_PTR_ACCESS_READ,
			&data, &format, &stride) || !data) {
		/* GLES2/FX output buffers (dmabuf or GL FBO) cannot be mapped
		 * directly: import the rendered buffer as a texture and read it back. */
		int bw0 = state.buffer->width;
		int bh0 = state.buffer->height;
		if (bw0 <= 0 || bh0 <= 0 || bw0 > 16384 || bh0 > 16384) {
			wlr_output_state_finish(&state);
			snprintf(err, errcap, "bad buffer");
			return NULL;
		}
		struct wlr_texture *tex = wlr_texture_from_buffer(s->renderer, state.buffer);
		size_t st = (size_t)bw0 * 4;
		unsigned char *pixels = tex ? calloc(1, st * (size_t)bh0) : NULL;
		struct wlr_texture_read_pixels_options ro = {
			.data = pixels,
			.format = DRM_FORMAT_ARGB8888,
			.stride = (uint32_t)st,
			.dst_x = 0, .dst_y = 0,
			.src_box = { .x = 0, .y = 0, .width = bw0, .height = bh0 },
		};
		bool read_ok = pixels && tex && wlr_texture_read_pixels(tex, &ro);
		if (tex)
			wlr_texture_destroy(tex);
		if (!read_ok) {
			free(pixels);
			wlr_output_state_finish(&state);
			snprintf(err, errcap, "buffer access failed");
			return NULL;
		}
		data = pixels;
		format = DRM_FORMAT_ARGB8888;
		stride = st;
		owned_data = true;
	}
	int bw = state.buffer->width;
	int bh = state.buffer->height;
	if (bw <= 0 || bh <= 0 || bw > 16384 || bh > 16384 ||
		stride < (size_t)bw * 4) {
		if (!owned_data)
			wlr_buffer_end_data_ptr_access(state.buffer);
		else
			free(data);
		wlr_output_state_finish(&state);
		snprintf(err, errcap, "bad buffer");
		return NULL;
	}
	/* Opaque XRGB buffers carry an unused alpha byte that may be zero;
	 * decode those as RGB24 so the PNG is not interpreted as transparent. */
	bool xrgb = format == DRM_FORMAT_XRGB8888;
	struct wlr_box obox = server_output_box(s, wo);
	if (obox.width <= 0 || obox.height <= 0) {
		obox.x = 0;
		obox.y = 0;
		obox.width = w;
		obox.height = h;
	}
	struct shot_job *job = shot_job_start(s, data, bw, bh, (int)stride, xrgb,
		path, "Screenshot saved", obox.x, obox.y, obox.width, obox.height,
		true, done, ctx, err, errcap);
	if (owned_data)
		free(data);
	else
		wlr_buffer_end_data_ptr_access(state.buffer);
	wlr_output_state_finish(&state);
	if (!job && (!err || !err[0]))
		snprintf(err, errcap, "write failed");
	return job;
}

bool ipc_screenshot(struct polaris_server *s, const char *path, char *err, size_t errcap) {
	return ipc_screenshot_start(s, path, screenshot_done_default, NULL, err, errcap) != NULL;
}

/* ------------------------------------------------------------------ command dispatch */

static struct polaris_toplevel *find_target(struct polaris_server *s, const char *arg) {
	if (!arg)
		return s->focused;
	if (strcmp(arg, "focused") == 0 || strcmp(arg, "active") == 0)
		return s->focused;
	char *end = NULL;
	long id = strtol(arg, &end, 10);
	if (!end || *end != 0)
		return NULL;
	return server_toplevel_by_id(s, (int)id);
}

static int parse_ws(const char *arg) {
	if (!arg)
		return -1;
	char *end = NULL;
	long v = strtol(arg, &end, 10);
	if (!end || *end != 0)
		return -1;
	if (v < 1 || v > POLARIS_WORKSPACES)
		return -1;
	return (int)v - 1;
}

static bool parse_onoff(const char *arg, bool current) {
	if (!arg)
		return !current;
	if (strcmp(arg, "on") == 0 || strcmp(arg, "1") == 0 || strcmp(arg, "true") == 0)
		return true;
	if (strcmp(arg, "off") == 0 || strcmp(arg, "0") == 0 || strcmp(arg, "false") == 0)
		return false;
	return current;
}

static int snap_parse(const char *z) {
	if (!z)
		return -1;
	if (strcmp(z, "left") == 0 || strcmp(z, "l") == 0) return SNAP_LEFT;
	if (strcmp(z, "right") == 0 || strcmp(z, "r") == 0) return SNAP_RIGHT;
	if (strcmp(z, "top") == 0 || strcmp(z, "t") == 0) return SNAP_TOP;
	if (strcmp(z, "bottom") == 0 || strcmp(z, "b") == 0) return SNAP_BOTTOM;
	if (strcmp(z, "tl") == 0 || strcmp(z, "topleft") == 0) return SNAP_TOPLEFT;
	if (strcmp(z, "tr") == 0 || strcmp(z, "topright") == 0) return SNAP_TOPRIGHT;
	if (strcmp(z, "bl") == 0 || strcmp(z, "bottomleft") == 0) return SNAP_BOTTOMLEFT;
	if (strcmp(z, "br") == 0 || strcmp(z, "bottomright") == 0) return SNAP_BOTTOMRIGHT;
	if (strcmp(z, "none") == 0 || strcmp(z, "off") == 0) return SNAP_NONE;
	return -1;
}

static bool parse_percent(const char *arg, int *out) {
	if (!arg || !*arg)
		return false;
	char *end = NULL;
	errno = 0;
	long v = strtol(arg, &end, 10);
	if (errno || !end || *end || v < 0 || v > 100)
		return false;
	*out = (int)v;
	return true;
}

static bool ipc_allowed_while_locked(const struct polaris_server *s,
		const struct ipc_client *c, const char *cmd, int argc, char **argv) {
	/* While locked, IPC is limited to harmless probes. Clipboard contents,
	 * notifications, window lists, event subscriptions and mesh/rect dumps
	 * could leak private data, so they are denied until unlock. */
	static const char *const ro[] = {
		"version", "status", "blur-status", "frame-times", "confirm-status",
	};
	if (!cmd)
		return false;
	for (size_t i = 0; i < sizeof(ro) / sizeof(ro[0]); i++)
		if (strcmp(cmd, ro[i]) == 0)
			return true;
	if (strcmp(cmd, "keyboard-layout") == 0 && argc == 1)
		return true;
	if (strcmp(cmd, "launcher-anchor") == 0)
		return true;
	if (strcmp(cmd, "night-light") == 0 && argc == 1)
		return true;
	/* The lock screen's confirmed power menu uses the same IPC as polaris-ctl,
	 * but only the locker process itself may invoke it while locked. Other
	 * processes running as the same user cannot reboot/power off the session
	 * without first unlocking. */
	if (strcmp(cmd, "power") == 0 && argc == 3 && argv && argv[1] && argv[2] &&
			strcmp(argv[2], "--yes") == 0) {
		if (!s || !c || c->pid <= 0 || s->lock.locker_pid <= 0 ||
				c->pid != s->lock.locker_pid)
			return false;
		return strcmp(argv[1], "suspend") == 0 ||
			strcmp(argv[1], "reboot") == 0 ||
			strcmp(argv[1], "poweroff") == 0 ||
			strcmp(argv[1], "logout") == 0;
	}
	/* Media transport controls from the lock screen's media card. Only the
	 * locker process may send them while locked; they touch MPRIS players
	 * only and never expose window/clipboard/notification data. */
	if (strcmp(cmd, "media") == 0 && argc == 2 && argv && argv[1] &&
			(!s || !c || (c->pid > 0 && s->lock.locker_pid > 0 &&
				c->pid == s->lock.locker_pid)))
		return strcmp(argv[1], "prev") == 0 ||
			strcmp(argv[1], "play") == 0 ||
			strcmp(argv[1], "play-pause") == 0 ||
			strcmp(argv[1], "next") == 0;
	return false;
}

static void handle_command(struct ipc_client *c, char *line) {
	struct polaris_server *s = c->server;
	char *orig = xstrdup(line);
	char *argv[IPC_MAX_ARGS];
	int argc = ipc_split(line, argv, IPC_MAX_ARGS);
	if (argc <= 0) {
		free(orig);
		client_err(c, "empty command");
		return;
	}
	const char *cmd = argv[0];
	if (session_lock_active(s) &&
			!ipc_allowed_while_locked(s, c, cmd, argc, argv)) {
		client_err(c, "session is locked");
		free(orig);
		return;
	}
	if (strcmp(cmd, "version") == 0) {
		client_reply(c, "polaris %s\n", POLARIS_VERSION);
		client_ok(c);
	} else if (strcmp(cmd, "status") == 0) {
		bool json = (argc > 1 && strcmp(argv[1], "--json") == 0) || getenv("POLARIS_IPC_JSON");
		if (json) {
			char *j = ipc_status_json(s);
			if (j) {
				client_write_raw(c, j, strlen(j));
				client_write_raw(c, "\n", 1);
				free(j);
			}
			client_ok(c);
		} else {
			mesh_refresh(s);
			char *j = ipc_state_json(s);
			struct polaris_output *po = server_primary_output(s);
			char *wins = ipc_windows_text(s);
			client_reply(c, "workspace %d/%d tiling %s\n", s->current_workspace + 1,
				POLARIS_WORKSPACES, s->workspaces[s->current_workspace].tiling ? "on" : "off");
			client_reply(c, "focused %d\n", s->focused ? s->focused->id : -1);
			if (po && po->wlr_output)
				client_reply(c, "output %s %dx%d scale %.2f\n",
					po->wlr_output->name ? po->wlr_output->name : "?",
					po->wlr_output->width, po->wlr_output->height, (double)po->wlr_output->scale);
			client_reply(c, "bar %s height %d pid %d\n", s->bar_mapped ? "mapped" : "down",
				s->bar_height_px, (int)s->bar_pid);
			for (int bi = 0; bi < s->nbars; bi++) {
				struct polaris_bar *bs = &s->bars[bi];
				struct polaris_toplevel *bt = bs->toplevel;
				bool bm = bt && bt->mapped;
				struct wlr_box bb = bm ? wm_toplevel_box(bt) : (struct wlr_box){0};
				client_reply(c, "bar-output %s %s pid %d hidden %d geom %dx%d+%d+%d\n",
					bs->output[0] ? bs->output : "primary",
					bm ? "mapped" : "down", (int)bs->pid, bs->hidden ? 1 : 0,
					bb.width, bb.height, bb.x, bb.y);
			}
			{
				struct wlr_box sr;
				if (wm_bar_start_rect(s, &sr))
					client_reply(c, "bar-start %d %d %d %d\n", sr.x, sr.y, sr.width, sr.height);
				else
					client_reply(c, "bar-start none\n");
			}
			client_reply(c, "launcher %s\n", s->launcher_open ? "open" : "closed");
			if (s->panel_open && s->panel_mode[0])
				client_reply(c, "panel open mode %s\n", s->panel_mode);
			else
				client_reply(c, "panel %s\n", s->panel_open ? "open" : "closed");
			client_reply(c, "showdesktop %s\n", s->showdesktop ? "on" : "off");
			client_reply(c, "menu %s\n", wm_menu_is_open(s) ? "open" : "closed");
			client_reply(c, "lock %s\n", session_lock_active(s) ? "locked" :
				(session_lock_enabled(s) ? "unlocked" : "disabled"));
			{
				char exline[128];
				extras_status_line(s, exline, sizeof(exline));
				client_write_raw(c, exline, strlen(exline));
			}
			client_reply(c, "wallpaper %s fit %s%s\n",
				look_source_name(s->look.wp_source), pwall_fit_name(s->look.wp_fit),
				s->look.live_hidden ? " live" : "");
			client_reply(c, "blur mode %s cache %s passes %d radius %d\n",
				s->config.blur_mode, s->look.blur_cached ? "on" : "off",
				s->config.blur_passes, s->config.blur_radius);
			if (s->osd.volume_known)
				client_reply(c, "volume %d%%%s\n", s->osd.volume_pct,
					s->osd.volume_muted ? " muted" : "");
			if (s->osd.brightness_known)
				client_reply(c, "brightness %d%%\n", s->osd.brightness_pct);
			client_reply(c, "osd %s\n", s->osd.visible
				? (s->osd.kind == 0 ? "volume" : "brightness") : "hidden");
			char confirm_line[128];
			confirm_status_line(s, confirm_line, sizeof(confirm_line));
			if (confirm_line[0])
				client_reply(c, "%s\n", confirm_line);
			char *ml = mesh_status_line(s);
			if (ml) {
				client_write_raw(c, ml, strlen(ml));
				free(ml);
			}
			if (wins) {
				client_write_raw(c, wins, strlen(wins));
				free(wins);
			}
			free(j);
			client_ok(c);
		}
	} else if (strcmp(cmd, "blur-status") == 0) {
		bool json = (argc > 1 && strcmp(argv[1], "--json") == 0) || getenv("POLARIS_IPC_JSON");
		char *t = server_blur_status_text(s, json);
		if (t) {
			client_write_raw(c, t, strlen(t));
			if (json)
				client_write_raw(c, "\n", 1);
			free(t);
		}
		client_ok(c);
	} else if (strcmp(cmd, "frame-times") == 0) {
		bool json = (argc > 1 && strcmp(argv[1], "--json") == 0) || getenv("POLARIS_IPC_JSON");
		char *t = server_frame_times_text(s, json);
		if (t) {
			client_write_raw(c, t, strlen(t));
			if (json)
				client_write_raw(c, "\n", 1);
			free(t);
		}
		client_ok(c);
	} else if (strcmp(cmd, "mesh") == 0) {
		mesh_refresh(s);
		bool json = (argc > 1 && strcmp(argv[1], "--json") == 0) || getenv("POLARIS_IPC_JSON");
		if (json) {
			char *j = mesh_peers_json(s);
			if (j) {
				client_write_raw(c, j, strlen(j));
				client_write_raw(c, "\n", 1);
				free(j);
			}
		} else {
			char *t = mesh_text(s);
			if (t) {
				client_write_raw(c, t, strlen(t));
				free(t);
			}
		}
		client_ok(c);
	} else if (strcmp(cmd, "rect") == 0) {
		/* Layout rectangle of the mapped surface with this app_id (helpers query
		 * their own position to align the glass backdrop with the wallpaper). */
		const char *want = argc > 1 ? argv[1] : "";
		struct polaris_toplevel *found = NULL;
		if (*want) {
			struct polaris_toplevel *t;
			wl_list_for_each(t, &s->toplevels, link) {
				if (!t->mapped)
					continue;
				const char *aid = wm_toplevel_app_id(t);
				if (aid && strcmp(aid, want) == 0) {
					found = t;
					break;
				}
			}
		}
		if (!found) {
			client_err(c, "no such window");
		} else {
			struct wlr_box b = wm_toplevel_box(found);
			/* Titled windows: report the client surface area only. */
			if (found->title_offset > 0) {
				b.y += found->title_offset;
				b.height -= found->title_offset;
				if (b.height < 1)
					b.height = 1;
			}
			client_reply(c, "x %d y %d w %d h %d\n", b.x, b.y, b.width, b.height);
			client_ok(c);
		}
	} else if (strcmp(cmd, "windows") == 0) {
		char *wins = ipc_windows_text(s);
		if (wins) {
			client_write_raw(c, wins, strlen(wins));
			free(wins);
		}
		client_ok(c);
	} else if (strcmp(cmd, "focus") == 0 || strcmp(cmd, "close") == 0 ||
		strcmp(cmd, "maximize") == 0 || strcmp(cmd, "fullscreen") == 0 ||
		strcmp(cmd, "minimize") == 0 || strcmp(cmd, "restore") == 0 ||
		strcmp(cmd, "float") == 0 || strcmp(cmd, "tile") == 0) {
		struct polaris_toplevel *t = find_target(s, argc > 1 ? argv[1] : NULL);
		if (!t) {
			client_err(c, "no such window");
		} else if (strcmp(cmd, "focus") == 0) {
			if (t->workspace >= 0 && t->workspace != s->current_workspace)
				wm_workspace_switch(s, t->workspace);
			/* Focusing a minimized window brings it back instead of focusing a
			 * hidden surface. */
			if (t->minimized)
				wm_toplevel_minimize(t, false);
			else
				wm_focus(s, t);
			client_ok(c);
		} else if (strcmp(cmd, "close") == 0) {
			wm_toplevel_close(t);
			client_ok(c);
		} else if (strcmp(cmd, "maximize") == 0) {
			wm_toplevel_set_maximized(t, parse_onoff(argc > 2 ? argv[2] : NULL, t->maximized));
			client_ok(c);
		} else if (strcmp(cmd, "fullscreen") == 0) {
			wm_toplevel_set_fullscreen(t, parse_onoff(argc > 2 ? argv[2] : NULL, t->fullscreen));
			client_ok(c);
		} else if (strcmp(cmd, "minimize") == 0) {
			wm_toplevel_minimize(t, true);
			client_ok(c);
		} else if (strcmp(cmd, "restore") == 0) {
			wm_toplevel_restore(t);
			client_ok(c);
		} else if (strcmp(cmd, "float") == 0) {
			wm_toplevel_set_floating(t, true);
			client_ok(c);
		} else if (strcmp(cmd, "tile") == 0) {
			wm_toplevel_set_floating(t, false);
			client_ok(c);
		} else {
			client_ok(c);
		}
	} else if (strcmp(cmd, "spawn") == 0) {
		const char *tail = ipc_tail(orig, 1);
		if (!tail || !*tail) {
			client_err(c, "spawn needs a command");
		} else if (server_spawn_line(s, tail, NULL)) {
			client_ok(c);
		} else {
			client_err(c, "spawn failed");
		}
	} else if (strcmp(cmd, "spawn-desktop") == 0) {
		if (argc < 2) {
			client_err(c, "spawn-desktop needs an id");
		} else if (server_spawn_desktop(s, argv[1])) {
			client_ok(c);
		} else {
			client_err(c, "desktop entry not found");
		}
	} else if (strcmp(cmd, "menu-pin") == 0) {
		if (argc < 2 || !argv[1][0] || strlen(argv[1]) > 200) {
			client_err(c, "usage: menu-pin <desktop-id>");
		} else {
			wm_menu_open_pin(s, argv[1]);
			client_ok(c);
		}
	} else if (strcmp(cmd, "menu-window") == 0) {
		struct polaris_toplevel *t = find_target(s, argc > 1 ? argv[1] : NULL);
		if (!t || !t->mapped || t->is_bar || t->is_launcher || t->is_panel ||
				t->is_desktop || t->override_redirect) {
			client_err(c, "no such window");
		} else {
			wm_menu_open_window(s, t);
			client_ok(c);
		}
	} else if (strcmp(cmd, "menu-taskbar") == 0) {
		wm_menu_open_taskbar(s);
		client_ok(c);
	} else if (strcmp(cmd, "menu-tray") == 0) {
		wm_menu_open_tray(s, false);
		client_ok(c);
	} else if (strcmp(cmd, "menu-sni") == 0) {
		wm_menu_open_sni(s);
		client_ok(c);
	} else if (strcmp(cmd, "menu-clock") == 0) {
		wm_menu_open_tray(s, true);
		client_ok(c);
	} else if (strcmp(cmd, "menu-close") == 0) {
		wm_menu_close(s);
		client_ok(c);
	} else if (strcmp(cmd, "open-path") == 0) {
		const char *tail = ipc_tail(orig, 1);
		if (!tail || !*tail) {
			client_err(c, "open-path needs a path");
		} else if (strchr(tail, '\n') || strlen(tail) > 4000) {
			client_err(c, "invalid path");
		} else if (server_open_path(s, tail)) {
			client_ok(c);
		} else {
			client_err(c, "cannot open path");
		}
	} else if (strcmp(cmd, "terminal") == 0) {
		char *term = server_default_terminal(s);
		if (!term) {
			client_err(c, "no terminal found");
		} else if (server_spawn_line(s, term, NULL)) {
			client_ok(c);
		} else {
			client_err(c, "cannot start terminal");
		}
		free(term);
	} else if (strcmp(cmd, "snap") == 0) {
		struct polaris_toplevel *t = find_target(s, argc > 1 ? argv[1] : NULL);
		int z = (argc > 2) ? snap_parse(argv[2]) : -1;
		if (!t) {
			client_err(c, "no such window");
		} else if (z < 0) {
			client_err(c, "usage: snap <id> left|right|top|bottom|tl|tr|bl|br");
		} else {
			wm_toplevel_snap(t, z);
			client_ok(c);
		}
	} else if (strcmp(cmd, "move") == 0 || strcmp(cmd, "resize") == 0) {
		struct polaris_toplevel *t = find_target(s, argc > 1 ? argv[1] : NULL);
		if (!t) {
			client_err(c, "no such window");
		} else if (argc < 4) {
			client_err(c, "move/resize need <id> <a> <b>");
		} else {
			char *e1 = NULL, *e2 = NULL;
			long a = strtol(argv[2], &e1, 10);
			long b = strtol(argv[3], &e2, 10);
			if (!e1 || *e1 || !e2 || *e2) {
				client_err(c, "bad number");
			} else if (strcmp(cmd, "move") == 0) {
				wm_toplevel_move_to(t, (int)a, (int)b);
				client_ok(c);
			} else {
				wm_toplevel_resize_to(t, (int)a, (int)b);
				client_ok(c);
			}
		}
	} else if (strcmp(cmd, "extras") == 0) {
		const char *mode = argc > 1 ? argv[1] : "status";
		if (strcmp(mode, "status") == 0) {
			char line[128];
			extras_status_line(s, line, sizeof(line));
			client_reply(c, "%s", line);
		} else if (strcmp(mode, "alt-tab") == 0 || strcmp(mode, "alt-tab-reverse") == 0) {
			if (!extras_open_alt_tab(s, strcmp(mode, "alt-tab-reverse") == 0))
				client_err(c, "alt-tab previews unavailable or no windows");
			else
				client_ok(c);
			free(orig);
			return;
		} else if (strcmp(mode, "overview") == 0 || strcmp(mode, "overview-close") == 0) {
			if (strcmp(mode, "overview-close") == 0)
				extras_close(s);
			else if (!extras_open_overview(s))
				client_err(c, "workspace overview is disabled");
			else
				client_ok(c);
			free(orig);
			return;
		} else if (strcmp(mode, "snap-picker") == 0 || strcmp(mode, "snap-close") == 0) {
			if (strcmp(mode, "snap-close") == 0)
				extras_close(s);
			else if (!extras_open_snap_picker(s))
				client_err(c, "snap layout picker unavailable");
			else
				client_ok(c);
			free(orig);
			return;
		} else if (strcmp(mode, "close") == 0) {
			extras_close(s);
		} else {
			client_err(c, "usage: extras <status|alt-tab|alt-tab-reverse|overview|overview-close|snap-picker|snap-close|close>");
			free(orig);
			return;
		}
		client_ok(c);
	} else if (strcmp(cmd, "workspace") == 0) {
		int ws = parse_ws(argc > 1 ? argv[1] : NULL);
		if (ws < 0) {
			client_err(c, "usage: workspace <1-9>");
		} else {
			wm_workspace_switch(s, ws);
			client_ok(c);
		}
	} else if (strcmp(cmd, "movetoworkspace") == 0) {
		struct polaris_toplevel *t = find_target(s, argc > 1 ? argv[1] : NULL);
		int ws = parse_ws(argc > 2 ? argv[2] : NULL);
		if (!t) {
			client_err(c, "no such window");
		} else if (ws < 0) {
			client_err(c, "usage: movetoworkspace <id> <1-9>");
		} else {
			wm_toplevel_move_to_workspace(t, ws);
			client_ok(c);
		}
	} else if (strcmp(cmd, "tiling") == 0) {
		if (argc > 1) {
			bool want = parse_onoff(argv[1], s->workspaces[s->current_workspace].tiling);
			if (want != s->workspaces[s->current_workspace].tiling)
				wm_toggle_tiling(s);
		} else {
			wm_toggle_tiling(s);
		}
		client_ok(c);
	} else if (strcmp(cmd, "switch") == 0) {
		bool prev = argc > 1 && (strcmp(argv[1], "prev") == 0 || strcmp(argv[1], "reverse") == 0);
		wm_focus_next(s, prev);
		client_ok(c);
	} else if (strcmp(cmd, "focusdir") == 0 || strcmp(cmd, "swapdir") == 0) {
		const char *d = argc > 1 ? argv[1] : "";
		int dir = -1;
		if (strcmp(d, "left") == 0 || strcmp(d, "l") == 0) dir = POLARIS_DIR_LEFT;
		else if (strcmp(d, "right") == 0 || strcmp(d, "r") == 0) dir = POLARIS_DIR_RIGHT;
		else if (strcmp(d, "up") == 0 || strcmp(d, "u") == 0) dir = POLARIS_DIR_UP;
		else if (strcmp(d, "down") == 0 || strcmp(d, "d") == 0) dir = POLARIS_DIR_DOWN;
		if (dir < 0) {
			client_err(c, "usage: focusdir|swapdir left|right|up|down");
		} else if (strcmp(cmd, "focusdir") == 0) {
			wm_tiling_focus_dir(s, dir);
			client_ok(c);
		} else if (wm_tiling_swap_dir(s, dir)) {
			client_ok(c);
		} else {
			client_err(c, "no tile to swap with");
		}
	} else if (strcmp(cmd, "launcher-anchor") == 0) {
		/* Bars report their live start-button rect (surface-local logical px) so
		 * the Nova start menu anchors to the real icon and clamps to the screen. */
		struct polaris_bar *slot = server_bar_slot_by_pid(s, c->pid);
		if (!slot) {
			client_err(c, "not a bar process");
		} else if (argc == 2 && strcmp(argv[1], "clear") == 0) {
			if (slot->has_start_anchor) {
				slot->has_start_anchor = false;
				slot->start_x = slot->start_y = slot->start_w = slot->start_h = 0;
				wm_update_launcher(s);
			}
			client_ok(c);
		} else if (argc == 5) {
			int v[4];
			bool ok = true;
			for (int i = 0; i < 4; i++) {
				char *end = NULL;
				errno = 0;
				long n = strtol(argv[i + 1], &end, 10);
				if (errno || !end || *end || n < -100000 || n > 100000) {
					ok = false;
					break;
				}
				v[i] = (int)n;
			}
			if (!ok || v[2] <= 0 || v[3] <= 0) {
				client_err(c, "invalid launcher anchor");
			} else {
				bool changed = !slot->has_start_anchor || slot->start_x != v[0] ||
					slot->start_y != v[1] || slot->start_w != v[2] ||
					slot->start_h != v[3];
				if (changed) {
					slot->has_start_anchor = true;
					slot->start_x = v[0];
					slot->start_y = v[1];
					slot->start_w = v[2];
					slot->start_h = v[3];
					wm_update_launcher(s);
				}
				client_ok(c);
			}
		} else {
			client_err(c, "usage: launcher-anchor <x> <y> <w> <h>|clear");
		}
	} else if (strcmp(cmd, "launcher") == 0) {
		const char *mode = argc > 1 ? argv[1] : "toggle";
		if (strcmp(mode, "close") == 0) {
			server_close_launcher(s);
		} else if (strcmp(mode, "open") == 0) {
			server_toggle_launcher(s, false);
		} else if (strcmp(mode, "menu") == 0) {
			server_toggle_launcher(s, true);
		} else if (strcmp(mode, "toggle") == 0) {
			server_toggle_launcher(s, false);
		} else {
			client_err(c, "unknown launcher mode");
			free(orig);
			return;
		}
		client_ok(c);
	} else if (strcmp(cmd, "panel") == 0) {
		const char *mode = argc > 1 ? argv[1] : "";
		if (strcmp(mode, "close") == 0) {
			server_close_panel(s);
		} else if (strcmp(mode, "quicksettings") == 0 || strcmp(mode, "calendar") == 0 ||
				strcmp(mode, "notifications") == 0) {
			server_toggle_panel(s, mode);
		} else if (strcmp(mode, "taskbarsettings") == 0 || strcmp(mode, "taskbar") == 0) {
			/* Legacy alias: Taskbar settings now live in the single Settings window. */
			if (!server_spawn_settings_section(s, "Taskbar"))
				client_err(c, "cannot launch settings");
		} else {
			client_err(c, "usage: panel quicksettings|calendar|notifications|close");
			free(orig);
			return;
		}
		client_ok(c);
	} else if (strcmp(cmd, "showdesktop") == 0) {
		bool want = !s->showdesktop;
		if (argc > 1) {
			if (strcmp(argv[1], "on") == 0)
				want = true;
			else if (strcmp(argv[1], "off") == 0)
				want = false;
			else if (strcmp(argv[1], "toggle") == 0)
				want = !s->showdesktop;
			else {
				client_err(c, "usage: showdesktop [on|off|toggle]");
				free(orig);
				return;
			}
		}
		wm_show_desktop(s, want);
		client_ok(c);
	} else if (strcmp(cmd, "pin-order") == 0) {
		struct pinned_list next = {0};
		bool valid = true;
		for (int i = 1; i < argc; i++) {
			if (pinned_index_of(&s->pinned, argv[i]) < 0 ||
				pinned_index_of(&next, argv[i]) >= 0) {
				valid = false;
				break;
			}
			pinned_add(&next, argv[i]);
		}
		if (!valid || next.count != s->pinned.count) {
			pinned_list_free(&next);
			client_err(c, "pin-order needs every pinned id exactly once");
			free(orig);
			return;
		}
		struct pinned_list old = s->pinned;
		s->pinned = next;
		if (!pinned_save(&s->pinned)) {
			pinned_list_free(&s->pinned);
			s->pinned = old;
			client_err(c, "cannot save pins");
		} else {
			pinned_list_free(&old);
			server_notify_changed(s);
			client_ok(c);
		}
	} else if (strcmp(cmd, "wallpaper-picker") == 0) {
		if (server_start_wallpaper_picker(s))
			client_ok(c);
		else
			client_err(c, "cannot start polaris-wallpaper");
	} else if (strcmp(cmd, "lock") == 0) {
		if (session_lock_request(s))
			client_ok(c);
		else
			client_err(c, session_lock_enabled(s) ? "cannot start locker"
				: "screen lock is disabled");
	} else if (strcmp(cmd, "reload") == 0) {
		server_reload(s);
		client_ok(c);
	} else if (strcmp(cmd, "quit") == 0) {
		client_ok(c);
		server_request_quit(s);
	} else if (strcmp(cmd, "screenshot") == 0) {
		char *path = NULL;
		if (argc > 1) {
			const char *tail = ipc_tail(orig, 1);
			path = xstrdup(tail ? tail : "");
		} else {
			path = default_screenshot_path();
		}
		char err[128] = "";
		struct shot_job *job = ipc_screenshot_start(s, path,
			screenshot_done_client, c, err, sizeof(err));
		if (job) {
			/* Reply is deferred until the worker has written the PNG. */
			c->pending_shot = job;
			client_update_events(c);
		} else {
			client_err(c, err[0] ? err : "screenshot failed");
		}
		free(path);
	} else if (strcmp(cmd, "screenshot-area") == 0) {
		const char *tail = argc > 1 ? ipc_tail(orig, 1) : NULL;
		char err[128] = "";
		if (screenshot_area_begin(s, tail, err, sizeof(err)))
			client_ok(c);
		else
			client_err(c, err[0] ? err : "screenshot area failed");
	} else if (strcmp(cmd, "confirm-display") == 0) {
		if (argc < 4) {
			client_err(c, "usage: confirm-display <timeout_ms> <key> <value> ...");
		} else {
			int timeout_ms = atoi(argv[1]);
			char err[128] = "";
			if (confirm_start(s, timeout_ms, argc - 2, argv + 2, err, sizeof(err))) {
				client_reply(c, "confirm active 1 remaining %d\n",
					s->confirm.remaining);
				client_ok(c);
			} else {
				client_err(c, err[0] ? err : "confirm failed");
			}
		}
	} else if (strcmp(cmd, "confirm-keep") == 0) {
		if (confirm_keep(s))
			client_ok(c);
		else
			client_err(c, "no active display confirmation");
	} else if (strcmp(cmd, "confirm-revert") == 0) {
		if (confirm_revert(s))
			client_ok(c);
		else
			client_err(c, "no active display confirmation");
	} else if (strcmp(cmd, "confirm-status") == 0) {
		char line[128];
		confirm_status_line(s, line, sizeof(line));
		client_reply(c, "%s\n", line);
		client_ok(c);
	} else if (strcmp(cmd, "edit-taskbar") == 0) {
		bool want = !s->bar_edit;
		bool ok = true;
		if (argc >= 2) {
			if (strcmp(argv[1], "on") == 0)
				want = true;
			else if (strcmp(argv[1], "off") == 0)
				want = false;
			else if (strcmp(argv[1], "toggle") == 0)
				want = !s->bar_edit;
			else
				ok = false;
		}
		if (!ok) {
			client_err(c, "usage: edit-taskbar on|off|toggle");
		} else {
			s->bar_edit = want;
			ipc_broadcast_snapshot(s);
			server_notify_changed(s);
			client_ok(c);
		}
	} else if (strcmp(cmd, "set-config") == 0) {
		if (argc < 2) {
			client_err(c, "usage: set-config <key> <value>");
		} else {
			const char *tail = ipc_tail(orig, 2);
			char *val = xstrdup(tail ? tail : "");
			char *trimmed = trim_inplace(val);
			if (!pconfig_apply_kv(&s->config, argv[1], trimmed)) {
				client_err(c, "unknown config key or invalid value");
			} else {
				if (s->config_path)
					pconfig_write_key(s->config_path, argv[1], trimmed);
				free(val);
				server_reload(s);
				client_ok(c);
				free(orig);
				return;
			}
			free(val);
		}
	} else if (strcmp(cmd, "pin") == 0 || strcmp(cmd, "unpin") == 0) {
		bool adding = strcmp(cmd, "pin") == 0;
		if (argc != 2 || !argv[1][0] || strlen(argv[1]) > 200) {
			client_err(c, adding ? "usage: pin <desktop-id>" : "usage: unpin <desktop-id>");
		} else if (!adding) {
			int before = s->pinned.count;
			if (!pinned_remove(&s->pinned, argv[1])) {
				char *with_suffix = xasprintf("%s.desktop", argv[1]);
				bool removed = pinned_remove(&s->pinned, with_suffix);
				free(with_suffix);
				if (!removed) {
					client_err(c, "not pinned");
					free(orig);
					return;
				}
			}
			(void)before;
			if (!pinned_save(&s->pinned)) {
				pinned_add(&s->pinned, argv[1]);
				client_err(c, "cannot save pins");
			} else {
				server_notify_changed(s);
				client_ok(c);
			}
		} else if (pinned_index_of(&s->pinned, argv[1]) >= 0) {
			client_ok(c);
		} else if (strpbrk(argv[1], " \t\r\n")) {
			client_err(c, "bad desktop id");
		} else {
			struct desktop_list list;
			memset(&list, 0, sizeof(list));
			desktop_list_load(&list);
			struct desktop_entry *e = desktop_list_find(&list, argv[1]);
			char *with_suffix = NULL;
			if (!e) {
				with_suffix = xasprintf("%s.desktop", argv[1]);
				e = desktop_list_find(&list, with_suffix);
			}
			if (!e) {
				client_err(c, "desktop entry not found");
			} else if (s->pinned.count >= 32) {
				client_err(c, "too many pins");
			} else if (!pinned_add(&s->pinned, e->id)) {
				client_err(c, "out of memory");
			} else if (!pinned_save(&s->pinned)) {
				pinned_remove(&s->pinned, e->id);
				client_err(c, "cannot save pins");
			} else {
				server_notify_changed(s);
				client_ok(c);
			}
			free(with_suffix);
			desktop_list_free(&list);
		}
	} else if (strcmp(cmd, "drag-arm") == 0) {
		if (argc != 2 || !argv[1][0] || strlen(argv[1]) > 200) {
			client_err(c, "usage: drag-arm <desktop-id>");
		} else if (!pin_drag_arm(s, argv[1])) {
			client_err(c, "cannot start drag");
		} else {
			client_ok(c);
		}
	} else if (strcmp(cmd, "drag-cancel") == 0) {
		pin_drag_cancel(s);
		client_ok(c);
	} else if (strcmp(cmd, "pinned") == 0) {
		char *csv = pinned_join_csv(&s->pinned);
		client_reply(c, "pins %s\n", csv ? csv : "");
		free(csv);
		client_ok(c);
	} else if (strcmp(cmd, "notify") == 0) {
		const char *tail = ipc_tail(orig, 1);
		if (!tail || !*tail) {
			client_err(c, "usage: notify <title>[<TAB>body]");
		} else {
			const char *tab = strchr(tail, '\t');
			char *title = tab ? xstrndup(tail, (size_t)(tab - tail)) : xstrdup(tail);
			char *body = tab ? xstrdup(tab + 1) : xstrdup("");
			char *t = trim_inplace(title ? title : (char *)"");
			char *b = trim_inplace(body ? body : (char *)"");
			if (*t) {
				services_notify(s, t, b);
				client_ok(c);
			} else {
				client_err(c, "notify needs a title");
			}
			free(title);
			free(body);
		}
	} else if (strcmp(cmd, "notifications") == 0) {
		bool json = (argc > 1 && strcmp(argv[1], "--json") == 0) || getenv("POLARIS_IPC_JSON");
		char *out = json ? services_notifications_json(s) : services_notifications_text(s);
		if (out) {
			client_write_raw(c, out, strlen(out));
			if (json)
				client_write_raw(c, "\n", 1);
			free(out);
		}
		client_ok(c);
	} else if (strcmp(cmd, "notifications-clear") == 0) {
		services_notifications_clear(s);
		client_ok(c);
	} else if (strcmp(cmd, "notifications-dismiss") == 0) {
		if (argc < 2 || !argv[1][0]) {
			client_err(c, "usage: notifications-dismiss <id>");
		} else {
			char *end = NULL;
			errno = 0;
			unsigned long long id = strtoull(argv[1], &end, 10);
			if (errno || !end || *end || id == 0)
				client_err(c, "invalid notification id");
			else {
				services_notification_remove(s, (uint64_t)id, 2);
				client_ok(c);
			}
		}
	} else if (strcmp(cmd, "notifications-dnd") == 0) {
		client_reply(c, "%s\n", s->config.notifications_dnd ? "on" : "off");
		client_ok(c);
	} else if (strcmp(cmd, "clipboard") == 0) {
		bool json = (argc > 1 && strcmp(argv[1], "--json") == 0) || getenv("POLARIS_IPC_JSON");
		char *out = json ? services_clipboard_json(s) : services_clipboard_text(s);
		if (out) {
			client_write_raw(c, out, strlen(out));
			if (json)
				client_write_raw(c, "\n", 1);
			free(out);
		}
		client_ok(c);
	} else if (strcmp(cmd, "clipboard-show") == 0) {
		if (server_clipboard_open(s))
			client_ok(c);
		else
			client_err(c, "clipboard window unavailable");
	} else if (strcmp(cmd, "clipboard-toggle") == 0) {
		if (server_clipboard_toggle(s))
			client_ok(c);
		else
			client_err(c, "clipboard panel unavailable");
	} else if (strcmp(cmd, "clipboard-clear") == 0) {
		services_clipboard_clear(s);
		client_ok(c);
	} else if (strcmp(cmd, "clipboard-view") == 0) {
		char *out = services_clipboard_view(s);
		if (out) {
			client_write_raw(c, out, strlen(out));
			free(out);
		}
		client_ok(c);
	} else if (strcmp(cmd, "clipboard-set") == 0) {
		char *end = NULL;
		long idx = argc > 1 ? strtol(argv[1], &end, 10) : -1;
		if (argc <= 1 || !end || *end || idx < 0 || idx > 100000)
			client_err(c, "usage: clipboard-set <index>");
		else if (services_clipboard_set(s, (int)idx))
			client_ok(c);
		else
			client_err(c, "clipboard entry not found");
	} else if (strcmp(cmd, "keyboard-layout") == 0) {
		if (argc == 1) {
			int count = server_keyboard_layout_count(s);
			int cur = server_keyboard_layout_current(s);
			char name[PCONFIG_LAYOUT_LEN] = "us";
			server_keyboard_layout_name(s, cur, name, sizeof(name));
			client_reply(c, "keyboard-layout %d/%d %s\n", cur + 1, count, name);
			client_ok(c);
		} else if (argc == 2 && strcmp(argv[1], "next") == 0) {
			server_keyboard_layout_next(s);
			client_ok(c);
		} else if (argc == 3 && strcmp(argv[1], "set") == 0) {
			int count = server_keyboard_layout_count(s);
			int idx = -1;
			char *end = NULL;
			long num = strtol(argv[2], &end, 10);
			if (end && *end == 0) {
				if (num >= 1 && num <= count)
					idx = (int)num - 1;
			} else {
				for (int i = 0; i < count; i++) {
					char name[PCONFIG_LAYOUT_LEN];
					if (server_keyboard_layout_name(s, i, name, sizeof(name)) &&
						strcasecmp(name, argv[2]) == 0) {
						idx = i;
						break;
					}
				}
			}
			if (idx < 0)
				client_err(c, "keyboard layout not found");
			else if (server_keyboard_layout_set(s, idx))
				client_ok(c);
			else
				client_err(c, "keyboard layout not found");
		} else {
			client_err(c, "usage: keyboard-layout [next|set <index|name>]");
		}
	} else if (strcmp(cmd, "night-light") == 0) {
		const char *sub = argc > 1 ? argv[1] : NULL;
		if (!sub) {
			client_reply(c, "night-light %s %s %dK from %s to %s\n",
				s->config.night_light, s->night_light_active ? "active" : "inactive",
				s->config.night_light_temp, s->config.night_light_from,
				s->config.night_light_to);
			client_ok(c);
		} else if (strcmp(sub, "on") == 0 || strcmp(sub, "off") == 0 ||
			strcmp(sub, "auto") == 0) {
			if (pconfig_apply_kv(&s->config, "night_light", sub)) {
				if (s->config_path)
					pconfig_write_key(s->config_path, "night_light", sub);
				server_reload(s);
				client_ok(c);
			} else {
				client_err(c, "cannot set night light mode");
			}
		} else if (strcmp(sub, "temp") == 0 && argc == 3) {
			char *end = NULL;
			long k = strtol(argv[2], &end, 10);
			if (!end || *end || k < 1500 || k > 6500) {
				client_err(c, "night-light temp must be 1500-6500");
			} else {
				char val[16];
				snprintf(val, sizeof(val), "%ld", k);
				if (pconfig_apply_kv(&s->config, "night_light_temp", val)) {
					if (s->config_path)
						pconfig_write_key(s->config_path, "night_light_temp", val);
					server_reload(s);
					client_ok(c);
				} else {
					client_err(c, "cannot set night light temperature");
				}
			}
		} else {
			client_err(c, "usage: night-light [on|off|auto|temp <1500-6500>]");
		}
	} else if (strcmp(cmd, "volume") == 0) {
		const char *sub = argc > 1 ? argv[1] : NULL;
		int pct = 0;
		if (!sub) {
			client_err(c, "usage: volume up|down|mute|set <0-100>");
		} else if (strcmp(sub, "up") == 0 || strcmp(sub, "down") == 0) {
			/* Queued like media keys: never run wpctl/pactl in the event
			 * loop, so a burst of panel slider lines cannot stall frames. */
			osd_volume_request_step(s, strcmp(sub, "up") == 0 ? 1 : -1);
			client_ok(c);
		} else if (strcmp(sub, "mute") == 0) {
			osd_volume_request_mute(s);
			client_ok(c);
		} else if (strcmp(sub, "set") == 0 && argc > 2 && parse_percent(argv[2], &pct)) {
			osd_volume_request_set(s, pct);
			client_ok(c);
		} else {
			client_err(c, "usage: volume up|down|mute|set <0-100>");
		}
	} else if (strcmp(cmd, "brightness") == 0) {
		const char *sub = argc > 1 ? argv[1] : NULL;
		int pct = 0;
		if (!sub) {
			client_err(c, "usage: brightness up|down|set <0-100>");
		} else if (strcmp(sub, "up") == 0 || strcmp(sub, "down") == 0) {
			if (osd_brightness_step(s, strcmp(sub, "up") == 0 ? 1 : -1))
				client_ok(c);
			else
				client_err(c, "brightness unavailable");
		} else if (strcmp(sub, "set") == 0 && argc > 2 && parse_percent(argv[2], &pct)) {
			if (osd_brightness_set(s, pct))
				client_ok(c);
			else
				client_err(c, "brightness unavailable");
		} else {
			client_err(c, "usage: brightness up|down|set <0-100>");
		}
	} else if (strcmp(cmd, "power") == 0) {
		const char *act = argc > 1 ? argv[1] : NULL;
		bool yes = false, ask = false;
		for (int i = 2; i < argc; i++) {
			if (strcmp(argv[i], "--yes") == 0)
				yes = true;
			else if (strcmp(argv[i], "--ask") == 0)
				ask = true;
		}
		bool known = act && (strcmp(act, "logout") == 0 || strcmp(act, "suspend") == 0 ||
			strcmp(act, "reboot") == 0 || strcmp(act, "poweroff") == 0);
		if (!known) {
			client_err(c, "usage: power logout|suspend|reboot|poweroff [--ask] [--yes]");
		} else if (ask && !yes) {
			/* Power menus ask the compositor to show the centred confirmation
			 * card; nothing runs until the user activates Confirm there. */
			char perr[160] = "";
			if (power_confirm_start(s, act, perr, sizeof(perr))) {
				client_ok(c);
			} else {
				char msg[200];
				snprintf(msg, sizeof(msg), "%s",
					perr[0] ? perr : "cannot start power confirmation");
				client_err(c, msg);
			}
		} else if (!yes) {
			client_err(c, "power action requires --ask or --yes confirmation");
		} else if (strcmp(act, "logout") == 0) {
			client_ok(c);
			server_request_quit(s);
			free(orig);
			return;
		} else if (services_run_power(s, act)) {
			client_ok(c);
		} else {
			client_err(c, "cannot run power action");
		}
	} else if (strcmp(cmd, "media") == 0) {
		const char *act = argc > 1 ? argv[1] : NULL;
		if (!act) {
			client_err(c, "usage: media status|prev|play|play-pause|next");
		} else if (strcmp(act, "status") == 0) {
			char *j = media_state_json(s);
			client_reply(c, "media %s\n", j ? j : "{}");
			free(j);
			client_ok(c);
		} else if (strcmp(act, "prev") == 0 || strcmp(act, "play") == 0 ||
				strcmp(act, "play-pause") == 0 || strcmp(act, "next") == 0) {
			if (media_cmd(s, act))
				client_ok(c);
			else
				client_err(c, "no media player");
		} else {
			client_err(c, "usage: media status|prev|play|play-pause|next");
		}
	} else if (strcmp(cmd, "tray") == 0) {
		const char *act = argc > 1 ? argv[1] : NULL;
		if (!act || strcmp(act, "list") == 0) {
			char *j = tray_state_json(s);
			client_reply(c, "tray %s\n", j ? j : "[]");
			free(j);
			client_ok(c);
		} else if (strcmp(act, "activate") == 0 || strcmp(act, "context") == 0 ||
				strcmp(act, "popup") == 0 || strcmp(act, "menu") == 0) {
			const char *rest = ipc_tail(orig, 1);
			bool ok = false;
			if (rest) {
				char *copy = xstrdup(rest);
				ok = tray_cmd(s, copy);
				free(copy);
			}
			if (ok)
				client_ok(c);
			else
				client_err(c, "usage: tray activate|context|popup <service> | menu <service> [item-id]");
		} else {
			client_err(c, "usage: tray list|activate|context|popup|menu");
		}
	} else if (strcmp(cmd, "subscribe") == 0) {
		c->subscribed = true;
		client_ok(c);
		mesh_refresh(s);
		char *snap = ipc_snapshot_text(s);
		if (snap) {
			client_write_raw(c, snap, strlen(snap));
			free(snap);
		}
	} else {
		client_err(c, "unknown command");
	}
	free(orig);
}

static int client_readable_cb(int fd, uint32_t mask, void *data) {
	(void)fd;
	struct ipc_client *c = data;
	if (!c)
		return 0;
	if (mask & WL_EVENT_WRITABLE) {
		if (c->closing) {
			/* Flush any reply still pending from before EOF; a failed
			 * write clears outlen and the client is reaped below. */
			if (c->outlen > 0)
				client_flush_out(c);
		} else {
			client_write_raw(c, NULL, 0);
		}
		if (c->closing && c->outlen == 0) {
			ipc_client_close(c);
			return 0;
		}
	}
	if (c->closing)
		return 0;
	if (!(mask & (WL_EVENT_READABLE | WL_EVENT_HANGUP | WL_EVENT_ERROR)))
		return 0;
	for (;;) {
		char line[IPC_MAX_LINE + 2];
		int n = ipc_reader_line(&c->reader, line, sizeof(line));
		if (n == -1) {
			if (c->outlen == 0)
				ipc_client_close(c);
			else {
				c->closing = true;
				client_update_events(c);
			}
			return 0;
		}
		if (n == -2) {
			client_err(c, "line too long");
			ipc_client_close(c);
			return 0;
		}
		if (n < 0)
			break;
		if (n == 0)
			break; /* partial line: need more data */
		uint64_t cmd_t0 = STALL_BEGIN();
		handle_command(c, line);
		STALL_END(cmd_t0, "ipc command");
		if (c->server && c->server->notify_pending)
			server_notify_flush(c->server);
		if (c->closing) {
			ipc_client_close(c);
			return 0;
		}
		if (c->pending_shot)
			return 0; /* wait for the deferred reply; reads resume after it */
	}
	return 0;
}

static int ipc_accept_cb(int fd, uint32_t mask, void *data) {
	struct polaris_server *s = data;
	(void)fd;
	(void)mask;
	if (!s)
		return 0;
	for (;;) {
		int cfd = accept(fd, NULL, NULL);
		if (cfd < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		set_nonblock(cfd);
		set_cloexec(cfd);
		pid_t peer_pid = 0;
#ifdef SO_PEERCRED
		struct ucred cred;
		socklen_t credlen = sizeof(cred);
		if (getsockopt(cfd, SOL_SOCKET, SO_PEERCRED, &cred, &credlen) == 0) {
			if (cred.uid != getuid()) {
				close(cfd);
				continue;
			}
			peer_pid = cred.pid;
		}
#endif
		int nclients = 0;
		struct ipc_client *it = NULL;
		wl_list_for_each(it, &s->ipc_clients, link)
			nclients++;
		if (nclients >= 128) {
			close(cfd);
			continue;
		}
		struct ipc_client *c = xcalloc(1, sizeof(*c));
		c->server = s;
		c->pid = peer_pid;
		c->fd = cfd;
		ipc_reader_init(&c->reader, cfd);
		c->source = wl_event_loop_add_fd(s->loop, cfd, WL_EVENT_READABLE,
			client_readable_cb, c);
		if (!c->source) {
			close(cfd);
			free(c);
			continue;
		}
		wl_list_insert(&s->ipc_clients, &c->link);
	}
	return 0;
}

bool ipc_server_start(struct polaris_server *s) {
	if (!s)
		return false;
	char *path = ipc_socket_path();
	if (!path)
		return false;
	char *dir = path_dirname(path);
	if (!polaris_ensure_private_dir(dir)) {
		LOG_ERR("ipc: cannot create private directory %s", dir);
		free(dir);
		free(path);
		return false;
	}
	struct stat st;
	if (lstat(path, &st) == 0 && S_ISSOCK(st.st_mode))
		unlink(path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
	if (fd < 0) {
		LOG_ERR("ipc: socket failed: %s", strerror(errno));
		free(dir);
		free(path);
		return false;
	}
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(addr.sun_path)) {
		LOG_ERR("ipc: socket path too long");
		close(fd);
		free(dir);
		free(path);
		return false;
	}
	strcpy(addr.sun_path, path);
	mode_t old = umask(0177);
	int rc = bind(fd, (struct sockaddr *)&addr, sizeof(addr));
	umask(old);
	if (rc < 0) {
		LOG_ERR("ipc: bind %s failed: %s", path, strerror(errno));
		close(fd);
		free(dir);
		free(path);
		return false;
	}
	chmod(path, 0600);
	if (listen(fd, 32) < 0) {
		LOG_ERR("ipc: listen failed: %s", strerror(errno));
		close(fd);
		unlink(path);
		free(dir);
		free(path);
		return false;
	}
	s->ipc_fd = fd;
	s->ipc_source = wl_event_loop_add_fd(s->loop, fd, WL_EVENT_READABLE, ipc_accept_cb, s);
	if (!s->ipc_source) {
		close(fd);
		s->ipc_fd = -1;
		unlink(path);
		free(dir);
		free(path);
		return false;
	}
	LOG_INFO("ipc: listening on %s", path);
	free(dir);
	free(path);
	return true;
}

void ipc_server_stop(struct polaris_server *s) {
	if (!s)
		return;
	struct ipc_client *c, *tmp;
	wl_list_for_each_safe(c, tmp, &s->ipc_clients, link) {
		ipc_client_close(c);
	}
	if (s->ipc_source) {
		wl_event_source_remove(s->ipc_source);
		s->ipc_source = NULL;
	}
	if (s->ipc_fd >= 0) {
		close(s->ipc_fd);
		s->ipc_fd = -1;
	}
	char *path = ipc_socket_path();
	if (path) {
		unlink(path);
		free(path);
	}
}
