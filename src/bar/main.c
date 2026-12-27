#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"
#include "desktop.h"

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
	HIT_PIN,
	HIT_WINDOW,
};

struct bar_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	char *config_path;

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
	if (!ptheme_load(&st->theme, st->config.theme))
		ptheme_load(&st->theme, "polestar");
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

static void draw_bar(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct bar_state *st = user;
	st->nhits = 0;
	if (width <= 0 || height <= 0)
		return;
	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	const char *font = st->config.font[0] ? st->config.font : "Sans 10";
	const double two_pi = 6.28318530717958647692;
	double pad = 6.0 * sc;
	double gap = 4.0 * sc;

	/* Background and bottom border. */
	pui_rgba(cr, st->theme.bg);
	cairo_rectangle(cr, 0, 0, width, height);
	cairo_fill(cr);
	double border = 1.0 * sc;
	pui_rgba(cr, st->theme.border);
	cairo_rectangle(cr, 0, height - border, width, border);
	cairo_fill(cr);

	double right_edge = width - pad;

	/* Clock on the far right. */
	double clock_w = pui_text_width(cr, font, sc, "00:00");
	if (st->clock_str[0])
		clock_w = pui_text_width(cr, font, sc, st->clock_str);
	if (clock_w < 28.0 * sc)
		clock_w = 28.0 * sc;
	double clock_x = right_edge - clock_w;
	pui_draw_text(cr, font, sc, st->clock_str, clock_x, 0, clock_w, height,
		st->theme.fg, 2, false);
	right_edge = clock_x - pad;

	/* Status items to the left of the clock, right to left. */
	const char *items[3];
	int nitems = 0;
	if (st->bat[0])
		items[nitems++] = st->bat;
	if (st->net[0])
		items[nitems++] = st->net;
	if (st->vol[0])
		items[nitems++] = st->vol;
	for (int i = 0; i < nitems; i++) {
		double tw = pui_text_width(cr, font, sc, items[i]);
		if (tw <= 0)
			continue;
		double ix = right_edge - tw;
		if (ix < pad)
			break;
		pui_draw_text(cr, font, sc, items[i], ix, 0, tw, height,
			st->theme.fg_dim, 0, false);
		right_edge = ix - gap * 2.0;
	}
	if (st->notif_count > 0) {
		char label[192];
		snprintf(label, sizeof(label), "%d  %s", st->notif_count, st->notif_title);
		double maxw = 240.0 * sc;
		double tw = pui_text_width(cr, font, sc, label);
		if (tw > maxw)
			tw = maxw;
		double nx = right_edge - tw;
		if (nx > pad) {
			pui_draw_text(cr, font, sc, label, nx, 0, tw, height,
				st->theme.accent, 2, true);
			right_edge = nx - gap * 2.0;
		}
	}
	double right_start = right_edge - pad;
	if (right_start < width * 0.45)
		right_start = width * 0.45;

	/* Start button. */
	double x = pad * 0.5;
	double btn_h = height - 8.0 * sc;
	if (btn_h < 8)
		btn_h = height - 2;
	double btn_y = (height - btn_h) / 2.0;
	double start_tw = pui_text_width(cr, font, sc, "Polaris");
	double start_w = start_tw + 12.0 * sc;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, x, btn_y, start_w, btn_h, 4.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.accent);
	pui_rrect(cr, x, btn_y, 2.5 * sc, btn_h, 1.25 * sc);
	cairo_fill(cr);
	pui_draw_text(cr, font, sc, "Polaris", x + 6.0 * sc, 0, start_w - 6.0 * sc,
		height, st->theme.accent, 1, false);
	add_hit(st, x, 0, start_w, height, HIT_START, 0);
	x += start_w + gap * 1.5;

	/* Pinned applications. */
	for (int i = 0; i < st->npins; i++) {
		char label[128];
		pin_label(st, st->pins[i], label, sizeof(label));
		if (!label[0])
			continue;
		double maxw = 110.0 * sc;
		if (pui_text_width(cr, font, sc, label) > maxw) {
			char shortlbl[128];
			pui_ellipsize(cr, font, sc, label, maxw, shortlbl, sizeof(shortlbl));
			snprintf(label, sizeof(label), "%s", shortlbl);
		}
		double tw = pui_text_width(cr, font, sc, label);
		double item_w = tw + 10.0 * sc;
		if (x + item_w > right_start)
			break;
		bool running = false;
		bool active_match = false;
		for (int wi = 0; wi < st->nwindows; wi++) {
			if (app_matches_desktop(st->pins[i], st->windows[wi].app_id)) {
				running = true;
				if (st->windows[wi].active)
					active_match = true;
			}
		}
		uint32_t color = active_match ? st->theme.accent : (running ? st->theme.fg : st->theme.fg_dim);
		pui_draw_text(cr, font, sc, label, x + 5.0 * sc, 0, tw, height, color, 0, false);
		if (running) {
			pui_rgba(cr, active_match ? st->theme.accent : st->theme.fg_dim);
			double dot = 2.5 * sc;
			double dx = x + 5.0 * sc + tw / 2.0;
			cairo_arc(cr, dx, height - 4.5 * sc, dot, 0, two_pi);
			cairo_fill(cr);
		}
		add_hit(st, x, 0, item_w, height, HIT_PIN, i);
		x += item_w + gap * 0.5;
	}

	/* Window list filling the remaining space. */
	double win_start = x + gap * 1.5;
	double win_avail = right_start - win_start;
	if (win_avail > 24.0 * sc && st->nwindows > 0) {
		double wgap = 3.0 * sc;
		double slot = (win_avail - wgap * (st->nwindows - 1)) / st->nwindows;
		double min_w = 36.0 * sc;
		double max_w = 220.0 * sc;
		if (slot > max_w)
			slot = max_w;
		if (slot < min_w)
			slot = min_w;
		double wx = win_start;
		for (int i = 0; i < st->nwindows; i++) {
			if (wx + 1 > width - pad)
				break;
			struct bar_window *w = &st->windows[i];
			bool other = w->ws != st->ws;
			char full[BAR_TITLE_LEN + 32];
			const char *title = w->title[0] ? w->title : (w->app_id[0] ? w->app_id : "(untitled)");
			if (other)
				snprintf(full, sizeof(full), "[%d] %s", w->ws + 1, title);
			else
				snprintf(full, sizeof(full), "%s", title);
			double inner_w = slot - 8.0 * sc;
			if (inner_w < 4.0)
				inner_w = slot;
			char display[512];
			pui_ellipsize(cr, font, sc, full, inner_w, display, sizeof(display));
			double draw_w = slot;
			if (wx + draw_w > right_start - gap)
				draw_w = right_start - gap - wx;
			if (draw_w < 20.0 * sc)
				break;
			if (w->active) {
				pui_rgba(cr, st->theme.selection);
				pui_rrect(cr, wx, btn_y, draw_w, btn_h, 4.0 * sc);
				cairo_fill(cr);
				pui_rgba(cr, st->theme.accent);
				double ul = 2.0 * sc;
				pui_rrect(cr, wx + 4.0 * sc, height - ul - 1.0 * sc, draw_w - 8.0 * sc, ul, 1.0 * sc);
				cairo_fill(cr);
			}
			uint32_t color = w->active ? st->theme.fg :
				(w->minimized || other) ? st->theme.fg_dim : st->theme.fg;
			pui_draw_text(cr, font, sc, display, wx + 4.0 * sc, 0, inner_w, height,
				color, 0, false);
			add_hit(st, wx, 0, draw_w, height, HIT_WINDOW, i);
			wx += slot + wgap;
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

static void bar_pointer_button(struct pui_app *app, double px, double py,
		uint32_t button, bool pressed, void *user) {
	(void)app;
	struct bar_state *st = user;
	if (!pressed)
		return;
	int found = -1;
	for (int i = st->nhits - 1; i >= 0; i--) {
		struct bar_hit *h = &st->hits[i];
		if (px >= h->x && px < h->x + h->w && py >= h->y && py < h->y + h->h) {
			found = i;
			break;
		}
	}
	if (found < 0)
		return;
	struct bar_hit *h = &st->hits[found];
	if (h->type == HIT_START) {
		if (button == BTN_LEFT)
			bar_ipc_cmd("launcher menu");
	} else if (h->type == HIT_PIN) {
		if (h->index < 0 || h->index >= st->npins)
			return;
		if (button == BTN_LEFT)
			activate_pin(st, h->index);
		else if (button == BTN_RIGHT)
			bar_ipc_cmd_fmt("unpin %s", st->pins[h->index]);
		else if (button == BTN_MIDDLE)
			bar_ipc_cmd_fmt("spawn-desktop %s", st->pins[h->index]);
	} else if (h->type == HIT_WINDOW) {
		if (h->index < 0 || h->index >= st->nwindows)
			return;
		struct bar_window *w = &st->windows[h->index];
		if (button == BTN_LEFT) {
			if (w->active)
				bar_ipc_cmd_fmt("minimize %d", w->id);
			else
				bar_ipc_cmd_fmt("focus %d", w->id);
		} else if (button == BTN_MIDDLE) {
			bar_ipc_cmd_fmt("close %d", w->id);
		}
	}
}

static void bar_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static const struct pui_callbacks bar_callbacks = {
	.draw = draw_bar,
	.pointer_button = bar_pointer_button,
	.closed = bar_closed,
};

/* ------------------------------------------------------------------ main */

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
	clock_update(st);
	status_refresh(st);
	st->next_status_at = now_ms() + 5000;
	int pref_h = st->config.bar_height > 0 ? st->config.bar_height : 28;
	st->app = pui_app_create("polaris-bar", "Polaris Bar", 1024, pref_h,
		&bar_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-bar: cannot create Wayland window");
		free(st->config_path);
		free(st);
		return 1;
	}
	ipc_sub_connect(st);
	while (!pui_app_should_quit(st->app)) {
		clock_update(st);
		int64_t now = now_ms();
		if (st->ipc_fd < 0 && now >= st->ipc_retry_at) {
			ipc_sub_connect(st);
			if (st->ipc_fd < 0) {
				st->ipc_retry_at = now + 1000;
			}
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
		if (st->ipc_fd < 0) {
			int64_t r = st->ipc_retry_at - now;
			if (r < timeout)
				timeout = r;
		}
		if (timeout < 0)
			timeout = 0;
		if (timeout > 60000)
			timeout = 60000;
		if (pui_app_iterate(st->app, (int)timeout) < 0)
			break;
	}
	if (st->ipc_fd >= 0)
		close(st->ipc_fd);
	if (st->app)
		pui_app_destroy(st->app);
	desktop_list_free(&st->desktops);
	free(st->config_path);
	free(st);
	return 0;
}
