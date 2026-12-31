#include "tray.h"
#include "server.h"
#include "util.h"
#include "log.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <wayland-server-core.h>

#define TRAY_MAX_ITEMS 16
#define TRAY_MAX_CALLS 32
#define TRAY_RECONNECT_MAX 5

#define TRAY_MAX_SERVICE 256
#define TRAY_MAX_PATH 256
#define TRAY_MAX_TITLE 96
#define TRAY_MAX_ID 64
#define TRAY_MAX_ICON 96
#define TRAY_MAX_THEME_PATH 256
#define TRAY_MAX_STATUS 24

#define TRAY_CALL_TIMEOUT_USEC (750ULL * 1000ULL)
#define TRAY_MENU_TIMEOUT_USEC (1500ULL * 1000ULL)
#define TRAY_SYNC_TIMEOUT_USEC (500ULL * 1000ULL)

#define TRAY_WATCHER_NAME "org.kde.StatusNotifierWatcher"
#define TRAY_WATCHER_PATH "/StatusNotifierWatcher"
#define TRAY_WATCHER_IFACE "org.kde.StatusNotifierWatcher"
#define TRAY_SNI_IFACE "org.kde.StatusNotifierItem"
#define TRAY_SNI_PATH "/StatusNotifierItem"
#define TRAY_MENU_IFACE "com.canonical.dbusmenu"
#define TRAY_PROPERTIES_IFACE "org.freedesktop.DBus.Properties"

#define TRAY_MATCH_NAME_OWNER \
	"type='signal',sender='org.freedesktop.DBus'," \
	"path='/org/freedesktop/DBus',interface='org.freedesktop.DBus'," \
	"member='NameOwnerChanged'"
#define TRAY_MATCH_ITEM_SIGNAL \
	"type='signal',interface='" TRAY_SNI_IFACE "'"
#define TRAY_MATCH_PROPERTIES_CHANGED \
	"type='signal',interface='" TRAY_PROPERTIES_IFACE "'," \
	"member='PropertiesChanged',arg0='" TRAY_SNI_IFACE "'"

struct tray_item {
	uint64_t token;
	uint64_t refresh_seq;
	char service[TRAY_MAX_SERVICE];
	char path[TRAY_MAX_PATH];
	char owner[TRAY_MAX_SERVICE];
	char title[TRAY_MAX_TITLE];
	char item_id[TRAY_MAX_ID];
	char icon_name[TRAY_MAX_ICON];
	char icon_theme_path[TRAY_MAX_THEME_PATH];
	char menu_path[TRAY_MAX_PATH];
	bool active;
	bool needs_attention;
	bool has_menu;
	bool item_is_menu;
	bool provisional; /* registered by the startup scan until GetAll answers */
};

struct tray_item_parsed {
	char title[TRAY_MAX_TITLE];
	char item_id[TRAY_MAX_ID];
	char icon_name[TRAY_MAX_ICON];
	char icon_theme_path[TRAY_MAX_THEME_PATH];
	char menu_path[TRAY_MAX_PATH];
	bool active;
	bool needs_attention;
	bool has_menu;
	bool item_is_menu;
};

enum tray_call_kind {
	TRAY_CALL_PROPS,
	TRAY_CALL_OWNER,
	TRAY_CALL_ABOUT,
	TRAY_CALL_LAYOUT,
};

struct tray_state;

struct tray_call_ctx {
	bool used;
	enum tray_call_kind kind;
	struct tray_state *st;
	uint64_t token;
	uint64_t seq;
	int32_t menu_id;
};

struct tray_state {
	struct tray_state *next;
	struct polaris_server *server;
	struct wl_event_loop *loop;
	struct sd_bus *bus;
	struct wl_event_source *fd_src;
	struct wl_event_source *timer_src;
	struct wl_event_source *reconnect_src;
	unsigned reconnect_attempts;
	struct tray_item items[TRAY_MAX_ITEMS];
	int nitems;
	uint64_t next_token;
	struct tray_call_ctx calls[TRAY_MAX_CALLS];
	bool host_registered;
	bool closing;
};

static struct tray_state *tray_states;

static void tray_update_sources(struct tray_state *st);
static bool tray_request_props(struct tray_state *st, uint64_t token);
static void tray_remove_item_at(struct tray_state *st, int idx);
static bool tray_send_get_layout(struct tray_state *st, uint64_t token);
static int tray_connect(struct tray_state *st);
static int tray_about_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int tray_layout_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);

/* --------------------------------------------------------------- validation */

static size_t tray_utf8_len(const unsigned char *p) {
	unsigned char c = p[0];
	if (c < 0x80)
		return 1;
	if (c >= 0xc2 && c <= 0xdf)
		return (p[1] && (p[1] & 0xc0) == 0x80) ? 2 : 0;
	if (c == 0xe0)
		return (p[1] >= 0xa0 && p[1] <= 0xbf && p[2] && (p[2] & 0xc0) == 0x80) ? 3 : 0;
	if ((c >= 0xe1 && c <= 0xec) || (c >= 0xee && c <= 0xef))
		return (p[1] && (p[1] & 0xc0) == 0x80 && p[2] && (p[2] & 0xc0) == 0x80) ? 3 : 0;
	if (c == 0xed)
		return (p[1] >= 0x80 && p[1] <= 0x9f && p[2] && (p[2] & 0xc0) == 0x80) ? 3 : 0;
	if (c == 0xf0)
		return (p[1] >= 0x90 && p[1] <= 0xbf && p[2] && (p[2] & 0xc0) == 0x80 &&
			p[3] && (p[3] & 0xc0) == 0x80) ? 4 : 0;
	if (c >= 0xf1 && c <= 0xf3)
		return (p[1] && (p[1] & 0xc0) == 0x80 && p[2] && (p[2] & 0xc0) == 0x80 &&
			p[3] && (p[3] & 0xc0) == 0x80) ? 4 : 0;
	if (c == 0xf4)
		return (p[1] >= 0x80 && p[1] <= 0x8f && p[2] && (p[2] & 0xc0) == 0x80 &&
			p[3] && (p[3] & 0xc0) == 0x80) ? 4 : 0;
	return 0;
}

/* Copy untrusted text into a fixed buffer, replacing control characters and
 * invalid UTF-8 and never cutting a multi-byte sequence at the cap. */
