#include "tray.h"
#include "server.h"
#include "util.h"
#include "log.h"

#include <cairo/cairo.h>
#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>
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
#define TRAY_MAX_ICON_FILE 512
#define TRAY_MAX_STATUS 24

#define TRAY_ICON_MAX_BYTES (8u * 1024u * 1024u)
#define TRAY_ICON_PIXMAP_MAX 256
#define TRAY_ICON_SCAN_DIRS 32
#define TRAY_ICON_SCAN_DEPTH 3
#define TRAY_ICON_SCAN_ENTRIES 128
#define TRAY_THEME_PATH_ROOTS 4

#define TRAY_MENU_MAX_NODES 96
#define TRAY_MENU_MAX_DEPTH 4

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
	char icon_file[TRAY_MAX_ICON_FILE];   /* resolved theme or cached pixmap icon */
	char pixmap_file[TRAY_MAX_ICON_FILE]; /* cached PNG we own and unlink */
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
	unsigned char *pixmap; /* best bounded IconPixmap candidate (ARGB32) */
	int pixmap_w;
	int pixmap_h;
	bool active;
	bool needs_attention;
	bool has_menu;
	bool item_is_menu;
};

struct tray_menu_node {
	int32_t id;
	char label[TRAY_MENU_LABEL_MAX];
	int16_t first_child;
	int16_t last_child;
	int16_t next_sibling;
	bool enabled;
	bool sep;
	bool submenu;
	bool toggle;
	bool checked;
};

struct tray_menu_cache {
	bool valid;
	char service[TRAY_MAX_SERVICE];
	char path[TRAY_MAX_PATH];
	struct tray_menu_node nodes[TRAY_MENU_MAX_NODES];
	int count;
	int16_t root_first;
	int16_t root_last;
};

enum tray_call_kind {
	TRAY_CALL_PROPS,
	TRAY_CALL_OWNER,
	TRAY_CALL_ABOUT,
	TRAY_CALL_LAYOUT,
	TRAY_CALL_NAMES,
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
	struct tray_menu_cache menu;
	uint64_t popup_seq;
	uint64_t popup_token;
	bool popup_pending;
	bool host_registered;
	bool closing;
};

static struct tray_state *tray_states;

static void tray_update_sources(struct tray_state *st);
static bool tray_request_props(struct tray_state *st, uint64_t token);
static void tray_remove_item_at(struct tray_state *st, int idx);
static bool tray_send_get_layout(struct tray_state *st, uint64_t token, uint64_t seq);
static bool tray_request_menu_layout(struct tray_state *st, uint64_t token, uint64_t seq);
static int tray_connect(struct tray_state *st);
static int tray_about_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int tray_layout_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int tray_names_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static void tray_menu_cache_clear(struct tray_state *st);
static void tray_parsed_clear(struct tray_item_parsed *p);
static void tray_item_clear_pixmap(struct tray_item *it);
static bool tray_send_item_action(struct tray_state *st, const struct tray_item *it,
	const char *member);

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

/* ---------------------------------------------------------- icon resolution */

