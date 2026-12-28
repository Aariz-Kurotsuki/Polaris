#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"
#include "desktop.h"
#include "icons.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>

#define BAR_MAX_WINDOWS 128
#define BAR_MAX_PINS 40
#define BAR_ID_LEN 256
#define BAR_TITLE_LEN 512
#define BAR_IPC_BUF 32768
#define BAR_MAX_HITS 320

struct bar_window {
	int id;
	int ws;
	char app_id[128];
	char title[BAR_TITLE_LEN];
	bool tiled;
	bool minimized;
	bool maximized;
	bool fullscreen;
	bool active;
};

struct bar_hit {
	double x, y, w, h;
	int type;
	int index;
};

enum {
	HIT_NONE = 0,
	HIT_START,
	HIT_APP,
	HIT_CLOCK,
	HIT_TRAY,
	HIT_NOTIF,
	HIT_SHOWDESK,
};

struct bar_item {
	int kind;          /* 0 = pinned app, 1 = running window that is not pinned */
	int index;         /* pin index or window index */
	double x, y, w, h;
	char label[192];   /* tooltip text */
	char badge[8];     /* letter(s) drawn in the icon tile */
	char icon[160];    /* freedesktop icon name or path; empty = badge only */
	bool running;
	bool active;
	bool minimized;
	bool other_ws;
};

struct bar_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	struct pui_glass glass;
	char *config_path;
	struct pui_icon_cache *icons;

	struct desktop_list desktops;
	char desktop_sig[2048];
	bool desktops_loaded;

	struct bar_window windows[BAR_MAX_WINDOWS];
	int nwindows;
	struct bar_window pend_windows[BAR_MAX_WINDOWS];
	int npend_windows;

	char pins[BAR_MAX_PINS][BAR_ID_LEN];
	int npins;
	char pend_pins[BAR_MAX_PINS][BAR_ID_LEN];
	int npend_pins;

	int ws;
	bool tiling;
	int active_id;
	bool have_snapshot;
	int pend_ws;
	bool pend_tiling;
	int pend_active;
	int notif_count;
	int pend_notif_count;
	char notif_title[128];
	char pend_notif_title[128];

	int ipc_fd;
	char ipc_buf[BAR_IPC_BUF];
	size_t ipc_len;
	int64_t ipc_retry_at;

	char vol[64];
	char net[64];
	char bat[64];
	int64_t next_status_at;
	char clock_str[16];

	struct bar_hit hits[BAR_MAX_HITS];
	int nhits;
	struct bar_item items[BAR_MAX_PINS + BAR_MAX_WINDOWS];
	int nitems;

	/* Pin button slots from the last painted frame (for drag reordering). */
	double pin_slot_x[BAR_MAX_PINS];
	double pin_slot_w[BAR_MAX_PINS];
	int npin_slots;

	/* Hover tooltip and drag-to-reorder state. */
	int hover_type;
	int hover_index;
	int drag_pin;
	bool drag_active;
	double drag_start_x;
	double drag_x;

	time_t config_mtime;
	int64_t next_config_check;
};

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* ------------------------------------------------------------------ ipc helpers */

static bool bar_ipc_cmd(const char *line) {
	if (!line || !*line)
		return false;
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	bool ok = ipc_send_line(fd, "%s", line);
	close(fd);
	return ok;
}

static bool bar_ipc_cmd_fmt(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static bool bar_ipc_cmd_fmt(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	char *body = xvasprintf(fmt, ap);
	va_end(ap);
	if (!body)
		return false;
	bool ok = bar_ipc_cmd(body);
	free(body);
	return ok;
}

static void ipc_sub_drop(struct bar_state *st) {
	if (!st)
		return;
	if (st->ipc_fd >= 0)
		close(st->ipc_fd);
	st->ipc_fd = -1;
	st->ipc_len = 0;
	if (st->app)
		pui_app_set_extra_fd(st->app, -1, NULL, NULL);
	st->ipc_retry_at = now_ms() + 1000;
}

/* ------------------------------------------------------------------ snapshot */

static bool flag_in(const char *flags, const char *name) {
	if (!flags || !name)
		return false;
	size_t n = strlen(name);
	const char *p = flags;
	while (*p) {
		const char *comma = strchr(p, ',');
		size_t len = comma ? (size_t)(comma - p) : strlen(p);
		if (len == n && strncmp(p, name, n) == 0)
			return true;
		if (!comma)
			break;
		p = comma + 1;
	}
	return false;
}

static void strip_desktop_ext(const char *id, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!id)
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

static bool app_matches_desktop(const char *desktop_id, const char *app_id) {
	if (!desktop_id || !app_id || !*app_id)
		return false;
	char base[128];
	strip_desktop_ext(desktop_id, base, sizeof(base));
	if (!base[0])
		return false;
	if (strcasecmp(base, app_id) == 0)
		return true;
	const char *dot = strrchr(app_id, '.');
	if (dot && dot[1] && strcasecmp(base, dot + 1) == 0)
		return true;
	char appbase[128];
	strip_desktop_ext(app_id, appbase, sizeof(appbase));
	return strcasecmp(base, appbase) == 0;
}

static void pin_label(struct bar_state *st, const char *id, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!id)
		return;
	struct desktop_entry *e = desktop_list_find(&st->desktops, id);
	if (e && e->name && *e->name) {
		snprintf(out, cap, "%s", e->name);
		return;
	}
	strip_desktop_ext(id, out, cap);
}

static void desktops_reload(struct bar_state *st) {
	desktop_list_free(&st->desktops);
	memset(&st->desktops, 0, sizeof(st->desktops));
	desktop_list_load(&st->desktops);
	st->desktops_loaded = true;
}

static void desktops_check(struct bar_state *st) {
	struct strbuf sb;
	strbuf_init(&sb);
	for (int i = 0; i < st->npins; i++) {
		strbuf_append(&sb, st->pins[i]);
		strbuf_append_ch(&sb, '\n');
	}
	const char *sig = sb.data ? sb.data : "";
	bool changed = !st->desktops_loaded || strcmp(sig, st->desktop_sig) != 0;
	if (changed) {
		snprintf(st->desktop_sig, sizeof(st->desktop_sig), "%s", sig);
		desktops_reload(st);
	}
	strbuf_free(&sb);
}