static void tray_copy_text(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	dst[0] = 0;
	if (!src)
		return;
	const unsigned char *p = (const unsigned char *)src;
	size_t i = 0;
	while (*p && i + 1 < cap) {
		if (*p < 0x80) {
			unsigned char c = *p++;
			dst[i++] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
			continue;
		}
		size_t n = tray_utf8_len(p);
		if (n == 0) {
			dst[i++] = '?';
			p++;
			continue;
		}
		if (i + n >= cap)
			break;
		memcpy(dst + i, p, n);
		i += n;
		p += n;
	}
	dst[i] = 0;
}

static bool tray_valid_bus_name(const char *s) {
	if (!s || !*s || strlen(s) > 255)
		return false;
	const unsigned char *p = (const unsigned char *)s;
	bool unique = (*p == ':');
	if (unique)
		p++;
	if (!*p)
		return false;
	bool dot = false, elem_start = true, first = true;
	while (*p) {
		unsigned char c = *p++;
		if (c == '.') {
			if (elem_start)
				return false;
			dot = true;
			elem_start = true;
			first = true;
			continue;
		}
		if (elem_start) {
			if (!(isalnum(c) || c == '_' || (unique && c == '-')))
				return false;
			/* Well-known elements may not start with a digit; unique ones may. */
			if (!unique && first && isdigit(c))
				return false;
			first = false;
		} else if (!(isalnum(c) || c == '_' || c == '-')) {
			return false;
		}
		elem_start = false;
	}
	return !elem_start && dot;
}

static bool tray_valid_object_path(const char *p, bool allow_root) {
	if (!p || p[0] != '/' || strlen(p) > 255)
		return false;
	if (strcmp(p, "/") == 0)
		return allow_root;
	const unsigned char *q = (const unsigned char *)p + 1;
	bool elem = false;
	for (; *q; q++) {
		unsigned char c = *q;
		if (c == '/') {
			if (!elem)
				return false;
			elem = false;
		} else if (isalnum(c) || c == '_') {
			elem = true;
		} else {
			return false;
		}
	}
	return elem;
}

static bool tray_parse_item_id(const char *s, int32_t *out) {
	if (!s || !*s || !out)
		return false;
	uint64_t v = 0;
	int digits = 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		if (!isdigit(*p) || ++digits > 10)
			return false;
		v = v * 10 + (uint64_t)(*p - '0');
		if (v > (uint64_t)INT32_MAX)
			return false;
	}
	*out = (int32_t)v;
	return true;
}

static bool tray_cmd_rest(const char *cmd, const char *name, const char **rest) {
	size_t n = strlen(name);
	if (strncmp(cmd, name, n) != 0 || cmd[n] != ' ')
		return false;
	const char *p = cmd + n + 1;
	while (*p == ' ')
		p++;
	if (!*p)
		return false;
	*rest = p;
	return true;
}

static bool tray_token(const char **pp, char *out, size_t cap) {
	const char *p = *pp;
	while (*p == ' ')
		p++;
	const char *start = p;
	while (*p && *p != ' ')
		p++;
	size_t n = (size_t)(p - start);
	if (n == 0 || n >= cap)
		return false;
	memcpy(out, start, n);
	out[n] = 0;
	*pp = p;
	return true;
}

static bool tray_rest_empty(const char *p) {
	while (*p == ' ')
		p++;
	return *p == 0;
}

/* ------------------------------------------------------------------ lookup */

static struct tray_state *tray_find(struct polaris_server *s) {
	for (struct tray_state *st = tray_states; st; st = st->next)
		if (st->server == s)
			return st;
	return NULL;
}

static int tray_find_service(struct tray_state *st, const char *service) {
	for (int i = 0; i < st->nitems; i++)
		if (strcmp(st->items[i].service, service) == 0)
			return i;
	return -1;
}

static int tray_find_token(struct tray_state *st, uint64_t token) {
	for (int i = 0; i < st->nitems; i++)
		if (st->items[i].token == token)
			return i;
	return -1;
}

static struct tray_call_ctx *tray_call_alloc(struct tray_state *st,
		enum tray_call_kind kind, uint64_t token, uint64_t seq, int32_t menu_id) {
	for (int i = 0; i < TRAY_MAX_CALLS; i++) {
		struct tray_call_ctx *c = &st->calls[i];
		if (c->used)
			continue;
		memset(c, 0, sizeof(*c));
		c->used = true;
		c->kind = kind;
		c->st = st;
		c->token = token;
		c->seq = seq;
		c->menu_id = menu_id;
		return c;
	}
	return NULL;
}

static void tray_call_release(struct tray_call_ctx *c) {
	if (c) {
		c->used = false;
		c->st = NULL;
	}
}

/* --------------------------------------------------------------- D-Bus I/O */

static void tray_schedule_reconnect(struct tray_state *st);

static void tray_after_send(struct tray_state *st) {
	if (!st || !st->bus)
		return;
	(void)sd_bus_flush(st->bus);
	tray_update_sources(st);
}

static void tray_update_sources(struct tray_state *st) {
	struct sd_bus *bus = st ? st->bus : NULL;
	if (!bus)
		return;
	uint64_t timeout = 0;
	int r = sd_bus_get_timeout(bus, &timeout);
	if (r < 0)
		timeout = UINT64_MAX;
	if (st->timer_src) {
		if (timeout == UINT64_MAX) {
			wl_event_source_timer_update(st->timer_src, 0);
		} else {
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			uint64_t now = (uint64_t)ts.tv_sec * 1000000ULL +
				(uint64_t)ts.tv_nsec / 1000ULL;
			int delay_ms = timeout > now ? (int)((timeout - now + 999ULL) / 1000ULL) : 0;
			if (delay_ms < 1)
				delay_ms = 1;
			if (delay_ms > 600000)
				delay_ms = 600000;
			wl_event_source_timer_update(st->timer_src, delay_ms);
		}
	}
	if (st->fd_src) {
		int events = sd_bus_get_events(bus);
		uint32_t mask = 0;
		if (events < 0)
			events = POLLIN;
		if (events & POLLIN)
			mask |= WL_EVENT_READABLE;
		if (events & POLLOUT)
			mask |= WL_EVENT_WRITABLE;
		if (!mask)
			mask = WL_EVENT_READABLE;
		wl_event_source_fd_update(st->fd_src, mask);
	}
}

