#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"
#include "icons.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#define P_MAX_BTNS 16
#define PANEL_PI 3.14159265358979323846

enum {
	PB_NONE = 0,
	PB_SETTINGS,
	PB_SHOWDESK,
	PB_SWITCH_QS,
	PB_SWITCH_CAL,
	PB_POWER,
	PB_PREV,
	PB_NEXT,
	PB_TODAY,
	PB_WIFI,
	PB_BT,
	PB_POWERPROF,
	PB_SLIDER_VOL,
	PB_SLIDER_BRIGHT,
	PB_NOTIF_DISMISS,
	PB_NOTIF_CLEAR,
	PB_NOTIF_DND,
	PB_CLIPBOARD,
	PB_TASKBAR_LEN,
	PB_TASKBAR_BG,
	PB_TASKBAR_EXTRA,
};

#define P_MAX_NOTIF 8

struct panel_notif {
	uint64_t id;
	long long timestamp;
	char app[64];
	char title[160];
	char body[256];
	int urgency;
};

struct panel_btn {
	double x, y, w, h;
	int kind;
	int arg;
};

static const struct {
	const char *action;
	const char *label;
} power_actions[] = {
	{ "logout", "Log out" },
	{ "suspend", "Suspend" },
	{ "reboot", "Reboot" },
	{ "poweroff", "Power off" },
};