static void snapshot_commit(struct bar_state *st) {
	memcpy(st->windows, st->pend_windows, sizeof(st->windows));
	st->nwindows = st->npend_windows;
	memcpy(st->pins, st->pend_pins, sizeof(st->pins));
	st->npins = st->npend_pins;
	st->ws = st->pend_ws;
	st->tiling = st->pend_tiling;
	st->active_id = st->pend_active;
	st->notif_count = st->pend_notif_count;
	snprintf(st->notif_title, sizeof(st->notif_title), "%s", st->pend_notif_title);
	st->have_snapshot = true;
	desktops_check(st);
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void snapshot_line(struct bar_state *st, char *line) {
	if (!line || !*line)
		return;
	char *orig = xstrdup(line);
	char *argv[8];
	int argc = ipc_split(line, argv, 8);
	if (argc == 0) {
		free(orig);
		return;
	}
	if (strcmp(argv[0], "ok") == 0 || strcmp(argv[0], "err") == 0) {
		/* Request replies are not part of the snapshot. */
	} else if (strcmp(argv[0], "pinned") == 0) {
		st->npend_pins = 0;
		st->npend_windows = 0;
		st->pend_active = -1;
		st->pend_ws = st->ws;
		st->pend_tiling = st->tiling;
		st->pend_notif_count = 0;
		st->pend_notif_title[0] = 0;
		for (int i = 1; i < argc && st->npend_pins < BAR_MAX_PINS; i++) {
			if (!argv[i][0] || strlen(argv[i]) >= BAR_ID_LEN)
				continue;
			snprintf(st->pend_pins[st->npend_pins++], BAR_ID_LEN, "%s", argv[i]);
		}
	} else if (strcmp(argv[0], "workspace") == 0 && argc >= 3) {
		st->pend_ws = atoi(argv[1]) - 1;
		if (st->pend_ws < 0)
			st->pend_ws = 0;
		st->pend_tiling = atoi(argv[2]) != 0;
	} else if (strcmp(argv[0], "window") == 0 && argc >= 5) {
		if (st->npend_windows >= BAR_MAX_WINDOWS)
			goto out;
		struct bar_window *w = &st->pend_windows[st->npend_windows];
		memset(w, 0, sizeof(*w));
		w->id = atoi(argv[1]);
		w->ws = atoi(argv[2]) - 1;
		if (w->ws < 0)
			w->ws = 0;
		const char *flags = argv[3];
		w->tiled = flag_in(flags, "tiled");
		w->minimized = flag_in(flags, "minimized");
		w->maximized = flag_in(flags, "maximized");
		w->fullscreen = flag_in(flags, "fullscreen");
		w->active = flag_in(flags, "active");
		snprintf(w->app_id, sizeof(w->app_id), "%s", argv[4]);
		const char *title = ipc_tail(orig, 5);
		sanitize_line_field(w->title, sizeof(w->title), title ? title : "");
		st->npend_windows++;
	} else if (strcmp(argv[0], "active") == 0 && argc >= 2) {
		st->pend_active = atoi(argv[1]);
	} else if (strcmp(argv[0], "notif") == 0 && argc >= 2) {
		st->pend_notif_count = atoi(argv[1]);
		if (st->pend_notif_count < 0)
			st->pend_notif_count = 0;
		const char *title = ipc_tail(orig, 2);
		sanitize_line_field(st->pend_notif_title, sizeof(st->pend_notif_title), title ? title : "");

	} else if (strcmp(argv[0], "end") == 0) {
		snapshot_commit(st);
	}
out:
	free(orig);
}

static void ipc_extra_cb(void *user) {
	struct bar_state *st = user;
	if (!st || st->ipc_fd < 0)
		return;
	for (;;) {
		if (st->ipc_len >= sizeof(st->ipc_buf) - 1) {
			ipc_sub_drop(st);
			return;
		}
		ssize_t n = read(st->ipc_fd, st->ipc_buf + st->ipc_len,
			sizeof(st->ipc_buf) - 1 - st->ipc_len);
		if (n > 0) {
			st->ipc_len += (size_t)n;
			st->ipc_buf[st->ipc_len] = 0;
			break;
		}
		if (n == 0) {
			ipc_sub_drop(st);
			return;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			break;
		ipc_sub_drop(st);
		return;
	}
	size_t consumed = 0;
	for (;;) {
		char *nl = memchr(st->ipc_buf + consumed, '\n', st->ipc_len - consumed);
		if (!nl)
			break;
		size_t linelen = (size_t)(nl - (st->ipc_buf + consumed));
		if (linelen >= 4096) {
			/* Oversized line: drop the connection and resubscribe. */
			ipc_sub_drop(st);
			return;
		}
		char line[4096];
		memcpy(line, st->ipc_buf + consumed, linelen);
		line[linelen] = 0;
		if (linelen > 0 && line[linelen - 1] == '\r')
			line[linelen - 1] = 0;
		snapshot_line(st, line);
		consumed += linelen + 1;
	}
	if (consumed > 0) {
		memmove(st->ipc_buf, st->ipc_buf + consumed, st->ipc_len - consumed);
		st->ipc_len -= consumed;
	}
	if (st->ipc_len > 8192) {
		/* No newline for far too long; treat as a broken peer. */
		ipc_sub_drop(st);
	}
}

static void ipc_sub_connect(struct bar_state *st) {
	int fd = ipc_connect();
	if (fd < 0)
		return;
	if (!ipc_send_line(fd, "subscribe")) {
		close(fd);
		return;
	}
	if (!set_nonblock(fd)) {
		close(fd);
		return;
	}
	st->ipc_fd = fd;
	st->ipc_len = 0;
	if (st->app)
		pui_app_set_extra_fd(st->app, fd, ipc_extra_cb, st);
}

/* ------------------------------------------------------------------ config / status */

static void reload_config(struct bar_state *st) {
	pconfig_defaults(&st->config);
	if (st->config_path)
		pconfig_load(&st->config, st->config_path);
	ptheme_load_config(&st->theme, &st->config);
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void status_volume(struct bar_state *st) {
	char out[256];
	st->vol[0] = 0;
	char *argv_wp[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
	if (pui_run_capture(argv_wp, out, sizeof(out), 300)) {
		char *vp = strstr(out, "Volume:");
		if (!vp)
			return;
		double v = atof(vp + 7);
		if (v < 0)
			v = 0;
		if (v > 2)
			v = 2;
		if (strstr(out, "MUTED"))
			snprintf(st->vol, sizeof(st->vol), "vol muted");
		else
			snprintf(st->vol, sizeof(st->vol), "vol %d%%", (int)lround(v * 100.0));
		return;
	}
	char *argv_pa[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
	if (pui_run_capture(argv_pa, out, sizeof(out), 300)) {
		char *pct = strchr(out, '%');
		if (!pct)
			return;
		char *d = pct;
		while (d > out && isdigit((unsigned char)d[-1]))
			d--;
		int pctv = atoi(d);
		if (pctv < 0)
			pctv = 0;
		if (pctv > 200)
			pctv = 200;
		bool muted = false;
		char out2[128];
		char *argv_mute[] = { "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL };
		if (pui_run_capture(argv_mute, out2, sizeof(out2), 300))
			muted = strstr(out2, "yes") != NULL;
		if (muted)
			snprintf(st->vol, sizeof(st->vol), "vol muted");
		else
			snprintf(st->vol, sizeof(st->vol), "vol %d%%", pctv);
	}
}

static bool read_trim_sys(const char *path, char *out, size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	char *data = read_file(path, 4096, NULL);
	if (!data)
		return false;
	char *t = trim_inplace(data);
	snprintf(out, cap, "%s", t);
	free(data);
	return true;
}

static int wireless_quality(const char *ifname) {
	char *data = read_file("/proc/net/wireless", 8192, NULL);
	if (!data)
		return -1;
	int result = -1;
	size_t nlen = strlen(ifname);
	char *p = data;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		if (strncmp(p, ifname, nlen) == 0 && p[nlen] == ':') {
			unsigned int status = 0;
			float q = -1;
			if (sscanf(p + nlen + 1, "%x %f", &status, &q) == 2 && q >= 0) {
				if (q > 100)
					q = 100;
				result = (int)lround(q);
			} else {
				result = 0;
			}
			break;
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	return result;
}

/* Sysfs root, overridable with POLARIS_SYSFS for testing missing sources. */
static const char *sysfs_root(void) {
	const char *r = getenv("POLARIS_SYSFS");
	return (r && *r) ? r : "/sys";
}

static void status_network(struct bar_state *st) {
	st->net[0] = 0;
	const char *root = sysfs_root();
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/net", root);
	DIR *dir = opendir(dirpath);
	if (!dir)
		return;
	bool any = false;
	bool have_wifi = false, have_eth = false;
	int wifi_q = -1;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (de->d_name[0] == '.' || strcmp(de->d_name, "lo") == 0)
			continue;
		any = true;
		char path[1024];
		snprintf(path, sizeof(path), "%s/class/net/%s/operstate", root, de->d_name);
		char state[32] = "";
		read_trim_sys(path, state, sizeof(state));
		if (strcmp(state, "up") != 0 && strcmp(state, "unknown") != 0)
			continue;
		snprintf(path, sizeof(path), "%s/class/net/%s/wireless", root, de->d_name);
		bool wireless = access(path, F_OK) == 0;
		if (wireless || strncmp(de->d_name, "wl", 2) == 0) {
			if (!have_wifi) {
				have_wifi = true;
				wifi_q = wireless ? wireless_quality(de->d_name) : -1;
			}
		} else {
			have_eth = true;
		}
	}
	closedir(dir);
	if (!any)
		return;
	if (have_wifi) {
		if (wifi_q >= 0)
			snprintf(st->net, sizeof(st->net), "wifi %d%%", wifi_q);
		else
			snprintf(st->net, sizeof(st->net), "wifi");
	} else if (have_eth) {
		snprintf(st->net, sizeof(st->net), "eth");
	} else {
		snprintf(st->net, sizeof(st->net), "net down");
	}
}

static void status_battery(struct bar_state *st) {
	st->bat[0] = 0;
	const char *root = sysfs_root();
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/power_supply", root);
	DIR *dir = opendir(dirpath);
	if (!dir)
		return;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (de->d_name[0] == '.')
			continue;
		char path[1024];
		snprintf(path, sizeof(path), "%s/class/power_supply/%s/type", root, de->d_name);
		char type[32] = "";
		if (!read_trim_sys(path, type, sizeof(type)) || strcmp(type, "Battery") != 0)
			continue;
		snprintf(path, sizeof(path), "%s/class/power_supply/%s/capacity", root, de->d_name);
		char cap[32] = "";
		if (!read_trim_sys(path, cap, sizeof(cap)))
			continue;
		char *end = NULL;
		long pct = strtol(cap, &end, 10);
		if (!end || end == cap || pct < 0 || pct > 100)
			continue;
		snprintf(path, sizeof(path), "%s/class/power_supply/%s/status", root, de->d_name);
		char status[32] = "";
		read_trim_sys(path, status, sizeof(status));
		if (strcmp(status, "Charging") == 0)
			snprintf(st->bat, sizeof(st->bat), "bat %ld%%+", pct);
		else
			snprintf(st->bat, sizeof(st->bat), "bat %ld%%", pct);
		break;
	}
	closedir(dir);
}

static void status_refresh(struct bar_state *st) {
	char old_vol[64], old_net[64], old_bat[64];
	snprintf(old_vol, sizeof(old_vol), "%s", st->vol);
	snprintf(old_net, sizeof(old_net), "%s", st->net);
	snprintf(old_bat, sizeof(old_bat), "%s", st->bat);
	status_volume(st);
	status_network(st);
	status_battery(st);
	if (strcmp(old_vol, st->vol) != 0 || strcmp(old_net, st->net) != 0 ||
		strcmp(old_bat, st->bat) != 0) {
		if (st->app)
			pui_app_request_redraw(st->app);
	}
}

static void clock_update(struct bar_state *st) {
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	char buf[16];
	strftime(buf, sizeof(buf), "%H:%M", &tmv);
	if (strcmp(buf, st->clock_str) != 0) {
		snprintf(st->clock_str, sizeof(st->clock_str), "%s", buf);
		if (st->app)
			pui_app_request_redraw(st->app);
	}
}

/* ------------------------------------------------------------------ drawing */

static double ui_scale_of(const struct bar_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static bool bar_is_top(const struct bar_state *st) {
	return strcmp(st->config.bar_position, "top") == 0;
}

static int bar_tip_px(const struct bar_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.5)
		sc = 0.5;
	if (sc > 2.0)
		sc = 2.0;
	int t = (int)lround(28.0 * sc);
	if (t < 12)
		t = 12;
	return t;
}

static void add_hit(struct bar_state *st, double x, double y, double w, double h,
		int type, int index) {
	if (st->nhits >= BAR_MAX_HITS)
		return;
	struct bar_hit *hit = &st->hits[st->nhits++];
	hit->x = x;
	hit->y = y;
	hit->w = w;
	hit->h = h;
	hit->type = type;
	hit->index = index;
}

static int hit_at(struct bar_state *st, double x, double y) {
	for (int i = st->nhits - 1; i >= 0; i--) {
		struct bar_hit *h = &st->hits[i];
		if (x >= h->x && x < h->x + h->w && y >= h->y && y < h->y + h->h)
			return i;
	}
	return -1;
}

static const struct bar_hit *find_hit(const struct bar_state *st, int type, int index) {
	for (int i = 0; i < st->nhits; i++) {
		const struct bar_hit *h = &st->hits[i];
		if (h->type == type && (type != HIT_APP || h->index == index))
			return h;
	}
	return NULL;
}

static void first_badge_char(const char *s, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!s)
		return;
	for (const char *p = s; *p; p++) {
		unsigned char c = (unsigned char)*p;
		if (isalnum(c)) {
			out[0] = (char)toupper(c);
			out[1] = 0;
			return;
		}
	}
	if (cap > 1) {
		out[0] = '?';
		out[1] = 0;
	}
}

/* Bounded copies that never trigger -Wrestrict when source and destination are
 * both members of the same bar_state object. */
static void copy_label(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	if (!src)
		src = "";
	size_t n = strlen(src);
	if (n >= cap)
		n = cap - 1;
	if (n)
		memmove(dst, src, n);
	dst[n] = 0;
}

static void join_label(char *dst, size_t cap, const char *a, const char *sep, const char *b) {
	if (!dst || cap == 0)
		return;
	size_t used = 0;
	for (int part = 0; part < 3; part++) {
		const char *s = part == 0 ? a : part == 1 ? sep : b;
		if (!s)
			continue;
		size_t n = strlen(s);
		if (used + n >= cap)
			n = cap - 1 - used;
		if (n) {
			memmove(dst + used, s, n);
			used += n;
		}
	}
	dst[used] = 0;
}

/* Picks the icon name for an item: the desktop entry's Icon= when there is one,
 * otherwise the desktop file's own name (many icon themes ship app icons named
 * after the .desktop file), and finally the client's app_id. */
static void item_icon_name(struct bar_state *st, const char *desktop_id,
		const char *app_id, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	const char *did = (desktop_id && *desktop_id) ? desktop_id : NULL;
	if (!did && app_id && *app_id) {
		for (int i = 0; i < st->desktops.count; i++) {
			struct desktop_entry *e = &st->desktops.items[i];
			if (e->id && app_matches_desktop(e->id, app_id)) {
				did = e->id;
				break;
			}
		}
	}
	if (did) {
		struct desktop_entry *e = desktop_list_find(&st->desktops, did);
		if (e && e->icon && *e->icon) {
			copy_label(out, cap, e->icon);
			return;
		}
		strip_desktop_ext(did, out, cap);
		if (out[0])
			return;
	}
	if (app_id && *app_id)
		copy_label(out, cap, app_id);
}

/* Collects pinned apps (in pin order) followed by unpinned windows on the current
 * workspace. Fills tooltip labels, badge letters, icon names and running/active state. */
static void collect_items(struct bar_state *st) {
	int max = BAR_MAX_PINS + BAR_MAX_WINDOWS;
	st->nitems = 0;
	for (int i = 0; i < st->npins && st->nitems < max; i++) {
		struct bar_item *it = &st->items[st->nitems];
		memset(it, 0, sizeof(*it));
		it->kind = 0;
		it->index = i;
		char name[128];
		pin_label(st, st->pins[i], name, sizeof(name));
		copy_label(it->label, sizeof(it->label), name);
		first_badge_char(name, it->badge, sizeof(it->badge));
		item_icon_name(st, st->pins[i], NULL, it->icon, sizeof(it->icon));
		bool any = false, any_unmin = false, active = false;
		char active_title[BAR_TITLE_LEN];
		active_title[0] = 0;
		for (int wi = 0; wi < st->nwindows; wi++) {
			struct bar_window *w = &st->windows[wi];
			if (!app_matches_desktop(st->pins[i], w->app_id))
				continue;
			any = true;
			if (!w->minimized)
				any_unmin = true;
			if (w->active) {
				active = true;
				copy_label(active_title, sizeof(active_title), w->title);
			}
		}
		it->running = any;
		it->active = active;
		it->minimized = any && !any_unmin;
		if (active && active_title[0])
			join_label(it->label, sizeof(it->label), name, " \xe2\x80\x94 ", active_title);
		st->nitems++;
	}
	for (int wi = 0; wi < st->nwindows && st->nitems < max; wi++) {
		struct bar_window *w = &st->windows[wi];
		if (w->ws != st->ws)
			continue;
		bool pinned = false;
		for (int pi = 0; pi < st->npins; pi++) {
			if (app_matches_desktop(st->pins[pi], w->app_id)) {
				pinned = true;
				break;
			}
		}
		if (pinned)
			continue;
		struct bar_item *it = &st->items[st->nitems];
		memset(it, 0, sizeof(*it));
		it->kind = 1;
		it->index = wi;
		it->running = true;
		it->active = w->active;
		it->minimized = w->minimized;
		if (w->title[0])
			copy_label(it->label, sizeof(it->label), w->title);
		else if (w->app_id[0])
			copy_label(it->label, sizeof(it->label), w->app_id);
		else
			copy_label(it->label, sizeof(it->label), "(untitled)");
		first_badge_char(w->app_id[0] ? w->app_id : it->label, it->badge, sizeof(it->badge));
		item_icon_name(st, NULL, w->app_id, it->icon, sizeof(it->icon));
		st->nitems++;
	}
}

static void draw_bar(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	struct bar_state *st = user;
	st->nhits = 0;
	st->npin_slots = 0;
	if (width <= 0 || height <= 0)
		return;
	double sc = ui_scale_of(st);
	const char *font = st->config.font[0] ? st->config.font : "Sans 10";
	int tip = bar_tip_px(st);
	int bar_h = height - tip;
	if (bar_h < 8) {
		bar_h = height;
		tip = 0;
	}
	bool top = bar_is_top(st);
	double y0 = top ? 0.0 : (double)tip;
	double strip_top = y0;
	double strip_bot = y0 + bar_h;
	double cy = strip_top + bar_h / 2.0;
	double pad = 8.0 * sc;
	double gap = 4.0 * sc;

	/* Taskbar strip: blurred-wallpaper glass tinted with the theme background,
	 * plus a hairline on the edge facing the windows. */
	pui_glass_sync(&st->glass, "polaris-bar", false);
	bool glass_on = st->config.glass && st->glass.have_rect;
	cairo_save(cr);
	cairo_rectangle(cr, 0, strip_top, width, bar_h);
	cairo_clip(cr);
	if (glass_on)
		pglass_fill(&st->glass.g, cr, st->glass.x, st->glass.y, 1.0,
			st->theme.bg, 0.68, true);
	else {
		pui_rgba(cr, st->theme.bg);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	double border = 1.0 * sc;
	pui_rgba(cr, st->theme.border);
	if (top)
		cairo_rectangle(cr, 0, strip_bot - border, width, border);
	else
		cairo_rectangle(cr, 0, strip_top, width, border);
	cairo_fill(cr);

	double right_edge = width - pad;

	/* Show desktop: a slim strip at the far right. */
	double sd_w = fmax(10.0 * sc, 8.0);
	double sd_x = width - sd_w;
	bool hov_sd = st->hover_type == HIT_SHOWDESK;
	if (hov_sd) {
		double ph = bar_h - 8.0 * sc;
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, sd_x + 1.0 * sc, cy - ph / 2.0, sd_w - 2.0 * sc, ph, ph * 0.5);
		cairo_fill(cr);
	}
	pui_rgba(cr, hov_sd ? st->theme.accent : st->theme.border);
	double hw = 2.5 * sc, hh = fmin(15.0 * sc, bar_h * 0.44);
	pui_rrect(cr, sd_x + (sd_w - hw) / 2.0, cy - hh / 2.0, hw, hh, hw / 2.0);
	cairo_fill(cr);
	add_hit(st, sd_x, strip_top, sd_w, bar_h, HIT_SHOWDESK, 0);
	right_edge = sd_x - pad;

	/* Clock (opens the calendar panel). */
	const char *clock_txt = st->clock_str[0] ? st->clock_str : "--:--";
	double ctw = pui_text_width(cr, font, sc, clock_txt);
	double clock_w = ctw + 18.0 * sc;
	if (clock_w < 46.0 * sc)
		clock_w = 46.0 * sc;
	double clock_x = right_edge - clock_w;
	if (clock_x > width * 0.35) {
		if (st->hover_type == HIT_CLOCK) {
			double ch = bar_h - 8.0 * sc;
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, clock_x, cy - ch / 2.0, clock_w, ch, ch * 0.5);
			cairo_fill(cr);
		}
		pui_draw_text(cr, font, sc, clock_txt, clock_x, strip_top, clock_w, bar_h,
			st->hover_type == HIT_CLOCK ? st->theme.fg : st->theme.fg, 2, false);
		add_hit(st, clock_x, strip_top, clock_w, bar_h, HIT_CLOCK, 0);
		right_edge = clock_x - gap * 0.5;
	}

	/* Tray status items left of the clock (open quick settings). */
	const char *tray_items[3];
	int ntray = 0;
	if (st->bat[0])
		tray_items[ntray++] = st->bat;
	if (st->net[0])
		tray_items[ntray++] = st->net;
	if (st->vol[0])
		tray_items[ntray++] = st->vol;
	for (int i = 0; i < ntray; i++) {
		double tw = pui_text_width(cr, font, sc, tray_items[i]);
		if (tw <= 0)
			continue;
		double iw = tw + 16.0 * sc;
		double ix = right_edge - iw;
		if (ix < width * 0.38)
			break;
		bool hov = st->hover_type == HIT_TRAY && st->hover_index == i;
		if (hov) {
			double th2 = bar_h - 8.0 * sc;
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, ix, cy - th2 / 2.0, iw, th2, th2 * 0.5);
			cairo_fill(cr);
		}
		pui_draw_text(cr, font, sc, tray_items[i], ix + 8.0 * sc, strip_top, tw, bar_h,
			hov ? st->theme.fg : st->theme.fg_dim, 0, false);
		add_hit(st, ix, strip_top, iw, bar_h, HIT_TRAY, i);
		right_edge = ix - 2.0 * sc;
	}

	/* Notification counter / latest title (opens quick settings). */
	if (st->notif_count > 0 && right_edge > width * 0.45) {
		char label[192];
		if (st->notif_title[0])
			snprintf(label, sizeof(label), "%d  %s", st->notif_count, st->notif_title);
		else
			snprintf(label, sizeof(label), "%d", st->notif_count);
		double maxw = 180.0 * sc;
		char shortlbl[192];
		pui_ellipsize(cr, font, sc, label, maxw - 18.0 * sc, shortlbl, sizeof(shortlbl));
		double tw = pui_text_width(cr, font, sc, shortlbl) + 18.0 * sc;
		double nx = right_edge - tw;
		if (nx > width * 0.42) {
			bool hov = st->hover_type == HIT_NOTIF;
			double nh = bar_h - 10.0 * sc;
			pui_rgba(cr, hov ? st->theme.accent : st->theme.selection);
			pui_rrect(cr, nx, cy - nh / 2.0, tw, nh, nh / 2.0);
			cairo_fill(cr);
			pui_draw_text(cr, font, sc, shortlbl, nx + 9.0 * sc, strip_top, tw - 18.0 * sc, bar_h,
				hov ? st->theme.bg : st->theme.fg, 2, false);
			add_hit(st, nx, strip_top, tw, bar_h, HIT_NOTIF, 0);
			right_edge = nx - gap;
		}
	}
	double cluster_limit = right_edge - gap * 2.0;
	if (cluster_limit < width * 0.4)
		cluster_limit = width * 0.4;

	/* Centred (or left/right) cluster: start button followed by app buttons. */
	collect_items(st);
	double btn_h = bar_h - 6.0 * sc;
	if (btn_h > 34.0 * sc)
		btn_h = 34.0 * sc;
	if (btn_h < 12.0)
		btn_h = bar_h - 2.0;
	double btn_y = cy - btn_h / 2.0;
	double start_w = btn_h + 16.0 * sc;
	double app_w = btn_h + 16.0 * sc;
	double bgap = 4.0 * sc;
	double cluster_w = start_w;
	int fit = 0;
	for (int i = 0; i < st->nitems; i++) {
		if (cluster_w + bgap + app_w > cluster_limit - pad)
			break;
		cluster_w += bgap + app_w;
		fit++;
	}
	double cluster_x;
	if (strcmp(st->config.bar_alignment, "left") == 0)
		cluster_x = pad;
	else if (strcmp(st->config.bar_alignment, "right") == 0)
		cluster_x = cluster_limit - cluster_w;
	else
		cluster_x = (width - cluster_w) / 2.0;
	if (cluster_x < pad)
		cluster_x = pad;
	if (cluster_x + cluster_w > cluster_limit)
		cluster_x = pad;

	/* Start button: a rounded pill with four soft tiles in the accent colour. */
	double pill_r = btn_h * 0.5;
	double sx = cluster_x;
	bool hov_start = st->hover_type == HIT_START;
	if (hov_start) {
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, sx, btn_y, start_w, btn_h, pill_r);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.accent);
		cairo_set_line_width(cr, 1.0 * sc);
		pui_rrect(cr, sx + 0.5 * sc, btn_y + 0.5 * sc, start_w - sc, btn_h - sc, pill_r - 0.5 * sc);
		cairo_stroke(cr);
	}
	double sq = btn_h * 0.35;
	double ig = fmax(1.5 * sc, sq * 0.22);
	double total = 2.0 * sq + ig;
	double ox = sx + (start_w - total) / 2.0;
	double oy = cy - total / 2.0;
	pui_rgba(cr, st->theme.accent);
	for (int r = 0; r < 2; r++) {
		for (int c = 0; c < 2; c++) {
			pui_rrect(cr, ox + c * (sq + ig), oy + r * (sq + ig), sq, sq, sq * 0.32);
			cairo_fill(cr);
		}
	}
	add_hit(st, sx, strip_top, start_w, bar_h, HIT_START, 0);

	double ax = sx + start_w;
	for (int i = 0; i < fit; i++) {
		struct bar_item *it = &st->items[i];
		ax += bgap;
		double bx = ax, by = btn_y, bw = app_w, bh = btn_h;
		it->x = bx;
		it->y = by;
		it->w = bw;
		it->h = bh;
		bool hov = st->hover_type == HIT_APP && st->hover_index == i;
		bool dragging = st->drag_pin >= 0 && st->drag_active && it->kind == 0 && it->index == st->drag_pin;
		if (it->kind == 0 && st->npin_slots < BAR_MAX_PINS) {
			st->pin_slot_x[st->npin_slots] = bx;
			st->pin_slot_w[st->npin_slots] = bw;
			st->npin_slots++;
		}
		if (it->active || hov) {
			pui_rgba(cr, it->active ? st->theme.selection : st->theme.bg_alt);
			pui_rrect(cr, bx, by, bw, bh, pill_r);
			cairo_fill(cr);
			if (it->active) {
				double ar, ag, ab, aa;
				ptheme_rgba(st->theme.accent, &ar, &ag, &ab, &aa);
				cairo_set_source_rgba(cr, ar, ag, ab, aa * 0.55);
				cairo_set_line_width(cr, 1.0 * sc);
				pui_rrect(cr, bx + 0.5 * sc, by + 0.5 * sc, bw - sc, bh - sc, pill_r - 0.5 * sc);
				cairo_stroke(cr);
			}
		}
		double dim = (it->minimized || it->other_ws) ? 0.55 : (dragging ? 0.4 : 1.0);
		/* Real app icon from the icon theme when one is available, cached per
		 * process; a letter badge tile is the fallback. */
		cairo_surface_t *icon = NULL;
		if (st->icons && it->icon[0]) {
			double want = fmin(bh * 0.74, bw * 0.74) * pui_app_scale(app);
			int ipx = (int)ceil(want - 0.5);
			if (ipx < 8)
				ipx = 8;
			icon = pui_icon_cache_get(st->icons, it->icon, ipx);
		}
		if (icon) {
			int iw = cairo_image_surface_get_width(icon);
			int ih = cairo_image_surface_get_height(icon);
			double isz = fmin(bh * 0.76, bw * 0.76);
			if (iw > 0 && ih > 0) {
				double k = isz / (double)(iw > ih ? iw : ih);
				double dw = iw * k, dh = ih * k;
				cairo_save(cr);
				cairo_translate(cr, bx + (bw - dw) / 2.0, cy - dh / 2.0);
				cairo_scale(cr, k, k);
				cairo_set_source_surface(cr, icon, 0, 0);
				cairo_paint_with_alpha(cr, dim);
				cairo_restore(cr);
			}
		} else {
			/* Letter badge tile. */
			double tile = fmin(bh * 0.62, bw * 0.62);
			double tx = bx + (bw - tile) / 2.0;
			double ty = cy - tile / 2.0;
			uint32_t bcol = it->active ? st->theme.accent : st->theme.border;
			double br, bg, bb, ba;
			ptheme_rgba(bcol, &br, &bg, &bb, &ba);
			cairo_set_source_rgba(cr, br, bg, bb, ba * (it->active ? 0.30 : 0.75) * dim);
			pui_rrect(cr, tx, ty, tile, tile, tile * 0.24);
			cairo_fill(cr);
			if (it->active) {
				ptheme_rgba(st->theme.accent, &br, &bg, &bb, &ba);
				cairo_set_source_rgba(cr, br, bg, bb, 0.9 * dim);
				cairo_set_line_width(cr, 1.2 * sc);
				pui_rrect(cr, tx, ty, tile, tile, tile * 0.24);
				cairo_stroke(cr);
			}
			uint32_t fcol = it->active ? st->theme.accent : (it->minimized || it->other_ws ? st->theme.fg_dim : st->theme.fg);
			pui_draw_text(cr, font, sc, it->badge, tx, ty, tile, tile, fcol, 2, false);
		}

		/* Running indicator: accent pill when active, small dim dash otherwise. */
		if (it->running) {
			double iw = it->active ? 14.0 * sc : 5.0 * sc;
			double ih = 2.5 * sc;
			if (it->active)
				pui_rgba(cr, st->theme.accent);
			else {
				double r, g, b, a;
				ptheme_rgba(st->theme.fg_dim, &r, &g, &b, &a);
				cairo_set_source_rgba(cr, r, g, b, a * 0.85);
			}
			pui_rrect(cr, bx + (bw - iw) / 2.0, strip_bot - ih - 2.5 * sc, iw, ih, ih / 2.0);
			cairo_fill(cr);
		}
		add_hit(st, bx, strip_top, bw, bar_h, HIT_APP, i);
		ax += app_w;
	}

	/* Drag reorder insertion marker. */
	if (st->drag_pin >= 0 && st->drag_active && st->npin_slots > 0) {
		double ix = -1;
		for (int i = 0; i < st->npin_slots; i++) {
			if (i == st->drag_pin)
				continue;
			double cx = st->pin_slot_x[i] + st->pin_slot_w[i] / 2.0;
			if (st->drag_x <= cx) {
				ix = st->pin_slot_x[i] - bgap / 2.0;
				break;
			}
		}
		if (ix < 0) {
			double lx = -1;
			for (int i = 0; i < st->npin_slots; i++)
				if (i != st->drag_pin)
					lx = st->pin_slot_x[i] + st->pin_slot_w[i];
			if (lx >= 0)
				ix = lx + bgap / 2.0;
		}
		if (ix >= 0) {
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, ix - 1.5 * sc, btn_y, 3.0 * sc, btn_h, 1.5 * sc);
			cairo_fill(cr);
		}
	}

	/* Hover tooltip in the transparent tip strip. */
	if (tip > 0 && st->drag_pin < 0 && st->hover_type != HIT_NONE) {
		const struct bar_hit *h = st->hover_type == HIT_APP
			? find_hit(st, HIT_APP, st->hover_index)
			: find_hit(st, st->hover_type, 0);
		const char *text = NULL;
		char tbuf[48];
		if (h) {
			switch (h->type) {
			case HIT_START: text = "Start"; break;
			case HIT_APP:
				if (h->index >= 0 && h->index < st->nitems)
					text = st->items[h->index].label;
				break;
			case HIT_CLOCK: text = "Calendar"; break;
			case HIT_TRAY: text = "Quick settings"; break;
			case HIT_NOTIF: text = "Notifications"; break;
			case HIT_SHOWDESK: text = "Show desktop"; break;
			default: break;
			}
		}
		double th = tip - 8.0 * sc;
		if (th < 14.0)
			th = tip - 4.0;
		if (text && *text && h && th >= 10.0) {
			double ty = top ? (strip_bot + (tip - th) / 2.0) : ((tip - th) / 2.0);
			double maxw = 320.0 * sc;
			double tw = pui_text_width(cr, font, sc, text);
			if (tw > maxw - 22.0 * sc)
				tw = maxw - 22.0 * sc;
			double pill_w = tw + 22.0 * sc;
			double px = h->x + h->w / 2.0 - pill_w / 2.0;
			if (px < pad)
				px = pad;
			if (px + pill_w > width - pad)
				px = width - pad - pill_w;
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, px, ty, pill_w, th, th * 0.35);
			cairo_fill(cr);
			pui_rgba(cr, st->theme.border);
			cairo_set_line_width(cr, 1.0 * sc);
			pui_rrect(cr, px, ty, pill_w, th, th * 0.35);
			cairo_stroke(cr);
			if (tw > 4.0) {
				pui_ellipsize(cr, font, sc, text, tw, tbuf, sizeof(tbuf));
				pui_draw_text(cr, font, sc, tbuf, px + 11.0 * sc, ty, pill_w - 22.0 * sc, th,
					st->theme.fg, 2, false);
			}
		}
	}
}