static sd_bus_message *tray_call_new(struct tray_state *st, const char *service,
		const char *path, const char *iface, const char *member, int *out_r) {
	if (out_r)
		*out_r = 0;
	if (!st || !st->bus) {
		if (out_r)
			*out_r = -ENOTCONN;
		return NULL;
	}
	sd_bus_message *m = NULL;
	int r = sd_bus_message_new_method_call(st->bus, &m, service, path, iface, member);
	if (r < 0) {
		if (out_r)
			*out_r = r;
		return NULL;
	}
	/* Never auto-activate or prompt for arbitrary services named by clients. */
	(void)sd_bus_message_set_auto_start(m, 0);
	(void)sd_bus_message_set_allow_interactive_authorization(m, 0);
	return m;
}

static void tray_emit_registered(struct tray_state *st, const struct tray_item *it) {
	if (!st->bus)
		return;
	int r = sd_bus_emit_signal(st->bus, TRAY_WATCHER_PATH, TRAY_WATCHER_IFACE,
		"StatusNotifierItemRegistered", "s", it->service);
	if (r < 0) {
		LOG_DEBUG("tray Registered signal failed: %s", strerror(-r));
		return;
	}
	(void)sd_bus_emit_properties_changed(st->bus, TRAY_WATCHER_PATH,
		TRAY_WATCHER_IFACE, "RegisteredStatusNotifierItems", NULL);
	tray_after_send(st);
	if (st->server)
		server_notify_changed(st->server);
}

static void tray_emit_unregistered(struct tray_state *st, const char *service) {
	if (!st->bus)
		return;
	int r = sd_bus_emit_signal(st->bus, TRAY_WATCHER_PATH, TRAY_WATCHER_IFACE,
		"StatusNotifierItemUnregistered", "s", service);
	if (r < 0) {
		LOG_DEBUG("tray Unregistered signal failed: %s", strerror(-r));
		return;
	}
	(void)sd_bus_emit_properties_changed(st->bus, TRAY_WATCHER_PATH,
		TRAY_WATCHER_IFACE, "RegisteredStatusNotifierItems", NULL);
	tray_after_send(st);
	if (st->server)
		server_notify_changed(st->server);
}

static void tray_remove_item_at(struct tray_state *st, int idx) {
	if (!st || idx < 0 || idx >= st->nitems)
		return;
	char service[TRAY_MAX_SERVICE];
	tray_copy_text(service, sizeof(service), st->items[idx].service);
	if (idx + 1 < st->nitems) {
		memmove(&st->items[idx], &st->items[idx + 1],
			(size_t)(st->nitems - idx - 1) * sizeof(st->items[0]));
	}
	st->nitems--;
	memset(&st->items[st->nitems], 0, sizeof(st->items[0]));
	tray_emit_unregistered(st, service);
}

static int tray_owner_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_call_ctx *ctx = userdata;
	if (!ctx)
		return 0;
	struct tray_state *st = ctx->st;
	uint64_t token = ctx->token;
	tray_call_release(ctx);
	if (!st || !st->bus || !m || sd_bus_message_is_method_error(m, NULL))
		return 0;
	const char *owner = NULL;
	if (sd_bus_message_read(m, "s", &owner) < 0 || !tray_valid_bus_name(owner))
		return 0;
	int idx = tray_find_token(st, token);
	if (idx >= 0 && !st->items[idx].owner[0])
		tray_copy_text(st->items[idx].owner, sizeof(st->items[idx].owner), owner);
	return 0;
}

static void tray_queue_owner(struct tray_state *st, uint64_t token) {
	int idx = tray_find_token(st, token);
	if (idx < 0 || !st->bus)
		return;
	struct tray_item *it = &st->items[idx];
	if (it->service[0] == ':') {
		tray_copy_text(it->owner, sizeof(it->owner), it->service);
		return;
	}
	struct tray_call_ctx *ctx = tray_call_alloc(st, TRAY_CALL_OWNER, token, 0, 0);
	if (!ctx)
		return;
	int r = 0;
	sd_bus_message *m = tray_call_new(st, "org.freedesktop.DBus", "/org/freedesktop/DBus",
		"org.freedesktop.DBus", "GetNameOwner", &r);
	if (!m) {
		tray_call_release(ctx);
		return;
	}
	if (r >= 0)
		r = sd_bus_message_append(m, "s", it->service);
	if (r >= 0)
		r = sd_bus_call_async(st->bus, NULL, m, tray_owner_cb, ctx, TRAY_CALL_TIMEOUT_USEC);
	sd_bus_message_unref(m);
	if (r < 0) {
		tray_call_release(ctx);
		LOG_DEBUG("tray GetNameOwner failed for %s: %s", it->service, strerror(-r));
		return;
	}
	tray_update_sources(st);
}

/* --------------------------------------------------------- property parsing */

static bool tray_prop_string(sd_bus_message *m, char *dst, size_t cap) {
	const char *v = NULL;
	if (sd_bus_message_read_basic(m, 's', &v) < 0)
		return false;
	tray_copy_text(dst, cap, v);
	return true;
}

static bool tray_parse_prop_variant(sd_bus_message *m, const char *name,
		struct tray_item_parsed *p) {
	char type = 0;
	const char *contents = NULL;
	if (sd_bus_message_peek_type(m, &type, &contents) < 0)
		return false;
	if (name && strcmp(name, "Title") == 0 && type == 's')
		return tray_prop_string(m, p->title, sizeof(p->title));
	if (name && strcmp(name, "Id") == 0 && type == 's')
		return tray_prop_string(m, p->item_id, sizeof(p->item_id));
	if (name && strcmp(name, "Status") == 0 && type == 's') {
		char status[TRAY_MAX_STATUS];
		if (!tray_prop_string(m, status, sizeof(status)))
			return false;
		if (strcmp(status, "Active") == 0) {
			p->active = true;
			p->needs_attention = false;
		} else if (strcmp(status, "NeedsAttention") == 0) {
			p->active = true;
			p->needs_attention = true;
		} else {
			p->active = false;
			p->needs_attention = false;
		}
		return true;
	}
	if (name && strcmp(name, "IconName") == 0 && type == 's')
		return tray_prop_string(m, p->icon_name, sizeof(p->icon_name));
	if (name && strcmp(name, "IconThemePath") == 0 && type == 's')
		return tray_prop_string(m, p->icon_theme_path, sizeof(p->icon_theme_path));
	if (name && strcmp(name, "Menu") == 0 && type == 'o') {
		const char *v = NULL;
		if (sd_bus_message_read_basic(m, 'o', &v) < 0)
			return false;
		if (tray_valid_object_path(v, false)) {
			tray_copy_text(p->menu_path, sizeof(p->menu_path), v);
			p->has_menu = true;
		}
		return true;
	}
	if (name && strcmp(name, "ItemIsMenu") == 0 && type == 'b') {
		int b = 0;
		if (sd_bus_message_read_basic(m, 'b', &b) < 0)
			return false;
		p->item_is_menu = b != 0;
		return true;
	}
	/* IconPixmap (a(iiay)) and all other properties are intentionally skipped:
	 * raw icon buffers are never stored. */
	return sd_bus_message_skip(m, NULL) >= 0;
}