struct panel_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	struct pui_glass glass;
	struct pui_icon_cache *icons;
	bool calendar;
	bool notifications;
	bool taskbarsettings;
	int pref_w, pref_h;

	/* Wall clock. */
	time_t last_time;
	char time_hm[8];
	char date_line[64];

	/* Browsed month for the calendar (0-based month). */
	int view_year;
	int view_month;

	/* Lightweight status snapshot refreshed every few seconds. */
	int vol_pct;
	bool vol_muted;
	int bright_pct;
	bool bright_known;
	int bat_pct;
	bool bat_ok;
	char bat_state[24];
	char net_iface[32];
	char net_kind[16];
	bool net_up;
	bool net_known;
	int64_t next_status_at;

	/* Wi-Fi, Bluetooth and power-profile toggles. Backed by nmcli,
	 * bluetoothctl and powerprofilesctl; refreshed lazily (on open, after
	 * an action and every 30 s) so the panel stays light. */
	bool wifi_known;
	bool wifi_enabled;
	char wifi_ssid[64];
	bool bt_known;
	bool bt_enabled;
	bool pp_known;
	char pp_cur[24];
	char pp_list[3][24];
	int pp_count;
	int64_t next_toggle_at;

	/* Notification panel state (refreshed via IPC while open). */
	struct panel_notif notifs[P_MAX_NOTIF];
	int nnotif;
	bool notif_known;
	bool dnd;
	int64_t next_notif_at;

	/* Slider drag state and throttled IPC dispatch. */
	int drag_slider; /* -1 none, 0 volume, 1 brightness */
	double slider_x[2], slider_w[2];
	int pending_slider; /* -1 none, 0 volume, 1 brightness */
	int pending_pct;
	int64_t next_slider_at;

	/* Buttons of the last painted frame. */
	struct panel_btn btns[P_MAX_BTNS];
	int nbtns;
	int hover;

	/* Two-step power confirmation (armed first activation, dispatch on second). */
	char confirm_action[24];
	int64_t confirm_until;
	char msg[128];
	int msg_kind; /* 0 info, 1 error */
	int64_t msg_until;
};

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double ui_scale_of(const struct panel_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static bool panel_ipc(const char *line) {
	if (!line || !*line)
		return false;
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	bool ok = ipc_send_line(fd, "%s", line);
	close(fd);
	return ok;
}

/* Bounded request/reply helper: sends one IPC line, waits briefly, collects any
 * reply lines up to the terminating "ok"/"err" into out (newline separated). */
static bool panel_query(const char *line, char *out, size_t cap) {
	if (!out || cap == 0)
		return false;
	out[0] = 0;
	if (!line || !*line)
		return false;
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	if (!ipc_send_line(fd, "%s", line)) {
		close(fd);
		return false;
	}
	/* Collect complete reply lines up to the "ok"/"err" terminator, polling
	 * with a hard deadline before every read so a malformed or stalled reply
	 * can never block the panel (its window is created after this returns). */
	char buf[16384];
	size_t len = 0;
	size_t used = 0;
	bool ok = false, done = false;
	int64_t deadline = now_ms() + 400;
	while (!done) {
		size_t start = 0;
		for (size_t i = 0; i < len; i++) {
			if (buf[i] != '\n')
				continue;
			buf[i] = 0;
			const char *ln = buf + start;
			if (strcmp(ln, "ok") == 0) {
				ok = true;
				done = true;
			} else if (strcmp(ln, "err") == 0 || strncmp(ln, "err ", 4) == 0) {
				done = true;
			} else {
				size_t l = strlen(ln);
				if (used + l + 2 < cap) {
					memcpy(out + used, ln, l);
					used += l;
					out[used++] = '\n';
					out[used] = 0;
				}
			}
			start = i + 1;
			if (done)
				break;
		}
		if (done)
			break;
		if (start > 0) {
			memmove(buf, buf + start, len - start);
			len -= start;
		}
		if (len >= sizeof(buf) - 1)
			len = 0;
		int64_t left = deadline - now_ms();
		if (left < 0)
			left = 0;
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		int pr = poll(&pfd, 1, (int)left);
		if (pr < 0 && errno == EINTR)
			continue;
		if (pr <= 0)
			break;
		ssize_t n = read(fd, buf + len, sizeof(buf) - 1 - len);
		if (n < 0 && errno == EINTR)
			continue;
		if (n <= 0)
			break;
		len += (size_t)n;
		buf[len] = 0;
	}
	close(fd);
	return ok || used > 0;
}

/* ------------------------------------------------------------------ notifications */

static void set_msg(struct panel_state *st, int kind, const char *fmt, ...)
		__attribute__((format(printf, 3, 4)));
static void set_msg(struct panel_state *st, int kind, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(st->msg, sizeof(st->msg), fmt, ap);
	va_end(ap);
	st->msg_kind = kind;
	st->msg_until = now_ms() + 4000;
}

static bool confirm_active(const struct panel_state *st) {
	return st->confirm_action[0] != 0 && now_ms() < st->confirm_until;
}

/* ------------------------------------------------------------------ status */

static void refresh_time(struct panel_state *st) {
	time_t t = time(NULL);
	struct tm tmv;
	localtime_r(&t, &tmv);
	strftime(st->time_hm, sizeof(st->time_hm), "%H:%M", &tmv);
	strftime(st->date_line, sizeof(st->date_line), "%a, %d %b %Y", &tmv);
	st->last_time = t;
}

static bool read_trim(const char *path, char *out, size_t cap) {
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

static const char *sysfs_root(void) {
	const char *r = getenv("POLARIS_SYSFS");
	return (r && *r) ? r : "/sys";
}

static void refresh_volume(struct panel_state *st) {
	st->vol_pct = -1;
	st->vol_muted = false;
	char out[256];
	char *argv_wp[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
	if (pui_run_capture(argv_wp, out, sizeof(out), 300)) {
		char *vp = strstr(out, "Volume:");
		if (vp) {
			double v = atof(vp + 7);
			if (v < 0)
				v = 0;
			if (v > 2)
				v = 2;
			st->vol_pct = (int)lround(v * 100.0);
			st->vol_muted = strstr(out, "MUTED") != NULL;
		}
		return;
	}
	char *argv_pa[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
	if (pui_run_capture(argv_pa, out, sizeof(out), 300)) {
		char *pct = strchr(out, '%');
		if (pct) {
			char *d = pct;
			while (d > out && isdigit((unsigned char)d[-1]))
				d--;
			int pv = atoi(d);
			if (pv < 0)
				pv = 0;
			if (pv > 200)
				pv = 200;
			st->vol_pct = pv;
			char out2[128];
			char *argv_mute[] = { "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL };
			if (pui_run_capture(argv_mute, out2, sizeof(out2), 300))
				st->vol_muted = strstr(out2, "yes") != NULL;
		}
	}
}

static void refresh_battery(struct panel_state *st) {
	st->bat_pct = -1;
	st->bat_ok = false;
	st->bat_state[0] = 0;
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/power_supply", sysfs_root());
	DIR *dir = opendir(dirpath);
	if (!dir)
		return;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (strncmp(de->d_name, "BAT", 3) != 0)
			continue;
		char path[1408];
		snprintf(path, sizeof(path), "%s/%s/capacity", dirpath, de->d_name);
		char cap[32];
		if (!read_trim(path, cap, sizeof(cap)))
			continue;
		int pct = atoi(cap);
		if (pct < 0)
			pct = 0;
		if (pct > 100)
			pct = 100;
		snprintf(path, sizeof(path), "%s/%s/status", dirpath, de->d_name);
		char status[32] = "";
		read_trim(path, status, sizeof(status));
		if (strcmp(status, "Charging") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "Charging");
		else if (strcmp(status, "Full") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "Fully charged");
		else if (strcmp(status, "Not charging") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "Plugged in");
		else if (strcmp(status, "Discharging") == 0)
			snprintf(st->bat_state, sizeof(st->bat_state), "On battery");
		else
			snprintf(st->bat_state, sizeof(st->bat_state), "Battery");
		st->bat_pct = pct;
		st->bat_ok = true;
		break;
	}
	closedir(dir);
}

static void refresh_network(struct panel_state *st) {
	st->net_up = false;
	st->net_known = false;
	st->net_iface[0] = 0;
	st->net_kind[0] = 0;
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/net", sysfs_root());
	DIR *dir = opendir(dirpath);
	if (!dir)
		return;
	st->net_known = true;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (de->d_name[0] == '.' || strcmp(de->d_name, "lo") == 0)
			continue;
		char path[1408];
		snprintf(path, sizeof(path), "%s/%s/operstate", dirpath, de->d_name);
		char state[32] = "";
		read_trim(path, state, sizeof(state));
		if (strcmp(state, "up") != 0 && strcmp(state, "unknown") != 0)
			continue;
		snprintf(path, sizeof(path), "%s/%s/carrier", dirpath, de->d_name);
		char carrier[8] = "";
		if (read_trim(path, carrier, sizeof(carrier)) && strcmp(carrier, "0") == 0)
			continue;
		snprintf(st->net_iface, sizeof(st->net_iface), "%.31s", de->d_name);
		snprintf(path, sizeof(path), "%s/%s/wireless", dirpath, de->d_name);
		bool wireless = access(path, F_OK) == 0 || strncmp(de->d_name, "wl", 2) == 0;
		snprintf(st->net_kind, sizeof(st->net_kind), "%s", wireless ? "Wi-Fi" : "Ethernet");
		st->net_up = true;
		break;
	}
	closedir(dir);
}

static void refresh_brightness(struct panel_state *st) {
	st->bright_pct = -1;
	st->bright_known = false;
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/backlight", sysfs_root());
	DIR *dir = opendir(dirpath);
	if (!dir)
		return;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (de->d_name[0] == '.')
			continue;
		char path[1408], cur[32], maxs[32];
		snprintf(path, sizeof(path), "%s/%s/brightness", dirpath, de->d_name);
		if (!read_trim(path, cur, sizeof(cur)))
			continue;
		snprintf(path, sizeof(path), "%s/%s/max_brightness", dirpath, de->d_name);
		if (!read_trim(path, maxs, sizeof(maxs)))
			continue;
		int c = atoi(cur), m = atoi(maxs);
		if (m <= 0)
			continue;
		int pct = (int)lround(100.0 * (double)c / (double)m);
		if (pct < 0)
			pct = 0;
		if (pct > 100)
			pct = 100;
		st->bright_pct = pct;
		st->bright_known = true;
		break;
	}
	closedir(dir);
}

/* Reads volume/brightness from the compositor status reply when available so the
 * panel reflects the authoritative OSD state even without wpctl/pactl. */
static void parse_status_snapshot(struct panel_state *st, bool *have_vol, bool *have_bright) {
	char buf[16384];
	if (!panel_query("status", buf, sizeof(buf)))
		return;
	char *save = NULL;
	for (char *line = strtok_r(buf, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		int pct = -1;
		if (strncmp(line, "volume ", 7) == 0 &&
				sscanf(line + 7, "%d%%", &pct) == 1) {
			if (pct < 0)
				pct = 0;
			if (pct > 150)
				pct = 150;
			st->vol_pct = pct;
			st->vol_muted = strstr(line, "muted") != NULL;
			*have_vol = true;
		} else if (strncmp(line, "brightness ", 11) == 0 &&
				sscanf(line + 11, "%d%%", &pct) == 1) {
			if (pct < 0)
				pct = 0;
			if (pct > 100)
				pct = 100;
			st->bright_pct = pct;
			st->bright_known = true;
			*have_bright = true;
		}
	}
}

static const char *json_skip_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
		p++;
	return p;
}

/* Decodes a JSON string starting at the opening quote into out (control chars
 * become spaces for single-line cards). Returns the position after the closing
 * quote, or NULL on malformed input. */
static const char *json_string(const char *p, char *out, size_t cap) {
	if (!p || *p != '"')
		return NULL;
	p++;
	size_t j = 0;
	while (*p && *p != '"') {
		unsigned char c = (unsigned char)*p++;
		if (c == '\\') {
			char e = *p++;
			if (!e)
				return NULL;
			if (e == 'n' || e == 't' || e == 'r' || e == 'b' || e == 'f')
				c = ' ';
			else if (e == 'u') {
				for (int k = 0; k < 4 && *p; k++)
					p++;
				c = '?';
			} else
				c = (unsigned char)e;
		}
		if (c < 0x20)
			c = ' ';
		if (out && j + 1 < cap)
			out[j++] = (char)c;
	}
	if (out && cap)
		out[j] = 0;
	if (*p != '"')
		return NULL;
	return p + 1;
}

static void parse_notifications(struct panel_state *st, const char *json) {
	st->nnotif = 0;
	const char *p = strchr(json, '[');
	if (!p)
		return;
	p++;
	while (*p && st->nnotif < P_MAX_NOTIF) {
		p = json_skip_ws(p);
		if (*p == ']' || !*p)
			break;
		if (*p == ',') {
			p++;
			continue;
		}
		if (*p != '{')
			break;
		p++;
		struct panel_notif n;
		memset(&n, 0, sizeof(n));
		snprintf(n.app, sizeof(n.app), "Other");
		while (*p) {
			p = json_skip_ws(p);
			if (*p == '}') {
				p++;
				break;
			}
			if (*p == ',') {
				p++;
				continue;
			}
			char key[32];
			const char *q = json_string(p, key, sizeof(key));
			if (!q)
				return;
			p = json_skip_ws(q);
			if (*p == ':')
				p++;
			p = json_skip_ws(p);
			if (*p == '"') {
				char val[256];
				const char *r = json_string(p, val, sizeof(val));
				if (!r)
					return;
				p = r;
				if (strcmp(key, "app") == 0 && val[0])
					snprintf(n.app, sizeof(n.app), "%.*s", (int)sizeof(n.app) - 1, val);
				else if (strcmp(key, "title") == 0)
					snprintf(n.title, sizeof(n.title), "%.*s", (int)sizeof(n.title) - 1, val);
				else if (strcmp(key, "body") == 0)
					snprintf(n.body, sizeof(n.body), "%.*s", (int)sizeof(n.body) - 1, val);
			} else {
				char *end = NULL;
				unsigned long long v = strtoull(p, &end, 10);
				if (end == p) {
					while (*p && *p != ',' && *p != '}')
						p++;
				} else {
					p = end;
					if (strcmp(key, "id") == 0)
						n.id = (uint64_t)v;
					else if (strcmp(key, "timestamp") == 0)
						n.timestamp = (long long)v;
					else if (strcmp(key, "urgency") == 0)
						n.urgency = (int)v;
				}
			}
		}
		if (st->nnotif < P_MAX_NOTIF)
			st->notifs[st->nnotif++] = n;
	}
}

static void refresh_notifications(struct panel_state *st) {
	char buf[16384];
	st->nnotif = 0;
	st->notif_known = panel_query("notifications --json", buf, sizeof(buf));
	if (st->notif_known)
		parse_notifications(st, buf);
	char dnd[32];
	if (panel_query("notifications-dnd", dnd, sizeof(dnd)))
		st->dnd = strncmp(dnd, "on", 2) == 0;
}

static void refresh_status(struct panel_state *st) {
	refresh_time(st);
	bool have_vol = false, have_bright = false;
	st->vol_pct = -1;
	st->vol_muted = false;
	st->bright_pct = -1;
	st->bright_known = false;
	parse_status_snapshot(st, &have_vol, &have_bright);
	if (!have_vol)
		refresh_volume(st);
	if (!have_bright)
		refresh_brightness(st);
	refresh_battery(st);
	refresh_network(st);
}

/* ------------------------------------------------------------------ toggles */

/* Runs a tool with a fixed C locale (so output is parseable regardless of the
 * user's locale), no shell and a hard timeout. */
static bool run_cmd(char *out, size_t cap, int timeout_ms, const char *prog, ...) {
	char *argv[16];
	int n = 0;
	argv[n++] = "env";
	argv[n++] = "LC_ALL=C";
	argv[n++] = (char *)prog;
	va_list ap;
	va_start(ap, prog);
	const char *a;
	while (n < 15 && (a = va_arg(ap, const char *)) != NULL)
		argv[n++] = (char *)a;
	va_end(ap);
	argv[n] = NULL;
	return pui_run_capture(argv, out, cap, timeout_ms);
}

/* Strips ANSI CSI escape sequences in place (bluetoothctl colours its output
 * even on a pipe in some versions). */
static void strip_ansi(char *s) {
	char *w = s;
	for (char *p = s; *p; p++) {
		if (*p == 0x1b && p[1] == '[') {
			p += 2;
			while (*p && !((*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z')))
				p++;
			if (!*p)
				break;
		} else {
			*w++ = *p;
		}
	}
	*w = 0;
}

static void refresh_wifi(struct panel_state *st) {
	st->wifi_known = false;
	st->wifi_enabled = false;
	st->wifi_ssid[0] = 0;
	char out[1024];
	if (!run_cmd(out, sizeof(out), 1500, "nmcli", "radio", "wifi", NULL))
		return;
	if (strcmp(out, "enabled") == 0) {
		st->wifi_known = true;
		st->wifi_enabled = true;
	} else if (strcmp(out, "disabled") == 0) {
		st->wifi_known = true;
		return;
	} else {
		return;
	}
	/* Terse output: "yes:<ssid>" for the active network (':' and '\\' escaped). */
	char nets[2048];
	if (!run_cmd(nets, sizeof(nets), 1500, "nmcli", "-t", "-f", "ACTIVE,SSID",
			"dev", "wifi", NULL))
		return;
	char *save = NULL;
	for (char *line = strtok_r(nets, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		if (strncmp(line, "yes:", 4) != 0)
			continue;
		size_t j = 0;
		for (const char *p = line + 4; *p && j + 1 < sizeof(st->wifi_ssid); p++) {
			if (*p == '\\' && p[1])
				p++;
			st->wifi_ssid[j++] = *p;
		}
		st->wifi_ssid[j] = 0;
		break;
	}
}

static void refresh_bluetooth(struct panel_state *st) {
	st->bt_known = false;
	st->bt_enabled = false;
	char out[4096];
	if (!run_cmd(out, sizeof(out), 1500, "bluetoothctl", "show", NULL))
		return;
	strip_ansi(out);
	char *save = NULL;
	for (char *line = strtok_r(out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		while (*line == ' ' || *line == '\t')
			line++;
		if (strncmp(line, "Powered:", 8) != 0)
			continue;
		char *v = line + 8;
		while (*v == ' ' || *v == '\t')
			v++;
		st->bt_known = true;
		st->bt_enabled = strncmp(v, "yes", 3) == 0;
		break;
	}
}

static void refresh_powerprof(struct panel_state *st) {
	st->pp_known = false;
	st->pp_cur[0] = 0;
	st->pp_count = 0;
	char out[2048];
	if (run_cmd(out, sizeof(out), 1500, "powerprofilesctl", "list", NULL)) {
		char *save = NULL;
		for (char *line = strtok_r(out, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
			while (*line == ' ' || *line == '\t')
				line++;
			bool active = false;
			if (line[0] == '*') {
				active = true;
				line++;
				while (*line == ' ' || *line == '\t')
					line++;
			}
			char name[24];
			size_t j = 0;
			bool ok = true;
			const char *p = line;
			for (; *p && *p != ':'; p++) {
				if (!((*p >= 'a' && *p <= 'z') || *p == '-') || j + 1 >= sizeof(name)) {
					ok = false;
					break;
				}
				name[j++] = *p;
			}
			name[j] = 0;
			if (!ok || j == 0 || *p != ':')
				continue;
			if (st->pp_count < 3)
				snprintf(st->pp_list[st->pp_count++], sizeof(st->pp_list[0]), "%s", name);
			if (active)
				snprintf(st->pp_cur, sizeof(st->pp_cur), "%s", name);
		}
	}
	if (st->pp_count == 0) {
		/* Older power-profiles-daemon without "list": fall back to "get". */
		char cur[64];
		if (run_cmd(cur, sizeof(cur), 1200, "powerprofilesctl", "get", NULL) && cur[0]) {
			snprintf(st->pp_cur, sizeof(st->pp_cur), "%.23s", cur);
			snprintf(st->pp_list[0], sizeof(st->pp_list[0]), "%.23s", cur);
			st->pp_count = 1;
		}
	}
	st->pp_known = st->pp_count > 0 && st->pp_cur[0] != 0;
}

static void refresh_toggles(struct panel_state *st) {
	refresh_wifi(st);
	refresh_bluetooth(st);
	refresh_powerprof(st);
}

static const char *power_profile_label(const char *id) {
	if (strcmp(id, "power-saver") == 0)
		return "Power saver";
	if (strcmp(id, "balanced") == 0)
		return "Balanced";
	if (strcmp(id, "performance") == 0)
		return "Performance";
	return id;
}

/* ------------------------------------------------------------------ sliders */

static void slider_send(struct panel_state *st, int which, int pct) {
	(void)st;
	char line[64];
	snprintf(line, sizeof(line), "%s set %d", which == 0 ? "volume" : "brightness", pct);
	panel_ipc(line);
}

static void slider_apply_at(struct panel_state *st, int which, double px) {
	if (which < 0 || which > 1 || st->slider_w[which] <= 1.0)
		return;
	double rel = (px - st->slider_x[which]) / st->slider_w[which];
	if (rel < 0.0)
		rel = 0.0;
	if (rel > 1.0)
		rel = 1.0;
	int pct = (int)lround(rel * 100.0);
	if (which == 0) {
		st->vol_pct = pct;
		st->vol_muted = false;
	} else {
		st->bright_pct = pct;
		st->bright_known = true;
	}
	st->pending_slider = which;
	st->pending_pct = pct;
	int64_t now = now_ms();
	if (now >= st->next_slider_at) {
		slider_send(st, which, pct);
		st->pending_slider = -1;
		st->next_slider_at = now + 50;
	}
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void slider_flush(struct panel_state *st, int64_t now) {
	if (st->pending_slider < 0 || now < st->next_slider_at)
		return;
	slider_send(st, st->pending_slider, st->pending_pct);
	st->pending_slider = -1;
	st->next_slider_at = now + 50;
}

/* ------------------------------------------------------------------ drawing */

static void add_button(struct panel_state *st, int kind, int arg,
		double x, double y, double w, double h) {
	if (st->nbtns >= P_MAX_BTNS)
		return;
	struct panel_btn *b = &st->btns[st->nbtns++];
	b->x = x;
	b->y = y;
	b->w = w;
	b->h = h;
	b->kind = kind;
	b->arg = arg;
}

static bool draw_panel_fluent(const struct panel_state *st, cairo_t *cr, const char *name,
		double cx, double cy, double s, uint32_t color) {
	if (!st || !st->icons || !name || s <= 0.0)
		return false;
	double sc = st->app ? pui_app_scale(st->app) : 1.0;
	int px = (int)ceil(s * sc - 0.5);
	if (px < 8)
		px = 8;
	cairo_surface_t *ic = pui_icon_cache_get_builtin((struct pui_icon_cache *)st->icons,
		name, px, color);
	if (!ic)
		return false;
	int iw = cairo_image_surface_get_width(ic);
	int ih = cairo_image_surface_get_height(ic);
	if (iw <= 0 || ih <= 0)
		return false;
	double k = s / (double)(iw > ih ? iw : ih);
	double dw = iw * k, dh = ih * k;
	cairo_save(cr);
	cairo_translate(cr, cx - dw / 2.0, cy - dh / 2.0);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, ic, 0, 0);
	cairo_paint(cr);
	cairo_restore(cr);
	return true;
}

static void fill_tinted(cairo_t *cr, uint32_t color, double alpha) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void draw_card(struct panel_state *st, cairo_t *cr, int width, int height, double sc) {
	double radius = 12.0 * sc;
	bool glass_on = st->config.glass;
	if (glass_on) {
		pui_glass_sync(&st->glass, "polaris-panel", false);
		glass_on = st->glass.have_rect;
	}
	/* Rounded glass card: blurred wallpaper aligned with our layout origin,
	 * tinted with the theme background; opaque fallback when glass is off. */
	cairo_save(cr);
	pui_rrect(cr, 0, 0, width, height, radius);
	cairo_clip(cr);
	if (glass_on)
		pglass_fill(&st->glass.g, cr, st->glass.x, st->glass.y, 1.0,
			st->theme.bg, pglass_tint_alpha(0.72, st->config.glass_strength), true);
	else {
		pui_rgba(cr, st->theme.bg);
		cairo_paint(cr);
	}
	cairo_restore(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, 0.5 * sc, 0.5 * sc, width - sc, height - sc, radius);
	cairo_stroke(cr);
}

static void draw_button(cairo_t *cr, const struct panel_state *st, const char *font, double sc,
		int idx, double x, double y, double w, double h, const char *label,
		bool armed) {
	bool hover = st->hover == idx && !armed;
	double radius = 8.0 * sc;
	if (armed)
		fill_tinted(cr, st->theme.urgent, 0.24);
	else
		pui_rgba(cr, hover ? st->theme.selection : st->theme.bg_alt);
	pui_rrect(cr, x, y, w, h, radius);
	cairo_fill(cr);
	if (armed)
		pui_rgba(cr, st->theme.urgent);
	else if (hover)
		pui_rgba(cr, st->theme.accent);
	else
		pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, (hover || armed ? 1.4 : 1.0) * sc);
	pui_rrect(cr, x + 0.5 * sc, y + 0.5 * sc, w - sc, h - sc, radius);
	cairo_stroke(cr);
	pui_draw_text(cr, font, sc, label, x + 4.0 * sc, y, w - 8.0 * sc, h,
		armed ? st->theme.urgent : st->theme.fg, 1, true);
}

static void draw_tile(cairo_t *cr, const struct panel_state *st, const char *font, double sc,
		double x, double y, double w, double h, const char *label,
		const char *value, const char *sub) {
	double radius = 10.0 * sc;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, x, y, w, h, radius);
	cairo_fill(cr);
	double pad = 11.0 * sc;
	pui_draw_text(cr, font, sc * 0.85, label, x + pad, y + 8.0 * sc, w - 2.0 * pad, 18.0 * sc,
		st->theme.fg_dim, 0, true);
	pui_draw_text(cr, font, sc * 1.25, value, x + pad, y + 26.0 * sc, w - 2.0 * pad, 34.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 0.8, sub, x + pad, y + h - 26.0 * sc, w - 2.0 * pad, 18.0 * sc,
		st->theme.fg_dim, 0, true);
}

/* Toggle-card icons use the bundled Fluent UI set (Wi-Fi, Bluetooth, gauge);
 * the small vector drawing remains as a last-resort fallback. */
static void draw_toggle_icon(const struct panel_state *st, cairo_t *cr, double cx, double cy,
		double s, uint32_t color, int icon, int pp_idx) {
	const char *name = icon == 0 ? "wifi-4" : (icon == 1 ? "bluetooth" : "gauge");
	if (draw_panel_fluent(st, cr, name, cx, cy, s * 1.25, color))
		return;
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a);
	cairo_set_line_width(cr, 1.5);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	if (icon == 0) {
		double by = cy + s * 0.38;
		cairo_arc(cr, cx, by, s * 0.11, 0, 2.0 * PANEL_PI);
		cairo_fill(cr);
		for (int i = 0; i < 2; i++) {
			cairo_new_path(cr);
			cairo_arc(cr, cx, by, s * (0.42 + 0.24 * i), -PANEL_PI * 0.75, -PANEL_PI * 0.25);
			cairo_stroke(cr);
		}
	} else if (icon == 1) {
		double h = s * 0.5, w = s * 0.3;
		cairo_move_to(cr, cx, cy - h);
		cairo_line_to(cr, cx, cy + h);
		cairo_stroke(cr);
		cairo_move_to(cr, cx - w, cy - h * 0.5);
		cairo_line_to(cr, cx + w, cy + h * 0.5);
		cairo_line_to(cr, cx, cy + h);
		cairo_line_to(cr, cx, cy - h);
		cairo_line_to(cr, cx + w, cy - h * 0.5);
		cairo_stroke(cr);
	} else {
		double gy = cy + s * 0.2;
		cairo_arc(cr, cx, gy, s * 0.46, PANEL_PI * 1.12, PANEL_PI * 1.88);
		cairo_stroke(cr);
		double ang = pp_idx <= 0 ? PANEL_PI * 1.2 : (pp_idx >= 2 ? PANEL_PI * 1.8 : PANEL_PI * 1.5);
		cairo_move_to(cr, cx + cos(ang) * s * 0.08, gy + sin(ang) * s * 0.08);
		cairo_line_to(cr, cx + cos(ang) * s * 0.36, gy + sin(ang) * s * 0.36);
		cairo_stroke(cr);
		cairo_arc(cr, cx, gy, s * 0.09, 0, 2.0 * PANEL_PI);
		cairo_fill(cr);
	}
}

static void draw_toggle_card(cairo_t *cr, const struct panel_state *st, const char *font,
		double sc, int idx, double x, double y, double w, double h, const char *title,
		const char *value, bool active, bool known, int icon, int pp_idx) {
	bool hover = st->hover == idx;
	double radius = 10.0 * sc;
	if (active) {
		fill_tinted(cr, st->theme.selection, hover ? 1.0 : 0.85);
	} else {
		double r, g, b, a;
		ptheme_rgba(hover ? st->theme.selection : st->theme.bg_alt, &r, &g, &b, &a);
		cairo_set_source_rgba(cr, r, g, b, a);
	}
	pui_rrect(cr, x, y, w, h, radius);
	cairo_fill(cr);
	if (active || hover)
		pui_rgba(cr, st->theme.accent);
	else
		pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, (active || hover ? 1.5 : 1.0) * sc);
	pui_rrect(cr, x + 0.5 * sc, y + 0.5 * sc, w - sc, h - sc, radius);
	cairo_stroke(cr);
	double pad = 10.0 * sc;
	double icon_s = 12.0 * sc;
	double tx = x + pad + icon_s * 1.45;
	draw_toggle_icon(st, cr, x + pad + icon_s * 0.5, y + 15.0 * sc, icon_s,
		active ? st->theme.accent : st->theme.fg_dim, icon, pp_idx);
	pui_draw_text(cr, font, sc * 0.8, title, tx, y + 4.0 * sc, w - pad - (tx - x), 22.0 * sc,
		active ? st->theme.fg : st->theme.fg_dim, 0, true);
	pui_draw_text(cr, font, sc * 0.98, value, x + pad, y + 25.0 * sc, w - 2.0 * pad, 22.0 * sc,
		!known ? st->theme.fg_dim : st->theme.fg, 0, true);
}

static void draw_footer(struct panel_state *st, cairo_t *cr, const char *font, double sc,
		double x, double y, double w, double h, const char *confirm_label) {
	if (confirm_label && *confirm_label) {
		char line[128];
		snprintf(line, sizeof(line), "Click \"%s\" again to confirm", confirm_label);
		pui_draw_text(cr, font, sc, line, x, y, w - 96.0 * sc, h, st->theme.urgent, 0, true);
		pui_draw_text(cr, font, sc, "Esc closes", x + w - 96.0 * sc, y, 96.0 * sc, h,
			st->theme.fg_dim, 2, false);
		return;
	}
	if (st->msg[0]) {
		pui_draw_text(cr, font, sc, st->msg, x, y, w, h,
			st->msg_kind == 1 ? st->theme.urgent : st->theme.accent, 0, true);
		return;
	}
	pui_draw_text(cr, font, sc, "Power actions need a second click", x, y, w, h,
		st->theme.fg_dim, 0, true);
}

static void draw_slider(struct panel_state *st, cairo_t *cr, const char *font, double sc,
		double x, double y, double w, double h, int which, const char *label,
		int pct, bool known) {
	double label_w = 62.0 * sc;
	double value_w = 42.0 * sc;
	double track_x = x + label_w;
	double track_w = w - label_w - value_w;
	if (track_w < 20.0)
		track_w = 20.0;
	st->slider_x[which] = track_x;
	st->slider_w[which] = track_w;
	pui_draw_text(cr, font, sc * 0.88, label, x, y, label_w, h,
		st->theme.fg_dim, 0, true);
	char vbuf[16];
	if (!known)
		snprintf(vbuf, sizeof(vbuf), "--");
	else
		snprintf(vbuf, sizeof(vbuf), "%d%%", pct < 0 ? 0 : pct);
	pui_draw_text(cr, font, sc * 0.88, vbuf, x + w - value_w, y, value_w, h,
		known ? st->theme.fg : st->theme.fg_dim, 2, false);
	double cy = y + h / 2.0;
	double th = fmax(4.0 * sc, 4.0);
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, track_x, cy - th / 2.0, track_w, th, th / 2.0);
	cairo_fill(cr);
	double frac = known ? (double)(pct < 0 ? 0 : (pct > 100 ? 100 : pct)) / 100.0 : 0.0;
	if (frac > 0.0) {
		pui_rgba(cr, st->theme.accent);
		pui_rrect(cr, track_x, cy - th / 2.0, fmax(track_w * frac, th), th, th / 2.0);
		cairo_fill(cr);
	}
	double kx = track_x + track_w * frac;
	double kr = fmax(6.0 * sc, 5.0);
	pui_rgba(cr, st->theme.bg);
	cairo_arc(cr, kx, cy, kr + 1.5 * sc, 0, 2.0 * PANEL_PI);
	cairo_fill(cr);
	pui_rgba(cr, known ? st->theme.accent : st->theme.border);
	cairo_arc(cr, kx, cy, kr, 0, 2.0 * PANEL_PI);
	cairo_fill(cr);
	int idx = st->nbtns;
	add_button(st, which == 0 ? PB_SLIDER_VOL : PB_SLIDER_BRIGHT, which,
		track_x, y, track_w, h);
	if (st->hover == idx || st->drag_slider == which) {
		(void)idx;
	}
}

static void draw_quicksettings(struct panel_state *st, cairo_t *cr, int width, int height,
		double sc, const char *font) {
	double pad = 18.0 * sc;
	double inner = width - 2.0 * pad;

	/* Header. */
	pui_draw_text(cr, font, sc * 1.35, "Quick settings", pad, pad, inner - 60.0 * sc, 28.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 0.85, "Esc", width - pad - 60.0 * sc, pad, 60.0 * sc, 28.0 * sc,
		st->theme.fg_dim, 2, false);
	char when[96];
	snprintf(when, sizeof(when), "%s  \xe2\x80\xa2  %s", st->date_line, st->time_hm);
	pui_draw_text(cr, font, sc, when, pad, pad + 32.0 * sc, inner, 20.0 * sc,
		st->theme.fg_dim, 0, true);

	/* Status tiles. */
	double ty = pad + 62.0 * sc;
	double tile_h = 86.0 * sc;
	double gap = 8.0 * sc;
	double tile_w = (inner - 2.0 * gap) / 3.0;
	char vbuf[32], sbuf[64];
	if (st->vol_pct >= 0) {
		if (st->vol_muted)
			snprintf(vbuf, sizeof(vbuf), "Muted");
		else
			snprintf(vbuf, sizeof(vbuf), "%d%%", st->vol_pct);
		snprintf(sbuf, sizeof(sbuf), "%s", st->vol_muted ? "Audio muted" : "Audio output");
	} else {
		snprintf(vbuf, sizeof(vbuf), "--");
		snprintf(sbuf, sizeof(sbuf), "No audio");
	}
	draw_tile(cr, st, font, sc, pad, ty, tile_w, tile_h, "Volume", vbuf, sbuf);
	if (!st->net_known) {
		snprintf(vbuf, sizeof(vbuf), "Unknown");
		sbuf[0] = 0;
	} else if (st->net_up) {
		snprintf(vbuf, sizeof(vbuf), "Online");
		snprintf(sbuf, sizeof(sbuf), "%s %s", st->net_kind, st->net_iface);
	} else {
		snprintf(vbuf, sizeof(vbuf), "Offline");
		snprintf(sbuf, sizeof(sbuf), "No connection");
	}
	draw_tile(cr, st, font, sc, pad + tile_w + gap, ty, tile_w, tile_h, "Network", vbuf, sbuf);
	if (st->bat_ok) {
		snprintf(vbuf, sizeof(vbuf), "%d%%", st->bat_pct);
		snprintf(sbuf, sizeof(sbuf), "%s", st->bat_state);
	} else {
		snprintf(vbuf, sizeof(vbuf), "--");
		snprintf(sbuf, sizeof(sbuf), "No battery");
	}
	draw_tile(cr, st, font, sc, pad + 2.0 * (tile_w + gap), ty, tile_w, tile_h, "Battery", vbuf, sbuf);

	/* Toggle cards: Wi-Fi, Bluetooth, power mode. */
	double oy = ty + tile_h + 10.0 * sc;
	double oh = 52.0 * sc;
	double ow = (inner - 2.0 * gap) / 3.0;
	char wval[80], bval[32], pval[32];
	if (!st->wifi_known)
		snprintf(wval, sizeof(wval), "Unavailable");
	else if (!st->wifi_enabled)
		snprintf(wval, sizeof(wval), "Off");
	else if (st->wifi_ssid[0])
		snprintf(wval, sizeof(wval), "%s", st->wifi_ssid);
	else
		snprintf(wval, sizeof(wval), "On");
	if (!st->bt_known)
		snprintf(bval, sizeof(bval), "Unavailable");
	else
		snprintf(bval, sizeof(bval), "%s", st->bt_enabled ? "On" : "Off");
	if (!st->pp_known)
		snprintf(pval, sizeof(pval), "Unavailable");
	else
		snprintf(pval, sizeof(pval), "%s", power_profile_label(st->pp_cur));
	int pp_idx = 1;
	if (st->pp_known) {
		if (strcmp(st->pp_cur, "power-saver") == 0)
			pp_idx = 0;
		else if (strcmp(st->pp_cur, "performance") == 0)
			pp_idx = 2;
	}
	struct { int kind; const char *title; const char *value; bool active, known; int icon; } tog[3] = {
		{ PB_WIFI, "Wi-Fi", wval, st->wifi_known && st->wifi_enabled, st->wifi_known, 0 },
		{ PB_BT, "Bluetooth", bval, st->bt_known && st->bt_enabled, st->bt_known, 1 },
		{ PB_POWERPROF, "Power mode", pval, st->pp_known, st->pp_known, 2 },
	};
	for (int i = 0; i < 3; i++) {
		int idx = st->nbtns;
		double bx = pad + i * (ow + gap);
		add_button(st, tog[i].kind, i, bx, oy, ow, oh);
		draw_toggle_card(cr, st, font, sc, idx, bx, oy, ow, oh, tog[i].title, tog[i].value,
			tog[i].active, tog[i].known, tog[i].icon, pp_idx);
	}

	/* Real volume and brightness sliders (drag or click on the track). */
	double sy = oy + oh + 10.0 * sc;
	double sh = 28.0 * sc;
	draw_slider(st, cr, font, sc, pad, sy, inner, sh, 0, "Volume",
		st->vol_pct >= 0 ? st->vol_pct : 0, st->vol_pct >= 0);
	draw_slider(st, cr, font, sc, pad, sy + sh + 2.0 * sc, inner, sh, 1, "Brightness",
		st->bright_known ? st->bright_pct : 0, st->bright_known);

	/* Quick action buttons. The Clipboard button is opt-in and adds a second
	 * row only when quicksettings_clipboard is enabled. */
	bool clip_opt = st->config.quicksettings_clipboard;
	double qy = sy + 2.0 * sh + 14.0 * sc;
	double qh = 42.0 * sc;
	double qgap = 8.0 * sc;
	int qcols = clip_opt ? 2 : 3;
	double qw = (inner - (qcols - 1) * qgap) / qcols;
	struct { int kind; const char *label; } quick[4] = {
		{ PB_SHOWDESK, "Show desktop" },
		{ PB_SWITCH_CAL, "Calendar" },
		{ clip_opt ? PB_CLIPBOARD : PB_SETTINGS, clip_opt ? "Clipboard" : "Settings" },
		{ PB_SETTINGS, "Settings" },
	};
	int qn = clip_opt ? 4 : 3;
	for (int i = 0; i < qn; i++) {
		int idx = st->nbtns;
		int col = clip_opt ? i % 2 : i;
		int row = clip_opt ? i / 2 : 0;
		double bx = pad + col * (qw + qgap);
		double by = qy + row * (qh + qgap);
		add_button(st, quick[i].kind, 0, bx, by, qw, qh);
		draw_button(cr, st, font, sc, idx, bx, by, qw, qh, quick[i].label, false);
	}

	/* Power section. */
	double qh_total = clip_opt ? 2.0 * qh + qgap : qh;
	double py = qy + qh_total + 18.0 * sc;
	pui_draw_text(cr, font, sc * 0.85, "Power", pad, py, inner, 18.0 * sc,
		st->theme.fg_dim, 0, false);
	double ppy = py + 20.0 * sc;
	double ph = 44.0 * sc;
	double pgap = 8.0 * sc;
	int npow = (int)(sizeof(power_actions) / sizeof(power_actions[0]));
	double pw = (inner - (npow - 1) * pgap) / npow;
	const char *confirm_label = NULL;
	bool confirm_on = confirm_active(st);
	for (int i = 0; i < npow; i++) {
		bool armed = confirm_on && strcmp(st->confirm_action, power_actions[i].action) == 0;
		if (armed)
			confirm_label = power_actions[i].label;
		int idx = st->nbtns;
		double bx = pad + i * (pw + pgap);
		add_button(st, PB_POWER, i, bx, ppy, pw, ph);
		draw_button(cr, st, font, sc, idx, bx, ppy, pw, ph, power_actions[i].label, armed);
	}

	/* Footer. */
	double fy = height - pad - 26.0 * sc;
	draw_footer(st, cr, font, sc, pad, fy, inner, 26.0 * sc, confirm_label);
}

static void draw_taskbarsettings(struct panel_state *st, cairo_t *cr, int width, int height,
		double sc, const char *font) {
	(void)height;
	double pad = 18.0 * sc;
	double inner = width - 2.0 * pad;
	pui_draw_text(cr, font, sc * 1.35, "Taskbar settings", pad, pad, inner - 60.0 * sc, 28.0 * sc, st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 0.85, "Esc", width - pad - 60.0 * sc, pad, 60.0 * sc, 28.0 * sc, st->theme.fg_dim, 2, false);
	pui_draw_text(cr, font, sc * 0.85, "Bar only: icons stay sharp", pad, pad + 32.0 * sc, inner, 20.0 * sc, st->theme.fg_dim, 0, true);
	struct { const char *label; const char *sub; const char *val; } rows[2] = {
		{ "Length", "Fill shows the full bar; Fit shrinks to the items", st->config.bar_length_mode },
		{ "Background", "Only the bar background changes", st->config.bar_background },
	};
	const char *len_opts[3] = { "fill", "fit", "custom" };
	const char *bg_opts[3] = { "default", "oppaque", "translucent" };
	const char *len_lbl[3] = { "Fill", "Fit content", "Custom" };
	const char *bg_lbl[3] = { "Default", "Opaque", "Translucent" };
	double y = pad + 66.0 * sc;
	for (int r = 0; r < 2; r++) {
		pui_draw_text(cr, font, sc * 1.1, rows[r].label, pad, y, inner, 22.0 * sc, st->theme.fg, 0, true);
		pui_draw_text(cr, font, sc * 0.85, rows[r].sub, pad, y + 22.0 * sc, inner, 18.0 * sc, st->theme.fg_dim, 0, true);
		double oy = y + 46.0 * sc; double gap = 8.0 * sc; double ow = (inner - 2.0 * gap) / 3.0; double oh = 40.0 * sc;
		for (int i = 0; i < 3; i++) {
			bool active = strcmp(rows[r].val, r == 0 ? len_opts[i] : bg_opts[i]) == 0;
			int idx = st->nbtns;
			double bx = pad + i * (ow + gap);
			add_button(st, r == 0 ? PB_TASKBAR_LEN : PB_TASKBAR_BG, i, bx, oy, ow, oh);
			/* draw_button highlights only via armed; use value text instead */
			draw_button(cr, st, font, sc, idx, bx, oy, ow, oh, r == 0 ? len_lbl[i] : bg_lbl[i], active);
		}
		y = oy + oh + 18.0 * sc;
	}
	/* Extra panels row: toggle each non-primary edge (checkbox-style buttons). */
	pui_draw_text(cr, font, sc * 1.1, "Extra panels", pad, y, inner, 22.0 * sc, st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 0.85, "Add another bar on this screen (* = main edge)", pad, y + 22.0 * sc, inner, 18.0 * sc, st->theme.fg_dim, 0, true);
	{ double oy = y + 46.0 * sc; double gap2 = 8.0 * sc; double ow2 = (inner - 3.0 * gap2) / 4.0; double oh2 = 36.0 * sc; const char *edges[4] = { "bottom", "top", "left", "right" }; const char *elabel[4] = { "Bottom", "Top", "Left", "Right" }; for (int i = 0; i < 4; i++) { bool is_primary = strcmp(st->config.bar_position, edges[i])==0; bool on = false; if (!is_primary) { const char *q = st->config.bar_extra_edges; while (q && *q) { const char *c = strchr(q, ','); size_t len = c ? (size_t)(c-q) : strlen(q); while (len && (*q==' '||*q=='\t')) { q++; len--; } while (len && (q[len-1]==' '||q[len-1]=='\t')) len--; if (len==strlen(edges[i]) && strncmp(q, edges[i], len)==0) on = true; if (!c) break; q = c+1; } } int idx = st->nbtns; double bx = pad + i * (ow2 + gap2); add_button(st, PB_TASKBAR_EXTRA, i, bx, oy, ow2, oh2); char lbl[32]; if (is_primary) snprintf(lbl, sizeof(lbl), "%s*", elabel[i]); else snprintf(lbl, sizeof(lbl), "%s %s", elabel[i], on ? "on" : "off"); draw_button(cr, st, font, sc, idx, bx, oy, ow2, oh2, lbl, on); } y = oy + oh2 + 14.0 * sc; }
	pui_draw_text(cr, font, sc * 0.85, "Fit content only shortens the bar to its items.", pad, y, inner, 18.0 * sc, st->theme.fg_dim, 0, true);
	pui_draw_text(cr, font, sc * 0.85, "Custom uses the existing bar_length value.", pad, y + 20.0 * sc, inner, 18.0 * sc, st->theme.fg_dim, 0, true);
}
static void draw_x_glyph(cairo_t *cr, double cx, double cy, double s, uint32_t color, double sc) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a);
	cairo_set_line_width(cr, fmax(1.2 * sc, 1.1));
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_move_to(cr, cx - s, cy - s);
	cairo_line_to(cr, cx + s, cy + s);
	cairo_move_to(cr, cx + s, cy - s);
	cairo_line_to(cr, cx - s, cy + s);
	cairo_stroke(cr);
}

static void draw_notifications(struct panel_state *st, cairo_t *cr, int width, int height,
		double sc, const char *font) {
	double pad = 18.0 * sc;
	double inner = width - 2.0 * pad;

	/* Header. */
	pui_draw_text(cr, font, sc * 1.35, "Notifications", pad, pad, inner - 60.0 * sc, 28.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 0.85, "Esc", width - pad - 60.0 * sc, pad, 60.0 * sc, 28.0 * sc,
		st->theme.fg_dim, 2, false);

	/* Do Not Disturb toggle. */
	double hy = pad + 34.0 * sc;
	double dh = 30.0 * sc;
	double dw = 178.0 * sc;
	int didx = st->nbtns;
	add_button(st, PB_NOTIF_DND, 0, pad, hy, dw, dh);
	bool dhov = st->hover == didx;
	if (st->dnd)
		fill_tinted(cr, st->theme.selection, dhov ? 1.0 : 0.85);
	else
		pui_rgba(cr, dhov ? st->theme.selection : st->theme.bg_alt);
	pui_rrect(cr, pad, hy, dw, dh, 8.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->dnd ? st->theme.accent : st->theme.border);
	cairo_set_line_width(cr, (st->dnd ? 1.5 : 1.0) * sc);
	pui_rrect(cr, pad + 0.5 * sc, hy + 0.5 * sc, dw - sc, dh - sc, 8.0 * sc);
	cairo_stroke(cr);
	char dnd_label[64];
	snprintf(dnd_label, sizeof(dnd_label), "Do Not Disturb: %s", st->dnd ? "On" : "Off");
	pui_draw_text(cr, font, sc * 0.85, dnd_label, pad + 8.0 * sc, hy, dw - 16.0 * sc, dh,
		st->dnd ? st->theme.accent : st->theme.fg, 1, true);
	char cbuf[48];
	if (st->nnotif > 0)
		snprintf(cbuf, sizeof(cbuf), "%d unread", st->nnotif);
	else
		snprintf(cbuf, sizeof(cbuf), "All caught up");
	pui_draw_text(cr, font, sc * 0.85, cbuf, pad + dw + 10.0 * sc, hy,
		inner - dw - 10.0 * sc, dh, st->theme.fg_dim, 2, false);

	/* List area and footer. */
	double list_y = hy + dh + 10.0 * sc;
	double footer_h = 40.0 * sc;
	double footer_y = height - pad - footer_h;
	double list_bottom = footer_y - 8.0 * sc;
	if (st->nnotif <= 0) {
		double mid = (list_y + list_bottom) / 2.0;
		pui_draw_text(cr, font, sc * 1.1, "No notifications", pad, mid - 22.0 * sc,
			inner, 26.0 * sc, st->theme.fg, 1, true);
		pui_draw_text(cr, font, sc * 0.85, "You are all caught up", pad, mid + 4.0 * sc,
			inner, 22.0 * sc, st->theme.fg_dim, 1, true);
	} else {
		/* Order entries grouped by app while keeping arrival order within a group. */
		int order[P_MAX_NOTIF];
		int no = 0;
		bool seen[P_MAX_NOTIF] = { 0 };
		for (int i = 0; i < st->nnotif; i++) {
			if (seen[i])
				continue;
			seen[i] = true;
			order[no++] = i;
			for (int j = i + 1; j < st->nnotif; j++) {
				if (!seen[j] && strcasecmp(st->notifs[j].app, st->notifs[i].app) == 0) {
					seen[j] = true;
					order[no++] = j;
				}
			}
		}
		double y = list_y;
		double card_h = 48.0 * sc;
		double card_gap = 5.0 * sc;
		int drawn = 0;
		for (int k = 0; k < no; k++) {
			int kk = order[k];
			bool new_group = (k == 0) ||
				strcasecmp(st->notifs[kk].app, st->notifs[order[k - 1]].app) != 0;
			double head_h = new_group ? 20.0 * sc : 0.0;
			double need = head_h + card_h + card_gap;
			if (y + need > list_bottom) {
				if (new_group && y + head_h > list_bottom)
					break;
				break;
			}
			if (new_group) {
				int gcount = 0;
				for (int m = k; m < no; m++) {
					if (strcasecmp(st->notifs[order[m]].app, st->notifs[kk].app) != 0)
						break;
					gcount++;
				}
				char head[128];
				snprintf(head, sizeof(head), "%s  \xe2\x80\xa2  %d",
					st->notifs[kk].app[0] ? st->notifs[kk].app : "Other", gcount);
				pui_draw_text(cr, font, sc * 0.8, head, pad + 2.0 * sc, y,
					inner - 4.0 * sc, head_h, st->theme.fg_dim, 0, true);
				y += head_h;
			}
			/* Card. */
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, pad, y, inner, card_h, 9.0 * sc);
			cairo_fill(cr);
			if (st->notifs[kk].urgency >= 2) {
				pui_rgba(cr, st->theme.urgent);
				pui_rrect(cr, pad, y + 8.0 * sc, 3.0 * sc, card_h - 16.0 * sc, 1.5 * sc);
				cairo_fill(cr);
			}
			double dbw = 26.0 * sc, dbh = 26.0 * sc;
			double dbx = pad + inner - dbw - 7.0 * sc;
			double dby = y + (card_h - dbh) / 2.0;
			double txt_x = pad + 11.0 * sc;
			double txt_w = dbx - txt_x - 6.0 * sc;
			const char *title = st->notifs[kk].title[0] ? st->notifs[kk].title : "(notification)";
			if (st->notifs[kk].body[0]) {
				pui_draw_text(cr, font, sc * 0.94, title, txt_x, y + 5.0 * sc,
					txt_w, 20.0 * sc, st->theme.fg, 0, true);
				pui_draw_text(cr, font, sc * 0.8, st->notifs[kk].body, txt_x, y + 24.0 * sc,
					txt_w, 19.0 * sc, st->theme.fg_dim, 0, true);
			} else {
				pui_draw_text(cr, font, sc * 0.94, title, txt_x, y + (card_h - 22.0 * sc) / 2.0,
					txt_w, 22.0 * sc, st->theme.fg, 0, true);
			}
			int xidx = st->nbtns;
			add_button(st, PB_NOTIF_DISMISS, kk, dbx, dby, dbw, dbh);
			bool xhov = st->hover == xidx;
			if (xhov) {
				pui_rgba(cr, st->theme.selection);
				pui_rrect(cr, dbx, dby, dbw, dbh, 6.0 * sc);
				cairo_fill(cr);
			}
			draw_x_glyph(cr, dbx + dbw / 2.0, dby + dbh / 2.0, 5.5 * sc,
				xhov ? st->theme.urgent : st->theme.fg_dim, sc);
			y += card_h + card_gap;
			drawn++;
		}
		if (drawn < no) {
			char more[48];
			snprintf(more, sizeof(more), "\xe2\x80\xa6 and %d more", no - drawn);
			pui_draw_text(cr, font, sc * 0.8, more, pad, list_bottom - 16.0 * sc,
				inner, 16.0 * sc, st->theme.fg_dim, 2, false);
		}
	}

	/* Clear all. */
	int cidx = st->nbtns;
	add_button(st, PB_NOTIF_CLEAR, 0, pad, footer_y, inner, footer_h);
	draw_button(cr, st, font, sc, cidx, pad, footer_y, inner, footer_h, "Clear all",
		st->nnotif <= 0);
	if (st->msg[0]) {
		pui_draw_text(cr, font, sc * 0.8, st->msg, pad, footer_y - 20.0 * sc,
			inner, 18.0 * sc, st->msg_kind == 1 ? st->theme.urgent : st->theme.accent,
			2, true);
	}
}