/* ------------------------------------------------------------------ input */

static void activate_pin(struct bar_state *st, int idx) {
	if (idx < 0 || idx >= st->npins)
		return;
	const char *id = st->pins[idx];
	int active_match = -1;
	int first = -1;
	int any = -1;
	for (int i = 0; i < st->nwindows; i++) {
		struct bar_window *w = &st->windows[i];
		if (!app_matches_desktop(id, w->app_id))
			continue;
		if (any < 0)
			any = w->id;
		if (w->active)
			active_match = w->id;
		if (first < 0 && !w->minimized)
			first = w->id;
	}
	if (active_match >= 0)
		bar_ipc_cmd_fmt("minimize %d", active_match);
	else if (first >= 0)
		bar_ipc_cmd_fmt("focus %d", first);
	else if (any >= 0)
		bar_ipc_cmd_fmt("focus %d", any);
	else
		bar_ipc_cmd_fmt("spawn-desktop %s", id);
}

/* Commits a pin drag: reorders the pinned list, inserts the dragged pin where it was
 * dropped and persists the new order through the compositor. */
static void finish_pin_drag(struct bar_state *st, int from, double drop_x) {
	if (from < 0 || from >= st->npins)
		return;
	int pos = 0;
	for (int i = 0; i < st->npin_slots; i++) {
		if (i == from)
			continue;
		double cx = st->pin_slot_x[i] + st->pin_slot_w[i] / 2.0;
		if (drop_x > cx)
			pos++;
	}
	if (pos == from)
		return;
	int order[BAR_MAX_PINS];
	int n = 0;
	for (int i = 0; i < st->npins; i++)
		if (i != from)
			order[n++] = i;
	if (pos > n)
		pos = n;
	for (int i = n; i > pos; i--)
		order[i] = order[i - 1];
	order[pos] = from;
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "pin-order");
	for (int i = 0; i < n + 1; i++) {
		strbuf_append_ch(&sb, ' ');
		strbuf_append(&sb, st->pins[order[i]]);
	}
	if (sb.data)
		bar_ipc_cmd(sb.data);
	strbuf_free(&sb);
}