static bool tray_parse_props(sd_bus_message *m, struct tray_item_parsed *p) {
	memset(p, 0, sizeof(*p));
	int r = sd_bus_message_enter_container(m, 'a', "{sv}");
	if (r <= 0)
		return false;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		const char *name = NULL;
		if (sd_bus_message_read(m, "s", &name) < 0) {
			sd_bus_message_exit_container(m);
			sd_bus_message_exit_container(m);
			return false;
		}
		if (sd_bus_message_enter_container(m, 'v', NULL) <= 0) {
			sd_bus_message_exit_container(m);
			sd_bus_message_exit_container(m);
			return false;
		}
		bool ok = tray_parse_prop_variant(m, name, p);
		int rv = sd_bus_message_exit_container(m);
		int re = sd_bus_message_exit_container(m);
		if (!ok || rv < 0 || re < 0)
			return false;
	}
	if (r < 0)
		return false;
	return sd_bus_message_exit_container(m) >= 0;
}

static void tray_apply_props(struct tray_item *it, const struct tray_item_parsed *p) {
	if (p->title[0])
		tray_copy_text(it->title, sizeof(it->title), p->title);
	else if (p->item_id[0])
		tray_copy_text(it->title, sizeof(it->title), p->item_id);
	else
		tray_copy_text(it->title, sizeof(it->title), it->service);
	tray_copy_text(it->item_id, sizeof(it->item_id), p->item_id);
	tray_copy_text(it->icon_name, sizeof(it->icon_name), p->icon_name);
	tray_copy_text(it->icon_theme_path, sizeof(it->icon_theme_path), p->icon_theme_path);
	tray_copy_text(it->menu_path, sizeof(it->menu_path), p->has_menu ? p->menu_path : "");
	it->has_menu = p->has_menu;
	it->active = p->active;
	it->needs_attention = p->needs_attention;
	it->item_is_menu = p->item_is_menu;
}

static int tray_props_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_call_ctx *ctx = userdata;
	if (!ctx)
		return 0;
	struct tray_state *st = ctx->st;
	uint64_t token = ctx->token;
	uint64_t seq = ctx->seq;
	tray_call_release(ctx);
	if (!st || !st->bus || !m)
		return 0;
	int idx = tray_find_token(st, token);
	if (idx < 0 || st->items[idx].refresh_seq != seq)
		return 0;
	struct tray_item *it = &st->items[idx];
	if (sd_bus_message_is_method_error(m, NULL)) {
		LOG_DEBUG("tray GetAll failed for %s", it->service);
		if (it->provisional)
			tray_remove_item_at(st, idx);
		return 0;
	}
	struct tray_item_parsed p;
	if (!tray_parse_props(m, &p)) {
		if (it->provisional)
			tray_remove_item_at(st, idx);
		return 0;
	}
	it = &st->items[idx];
	it->provisional = false;
	tray_apply_props(it, &p);
	if (st->server)
		server_notify_changed(st->server);
	return 0;
}

static bool tray_request_props(struct tray_state *st, uint64_t token) {
	int idx = tray_find_token(st, token);
	if (idx < 0 || !st->bus)
		return false;
	struct tray_item *it = &st->items[idx];
	uint64_t seq = ++it->refresh_seq;
	if (!seq)
		seq = ++it->refresh_seq;
	struct tray_call_ctx *ctx = tray_call_alloc(st, TRAY_CALL_PROPS, token, seq, 0);
	if (!ctx)
		return false;
	int r = 0;
	sd_bus_message *m = tray_call_new(st, it->service, it->path,
		TRAY_PROPERTIES_IFACE, "GetAll", &r);
	if (!m) {
		tray_call_release(ctx);
		return false;
	}
	if (r >= 0)
		r = sd_bus_message_append(m, "s", TRAY_SNI_IFACE);
	if (r >= 0)
		r = sd_bus_call_async(st->bus, NULL, m, tray_props_cb, ctx, TRAY_CALL_TIMEOUT_USEC);
	sd_bus_message_unref(m);
	if (r < 0) {
		tray_call_release(ctx);
		LOG_DEBUG("tray GetAll request failed for %s: %s", it->service, strerror(-r));
		return false;
	}
	tray_update_sources(st);
	return true;
}

/* --------------------------------------------------------------- item model */