static int days_in_month(int year, int month) {
	static const int dm[12] = { 31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31 };
	if (month < 0 || month > 11)
		return 30;
	if (month == 1) {
		bool leap = (year % 4 == 0 && year % 100 != 0) || (year % 400 == 0);
		return 28 + (leap ? 1 : 0);
	}
	return dm[month];
}

static void draw_calendar(struct panel_state *st, cairo_t *cr, int width, int height,
		double sc, const char *font) {
	static const char *months[12] = {
		"January", "February", "March", "April", "May", "June",
		"July", "August", "September", "October", "November", "December",
	};
	static const char *wdays[7] = { "Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun" };
	double pad = 18.0 * sc;
	double inner = width - 2.0 * pad;

	time_t t = time(NULL);
	struct tm now;
	localtime_r(&t, &now);

	/* Header: month title and current time. */
	char title[64];
	snprintf(title, sizeof(title), "%s %d", months[st->view_month], st->view_year);
	pui_draw_text(cr, font, sc * 1.35, title, pad, pad, inner - 90.0 * sc, 30.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, font, sc * 1.35, st->time_hm, width - pad - 90.0 * sc, pad, 90.0 * sc, 30.0 * sc,
		st->theme.accent, 2, false);

	/* Month navigation: < Today >. */
	double ny = pad + 40.0 * sc;
	double nh = 28.0 * sc;
	int idx = st->nbtns;
	add_button(st, PB_PREV, 0, pad, ny, 30.0 * sc, nh);
	draw_button(cr, st, font, sc, idx, pad, ny, 30.0 * sc, nh, "<", false);
	idx = st->nbtns;
	add_button(st, PB_TODAY, 0, pad + 36.0 * sc, ny, 56.0 * sc, nh);
	draw_button(cr, st, font, sc, idx, pad + 36.0 * sc, ny, 56.0 * sc, nh, "Today", false);
	idx = st->nbtns;
	add_button(st, PB_NEXT, 0, pad + 98.0 * sc, ny, 30.0 * sc, nh);
	draw_button(cr, st, font, sc, idx, pad + 98.0 * sc, ny, 30.0 * sc, nh, ">", false);
	pui_draw_text(cr, font, sc * 0.85, "Esc", width - pad - 50.0 * sc, ny, 50.0 * sc, nh,
		st->theme.fg_dim, 2, false);

	/* Weekday header. */
	double wy = pad + 78.0 * sc;
	double cell_w = inner / 7.0;
	for (int c = 0; c < 7; c++) {
		pui_draw_text(cr, font, sc * 0.85, wdays[c], pad + c * cell_w, wy, cell_w, 22.0 * sc,
			st->theme.fg_dim, 1, false);
	}

	/* Month grid. */
	struct tm first;
	memset(&first, 0, sizeof(first));
	first.tm_year = st->view_year - 1900;
	first.tm_mon = st->view_month;
	first.tm_mday = 1;
	first.tm_hour = 12;
	first.tm_isdst = -1;
	mktime(&first);
	int start_col = (first.tm_wday + 6) % 7; /* Monday first */
	int ndays = days_in_month(st->view_year, st->view_month);

	double footer_h = 42.0 * sc;
	double footer_y = height - pad - footer_h;
	double grid_top = wy + 28.0 * sc;
	double grid_bottom = footer_y - 10.0 * sc;
	double row_h = (grid_bottom - grid_top) / 6.0;
	if (row_h < 20.0 * sc)
		row_h = 20.0 * sc;
	bool is_current_month = (st->view_year == now.tm_year + 1900 &&
		st->view_month == now.tm_mon);
	for (int d = 1; d <= ndays; d++) {
		int pos = start_col + d - 1;
		int row = pos / 7;
		int col = pos % 7;
		if (row >= 6)
			break;
		double cx = pad + col * cell_w;
		double cy = grid_top + row * row_h;
		bool is_today = is_current_month && d == now.tm_mday;
		if (is_today) {
			double rad = fmin(cell_w, row_h) * 0.40;
			double ccx = cx + cell_w / 2.0;
			double ccy = cy + row_h / 2.0;
			pui_rgba(cr, st->theme.accent);
			cairo_arc(cr, ccx, ccy, rad, 0, 6.283185307179586);
			cairo_fill(cr);
			char num[16];
			snprintf(num, sizeof(num), "%d", d);
			pui_draw_text(cr, font, sc, num, cx, cy, cell_w, row_h, st->theme.bg, 1, false);
		} else {
			char num[16];
			snprintf(num, sizeof(num), "%d", d);
			bool weekend = (col >= 5);
			pui_draw_text(cr, font, sc, num, cx, cy, cell_w, row_h,
				weekend ? st->theme.fg_dim : st->theme.fg, 1, false);
		}
	}

	/* Footer buttons. */
	double fgap = 8.0 * sc;
	double fw = (inner - fgap) / 2.0;
	idx = st->nbtns;
	add_button(st, PB_SWITCH_QS, 0, pad, footer_y, fw, footer_h);
	draw_button(cr, st, font, sc, idx, pad, footer_y, fw, footer_h, "Quick settings", false);
	idx = st->nbtns;
	add_button(st, PB_SETTINGS, 0, pad + fw + fgap, footer_y, fw, footer_h);
	draw_button(cr, st, font, sc, idx, pad + fw + fgap, footer_y, fw, footer_h, "Settings", false);
}