static void bar_pointer_motion(struct pui_app *app, double px, double py, void *user) {
	(void)app;
	struct bar_state *st = user;
	if (st->drag_pin >= 0) {
		double sc = ui_scale_of(st);
		if (!st->drag_active && fabs(px - st->drag_start_x) > 8.0 * sc)
			st->drag_active = true;
		if (st->drag_active) {
			st->drag_x = px;
			pui_app_request_redraw(st->app);
		}
		return;
	}
	int idx = hit_at(st, px, py);
	int type = idx >= 0 ? st->hits[idx].type : HIT_NONE;
	int index = idx >= 0 ? st->hits[idx].index : 0;
	bool changed = type != st->hover_type || (type == HIT_APP && index != st->hover_index);
	if (changed) {
		st->hover_type = type;
		st->hover_index = index;
		pui_app_request_redraw(st->app);
	}
}

static void bar_pointer_leave(struct pui_app *app, void *user) {
	struct bar_state *st = user;
	if (st->drag_pin >= 0)
		return;
	if (st->hover_type != HIT_NONE) {
		st->hover_type = HIT_NONE;
		st->hover_index = 0;
		pui_app_request_redraw(app);
	}
}

static void bar_pointer_button(struct pui_app *app, double px, double py,
		uint32_t button, bool pressed, void *user) {
	(void)app;
	struct bar_state *st = user;
	if (!pressed) {
		if (button == BTN_LEFT && st->drag_pin >= 0) {
			int from = st->drag_pin;
			bool was_drag = st->drag_active;
			double drop_x = st->drag_x;
			st->drag_pin = -1;
			st->drag_active = false;
			if (was_drag)
				finish_pin_drag(st, from, drop_x);
			else
				activate_pin(st, from);
			pui_app_request_redraw(st->app);
		}
		return;
	}
	int idx = hit_at(st, px, py);
	if (idx < 0) {
		if (button == BTN_RIGHT)
			bar_ipc_cmd("menu-taskbar");
		return;
	}
	struct bar_hit *h = &st->hits[idx];
	if (h->type == HIT_APP) {
		if (h->index < 0 || h->index >= st->nitems)
			return;
		struct bar_item *it = &st->items[h->index];
		if (it->kind == 0) {
			/* Pinned app: left press may turn into a drag reorder. */
			if (button == BTN_LEFT) {
				st->drag_pin = it->index;
				st->drag_active = false;
				st->drag_start_x = px;
				st->drag_x = px;
			} else if (button == BTN_RIGHT) {
				bar_ipc_cmd_fmt("menu-pin %s", st->pins[it->index]);
			} else if (button == BTN_MIDDLE) {
				bar_ipc_cmd_fmt("spawn-desktop %s", st->pins[it->index]);
			}
		} else {
			if (it->index < 0 || it->index >= st->nwindows)
				return;
			struct bar_window *w = &st->windows[it->index];
			if (button == BTN_LEFT) {
				if (w->active)
					bar_ipc_cmd_fmt("minimize %d", w->id);
				else
					bar_ipc_cmd_fmt("focus %d", w->id);
			} else if (button == BTN_RIGHT) {
				bar_ipc_cmd_fmt("menu-window %d", w->id);
			} else if (button == BTN_MIDDLE) {
				bar_ipc_cmd_fmt("close %d", w->id);
			}
		}
		return;
	}
	if (button == BTN_RIGHT) {
		switch (h->type) {
		case HIT_CLOCK: bar_ipc_cmd("menu-clock"); break;
		case HIT_TRAY:
		case HIT_NOTIF: bar_ipc_cmd("menu-tray"); break;
		default: bar_ipc_cmd("menu-taskbar"); break;
		}
		return;
	}
	if (button != BTN_LEFT)
		return;
	switch (h->type) {
	case HIT_START: bar_ipc_cmd("launcher menu"); break;
	case HIT_CLOCK: bar_ipc_cmd("panel calendar"); break;
	case HIT_TRAY:
	case HIT_NOTIF: bar_ipc_cmd("panel quicksettings"); break;
	case HIT_SHOWDESK: bar_ipc_cmd("showdesktop"); break;
	default: break;
	}
}