static bool tray_regular_icon(const char *path) {
	if (!path || !*path)
		return false;
	struct stat st;
	if (stat(path, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0)
		return false;
	return (uint64_t)st.st_size <= (uint64_t)TRAY_ICON_MAX_BYTES;
}

static bool tray_try_icon_file(const char *dir, const char *name, char *out, size_t cap) {
	static const char *const exts[] = { ".png", ".svg" };
	char path[TRAY_MAX_ICON_FILE];
	for (size_t i = 0; i < sizeof(exts) / sizeof(exts[0]); i++) {
		int n = snprintf(path, sizeof(path), "%s/%s%s", dir, name, exts[i]);
		if (n <= 0 || (size_t)n >= sizeof(path) || (size_t)n + 1 > cap)
			continue;
		if (!tray_regular_icon(path))
			continue;
		memcpy(out, path, (size_t)n + 1);
		return true;
	}
	return false;
}

static bool tray_theme_icon_in_root(const char *root, const char *name,
		char *out, size_t cap) {
	struct tray_scan_dir {
		char path[TRAY_MAX_ICON_FILE];
		int depth;
	};
	struct tray_scan_dir queue[TRAY_ICON_SCAN_DIRS];
	int qh = 0, qt = 0;
	int n = snprintf(queue[0].path, sizeof(queue[0].path), "%s", root);
	if (n <= 0 || (size_t)n >= sizeof(queue[0].path))
		return false;
	queue[0].depth = 0;
	qt = 1;
	while (qh < qt) {
		const char *dir = queue[qh].path;
		int depth = queue[qh].depth;
		if (tray_try_icon_file(dir, name, out, cap))
			return true;
		if (depth >= TRAY_ICON_SCAN_DEPTH) {
			qh++;
			continue;
		}
		DIR *d = opendir(dir);
		if (!d) {
			qh++;
			continue;
		}
		int seen = 0;
		struct dirent *de;
		while ((de = readdir(d)) != NULL && seen < TRAY_ICON_SCAN_ENTRIES) {
			if (de->d_name[0] == '.')
				continue;
			seen++;
			if (qt >= TRAY_ICON_SCAN_DIRS)
				continue;
			char child[TRAY_MAX_ICON_FILE];
			int pn = snprintf(child, sizeof(child), "%s/%s", dir, de->d_name);
			if (pn <= 0 || (size_t)pn >= sizeof(child))
				continue;
			struct stat cst;
			if (lstat(child, &cst) != 0 || !S_ISDIR(cst.st_mode))
				continue;
			memcpy(queue[qt].path, child, (size_t)pn + 1);
			queue[qt].depth = depth + 1;
			qt++;
		}
		closedir(d);
		qh++;
	}
	return false;
}

static bool tray_icon_theme_find(const char *theme_path, const char *name,
		char *out, size_t cap) {
	if (!theme_path || !*theme_path || !name || !*name || strlen(name) > TRAY_MAX_ICON)
		return false;
	if (strchr(name, '/') || strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
		return false;
	const char *p = theme_path;
	for (int roots = 0; *p && roots < TRAY_THEME_PATH_ROOTS; roots++) {
		const char *colon = strchr(p, ':');
		size_t n = colon ? (size_t)(colon - p) : strlen(p);
		if (n > 0 && n < TRAY_MAX_THEME_PATH) {
			char root[TRAY_MAX_THEME_PATH];
			memcpy(root, p, n);
			root[n] = 0;
			while (n > 1 && root[n - 1] == '/')
				root[--n] = 0;
			bool dotdot = strstr(root, "/../") != NULL ||
				(n >= 3 && strcmp(root + n - 3, "/..") == 0);
			if (root[0] == '/' && !dotdot &&
					tray_theme_icon_in_root(root, name, out, cap))
				return true;
		}
		if (!colon)
			break;
		p = colon + 1;
	}
	return false;
}

static uint64_t tray_pixmap_hash(const unsigned char *data, size_t n, int w, int h,
		uint64_t token) {
	uint64_t hash = 1469598103934665603ULL;
	/* Keep the hash portable and independent of struct padding. */
	uint64_t mix = token;
	for (int i = 0; i < 8; i++) {
		hash ^= (unsigned char)(mix >> (i * 8));
		hash *= 1099511628211ULL;
	}
	uint64_t dims = ((uint64_t)(uint32_t)w << 32) | (uint32_t)h;
	for (int i = 0; i < 8; i++) {
		hash ^= (unsigned char)(dims >> (i * 8));
		hash *= 1099511628211ULL;
	}
	for (size_t i = 0; i < n; i++) {
		hash ^= data[i];
		hash *= 1099511628211ULL;
	}
	return hash;
}

static bool tray_pixmap_cache_path(struct tray_item *it, const unsigned char *data,
		size_t n, int w, int h, char *out, size_t cap) {
	char *dir = polaris_cache_dir();
	if (!dir)
		return false;
	char *sub = path_join(dir, "tray-icons");
	free(dir);
	if (!sub)
		return false;
	bool dir_ok = mkdir_p(sub, 0700);
	int pn = 0;
	if (dir_ok) {
		uint64_t hash = tray_pixmap_hash(data, n, w, h, it->token);
		pn = snprintf(out, cap, "%s/%llu-%016llx.png", sub,
			(unsigned long long)it->token, (unsigned long long)hash);
	}
	free(sub);
	return dir_ok && pn > 0 && (size_t)pn < cap;
}

static cairo_surface_t *tray_pixmap_surface(const unsigned char *px, int w, int h) {
	if (!px || w < 1 || h < 1 || w > TRAY_ICON_PIXMAP_MAX || h > TRAY_ICON_PIXMAP_MAX)
		return NULL;
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		return NULL;
	}
	unsigned char *dst = cairo_image_surface_get_data(surf);
	int stride = cairo_image_surface_get_stride(surf);
	if (!dst) {
		cairo_surface_destroy(surf);
		return NULL;
	}
	for (int y = 0; y < h; y++) {
		for (int x = 0; x < w; x++) {
			const unsigned char *src = px + ((size_t)y * (size_t)w + (size_t)x) * 4;
			unsigned a = src[0], r = src[1], g = src[2], b = src[3];
			unsigned pr = (r * a + 127u) / 255u;
			unsigned pg = (g * a + 127u) / 255u;
			unsigned pb = (b * a + 127u) / 255u;
			uint32_t pixel = ((uint32_t)a << 24) | (pr << 16) | (pg << 8) | pb;
			memcpy(dst + (size_t)y * (size_t)stride + (size_t)x * 4, &pixel, 4);
		}
	}
	cairo_surface_mark_dirty(surf);
	return surf;
}

static void tray_item_clear_pixmap(struct tray_item *it) {
	if (it && it->pixmap_file[0]) {
		(void)unlink(it->pixmap_file);
		it->pixmap_file[0] = 0;
	}
}

static void tray_apply_icon(struct tray_item *it, const struct tray_item_parsed *p) {
	char theme_file[TRAY_MAX_ICON_FILE];
	char new_pix[TRAY_MAX_ICON_FILE];
	theme_file[0] = new_pix[0] = 0;
	bool have_theme = p->icon_name[0] && p->icon_theme_path[0] &&
		tray_icon_theme_find(p->icon_theme_path, p->icon_name,
			theme_file, sizeof(theme_file));
	bool have_pix = false;
	if (!have_theme && p->pixmap && p->pixmap_w > 0 && p->pixmap_h > 0) {
		size_t bytes = (size_t)p->pixmap_w * (size_t)p->pixmap_h * 4u;
		if (tray_pixmap_cache_path(it, p->pixmap, bytes, p->pixmap_w,
				p->pixmap_h, new_pix, sizeof(new_pix))) {
			if (strcmp(new_pix, it->pixmap_file) == 0 && tray_regular_icon(new_pix)) {
				have_pix = true;
			} else {
				cairo_surface_t *surf = tray_pixmap_surface(p->pixmap,
					p->pixmap_w, p->pixmap_h);
				if (surf) {
					have_pix = write_png_atomic(new_pix, surf);
					cairo_surface_destroy(surf);
				}
			}
		}
	}
	char old_pix[TRAY_MAX_ICON_FILE];
	snprintf(old_pix, sizeof(old_pix), "%s", it->pixmap_file);
	if (old_pix[0] && (!have_pix || strcmp(old_pix, new_pix) != 0))
		(void)unlink(old_pix);
	if (have_theme) {
		snprintf(it->icon_file, sizeof(it->icon_file), "%s", theme_file);
		it->pixmap_file[0] = 0;
	} else if (have_pix) {
		snprintf(it->icon_file, sizeof(it->icon_file), "%s", new_pix);
		snprintf(it->pixmap_file, sizeof(it->pixmap_file), "%s", new_pix);
	} else {
		it->icon_file[0] = 0;
		it->pixmap_file[0] = 0;
	}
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
	tray_item_clear_pixmap(&st->items[idx]);
	if (st->menu.valid && strcmp(st->menu.service, service) == 0)
		tray_menu_cache_clear(st);
	if (st->popup_pending && st->popup_token == st->items[idx].token)
		st->popup_pending = false;
	if (st->server)
		wm_menu_tray_removed(st->server, service);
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

static void tray_parsed_clear(struct tray_item_parsed *p) {
	if (!p)
		return;
	free(p->pixmap);
	p->pixmap = NULL;
	p->pixmap_w = 0;
	p->pixmap_h = 0;
}

static bool tray_prop_string(sd_bus_message *m, char *dst, size_t cap) {
	const char *v = NULL;
	if (sd_bus_message_read_basic(m, 's', &v) < 0)
		return false;
	tray_copy_text(dst, cap, v);
	return true;
}

/* IconPixmap is a(iiay): width, height and ARGB32 bytes in network order.
 * Only bounded candidates are considered; the one closest to 32 px wins. */
static bool tray_parse_icon_pixmap(sd_bus_message *m, struct tray_item_parsed *p) {
	int r = sd_bus_message_enter_container(m, 'a', "(iiay)");
	if (r == 0)
		return sd_bus_message_skip(m, NULL) >= 0;
	if (r < 0)
		return false;
	int best_score = INT_MAX;
	while ((r = sd_bus_message_enter_container(m, 'r', "iiay")) > 0) {
		int32_t w = 0, h = 0;
		if (sd_bus_message_read(m, "ii", &w, &h) < 0) {
			(void)sd_bus_message_exit_container(m);
			return false;
		}
		const void *data = NULL;
		size_t n = 0;
		/* read_array() consumes the "ay" field itself; entering an extra
		 * array container first makes sd-bus fail with -ENXIO. */
		int rr = sd_bus_message_read_array(m, 'y', &data, &n);
		int re = sd_bus_message_exit_container(m);
		if (rr < 0 || re < 0)
			return false;
		if (w < 1 || h < 1 || w > TRAY_ICON_PIXMAP_MAX || h > TRAY_ICON_PIXMAP_MAX)
			continue;
		uint64_t expected = (uint64_t)(uint32_t)w * (uint64_t)(uint32_t)h * 4u;
		if (!data || (uint64_t)n != expected)
			continue;
		int mdim = w > h ? w : h;
		int score = abs(mdim - 32) * 1024 + abs(w - h) * 16;
		if (score >= best_score)
			continue;
		unsigned char *copy = malloc(n);
		if (!copy)
			continue;
		memcpy(copy, data, n);
		free(p->pixmap);
		p->pixmap = copy;
		p->pixmap_w = w;
		p->pixmap_h = h;
		best_score = score;
	}
	if (r < 0)
		return false;
	return sd_bus_message_exit_container(m) >= 0;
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
	if (name && strcmp(name, "IconPixmap") == 0 && type == 'a' &&
			contents && strcmp(contents, "(iiay)") == 0)
		return tray_parse_icon_pixmap(m, p);
	/* All other properties are skipped; unknown data is never stored. */
	return sd_bus_message_skip(m, NULL) >= 0;
}

static bool tray_parse_props(sd_bus_message *m, struct tray_item_parsed *p) {
	memset(p, 0, sizeof(*p));
	int r = sd_bus_message_enter_container(m, 'a', "{sv}");
	if (r <= 0)
		return false;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		const char *name = NULL;
		if (sd_bus_message_read(m, "s", &name) < 0)
			goto fail;
		if (sd_bus_message_enter_container(m, 'v', NULL) <= 0)
			goto fail;
		bool ok = tray_parse_prop_variant(m, name, p);
		int rv = sd_bus_message_exit_container(m);
		int re = sd_bus_message_exit_container(m);
		if (!ok || rv < 0 || re < 0)
			goto fail;
	}
	if (r < 0)
		goto fail;
	if (sd_bus_message_exit_container(m) < 0)
		goto fail;
	return true;
fail:
	tray_parsed_clear(p);
	return false;
}

static void tray_apply_props(struct tray_state *st, struct tray_item *it,
		const struct tray_item_parsed *p) {
	if (p->title[0])
		tray_copy_text(it->title, sizeof(it->title), p->title);
	else if (p->item_id[0])
		tray_copy_text(it->title, sizeof(it->title), p->item_id);
	else
		tray_copy_text(it->title, sizeof(it->title), it->service);
	tray_copy_text(it->item_id, sizeof(it->item_id), p->item_id);
	tray_copy_text(it->icon_name, sizeof(it->icon_name), p->icon_name);
	tray_copy_text(it->icon_theme_path, sizeof(it->icon_theme_path), p->icon_theme_path);
	const char *new_menu = p->has_menu ? p->menu_path : "";
	bool menu_changed = it->has_menu != p->has_menu ||
		strcmp(it->menu_path, new_menu) != 0;
	tray_copy_text(it->menu_path, sizeof(it->menu_path), new_menu);
	it->has_menu = p->has_menu;
	it->active = p->active;
	it->needs_attention = p->needs_attention;
	it->item_is_menu = p->item_is_menu;
	tray_apply_icon(it, p);
	if (menu_changed) {
		if (st->popup_pending && st->popup_token == it->token)
			st->popup_pending = false;
		tray_menu_cache_clear(st);
		if (st->server)
			wm_menu_tray_removed(st->server, it->service);
	}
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
	tray_apply_props(st, it, &p);
	tray_parsed_clear(&p);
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
			tray_item_clear_pixmap(it);
			tray_copy_text(it->path, sizeof(it->path), path);
			tray_copy_text(it->title, sizeof(it->title), it->service);
			it->item_id[0] = it->icon_name[0] = it->icon_file[0] = 0;
			it->icon_theme_path[0] = it->menu_path[0] = it->owner[0] = 0;
			it->has_menu = it->item_is_menu = false;
			it->active = it->needs_attention = false;
			if (st->menu.valid && strcmp(st->menu.service, it->service) == 0)
				tray_menu_cache_clear(st);
			if (st->popup_pending && st->popup_token == it->token)
				st->popup_pending = false;
			if (st->server)
				wm_menu_tray_removed(st->server, it->service);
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

static void tray_menu_cache_clear(struct tray_state *st) {
	if (!st)
		return;
	memset(&st->menu, 0, sizeof(st->menu));
	st->menu.root_first = -1;
	st->menu.root_last = -1;
}

static bool tray_menu_id_exists(const struct tray_menu_cache *cache, int32_t id) {
	for (int i = 0; i < cache->count; i++)
		if (cache->nodes[i].id == id)
			return true;
	return false;
}

static bool tray_menu_parse_props(sd_bus_message *m, struct tray_menu_node *node,
		bool *visible) {
	*visible = true;
	int r = sd_bus_message_enter_container(m, 'a', "{sv}");
	if (r <= 0)
		return false;
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		const char *name = NULL;
		if (sd_bus_message_read(m, "s", &name) < 0)
			return false;
		if (sd_bus_message_enter_container(m, 'v', NULL) <= 0)
			return false;
		char type = 0;
		const char *contents = NULL;
		if (sd_bus_message_peek_type(m, &type, &contents) < 0)
			return false;
		bool ok = true, handled = true;
		if (name && strcmp(name, "label") == 0 && type == 's') {
			const char *v = NULL;
			if (sd_bus_message_read_basic(m, 's', &v) < 0)
				ok = false;
			else
				tray_copy_text(node->label, sizeof(node->label), v);
		} else if (name && strcmp(name, "enabled") == 0 && type == 'b') {
			int b = 1;
			if (sd_bus_message_read_basic(m, 'b', &b) < 0)
				ok = false;
			else
				node->enabled = b != 0;
		} else if (name && strcmp(name, "visible") == 0 && type == 'b') {
			int b = 1;
			if (sd_bus_message_read_basic(m, 'b', &b) < 0)
				ok = false;
			else
				*visible = b != 0;
		} else if (name && strcmp(name, "type") == 0 && type == 's') {
			const char *v = NULL;
			if (sd_bus_message_read_basic(m, 's', &v) < 0)
				ok = false;
			else
				node->sep = v && strcmp(v, "separator") == 0;
		} else if (name && strcmp(name, "children-display") == 0 && type == 's') {
			const char *v = NULL;
			if (sd_bus_message_read_basic(m, 's', &v) < 0)
				ok = false;
			else
				node->submenu = v && strcmp(v, "submenu") == 0;
		} else if (name && strcmp(name, "toggle-type") == 0 && type == 's') {
			const char *v = NULL;
			if (sd_bus_message_read_basic(m, 's', &v) < 0)
				ok = false;
			else
				node->toggle = v && *v;
		} else if (name && strcmp(name, "toggle-state") == 0 && type == 'i') {
			int32_t v = 0;
			if (sd_bus_message_read_basic(m, 'i', &v) < 0)
				ok = false;
			else
				node->checked = v == 1;
		} else {
			handled = false;
		}
		if (ok && !handled)
			ok = sd_bus_message_skip(m, NULL) >= 0;
		if (!ok || sd_bus_message_exit_container(m) < 0 ||
				sd_bus_message_exit_container(m) < 0)
			return false;
	}
	if (r < 0)
		return false;
	return sd_bus_message_exit_container(m) >= 0;
}

static bool tray_menu_parse_item(sd_bus_message *m, struct tray_menu_cache *cache,
		int parent_idx, int depth, bool is_root) {
	if (depth > TRAY_MENU_MAX_DEPTH)
		return sd_bus_message_skip(m, NULL) >= 0;
	int r = sd_bus_message_enter_container(m, 'r', "ia{sv}av");
	if (r <= 0)
		return false;
	int32_t id = 0;
	if (sd_bus_message_read(m, "i", &id) < 0)
		return false;
	struct tray_menu_node tmp;
	memset(&tmp, 0, sizeof(tmp));
	tmp.id = id;
	tmp.enabled = true;
	tmp.first_child = tmp.last_child = tmp.next_sibling = -1;
	bool visible = true;
	if (!tray_menu_parse_props(m, &tmp, &visible))
		return false;
	int idx = -2; /* -1 top level, >=0 node index, -2 dropped subtree */
	if (!is_root && visible && id > 0 && depth <= TRAY_MENU_MAX_DEPTH &&
			cache->count < TRAY_MENU_MAX_NODES && !tray_menu_id_exists(cache, id)) {
		idx = cache->count++;
		cache->nodes[idx] = tmp;
		cache->nodes[idx].first_child = -1;
		cache->nodes[idx].last_child = -1;
		cache->nodes[idx].next_sibling = -1;
		if (parent_idx >= 0) {
			struct tray_menu_node *par = &cache->nodes[parent_idx];
			if (par->last_child >= 0)
				cache->nodes[par->last_child].next_sibling = (int16_t)idx;
			else
				par->first_child = (int16_t)idx;
			par->last_child = (int16_t)idx;
		} else if (parent_idx == -1) {
			if (cache->root_last >= 0)
				cache->nodes[cache->root_last].next_sibling = (int16_t)idx;
			else
				cache->root_first = (int16_t)idx;
			cache->root_last = (int16_t)idx;
		}
	}
	int child_parent = is_root ? -1 : idx;
	if (sd_bus_message_enter_container(m, 'a', "v") <= 0)
		return false;
	/* Check at_end() rather than relying on enter_container() returning 0:
	 * some sd-bus versions yield -ENXIO when entering a variant at the end
	 * of an array. */
	while (sd_bus_message_at_end(m, 0) <= 0) {
		r = sd_bus_message_enter_container(m, 'v', NULL);
		if (r <= 0)
			return false;
		bool ok = tray_menu_parse_item(m, cache, child_parent, depth + 1, false);
		if (ok)
			ok = sd_bus_message_exit_container(m) >= 0;
		if (!ok) {
			(void)sd_bus_message_exit_container(m);
			return false;
		}
	}
	if (sd_bus_message_exit_container(m) < 0)
		return false;
	if (sd_bus_message_exit_container(m) < 0)
		return false;
	if (idx >= 0) {
		struct tray_menu_node *node = &cache->nodes[idx];
		if (node->submenu && node->first_child < 0)
			node->submenu = false;
		if (node->submenu)
			node->toggle = false;
	}
	return true;
}

static bool tray_parse_layout_reply(sd_bus_message *m, struct tray_menu_cache *cache,
		const struct tray_item *it) {
	const char *sig = sd_bus_message_get_signature(m, 1);
	if (!sig || strcmp(sig, "u(ia{sv}av)") != 0)
		return false;
	uint32_t rev = 0;
	if (sd_bus_message_read(m, "u", &rev) < 0)
		return false;
	struct tray_menu_cache tmp;
	memset(&tmp, 0, sizeof(tmp));
	tmp.root_first = -1;
	tmp.root_last = -1;
	if (!tray_menu_parse_item(m, &tmp, -1, 0, true))
		return false;
	tray_copy_text(tmp.service, sizeof(tmp.service), it->service);
	tray_copy_text(tmp.path, sizeof(tmp.path), it->menu_path);
	tmp.valid = true;
	*cache = tmp;
	if (rev != 0)
		LOG_DEBUG("tray menu revision %u for %s", rev, it->service);
	return true;
}

static void tray_popup_fallback(struct tray_state *st, uint64_t token) {
	if (!st || !st->bus)
		return;
	int idx = tray_find_token(st, token);
	if (idx >= 0)
		(void)tray_send_item_action(st, &st->items[idx], "ContextMenu");
}

static bool tray_request_menu_layout(struct tray_state *st, uint64_t token, uint64_t seq) {
	int idx = tray_find_token(st, token);
	if (idx < 0 || !st->bus)
		return false;
	struct tray_item *it = &st->items[idx];
	if (!it->has_menu || !tray_valid_object_path(it->menu_path, false))
		return false;
	struct tray_call_ctx *ctx = tray_call_alloc(st, TRAY_CALL_ABOUT, token, seq, 0);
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

static bool tray_send_get_layout(struct tray_state *st, uint64_t token, uint64_t seq) {
	int idx = tray_find_token(st, token);
	if (idx < 0 || !st->bus)
		return false;
	struct tray_item *it = &st->items[idx];
	struct tray_call_ctx *ctx = tray_call_alloc(st, TRAY_CALL_LAYOUT, token, seq, 0);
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
	uint64_t seq = ctx->seq;
	tray_call_release(ctx);
	if (!st || !st->bus)
		return 0;
	bool is_popup = seq && st->popup_pending && st->popup_token == token &&
		st->popup_seq == seq;
	if (!m || sd_bus_message_is_method_error(m, NULL)) {
		LOG_DEBUG("tray AboutToShow reply failed");
		if (is_popup) {
			st->popup_pending = false;
			tray_popup_fallback(st, token);
		}
		return 0;
	}
	if (tray_find_token(st, token) >= 0 &&
			!tray_send_get_layout(st, token, seq) && is_popup) {
		st->popup_pending = false;
		tray_popup_fallback(st, token);
	}
	return 0;
}

static int tray_layout_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_call_ctx *ctx = userdata;
	if (!ctx)
		return 0;
	struct tray_state *st = ctx->st;
	uint64_t token = ctx->token;
	uint64_t seq = ctx->seq;
	tray_call_release(ctx);
	if (!st || !st->bus)
		return 0;
	int idx = tray_find_token(st, token);
	bool is_popup = seq && st->popup_pending && st->popup_token == token &&
		st->popup_seq == seq;
	if (is_popup)
		st->popup_pending = false;
	if (!m || sd_bus_message_is_method_error(m, NULL)) {
		LOG_DEBUG("tray GetLayout reply failed");
		if (is_popup)
			tray_popup_fallback(st, token);
		return 0;
	}
	if (idx < 0)
		return 0;
	struct tray_item *it = &st->items[idx];
	if (!tray_parse_layout_reply(m, &st->menu, it)) {
		LOG_DEBUG("tray GetLayout reply is invalid for %s", it->service);
		if (is_popup)
			tray_popup_fallback(st, token);
		return 0;
	}
	LOG_DEBUG("tray menu layout ready for %s (%d items)", it->service, st->menu.count);
	if (is_popup && st->server &&
			!wm_menu_open_tray_root(st->server, it->service))
		tray_popup_fallback(st, token);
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
	for (int i = 0; i < st->nitems; i++) {
		tray_item_clear_pixmap(&st->items[i]);
		if (st->server)
			wm_menu_tray_removed(st->server, st->items[i].service);
	}
	st->nitems = 0;
	memset(st->items, 0, sizeof(st->items));
	tray_menu_cache_clear(st);
	st->popup_pending = false;
	st->popup_token = 0;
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

static int tray_names_cb(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct tray_call_ctx *ctx = userdata;
	if (!ctx)
		return 0;
	struct tray_state *st = ctx->st;
	tray_call_release(ctx);
	if (!st || !st->bus || !m)
		return 0;
	if (sd_bus_message_is_method_error(m, NULL)) {
		const sd_bus_error *e = sd_bus_message_get_error(m);
		LOG_DEBUG("tray ListNames failed: %s",
			e && e->message ? e->message : "method error");
		return 0;
	}
	int r = sd_bus_message_enter_container(m, 'a', "s");
	if (r > 0) {
		const char *name = NULL;
		int candidates = 0;
		while (sd_bus_message_read(m, "s", &name) > 0) {
			if (!name || strncmp(name, TRAY_SNI_IFACE, strlen(TRAY_SNI_IFACE)) != 0)
				continue;
			if (candidates >= TRAY_MAX_ITEMS * 2 || st->nitems >= TRAY_MAX_ITEMS)
				continue;
			if (tray_find_service(st, name) >= 0)
				continue;
			candidates++;
			(void)tray_add_item(st, name, TRAY_SNI_PATH, NULL, true);
		}
		(void)sd_bus_message_exit_container(m);
	}
	return 0;
}

/* Asynchronous so a slow or hung session bus can never stall the compositor. */
static void tray_scan_existing(struct tray_state *st) {
	if (!st || !st->bus)
		return;
	struct tray_call_ctx *ctx = tray_call_alloc(st, TRAY_CALL_NAMES, 0, 0, 0);
	if (!ctx)
		return;
	int r = 0;
	sd_bus_message *call = tray_call_new(st, "org.freedesktop.DBus",
		"/org/freedesktop/DBus", "org.freedesktop.DBus", "ListNames", &r);
	if (!call) {
		tray_call_release(ctx);
		return;
	}
	if (r >= 0)
		r = sd_bus_call_async(st->bus, NULL, call, tray_names_cb, ctx,
			TRAY_CALL_TIMEOUT_USEC);
	sd_bus_message_unref(call);
	if (r < 0) {
		tray_call_release(ctx);
		LOG_DEBUG("tray ListNames request failed: %s", strerror(-r));
		return;
	}
	tray_update_sources(st);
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
			strbuf_append(&sb, ",\"icon_file\":");
			strbuf_append_json_string(&sb, it->icon_file);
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

bool tray_menu_page(struct polaris_server *s, const char *service, int32_t parent_id,
		struct tray_menu_entry *out, int cap, int *total_out) {
	if (total_out)
		*total_out = 0;
	struct tray_state *st = tray_find(s);
	if (!st || !service || !*service || !st->menu.valid ||
			strcmp(st->menu.service, service) != 0)
		return false;
	int first = -1;
	if (parent_id == 0) {
		first = st->menu.root_first;
	} else {
		int pidx = -1;
		for (int i = 0; i < st->menu.count; i++) {
			if (st->menu.nodes[i].id == parent_id) {
				pidx = i;
				break;
			}
		}
		if (pidx < 0)
			return false;
		first = st->menu.nodes[pidx].first_child;
	}
	int total = 0, n = 0;
	for (int i = first; i >= 0 && i < st->menu.count;
			i = st->menu.nodes[i].next_sibling) {
		struct tray_menu_node *node = &st->menu.nodes[i];
		total++;
		if (!out || n >= cap)
			continue;
		struct tray_menu_entry *e = &out[n++];
		memset(e, 0, sizeof(*e));
		e->id = node->id;
		snprintf(e->label, sizeof(e->label), "%s", node->label);
		e->enabled = node->enabled;
		e->sep = node->sep;
		e->submenu = node->submenu;
		e->toggle = node->toggle;
		e->checked = node->checked;
	}
	if (total_out)
		*total_out = total;
	return true;
}

static bool tray_request_popup(struct tray_state *st, int idx) {
	if (!st || idx < 0 || idx >= st->nitems)
		return false;
	struct tray_item *it = &st->items[idx];
	if (!it->has_menu || !tray_valid_object_path(it->menu_path, false)) {
		/* No dbusmenu: right click is the item's ContextMenu action. */
		return tray_send_item_action(st, it, "ContextMenu");
	}
	uint64_t seq = ++st->popup_seq;
	if (!seq)
		seq = ++st->popup_seq;
	st->popup_token = it->token;
	st->popup_seq = seq;
	st->popup_pending = true;
	if (!tray_request_menu_layout(st, it->token, seq)) {
		st->popup_pending = false;
		return tray_send_item_action(st, it, "ContextMenu");
	}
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
	if (tray_cmd_rest(cmd, "popup", &rest)) {
		char service[TRAY_MAX_SERVICE];
		if (!tray_token(&rest, service, sizeof(service)) || !tray_rest_empty(rest))
			return false;
		if (!tray_valid_bus_name(service))
			return false;
		int idx = tray_find_service(st, service);
		if (idx < 0)
			return false;
		return tray_request_popup(st, idx);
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
			return tray_request_menu_layout(st, it->token, 0);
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