static void draw_panel(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct panel_state *st = user;
	if (width <= 0 || height <= 0)
		return;
	/* Layout the whole frame before painting. Button order is deterministic for a
	 * given mode, so the persistent hover index stays valid; clamp it if the layout
	 * ever shrinks. */
	st->nbtns = 0;
	double sc = ui_scale_of(st);
	const char *font = st->config.font[0] ? st->config.font : "Sans 10";
	draw_card(st, cr, width, height, sc);
	if (st->calendar)
		draw_calendar(st, cr, width, height, sc, font);
	else if (st->notifications)
		draw_notifications(st, cr, width, height, sc, font);
	else if (st->taskbarsettings)
		draw_taskbarsettings(st, cr, width, height, sc, font);
	else
		draw_quicksettings(st, cr, width, height, sc, font);
	if (st->hover >= st->nbtns)
		st->hover = -1;
}

/* ------------------------------------------------------------------ input */

static int button_at(const struct panel_state *st, double px, double py) {
	for (int i = st->nbtns - 1; i >= 0; i--) {
		const struct panel_btn *b = &st->btns[i];
		if (px >= b->x && px < b->x + b->w && py >= b->y && py < b->y + b->h)
			return i;
	}
	return -1;
}

static void clear_confirm(struct panel_state *st) {
	st->confirm_action[0] = 0;
	st->confirm_until = 0;
}