static void bar_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static void bar_configure(struct pui_app *app, int width, int height, void *user) {
	struct bar_state *st = user;
	int tip = bar_tip_px(st);
	int bar_h = height - tip;
	if (bar_h < 8) {
		tip = 0;
		bar_h = height;
	}
	int y0 = bar_is_top(st) ? 0 : tip;
	pui_app_set_input_rect(app, 0, y0, width, bar_h > 0 ? bar_h : 1);
}

static const struct pui_callbacks bar_callbacks = {
	.draw = draw_bar,
	.pointer_motion = bar_pointer_motion,
	.pointer_button = bar_pointer_button,
	.pointer_leave = bar_pointer_leave,
	.configure = bar_configure,
	.closed = bar_closed,
};

/* ------------------------------------------------------------------ main */

static time_t config_mtime_of(const char *path) {
	if (!path)
		return 0;
	struct stat sb;
	if (stat(path, &sb) != 0)
		return 0;
	return sb.st_mtime;
}

static void config_check(struct bar_state *st, int64_t now) {
	if (now < st->next_config_check)
		return;
	st->next_config_check = now + 2000;
	time_t mt = config_mtime_of(st->config_path);
	if (mt == st->config_mtime)
		return;
	st->config_mtime = mt;
	reload_config(st);
	if (st->app) {
		bar_configure(st->app, pui_app_width(st->app), pui_app_height(st->app), st);
		pui_app_request_redraw(st->app);
	}
}