static int tray_add_item(struct tray_state *st, const char *service, const char *path,
		const char *sender, bool provisional) {
	if (!st || !st->bus || !tray_valid_bus_name(service) ||
			!tray_valid_object_path(path, false))
		return -EINVAL;
	int idx = tray_find_service(st, service);
	if (idx >= 0) {
		struct tray_item *it = &st->items[idx];
		if (strcmp(it->path, path) != 0) {
			tray_copy_text(it->path, sizeof(it->path), path);
			tray_copy_text(it->title, sizeof(it->title), it->service);
			it->item_id[0] = it->icon_name[0] = 0;
			it->icon_theme_path[0] = it->menu_path[0] = it->owner[0] = 0;
			it->has_menu = it->item_is_menu = false;
			it->active = it->needs_attention = false;
		}
		if (sender && sender[0] == ':')
			tray_copy_text(it->owner, sizeof(it->owner), sender);
		it->provisional = it->provisional && provisional;
		tray_queue_owner(st, it->token);
		if (!tray_request_props(st, it->token) && it->provisional) {
			idx = tray_find_service(st, service);
			if (idx >= 0)
				tray_remove_item_at(st, idx);
			return -EIO;
		}
		return 0;
	}
	if (st->nitems >= TRAY_MAX_ITEMS)
		return -ENOSPC;
	struct tray_item *it = &st->items[st->nitems];
	memset(it, 0, sizeof(*it));
	it->token = ++st->next_token;
	if (!it->token)
		it->token = ++st->next_token;
	tray_copy_text(it->service, sizeof(it->service), service);
	tray_copy_text(it->path, sizeof(it->path), path);
	tray_copy_text(it->title, sizeof(it->title), service);
	if (sender && sender[0] == ':')
		tray_copy_text(it->owner, sizeof(it->owner), sender);
	it->provisional = provisional;
	st->nitems++;
	tray_emit_registered(st, it);
	uint64_t token = it->token;
	tray_queue_owner(st, token);
	if (!tray_request_props(st, token)) {
		if (provisional) {
			idx = tray_find_token(st, token);
			if (idx >= 0)
				tray_remove_item_at(st, idx);
			return -EIO;
		}
	}
	return 0;
}

/* ----------------------------------------------------------- watcher vtable */

static int tray_method_register_item(sd_bus_message *m, void *userdata,
		sd_bus_error *ret_error) {
	struct tray_state *st = userdata;
	const char *arg = NULL;
	int r = sd_bus_message_read(m, "s", &arg);
	if (r < 0 || !arg) {
		if (ret_error)
			sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.InvalidArgs",
				"expected a service name or object path");
		return -EINVAL;
	}
	const char *sender = sd_bus_message_get_sender(m);
	if (!tray_valid_bus_name(sender)) {
		if (ret_error)
			sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.InvalidArgs",
				"invalid sender");
		return -EINVAL;
	}
	char service[TRAY_MAX_SERVICE];
	char path[TRAY_MAX_PATH];
	if (arg[0] == '/') {
		if (!tray_valid_object_path(arg, false) || !tray_valid_bus_name(sender)) {
			if (ret_error)
				sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.InvalidArgs",
					"invalid item object path");
			return -EINVAL;
		}
		tray_copy_text(service, sizeof(service), sender);
		tray_copy_text(path, sizeof(path), arg);
	} else {
		const char *svc = arg[0] ? arg : sender;
		if (!tray_valid_bus_name(svc)) {
			if (ret_error)
				sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.InvalidArgs",
					"invalid service name");
			return -EINVAL;
		}
		tray_copy_text(service, sizeof(service), svc);
		tray_copy_text(path, sizeof(path), TRAY_SNI_PATH);
	}
	if (!st || !st->bus) {
		if (ret_error)
			sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.Disconnected",
				"tray watcher is not connected");
		return -ENOTCONN;
	}
	r = tray_add_item(st, service, path, sender, false);
	if (r == -ENOSPC) {
		if (ret_error)
			sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.LimitsExceeded",
				"tray item limit reached");
		return -ENOSPC;
	}
	if (r < 0) {
		if (ret_error)
			sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.InvalidArgs",
				"could not register tray item");
		return r;
	}
	return sd_bus_reply_method_return(m, NULL);
}

static int tray_method_register_host(sd_bus_message *m, void *userdata,
		sd_bus_error *ret_error) {
	(void)userdata;
	const char *arg = NULL;
	int r = sd_bus_message_read(m, "s", &arg);
	if (r < 0 || !arg) {
		if (ret_error)
			sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.InvalidArgs",
				"expected a service name");
		return -EINVAL;
	}
	if (arg[0] && !tray_valid_bus_name(arg)) {
		if (ret_error)
			sd_bus_error_set_const(ret_error, "org.freedesktop.DBus.Error.InvalidArgs",
				"invalid service name");
		return -EINVAL;
	}
	/* Polaris is both watcher and host, so IsStatusNotifierHostRegistered is
	 * already true and items may register immediately. */
	return sd_bus_reply_method_return(m, NULL);
}

static int tray_prop_registered(sd_bus *bus, const char *path, const char *interface,
		const char *property, sd_bus_message *reply, void *userdata,
		sd_bus_error *ret_error) {
	(void)bus;
	(void)path;
	(void)interface;
	(void)property;
	(void)ret_error;
	struct tray_state *st = userdata;
	int r = sd_bus_message_open_container(reply, 'a', "s");
	if (r < 0)
		return r;
	if (st) {
		for (int i = 0; i < st->nitems; i++) {
			r = sd_bus_message_append(reply, "s", st->items[i].service);
			if (r < 0)
				return r;
		}
	}
	return sd_bus_message_close_container(reply);
}

static int tray_prop_host_registered(sd_bus *bus, const char *path,
		const char *interface, const char *property, sd_bus_message *reply,
		void *userdata, sd_bus_error *ret_error) {
	(void)bus;
	(void)path;
	(void)interface;
	(void)property;
	(void)ret_error;
	struct tray_state *st = userdata;
	return sd_bus_message_append(reply, "b", st && st->host_registered ? 1 : 0);
}

static int tray_prop_protocol_version(sd_bus *bus, const char *path,
		const char *interface, const char *property, sd_bus_message *reply,
		void *userdata, sd_bus_error *ret_error) {
	(void)bus;
	(void)path;
	(void)interface;
	(void)property;
	(void)reply;
	(void)userdata;
	(void)ret_error;
	return sd_bus_message_append(reply, "i", 0);
}

static const sd_bus_vtable tray_watcher_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "",
		tray_method_register_item, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "",
		tray_method_register_host, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", tray_prop_registered,
		0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
	SD_BUS_PROPERTY("IsStatusNotifierHostRegistered", "b",
		tray_prop_host_registered, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
	SD_BUS_PROPERTY("ProtocolVersion", "i", tray_prop_protocol_version, 0, 0),
	SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
	SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
	SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
	SD_BUS_VTABLE_END
};

/* ------------------------------------------------------------- bus signals */

static void tray_refresh_sender(struct tray_state *st, const char *sender) {
	if (!st || !sender)
		return;
	for (int i = 0; i < st->nitems; i++) {
		struct tray_item *it = &st->items[i];
		if (strcmp(it->owner, sender) == 0 || strcmp(it->service, sender) == 0) {
			(void)tray_request_props(st, it->token);
			return;
		}
	}
}