static void power_press(struct panel_state *st, int arg) {
	if (arg < 0 || arg >= (int)(sizeof(power_actions) / sizeof(power_actions[0])))
		return;
	const char *act = power_actions[arg].action;
	const char *label = power_actions[arg].label;
	if (confirm_active(st) && strcmp(st->confirm_action, act) == 0) {
		char line[64];
		snprintf(line, sizeof(line), "power %s --yes", act);
		bool ok = panel_ipc(line);
		clear_confirm(st);
		if (!ok) {
			set_msg(st, 1, "No compositor reachable for %s", label);
			pui_app_request_redraw(st->app);
			return;
		}
		st->msg[0] = 0;
		pui_app_quit(st->app);
		return;
	}
	snprintf(st->confirm_action, sizeof(st->confirm_action), "%s", act);
	st->confirm_until = now_ms() + 5000;
	st->msg[0] = 0;
	pui_app_request_redraw(st->app);
}

static void shift_month(struct panel_state *st, int delta) {
	int m = st->view_month + delta;
	int y = st->view_year;
	while (m < 0) {
		m += 12;
		y--;
	}
	while (m > 11) {
		m -= 12;
		y++;
	}
	if (y < 1970)
		y = 1970;
	if (y > 2200)
		y = 2200;
	st->view_month = m;
	st->view_year = y;
}