int main(int argc, char **argv) {
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-bar %s\n", POLARIS_VERSION);
			return 0;
		}
	}
	signal(SIGPIPE, SIG_IGN);
	struct bar_state *st = xcalloc(1, sizeof(*st));
	if (!st)
		return 1;
	st->ipc_fd = -1;
	char *dir = polaris_config_dir();
	st->config_path = dir ? path_join(dir, "config") : NULL;
	free(dir);
	reload_config(st);
	st->config_mtime = config_mtime_of(st->config_path);
	st->next_config_check = now_ms() + 2000;
	clock_update(st);
	status_refresh(st);
	st->next_status_at = now_ms() + 5000;
	st->icons = pui_icon_cache_create();
	int pref_h = (st->config.bar_height > 0 ? st->config.bar_height : 32) + bar_tip_px(st);
	st->app = pui_app_create("polaris-bar", "Polaris Bar", 1024, pref_h,
		&bar_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-bar: cannot create Wayland window");
		pui_icon_cache_destroy(st->icons);
		free(st->config_path);
		free(st);
		return 1;
	}
	ipc_sub_connect(st);
	while (!pui_app_should_quit(st->app)) {
		clock_update(st);
		int64_t now = now_ms();
		config_check(st, now);
		if (st->ipc_fd < 0 && now >= st->ipc_retry_at) {
			ipc_sub_connect(st);
			if (st->ipc_fd < 0)
				st->ipc_retry_at = now + 1000;
		}
		now = now_ms();
		if (now >= st->next_status_at) {
			status_refresh(st);
			st->next_status_at = now + 5000;
		}
		time_t tnow = time(NULL);
		struct tm tmv;
		localtime_r(&tnow, &tmv);
		int64_t timeout = (int64_t)(60 - tmv.tm_sec) * 1000 + 25;
		int64_t status_in = st->next_status_at - now;
		if (status_in < timeout)
			timeout = status_in;
		int64_t cfg_in = st->next_config_check - now;
		if (cfg_in < timeout)
			timeout = cfg_in;
		if (st->ipc_fd < 0) {
			int64_t r = st->ipc_retry_at - now;
			if (r < timeout)
				timeout = r;
		}
		if (timeout < 0)
			timeout = 0;
		if (timeout > 60000)
			timeout = 60000;
		if (st->config.glass && !st->glass.have_rect) {
			if (pui_glass_sync(&st->glass, "polaris-bar", false))
				pui_app_request_redraw(st->app);
			if (timeout > 80)
				timeout = 80;
		}
		if (pui_app_iterate(st->app, (int)timeout) < 0)
			break;
	}
	if (st->ipc_fd >= 0)
		close(st->ipc_fd);
	if (st->app)
		pui_app_destroy(st->app);
	pui_glass_free(&st->glass);
	pui_icon_cache_destroy(st->icons);
	desktop_list_free(&st->desktops);
	free(st->config_path);
	free(st);
	return 0;
}