static int tray_item_signal_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_state *st = userdata;
	if (!st || !st->bus || !m)
		return 0;
	const char *iface = sd_bus_message_get_interface(m);
	if (!iface || strcmp(iface, TRAY_SNI_IFACE) != 0)
		return 0;
	tray_refresh_sender(st, sd_bus_message_get_sender(m));
	return 0;
}

static int tray_properties_changed_cb(sd_bus_message *m, void *userdata,
		sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_state *st = userdata;
	if (!st || !st->bus || !m)
		return 0;
	const char *iface = NULL;
	if (sd_bus_message_read(m, "s", &iface) < 0 || !iface ||
			strcmp(iface, TRAY_SNI_IFACE) != 0)
		return 0;
	tray_refresh_sender(st, sd_bus_message_get_sender(m));
	return 0;
}

static int tray_name_owner_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_state *st = userdata;
	if (!st || !st->bus || !m)
		return 0;
	const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
	if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0 || !name)
		return 0;
	(void)old_owner;
	if (!tray_valid_bus_name(name))
		return 0;
	int i = 0;
	while (i < st->nitems) {
		if (strcmp(st->items[i].service, name) != 0) {
			i++;
			continue;
		}
		if (!new_owner || !*new_owner) {
			tray_remove_item_at(st, i);
			continue;
		}
		if (tray_valid_bus_name(new_owner)) {
			struct tray_item *it = &st->items[i];
			tray_copy_text(it->owner, sizeof(it->owner), new_owner);
			(void)tray_request_props(st, it->token);
		}
		i++;
	}
	return 0;
}

/* -------------------------------------------------------------- menu calls */

static bool tray_request_menu_layout(struct tray_state *st, uint64_t token) {
	int idx = tray_find_token(st, token);
	if (idx < 0 || !st->bus)
		return false;
	struct tray_item *it = &st->items[idx];
	if (!it->has_menu || !tray_valid_object_path(it->menu_path, false))
		return false;
	struct tray_call_ctx *ctx = tray_call_alloc(st, TRAY_CALL_ABOUT, token, 0, 0);
	if (!ctx)
		return false;
	int r = 0;
	sd_bus_message *m = tray_call_new(st, it->service, it->menu_path,
		TRAY_MENU_IFACE, "AboutToShow", &r);
	if (!m) {
		tray_call_release(ctx);
		return false;
	}
	if (r >= 0)
		r = sd_bus_message_append(m, "i", 0);
	if (r >= 0)
		r = sd_bus_call_async(st->bus, NULL, m, tray_about_cb, ctx, TRAY_MENU_TIMEOUT_USEC);
	sd_bus_message_unref(m);
	if (r < 0) {
		tray_call_release(ctx);
		LOG_DEBUG("tray AboutToShow failed for %s: %s", it->service, strerror(-r));
		return false;
	}
	tray_update_sources(st);
	return true;
}

static bool tray_send_get_layout(struct tray_state *st, uint64_t token) {
	int idx = tray_find_token(st, token);
	if (idx < 0 || !st->bus)
		return false;
	struct tray_item *it = &st->items[idx];
	struct tray_call_ctx *ctx = tray_call_alloc(st, TRAY_CALL_LAYOUT, token, 0, 0);
	if (!ctx)
		return false;
	int r = 0;
	sd_bus_message *m = tray_call_new(st, it->service, it->menu_path,
		TRAY_MENU_IFACE, "GetLayout", &r);
	if (!m) {
		tray_call_release(ctx);
		return false;
	}
	if (r >= 0)
		r = sd_bus_message_append(m, "ii", 0, -1);
	if (r >= 0)
		r = sd_bus_message_open_container(m, 'a', "s");
	if (r >= 0)
		r = sd_bus_message_close_container(m);
	if (r >= 0)
		r = sd_bus_call_async(st->bus, NULL, m, tray_layout_cb, ctx, TRAY_MENU_TIMEOUT_USEC);
	sd_bus_message_unref(m);
	if (r < 0) {
		tray_call_release(ctx);
		LOG_DEBUG("tray GetLayout failed for %s: %s", it->service, strerror(-r));
		return false;
	}
	tray_update_sources(st);
	return true;
}

static int tray_about_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_call_ctx *ctx = userdata;
	if (!ctx)
		return 0;
	struct tray_state *st = ctx->st;
	uint64_t token = ctx->token;
	tray_call_release(ctx);
	if (!st || !st->bus || !m || sd_bus_message_is_method_error(m, NULL))
		return 0;
	if (tray_find_token(st, token) >= 0)
		(void)tray_send_get_layout(st, token);
	return 0;
}

static int tray_layout_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_call_ctx *ctx = userdata;
	if (!ctx)
		return 0;
	struct tray_state *st = ctx->st;
	uint64_t token = ctx->token;
	tray_call_release(ctx);
	if (!st || !st->bus || !m || sd_bus_message_is_method_error(m, NULL)) {
		LOG_DEBUG("tray GetLayout reply failed");
		return 0;
	}
	/* The layout itself is intentionally not cached; validate its shape only. */
	const char *sig = sd_bus_message_get_signature(m, 1);
	if (!sig || strcmp(sig, "u(ia{sv}av)") != 0) {
		LOG_DEBUG("tray GetLayout reply has unexpected signature");
		return 0;
	}
	int idx = tray_find_token(st, token);
	if (idx >= 0)
		LOG_DEBUG("tray menu layout ready for %s", st->items[idx].service);
	return 0;
}

static bool tray_send_item_action(struct tray_state *st, const struct tray_item *it,
		const char *member) {
	int r = 0;
	sd_bus_message *m = tray_call_new(st, it->service, it->path,
		TRAY_SNI_IFACE, member, &r);
	if (!m)
		return false;
	(void)sd_bus_message_set_expect_reply(m, 0);
	if (r >= 0)
		r = sd_bus_message_append(m, "ii", 0, 0);
	if (r >= 0)
		r = sd_bus_send(st->bus, m, NULL);
	sd_bus_message_unref(m);
	if (r < 0) {
		LOG_DEBUG("tray %s failed for %s: %s", member, it->service, strerror(-r));
		return false;
	}
	tray_after_send(st);
	return true;
}