static void toggle_wifi(struct panel_state *st) {
	if (!st->wifi_known) {
		set_msg(st, 1, "Wi-Fi unavailable (nmcli / NetworkManager)");
		pui_app_request_redraw(st->app);
		return;
	}
	const char *arg = st->wifi_enabled ? "off" : "on";
	char out[1024];
	bool ok = run_cmd(out, sizeof(out), 3000, "nmcli", "radio", "wifi", arg, NULL);
	refresh_wifi(st);
	st->next_toggle_at = now_ms() + 30000;
	if (ok)
		set_msg(st, 0, st->wifi_known && st->wifi_enabled ? "Wi-Fi on" : "Wi-Fi off");
	else
		set_msg(st, 1, "Wi-Fi toggle failed");
	pui_app_request_redraw(st->app);
}

static void toggle_bluetooth(struct panel_state *st) {
	if (!st->bt_known) {
		set_msg(st, 1, "Bluetooth unavailable (bluetoothctl / BlueZ)");
		pui_app_request_redraw(st->app);
		return;
	}
	const char *arg = st->bt_enabled ? "off" : "on";
	char out[1024];
	bool ok = run_cmd(out, sizeof(out), 3000, "bluetoothctl", "power", arg, NULL);
	refresh_bluetooth(st);
	st->next_toggle_at = now_ms() + 30000;
	if (ok)
		set_msg(st, 0, st->bt_known && st->bt_enabled ? "Bluetooth on" : "Bluetooth off");
	else
		set_msg(st, 1, "Bluetooth toggle failed");
	pui_app_request_redraw(st->app);
}

static void cycle_powerprof(struct panel_state *st) {
	if (!st->pp_known) {
		set_msg(st, 1, "Power profiles unavailable (powerprofilesctl)");
		pui_app_request_redraw(st->app);
		return;
	}
	if (st->pp_count <= 1) {
		set_msg(st, 0, "Only one power mode available");
		pui_app_request_redraw(st->app);
		return;
	}
	int cur = 0;
	for (int i = 0; i < st->pp_count; i++) {
		if (strcmp(st->pp_list[i], st->pp_cur) == 0) {
			cur = i;
			break;
		}
	}
	const char *next = st->pp_list[(cur + 1) % st->pp_count];
	char out[1024];
	bool ok = run_cmd(out, sizeof(out), 3000, "powerprofilesctl", "set", next, NULL);
	refresh_powerprof(st);
	st->next_toggle_at = now_ms() + 30000;
	if (ok) {
		char msg[64];
		snprintf(msg, sizeof(msg), "Power mode: %s",
			power_profile_label(st->pp_cur[0] ? st->pp_cur : next));
		set_msg(st, 0, "%s", msg);
	} else {
		set_msg(st, 1, "Power mode change failed");
	}
	pui_app_request_redraw(st->app);
}

static void activate_button(struct panel_state *st, int idx) {
	if (idx < 0 || idx >= st->nbtns)
		return;
	struct panel_btn b = st->btns[idx];
	switch (b.kind) {
	case PB_SETTINGS:
		clear_confirm(st);
		panel_ipc("spawn polaris-settings");
		pui_app_quit(st->app);
		break;
	case PB_CLIPBOARD:
		clear_confirm(st);
		if (panel_ipc("clipboard-show")) {
			pui_app_quit(st->app);
		} else {
			set_msg(st, 1, "Clipboard unavailable");
			pui_app_request_redraw(st->app);
		}
		break;
	case PB_SHOWDESK:
		clear_confirm(st);
		if (panel_ipc("showdesktop"))
			set_msg(st, 0, "Show desktop toggled");
		else
			set_msg(st, 1, "No compositor reachable");
		pui_app_request_redraw(st->app);
		break;
	case PB_SWITCH_CAL:
		clear_confirm(st);
		panel_ipc("panel calendar");
		pui_app_quit(st->app);
		break;
	case PB_SWITCH_QS:
		clear_confirm(st);
		panel_ipc("panel quicksettings");
		pui_app_quit(st->app);
		break;
	case PB_POWER:
		power_press(st, b.arg);
		break;
	case PB_WIFI:
		clear_confirm(st);
		toggle_wifi(st);
		break;
	case PB_BT:
		clear_confirm(st);
		toggle_bluetooth(st);
		break;
	case PB_POWERPROF:
		clear_confirm(st);
		cycle_powerprof(st);
		break;
	case PB_NOTIF_DISMISS: {
		clear_confirm(st);
		if (b.arg < 0 || b.arg >= st->nnotif)
			break;
		uint64_t id = st->notifs[b.arg].id;
		char line[64];
		snprintf(line, sizeof(line), "notifications-dismiss %llu",
			(unsigned long long)id);
		bool ok = panel_ipc(line);
		refresh_notifications(st);
		if (!ok)
			set_msg(st, 1, "Could not dismiss notification");
		else
			st->msg[0] = 0;
		pui_app_request_redraw(st->app);
		break;
	}
	case PB_NOTIF_CLEAR:
		clear_confirm(st);
		if (panel_ipc("notifications-clear")) {
			set_msg(st, 0, "Notifications cleared");
		} else {
			set_msg(st, 1, "No compositor reachable");
		}
		refresh_notifications(st);
		pui_app_request_redraw(st->app);
		break;
	case PB_NOTIF_DND: {
		clear_confirm(st);
		const char *v = st->dnd ? "off" : "on";
		char line[64];
		snprintf(line, sizeof(line), "set-config notifications_dnd %s", v);
		bool ok = panel_ipc(line);
		if (ok)
			pconfig_apply_kv(&st->config, "notifications_dnd", v);
		refresh_notifications(st);
		set_msg(st, ok ? 0 : 1, ok ? (st->dnd ? "Do Not Disturb on" : "Do Not Disturb off")
			: "No compositor reachable");
		pui_app_request_redraw(st->app);
		break;
	}
	case PB_TASKBAR_LEN: {
		clear_confirm(st);
		static const char *vals[3] = { "fill", "fit", "custom" };
		if (b.arg < 0 || b.arg > 2) break;
		char line[64]; snprintf(line, sizeof(line), "set-config bar_length_mode %s", vals[b.arg]);
		bool ok = panel_ipc(line);
		if (ok) { pconfig_apply_kv(&st->config, "bar_length_mode", vals[b.arg]); if (b.arg == 0) { panel_ipc("set-config bar_length 0"); pconfig_apply_kv(&st->config, "bar_length", "0"); } if (b.arg == 2 && st->config.bar_length <= 0) { panel_ipc("set-config bar_length 600"); pconfig_apply_kv(&st->config, "bar_length", "600"); } }
		set_msg(st, ok ? 0 : 1, ok ? "Bar length updated" : "No compositor reachable");
		pui_app_request_redraw(st->app); break;
	}
	case PB_TASKBAR_BG: {
		clear_confirm(st);
		static const char *vals[3] = { "default", "opaque", "translucent" };
		if (b.arg < 0 || b.arg > 2) break;
		char line[64]; snprintf(line, sizeof(line), "set-config bar_background %s", vals[b.arg]);
		bool ok = panel_ipc(line);
		if (ok) pconfig_apply_kv(&st->config, "bar_background", vals[b.arg]);
		set_msg(st, ok ? 0 : 1, ok ? "Bar background updated" : "No compositor reachable");
		pui_app_request_redraw(st->app); break;
	}
	case PB_TASKBAR_EXTRA: {
		clear_confirm(st);
		static const char *edges[4] = { "bottom", "top", "left", "right" };
		if (b.arg < 0 || b.arg > 3) break;
		if (strcmp(edges[b.arg], st->config.bar_position)==0) break; /* primary cannot toggle */
		char cleaned[24]; cleaned[0]=0; bool has=false; const char *q = st->config.bar_extra_edges;
		while (q && *q) { const char *c = strchr(q, ','); size_t len = c ? (size_t)(c-q) : strlen(q); while (len && (*q==' '||*q=='\t')) { q++; len--; } while (len && (q[len-1]==' '||q[len-1]=='\t')) len--; char tmp[8]; if (len && len < sizeof(tmp)) { memcpy(tmp, q, len); tmp[len]=0; if (strcmp(tmp, edges[b.arg])==0) has=true; else { if (cleaned[0]) strncat(cleaned, ",", sizeof(cleaned)-strlen(cleaned)-1); strncat(cleaned, tmp, sizeof(cleaned)-strlen(cleaned)-1); } } if (!c) break; q=c+1; }
		if (!has) { if (cleaned[0]) strncat(cleaned, ",", sizeof(cleaned)-strlen(cleaned)-1); strncat(cleaned, edges[b.arg], sizeof(cleaned)-strlen(cleaned)-1); }
		if (cleaned[0]==0) cleaned[0]=0;
		char line[96]; snprintf(line, sizeof(line), "set-config bar_extra_edges %s", cleaned[0] ? cleaned : "none");
		/* "none" is not a valid edge - use empty via direct ipc with trailing space handled by compositor? send off sentinel: use cleaned or remove last */
		bool ok;
		if (!cleaned[0]) { ok = panel_ipc("set-config bar_extra_edges "); if (!ok) ok = panel_ipc("set-config bar_extra_edges none"); }
		else ok = panel_ipc(line);
		/* Normalize: if we sent none, treat as empty locally */
		if (ok) pconfig_apply_kv(&st->config, "bar_extra_edges", cleaned[0] ? cleaned : "");
		else { /* try alternate empty form */ ok = panel_ipc("set-config bar_extra_edges off"); if (ok) pconfig_apply_kv(&st->config, "bar_extra_edges", ""); }
		set_msg(st, ok ? 0 : 1, ok ? "Extra panels updated" : "No compositor reachable");
		pui_app_request_redraw(st->app); break;
	}
	case PB_PREV:
		clear_confirm(st);
		shift_month(st, -1);
		pui_app_request_redraw(st->app);
		break;
	case PB_NEXT:
		clear_confirm(st);
		shift_month(st, 1);
		pui_app_request_redraw(st->app);
		break;
	case PB_TODAY: {
		clear_confirm(st);
		time_t t = time(NULL);
		struct tm tmv;
		localtime_r(&t, &tmv);
		st->view_year = tmv.tm_year + 1900;
		st->view_month = tmv.tm_mon;
		pui_app_request_redraw(st->app);
		break;
	}
	default:
		break;
	}
}