static bool tray_send_menu_event(struct tray_state *st, const struct tray_item *it,
		int32_t item_id) {
	int r = 0;
	sd_bus_message *m = tray_call_new(st, it->service, it->menu_path,
		TRAY_MENU_IFACE, "Event", &r);
	if (!m)
		return false;
	(void)sd_bus_message_set_expect_reply(m, 0);
	if (r >= 0)
		r = sd_bus_message_append(m, "is", item_id, "clicked");
	if (r >= 0)
		r = sd_bus_message_open_container(m, 'v', "i");
	if (r >= 0)
		r = sd_bus_message_append(m, "i", 0);
	if (r >= 0)
		r = sd_bus_message_close_container(m);
	if (r >= 0)
		r = sd_bus_message_append(m, "u", (uint32_t)0);
	if (r >= 0)
		r = sd_bus_send(st->bus, m, NULL);
	sd_bus_message_unref(m);
	if (r < 0) {
		LOG_DEBUG("tray menu Event failed for %s: %s", it->service, strerror(-r));
		return false;
	}
	tray_after_send(st);
	return true;
}

/* ------------------------------------------------------------- bus lifecycle */

static void tray_bus_close(struct tray_state *st) {
	if (!st)
		return;
	if (st->fd_src) {
		wl_event_source_remove(st->fd_src);
		st->fd_src = NULL;
	}
	if (st->timer_src) {
		wl_event_source_remove(st->timer_src);
		st->timer_src = NULL;
	}
	if (st->bus) {
		sd_bus_flush_close_unref(st->bus);
		st->bus = NULL;
	}
	for (int i = 0; i < TRAY_MAX_CALLS; i++)
		st->calls[i].used = false;
	st->nitems = 0;
	memset(st->items, 0, sizeof(st->items));
}

static void tray_bus_lost(struct tray_state *st) {
	if (!st)
		return;
	LOG_DEBUG("tray session bus disconnected");
	tray_bus_close(st);
	tray_schedule_reconnect(st);
}

static int tray_dispatch(struct tray_state *st) {
	if (!st || !st->bus)
		return 0;
	int r;
	do {
		r = sd_bus_process(st->bus, NULL);
	} while (r > 0);
	if (r < 0) {
		LOG_DEBUG("tray bus error: %s", strerror(-r));
		tray_bus_lost(st);
		return 0;
	}
	tray_update_sources(st);
	return 0;
}

static int tray_bus_fd_cb(int fd, uint32_t mask, void *data) {
	(void)fd;
	(void)mask;
	return tray_dispatch(data);
}

static int tray_bus_timer_cb(void *data) {
	return tray_dispatch(data);
}

static int tray_reconnect_cb(void *data) {
	struct tray_state *st = data;
	if (!st || st->closing)
		return 0;
	int r = tray_connect(st);
	if (r == 0)
		return 0;
	if (r == -EEXIST || r == -EALREADY || r == -EBUSY) {
		LOG_DEBUG("tray watcher name is owned by another process; reconnect stopped");
		return 0;
	}
	tray_schedule_reconnect(st);
	return 0;
}

static void tray_schedule_reconnect(struct tray_state *st) {
	if (!st || st->closing || !st->loop)
		return;
	if (st->reconnect_attempts >= TRAY_RECONNECT_MAX) {
		LOG_DEBUG("tray reconnect limit reached");
		return;
	}
	if (!st->reconnect_src) {
		st->reconnect_src = wl_event_loop_add_timer(st->loop, tray_reconnect_cb, st);
		if (!st->reconnect_src)
			return;
	}
	unsigned delay_ms = 1000u << st->reconnect_attempts;
	if (delay_ms > 16000u)
		delay_ms = 16000u;
	st->reconnect_attempts++;
	wl_event_source_timer_update(st->reconnect_src, (int)delay_ms);
}

static void tray_scan_existing(struct tray_state *st) {
	if (!st || !st->bus)
		return;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	sd_bus_message *call = NULL, *reply = NULL;
	int r = sd_bus_message_new_method_call(st->bus, &call, "org.freedesktop.DBus",
		"/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames");
	if (r < 0)
		return;
	(void)sd_bus_message_set_auto_start(call, 0);
	(void)sd_bus_message_set_allow_interactive_authorization(call, 0);
	r = sd_bus_call(st->bus, call, TRAY_SYNC_TIMEOUT_USEC, &err, &reply);
	sd_bus_message_unref(call);
	if (r < 0) {
		LOG_DEBUG("tray ListNames failed: %s", err.message ? err.message : strerror(-r));
		sd_bus_error_free(&err);
		return;
	}
	r = sd_bus_message_enter_container(reply, 'a', "s");
	if (r > 0) {
		const char *name = NULL;
		int candidates = 0;
		while (sd_bus_message_read(reply, "s", &name) > 0) {
			if (!name || strncmp(name, TRAY_SNI_IFACE, strlen(TRAY_SNI_IFACE)) != 0)
				continue;
			if (candidates >= TRAY_MAX_ITEMS * 2 || st->nitems >= TRAY_MAX_ITEMS)
				continue;
			if (tray_find_service(st, name) >= 0)
				continue;
			candidates++;
			(void)tray_add_item(st, name, TRAY_SNI_PATH, NULL, true);
		}
		(void)sd_bus_message_exit_container(reply);
	}
	sd_bus_message_unref(reply);
	sd_bus_error_free(&err);
}