static void panel_pointer_motion(struct pui_app *app, double px, double py, void *user) {
	(void)app;
	struct panel_state *st = user;
	if (st->drag_slider >= 0) {
		slider_apply_at(st, st->drag_slider, px);
		return;
	}
	int idx = button_at(st, px, py);
	if (idx != st->hover) {
		st->hover = idx;
		pui_app_request_redraw(st->app);
	}
}

static void panel_pointer_leave(struct pui_app *app, void *user) {
	struct panel_state *st = user;
	if (st->hover != -1) {
		st->hover = -1;
		pui_app_request_redraw(app);
	}
}

static void panel_pointer_button(struct pui_app *app, double px, double py,
		uint32_t button, bool pressed, void *user) {
	(void)app;
	struct panel_state *st = user;
	if (button == BTN_LEFT && !pressed) {
		if (st->drag_slider >= 0) {
			slider_apply_at(st, st->drag_slider, px);
			st->drag_slider = -1;
		}
		return;
	}
	if (!pressed || button != BTN_LEFT)
		return;
	int idx = button_at(st, px, py);
	if (idx < 0)
		return;
	if (st->btns[idx].kind == PB_SLIDER_VOL || st->btns[idx].kind == PB_SLIDER_BRIGHT) {
		clear_confirm(st);
		st->drag_slider = st->btns[idx].kind == PB_SLIDER_VOL ? 0 : 1;
		slider_apply_at(st, st->drag_slider, px);
		return;
	}
	activate_button(st, idx);
}

static void panel_key(struct pui_app *app, xkb_keysym_t sym, const char *text,
		uint32_t mods, bool pressed, void *user) {
	(void)text;
	(void)mods;
	(void)app;
	struct panel_state *st = user;
	if (!pressed || sym != XKB_KEY_Escape)
		return;
	if (confirm_active(st)) {
		clear_confirm(st);
		set_msg(st, 0, "Cancelled");
		pui_app_request_redraw(st->app);
		return;
	}
	pui_app_quit(st->app);
}

static void panel_configure(struct pui_app *app, int width, int height, void *user) {
	(void)app;
	(void)width;
	(void)height;
	struct panel_state *st = user;
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void panel_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static const struct pui_callbacks panel_callbacks = {
	.draw = draw_panel,
	.pointer_motion = panel_pointer_motion,
	.pointer_button = panel_pointer_button,
	.pointer_leave = panel_pointer_leave,
	.key = panel_key,
	.configure = panel_configure,
	.closed = panel_closed,
};

/* ------------------------------------------------------------------ main */

int main(int argc, char **argv) {
	const char *mode = "quicksettings";
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-panel %s\n", POLARIS_VERSION);
			return 0;
		} else if (strcmp(argv[i], "--mode") == 0 && i + 1 < argc) {
			mode = argv[++i];
		} else if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
			printf("Usage: polaris-panel [--mode quicksettings|calendar|notifications|taskbarsettings] [--version]\n");
			return 0;
		}
	}
	struct panel_state *st = xcalloc(1, sizeof(*st));
	st->icons = pui_icon_cache_create();
	if (!st)
		return 1;
	st->hover = -1;
	st->drag_slider = -1;
	st->pending_slider = -1;
	st->calendar = strcmp(mode, "calendar") == 0;
	st->notifications = strcmp(mode, "notifications") == 0;
	st->taskbarsettings = strcmp(mode, "taskbarsettings") == 0;
	char *dir = polaris_config_dir();
	char *path = dir ? path_join(dir, "config") : NULL;
	pconfig_defaults(&st->config);
	if (path)
		pconfig_load(&st->config, path);
	free(path);
	free(dir);
	ptheme_load_config(&st->theme, &st->config);

	time_t tnow = time(NULL);
	struct tm tmv;
	localtime_r(&tnow, &tmv);
	st->view_year = tmv.tm_year + 1900;
	st->view_month = tmv.tm_mon;
	refresh_time(st);
	/* External probes (wpctl, nmcli, bluetoothctl) run on the first loop pass,
	 * after the window has mapped, so they never delay the panel appearing. */
	st->next_status_at = 0;
	st->next_toggle_at = (!st->calendar && !st->notifications && !st->taskbarsettings) ? 0 : INT64_MAX;
	if (st->notifications)
		refresh_notifications(st);
	st->next_notif_at = st->notifications ? now_ms() + 1500 : INT64_MAX;

	double sc = ui_scale_of(st);
	st->pref_w = (int)lround(380.0 * sc);
	double logical_h = 490.0;
	if (st->taskbarsettings) {
		logical_h = 470.0;
	} else if (st->calendar) {
		logical_h = 430.0;
	} else if (st->notifications) {
		if (st->nnotif == 0) {
			logical_h = 300.0;
		} else {
			int uniq = 0;
			bool seen[P_MAX_NOTIF] = { 0 };
			for (int i = 0; i < st->nnotif; i++) {
				if (seen[i])
					continue;
				seen[i] = true;
				uniq++;
				for (int j = i + 1; j < st->nnotif; j++)
					if (!seen[j] && strcasecmp(st->notifs[j].app, st->notifs[i].app) == 0)
						seen[j] = true;
			}
			logical_h = 168.0 + st->nnotif * 53.0 + uniq * 20.0;
			if (logical_h < 300.0)
				logical_h = 300.0;
			if (logical_h > 640.0)
				logical_h = 640.0;
		}
	} else if (st->config.quicksettings_clipboard) {
		logical_h += 50.0; /* second quick-action row for the opt-in Clipboard button */
	}
	st->pref_h = (int)lround(logical_h * sc);
	const char *wtitle = st->calendar ? "Polaris Calendar" :
		(st->notifications ? "Polaris Notifications" : (st->taskbarsettings ? "Polaris Taskbar Settings" : "Polaris Quick Settings"));
	st->app = pui_app_create("polaris-panel", wtitle,
		st->pref_w, st->pref_h, &panel_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-panel: cannot create Wayland window");
		free(st);
		return 1;
	}
	pui_app_request_redraw(st->app);
	/* Pump the Wayland connection until the compositor has configured and
	 * mapped us; only then do the slower status/toggle probes. */
	for (int i = 0; i < 20 && !pui_app_configured(st->app); i++) {
		if (pui_app_iterate(st->app, 5) < 0)
			break;
	}
	if (!pui_app_should_quit(st->app))
		pui_app_iterate(st->app, 1);
	signal(SIGPIPE, SIG_IGN);
	while (!pui_app_should_quit(st->app)) {
		int64_t now = now_ms();
		bool redraw = false;
		if (st->confirm_action[0] && now >= st->confirm_until) {
			clear_confirm(st);
			redraw = true;
		}
		if (st->msg[0] && now >= st->msg_until) {
			st->msg[0] = 0;
			redraw = true;
		}
		if (time(NULL) != st->last_time) {
			refresh_time(st);
			redraw = true;
		}
		if (now >= st->next_status_at) {
			refresh_status(st);
			st->next_status_at = now + 5000;
			redraw = true;
		}
		if (!st->calendar && !st->notifications && !st->taskbarsettings && now >= st->next_toggle_at) {
			refresh_toggles(st);
			st->next_toggle_at = now + 30000;
			redraw = true;
		}
		if (st->notifications && now >= st->next_notif_at) {
			refresh_notifications(st);
			st->next_notif_at = now + 1500;
			redraw = true;
		}
		slider_flush(st, now);
		now = now_ms();
		int64_t timeout = 1000 - (now % 1000);
		int64_t status_in = st->next_status_at - now;
		if (status_in < timeout)
			timeout = status_in;
		int64_t toggle_in = st->next_toggle_at - now;
		if (toggle_in < timeout)
			timeout = toggle_in;
		int64_t notif_in = st->next_notif_at - now;
		if (notif_in < timeout)
			timeout = notif_in;
		if (st->pending_slider >= 0) {
			int64_t sin = st->next_slider_at - now;
			if (sin < timeout)
				timeout = sin;
		}
		if (timeout < 0)
			timeout = 0;
		if (timeout > 1000)
			timeout = 1000;
		if (st->config.glass && !st->glass.have_rect) {
			/* The window is mapped a moment after its first frame; retry soon
			 * so the first visible frame already has the aligned backdrop. */
			if (pui_glass_sync(&st->glass, "polaris-panel", false))
				redraw = true;
			if (timeout > 80)
				timeout = 80;
		}
		if (redraw)
			pui_app_request_redraw(st->app);
		if (pui_app_iterate(st->app, (int)timeout) < 0)
			break;
	}
	if (st->app)
		pui_app_destroy(st->app);
	pui_icon_cache_destroy(st->icons);
	pui_glass_free(&st->glass);
	free(st);
	return 0;
}