static int tray_connect(struct tray_state *st) {
	if (!st || !st->loop)
		return -EINVAL;
	struct sd_bus *bus = NULL;
	int r = sd_bus_open_user(&bus);
	if (r < 0)
		return r;
	(void)sd_bus_set_allow_interactive_authorization(bus, 0);
	(void)sd_bus_set_method_call_timeout(bus, TRAY_SYNC_TIMEOUT_USEC);
	r = sd_bus_add_object_vtable(bus, NULL, TRAY_WATCHER_PATH, TRAY_WATCHER_IFACE,
		tray_watcher_vtable, st);
	if (r < 0)
		goto fail;
	r = sd_bus_add_match(bus, NULL, TRAY_MATCH_NAME_OWNER, tray_name_owner_cb, st);
	if (r < 0)
		goto fail;
	r = sd_bus_add_match(bus, NULL, TRAY_MATCH_ITEM_SIGNAL, tray_item_signal_cb, st);
	if (r < 0)
		goto fail;
	r = sd_bus_add_match(bus, NULL, TRAY_MATCH_PROPERTIES_CHANGED,
		tray_properties_changed_cb, st);
	if (r < 0)
		goto fail;
	/* Never queue and never replace another watcher: if the name is already
	 * owned (another desktop shell), quietly stand down. */
	r = sd_bus_request_name(bus, TRAY_WATCHER_NAME, 0);
	if (r < 0) {
		LOG_DEBUG("tray watcher name unavailable: %s", strerror(-r));
		goto fail;
	}
	if (r == 0) {
		r = -EBUSY;
		goto fail;
	}
	st->bus = bus;
	st->host_registered = true;
	st->reconnect_attempts = 0;
	int fd = sd_bus_get_fd(bus);
	if (fd < 0) {
		r = fd;
		tray_bus_close(st);
		return r;
	}
	st->fd_src = wl_event_loop_add_fd(st->loop, fd, WL_EVENT_READABLE, tray_bus_fd_cb, st);
	st->timer_src = wl_event_loop_add_timer(st->loop, tray_bus_timer_cb, st);
	if (!st->fd_src || !st->timer_src) {
		tray_bus_close(st);
		return -ENOMEM;
	}
	tray_update_sources(st);
	tray_scan_existing(st);
	(void)sd_bus_flush(bus);
	return 0;
fail:
	sd_bus_flush_close_unref(bus);
	return r;
}

/* --------------------------------------------------------------- public API */

void tray_dbus_init(struct polaris_server *s) {
	if (!s || !s->loop || tray_find(s))
		return;
	struct tray_state *st = calloc(1, sizeof(*st));
	if (!st)
		return;
	st->server = s;
	st->loop = s->loop;
	st->host_registered = true;
	int r = tray_connect(st);
	if (r < 0) {
		/* Headless/no session bus: stay quiet and leave tray_state_json as []. */
		LOG_DEBUG("tray D-Bus unavailable: %s", strerror(-r));
		free(st);
		return;
	}
	st->next = tray_states;
	tray_states = st;
	LOG_DEBUG("tray watcher ready");
}

void tray_dbus_fini(struct polaris_server *s) {
	if (!s)
		return;
	struct tray_state **pp = &tray_states;
	while (*pp) {
		struct tray_state *st = *pp;
		if (st->server != s) {
			pp = &st->next;
			continue;
		}
		*pp = st->next;
		st->closing = true;
		if (st->reconnect_src) {
			wl_event_source_remove(st->reconnect_src);
			st->reconnect_src = NULL;
		}
		tray_bus_close(st);
		free(st);
		return;
	}
}

char *tray_state_json(struct polaris_server *s) {
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "[");
	struct tray_state *st = tray_find(s);
	if (st) {
		for (int i = 0; i < st->nitems; i++) {
			struct tray_item *it = &st->items[i];
			if (i)
				strbuf_append(&sb, ",");
			strbuf_append(&sb, "{\"id\":");
			strbuf_append_json_string(&sb, it->service);
			strbuf_append(&sb, ",\"title\":");
			strbuf_append_json_string(&sb, it->title);
			strbuf_append(&sb, ",\"status\":");
			strbuf_append_json_string(&sb, it->active ? "Active" : "Passive");
			strbuf_append(&sb, ",\"icon\":");
			strbuf_append_json_string(&sb, it->icon_name);
			strbuf_append(&sb, ",\"has_menu\":");
			strbuf_append(&sb, it->has_menu ? "true" : "false");
			strbuf_append(&sb, ",\"needs_attention\":");
			strbuf_append(&sb, it->needs_attention ? "true" : "false");
			strbuf_append(&sb, "}");
		}
	}
	strbuf_append(&sb, "]");
	if (!sb.data)
		return xstrdup("[]");
	return sb.data;
}

int tray_item_count(struct polaris_server *s) {
	struct tray_state *st = tray_find(s);
	return st ? st->nitems : 0;
}

bool tray_item_info(struct polaris_server *s, int idx, char *service, size_t scap,
		char *title, size_t tcap) {
	struct tray_state *st = tray_find(s);
	if (!st || idx < 0 || idx >= st->nitems)
		return false;
	const struct tray_item *it = &st->items[idx];
	if (service && scap)
		snprintf(service, scap, "%s", it->service);
	if (title && tcap)
		snprintf(title, tcap, "%s", it->title);
	return true;
}

bool tray_cmd(struct polaris_server *s, const char *cmd) {
	struct tray_state *st = tray_find(s);
	if (!st || !st->bus || !cmd)
		return false;
	const char *rest = NULL;
	if (tray_cmd_rest(cmd, "activate", &rest) || tray_cmd_rest(cmd, "context", &rest)) {
		bool activate = strncmp(cmd, "activate", 8) == 0;
		char service[TRAY_MAX_SERVICE];
		if (!tray_token(&rest, service, sizeof(service)) || !tray_rest_empty(rest))
			return false;
		if (!tray_valid_bus_name(service))
			return false;
		int idx = tray_find_service(st, service);
		if (idx < 0)
			return false;
		return tray_send_item_action(st, &st->items[idx],
			activate ? "Activate" : "ContextMenu");
	}
	if (tray_cmd_rest(cmd, "menu", &rest)) {
		char service[TRAY_MAX_SERVICE];
		if (!tray_token(&rest, service, sizeof(service)) ||
				!tray_valid_bus_name(service))
			return false;
		int idx = tray_find_service(st, service);
		if (idx < 0)
			return false;
		struct tray_item *it = &st->items[idx];
		if (tray_rest_empty(rest))
			return tray_request_menu_layout(st, it->token);
		char idbuf[16];
		if (!tray_token(&rest, idbuf, sizeof(idbuf)) || !tray_rest_empty(rest))
			return false;
		int32_t item_id = 0;
		if (!tray_parse_item_id(idbuf, &item_id))
			return false;
		if (!it->has_menu || !tray_valid_object_path(it->menu_path, false))
			return false;
		return tray_send_menu_event(st, it, item_id);
	}
	return false;
}
