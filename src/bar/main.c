#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"
#include "desktop.h"
#include "icons.h"
#include "shellstyle.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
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
#include <sys/wait.h>

#define BAR_MAX_WINDOWS 128
#define BAR_MAX_PINS 40
#define BAR_ID_LEN 256
#define BAR_TITLE_LEN 512
#define BAR_IPC_BUF 32768
#define BAR_MAX_HITS 320
#define BAR_MAX_TRAY 3
#define BAR_MAX_SNI 16
#define BAR_SNI_VISIBLE 4
/* HIT_TRAY index space: 0..2 are the built-in status glyphs. */
#define HIT_TRAY_SNI_BASE 3
#define HIT_TRAY_OVERFLOW (HIT_TRAY_SNI_BASE + BAR_SNI_VISIBLE)
#define HIT_TRAY_MEDIA (HIT_TRAY_OVERFLOW + 1)
#define BAR_WORKSPACES 9
#define HOVER_ANIM_MS 115
#define BAR_PI 3.14159265358979323846

/* Taskbar presentation styles (config key "taskbar_style"):
 *   modern  - default: floating rounded glass pill with centred app tiles,
 *             smooth hover fades and drawn tray glyphs
 *   classic - the original full-width boxy strip with text tray labels */
enum {
	BAR_STYLE_MODERN = 0,
	BAR_STYLE_CLASSIC,
};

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
	HIT_QUICK,
	HIT_NOTIF,
	HIT_MESH,
	HIT_CLIP,
	HIT_WORKSPACES,
	HIT_SHOWDESK,
	HIT_EDIT_ITEM,
	HIT_EDIT_EDGE,
	HIT_EDIT_FLOAT,
	HIT_EDIT_HMINUS,
	HIT_EDIT_HPLUS,
	HIT_EDIT_RESET,
	HIT_EDIT_SAVE,
};

/* Taskbar widgets that can be placed in the left, centre or right zone through
 * the bar_arrangement config key and taskbar edit mode. */
enum bar_token {
	TOK_START = 0,
	TOK_SHOWDESK,
	TOK_APPS,
	TOK_TRAY,
	TOK_QUICK,
	TOK_NOTIF,
	TOK_MESH,
	TOK_CLIP,
	TOK_WORKSPACES,
	TOK_CLOCK,
	TOK_SPACER,
	TOK_COUNT,
};

static const char *const bar_token_names[TOK_COUNT] = {
	"start", "showdesk", "apps", "tray", "quick", "notifications", "mesh",
	"clipboard", "workspaces", "clock", "spacer"
};

struct bar_arrangement {
	int zone[3][TOK_COUNT]; /* 0 left, 1 centre, 2 right */
	int n[3];
};

struct edit_chip {
	int tok;
	int zone;
	double x, y, w, h;
	double cx, cy; /* centre along the bar axis */
};

struct bar_item {
	int kind;          /* 0 = pinned app, 1 = running window that is not pinned */
	int index;         /* pin index or representative window index (kind 1) */
	unsigned char members[BAR_MAX_WINDOWS]; /* kind 1: indices into st->windows */
	int nmembers;      /* kind 1: number of grouped windows (>= 1) */
	double x, y, w, h;
	char label[192];   /* tooltip text */
	char badge[8];     /* letter(s) drawn in the icon tile */
	char icon[160];    /* freedesktop icon name or path; empty = badge only */
	bool running;
	bool active;
	bool minimized;
	bool other_ws;
};

/* StatusNotifierItem entry mirrored from the compositor's tray snapshot. */
struct bar_sni {
	char id[128];
	char title[128];
	char icon[128];
	char icon_file[512];
	bool has_menu;
	bool attention;
};

struct bar_media {
	bool active;
	char title[128];
	char artist[128];
	char status[16];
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
	int mesh_count;
	int pend_mesh_count;
	char mesh_labels[192];
	char pend_mesh_labels[192];

	int ipc_fd;
	char ipc_buf[BAR_IPC_BUF];
	size_t ipc_len;
	int64_t ipc_retry_at;

	char vol[64];
	char net[64];
	char bat[64];
	int64_t next_status_at;
	char clock_str[16];

	/* Taskbar style selected by the optional taskbar_style key. */
	int style;

	/* Parsed status for the modern tray glyphs. */
	int vol_pct;
	bool vol_known;
	bool vol_muted;
	int wifi_pct;       /* -1 when unknown */
	int net_mode;       /* 0 none, 1 wifi, 2 ethernet */
	bool net_known;
	int bat_pct;        /* -1 when unknown */
	bool bat_known;
	bool bat_charging;

	/* Asynchronous volume probe (wpctl, falling back to pactl). Runs as a
	 * short-lived child with a non-blocking pipe so the UI never blocks. */
	int probe_stage;    /* PROBE_* */
	pid_t probe_pid;
	int probe_fd;
	char probe_out[256];
	size_t probe_len;
	int probe_exit;     /* -1 while running, else exit code or -2 */
	int64_t probe_started_ms;
	int pactl_pct;
	int64_t next_vol_at;
	bool visible;

	/* Smooth hover fade (modern style). */
	int hover_prev_type;
	int hover_prev_index;
	int64_t hover_anim_start;
	bool hover_animating;

	/* Tooltip labels for tray glyphs drawn in the modern style. */
	char tray_tip[BAR_MAX_TRAY][24];

	/* Live tray and media state from the compositor snapshot. */
	struct bar_sni snis[BAR_MAX_SNI];
	int nsnis;
	struct bar_sni pend_snis[BAR_MAX_SNI];
	int npend_snis;
	struct bar_media media;
	struct bar_media pend_media;

	struct bar_hit hits[BAR_MAX_HITS];
	int nhits;
	struct bar_item items[BAR_MAX_PINS + BAR_MAX_WINDOWS];
	int nitems;

	/* Pin button slots from the last painted frame (for drag reordering). */
	double pin_slot_x[BAR_MAX_PINS];
	double pin_slot_w[BAR_MAX_PINS];
	int npin_slots;

	/* Last start-button rect reported to the compositor for Nova placement. */
	bool anchor_known;
	bool anchor_clear_sent;
	int anchor_x, anchor_y, anchor_w, anchor_h;

	/* Hover tooltip and drag-to-reorder state. */
	int hover_type;
	int hover_index;
	int drag_pin;
	bool drag_active;
	double drag_start_x;
	double drag_x;

	/* Taskbar edit mode (toggled from the taskbar menu or IPC). */
	bool bar_edit;
	struct bar_arrangement arrangement;
	struct edit_chip edit_chips[TOK_COUNT];
	int nedit_chips;
	int edit_drag_tok;
	bool edit_drag_active;
	double edit_drag_start;
	double edit_drag_pos;
	double edit_axis_min, edit_axis_max;

	struct pconfig_stamp config_mtime;
	int64_t next_config_check;

	/* This bar process's own edge: "" = use config bar_position (primary), else bottom|top|left|right from POLARIS_BAR_OUTPUT "output|edge". */
	char own_edge[8];
	/* Start button icon resolved from app_icon / the appearance folder. */
	char app_icon_path[1200];
	bool app_icon_resolved;
	uint64_t appearance_stamp;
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

/* Built-in pins may be present before their desktop entry is installed
 * (e.g. Polaris Settings). Recognise them by base name for label/icon fallbacks. */
static bool pin_is_settings(const char *id) {
	if (!id || !*id)
		return false;
	char base[128];
	strip_desktop_ext(id, base, sizeof(base));
	return strcasecmp(base, "polaris-settings") == 0;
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
	if (pin_is_settings(id)) {
		snprintf(out, cap, "Settings");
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

/* ---------------------------------------------------------- tiny JSON reader */
static const char *json_ws(const char *p) {
	while (p && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
		p++;
	return p;
}

static bool json_hex4(const char *p, unsigned *out) {
	unsigned v = 0;
	for (int i = 0; i < 4; i++) {
		char c = p[i];
		v <<= 4;
		if (c >= '0' && c <= '9')
			v |= (unsigned)(c - '0');
		else if (c >= 'a' && c <= 'f')
			v |= (unsigned)(c - 'a' + 10);
		else if (c >= 'A' && c <= 'F')
			v |= (unsigned)(c - 'A' + 10);
		else
			return false;
	}
	*out = v;
	return true;
}

/* Parse a JSON string at *pp (must point at '"'); decode a sanitized value
 * into out (null to skip) and advance past the closing quote. */
static bool json_read_string(const char **pp, char *out, size_t cap) {
	const char *p = *pp;
	if (!p || *p != '"')
		return false;
	p++;
	size_t len = 0;
	while (*p && *p != '"') {
		unsigned char c = (unsigned char)*p++;
		unsigned cp = c;
		if (c == '\\') {
			char e = *p++;
			switch (e) {
			case '"': cp = '"'; break;
			case '\\': cp = '\\'; break;
			case '/': cp = '/'; break;
			case 'b': cp = '\b'; break;
			case 'f': cp = '\f'; break;
			case 'n': cp = '\n'; break;
			case 'r': cp = '\r'; break;
			case 't': cp = '\t'; break;
			case 'u': {
				unsigned u = 0;
				if (!json_hex4(p, &u))
					return false;
				p += 4;
				if (u >= 0xD800 && u <= 0xDBFF && p[0] == '\\' && p[1] == 'u') {
					unsigned lo = 0;
					if (!json_hex4(p + 2, &lo))
						return false;
					if (lo >= 0xDC00 && lo <= 0xDFFF) {
						u = 0x10000 + ((u - 0xD800) << 10) + (lo - 0xDC00);
						p += 6;
					}
				}
				cp = u;
				break;
			}
			default: return false;
			}
		} else if (c < 0x20) {
			return false;
		}
		char tmp[4];
		int tn = 0;
		if (cp < 0x80) {
			tmp[tn++] = cp < 0x20 ? ' ' : (char)cp;
		} else if (cp < 0x800) {
			tmp[tn++] = (char)(0xC0 | (cp >> 6));
			tmp[tn++] = (char)(0x80 | (cp & 0x3F));
		} else if (cp < 0x10000) {
			tmp[tn++] = (char)(0xE0 | (cp >> 12));
			tmp[tn++] = (char)(0x80 | ((cp >> 6) & 0x3F));
			tmp[tn++] = (char)(0x80 | (cp & 0x3F));
		} else if (cp <= 0x10FFFF) {
			tmp[tn++] = (char)(0xF0 | (cp >> 18));
			tmp[tn++] = (char)(0x80 | ((cp >> 12) & 0x3F));
			tmp[tn++] = (char)(0x80 | ((cp >> 6) & 0x3F));
			tmp[tn++] = (char)(0x80 | (cp & 0x3F));
		}
		for (int i = 0; i < tn; i++)
			if (out && len + 1 < cap)
				out[len++] = tmp[i];
	}
	if (*p != '"')
		return false;
	p++;
	if (out && cap)
		out[len] = 0;
	*pp = p;
	return true;
}

static const char *json_skip_value(const char *p) {
	p = json_ws(p);
	if (!p || !*p)
		return NULL;
	if (*p == '"') {
		const char *q = p;
		if (!json_read_string(&q, NULL, 0))
			return NULL;
		return q;
	}
	if (*p == '{' || *p == '[') {
		char close = *p == '{' ? '}' : ']';
		int depth = 0;
		while (*p) {
			if (*p == '"') {
				if (!json_read_string(&p, NULL, 0))
					return NULL;
				continue;
			}
			if (*p == '{' || *p == '[')
				depth++;
			else if (*p == '}' || *p == ']') {
				depth--;
				if (depth == 0)
					return *p == close ? p + 1 : NULL;
			}
			p++;
		}
		return NULL;
	}
	const char *start = p;
	while (*p && *p != ',' && *p != '}' && *p != ']' && *p != ' ' &&
			*p != '\n' && *p != '\t' && *p != '\r')
		p++;
	return p > start ? p : NULL;
}

static bool json_read_bool(const char *p, bool *out) {
	p = json_ws(p);
	if (strncmp(p, "true", 4) == 0) {
		*out = true;
		return true;
	}
	if (strncmp(p, "false", 5) == 0) {
		*out = false;
		return true;
	}
	return false;
}

typedef void (*json_field_cb)(void *ctx, const char *key, const char *val);

/* Walk a flat JSON object, calling cb with the raw value start (which the
 * callback may parse but must not assume NUL terminated past the value). */
static bool json_object(const char *s, json_field_cb cb, void *ctx) {
	const char *p = json_ws(s);
	if (*p != '{')
		return false;
	p = json_ws(p + 1);
	if (*p == '}')
		return true;
	while (*p) {
		char key[48];
		if (!json_read_string(&p, key, sizeof(key)))
			return false;
		p = json_ws(p);
		if (*p != ':')
			return false;
		p = json_ws(p + 1);
		if (!*p)
			return false;
		cb(ctx, key, p);
		p = json_skip_value(p);
		if (!p)
			return false;
		p = json_ws(p);
		if (*p == ',') {
			p = json_ws(p + 1);
			continue;
		}
		return *p == '}';
	}
	return false;
}

static void media_field(void *ctx, const char *key, const char *val) {
	struct bar_media *m = ctx;
	if (strcmp(key, "active") == 0) {
		bool b = false;
		if (json_read_bool(val, &b))
			m->active = b;
	} else if (strcmp(key, "title") == 0) {
		(void)!json_read_string(&val, m->title, sizeof(m->title));
	} else if (strcmp(key, "artist") == 0) {
		(void)!json_read_string(&val, m->artist, sizeof(m->artist));
	} else if (strcmp(key, "status") == 0) {
		(void)!json_read_string(&val, m->status, sizeof(m->status));
	}
}

static void parse_media_json(const char *s, struct bar_media *m) {
	memset(m, 0, sizeof(*m));
	if (!s || !*s)
		return;
	if (!json_object(s, media_field, m) || !m->title[0])
		memset(m, 0, sizeof(*m));
}

static void tray_field(void *ctx, const char *key, const char *val) {
	struct bar_sni *it = ctx;
	if (strcmp(key, "id") == 0) {
		(void)!json_read_string(&val, it->id, sizeof(it->id));
	} else if (strcmp(key, "title") == 0) {
		(void)!json_read_string(&val, it->title, sizeof(it->title));
	} else if (strcmp(key, "icon") == 0) {
		(void)!json_read_string(&val, it->icon, sizeof(it->icon));
	} else if (strcmp(key, "icon_file") == 0) {
		(void)!json_read_string(&val, it->icon_file, sizeof(it->icon_file));
	} else if (strcmp(key, "has_menu") == 0) {
		bool b = false;
		if (json_read_bool(val, &b))
			it->has_menu = b;
	} else if (strcmp(key, "needs_attention") == 0) {
		bool b = false;
		if (json_read_bool(val, &b))
			it->attention = b;
	}
}

static bool sni_id_safe(const char *id) {
	if (!id || !id[0] || id[0] == '-')
		return false;
	for (const unsigned char *p = (const unsigned char *)id; *p; p++)
		if (*p <= 0x20 || *p == 0x7f)
			return false;
	return true;
}

/* Parse the compositor's JSON array of SNI items into out (capped at max). */
static void parse_tray_json(const char *s, struct bar_sni *out, int max, int *nout) {
	*nout = 0;
	if (!s || !*s || max <= 0)
		return;
	const char *p = json_ws(s);
	if (*p != '[')
		return;
	p = json_ws(p + 1);
	if (*p == ']')
		return;
	while (*p && *nout < max) {
		if (*p != '{')
			return;
		struct bar_sni it;
		memset(&it, 0, sizeof(it));
		if (!json_object(p, tray_field, &it))
			return;
		p = json_skip_value(p);
		if (!p)
			return;
		if (sni_id_safe(it.id)) {
			if (!it.title[0])
				snprintf(it.title, sizeof(it.title), "%s", it.id);
			out[(*nout)++] = it;
		}
		p = json_ws(p);
		if (*p != ',')
			return;
		p = json_ws(p + 1);
	}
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
	st->mesh_count = st->pend_mesh_count;
	snprintf(st->mesh_labels, sizeof(st->mesh_labels), "%s", st->pend_mesh_labels);
	memcpy(st->snis, st->pend_snis, sizeof(st->snis));
	st->nsnis = st->npend_snis;
	st->media = st->pend_media;
	st->have_snapshot = true;
	desktops_check(st);
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void arrangement_parse(const char *spec, struct bar_arrangement *a,
		bool fill_missing);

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
		st->pend_mesh_count = 0;
		st->pend_mesh_labels[0] = 0;
		st->npend_snis = 0;
		memset(&st->pend_media, 0, sizeof(st->pend_media));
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
	} else if (strcmp(argv[0], "mesh") == 0 && argc >= 2) {
		st->pend_mesh_count = atoi(argv[1]);
		if (st->pend_mesh_count < 0)
			st->pend_mesh_count = 0;
		const char *labels = ipc_tail(orig, 2);
		if (st->pend_mesh_count <= 0 || !labels || strcmp(labels, "none") == 0)
			st->pend_mesh_labels[0] = 0;
		else
			sanitize_line_field(st->pend_mesh_labels, sizeof(st->pend_mesh_labels), labels);
	} else if (strcmp(argv[0], "edit") == 0 && argc >= 2) {
		bool on = atoi(argv[1]) != 0;
		if (on != st->bar_edit) {
			st->bar_edit = on;
			arrangement_parse(st->config.bar_arrangement, &st->arrangement, on);
			if (st->edit_drag_tok >= 0) {
				st->edit_drag_tok = -1;
				st->edit_drag_active = false;
			}
		}
		if (st->app)
			pui_app_request_redraw(st->app);
	} else if (strcmp(argv[0], "media") == 0) {
		const char *tail = ipc_tail(orig, 1);
		parse_media_json(tail ? tail : "", &st->pend_media);
	} else if (strcmp(argv[0], "tray") == 0) {
		const char *tail = ipc_tail(orig, 1);
		parse_tray_json(tail ? tail : "", st->pend_snis, BAR_MAX_SNI,
			&st->npend_snis);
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
		if (linelen >= 8192) {
			/* Oversized line: drop the connection and resubscribe. */
			ipc_sub_drop(st);
			return;
		}
		char line[8192];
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
	ptheme_load_shell_config(&st->theme, &st->config);
	st->style = strcmp(st->config.taskbar_style, "classic") == 0 ? BAR_STYLE_CLASSIC : BAR_STYLE_MODERN;
	arrangement_parse(st->config.bar_arrangement, &st->arrangement, st->bar_edit);
	st->app_icon_resolved = false;
	if (st->icons)
		pui_icon_cache_clear(st->icons);
	if (st->app)
		pui_app_request_redraw(st->app);
}

/* ---- asynchronous volume probe ------------------------------------------
 * Spawns one short-lived helper at a time (wpctl, then pactl fallback) with a
 * non-blocking pipe. The main loop drains it and reaps the child with
 * waitpid(WNOHANG), so redraws, hover fades and clicks are never blocked by a
 * slow or missing audio tool. The last known value is kept between probes. */
enum {
	PROBE_NONE = 0,
	PROBE_WPCTL,
	PROBE_PACTL_VOL,
	PROBE_PACTL_MUTE,
};

static void probe_close_fd(struct bar_state *st) {
	if (st->probe_fd >= 0) {
		close(st->probe_fd);
		st->probe_fd = -1;
	}
}

static void probe_reset(struct bar_state *st, int64_t now, int delay_ms) {
	probe_close_fd(st);
	st->probe_pid = 0;
	st->probe_stage = PROBE_NONE;
	st->probe_len = 0;
	st->probe_out[0] = 0;
	st->probe_exit = -1;
	st->next_vol_at = now + delay_ms;
}

static void set_vol_string(struct bar_state *st) {
	if (!st->vol_known) {
		st->vol[0] = 0;
		return;
	}
	if (st->vol_muted)
		snprintf(st->vol, sizeof(st->vol), "vol muted");
	else
		snprintf(st->vol, sizeof(st->vol), "vol %d%%", st->vol_pct);
}

static bool probe_spawn(struct bar_state *st, int stage, char *const argv[]) {
	int pfd[2];
	if (pipe(pfd) < 0)
		return false;
	if (!set_nonblock(pfd[0]) || !set_cloexec(pfd[0]) || !set_cloexec(pfd[1])) {
		close(pfd[0]);
		close(pfd[1]);
		return false;
	}
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return false;
	}
	if (pid == 0) {
		close(pfd[0]);
		int dn = open("/dev/null", O_RDWR);
		if (dn >= 0) {
			dup2(dn, STDIN_FILENO);
			dup2(dn, STDERR_FILENO);
			if (dn > STDERR_FILENO)
				close(dn);
		}
		if (pfd[1] != STDOUT_FILENO) {
			if (dup2(pfd[1], STDOUT_FILENO) < 0)
				_exit(127);
		} else {
			int fl = fcntl(STDOUT_FILENO, F_GETFD);
			if (fl >= 0)
				fcntl(STDOUT_FILENO, F_SETFD, fl & ~FD_CLOEXEC);
		}
		if (pfd[1] > STDERR_FILENO)
			close(pfd[1]);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pfd[1]);
	st->probe_pid = pid;
	st->probe_fd = pfd[0];
	st->probe_stage = stage;
	st->probe_len = 0;
	st->probe_out[0] = 0;
	st->probe_exit = -1;
	st->probe_started_ms = now_ms();
	return true;
}

static void probe_apply_pactl(struct bar_state *st) {
	st->vol_pct = st->pactl_pct;
	st->vol_known = true;
	set_vol_string(st);
	if (st->app)
		pui_app_request_redraw(st->app);
}

/* Handles a finished stage, possibly starting the next fallback stage. */
static void probe_advance(struct bar_state *st, int64_t now) {
	int stage = st->probe_stage;
	bool exited_ok = (st->probe_exit == 0);
	probe_close_fd(st);
	st->probe_pid = 0;
	st->probe_stage = PROBE_NONE;
	if (stage == PROBE_WPCTL) {
		if (exited_ok) {
			char *vp = strstr(st->probe_out, "Volume:");
			if (vp) {
				double v = atof(vp + 7);
				if (v < 0)
					v = 0;
				if (v > 2)
					v = 2;
				st->vol_pct = (int)lround(v * 100.0);
				st->vol_muted = strstr(st->probe_out, "MUTED") != NULL;
				st->vol_known = true;
				set_vol_string(st);
				if (st->app)
					pui_app_request_redraw(st->app);
				probe_reset(st, now, 5000);
				return;
			}
		}
		char *argv[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
		if (!probe_spawn(st, PROBE_PACTL_VOL, argv))
			probe_reset(st, now, 5000);
		return;
	}
	if (stage == PROBE_PACTL_VOL) {
		if (exited_ok) {
			char *pct = strchr(st->probe_out, '%');
			if (pct) {
				char *d = pct;
				while (d > st->probe_out && isdigit((unsigned char)d[-1]))
					d--;
				int v = atoi(d);
				if (v < 0)
					v = 0;
				if (v > 200)
					v = 200;
				st->pactl_pct = v;
				char *argv[] = { "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL };
				if (probe_spawn(st, PROBE_PACTL_MUTE, argv))
					return;
				st->vol_muted = false;
				probe_apply_pactl(st);
			}
		}
		probe_reset(st, now, 5000);
		return;
	}
	if (stage == PROBE_PACTL_MUTE) {
		st->vol_muted = exited_ok && strstr(st->probe_out, "yes") != NULL;
		probe_apply_pactl(st);
		probe_reset(st, now, 5000);
		return;
	}
	probe_reset(st, now, 5000);
}

static void probe_drain(struct bar_state *st) {
	if (st->probe_fd < 0)
		return;
	for (;;) {
		char chunk[128];
		ssize_t n = read(st->probe_fd, chunk, sizeof(chunk));
		if (n > 0) {
			size_t room = sizeof(st->probe_out) - 1 - st->probe_len;
			size_t take = (size_t)n < room ? (size_t)n : room;
			if (take > 0) {
				memcpy(st->probe_out + st->probe_len, chunk, take);
				st->probe_len += take;
				st->probe_out[st->probe_len] = 0;
			}
			if (take < (size_t)n) {
				probe_close_fd(st);
				break;
			}
			continue;
		}
		if (n == 0) {
			probe_close_fd(st);
			break;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			break;
		probe_close_fd(st);
		break;
	}
}

static void probe_poll(struct bar_state *st) {
	if (!st || st->probe_stage == PROBE_NONE)
		return;
	int64_t now = now_ms();
	probe_drain(st);
	if (st->probe_pid > 0) {
		int status = 0;
		pid_t r = waitpid(st->probe_pid, &status, WNOHANG);
		if (r == st->probe_pid) {
			if (WIFEXITED(status))
				st->probe_exit = WEXITSTATUS(status);
			else
				st->probe_exit = -2;
			probe_drain(st);
			probe_close_fd(st);
			probe_advance(st, now);
			return;
		}
		if (r < 0 && errno != EINTR) {
			probe_reset(st, now, 5000);
			return;
		}
	}
	if (st->probe_stage != PROBE_NONE && st->probe_pid > 0 &&
			now - st->probe_started_ms > 1500) {
		kill(st->probe_pid, SIGKILL);
		int status = 0;
		while (waitpid(st->probe_pid, &status, 0) < 0 && errno == EINTR)
			;
		probe_reset(st, now, 5000);
	}
}

static void probe_start(struct bar_state *st) {
	if (!st || st->probe_stage != PROBE_NONE)
		return;
	char *argv[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
	if (!probe_spawn(st, PROBE_WPCTL, argv))
		st->next_vol_at = now_ms() + 5000;
}

static void probe_shutdown(struct bar_state *st) {
	if (st->probe_pid > 0) {
		kill(st->probe_pid, SIGKILL);
		int status = 0;
		while (waitpid(st->probe_pid, &status, 0) < 0 && errno == EINTR)
			;
		st->probe_pid = 0;
	}
	probe_close_fd(st);
	st->probe_stage = PROBE_NONE;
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
	st->net_mode = 0;
	st->wifi_pct = -1;
	st->net_known = false;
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
	st->net_known = true;
	if (have_wifi) {
		st->net_mode = 1;
		st->wifi_pct = wifi_q;
		if (wifi_q >= 0)
			snprintf(st->net, sizeof(st->net), "wifi %d%%", wifi_q);
		else
			snprintf(st->net, sizeof(st->net), "wifi");
	} else if (have_eth) {
		st->net_mode = 2;
		snprintf(st->net, sizeof(st->net), "eth");
	} else {
		snprintf(st->net, sizeof(st->net), "net down");
	}
}

static void status_battery(struct bar_state *st) {
	st->bat[0] = 0;
	st->bat_known = false;
	st->bat_pct = -1;
	st->bat_charging = false;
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
		st->bat_pct = (int)pct;
		st->bat_charging = strcmp(status, "Charging") == 0;
		st->bat_known = true;
		if (st->bat_charging)
			snprintf(st->bat, sizeof(st->bat), "bat %ld%%+", pct);
		else
			snprintf(st->bat, sizeof(st->bat), "bat %ld%%", pct);
		break;
	}
	closedir(dir);
}

static void status_refresh(struct bar_state *st) {
	/* Network and battery come from tiny sysfs reads; volume is probed
	 * asynchronously by probe_poll()/probe_start() instead. */
	char old_net[64], old_bat[64];
	snprintf(old_net, sizeof(old_net), "%s", st->net);
	snprintf(old_bat, sizeof(old_bat), "%s", st->bat);
	status_network(st);
	status_battery(st);
	if (strcmp(old_net, st->net) != 0 || strcmp(old_bat, st->bat) != 0) {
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

static const char *bar_edge_of(const struct bar_state *st) { return st && st->own_edge[0] ? st->own_edge : (st ? st->config.bar_position : "bottom"); }
static bool bar_is_top(const struct bar_state *st) {
	return strcmp(bar_edge_of(st), "top") == 0;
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

static bool bar_is_vertical(const struct bar_state *st) {
	const char *p = bar_edge_of(st);
	return strcmp(p, "left") == 0 || strcmp(p, "right") == 0;
}

static int token_from_name(const char *s, size_t n) {
	for (int i = 0; i < TOK_COUNT; i++) {
		if (strlen(bar_token_names[i]) == n && strncmp(bar_token_names[i], s, n) == 0)
			return i;
	}
	return -1;
}

static void arrangement_default(struct bar_arrangement *a) {
	memset(a, 0, sizeof(*a));
	a->zone[0][a->n[0]++] = TOK_START;
	a->zone[0][a->n[0]++] = TOK_SHOWDESK;
	a->zone[0][a->n[0]++] = TOK_APPS;
	a->zone[1][a->n[1]++] = TOK_WORKSPACES;
	a->zone[2][a->n[2]++] = TOK_TRAY;
	a->zone[2][a->n[2]++] = TOK_QUICK;
	a->zone[2][a->n[2]++] = TOK_NOTIF;
	a->zone[2][a->n[2]++] = TOK_MESH;
	a->zone[2][a->n[2]++] = TOK_CLIP;
	a->zone[2][a->n[2]++] = TOK_CLOCK;
}

static bool arrangement_has(const struct bar_arrangement *a, int tok) {
	for (int z = 0; z < 3; z++)
		for (int i = 0; i < a->n[z]; i++)
			if (a->zone[z][i] == tok)
				return true;
	return false;
}

static void arrangement_add(struct bar_arrangement *a, int zone, int tok) {
	if (zone < 0 || zone > 2 || tok < 0 || tok >= TOK_COUNT)
		return;
	if (arrangement_has(a, tok) || a->n[zone] >= TOK_COUNT)
		return;
	a->zone[zone][a->n[zone]++] = tok;
}

static bool arrangement_insert(struct bar_arrangement *a, int zone, int tok, int pos);

static void arrangement_parse(const char *spec, struct bar_arrangement *a, bool fill_missing) {
	memset(a, 0, sizeof(*a));
	if (spec && *spec) {
		const char *p = spec;
		while (*p) {
			while (*p == ';' || *p == ' ' || *p == '	')
				p++;
			if (!*p)
				break;
			const char *end = strchr(p, ';');
			if (!end)
				end = p + strlen(p);
			const char *colon = memchr(p, ':', (size_t)(end - p));
			if (colon) {
				size_t zn = (size_t)(colon - p);
				int zone = -1;
				if (zn == 4 && strncmp(p, "left", 4) == 0)
					zone = 0;
				else if (zn == 6 && strncmp(p, "center", 6) == 0)
					zone = 1;
				else if (zn == 5 && strncmp(p, "right", 5) == 0)
					zone = 2;
				if (zone >= 0) {
					const char *t = colon + 1;
					while (t < end) {
						const char *c = memchr(t, ',', (size_t)(end - t));
						const char *te = c ? c : end;
						int tok = token_from_name(t, (size_t)(te - t));
						if (tok >= 0)
							arrangement_add(a, zone, tok);
						if (!c)
							break;
						t = c + 1;
					}
				}
			}
			p = *end ? end + 1 : end;
		}
	}
	if (a->n[0] + a->n[1] + a->n[2] == 0)
		arrangement_default(a);
	if (fill_missing) {
		for (int tok = 0; tok < TOK_COUNT; tok++)
			if (tok != TOK_SPACER && !arrangement_has(a, tok))
				arrangement_add(a, 2, tok);
	} else {
		if (!arrangement_has(a, TOK_QUICK)) {
			/* Older saved arrangements predate the dedicated Quick Settings button. */
			arrangement_add(a, 2, TOK_QUICK);
		}
		if (!arrangement_has(a, TOK_CLIP)) {
			/* Attach the clipboard button to the bar for older arrangements,
			 * placing it just before the clock when possible. */
			int at = a->n[2];
			for (int i = 0; i < a->n[2]; i++)
				if (a->zone[2][i] == TOK_CLOCK) {
					at = i;
					break;
				}
			if (!arrangement_insert(a, 2, TOK_CLIP, at))
				arrangement_add(a, 2, TOK_CLIP);
		}
	}
}

static void arrangement_remove(struct bar_arrangement *a, int tok) {
	for (int z = 0; z < 3; z++) {
		int out = 0;
		for (int i = 0; i < a->n[z]; i++)
			if (a->zone[z][i] != tok)
				a->zone[z][out++] = a->zone[z][i];
		a->n[z] = out;
	}
}

static bool arrangement_insert(struct bar_arrangement *a, int zone, int tok, int pos) {
	if (zone < 0 || zone > 2 || tok < 0 || tok >= TOK_COUNT)
		return false;
	if (a->n[zone] >= TOK_COUNT)
		return false;
	if (pos < 0)
		pos = 0;
	if (pos > a->n[zone])
		pos = a->n[zone];
	for (int i = a->n[zone]; i > pos; i--)
		a->zone[zone][i] = a->zone[zone][i - 1];
	a->zone[zone][pos] = tok;
	a->n[zone]++;
	return true;
}

static void arrangement_serialize(const struct bar_arrangement *a, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	static const char *const zname[3] = { "left", "center", "right" };
	size_t len = 0;
	for (int z = 0; z < 3; z++) {
		int n = snprintf(out + len, cap - len, "%s%s:", z ? ";" : "", zname[z]);
		if (n < 0 || (size_t)n >= cap - len)
			return;
		len += (size_t)n;
		for (int i = 0; i < a->n[z]; i++) {
			n = snprintf(out + len, cap - len, "%s%s", i ? "," : "",
				bar_token_names[a->zone[z][i]]);
			if (n < 0 || (size_t)n >= cap - len)
				return;
			len += (size_t)n;
		}
	}
}

static bool tray_any_visible(const struct bar_state *st) {
	return st->config.bar_show_tray_volume || st->config.bar_show_tray_network ||
		st->config.bar_show_tray_battery || st->nsnis > 0 || st->media.active;
}

/* Number of extra cells after the built-in status glyphs: visible SNI icons,
 * an overflow chip when there are more, and the media pill when playing. */
static int sni_chip_slots(const struct bar_state *st) {
	int n = st->nsnis < BAR_SNI_VISIBLE ? st->nsnis : BAR_SNI_VISIBLE;
	if (st->nsnis > BAR_SNI_VISIBLE)
		n++;
	if (st->media.active)
		n++;
	return n;
}

static bool bar_token_visible(const struct bar_state *st, int tok) {
	switch (tok) {
	case TOK_START: return st->config.bar_show_start;
	case TOK_SHOWDESK: return st->config.bar_show_showdesk;
	case TOK_APPS: return st->config.bar_show_apps;
	case TOK_TRAY: return tray_any_visible(st);
	case TOK_QUICK: return true;
	case TOK_NOTIF: return st->config.bar_show_notifications;
	case TOK_MESH: return st->config.bar_show_mesh;
	case TOK_CLIP: return true;
	case TOK_WORKSPACES: return st->config.workspace_switcher;
	case TOK_CLOCK: return st->config.bar_show_clock;
	case TOK_SPACER: return true;
	default: return false;
	}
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
		bool indexed = type == HIT_APP || type == HIT_TRAY ||
			type == HIT_WORKSPACES;
		if (h->type == type && (!indexed || h->index == index))
			return h;
	}
	return NULL;
}

/* Tell the compositor where the start button ended up on this frame so the
 * Nova menu can open directly over the icon and clamp to the screen border.
 * Sent only when the local surface rect changes (or visibility toggles). */
static void report_launcher_anchor(struct bar_state *st) {
	if (!st)
		return;
	const struct bar_hit *h = find_hit(st, HIT_START, 0);
	if (h && h->w > 0.5 && h->h > 0.5) {
		int x = (int)lround(h->x);
		int y = (int)lround(h->y);
		int w = (int)lround(h->w);
		int ht = (int)lround(h->h);
		if (w < 1)
			w = 1;
		if (ht < 1)
			ht = 1;
		if (st->anchor_known && x == st->anchor_x && y == st->anchor_y &&
				w == st->anchor_w && ht == st->anchor_h)
			return;
		if (bar_ipc_cmd_fmt("launcher-anchor %d %d %d %d", x, y, w, ht)) {
			st->anchor_known = true;
			st->anchor_clear_sent = false;
			st->anchor_x = x;
			st->anchor_y = y;
			st->anchor_w = w;
			st->anchor_h = ht;
		}
	} else {
		if (st->anchor_clear_sent && !st->anchor_known)
			return;
		if (bar_ipc_cmd("launcher-anchor clear")) {
			st->anchor_known = false;
			st->anchor_clear_sent = true;
		}
	}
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
static const char *mesh_tip_text(const struct bar_state *st, char *buf, size_t cap) {
	if (!buf || cap == 0)
		return "";
	if (!st || st->mesh_count <= 0) {
		snprintf(buf, cap, "Constellation: no peers");
		return buf;
	}
	size_t pos = 0;
	const char *prefix = "Constellation: ";
	for (size_t i = 0; prefix[i] && pos + 1 < cap; i++)
		buf[pos++] = prefix[i];
	for (const char *p = st->mesh_labels; p && *p && pos + 3 < cap; p++) {
		if (*p == ' ') {
			buf[pos++] = ',';
			buf[pos++] = ' ';
		} else {
			buf[pos++] = *p;
		}
	}
	buf[pos] = 0;
	return buf;
}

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
		if (pin_is_settings(did)) {
			copy_label(out, cap, "preferences-system");
			return;
		}
		strip_desktop_ext(did, out, cap);
		if (out[0])
			return;
	}
	if (pin_is_settings(app_id)) {
		copy_label(out, cap, "preferences-system");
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
		if (st->config.bar_grouping && w->app_id[0]) {
			/* Group windows of the same app into one taskbar tile. Windows
			 * without an app_id are never merged with each other. */
			struct bar_item *grp = NULL;
			for (int k = st->npins; k < st->nitems; k++) {
				struct bar_item *cand = &st->items[k];
				if (cand->kind != 1 || cand->nmembers <= 0)
					continue;
				if (strcmp(st->windows[cand->members[0]].app_id, w->app_id) == 0) {
					grp = cand;
					break;
				}
			}
			if (grp) {
				if (grp->nmembers < BAR_MAX_WINDOWS)
					grp->members[grp->nmembers++] = (unsigned char)wi;
				continue;
			}
		}
		struct bar_item *it = &st->items[st->nitems];
		memset(it, 0, sizeof(*it));
		it->kind = 1;
		it->index = wi;
		it->nmembers = 1;
		it->members[0] = (unsigned char)wi;
		it->running = true;
		it->active = w->active;
		it->minimized = w->minimized;
		if (w->title[0])
			copy_label(it->label, sizeof(it->label), w->title);
		else if (pin_is_settings(w->app_id))
			copy_label(it->label, sizeof(it->label), "Settings");
		else if (w->app_id[0])
			copy_label(it->label, sizeof(it->label), w->app_id);
		else
			copy_label(it->label, sizeof(it->label), "(untitled)");
		first_badge_char(pin_is_settings(w->app_id) ? it->label :
			(w->app_id[0] ? w->app_id : it->label), it->badge, sizeof(it->badge));
		item_icon_name(st, NULL, w->app_id, it->icon, sizeof(it->icon));
		st->nitems++;
	}
	/* Finalize grouped tiles: pick the active (or first unminimized) window as
	 * the representative so click, menu and middle-click target what the user
	 * expects, and derive the label/badge from the app rather than one title. */
	for (int k = st->npins; k < st->nitems; k++) {
		struct bar_item *it = &st->items[k];
		if (it->kind != 1 || it->nmembers <= 1)
			continue;
		int rep = -1, first = -1, first_unmin = -1, active_wi = -1;
		bool all_min = true;
		for (int m = 0; m < it->nmembers; m++) {
			int wi = it->members[m];
			if (wi < 0 || wi >= st->nwindows)
				continue;
			struct bar_window *w = &st->windows[wi];
			if (first < 0)
				first = wi;
			if (first_unmin < 0 && !w->minimized)
				first_unmin = wi;
			if (w->active)
				active_wi = wi;
			if (!w->minimized)
				all_min = false;
		}
		if (active_wi >= 0)
			rep = active_wi;
		else if (first_unmin >= 0)
			rep = first_unmin;
		else
			rep = first;
		if (rep < 0)
			continue;
		struct bar_window *rw = &st->windows[rep];
		it->index = rep;
		it->active = active_wi >= 0;
		it->minimized = all_min;
		const char *app_name = pin_is_settings(rw->app_id) ? "Settings"
			: (rw->app_id[0] ? rw->app_id : (rw->title[0] ? rw->title : "(untitled)"));
		copy_label(it->label, sizeof(it->label), app_name);
		if (active_wi >= 0 && st->windows[active_wi].title[0]) {
			char joined[BAR_TITLE_LEN + 32];
			join_label(joined, sizeof(joined), app_name, " \xe2\x80\x94 ",
				st->windows[active_wi].title);
			copy_label(it->label, sizeof(it->label), joined);
		}
		first_badge_char(pin_is_settings(rw->app_id) ? "Settings" :
			(rw->app_id[0] ? rw->app_id : it->label), it->badge, sizeof(it->badge));
		item_icon_name(st, NULL, rw->app_id, it->icon, sizeof(it->icon));
	}
}

/* Draws a bundled Iconoir icon as a monochrome mask centred at cx,cy with an
 * edge length of s (logical px), tinted with color*alpha. Returns false when
 * the bundled icon is unavailable so callers can keep a minimal fallback. */
static bool draw_bundled_glyph(struct bar_state *st, cairo_t *cr, const char *name,
		double cx, double cy, double s, uint32_t color, double alpha) {
	if (!st || !st->icons || !name || s <= 0.0)
		return false;
	double sc = st->app ? pui_app_scale(st->app) : 1.0;
	int px = (int)ceil(s * sc - 0.5);
	if (px < 8)
		px = 8;
	double base_a = (color & 0xff) / 255.0;
	double a = base_a * (alpha < 0.0 ? 0.0 : (alpha > 1.0 ? 1.0 : alpha));
	uint32_t col = (color & 0xffffff00u) |
		(uint32_t)(a * 255.0 + 0.5);
	cairo_surface_t *ic = pui_icon_cache_get_builtin(st->icons, name, px, col);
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

static cairo_surface_t *start_icon_surface(struct bar_state *st, double size) {
	if (!st || !st->icons || size <= 0.0)
		return NULL;
	if (!st->app_icon_resolved) {
		st->app_icon_resolved = true;
		if (!pui_app_icon_find(st->config.app_icon, st->app_icon_path,
				sizeof(st->app_icon_path)))
			st->app_icon_path[0] = 0;
	}
	if (!st->app_icon_path[0])
		return NULL;
	double scale = st->app ? pui_app_scale(st->app) : 1.0;
	int px = (int)ceil(size * scale - 0.5);
	if (px < 8)
		px = 8;
	return pui_icon_cache_get(st->icons, st->app_icon_path, px);
}

/* Draws the configured Start icon (app_icon or appearance folder) centred at
 * cx,cy. Returns false when no custom icon is available so callers keep the
 * default four tiles / Polaris star. */
static bool draw_start_icon(struct bar_state *st, cairo_t *cr, double cx, double cy,
		double size, double alpha) {
	cairo_surface_t *ic = start_icon_surface(st, size);
	if (!ic)
		return false;
	int iw = cairo_image_surface_get_width(ic);
	int ih = cairo_image_surface_get_height(ic);
	if (iw <= 0 || ih <= 0)
		return false;
	double k = size / (double)(iw > ih ? iw : ih);
	double dw = iw * k, dh = ih * k;
	if (alpha < 0.0)
		alpha = 0.0;
	if (alpha > 1.0)
		alpha = 1.0;
	cairo_save(cr);
	cairo_translate(cr, cx - dw / 2.0, cy - dh / 2.0);
	cairo_scale(cr, k, k);
	cairo_set_source_surface(cr, ic, 0, 0);
	if (alpha < 0.999)
		cairo_paint_with_alpha(cr, alpha);
	else
		cairo_paint(cr);
	cairo_restore(cr);
	return true;
}

/* Bundled settings icon for Settings entries; drawn gear remains only as a
 * last-resort fallback if the bundled assets are missing. */
static void draw_settings_glyph(struct bar_state *st, cairo_t *cr, double cx,
		double cy, double r, uint32_t color, double alpha);

/* Drawn gear fallback for Settings when no theme provides preferences-system. */
static void draw_gear_glyph(cairo_t *cr, double cx, double cy, double r,
		uint32_t color, double alpha) {
	if (r <= 0.0)
		return;
	double cr_, cg, cb, ca;
	ptheme_rgba(color, &cr_, &cg, &cb, &ca);
	if (alpha < 0.0)
		alpha = 0.0;
	if (alpha > 1.0)
		alpha = 1.0;
	cairo_save(cr);
	cairo_set_source_rgba(cr, cr_, cg, cb, ca * alpha);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
	cairo_set_line_width(cr, r * 0.30);
	cairo_new_sub_path(cr);
	cairo_arc(cr, cx, cy, r * 0.58, 0, 2 * BAR_PI);
	cairo_stroke(cr);
	cairo_set_line_width(cr, r * 0.26);
	for (int i = 0; i < 8; i++) {
		double a = i * BAR_PI / 4.0;
		double c = cos(a), s = sin(a);
		cairo_move_to(cr, cx + c * r * 0.62, cy + s * r * 0.62);
		cairo_line_to(cr, cx + c * r * 0.98, cy + s * r * 0.98);
		cairo_stroke(cr);
	}
	cairo_restore(cr);
}

static void draw_settings_glyph(struct bar_state *st, cairo_t *cr, double cx,
		double cy, double r, uint32_t color, double alpha) {
	if (draw_bundled_glyph(st, cr, "settings", cx, cy, r * 1.9, color, alpha))
		return;
	draw_gear_glyph(cr, cx, cy, r, color, alpha);
}

static bool item_is_settings_icon(const struct bar_item *it) {
	return it && it->icon[0] && strcasecmp(it->icon, "preferences-system") == 0;
}

/* Small accent count pill on the icon corner when a tile groups 2+ windows. */
static void draw_count_badge(struct bar_state *st, cairo_t *cr, const char *font,
		double sc, double cx, double cy, int count) {
	if (!st || !cr || count <= 1)
		return;
	double r = fmax(5.5 * sc, 1.0);
	double ar, ag, ab, aa;
	ptheme_rgba(st->theme.accent, &ar, &ag, &ab, &aa);
	cairo_set_source_rgba(cr, ar, ag, ab, aa > 0.0 ? aa : 1.0);
	cairo_arc(cr, cx, cy, r, 0, 2 * BAR_PI);
	cairo_fill(cr);
	char txt[16];
	if (count > 9)
		snprintf(txt, sizeof(txt), "9+");
	else
		snprintf(txt, sizeof(txt), "%d", count);
	pui_draw_text(cr, font, sc * 0.70, txt, cx - r, cy - r, 2.0 * r, 2.0 * r,
		ptheme_ink_on(st->theme.accent), 1, false);
}

static void set_rgba_alpha(cairo_t *cr, uint32_t color, double alpha);

/* Bell glyph used by the taskbar notification button; a small dot marks unread
 * notifications (always shown, so the panel is one click away). */
static void draw_bell_glyph(struct bar_state *st, cairo_t *cr, double cx, double cy,
		double size, uint32_t color, double alpha, bool unread, double sc) {
	double rw = size * 0.92;
	if (!draw_bundled_glyph(st, cr, "bell", cx, cy, size, color, alpha)) {
		set_rgba_alpha(cr, color, alpha);
		cairo_save(cr);
		cairo_set_line_width(cr, fmax(1.1, size * 0.095));
		cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
		cairo_move_to(cr, cx - rw * 0.55, cy + rw * 0.34);
		cairo_line_to(cr, cx - rw * 0.42, cy + rw * 0.16);
		cairo_line_to(cr, cx - rw * 0.42, cy - rw * 0.14);
		cairo_arc(cr, cx, cy - rw * 0.14, rw * 0.42, BAR_PI, 0);
		cairo_line_to(cr, cx + rw * 0.42, cy + rw * 0.34);
		cairo_close_path(cr);
		cairo_stroke(cr);
		cairo_arc(cr, cx, cy + rw * 0.58, rw * 0.13, 0, 2.0 * BAR_PI);
		cairo_fill(cr);
		cairo_restore(cr);
	}
	if (unread) {
		double r = fmax(size * 0.20, 2.2 * sc);
		double ar, ag, ab, aa;
		ptheme_rgba(st->theme.urgent, &ar, &ag, &ab, &aa);
		if (aa < 0.5) {
			ar = 0.92;
			ag = 0.22;
			ab = 0.22;
			aa = 1.0;
		}
		cairo_set_source_rgba(cr, ar, ag, ab, 1.0);
		cairo_arc(cr, cx + rw * 0.48, cy - rw * 0.46, r, 0, 2.0 * BAR_PI);
		cairo_fill(cr);
	}
}

/* Clipboard glyph for the taskbar clipboard button (opens the clipboard card). */
static void draw_clipboard_glyph(struct bar_state *st, cairo_t *cr, double cx,
		double cy, double size, uint32_t color, double alpha) {
	if (draw_bundled_glyph(st, cr, "clipboard", cx, cy, size, color, alpha))
		return;
	set_rgba_alpha(cr, color, alpha);
	double w = size * 0.68, h = size * 0.80;
	double x = cx - w / 2.0, y = cy - h / 2.0;
	double rad = fmax(1.5, size * 0.14);
	cairo_save(cr);
	cairo_set_line_width(cr, fmax(1.1, size * 0.095));
	pui_rrect(cr, x, y + size * 0.08, w, h - size * 0.08, rad);
	cairo_stroke(cr);
	pui_rrect(cr, cx - size * 0.20, y, size * 0.40, size * 0.22, rad * 0.6);
	cairo_fill(cr);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	for (int i = 0; i < 2; i++) {
		double ly = cy + (i == 0 ? 0.0 : size * 0.19);
		cairo_move_to(cr, cx - size * 0.18, ly);
		cairo_line_to(cr, cx + (i == 0 ? size * 0.18 : size * 0.08), ly);
		cairo_stroke(cr);
	}
	cairo_restore(cr);
}

/* Two horizontal sliders glyph for the Quick Settings taskbar button. */
static void draw_quick_glyph(struct bar_state *st, cairo_t *cr, double cx, double cy,
		double size, uint32_t color, double alpha, double sc) {
	if (draw_bundled_glyph(st, cr, "quick", cx, cy, size, color, alpha))
		return;
	set_rgba_alpha(cr, color, alpha);
	double w = size * 0.92;
	double lw = fmax(1.1, size * 0.10);
	double k = fmax(1.4 * sc, size * 0.13);
	cairo_save(cr);
	cairo_set_line_width(cr, lw);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	for (int i = 0; i < 2; i++) {
		double y = cy + (i == 0 ? -size * 0.24 : size * 0.24);
		cairo_move_to(cr, cx - w * 0.5, y);
		cairo_line_to(cr, cx + w * 0.5, y);
		cairo_stroke(cr);
		double kx = cx + (i == 0 ? -w * 0.16 : w * 0.20);
		set_rgba_alpha(cr, st->theme.bg, 1.0);
		cairo_arc(cr, kx, y, k, 0, 2.0 * BAR_PI);
		cairo_fill(cr);
		set_rgba_alpha(cr, color, alpha);
		cairo_arc(cr, kx, y, k, 0, 2.0 * BAR_PI);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

static void draw_classic(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	struct bar_state *st = user;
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

	/* Taskbar strip: Polaris Shell background, plus a hairline on the edge
	 * facing the windows. */
	struct pshell_style shell_style;
	pshell_style_resolve_config(&shell_style, &st->config, 0.68);
	if (shell_style.glass)
		pui_glass_sync(&st->glass, "polaris-bar", false);
	cairo_save(cr);
	cairo_rectangle(cr, 0, strip_top, width, bar_h);
	cairo_clip(cr);
	pshell_style_fill_water(&shell_style, &st->glass.g, cr, st->glass.x, st->glass.y, 1.0,
		st->theme.bg, st->glass.have_rect, &st->config, &st->theme,
		pshell_flow_time(&st->config));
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

	/* Constellation mesh indicator (opens the tray menu). */
	if (right_edge > width * 0.42) {
		char mlabel[32];
		snprintf(mlabel, sizeof(mlabel), "mesh %d", st->mesh_count);
		double tw = pui_text_width(cr, font, sc, mlabel);
		double iw = tw + 16.0 * sc;
		double ix = right_edge - iw;
		if (ix > width * 0.38) {
			bool hov = st->hover_type == HIT_MESH;
			if (hov) {
				double mh = bar_h - 10.0 * sc;
				pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, ix, cy - mh / 2.0, iw, mh, mh * 0.5);
				cairo_fill(cr);
			}
			pui_draw_text(cr, font, sc, mlabel, ix + 8.0 * sc, strip_top, tw, bar_h,
				hov || st->mesh_count > 0 ? st->theme.fg : st->theme.fg_dim, 0, false);
			add_hit(st, ix, strip_top, iw, bar_h, HIT_MESH, 0);
			right_edge = ix - 2.0 * sc;
		}
	}

	/* Quick Settings button (always shown, separate from the notification bell). */
	if (right_edge > width * 0.45) {
		double bw = fmax(bar_h - 10.0 * sc, 22.0 * sc);
		if (bw > 36.0 * sc)
			bw = 36.0 * sc;
		double nx = right_edge - bw;
		if (nx > width * 0.42) {
			bool hov = st->hover_type == HIT_QUICK;
			double nh = bar_h - 10.0 * sc;
			if (hov) {
				pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, nx, cy - nh / 2.0, bw, nh, nh * 0.5);
				cairo_fill(cr);
			}
			double gs = fmin(bw - 8.0 * sc, nh * 0.58);
			if (gs < 8.0)
				gs = 8.0;
			draw_quick_glyph(st, cr, nx + bw / 2.0, cy, gs,
				hov ? st->theme.fg : st->theme.fg_dim, 1.0, sc);
			add_hit(st, nx, strip_top, bw, bar_h, HIT_QUICK, 0);
			right_edge = nx - gap;
		}
	}

	/* Clipboard history button (opens the clipboard card). */
	if (right_edge > width * 0.45) {
		double bw = fmax(bar_h - 10.0 * sc, 22.0 * sc);
		if (bw > 36.0 * sc)
			bw = 36.0 * sc;
		double nx = right_edge - bw;
		if (nx > width * 0.42) {
			bool hov = st->hover_type == HIT_CLIP;
			double nh = bar_h - 10.0 * sc;
			if (hov) {
				pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, nx, cy - nh / 2.0, bw, nh, nh * 0.5);
				cairo_fill(cr);
			}
			double gs = fmin(bw - 8.0 * sc, nh * 0.58);
			if (gs < 8.0)
				gs = 8.0;
			draw_clipboard_glyph(st, cr, nx + bw / 2.0, cy, gs,
				hov ? st->theme.fg : st->theme.fg_dim, 1.0);
			add_hit(st, nx, strip_top, bw, bar_h, HIT_CLIP, 0);
			right_edge = nx - gap;
		}
	}

	/* Notification bell (always shown; red dot marks unread notifications). */
	if (right_edge > width * 0.45) {
		double bw = fmax(bar_h - 10.0 * sc, 22.0 * sc);
		if (bw > 36.0 * sc)
			bw = 36.0 * sc;
		double nx = right_edge - bw;
		if (nx > width * 0.42) {
			bool hov = st->hover_type == HIT_NOTIF;
			double nh = bar_h - 10.0 * sc;
			if (hov) {
				pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, nx, cy - nh / 2.0, bw, nh, nh * 0.5);
				cairo_fill(cr);
			}
			double gs = fmin(bw - 8.0 * sc, nh * 0.62);
			if (gs < 8.0)
				gs = 8.0;
			draw_bell_glyph(st, cr, nx + bw / 2.0, cy, gs,
				hov ? st->theme.accent : st->theme.fg_dim, 1.0,
				st->notif_count > 0, sc);
			add_hit(st, nx, strip_top, bw, bar_h, HIT_NOTIF, 0);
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
	if (!draw_start_icon(st, cr, sx + start_w / 2.0, cy, btn_h * 0.72, 1.0)) {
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
		} else if (item_is_settings_icon(it)) {
			draw_settings_glyph(st, cr, bx + bw / 2.0, cy, bh * 0.27,
				it->active ? st->theme.accent : st->theme.fg_dim, dim);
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
		if (it->nmembers > 1) {
			double isz = fmin(bh * 0.76, bw * 0.76);
			draw_count_badge(st, cr, font, sc, bx + bw / 2.0 + isz * 0.42,
				cy + isz * 0.38, it->nmembers);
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
		const struct bar_hit *h = NULL;
		if (st->hover_type == HIT_APP)
			h = find_hit(st, HIT_APP, st->hover_index);
		else if (st->hover_type == HIT_TRAY ||
				st->hover_type == HIT_WORKSPACES)
			h = find_hit(st, st->hover_type, st->hover_index);
		else
			h = find_hit(st, st->hover_type, 0);
		const char *text = NULL;
		char tbuf[128];
		char meshbuf[192];
		if (h) {
			switch (h->type) {
			case HIT_START: text = "Start"; break;
			case HIT_APP:
				if (h->index >= 0 && h->index < st->nitems)
					text = st->items[h->index].label;
				break;
			case HIT_CLOCK: text = "Calendar"; break;
			case HIT_TRAY: text = "Quick settings"; break;
			case HIT_QUICK: text = "Quick settings"; break;
			case HIT_NOTIF:
				snprintf(tbuf, sizeof(tbuf), st->notif_count > 0 ? "Notifications (%d)" : "Notifications",
					st->notif_count);
				text = tbuf;
				break;
			case HIT_MESH: text = mesh_tip_text(st, meshbuf, sizeof(meshbuf)); break;
			case HIT_CLIP: text = "Clipboard"; break;
			case HIT_WORKSPACES:
				snprintf(tbuf, sizeof(tbuf), "Workspace %d", h->index + 1);
				text = tbuf;
				break;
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

/* ---- modern taskbar style ------------------------------------------------ */

static void set_rgba_alpha(cairo_t *cr, uint32_t color, double alpha) {
	double r, g, b, a;
	ptheme_rgba(color, &r, &g, &b, &a);
	if (alpha < 0.0)
		alpha = 0.0;
	if (alpha > 1.0)
		alpha = 1.0;
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static uint32_t mix_color(uint32_t a, uint32_t b, double t) {
	if (t <= 0.0)
		return a;
	if (t >= 1.0)
		return b;
	double ar, ag, ab, aa, br, bg, bb, ba;
	ptheme_rgba(a, &ar, &ag, &ab, &aa);
	ptheme_rgba(b, &br, &bg, &bb, &ba);
	double r = ar + (br - ar) * t;
	double g = ag + (bg - ag) * t;
	double bl = ab + (bb - ab) * t;
	double al = aa + (ba - aa) * t;
	uint32_t ir = (uint32_t)lround(fmax(0.0, fmin(1.0, r)) * 255.0);
	uint32_t ig = (uint32_t)lround(fmax(0.0, fmin(1.0, g)) * 255.0);
	uint32_t ib = (uint32_t)lround(fmax(0.0, fmin(1.0, bl)) * 255.0);
	uint32_t ia = (uint32_t)lround(fmax(0.0, fmin(1.0, al)) * 255.0);
	return (ir << 24) | (ig << 16) | (ib << 8) | ia;
}

static double ease_out_cubic(double t) {
	if (t <= 0.0)
		return 0.0;
	if (t >= 1.0)
		return 1.0;
	double u = 1.0 - t;
	return 1.0 - u * u * u;
}

static bool hover_key_match(int type, int index, int want_type, int want_index) {
	if (type != want_type)
		return false;
	if (want_type == HIT_APP || want_type == HIT_TRAY ||
			want_type == HIT_WORKSPACES)
		return index == want_index;
	return true;
}

/* Opacity (0..1) of one element's hover highlight; the previously hovered
 * element fades out while the new one fades in using an ease-out curve. */
static double hover_alpha(const struct bar_state *st, int type, int index, int64_t now) {
	if (!st || type == HIT_NONE)
		return 0.0;
	bool anim = st->config.animations && st->style == BAR_STYLE_MODERN && st->hover_animating;
	double p = 1.0;
	if (anim) {
		double t = HOVER_ANIM_MS > 0
			? (double)(now - st->hover_anim_start) / (double)HOVER_ANIM_MS : 1.0;
		if (t < 0.0)
			t = 0.0;
		if (t > 1.0)
			t = 1.0;
		p = ease_out_cubic(t);
	}
	if (hover_key_match(st->hover_type, st->hover_index, type, index))
		return p;
	if (anim && hover_key_match(st->hover_prev_type, st->hover_prev_index, type, index))
		return 1.0 - p;
	return 0.0;
}

static void hover_set(struct bar_state *st, int type, int index) {
	if (!st)
		return;
	if (hover_key_match(st->hover_type, st->hover_index, type, index))
		return;
	bool anim = st->config.animations && st->style == BAR_STYLE_MODERN;
	if (anim) {
		st->hover_prev_type = st->hover_type;
		st->hover_prev_index = st->hover_index;
		st->hover_anim_start = now_ms();
		st->hover_animating = true;
	} else {
		st->hover_prev_type = HIT_NONE;
		st->hover_prev_index = 0;
		st->hover_animating = false;
	}
	st->hover_type = type;
	st->hover_index = index;
}

static void paint_hover_pill(cairo_t *cr, uint32_t color, double x, double y,
		double w, double h, double r, double alpha, double sc) {
	if (alpha <= 0.001)
		return;
	double fr, fg, fb, fa;
	ptheme_rgba(color, &fr, &fg, &fb, &fa);
	/* Soft fill plus a thin outline so hover reads clearly on both dark and
	 * light glass without changing the control's size. */
	cairo_set_source_rgba(cr, fr, fg, fb, fa * 0.11 * alpha);
	pui_rrect(cr, x, y, w, h, r);
	cairo_fill(cr);
	double lw = 1.0 * sc;
	double inset = lw * 0.5;
	if (w > lw * 2.0 && h > lw * 2.0) {
		cairo_set_source_rgba(cr, fr, fg, fb, fa * 0.18 * alpha);
		cairo_set_line_width(cr, lw);
		pui_rrect(cr, x + inset, y + inset, w - lw, h - lw,
			fmax(0.0, r - inset));
		cairo_stroke(cr);
	}
}

/* Four-point Polaris star used as the start button glyph. */
static void draw_polaris_star(cairo_t *cr, double cx, double cy, double r) {
	double w = r * 0.30;
	cairo_new_sub_path(cr);
	for (int i = 0; i < 4; i++) {
		double a0 = -BAR_PI / 2.0 + i * BAR_PI / 2.0;
		double a1 = a0 + BAR_PI / 2.0;
		double x0 = cx + cos(a0) * r, y0 = cy + sin(a0) * r;
		double x1 = cx + cos(a1) * r, y1 = cy + sin(a1) * r;
		double c1x = cx + cos(a0 + 0.55) * w, c1y = cy + sin(a0 + 0.55) * w;
		double c2x = cx + cos(a1 - 0.55) * w, c2y = cy + sin(a1 - 0.55) * w;
		if (i == 0)
			cairo_move_to(cr, x0, y0);
		cairo_curve_to(cr, c1x, c1y, c2x, c2y, x1, y1);
	}
	cairo_close_path(cr);
}

static void draw_volume_glyph(struct bar_state *st, cairo_t *cr, double cx, double cy, double s,
		uint32_t color, double alpha, int pct, bool muted, bool known) {
	const char *icon = muted ? "speaker-mute" :
		(!known || pct <= 0 ? "speaker-0" :
		(pct < 34 ? "speaker-1" : "speaker-2"));
	if (draw_bundled_glyph(st, cr, icon, cx, cy, s, color, alpha))
		return;
	double u = s / 2.0;
	cairo_save(cr);
	set_rgba_alpha(cr, color, alpha);
	cairo_set_line_width(cr, fmax(1.0, s * 0.085));
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	double x0 = cx - u * 0.90;
	double x1 = cx - u * 0.38;
	double x2 = cx + u * 0.02;
	double ty = u * 0.34;
	cairo_move_to(cr, x0, cy - ty * 0.55);
	cairo_line_to(cr, x1, cy - ty * 0.55);
	cairo_line_to(cr, x2, cy - u * 0.92);
	cairo_line_to(cr, x2, cy + u * 0.92);
	cairo_line_to(cr, x1, cy + ty * 0.55);
	cairo_line_to(cr, x0, cy + ty * 0.55);
	cairo_close_path(cr);
	cairo_fill(cr);
	if (muted) {
		double ax = cx + u * 0.36, bx = cx + u * 0.90;
		double ay = cy - u * 0.38, dy = cy + u * 0.38;
		cairo_move_to(cr, ax, ay);
		cairo_line_to(cr, bx, dy);
		cairo_move_to(cr, bx, ay);
		cairo_line_to(cr, ax, dy);
		cairo_stroke(cr);
	} else if (!known) {
		/* Unknown volume: speaker body only. */
	} else {
		int waves = pct <= 0 ? 0 : (pct < 34 ? 1 : (pct < 67 ? 2 : 3));
		double ox = cx + u * 0.10;
		for (int i = 0; i < waves; i++) {
			double r = u * (0.32 + i * 0.24);
			cairo_new_sub_path(cr);
			cairo_arc(cr, ox, cy, r, -BAR_PI * 0.25, BAR_PI * 0.25);
			cairo_stroke(cr);
		}
		if (waves == 0) {
			cairo_arc(cr, cx + u * 0.45, cy, fmax(0.8, s * 0.06), 0, 2 * BAR_PI);
			cairo_fill(cr);
		}
	}
	cairo_restore(cr);
}

static void draw_wifi_glyph(struct bar_state *st, cairo_t *cr, double cx, double cy, double s,
		uint32_t color, double alpha, int pct, bool down, bool known) {
	const char *icon = (down || !known) ? "wifi-off" :
		(pct < 25 ? "wifi-1" : (pct < 50 ? "wifi-2" :
		(pct < 75 ? "wifi-3" : "wifi-4")));
	if (draw_bundled_glyph(st, cr, icon, cx, cy, s, color, alpha))
		return;
	double u = s / 2.0;
	cairo_save(cr);
	set_rgba_alpha(cr, color, alpha);
	cairo_set_line_width(cr, fmax(1.0, s * 0.09));
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	double ox = cx, oy = cy + u * 0.62;
	if (down || !known) {
		cairo_arc(cr, ox, oy, fmax(0.9, s * 0.07), 0, 2 * BAR_PI);
		cairo_fill(cr);
		cairo_move_to(cr, cx - u * 0.72, cy - u * 0.72);
		cairo_line_to(cr, cx + u * 0.72, cy + u * 0.72);
		cairo_stroke(cr);
	} else {
		int arcs = 3;
		if (pct >= 0) {
			if (pct < 25)
				arcs = 1;
			else if (pct < 50)
				arcs = 2;
		}
		static const double radii[3] = { 0.42, 0.86, 1.30 };
		for (int i = 0; i < arcs; i++) {
			double r = u * radii[i];
			cairo_new_sub_path(cr);
			cairo_arc(cr, ox, oy, r, -BAR_PI * 0.75, -BAR_PI * 0.25);
			cairo_stroke(cr);
		}
		cairo_arc(cr, ox, oy, fmax(0.9, s * 0.08), 0, 2 * BAR_PI);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

static void draw_eth_glyph(struct bar_state *st, cairo_t *cr, double cx, double cy, double s,
		uint32_t color, double alpha) {
	if (draw_bundled_glyph(st, cr, "ethernet", cx, cy, s, color, alpha))
		return;
	double u = s / 2.0;
	cairo_save(cr);
	set_rgba_alpha(cr, color, alpha);
	cairo_set_line_width(cr, fmax(1.0, s * 0.10));
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	double dx = u * 0.36;
	double lx = cx - dx;
	cairo_move_to(cr, lx, cy - u * 0.80);
	cairo_line_to(cr, lx, cy + u * 0.80);
	cairo_stroke(cr);
	cairo_move_to(cr, lx - u * 0.30, cy - u * 0.48);
	cairo_line_to(cr, lx, cy - u * 0.82);
	cairo_line_to(cr, lx + u * 0.30, cy - u * 0.48);
	cairo_stroke(cr);
	double rx = cx + dx;
	cairo_move_to(cr, rx, cy - u * 0.80);
	cairo_line_to(cr, rx, cy + u * 0.80);
	cairo_stroke(cr);
	cairo_move_to(cr, rx - u * 0.30, cy + u * 0.48);
	cairo_line_to(cr, rx, cy + u * 0.82);
	cairo_line_to(cr, rx + u * 0.30, cy + u * 0.48);
	cairo_stroke(cr);
	cairo_restore(cr);
}

static void draw_battery_glyph(struct bar_state *st, cairo_t *cr, double cx, double cy, double s,
		uint32_t color, double alpha, int pct, bool charging, bool known) {
	const char *icon = charging ? "battery-charge" :
		(!known ? "battery-5" : (pct <= 15 ? "battery-2" :
		(pct <= 50 ? "battery-5" : (pct <= 85 ? "battery-8" : "battery-10"))));
	if (draw_bundled_glyph(st, cr, icon, cx, cy, s, color, alpha))
		return;
	double u = s / 2.0;
	double bw = u * 1.62, bh = u * 0.92;
	double bx = cx - bw / 2.0 - u * 0.10, by = cy - bh / 2.0;
	cairo_save(cr);
	set_rgba_alpha(cr, color, alpha);
	cairo_set_line_width(cr, fmax(1.0, s * 0.085));
	cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
	pui_rrect(cr, bx, by, bw, bh, bh * 0.24);
	cairo_stroke(cr);
	/* Terminal nub. */
	double nx = bx + bw + u * 0.02;
	double nh = bh * 0.40;
	pui_rrect(cr, nx, cy - nh / 2.0, u * 0.16, nh, u * 0.08);
	cairo_fill(cr);
	if (charging) {
		/* Lightning bolt across the body. */
		uint32_t boltc = color;
		double br, bg, bb, ba;
		ptheme_rgba(boltc, &br, &bg, &bb, &ba);
		cairo_set_source_rgba(cr, br, bg, bb, (ba == 0 ? 1.0 : ba) * alpha);
		double mx = bx + bw / 2.0;
		cairo_move_to(cr, mx + u * 0.10, by + bh * 0.10);
		cairo_line_to(cr, mx - u * 0.26, cy + bh * 0.02);
		cairo_line_to(cr, mx - u * 0.02, cy + bh * 0.02);
		cairo_line_to(cr, mx - u * 0.14, by + bh * 0.90);
		cairo_line_to(cr, mx + u * 0.28, cy - bh * 0.02);
		cairo_line_to(cr, mx + u * 0.04, cy - bh * 0.02);
		cairo_close_path(cr);
		cairo_fill(cr);
	} else if (known && pct > 0) {
		double frac = pct > 100 ? 1.0 : pct / 100.0;
		if (frac < 0.08)
			frac = 0.08;
		double pad = bh * 0.18;
		double fillw = (bw - 2.0 * pad) * frac;
		pui_rrect(cr, bx + pad, by + pad, fillw, bh - 2.0 * pad, bh * 0.12);
		cairo_fill(cr);
	}
	cairo_restore(cr);
}

/* ------------------------------------------------------------------ modern bar drawing */

struct bar_draw {
	struct bar_state *st;
	cairo_t *cr;
	const char *font;
	double sc;
	double strip_top, bar_h;
	double px, py, pw, ph, pr;
	double pad, gap, cy, btn_y, btn_h, pill_r;
	double icon_sz;
	double content_l, content_r;
	double content_t, content_b;
	bool vertical, top, dark;
	int64_t now;
};

static void bar_layout_zone_measure(struct bar_draw *d, int zone, double *out_w,
		int *out_n);
static int bar_zone_spacer_count(struct bar_draw *d, int zone);
static double bar_token_measure(struct bar_draw *d, int tok);
static void collect_items(struct bar_state *st);
static bool tray_idx_shown(struct bar_draw *d, int i);

static bool bar_geom_init(struct bar_draw *d, struct bar_state *st, cairo_t *cr,
		int width, int height) {
	memset(d, 0, sizeof(*d));
	d->st = st;
	d->cr = cr;
	d->font = st->config.font[0] ? st->config.font : "Sans 10";
	d->sc = ui_scale_of(st);
	d->vertical = bar_is_vertical(st);
	d->top = strcmp(bar_edge_of(st), "top") == 0;
	d->dark = ptheme_config_shell_dark(&st->config);
	d->now = now_ms();
	int tip = bar_tip_px(st);
	double bar_h = d->vertical ? width : height - tip;
	if (!d->vertical && bar_h < 8) {
		bar_h = height;
		tip = 0;
	}
	if (bar_h < 8 || width < 8)
		return false;
	d->strip_top = d->vertical ? 0 : (d->top ? 0.0 : (double)tip);
	d->bar_h = bar_h;
	double mx = 0, my = 0;
	if (st->config.bar_floating) {
		double m = st->config.bar_margin * d->sc;
		if (d->vertical) {
			mx = m;
			my = m;
		} else {
			mx = m;
			my = fmin(2.0 * d->sc + m * 0.25, bar_h * 0.12);
		}
	}
	if (d->vertical) {
		if (mx > width * 0.22)
			mx = width * 0.22;
		if (my > height * 0.08)
			my = height * 0.08;
		d->px = mx;
		d->pw = width - 2 * mx;
		d->py = my;
		d->ph = height - 2 * my;
		if (st->config.bar_length > 0 && strcmp(st->config.bar_length_mode, "fit") != 0) {
			double want = st->config.bar_length * d->sc;
			if (want < 80 * d->sc)
				want = 80 * d->sc;
			if (want < d->ph) {
				if (strcmp(st->config.bar_alignment, "left") == 0)
					d->py = my;
				else if (strcmp(st->config.bar_alignment, "right") == 0)
					d->py = height - my - want;
				else
					d->py = (height - want) / 2.0;
				d->ph = want;
			}
		}
	} else {
		if (mx > width * 0.06)
			mx = width * 0.06;
		if (my > bar_h * 0.12)
			my = bar_h * 0.12;
		d->px = mx;
		d->py = d->strip_top + my;
		d->pw = width - 2 * mx;
		d->ph = bar_h - 2 * my;
		if (d->pw < 24 || d->ph < 10)
			return false;
		if (st->config.bar_length > 0 && strcmp(st->config.bar_length_mode, "fit") != 0) {
			double want = st->config.bar_length * d->sc;
			if (want < 80 * d->sc)
				want = 80 * d->sc;
			if (want < d->pw) {
				if (strcmp(st->config.bar_alignment, "left") == 0)
					d->px = 0;
				else if (strcmp(st->config.bar_alignment, "right") == 0)
					d->px = width - want;
				else
					d->px = (width - want) / 2.0;
				d->pw = want;
			}
		}
	}
	d->pr = fmin((double)st->config.bar_radius * d->sc, fmin(d->pw, d->ph) / 2.0);
	if (d->pr < 0)
		d->pr = 0;
	d->pad = fmin(6.0 * d->sc, fmin(d->pw, d->ph) * 0.22);
	double gap = st->config.bar_spacing * d->sc;
	if (gap < 1.0)
		gap = 1.0;
	d->gap = fmin(gap, 16.0 * d->sc);
	d->cy = d->py + d->ph / 2.0;
	d->btn_h = d->ph - 6.0 * d->sc;
	if (d->btn_h > 40.0 * d->sc)
		d->btn_h = 40.0 * d->sc;
	if (d->btn_h < 10.0)
		d->btn_h = d->ph - 2.0;
	if (d->btn_h < 6.0)
		d->btn_h = d->ph;
	if (d->vertical && d->btn_h > d->pw - 2.0 * d->pad)
		d->btn_h = d->pw - 2.0 * d->pad;
	if (d->btn_h < 6.0)
		d->btn_h = 6.0;
	d->btn_y = d->cy - d->btn_h / 2.0;
	d->pill_r = d->btn_h * 0.5;
	d->icon_sz = st->config.bar_icon_size > 0 ? st->config.bar_icon_size * d->sc : d->btn_h * 0.60;
	if (d->icon_sz > d->btn_h * 0.72)
		d->icon_sz = d->btn_h * 0.72;
	if (d->icon_sz < 6.0)
		d->icon_sz = 6.0;
	d->content_l = d->px + d->pad;
	d->content_r = d->px + d->pw - d->pad;
	d->content_t = d->py + d->pad;
	d->content_b = d->py + d->ph - d->pad;
	/* Panel length "fit" (Plasma Fit Content): shrink pill to measured items only. Edit mode keeps full size. Icons untouched. */
	if (strcmp(st->config.bar_length_mode, "fit") == 0 && !st->bar_edit) {
		collect_items(st);
		if (d->vertical) {
			double bw = d->btn_h; double vgap = fmax(3.0 * d->sc, d->gap * 0.6); double total = 0; int zones_used = 0;
			for (int z = 0; z < 3; z++) {
				double h = 0; int n = 0; struct bar_arrangement *a = &st->arrangement; int seen = 0, rem_tokens = 0;
				for (int i = 0; i < a->n[z]; i++) { int tk2 = a->zone[z][i]; if (bar_token_visible(st, tk2) && tk2 != TOK_SPACER) rem_tokens++; }
				for (int i = 0; i < a->n[z]; i++) {
					int tok = a->zone[z][i]; if (!bar_token_visible(st, tok)) continue;
					if (tok == TOK_SPACER) { if (seen > 0 && rem_tokens > 0) { if (n) h += vgap; h += bw; n++; } continue; }
					seen++; rem_tokens--;
					double th = 0;
					if (tok == TOK_APPS) th = st->nitems > 0 ? st->nitems * (bw + 3.0 * d->sc) - 3.0 * d->sc : 0;
					else if (tok == TOK_TRAY) { int cnt = 0; for (int k = 0; k < BAR_MAX_TRAY; k++) if (tray_idx_shown(d, k)) cnt++; cnt += sni_chip_slots(st); th = cnt > 0 ? cnt * (bw + 3.0 * d->sc) - 3.0 * d->sc : 0; }
					else th = bw;
					if (th <= 0) continue;
					if (n) h += vgap;
					h += th; n++;
				}
				if (h > 0) { if (zones_used) total += vgap; total += h; zones_used++; }
			}
			if (total > 0) { double want = total + 2.0 * d->pad; if (want < 80 * d->sc) want = 80 * d->sc;
				if (want < d->ph) { if (strcmp(st->config.bar_alignment, "left") == 0) d->py = my; else if (strcmp(st->config.bar_alignment, "right") == 0) d->py = height - my - want; else d->py = (height - want) / 2.0; d->ph = want; d->pr = fmin((double)st->config.bar_radius * d->sc, fmin(d->pw, d->ph) / 2.0); if (d->pr < 0) d->pr = 0; d->cy = d->py + d->ph / 2.0; d->content_t = d->py + d->pad; d->content_b = d->py + d->ph - d->pad; } }
		} else {
			double zws[3]; int zns[3]; double total = 0; int zused = 0;
			for (int z = 0; z < 3; z++) { bar_layout_zone_measure(d, z, &zws[z], &zns[z]); if (zws[z] > 0) { if (zused) total += d->gap; total += zws[z]; zused++; } }
			if (total > 0) { double want = total + 2.0 * d->pad; if (want < 80 * d->sc) want = 80 * d->sc;
				if (want < d->pw) { if (strcmp(st->config.bar_alignment, "left") == 0) d->px = mx; else if (strcmp(st->config.bar_alignment, "right") == 0) d->px = width - mx - want; else d->px = (width - want) / 2.0; d->pw = want; d->pr = fmin((double)st->config.bar_radius * d->sc, fmin(d->pw, d->ph) / 2.0); if (d->pr < 0) d->pr = 0; d->content_l = d->px + d->pad; d->content_r = d->px + d->pw - d->pad; } }
		}
	}
	return true;
}

static void bar_paint_body(struct bar_draw *d) {
	struct bar_state *st = d->st;
	cairo_t *cr = d->cr;
	/* Polaris Shell background: the taskbar Look controls also style every
	 * other Polaris Shell surface through pshell_style_resolve(). */
	struct pshell_style shell_style;
	pshell_style_resolve_config(&shell_style, &st->config,
		d->dark ? 0.58 : 0.62);
	double op = shell_style.opacity;
	if (st->config.bar_floating) {
		cairo_save(cr);
		/* Three widening shadow layers, biased downward so the bar floats
		 * above the desktop without a heavy blur pass. */
		for (int i = 3; i >= 1; i--) {
			double grow = i * 2.0 * d->sc;
			double a = i == 3 ? 0.05 : (i == 2 ? 0.075 : 0.10);
			cairo_set_source_rgba(cr, 0, 0, 0,
				(d->dark ? a : a * 0.55) * fmax(op, 0.25));
			pui_rrect(cr, d->px - grow * 0.5, d->py + 1.5 * d->sc - grow * 0.25,
				d->pw + grow, d->ph + grow * 0.5, d->pr + grow * 0.5);
			cairo_fill(cr);
		}
		cairo_restore(cr);
	}
	if (shell_style.glass)
		pui_glass_sync(&st->glass, "polaris-bar", false);
	cairo_save(cr);
	pui_rrect(cr, d->px, d->py, d->pw, d->ph, d->pr);
	cairo_clip(cr);
	pshell_style_fill_water(&shell_style, &st->glass.g, cr, st->glass.x, st->glass.y, 1.0,
		st->theme.bg, st->glass.have_rect, &st->config, &st->theme,
		pshell_flow_time(&st->config));
	cairo_pattern_t *sheen = cairo_pattern_create_linear(0, d->py, 0, d->py + d->ph);
	if (sheen && cairo_pattern_status(sheen) == CAIRO_STATUS_SUCCESS) {
		double sa = (d->dark ? 0.075 : 0.14) * op;
		cairo_pattern_add_color_stop_rgba(sheen, 0.0, 1, 1, 1, sa);
		cairo_pattern_add_color_stop_rgba(sheen, 0.48, 1, 1, 1, sa * 0.25);
		cairo_pattern_add_color_stop_rgba(sheen, 1.0, 1, 1, 1, 0.0);
		cairo_set_source(cr, sheen);
		cairo_paint(cr);
	}
	if (sheen)
		cairo_pattern_destroy(sheen);
	/* Subtle inner shade along the lower edge gives the pill depth. */
	cairo_pattern_t *shade = cairo_pattern_create_linear(0, d->py + d->ph * 0.62,
		0, d->py + d->ph);
	if (shade && cairo_pattern_status(shade) == CAIRO_STATUS_SUCCESS) {
		double sa = (d->dark ? 0.20 : 0.12) * op;
		cairo_pattern_add_color_stop_rgba(shade, 0.0, 0, 0, 0, 0.0);
		cairo_pattern_add_color_stop_rgba(shade, 1.0, 0, 0, 0, sa);
		cairo_set_source(cr, shade);
		cairo_paint(cr);
	}
	if (shade)
		cairo_pattern_destroy(shade);
	cairo_restore(cr);
	set_rgba_alpha(cr, st->theme.border, fmax(op, 0.45));
	cairo_set_line_width(cr, 1.0 * d->sc);
	pui_rrect(cr, d->px + 0.5 * d->sc, d->py + 0.5 * d->sc,
		d->pw - d->sc, d->ph - d->sc, fmax(0.0, d->pr - 0.5 * d->sc));
	cairo_stroke(cr);
	double r2, g2, b2, a2;
	ptheme_rgba(st->theme.fg, &r2, &g2, &b2, &a2);
	cairo_set_source_rgba(cr, r2, g2, b2, (d->dark ? 0.07 : 0.28) * fmax(op, 0.4));
	cairo_set_line_width(cr, 1.0);
	pui_rrect(cr, d->px + 1.5 * d->sc, d->py + 1.5 * d->sc,
		d->pw - 3.0 * d->sc, d->ph - 3.0 * d->sc, fmax(0.0, d->pr - 1.5 * d->sc));
	cairo_stroke(cr);
}

static double bar_text_w(struct bar_draw *d, const char *text) {
	return pui_text_width(d->cr, d->font, d->sc, text ? text : "");
}

static double bar_tray_w(struct bar_draw *d) {
	double w = d->btn_h + 6.0 * d->sc;
	if (w > 36.0 * d->sc)
		w = 36.0 * d->sc;
	if (w < 18.0 * d->sc)
		w = 18.0 * d->sc;
	return w;
}

static bool tray_idx_cfg_show(const struct bar_state *st, int i) {
	if (i == 0)
		return st->config.bar_show_tray_battery;
	if (i == 1)
		return st->config.bar_show_tray_network;
	if (i == 2)
		return st->config.bar_show_tray_volume;
	return false;
}

static bool tray_idx_shown(struct bar_draw *d, int i) {
	if (!tray_idx_cfg_show(d->st, i))
		return false;
	if (i == 0)
		return d->st->bat[0] != 0;
	if (i == 1)
		return d->st->net[0] != 0;
	return true;
}

static int tray_total_slots(struct bar_draw *d) {
	int n = 0;
	for (int i = 0; i < BAR_MAX_TRAY; i++)
		if (tray_idx_shown(d, i))
			n++;
	return n + sni_chip_slots(d->st);
}

static double bar_media_w(struct bar_draw *d) {
	double w = 104.0 * d->sc;
	if (w < 64.0 * d->sc)
		w = 64.0 * d->sc;
	return w;
}

static double bar_notif_measure(struct bar_draw *d, char *lbl, size_t lcap,
		char *shortlbl, size_t scap) {
	struct bar_state *st = d->st;
	(void)st;
	if (lbl && lcap)
		lbl[0] = 0;
	if (shortlbl && scap)
		shortlbl[0] = 0;
	return fmax(d->btn_h, 22.0 * d->sc);
}

static double bar_app_item_w(struct bar_draw *d, struct bar_item *it) {
	if (!d->st->config.bar_labels)
		return d->btn_h;
	char shortlbl[64];
	double twmax = 110.0 * d->sc;
	pui_ellipsize(d->cr, d->font, d->sc, it->label, twmax, shortlbl, sizeof(shortlbl));
	return d->btn_h + bar_text_w(d, shortlbl) + 8.0 * d->sc;
}

static double bar_clock_w(struct bar_draw *d) {
	const char *txt = d->st->clock_str[0] ? d->st->clock_str : "--:--";
	double w = bar_text_w(d, txt) + 20.0 * d->sc;
	if (w < 48.0 * d->sc)
		w = 48.0 * d->sc;
	return w;
}

static double bar_token_measure(struct bar_draw *d, int tok) {
	struct bar_state *st = d->st;
	switch (tok) {
	case TOK_START:
		return d->btn_h + 12.0 * d->sc;
	case TOK_SHOWDESK:
		return fmax(d->btn_h * 0.82, 20.0 * d->sc);
	case TOK_APPS: {
		double w = 0;
		double ig = fmax(3.0 * d->sc, 1.0);
		for (int i = 0; i < st->nitems; i++) {
			double iw = bar_app_item_w(d, &st->items[i]);
			if (i)
				w += ig;
			w += iw;
		}
		return w;
	}
	case TOK_TRAY: {
		int n = tray_total_slots(d);
		if (!n)
			return 0;
		double w = n * bar_tray_w(d) + (n - 1) * 2.0 * d->sc;
		if (st->media.active)
			w += bar_media_w(d) - bar_tray_w(d);
		return w;
	}
	case TOK_NOTIF:
		return bar_notif_measure(d, NULL, 0, NULL, 0);
	case TOK_QUICK:
		return fmax(d->btn_h, 22.0 * d->sc);
	case TOK_MESH:
		return bar_tray_w(d);
	case TOK_CLIP:
		return fmax(d->btn_h, 22.0 * d->sc);
	case TOK_WORKSPACES:
		return BAR_WORKSPACES * fmax(13.0 * d->sc, 11.0) + 10.0 * d->sc;
	case TOK_CLOCK:
		return bar_clock_w(d);
	case TOK_SPACER:
		return fmax(10.0 * d->sc, 8.0);
	default:
		return 0;
	}
}

static void bar_draw_apps(struct bar_draw *d, double x, double limit) {
	struct bar_state *st = d->st;
	cairo_t *cr = d->cr;
	double sc = d->sc;
	double ig = fmax(3.0 * d->sc, 1.0);
	double ax = x;
	for (int i = 0; i < st->nitems; i++) {
		struct bar_item *it = &st->items[i];
		double bw = bar_app_item_w(d, it);
		double bh = d->btn_h;
		double need = (ax > x ? ig : 0) + bw;
		if (ax + need > limit + 0.5)
			break;
		if (ax > x)
			ax += ig;
		double bx = ax, by = d->btn_y;
		it->x = bx;
		it->y = by;
		it->w = bw;
		it->h = bh;
		bool dragging = st->drag_pin >= 0 && st->drag_active &&
			it->kind == 0 && it->index == st->drag_pin;
		if (it->kind == 0 && st->npin_slots < BAR_MAX_PINS) {
			st->pin_slot_x[st->npin_slots] = bx;
			st->pin_slot_w[st->npin_slots] = bw;
			st->npin_slots++;
		}
		double tile_r = fmin(7.0 * sc, bh * 0.42);
		double ha = hover_alpha(st, HIT_APP, i, d->now);
		if (it->active) {
			double ar, ag, ab, aa;
			ptheme_rgba(st->theme.accent, &ar, &ag, &ab, &aa);
			cairo_set_source_rgba(cr, ar, ag, ab, aa * 0.20);
			pui_rrect(cr, bx, by, bw, bh, tile_r);
			cairo_fill(cr);
		}
		paint_hover_pill(cr, st->theme.accent, bx, by, bw, bh, tile_r, ha, sc);
		if (it->active) {
			double ar, ag, ab, aa;
			ptheme_rgba(st->theme.accent, &ar, &ag, &ab, &aa);
			cairo_set_source_rgba(cr, ar, ag, ab, aa * 0.65);
			cairo_set_line_width(cr, 1.0 * sc);
			pui_rrect(cr, bx + 0.5 * sc, by + 0.5 * sc,
				bw - sc, bh - sc, fmax(0.0, tile_r - 0.5 * sc));
			cairo_stroke(cr);
		}
		double dim = (it->minimized || it->other_ws) ? 0.55 : (dragging ? 0.4 : 1.0);
		bool labels = st->config.bar_labels;
		double box_x = bx;
		double box_w = bh;
		double icx = box_x + box_w / 2.0;
		cairo_surface_t *icon = NULL;
		if (st->icons && it->icon[0]) {
			double want = d->icon_sz * pui_app_scale(d->st->app);
			int ipx = (int)ceil(want - 0.5);
			if (ipx < 8)
				ipx = 8;
			icon = pui_icon_cache_get(st->icons, it->icon, ipx);
		}
		if (icon) {
			int iw = cairo_image_surface_get_width(icon);
			int ih = cairo_image_surface_get_height(icon);
			double isz = d->icon_sz;
			if (iw > 0 && ih > 0) {
				double k = isz / (double)(iw > ih ? iw : ih);
				double dw = iw * k, dh = ih * k;
				cairo_save(cr);
				cairo_translate(cr, icx - dw / 2.0, d->cy - dh / 2.0);
				cairo_scale(cr, k, k);
				cairo_set_source_surface(cr, icon, 0, 0);
				cairo_paint_with_alpha(cr, dim);
				cairo_restore(cr);
			}
		} else if (item_is_settings_icon(it)) {
			draw_settings_glyph(d->st, cr, icx, d->cy, bh * 0.31,
				it->active ? st->theme.accent : st->theme.fg_dim, dim);
		} else {
			double tile = fmin(bh * 0.58, box_w * 0.58);
			double tx = box_x + (box_w - tile) / 2.0;
			double ty = d->cy - tile / 2.0;
			uint32_t bcol = it->active ? st->theme.accent : st->theme.border;
			double br, bg, bb, ba;
			ptheme_rgba(bcol, &br, &bg, &bb, &ba);
			cairo_set_source_rgba(cr, br, bg, bb,
				ba * (it->active ? 0.30 : 0.75) * dim);
			pui_rrect(cr, tx, ty, tile, tile, tile * 0.24);
			cairo_fill(cr);
			if (it->active) {
				ptheme_rgba(st->theme.accent, &br, &bg, &bb, &ba);
				cairo_set_source_rgba(cr, br, bg, bb, 0.9 * dim);
				cairo_set_line_width(cr, 1.2 * sc);
				pui_rrect(cr, tx, ty, tile, tile, tile * 0.24);
				cairo_stroke(cr);
			}
			uint32_t fcol = it->active ? st->theme.accent
				: (it->minimized || it->other_ws ? st->theme.fg_dim : st->theme.fg);
			pui_draw_text(cr, d->font, sc, it->badge, tx, ty, tile, tile, fcol, 1, false);
		}
		if (it->nmembers > 1)
			draw_count_badge(st, cr, d->font, sc, icx + d->icon_sz * 0.42,
				d->cy + d->icon_sz * 0.38, it->nmembers);
		if (labels) {
			double lx = bx + bh + 4.0 * sc;
			double lw = bw - bh - 8.0 * sc;
			if (lw > 4.0) {
				char shortlbl[128];
				pui_ellipsize(cr, d->font, sc, it->label, lw, shortlbl, sizeof(shortlbl));
				uint32_t tcol = it->active ? st->theme.fg : st->theme.fg_dim;
				set_rgba_alpha(cr, tcol, dim);
				pui_draw_text(cr, d->font, sc, shortlbl, lx, d->strip_top, lw,
					d->bar_h, tcol, 0, false);
			}
		}
		if (it->running) {
			double ind_h = fmax(2.0, 2.5 * sc);
			double ind_y = by + bh - ind_h - 1.0 * sc;
			double iw = it->active ? fmin(16.0 * sc, bw * 0.4) : 4.5 * sc;
			if (it->active)
				set_rgba_alpha(cr, st->theme.accent, 0.95);
			else {
				double r, g, b, a;
				ptheme_rgba(st->theme.fg_dim, &r, &g, &b, &a);
				cairo_set_source_rgba(cr, r, g, b, a * 0.85 * (0.45 + 0.55 * ha));
			}
			pui_rrect(cr, bx + (box_w - iw) / 2.0, ind_y, iw, ind_h, ind_h / 2.0);
			cairo_fill(cr);
		}
		add_hit(st, bx, d->strip_top, bw, d->bar_h, HIT_APP, i);
		ax += bw;
	}
}

static bool ws_occupied(const struct bar_state *st, int ws) {
	for (int i = 0; i < st->nwindows; i++)
		if (st->windows[i].ws == ws)
			return true;
	return false;
}

static double bar_workspaces_w(const struct bar_draw *d) {
	return BAR_WORKSPACES * fmax(13.0 * d->sc, 11.0) + 10.0 * d->sc;
}

static double bar_draw_workspaces(struct bar_draw *d, double x, double limit) {
	struct bar_state *st = d->st;
	cairo_t *cr = d->cr;
	double sc = d->sc;
	double w = bar_workspaces_w(d);
	if (w > limit - x)
		return 0;
	double y = d->strip_top;
	double h = d->bar_h;
	double pad = 5.0 * sc;
	double cell = (w - 2.0 * pad) / (double)BAR_WORKSPACES;
	double py = d->btn_y, ph = d->btn_h;
	double sr, sg, sb, sa;
	ptheme_rgba(st->theme.selection, &sr, &sg, &sb, &sa);
	cairo_set_source_rgba(cr, sr, sg, sb, sa * 0.55);
	pui_rrect(cr, x, py, w, ph, d->pill_r);
	cairo_fill(cr);
	for (int i = 0; i < BAR_WORKSPACES; i++) {
		double cx0 = x + pad + i * cell;
		double cx = cx0 + cell / 2.0;
		double cy = d->cy;
		bool active = i == st->ws;
		bool occ = ws_occupied(st, i);
		double ha = active ? 0.0 : hover_alpha(st, HIT_WORKSPACES, i, d->now);
		if (ha > 0.001)
			paint_hover_pill(cr, st->theme.accent, cx0 + 1.0 * sc,
				py + 3.0 * sc, cell - 2.0 * sc, ph - 6.0 * sc,
				fmax(2.0, (ph - 6.0 * sc) * 0.4), ha, sc);
		double r = active ? fmax(3.4 * sc, 3.0) : fmax(2.2 * sc, 2.0);
		uint32_t col = active ? st->theme.accent
			: mix_color(st->theme.fg_dim, st->theme.fg, ha);
		double alpha = active ? 1.0 : (occ ? 0.95 : 0.55);
		set_rgba_alpha(cr, col, alpha);
		cairo_new_sub_path(cr);
		cairo_arc(cr, cx, cy, r, 0.0, 2.0 * BAR_PI);
		cairo_fill(cr);
		add_hit(st, cx0, y, cell, h, HIT_WORKSPACES, i);
	}
	return w;
}

/* ------------------------------------------------- tray/media widget drawing */
static void draw_media_note(cairo_t *cr, double cx, double cy, double sz, uint32_t col) {
	set_rgba_alpha(cr, col, 1.0);
	double hx = cx - sz * 0.22, hy = cy + sz * 0.34, r = sz * 0.30;
	cairo_new_sub_path(cr);
	cairo_arc(cr, hx, hy, r, 0, 2.0 * BAR_PI);
	cairo_fill(cr);
	cairo_set_line_width(cr, fmax(1.2, sz * 0.18));
	cairo_move_to(cr, hx + r, hy - 0.2 * r);
	cairo_line_to(cr, hx + r, cy - sz * 0.52);
	cairo_curve_to(cr, hx + r + sz * 0.38, cy - sz * 0.42,
		cx + sz * 0.42, cy - sz * 0.28, cx + sz * 0.42, cy - sz * 0.04);
	cairo_stroke(cr);
}

static void draw_sni_icon_at(struct bar_state *st, cairo_t *cr, double cx,
		double cy, double size, const struct bar_sni *s, double ga) {
	cairo_surface_t *icon = NULL;
	if (st->icons) {
		double want = size * pui_app_scale(st->app);
		int px = (int)ceil(want - 0.5);
		if (px < 8)
			px = 8;
		if (s->icon_file[0])
			icon = pui_icon_cache_get(st->icons, s->icon_file, px);
		if (!icon && s->icon[0])
			icon = pui_icon_cache_get(st->icons, s->icon, px);
	}
	if (icon) {
		int iw = cairo_image_surface_get_width(icon);
		int ih = cairo_image_surface_get_height(icon);
		if (iw > 0 && ih > 0) {
			double k = size / (double)(iw > ih ? iw : ih);
			double dw = iw * k, dh = ih * k;
			cairo_save(cr);
			cairo_translate(cr, cx - dw / 2.0, cy - dh / 2.0);
			cairo_scale(cr, k, k);
			cairo_set_source_surface(cr, icon, 0, 0);
			cairo_paint_with_alpha(cr, 0.72 + 0.28 * ga);
			cairo_restore(cr);
			if (s->attention) {
				set_rgba_alpha(cr, st->theme.accent, 1.0);
				cairo_set_line_width(cr, 1.5);
				cairo_arc(cr, cx, cy, size * 0.62, 0, 2.0 * BAR_PI);
				cairo_stroke(cr);
			}
			return;
		}
	}
	/* Letter badge fallback when the icon theme lacks the requested name. */
	double tile = fmin(size * 1.15, size + 6.0);
	double tx = cx - tile / 2.0, ty = cy - tile / 2.0;
	set_rgba_alpha(cr, mix_color(st->theme.border, st->theme.fg, ga), 1.0);
	pui_rrect(cr, tx, ty, tile, tile, tile * 0.28);
	cairo_fill(cr);
	char ch[2] = { 0, 0 };
	ch[0] = s->title[0] ? s->title[0] : '?';
	if (ch[0] >= 'a' && ch[0] <= 'z')
		ch[0] = (char)(ch[0] - 32);
	pui_draw_text(cr, "Sans 8", 1.0, ch, tx, ty, tile, tile, st->theme.bg, 1, false);
	if (s->attention) {
		set_rgba_alpha(cr, st->theme.accent, 1.0);
		cairo_set_line_width(cr, 1.5);
		cairo_arc(cr, cx, cy, size * 0.66, 0, 2.0 * BAR_PI);
		cairo_stroke(cr);
	}
}

static void draw_media_pill(struct bar_draw *d, double x, double y, double w,
		double h, double ga) {
	struct bar_state *st = d->st;
	cairo_t *cr = d->cr;
	double sc = d->sc;
	paint_hover_pill(cr, st->theme.accent, x, d->btn_y, w, d->btn_h, d->pill_r, ga, sc);
	bool playing = strcmp(st->media.status, "Playing") == 0;
	uint32_t ncol = playing ? st->theme.accent
		: mix_color(st->theme.fg_dim, st->theme.fg, ga);
	draw_media_note(cr, x + 12.0 * sc, y + h / 2.0, 10.0 * sc, ncol);
	double tx = x + 21.0 * sc;
	double tw = w - 26.0 * sc;
	if (tw > 4.0) {
		char tbuf[96];
		pui_ellipsize(cr, d->font, sc, st->media.title, tw, tbuf, sizeof(tbuf));
		pui_draw_text(cr, d->font, sc, tbuf, tx, y, tw, h, st->theme.fg, 0, false);
	}
}

static double bar_draw_token_h(struct bar_draw *d, int tok, double x, double limit) {
	struct bar_state *st = d->st;
	cairo_t *cr = d->cr;
	double avail = limit - x;
	if (avail <= 0.5)
		return 0;
	double y = d->strip_top;
	double h = d->bar_h;
	double cy = d->cy, btn_y = d->btn_y, btn_h = d->btn_h, pill_r = d->pill_r;
	double sc = d->sc;
	switch (tok) {
	case TOK_START: {
		double w = d->btn_h + 12.0 * sc;
		if (w > avail)
			return 0;
		double a = hover_alpha(st, HIT_START, 0, d->now);
		paint_hover_pill(cr, st->theme.accent, x, btn_y, w, btn_h, pill_r, a, sc);
		if (!draw_start_icon(st, cr, x + w / 2.0, cy, btn_h * 0.62, 1.0)) {
			set_rgba_alpha(cr, st->theme.accent, 1.0);
			draw_polaris_star(cr, x + w / 2.0, cy, btn_h * 0.30);
			cairo_fill(cr);
		}
		add_hit(st, x, y, w, h, HIT_START, 0);
		return w;
	}
	case TOK_SHOWDESK: {
		double w = fmax(btn_h * 0.82, 20.0 * sc);
		if (w > avail)
			return 0;
		double a = hover_alpha(st, HIT_SHOWDESK, 0, d->now);
		paint_hover_pill(cr, st->theme.accent, x, btn_y, w, btn_h, pill_r, a, sc);
		double hw = 2.2 * sc, hh = fmin(15.0 * sc, d->ph * 0.46);
		set_rgba_alpha(cr, mix_color(st->theme.fg_dim, st->theme.accent, a), 1.0);
		pui_rrect(cr, x + (w - hw) / 2.0, cy - hh / 2.0, hw, hh, hw / 2.0);
		cairo_fill(cr);
		add_hit(st, x, y, w, h, HIT_SHOWDESK, 0);
		return w;
	}
	case TOK_APPS: {
		double before = st->npin_slots;
		bar_draw_apps(d, x, limit);
		double used = 0;
		int drawn = 0;
		for (int i = 0; i < st->nitems; i++) {
			struct bar_item *it = &st->items[i];
			if (it->w <= 0 || it->x < x - 0.5 || it->x + it->w > limit + 0.5)
				continue;
			used = it->x + it->w - x;
			drawn++;
		}
		(void)before;
		(void)drawn;
		return used;
	}
	case TOK_TRAY: {
		double tw = bar_tray_w(d);
		double gs = fmin(tw - 8.0 * sc, btn_h * 0.56);
		if (gs < 8.0 * sc)
			gs = fmin(btn_h, tw) * 0.62;
		if (gs < 6.0)
			gs = 6.0;
		double gx = x;
		bool any = false;
		for (int i = 0; i < BAR_MAX_TRAY; i++) {
			if (!tray_idx_shown(d, i)) {
				st->tray_tip[i][0] = 0;
				continue;
			}
			if (gx + tw > limit + 0.5)
				break;
			bool known = false, flag = false;
			int pct = 0;
			const char *tip_label = NULL;
			switch (i) {
			case 0:
				known = st->bat_known;
				flag = st->bat_charging;
				pct = st->bat_pct >= 0 ? st->bat_pct : 0;
				tip_label = st->bat[0] ? st->bat : "Battery";
				break;
			case 1:
				known = st->net_known;
				flag = (st->net_mode != 1);
				pct = st->wifi_pct;
				tip_label = st->net[0] ? st->net : "Network";
				break;
			case 2:
				known = st->vol_known;
				flag = st->vol_muted;
				pct = st->vol_pct;
				tip_label = st->vol[0] ? st->vol : "Volume";
				break;
			default:
				break;
			}
			if (tip_label && *tip_label)
				copy_label(st->tray_tip[i], sizeof(st->tray_tip[i]), tip_label);
			double ga = hover_alpha(st, HIT_TRAY, i, d->now);
			paint_hover_pill(cr, st->theme.accent, gx, btn_y, tw, btn_h, pill_r, ga, sc);
			double gcx = gx + tw / 2.0;
			uint32_t gcol = mix_color(st->theme.fg_dim, st->theme.fg, ga);
			if (i == 0 && known && pct <= 15 && !flag)
				gcol = st->theme.urgent;
			double ga_alpha = known || i == 2 ? 1.0 : 0.85;
			switch (i) {
			case 0:
				draw_battery_glyph(st, cr, gcx, cy, gs, gcol, ga_alpha, pct, flag, known);
				break;
			case 1:
				if (st->net_mode == 2)
					draw_eth_glyph(st, cr, gcx, cy, gs, gcol, ga_alpha);
				else if (st->net_mode == 1)
					draw_wifi_glyph(st, cr, gcx, cy, gs, gcol, ga_alpha, pct, false, known);
				else
					draw_wifi_glyph(st, cr, gcx, cy, gs, gcol, ga_alpha, -1, true, known);
				break;
			case 2:
				draw_volume_glyph(st, cr, gcx, cy, gs, gcol, ga_alpha, pct, flag, known);
				break;
			default:
				break;
			}
			add_hit(st, gx, y, tw, h, HIT_TRAY, i);
			gx += tw + 2.0 * sc;
			any = true;
		}
		int sni_shown = st->nsnis < BAR_SNI_VISIBLE ? st->nsnis : BAR_SNI_VISIBLE;
		for (int i = 0; i < sni_shown; i++) {
			if (gx + tw > limit + 0.5)
				break;
			struct bar_sni *sn = &st->snis[i];
			int hi = HIT_TRAY_SNI_BASE + i;
			double ga = hover_alpha(st, HIT_TRAY, hi, d->now);
			paint_hover_pill(cr, st->theme.accent, gx, btn_y, tw, btn_h, pill_r, ga, sc);
			draw_sni_icon_at(st, cr, gx + tw / 2.0, cy, gs, sn, ga);
			add_hit(st, gx, y, tw, h, HIT_TRAY, hi);
			gx += tw + 2.0 * sc;
			any = true;
		}
		if (st->nsnis > BAR_SNI_VISIBLE && gx + tw <= limit + 0.5) {
			int hi = HIT_TRAY_OVERFLOW;
			double ga = hover_alpha(st, HIT_TRAY, hi, d->now);
			paint_hover_pill(cr, st->theme.accent, gx, btn_y, tw, btn_h, pill_r, ga, sc);
			set_rgba_alpha(cr, mix_color(st->theme.fg_dim, st->theme.fg, ga), 1.0);
			double dot = fmax(1.4, gs * 0.13);
			for (int k = -1; k <= 1; k++) {
				cairo_new_sub_path(cr);
				cairo_arc(cr, gx + tw / 2.0 + k * dot * 2.8, cy, dot, 0, 2.0 * BAR_PI);
				cairo_fill(cr);
			}
			add_hit(st, gx, y, tw, h, HIT_TRAY, hi);
			gx += tw + 2.0 * sc;
			any = true;
		}
		if (st->media.active) {
			double mw = bar_media_w(d);
			if (gx + mw <= limit + 0.5) {
				int hi = HIT_TRAY_MEDIA;
				double ga = hover_alpha(st, HIT_TRAY, hi, d->now);
				draw_media_pill(d, gx, y, mw, h, ga);
				add_hit(st, gx, y, mw, h, HIT_TRAY, hi);
				gx += mw + 2.0 * sc;
				any = true;
			}
		}
		return any ? gx - x - 2.0 * sc : 0;
	}
	case TOK_NOTIF: {
		double tw = bar_notif_measure(d, NULL, 0, NULL, 0);
		if (tw <= 0 || tw > avail)
			return 0;
		double na = hover_alpha(st, HIT_NOTIF, 0, d->now);
		paint_hover_pill(cr, st->theme.accent, x, btn_y, tw, btn_h, pill_r, na, sc);
		double gs = fmin(fmax(tw - 8.0 * sc, 8.0), btn_h * 0.62);
		draw_bell_glyph(st, cr, x + tw / 2.0, cy, gs,
			mix_color(st->theme.fg_dim, st->theme.accent, na), 1.0,
			st->notif_count > 0, sc);
		add_hit(st, x, y, tw, h, HIT_NOTIF, 0);
		return tw;
	}
	case TOK_QUICK: {
		double tw = fmax(btn_h, 22.0 * sc);
		if (tw > avail)
			return 0;
		double qa = hover_alpha(st, HIT_QUICK, 0, d->now);
		paint_hover_pill(cr, st->theme.accent, x, btn_y, tw, btn_h, pill_r, qa, sc);
		double qs = fmin(fmax(tw - 8.0 * sc, 8.0), btn_h * 0.58);
		draw_quick_glyph(st, cr, x + tw / 2.0, cy, qs,
			mix_color(st->theme.fg_dim, st->theme.fg, qa), 1.0, sc);
		add_hit(st, x, y, tw, h, HIT_QUICK, 0);
		return tw;
	}
	case TOK_CLIP: {
		double tw = fmax(btn_h, 22.0 * sc);
		if (tw > avail)
			return 0;
		double ca = hover_alpha(st, HIT_CLIP, 0, d->now);
		paint_hover_pill(cr, st->theme.accent, x, btn_y, tw, btn_h, pill_r, ca, sc);
		double cs = fmin(fmax(tw - 8.0 * sc, 8.0), btn_h * 0.58);
		draw_clipboard_glyph(st, cr, x + tw / 2.0, cy, cs,
			mix_color(st->theme.fg_dim, st->theme.fg, ca), 1.0);
		add_hit(st, x, y, tw, h, HIT_CLIP, 0);
		return tw;
	}
	case TOK_MESH: {
		double tw = bar_tray_w(d);
		if (tw > avail)
			return 0;
		double gs = fmin(tw - 8.0 * sc, btn_h * 0.66);
		if (gs < 8.0 * sc)
			gs = fmin(btn_h, tw) * 0.62;
		if (gs < 6.0)
			gs = 6.0;
		double ma = hover_alpha(st, HIT_MESH, 0, d->now);
		paint_hover_pill(cr, st->theme.accent, x, btn_y, tw, btn_h, pill_r, ma, sc);
		uint32_t mcol = mix_color(st->theme.fg_dim, st->theme.fg, ma);
		if (st->mesh_count > 0)
			mcol = mix_color(mcol, st->theme.accent, 0.65);
		set_rgba_alpha(cr, mcol, st->mesh_count > 0 ? 1.0 : 0.8);
		double mcx = x + tw / 2.0;
		double dx = gs * 0.34, dy = gs * 0.28;
		double x1 = mcx - dx, y1 = cy + dy * 0.5;
		double x2 = mcx + dx, y2 = cy + dy * 0.5;
		double x3 = mcx, y3 = cy - dy;
		double dot = fmax(1.2 * sc, gs * 0.11);
		cairo_set_line_width(cr, fmax(1.0, gs * 0.075));
		cairo_move_to(cr, x1, y1);
		cairo_line_to(cr, x2, y2);
		cairo_line_to(cr, x3, y3);
		cairo_close_path(cr);
		cairo_stroke(cr);
		double dots[3][2] = { { x1, y1 }, { x2, y2 }, { x3, y3 } };
		for (int k = 0; k < 3; k++) {
			cairo_new_sub_path(cr);
			cairo_arc(cr, dots[k][0], dots[k][1], dot, 0.0, 2.0 * BAR_PI);
			cairo_fill(cr);
		}
		add_hit(st, x, y, tw, h, HIT_MESH, 0);
		return tw;
	}
	case TOK_WORKSPACES:
		return bar_draw_workspaces(d, x, limit);
	case TOK_CLOCK: {
		double w = bar_clock_w(d);
		if (w > avail)
			return 0;
		const char *txt = st->clock_str[0] ? st->clock_str : "--:--";
		double ca = hover_alpha(st, HIT_CLOCK, 0, d->now);
		paint_hover_pill(cr, st->theme.accent, x, btn_y, w, btn_h, pill_r, ca, sc);
		pui_draw_text(cr, d->font, sc, txt, x, y, w, h, st->theme.fg, 1, false);
		add_hit(st, x, y, w, h, HIT_CLOCK, 0);
		return w;
	}
	default:
		return 0;
	}
}

static void bar_layout_zone_measure(struct bar_draw *d, int zone, double *out_w,
		int *out_n) {
	struct bar_arrangement *a = &d->st->arrangement;
	double w = 0;
	int n = 0;
	for (int i = 0; i < a->n[zone]; i++) {
		int tok = a->zone[zone][i];
		if (!bar_token_visible(d->st, tok))
			continue;
		double tw = bar_token_measure(d, tok);
		if (tw <= 0)
			continue;
		if (n)
			w += d->gap;
		w += tw;
		n++;
	}
	*out_w = w;
	*out_n = n;
}

static double bar_zone_apps_desired(struct bar_draw *d, int zone) {
	struct bar_arrangement *a = &d->st->arrangement;
	for (int i = 0; i < a->n[zone]; i++) {
		int tok = a->zone[zone][i];
		if (tok == TOK_APPS && bar_token_visible(d->st, tok))
			return bar_token_measure(d, TOK_APPS);
	}
	return 0;
}

static void bar_reduce_apps(struct bar_draw *d, int zone, double *width, double reduce) {
	struct bar_arrangement *a = &d->st->arrangement;
	double apps = bar_zone_apps_desired(d, zone);
	if (apps <= 0 || reduce <= 0)
		return;
	double min_keep = d->st->nitems > 0 ? fmin(apps, d->btn_h) : 0;
	double can = apps - min_keep;
	if (can > reduce)
		can = reduce;
	if (can > 0)
		*width -= can;
	(void)a;
}

static int bar_zone_spacer_count(struct bar_draw *d, int zone) {
	/* Only spacers between two visible widgets flex; a leading or trailing
	 * spacer has nothing to push against and stays out of the way. */
	struct bar_arrangement *a = &d->st->arrangement;
	int tokens = 0;
	for (int i = 0; i < a->n[zone]; i++) {
		int tok = a->zone[zone][i];
		if (bar_token_visible(d->st, tok) && tok != TOK_SPACER)
			tokens++;
	}
	int seen = 0, remaining = tokens, n = 0;
	for (int i = 0; i < a->n[zone]; i++) {
		int tok = a->zone[zone][i];
		if (!bar_token_visible(d->st, tok))
			continue;
		if (tok == TOK_SPACER) {
			if (seen > 0 && remaining > 0)
				n++;
		} else {
			seen++;
			remaining--;
		}
	}
	return n;
}

static void draw_zone_tokens(struct bar_draw *d, int zone, double x, double w,
		double extra) {
	if (w <= 0.5)
		return;
	struct bar_arrangement *a = &d->st->arrangement;
	int nsp = bar_zone_spacer_count(d, zone);
	double each = (nsp > 0 && extra > 0) ? extra / nsp : 0;
	int tokens = 0;
	for (int i = 0; i < a->n[zone]; i++) {
		int tok = a->zone[zone][i];
		if (bar_token_visible(d->st, tok) && tok != TOK_SPACER)
			tokens++;
	}
	/* Pre-measure so the right zone stays anchored to the right edge even
	 * when a spacer lets it grow leftwards. */
	double total = 0;
	int pseen = 0, prem = tokens, pdrawn = 0;
	for (int i = 0; i < a->n[zone]; i++) {
		int tok = a->zone[zone][i];
		if (!bar_token_visible(d->st, tok))
			continue;
		if (tok == TOK_SPACER) {
			bool interior = pseen > 0 && prem > 0;
			if (!interior)
				continue;
			if (pdrawn)
				total += d->gap;
			total += bar_token_measure(d, TOK_SPACER) + each;
			pdrawn++;
			continue;
		}
		double tw = bar_token_measure(d, tok);
		if (tw <= 0)
			continue;
		if (pdrawn)
			total += d->gap;
		total += tw;
		pdrawn++;
		pseen++;
		prem--;
	}
	cairo_t *cr = d->cr;
	cairo_save(cr);
	cairo_rectangle(cr, x, d->py, w, d->ph);
	cairo_clip(cr);
	double limit = x + w;
	double cur = (zone == 2 && total <= w) ? limit - total : x;
	int drawn = 0, seen = 0, rem = tokens;
	for (int i = 0; i < a->n[zone]; i++) {
		int tok = a->zone[zone][i];
		if (!bar_token_visible(d->st, tok))
			continue;
		double tw = bar_token_measure(d, tok);
		if (tw <= 0)
			continue;
		if (tok == TOK_SPACER) {
			bool interior = seen > 0 && rem > 0;
			if (!interior)
				continue;
			if (drawn)
				cur += d->gap;
			if (cur >= limit - 0.5)
				break;
			cur += bar_token_measure(d, TOK_SPACER) + each;
			drawn++;
			continue;
		}
		if (drawn)
			cur += d->gap;
		if (cur >= limit - 0.5)
			break;
		double used = bar_draw_token_h(d, tok, cur, limit);
		if (used <= 0.5)
			break;
		cur += used;
		drawn++;
		seen++;
		rem--;
	}
	cairo_restore(cr);
}

static const char *bar_token_label(int tok) {
	switch (tok) {
	case TOK_START: return "Start";
	case TOK_SHOWDESK: return "Desktop";
	case TOK_APPS: return "Apps";
	case TOK_TRAY: return "Tray";
	case TOK_NOTIF: return "Notify";
	case TOK_QUICK: return "Quick";
	case TOK_MESH: return "Mesh";
	case TOK_CLIP: return "Clipboard";
	case TOK_WORKSPACES: return "Workspaces";
	case TOK_CLOCK: return "Clock";
	case TOK_SPACER: return "Spacer";
	default: return "?";
	}
}

static const char *bar_token_show_key(int tok) {
	switch (tok) {
	case TOK_START: return "bar_show_start";
	case TOK_SHOWDESK: return "bar_show_showdesk";
	case TOK_APPS: return "bar_show_apps";
	case TOK_NOTIF: return "bar_show_notifications";
	case TOK_MESH: return "bar_show_mesh";
	case TOK_WORKSPACES: return "workspace_switcher";
	case TOK_CLOCK: return "bar_show_clock";
	default: return NULL;
	}
}

static void edit_send_arrangement(struct bar_state *st, struct bar_arrangement *a);

static bool edit_token_active(const struct bar_state *st, int tok) {
	if (tok == TOK_SPACER)
		return arrangement_has(&st->arrangement, tok);
	return bar_token_visible(st, tok);
}

static void edit_toggle_token(struct bar_state *st, int tok) {
	if (tok < 0 || tok >= TOK_COUNT)
		return;
	if (tok == TOK_SPACER) {
		struct bar_arrangement a = st->arrangement;
		if (arrangement_has(&a, TOK_SPACER))
			arrangement_remove(&a, TOK_SPACER);
		else
			arrangement_add(&a, 2, TOK_SPACER);
		st->arrangement = a;
		edit_send_arrangement(st, &a);
		return;
	}
	if (!arrangement_has(&st->arrangement, tok)) {
		/* Widget was not part of the saved arrangement: place it first. */
		struct bar_arrangement a = st->arrangement;
		arrangement_add(&a, 2, tok);
		st->arrangement = a;
		edit_send_arrangement(st, &a);
	}
	if (tok == TOK_TRAY) {
		bool want = !tray_any_visible(st);
		const char *v = want ? "on" : "off";
		bar_ipc_cmd_fmt("set-config bar_show_tray_volume %s", v);
		bar_ipc_cmd_fmt("set-config bar_show_tray_network %s", v);
		bar_ipc_cmd_fmt("set-config bar_show_tray_battery %s", v);
		/* Optimistic local update so the chip responds immediately. */
		pconfig_apply_kv(&st->config, "bar_show_tray_volume", v);
		pconfig_apply_kv(&st->config, "bar_show_tray_network", v);
		pconfig_apply_kv(&st->config, "bar_show_tray_battery", v);
		return;
	}
	const char *key = bar_token_show_key(tok);
	if (!key)
		return;
	bool want = !bar_token_visible(st, tok);
	const char *v = want ? "on" : "off";
	bar_ipc_cmd_fmt("set-config %s %s", key, v);
	pconfig_apply_kv(&st->config, key, v);
}

static void edit_cycle_edge(struct bar_state *st) {
	const char *cur = bar_edge_of(st);
	const char *next = "bottom";
	if (strcmp(cur, "bottom") == 0)
		next = "top";
	else if (strcmp(cur, "top") == 0)
		next = "left";
	else if (strcmp(cur, "left") == 0)
		next = "right";
	bar_ipc_cmd_fmt("set-config bar_position %s", next);
	pconfig_apply_kv(&st->config, "bar_position", next);
}

static void edit_toggle_floating(struct bar_state *st) {
	const char *v = st->config.bar_floating ? "off" : "on";
	bar_ipc_cmd_fmt("set-config bar_floating %s", v);
	pconfig_apply_kv(&st->config, "bar_floating", v);
}

static void edit_adjust_height(struct bar_state *st, int delta) {
	int h = st->config.bar_height + delta;
	if (h < 16)
		h = 16;
	if (h > 96)
		h = 96;
	char v[16];
	snprintf(v, sizeof(v), "%d", h);
	bar_ipc_cmd_fmt("set-config bar_height %s", v);
	pconfig_apply_kv(&st->config, "bar_height", v);
}

static void edit_reset(struct bar_state *st) {
	static const char *kv[][2] = {
		{ "bar_position", "bottom" },
		{ "bar_height", "45" },
		{ "bar_arrangement",
			"left:start,showdesk,apps;center:;right:tray,quick,notifications,mesh,clock" },
		{ "bar_floating", "on" },
		{ "bar_show_start", "on" },
		{ "bar_show_showdesk", "on" },
		{ "bar_show_apps", "on" },
		{ "bar_show_clock", "on" },
		{ "bar_show_tray_volume", "on" },
		{ "bar_show_tray_network", "on" },
		{ "bar_show_tray_battery", "on" },
		{ "bar_show_notifications", "on" },
		{ "bar_show_mesh", "on" },
	};
	char line[128];
	for (size_t i = 0; i < sizeof(kv) / sizeof(kv[0]); i++) {
		snprintf(line, sizeof(line), "set-config %s %s", kv[i][0], kv[i][1]);
		bar_ipc_cmd(line);
		pconfig_apply_kv(&st->config, kv[i][0], kv[i][1]);
	}
	arrangement_parse(st->config.bar_arrangement, &st->arrangement, true);
}

static void edit_send_arrangement(struct bar_state *st, struct bar_arrangement *a) {
	char buf[PCONFIG_ARRANGEMENT_LEN];
	arrangement_serialize(a, buf, sizeof(buf));
	bar_ipc_cmd_fmt("set-config bar_arrangement %s", buf);
	pconfig_apply_kv(&st->config, "bar_arrangement", buf);
	/* Re-parse from the canonical string so hidden/missing tokens agree. */
	arrangement_parse(st->config.bar_arrangement, &st->arrangement, true);
}

static void edit_finish_drag(struct bar_state *st, int tok, double pos) {
	if (tok < 0 || tok >= TOK_COUNT)
		return;
	struct bar_arrangement a = st->arrangement;
	arrangement_remove(&a, tok);
	double min = st->edit_axis_min, max = st->edit_axis_max;
	double span = max - min;
	if (span < 1.0)
		span = 1.0;
	int zone = 0;
	double rel = (pos - min) / span;
	if (rel >= 2.0 / 3.0)
		zone = 2;
	else if (rel >= 1.0 / 3.0)
		zone = 1;
	int ins = 0;
	for (int i = 0; i < st->nedit_chips; i++) {
		struct edit_chip *c = &st->edit_chips[i];
		if (c->tok == tok)
			continue;
		double cpos = bar_is_vertical(st) ? c->cy : c->cx;
		if (c->zone == zone && cpos < pos)
			ins++;
	}
	arrangement_insert(&a, zone, tok, ins);
	st->arrangement = a;
	edit_send_arrangement(st, &a);
}

static void draw_edit_bar(struct bar_draw *d) {
	struct bar_state *st = d->st;
	cairo_t *cr = d->cr;
	double sc = d->sc;
	st->nedit_chips = 0;
	cairo_save(cr);
	pui_rrect(cr, d->px, d->py, d->pw, d->ph, d->pr);
	cairo_clip(cr);
	cairo_restore(cr);

	/* Ensure every widget can be placed while editing. */
	struct bar_arrangement a = st->arrangement;
	for (int tok = 0; tok < TOK_COUNT; tok++)
		if (!arrangement_has(&a, tok))
			arrangement_add(&a, 2, tok);

	double h = d->btn_h;
	const char *labels[6];
	char edge_lbl[48], float_lbl[16];
	snprintf(edge_lbl, sizeof(edge_lbl), "Edge: %s", bar_edge_of(st));
	snprintf(float_lbl, sizeof(float_lbl), "%s",
		st->config.bar_floating ? "Float" : "Flat");
	labels[0] = edge_lbl;
	labels[1] = float_lbl;
	labels[2] = "H-";
	labels[3] = "H+";
	labels[4] = "Reset";
	labels[5] = "Save";
	int kinds[6] = { HIT_EDIT_EDGE, HIT_EDIT_FLOAT, HIT_EDIT_HMINUS,
		HIT_EDIT_HPLUS, HIT_EDIT_RESET, HIT_EDIT_SAVE };

	if (!d->vertical) {
		double cw[6];
		double total_c = 0;
		for (int i = 0; i < 6; i++) {
			cw[i] = bar_text_w(d, labels[i]) + 18.0 * sc;
			if (cw[i] < 36.0 * sc)
				cw[i] = 36.0 * sc;
			total_c += cw[i] + d->gap;
		}
		double cx = d->content_r - (total_c - d->gap);
		if (cx < d->content_l)
			cx = d->content_l;
		for (int i = 0; i < 6; i++) {
			double w = cw[i];
			if (cx + w > d->content_r + 0.5)
				w = d->content_r - cx;
			if (w > 6.0) {
				bool primary = kinds[i] == HIT_EDIT_SAVE;
				if (primary)
					set_rgba_alpha(cr, st->theme.accent, 0.85);
				else
					pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, cx, d->btn_y, w, h, d->pill_r);
				cairo_fill(cr);
				pui_rgba(cr, primary ? st->theme.accent : st->theme.border);
				cairo_set_line_width(cr, 1.0 * sc);
				pui_rrect(cr, cx + 0.5 * sc, d->btn_y + 0.5 * sc,
					fmax(0.0, w - sc), fmax(0.0, h - sc),
					fmax(0.0, d->pill_r - 0.5 * sc));
				cairo_stroke(cr);
				pui_draw_text(cr, d->font, sc, labels[i], cx, d->strip_top, w,
					d->bar_h, primary ? ptheme_ink_on(st->theme.accent) : st->theme.fg, 1, false);
				add_hit(st, cx, d->strip_top, w, d->bar_h, kinds[i], 0);
			}
			cx += cw[i] + d->gap;
		}
		double zone_r = fmax(d->content_l + 40.0 * sc,
			d->content_r - (total_c - d->gap) - d->gap * 2.0);
		st->edit_axis_min = d->content_l;
		st->edit_axis_max = zone_r;
		/* Lay chips per zone. */
		double zw[3] = { 0, 0, 0 };
		for (int z = 0; z < 3; z++) {
			double w = 0;
			for (int i = 0; i < a.n[z]; i++) {
				double cw2 = bar_text_w(d, bar_token_label(a.zone[z][i])) + 16.0 * sc;
				if (cw2 < 34.0 * sc)
					cw2 = 34.0 * sc;
				if (i)
					w += d->gap * 0.5;
				w += cw2;
			}
			zw[z] = w;
		}
		double avail = zone_r - d->content_l;
		double zx[3];
		zx[0] = d->content_l;
		zx[2] = zone_r - zw[2];
		if (zx[2] < d->content_l)
			zx[2] = d->content_l;
		double midl = d->content_l + fmin(zw[0] + d->gap, avail * 0.4);
		double midr = zone_r - fmin(zw[2] + d->gap, avail * 0.4);
		if (midr < midl)
			midr = midl;
		zx[1] = midl + (midr - midl - zw[1]) / 2.0;
		if (zx[1] < midl)
			zx[1] = midl;
		for (int z = 0; z < 3; z++) {
			double x = zx[z];
			for (int i = 0; i < a.n[z]; i++) {
				int tok = a.zone[z][i];
				double cw2 = bar_text_w(d, bar_token_label(tok)) + 16.0 * sc;
				if (cw2 < 34.0 * sc)
					cw2 = 34.0 * sc;
				if (i)
					x += d->gap * 0.5;
				if (x + cw2 > zone_r + 0.5 && z != 2)
					break;
				bool on = edit_token_active(st, tok);
				bool dragging = st->edit_drag_tok == tok && st->edit_drag_active;
				if (on)
					set_rgba_alpha(cr, st->theme.accent, dragging ? 0.18 : 0.32);
				else
					pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, x, d->btn_y, cw2, h, fmin(d->pill_r, 10.0 * sc));
				cairo_fill(cr);
				pui_rgba(cr, on ? st->theme.accent : st->theme.border);
				cairo_set_line_width(cr, 1.0 * sc);
				pui_rrect(cr, x + 0.5 * sc, d->btn_y + 0.5 * sc,
					fmax(0.0, cw2 - sc), fmax(0.0, h - sc),
					fmax(0.0, fmin(d->pill_r, 10.0 * sc) - 0.5 * sc));
				cairo_stroke(cr);
				set_rgba_alpha(cr, on ? st->theme.fg : st->theme.fg_dim,
					dragging ? 0.5 : 1.0);
				pui_draw_text(cr, d->font, sc, bar_token_label(tok), x,
					d->strip_top, cw2, d->bar_h,
					on ? st->theme.fg : st->theme.fg_dim, 1, false);
				if (st->nedit_chips < TOK_COUNT) {
					struct edit_chip *c = &st->edit_chips[st->nedit_chips++];
					c->tok = tok;
					c->zone = z;
					c->x = x;
					c->y = d->btn_y;
					c->w = cw2;
					c->h = h;
					c->cx = x + cw2 / 2.0;
					c->cy = d->btn_y + h / 2.0;
				}
				add_hit(st, x, d->strip_top, cw2, d->bar_h, HIT_EDIT_ITEM, tok);
				x += cw2;
			}
		}
		if (st->edit_drag_tok >= 0 && st->edit_drag_active) {
			double ix = st->edit_drag_pos;
			if (ix < d->content_l)
				ix = d->content_l;
			if (ix > zone_r)
				ix = zone_r;
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, ix - 1.5 * sc, d->btn_y, 3.0 * sc, h, 1.5 * sc);
			cairo_fill(cr);
		}
	} else {
		/* Vertical edit: icon chips stacked from the top, icon controls at
		 * the bottom. The bar is too narrow for readable text labels. */
		double cw2 = d->content_r - d->content_l;
		if (cw2 > 34.0 * sc)
			cw2 = 34.0 * sc;
		if (cw2 < 12.0)
			cw2 = fmax(8.0, d->pw - 2.0 * d->pad);
		double cx = d->px + (d->pw - cw2) / 2.0;
		double chip_h = cw2;
		double cgap = fmax(2.0 * sc, 1.5);
		st->edit_axis_min = d->content_t;
		st->edit_axis_max = d->content_b;

		/* Controls at the bottom: edge, float, height, reset, save. */
		double ctl_y0 = d->content_b - (6.0 * chip_h + 5.0 * cgap);
		if (ctl_y0 < d->content_t)
			ctl_y0 = d->content_t;
		for (int i = 0; i < 6; i++) {
			double by = ctl_y0 + i * (chip_h + cgap);
			if (by + chip_h > d->content_b + 0.5)
				break;
			bool primary = kinds[i] == HIT_EDIT_SAVE;
			if (primary)
				set_rgba_alpha(cr, st->theme.accent, 0.85);
			else
				pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, cx, by, cw2, chip_h, fmin(6.0 * sc, cw2 * 0.32));
			cairo_fill(cr);
			pui_rgba(cr, primary ? st->theme.accent : st->theme.border);
			cairo_set_line_width(cr, 1.0 * sc);
			pui_rrect(cr, cx + 0.5 * sc, by + 0.5 * sc,
				fmax(0.0, cw2 - sc), fmax(0.0, chip_h - sc),
				fmax(0.0, fmin(6.0 * sc, cw2 * 0.32) - 0.5 * sc));
			cairo_stroke(cr);
			double ccx = cx + cw2 / 2.0, ccy = by + chip_h / 2.0;
			uint32_t icol = primary ? ptheme_ink_on(st->theme.accent) : st->theme.fg;
			double r = cw2 * 0.26;
			if (kinds[i] == HIT_EDIT_EDGE) {
				/* Mini screen with the active edge highlighted. */
				double sw = r * 1.55, sh = r * 1.15;
				pui_rgba(cr, icol);
				cairo_set_line_width(cr, fmax(1.0, 1.2 * sc));
				pui_rrect(cr, ccx - sw / 2.0, ccy - sh / 2.0, sw, sh, 2.0 * sc);
				cairo_stroke(cr);
				const char *pos = bar_edge_of(st);
				double ex = ccx - sw / 2.0, ey = ccy - sh / 2.0, ew = sw, eh = sh;
				if (strcmp(pos, "top") == 0) {
					eh = fmax(1.6 * sc, sh * 0.22);
				} else if (strcmp(pos, "bottom") == 0) {
					eh = fmax(1.6 * sc, sh * 0.22);
					ey = ccy + sh / 2.0 - eh;
				} else if (strcmp(pos, "left") == 0) {
					ew = fmax(1.6 * sc, sw * 0.22);
				} else {
					ew = fmax(1.6 * sc, sw * 0.22);
					ex = ccx + sw / 2.0 - ew;
				}
				set_rgba_alpha(cr, st->theme.accent, 1.0);
				pui_rrect(cr, ex, ey, ew, eh, 1.0 * sc);
				cairo_fill(cr);
			} else if (kinds[i] == HIT_EDIT_FLOAT) {
				/* Floating card over a flat base. */
				pui_rgba(cr, icol);
				cairo_set_line_width(cr, fmax(1.0, 1.2 * sc));
				double sw = r * 1.6, sh = r * 1.05;
				pui_rrect(cr, ccx - sw / 2.0, ccy - sh / 2.0 - r * 0.15,
					sw * 0.82, sh * 0.82, 2.0 * sc);
				cairo_stroke(cr);
				set_rgba_alpha(cr, st->theme.accent, 1.0);
				pui_rrect(cr, ccx - sw * 0.28, ccy - sh * 0.05,
					sw * 0.78, sh * 0.75, 2.0 * sc);
				cairo_fill(cr);
			} else if (kinds[i] == HIT_EDIT_HMINUS || kinds[i] == HIT_EDIT_HPLUS) {
				pui_rgba(cr, icol);
				cairo_set_line_width(cr, fmax(1.4, 1.8 * sc));
				cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
				cairo_move_to(cr, ccx - r * 0.75, ccy);
				cairo_line_to(cr, ccx + r * 0.75, ccy);
				if (kinds[i] == HIT_EDIT_HPLUS) {
					cairo_move_to(cr, ccx, ccy - r * 0.75);
					cairo_line_to(cr, ccx, ccy + r * 0.75);
				}
				cairo_stroke(cr);
				cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
			} else if (kinds[i] == HIT_EDIT_RESET) {
				/* Circular arrow. */
				pui_rgba(cr, icol);
				cairo_set_line_width(cr, fmax(1.2, 1.5 * sc));
				cairo_arc(cr, ccx, ccy, r, BAR_PI * 0.25, BAR_PI * 1.75);
				cairo_stroke(cr);
				double axp = ccx + r * 0.72, ayp = ccy - r * 0.72;
				cairo_move_to(cr, axp - r * 0.42, ayp);
				cairo_line_to(cr, axp, ayp);
				cairo_line_to(cr, axp, ayp + r * 0.42);
				cairo_stroke(cr);
			} else {
				/* Check mark. */
				pui_rgba(cr, icol);
				cairo_set_line_width(cr, fmax(1.4, 1.8 * sc));
				cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
				cairo_move_to(cr, ccx - r * 0.75, ccy + r * 0.05);
				cairo_line_to(cr, ccx - r * 0.15, ccy + r * 0.62);
				cairo_line_to(cr, ccx + r * 0.82, ccy - r * 0.58);
				cairo_stroke(cr);
				cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
			}
			add_hit(st, cx, by, cw2, chip_h, kinds[i], 0);
		}

		double y = d->content_t;
		double list_b = ctl_y0 - cgap * 2.0;
		for (int z = 0; z < 3; z++) {
			for (int i = 0; i < a.n[z]; i++) {
				int tok = a.zone[z][i];
				if (y + chip_h > list_b + 0.5)
					break;
				bool on = edit_token_active(st, tok);
				bool dragging = st->edit_drag_tok == tok && st->edit_drag_active;
				if (on)
					set_rgba_alpha(cr, st->theme.accent, dragging ? 0.18 : 0.32);
				else
					pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, cx, y, cw2, chip_h, fmin(6.0 * sc, cw2 * 0.32));
				cairo_fill(cr);
				pui_rgba(cr, on ? st->theme.accent : st->theme.border);
				cairo_set_line_width(cr, 1.0 * sc);
				pui_rrect(cr, cx + 0.5 * sc, y + 0.5 * sc,
					fmax(0.0, cw2 - sc), fmax(0.0, chip_h - sc),
					fmax(0.0, fmin(6.0 * sc, cw2 * 0.32) - 0.5 * sc));
				cairo_stroke(cr);
				double mcx = cx + cw2 / 2.0, mcy = y + chip_h / 2.0;
				uint32_t icol = on ? st->theme.fg : st->theme.fg_dim;
				double alpha = dragging ? 0.5 : 1.0;
				switch (tok) {
				case TOK_START:
					if (!draw_start_icon(st, cr, mcx, mcy, cw2 * 0.62, alpha)) {
						set_rgba_alpha(cr, st->theme.accent, alpha);
						draw_polaris_star(cr, mcx, mcy, cw2 * 0.28);
						cairo_fill(cr);
					}
					break;
				case TOK_SHOWDESK: {
					double pw2 = fmax(2.0 * sc, cw2 * 0.11);
					double ph2 = cw2 * 0.46;
					set_rgba_alpha(cr, icol, alpha);
					pui_rrect(cr, mcx - pw2 / 2.0, mcy - ph2 / 2.0,
						pw2, ph2, pw2 / 2.0);
					cairo_fill(cr);
					break;
				}
				case TOK_APPS: {
					double d2 = cw2 * 0.18, gp = cw2 * 0.07;
					set_rgba_alpha(cr, icol, alpha);
					for (int ry = 0; ry < 2; ry++)
						for (int rx = 0; rx < 2; rx++) {
							pui_rrect(cr, mcx - d2 - gp / 2.0 + rx * (d2 + gp),
								mcy - d2 - gp / 2.0 + ry * (d2 + gp),
								d2, d2, d2 * 0.28);
							cairo_fill(cr);
						}
					break;
				}
				case TOK_TRAY:
					draw_volume_glyph(st, cr, mcx, mcy, cw2 * 0.46,
						icol, alpha, st->vol_pct, st->vol_muted, st->vol_known);
					break;
				case TOK_NOTIF: {
					/* Bell glyph. */
					set_rgba_alpha(cr, icol, alpha);
					cairo_set_line_width(cr, fmax(1.1, 1.4 * sc));
					double rw = cw2 * 0.46;
					cairo_move_to(cr, mcx - rw * 0.55, mcy + rw * 0.35);
					cairo_line_to(cr, mcx - rw * 0.42, mcy + rw * 0.18);
					cairo_line_to(cr, mcx - rw * 0.42, mcy - rw * 0.15);
					cairo_arc(cr, mcx, mcy - rw * 0.15, rw * 0.42, BAR_PI, 0);
					cairo_line_to(cr, mcx + rw * 0.42, mcy + rw * 0.35);
					cairo_close_path(cr);
					cairo_stroke(cr);
					cairo_arc(cr, mcx, mcy + rw * 0.55, rw * 0.14, 0, 2.0 * BAR_PI);
					cairo_fill(cr);
					break;
				}
				case TOK_CLIP: {
					draw_clipboard_glyph(st, cr, mcx, mcy, cw2 * 0.46, icol, alpha);
					break;
				}
				case TOK_MESH: {
					double gs = cw2 * 0.52;
					set_rgba_alpha(cr, st->mesh_count > 0 ? st->theme.accent : icol,
						alpha * (st->mesh_count > 0 ? 1.0 : 0.8));
					double dx = gs * 0.34, dy = gs * 0.28;
					double x1 = mcx - dx, y1 = mcy + dy * 0.5;
					double x2 = mcx + dx, y2 = mcy + dy * 0.5;
					double x3 = mcx, y3 = mcy - dy;
					double dot = fmax(1.2 * sc, gs * 0.11);
					cairo_set_line_width(cr, fmax(1.0, gs * 0.075));
					cairo_move_to(cr, x1, y1);
					cairo_line_to(cr, x2, y2);
					cairo_line_to(cr, x3, y3);
					cairo_close_path(cr);
					cairo_stroke(cr);
					double dots[3][2] = { { x1, y1 }, { x2, y2 }, { x3, y3 } };
					for (int k = 0; k < 3; k++) {
						cairo_new_sub_path(cr);
						cairo_arc(cr, dots[k][0], dots[k][1], dot, 0.0, 2.0 * BAR_PI);
						cairo_fill(cr);
					}
					break;
				}
				case TOK_SPACER: {
					set_rgba_alpha(cr, icol, alpha);
					cairo_set_line_width(cr, fmax(1.0, 1.4 * sc));
					double sw = cw2 * 0.36;
					cairo_move_to(cr, mcx - sw, mcy);
					cairo_line_to(cr, mcx + sw, mcy);
					cairo_move_to(cr, mcx - sw, mcy - 3.0 * sc);
					cairo_line_to(cr, mcx - sw, mcy + 3.0 * sc);
					cairo_move_to(cr, mcx + sw, mcy - 3.0 * sc);
					cairo_line_to(cr, mcx + sw, mcy + 3.0 * sc);
					cairo_stroke(cr);
					break;
				}
				case TOK_WORKSPACES: {
					double step = cw2 * 0.16;
					double r = fmax(1.0 * sc, cw2 * 0.045);
					set_rgba_alpha(cr, icol, alpha);
					for (int k = 0; k < 9; k++) {
						int gx = k % 3, gy = k / 3;
						cairo_new_sub_path(cr);
						cairo_arc(cr, mcx + (gx - 1) * step * 1.7,
							mcy + (gy - 1) * step * 1.7, r, 0.0, 2.0 * BAR_PI);
						cairo_fill(cr);
					}
					break;
				}
				case TOK_CLOCK: {
					double r = cw2 * 0.28;
					set_rgba_alpha(cr, icol, alpha);
					cairo_set_line_width(cr, fmax(1.0, 1.4 * sc));
					cairo_arc(cr, mcx, mcy, r, 0, 2.0 * BAR_PI);
					cairo_stroke(cr);
					cairo_move_to(cr, mcx, mcy);
					cairo_line_to(cr, mcx, mcy - r * 0.55);
					cairo_move_to(cr, mcx, mcy);
					cairo_line_to(cr, mcx + r * 0.42, mcy + r * 0.18);
					cairo_stroke(cr);
					break;
				}
				default:
					break;
				}
				if (st->nedit_chips < TOK_COUNT) {
					struct edit_chip *c = &st->edit_chips[st->nedit_chips++];
					c->tok = tok;
					c->zone = z;
					c->x = cx;
					c->y = y;
					c->w = cw2;
					c->h = chip_h;
					c->cx = mcx;
					c->cy = mcy;
				}
				add_hit(st, cx, y, cw2, chip_h, HIT_EDIT_ITEM, tok);
				y += chip_h + cgap;
			}
		}
		if (st->edit_drag_tok >= 0 && st->edit_drag_active) {
			double iy = st->edit_drag_pos;
			if (iy < d->content_t)
				iy = d->content_t;
			if (iy > list_b)
				iy = list_b;
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, cx, iy - 1.5 * sc, cw2, 3.0 * sc, 1.5 * sc);
			cairo_fill(cr);
		}
	}
}

static void draw_modern_vertical(struct bar_draw *d) {
	struct bar_state *st = d->st;
	cairo_t *cr = d->cr;
	double sc = d->sc;
	bar_paint_body(d);
	if (st->bar_edit) {
		draw_edit_bar(d);
		return;
	}
	collect_items(st);
	double bw = d->btn_h;
	double bx = d->px + (d->pw - bw) / 2.0;
	double gap = fmax(3.0 * sc, d->gap * 0.6);
	struct bar_arrangement *a = &st->arrangement;
	double zhs[3] = { 0, 0, 0 };
	for (int z = 0; z < 3; z++) {
		double h = 0;
		int n = 0;
		for (int i = 0; i < a->n[z]; i++) {
			int tok = a->zone[z][i];
			if (!bar_token_visible(st, tok))
				continue;
			double th = 0;
			if (tok == TOK_APPS)
				th = st->nitems > 0 ? st->nitems * (bw + 3.0 * sc) - 3.0 * sc : 0;
			else if (tok == TOK_TRAY) {
				int cnt = 0;
				for (int k = 0; k < BAR_MAX_TRAY; k++)
					if (tray_idx_shown(d, k))
						cnt++;
				cnt += sni_chip_slots(st);
				th = cnt > 0 ? cnt * (bw + 3.0 * sc) - 3.0 * sc : 0;
			} else
				th = bw;
			if (th <= 0)
				continue;
			if (n)
				h += gap;
			h += th;
			n++;
		}
		zhs[z] = h;
	}
	double avail = d->content_b - d->content_t;
	double zextra[3] = { 0, 0, 0 };
	int znsp[3] = { 0, 0, 0 };
	int zflex = 0;
	double ztotal = zhs[0] + zhs[1] + zhs[2];
	for (int z = 0; z < 3; z++) {
		znsp[z] = bar_zone_spacer_count(d, z);
		if (znsp[z] > 0)
			zflex++;
	}
	if (ztotal < avail && zflex > 0) {
		double rem = avail - ztotal;
		for (int z = 0; z < 3; z++)
			if (znsp[z] > 0) {
				zextra[z] = rem / zflex;
				zhs[z] += zextra[z];
			}
	}
	double y0[3] = { d->content_t, 0, 0 };
	y0[2] = d->content_b - zhs[2];
	if (y0[2] < d->content_t)
		y0[2] = d->content_t;
	double midt = d->content_t + fmin(zhs[0] + gap, avail * 0.4);
	double midb = d->content_b - fmin(zhs[2] + gap, avail * 0.4);
	if (midb < midt)
		midb = midt;
	y0[1] = midt + (midb - midt - zhs[1]) / 2.0;
	if (y0[1] < midt)
		y0[1] = midt;

	for (int z = 0; z < 3; z++) {
		double y = y0[z];
		for (int i = 0; i < a->n[z]; i++) {
			int tok = a->zone[z][i];
			if (!bar_token_visible(st, tok))
				continue;
			if (tok == TOK_SPACER) {
				/* Only interior spacers flex; see bar_zone_spacer_count. */
				int before = 0, after = 0;
				for (int k = 0; k < a->n[z]; k++) {
					int tk = a->zone[z][k];
					if (!bar_token_visible(st, tk) || tk == TOK_SPACER)
						continue;
					if (k < i)
						before++;
					else
						after++;
				}
				if (before == 0 || after == 0)
					continue;
				double th = bw + (znsp[z] > 0 ? zextra[z] / znsp[z] : 0);
				y += th + gap;
				continue;
			}
			if (tok == TOK_APPS) {
				if (st->nitems <= 0)
					continue;
				for (int k = 0; k < st->nitems; k++) {
					struct bar_item *it = &st->items[k];
					if (y + bw > d->content_b + 0.5)
						break;
					double ha = hover_alpha(st, HIT_APP, k, d->now);
					if (it->active) {
						double ar, ag, ab, aa;
						ptheme_rgba(st->theme.accent, &ar, &ag, &ab, &aa);
						cairo_set_source_rgba(cr, ar, ag, ab, aa * 0.20);
						pui_rrect(cr, bx, y, bw, bw, 7.0 * sc);
						cairo_fill(cr);
					}
					paint_hover_pill(cr, st->theme.accent, bx, y, bw, bw,
						7.0 * sc, ha, sc);
					double dim = (it->minimized || it->other_ws) ? 0.55 : 1.0;
					bool drew_icon = false;
					if (st->icons && it->icon[0]) {
						int ipx = (int)ceil(d->icon_sz * pui_app_scale(st->app) - 0.5);
						if (ipx < 8)
							ipx = 8;
						cairo_surface_t *icon = pui_icon_cache_get(st->icons, it->icon, ipx);
						if (icon) {
							int iw = cairo_image_surface_get_width(icon);
							int ih = cairo_image_surface_get_height(icon);
							if (iw > 0 && ih > 0) {
								double isz = d->icon_sz;
								double k = isz / (double)(iw > ih ? iw : ih);
								double dw = iw * k, dh = ih * k;
								cairo_save(cr);
								cairo_translate(cr, bx + (bw - dw) / 2.0, y + (bw - dh) / 2.0);
								cairo_scale(cr, k, k);
								cairo_set_source_surface(cr, icon, 0, 0);
								cairo_paint_with_alpha(cr, dim);
								cairo_restore(cr);
								drew_icon = true;
							}
						}
					}
					if (!drew_icon) {
						if (item_is_settings_icon(it)) {
							draw_settings_glyph(st, cr, bx + bw / 2.0, y + bw / 2.0,
								bw * 0.31, it->active ? st->theme.accent
								: st->theme.fg_dim, dim);
						} else {
							double tile = bw * 0.58;
							double tx = bx + (bw - tile) / 2.0;
							double ty = y + (bw - tile) / 2.0;
							uint32_t bcol = it->active ? st->theme.accent : st->theme.border;
							double br, bg, bb, ba;
							ptheme_rgba(bcol, &br, &bg, &bb, &ba);
							cairo_set_source_rgba(cr, br, bg, bb,
								ba * (it->active ? 0.30 : 0.75) * dim);
							pui_rrect(cr, tx, ty, tile, tile, tile * 0.24);
							cairo_fill(cr);
							uint32_t fcol = it->active ? st->theme.accent : st->theme.fg;
							pui_draw_text(cr, d->font, sc, it->badge, tx, ty,
								tile, tile, fcol, 1, false);
						}
					}
					if (it->nmembers > 1)
						draw_count_badge(st, cr, d->font, sc,
							bx + bw / 2.0 + d->icon_sz * 0.42,
							y + bw / 2.0 + d->icon_sz * 0.38, it->nmembers);
					if (it->running) {
						double ind = it->active ? fmin(12.0 * sc, bw * 0.4) : 3.0 * sc;
						double ind_x = bx + bw - ind - 1.0 * sc;
						set_rgba_alpha(cr, it->active ? st->theme.accent : st->theme.fg_dim,
							it->active ? 0.95 : 0.75);
						pui_rrect(cr, ind_x, y + (bw - ind) / 2.0, 2.5 * sc, ind,
							1.25 * sc);
						cairo_fill(cr);
					}
					add_hit(st, bx, y, bw, bw, HIT_APP, k);
					y += bw + 3.0 * sc;
				}
				continue;
			}
			if (tok == TOK_WORKSPACES) {
				if (y + bw > d->content_b + 0.5)
					break;
				double sr, sg, sb, sa;
				ptheme_rgba(st->theme.selection, &sr, &sg, &sb, &sa);
				cairo_set_source_rgba(cr, sr, sg, sb, sa * 0.55);
				pui_rrect(cr, bx, y, bw, bw, fmin(7.0 * sc, bw * 0.3));
				cairo_fill(cr);
				double cell = bw / 3.0;
				for (int k = 0; k < BAR_WORKSPACES; k++) {
					int gx = k % 3, gy = k / 3;
					double cx0 = bx + gx * cell;
					double cy0 = y + gy * cell;
					bool active = k == st->ws;
					bool occ = ws_occupied(st, k);
					double ha = active ? 0.0 : hover_alpha(st, HIT_WORKSPACES, k, d->now);
					if (ha > 0.001)
						paint_hover_pill(cr, st->theme.accent, cx0 + 1.0 * sc,
							cy0 + 1.0 * sc, cell - 2.0 * sc, cell - 2.0 * sc,
							fmax(2.0, cell * 0.3), ha, sc);
					double r = active ? fmax(2.8 * sc, 2.2) : fmax(1.8 * sc, 1.5);
					uint32_t col = active ? st->theme.accent
						: mix_color(st->theme.fg_dim, st->theme.fg, ha);
					set_rgba_alpha(cr, col, active ? 1.0 : (occ ? 0.95 : 0.55));
					cairo_new_sub_path(cr);
					cairo_arc(cr, cx0 + cell / 2.0, cy0 + cell / 2.0, r,
						0.0, 2.0 * BAR_PI);
					cairo_fill(cr);
					add_hit(st, cx0, cy0, cell, cell, HIT_WORKSPACES, k);
				}
				y += bw + gap;
				continue;
			}
			double th = bw;
			if (tok == TOK_TRAY) {
				int cnt = 0;
				for (int k = 0; k < BAR_MAX_TRAY; k++)
					if (tray_idx_shown(d, k))
						cnt++;
				cnt += sni_chip_slots(st);
				if (cnt <= 0)
					continue;
				double tw = bw;
				double gs = fmin(tw - 8.0 * sc, bw * 0.56);
				if (gs < 6.0)
					gs = 6.0;
				for (int k = 0; k < BAR_MAX_TRAY; k++) {
					if (!tray_idx_shown(d, k)) {
						st->tray_tip[k][0] = 0;
						continue;
					}
					if (y + tw > d->content_b + 0.5)
						break;
					bool known = false, flag = false;
					int pct = 0;
					const char *tip_label = NULL;
					switch (k) {
					case 0:
						known = st->bat_known;
						flag = st->bat_charging;
						pct = st->bat_pct >= 0 ? st->bat_pct : 0;
						tip_label = st->bat[0] ? st->bat : "Battery";
						break;
					case 1:
						known = st->net_known;
						flag = (st->net_mode != 1);
						pct = st->wifi_pct;
						tip_label = st->net[0] ? st->net : "Network";
						break;
					default:
						known = st->vol_known;
						flag = st->vol_muted;
						pct = st->vol_pct;
						tip_label = st->vol[0] ? st->vol : "Volume";
						break;
					}
					if (tip_label && *tip_label)
						copy_label(st->tray_tip[k], sizeof(st->tray_tip[k]), tip_label);
					double ga = hover_alpha(st, HIT_TRAY, k, d->now);
					paint_hover_pill(cr, st->theme.accent, bx, y, tw, tw, tw * 0.5, ga, sc);
					double gc = bx + tw / 2.0, gy = y + tw / 2.0;
					uint32_t gcol = mix_color(st->theme.fg_dim, st->theme.fg, ga);
					if (k == 0 && known && pct <= 15 && !flag)
						gcol = st->theme.urgent;
					if (k == 0)
						draw_battery_glyph(d->st, cr, gc, gy, gs, gcol, 1.0, pct, flag, known);
					else if (k == 1) {
						if (st->net_mode == 2)
							draw_eth_glyph(d->st, cr, gc, gy, gs, gcol, 1.0);
						else if (st->net_mode == 1)
							draw_wifi_glyph(d->st, cr, gc, gy, gs, gcol, 1.0, pct, false, known);
						else
							draw_wifi_glyph(d->st, cr, gc, gy, gs, gcol, 1.0, -1, true, known);
					} else
						draw_volume_glyph(d->st, cr, gc, gy, gs, gcol, 1.0, pct, flag, known);
					add_hit(st, bx, y, tw, tw, HIT_TRAY, k);
					y += tw + 3.0 * sc;
				}
				int vsni = st->nsnis < BAR_SNI_VISIBLE ? st->nsnis : BAR_SNI_VISIBLE;
				for (int k = 0; k < vsni; k++) {
					if (y + tw > d->content_b + 0.5)
						break;
					int hi = HIT_TRAY_SNI_BASE + k;
					double ga = hover_alpha(st, HIT_TRAY, hi, d->now);
					paint_hover_pill(cr, st->theme.accent, bx, y, tw, tw, tw * 0.5, ga, sc);
					draw_sni_icon_at(st, cr, bx + tw / 2.0, y + tw / 2.0, gs,
						&st->snis[k], ga);
					add_hit(st, bx, y, tw, tw, HIT_TRAY, hi);
					y += tw + 3.0 * sc;
				}
				if (st->nsnis > BAR_SNI_VISIBLE && y + tw <= d->content_b + 0.5) {
					int hi = HIT_TRAY_OVERFLOW;
					double ga = hover_alpha(st, HIT_TRAY, hi, d->now);
					paint_hover_pill(cr, st->theme.accent, bx, y, tw, tw, tw * 0.5, ga, sc);
					set_rgba_alpha(cr, mix_color(st->theme.fg_dim, st->theme.fg, ga), 1.0);
					double dot = fmax(1.4, gs * 0.13);
					for (int k = -1; k <= 1; k++) {
						cairo_new_sub_path(cr);
						cairo_arc(cr, bx + tw / 2.0, y + tw / 2.0 + k * dot * 2.8,
							dot, 0, 2.0 * BAR_PI);
						cairo_fill(cr);
					}
					add_hit(st, bx, y, tw, tw, HIT_TRAY, hi);
					y += tw + 3.0 * sc;
				}
				if (st->media.active && y + tw <= d->content_b + 0.5) {
					int hi = HIT_TRAY_MEDIA;
					double ga = hover_alpha(st, HIT_TRAY, hi, d->now);
					paint_hover_pill(cr, st->theme.accent, bx, y, tw, tw, tw * 0.5, ga, sc);
					uint32_t ncol = strcmp(st->media.status, "Playing") == 0
						? st->theme.accent : mix_color(st->theme.fg_dim, st->theme.fg, ga);
					draw_media_note(cr, bx + tw / 2.0, y + tw / 2.0, gs, ncol);
					add_hit(st, bx, y, tw, tw, HIT_TRAY, hi);
					y += tw + 3.0 * sc;
				}
				continue;
			}
			if (y + th > d->content_b + 0.5)
				break;
			int hit_type = HIT_NONE;
			int hit_index = 0;
			switch (tok) {
			case TOK_START: hit_type = HIT_START; break;
			case TOK_SHOWDESK: hit_type = HIT_SHOWDESK; break;
			case TOK_NOTIF: hit_type = HIT_NOTIF; break;
			case TOK_QUICK: hit_type = HIT_QUICK; break;
			case TOK_MESH: hit_type = HIT_MESH; break;
			case TOK_CLIP: hit_type = HIT_CLIP; break;
			case TOK_CLOCK: hit_type = HIT_CLOCK; break;
			default: break;
			}
			double ha = hit_type != HIT_NONE ? hover_alpha(st, hit_type, 0, d->now) : 0.0;
			if (ha > 0.001)
				paint_hover_pill(cr, st->theme.accent, bx, y, bw, bw, bw * 0.5, ha, sc);
			if (tok == TOK_START) {
				if (!draw_start_icon(st, cr, bx + bw / 2.0, y + bw / 2.0,
						bw * 0.62, 1.0)) {
					set_rgba_alpha(cr, st->theme.accent, 1.0);
					draw_polaris_star(cr, bx + bw / 2.0, y + bw / 2.0, bw * 0.30);
					cairo_fill(cr);
				}
			} else if (tok == TOK_SHOWDESK) {
				double hw = 2.2 * sc, hh = bw * 0.46;
				set_rgba_alpha(cr, mix_color(st->theme.fg_dim, st->theme.accent, ha), 1.0);
				pui_rrect(cr, bx + (bw - hw) / 2.0, y + (bw - hh) / 2.0, hw, hh, hw / 2.0);
				cairo_fill(cr);
			} else if (tok == TOK_MESH) {
				uint32_t mcol = mix_color(st->theme.fg_dim, st->theme.fg, ha);
				if (st->mesh_count > 0)
					mcol = mix_color(mcol, st->theme.accent, 0.65);
				set_rgba_alpha(cr, mcol, st->mesh_count > 0 ? 1.0 : 0.8);
				double gs = fmin(bw - 8.0 * sc, bw * 0.62);
				if (gs < 6.0)
					gs = 6.0;
				double mcx = bx + bw / 2.0, mcy = y + bw / 2.0;
				double dx = gs * 0.34, dy = gs * 0.28;
				double x1 = mcx - dx, y1 = mcy + dy * 0.5;
				double x2 = mcx + dx, y2 = mcy + dy * 0.5;
				double x3 = mcx, y3 = mcy - dy;
				double dot = fmax(1.2 * sc, gs * 0.11);
				cairo_set_line_width(cr, fmax(1.0, gs * 0.075));
				cairo_move_to(cr, x1, y1);
				cairo_line_to(cr, x2, y2);
				cairo_line_to(cr, x3, y3);
				cairo_close_path(cr);
				cairo_stroke(cr);
				double dots[3][2] = { { x1, y1 }, { x2, y2 }, { x3, y3 } };
				for (int k = 0; k < 3; k++) {
					cairo_new_sub_path(cr);
					cairo_arc(cr, dots[k][0], dots[k][1], dot, 0.0, 2.0 * BAR_PI);
					cairo_fill(cr);
				}
			} else if (tok == TOK_NOTIF) {
				double gs = fmin(bw - 8.0 * sc, bw * 0.62);
				if (gs < 6.0)
					gs = 6.0;
				draw_bell_glyph(st, cr, bx + bw / 2.0, y + bw / 2.0, gs,
					mix_color(st->theme.fg_dim, st->theme.accent, ha), 1.0,
					st->notif_count > 0, sc);
			} else if (tok == TOK_QUICK) {
				double gs = fmin(bw - 8.0 * sc, bw * 0.62);
				if (gs < 6.0)
					gs = 6.0;
				draw_quick_glyph(st, cr, bx + bw / 2.0, y + bw / 2.0, gs,
					mix_color(st->theme.fg_dim, st->theme.fg, ha), 1.0, sc);
			} else if (tok == TOK_CLIP) {
				double gs = fmin(bw - 8.0 * sc, bw * 0.62);
				if (gs < 6.0)
					gs = 6.0;
				draw_clipboard_glyph(st, cr, bx + bw / 2.0, y + bw / 2.0, gs,
					mix_color(st->theme.fg_dim, st->theme.fg, ha), 1.0);
			} else if (tok == TOK_CLOCK) {
				/* Compact clock glyph: ring with hands. */
				double cx2 = bx + bw / 2.0, cy2 = y + bw / 2.0;
				double r = bw * 0.34;
				double cr_, cg, cb, ca;
				ptheme_rgba(mix_color(st->theme.fg_dim, st->theme.fg, ha),
					&cr_, &cg, &cb, &ca);
				cairo_set_source_rgba(cr, cr_, cg, cb, ca);
				cairo_set_line_width(cr, fmax(1.0, 1.6 * sc));
				cairo_arc(cr, cx2, cy2, r, 0, 2.0 * BAR_PI);
				cairo_stroke(cr);
				cairo_move_to(cr, cx2, cy2);
				cairo_line_to(cr, cx2, cy2 - r * 0.55);
				cairo_move_to(cr, cx2, cy2);
				cairo_line_to(cr, cx2 + r * 0.42, cy2 + r * 0.18);
				cairo_stroke(cr);
			}
			if (hit_type != HIT_NONE)
				add_hit(st, bx, y, bw, bw, hit_type, hit_index);
			y += th + gap;
		}
	}
}

static void draw_modern(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	struct bar_state *st = user;
	struct bar_draw d;
	if (!bar_geom_init(&d, st, cr, width, height)) {
		draw_classic(app, cr, width, height, user);
		return;
	}
	if (d.vertical) {
		draw_modern_vertical(&d);
		return;
	}
	bar_paint_body(&d);
	if (st->bar_edit) {
		draw_edit_bar(&d);
		pui_app_set_input_rect(app, 0, (int)d.strip_top, width, (int)d.bar_h);
		return;
	}
	collect_items(st);
	double avail = d.content_r - d.content_l;
	double zw[3];
	int zn[3];
	for (int z = 0; z < 3; z++)
		bar_layout_zone_measure(&d, z, &zw[z], &zn[z]);
	double total = zw[0] + zw[1] + zw[2];
	double extra[3] = { 0, 0, 0 };
	int flex_zones = 0;
	for (int z = 0; z < 3; z++)
		if (bar_zone_spacer_count(&d, z) > 0)
			flex_zones++;
	if (total < avail && flex_zones > 0) {
		double rem = avail - total;
		for (int z = 0; z < 3; z++)
			if (bar_zone_spacer_count(&d, z) > 0)
				extra[z] = rem / flex_zones;
		for (int z = 0; z < 3; z++)
			zw[z] += extra[z];
		total = avail;
	}
	if (total > avail && total > 0) {
		double excess = total - avail;
		for (int z = 0; z < 3 && excess > 0; z++) {
			double before = zw[z];
			bar_reduce_apps(&d, z, &zw[z], excess);
			excess -= before - zw[z];
		}
		total = zw[0] + zw[1] + zw[2];
		if (total > avail) {
			double k = avail / total;
			for (int z = 0; z < 3; z++)
				zw[z] *= k;
		}
	}
	double left_x = d.content_l;
	double left_w = fmin(zw[0], avail);
	double right_x = d.content_r - fmin(zw[2], avail);
	right_x = fmax(right_x, left_x + left_w);
	double right_w = d.content_r - right_x;
	double mid_l = left_x + left_w + fmin(d.gap, 8.0);
	double mid_r = right_x - fmin(d.gap, 8.0);
	if (mid_r < mid_l)
		mid_r = mid_l;
	double center_w = fmin(zw[1], mid_r - mid_l);
	double center_x = mid_l + ((mid_r - mid_l) - center_w) / 2.0;
	if (center_w < 0.5)
		center_w = 0;
	draw_zone_tokens(&d, 0, left_x, left_w, extra[0]);
	draw_zone_tokens(&d, 1, center_x, center_w, extra[1]);
	draw_zone_tokens(&d, 2, right_x, right_w, extra[2]);

	/* Drag reorder insertion marker for pinned icons. */
	if (st->drag_pin >= 0 && st->drag_active && st->npin_slots > 0) {
		double bgap = fmax(3.0 * d.sc, 1.0);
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
			pui_rrect(cr, ix - 1.5 * d.sc, d.btn_y, 3.0 * d.sc, d.btn_h, 1.5 * d.sc);
			cairo_fill(cr);
		}
	}

	/* Hover tooltip in the transparent tip strip. */
	int tip = bar_tip_px(st);
	if (tip > 0 && st->drag_pin < 0 && st->edit_drag_tok < 0 &&
			st->hover_type != HIT_NONE) {
		const struct bar_hit *h = NULL;
		if (st->hover_type == HIT_APP)
			h = find_hit(st, HIT_APP, st->hover_index);
		else if (st->hover_type == HIT_TRAY ||
				st->hover_type == HIT_WORKSPACES)
			h = find_hit(st, st->hover_type, st->hover_index);
		else
			h = find_hit(st, st->hover_type, 0);
		const char *text = NULL;
		char tbuf[128];
		char meshbuf[192];
		if (h) {
			switch (h->type) {
			case HIT_START: text = "Start"; break;
			case HIT_APP:
				if (h->index >= 0 && h->index < st->nitems)
					text = st->items[h->index].label;
				break;
			case HIT_CLOCK: text = "Calendar"; break;
			case HIT_TRAY:
				if (h->index >= HIT_TRAY_SNI_BASE &&
						h->index < HIT_TRAY_SNI_BASE + BAR_SNI_VISIBLE) {
					int si = h->index - HIT_TRAY_SNI_BASE;
					if (si < st->nsnis && st->snis[si].title[0])
						text = st->snis[si].title;
					else
						text = "Tray";
				} else if (h->index == HIT_TRAY_OVERFLOW) {
					snprintf(tbuf, sizeof(tbuf), "Tray (%d items)", st->nsnis);
					text = tbuf;
				} else if (h->index == HIT_TRAY_MEDIA) {
					snprintf(tbuf, sizeof(tbuf), "%.60s%.3s%.56s",
						st->media.title,
						st->media.artist[0] ? " \xe2\x80\x94 " : "",
						st->media.artist);
					text = tbuf;
				} else if (h->index >= 0 && h->index < BAR_MAX_TRAY &&
						st->tray_tip[h->index][0]) {
					text = st->tray_tip[h->index];
				} else {
					text = "Quick settings";
				}
				break;
			case HIT_QUICK: text = "Quick settings"; break;
			case HIT_NOTIF:
				snprintf(tbuf, sizeof(tbuf), st->notif_count > 0 ? "Notifications (%d)" : "Notifications",
					st->notif_count);
				text = tbuf;
				break;
			case HIT_MESH: text = mesh_tip_text(st, meshbuf, sizeof(meshbuf)); break;
			case HIT_CLIP: text = "Clipboard"; break;
			case HIT_WORKSPACES:
				snprintf(tbuf, sizeof(tbuf), "Workspace %d", h->index + 1);
				text = tbuf;
				break;
			case HIT_SHOWDESK: text = "Show desktop"; break;
			default: break;
			}
		}
		double th = tip - 8.0 * d.sc;
		if (th < 14.0)
			th = tip - 4.0;
		if (text && *text && h && th >= 10.0) {
			double strip_bot = d.strip_top + d.bar_h;
			double ty = d.top ? (strip_bot + (tip - th) / 2.0) : ((tip - th) / 2.0);
			double mx2 = d.px;
			double maxw = fmin(320.0 * d.sc, width - 2.0 * mx2);
			if (maxw < 44.0 * d.sc)
				maxw = 44.0 * d.sc;
			double tw = bar_text_w(&d, text);
			if (tw > maxw - 22.0 * d.sc)
				tw = maxw - 22.0 * d.sc;
			double pill_w = tw + 22.0 * d.sc;
			double tx = h->x + h->w / 2.0 - pill_w / 2.0;
			if (tx < mx2)
				tx = mx2;
			if (tx + pill_w > width - mx2)
				tx = width - mx2 - pill_w;
			if (tx < 0)
				tx = 0;
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, tx, ty, pill_w, th, th * 0.5);
			cairo_fill(cr);
			pui_rgba(cr, st->theme.border);
			cairo_set_line_width(cr, 1.0 * d.sc);
			pui_rrect(cr, tx, ty, pill_w, th, th * 0.5);
			cairo_stroke(cr);
			if (tw > 4.0) {
				pui_ellipsize(cr, d.font, d.sc, text, tw, tbuf, sizeof(tbuf));
				pui_draw_text(cr, d.font, d.sc, tbuf, tx + 11.0 * d.sc, ty,
					pill_w - 22.0 * d.sc, th, st->theme.fg, 1, false);
			}
		}
	}
	(void)app;
	(void)left_x;
	(void)left_w;
	(void)right_w;
	(void)center_w;
	(void)zn;
}

/* Style dispatcher: resets per-frame hit state and paints the selected style. */
static void draw_bar(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	struct bar_state *st = user;
	st->nhits = 0;
	st->npin_slots = 0;
	if (width <= 0 || height <= 0)
		return;
	st->visible = true;
	if (st->style == BAR_STYLE_CLASSIC)
		draw_classic(app, cr, width, height, user);
	else
		draw_modern(app, cr, width, height, user);
	report_launcher_anchor(st);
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
	if (st->edit_drag_tok >= 0) {
		double sc = ui_scale_of(st);
		double axis = bar_is_vertical(st) ? py : px;
		if (!st->edit_drag_active &&
				fabs(axis - st->edit_drag_start) > 8.0 * sc)
			st->edit_drag_active = true;
		if (st->edit_drag_active) {
			st->edit_drag_pos = axis;
			pui_app_request_redraw(st->app);
		}
		return;
	}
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
	if (!hover_key_match(st->hover_type, st->hover_index, type, index)) {
		hover_set(st, type, index);
		pui_app_request_redraw(st->app);
	}
}

static void bar_pointer_leave(struct pui_app *app, void *user) {
	struct bar_state *st = user;
	if (st->drag_pin >= 0)
		return;
	if (st->hover_type != HIT_NONE) {
		hover_set(st, HIT_NONE, 0);
		pui_app_request_redraw(app);
	}
}

static void bar_pointer_button(struct pui_app *app, double px, double py,
		uint32_t button, bool pressed, void *user) {
	(void)app;
	struct bar_state *st = user;
	if (!pressed) {
		if (button == BTN_LEFT && st->edit_drag_tok >= 0) {
			int tok = st->edit_drag_tok;
			bool was_drag = st->edit_drag_active;
			double pos = st->edit_drag_pos;
			st->edit_drag_tok = -1;
			st->edit_drag_active = false;
			if (was_drag)
				edit_finish_drag(st, tok, pos);
			else
				edit_toggle_token(st, tok);
			pui_app_request_redraw(st->app);
			return;
		}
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
		if (button == BTN_RIGHT && !st->bar_edit)
			bar_ipc_cmd("menu-taskbar");
		return;
	}
	struct bar_hit *h = &st->hits[idx];
	if (st->bar_edit) {
		if (button != BTN_LEFT)
			return;
		switch (h->type) {
		case HIT_EDIT_SAVE:
			bar_ipc_cmd("edit-taskbar off");
			break;
		case HIT_EDIT_RESET:
			edit_reset(st);
			break;
		case HIT_EDIT_EDGE:
			edit_cycle_edge(st);
			pui_app_request_redraw(st->app);
			break;
		case HIT_EDIT_FLOAT:
			edit_toggle_floating(st);
			pui_app_request_redraw(st->app);
			break;
		case HIT_EDIT_HMINUS:
			edit_adjust_height(st, -4);
			pui_app_request_redraw(st->app);
			break;
		case HIT_EDIT_HPLUS:
			edit_adjust_height(st, 4);
			pui_app_request_redraw(st->app);
			break;
		case HIT_EDIT_ITEM: {
			double sc = ui_scale_of(st);
			double axis = bar_is_vertical(st) ? py : px;
			st->edit_drag_tok = h->index;
			st->edit_drag_active = false;
			st->edit_drag_start = axis;
			st->edit_drag_pos = axis;
			(void)sc;
			break;
		}
		default:
			break;
		}
		return;
	}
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
	if (h->type == HIT_TRAY && button != BTN_LEFT) {
		int idx = h->index;
		if (idx >= HIT_TRAY_SNI_BASE && idx < HIT_TRAY_SNI_BASE + BAR_SNI_VISIBLE) {
			int si = idx - HIT_TRAY_SNI_BASE;
			if (si < st->nsnis && st->snis[si].id[0]) {
				if (button == BTN_RIGHT)
					bar_ipc_cmd_fmt("tray popup %s", st->snis[si].id);
				else if (button == BTN_MIDDLE)
					bar_ipc_cmd_fmt("tray activate %s", st->snis[si].id);
			}
			return;
		}
		if (idx == HIT_TRAY_OVERFLOW && button == BTN_RIGHT) {
			bar_ipc_cmd("menu-sni");
			return;
		}
		if (idx == HIT_TRAY_MEDIA && button == BTN_RIGHT) {
			bar_ipc_cmd("menu-tray");
			return;
		}
	}
	if (button == BTN_RIGHT) {
		switch (h->type) {
		case HIT_CLOCK: bar_ipc_cmd("menu-clock"); break;
		case HIT_TRAY:
		case HIT_QUICK:
		case HIT_NOTIF:
		case HIT_MESH:
		case HIT_CLIP: bar_ipc_cmd("menu-tray"); break;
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
		if (h->index >= HIT_TRAY_SNI_BASE &&
				h->index < HIT_TRAY_SNI_BASE + BAR_SNI_VISIBLE) {
			int si = h->index - HIT_TRAY_SNI_BASE;
			if (si < st->nsnis && st->snis[si].id[0])
				bar_ipc_cmd_fmt("tray activate %s", st->snis[si].id);
			break;
		}
		if (h->index == HIT_TRAY_OVERFLOW) {
			bar_ipc_cmd("menu-sni");
			break;
		}
		bar_ipc_cmd("panel quicksettings");
		break;
	case HIT_QUICK: bar_ipc_cmd("panel quicksettings"); break;
	case HIT_NOTIF: bar_ipc_cmd("panel notifications"); break;
	case HIT_MESH: bar_ipc_cmd("menu-tray"); break;
	case HIT_CLIP: bar_ipc_cmd("clipboard-toggle"); break;
	case HIT_SHOWDESK: bar_ipc_cmd("showdesktop"); break;
	case HIT_WORKSPACES:
		if (h->index >= 0 && h->index < BAR_WORKSPACES)
			bar_ipc_cmd_fmt("workspace %d", h->index + 1);
		break;
	default: break;
	}
}

static void bar_closed(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static void bar_configure(struct pui_app *app, int width, int height, void *user) {
	struct bar_state *st = user;
	if (bar_is_vertical(st)) {
		pui_app_set_input_rect(app, 0, 0, width > 0 ? width : 1,
			height > 0 ? height : 1);
		return;
	}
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

static uint64_t stamp_mix(uint64_t h, int64_t v) {
	h ^= (uint64_t)v + 0x9e3779b97f4a7c15ULL + (h << 6) + (h >> 2);
	return h;
}

static uint64_t appearance_stamp(struct bar_state *st) {
	uint64_t h = 1469598103934665603ULL;
	char *dir = polaris_config_dir();
	if (!dir)
		return h;
	char *app = path_join(dir, "appearance");
	free(dir);
	if (!app)
		return h;
	struct stat sb;
	if (stat(app, &sb) == 0) {
		h = stamp_mix(h, (int64_t)sb.st_mtim.tv_sec);
		h = stamp_mix(h, (int64_t)sb.st_mtim.tv_nsec);
	}
	/* Directory mtimes miss in-place edits, so stamp every candidate too. */
	static const char *const names[] = {
		"app-icon.svg", "app-icon.png", "app_icon.svg", "app_icon.png",
	};
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		char *p = path_join(app, names[i]);
		if (p && stat(p, &sb) == 0) {
			h = stamp_mix(h, (int64_t)sb.st_mtim.tv_sec);
			h = stamp_mix(h, (int64_t)sb.st_mtim.tv_nsec);
			h = stamp_mix(h, (int64_t)sb.st_size);
		}
		free(p);
	}
	free(app);
	if (st && st->config.app_icon[0]) {
		char path[PATH_MAX];
		const char *spec = st->config.app_icon;
		bool ok = false;
		if (spec[0] == '~' && (spec[1] == '/' || spec[1] == 0)) {
			const char *home = getenv("HOME");
			if (home && *home &&
					snprintf(path, sizeof(path), "%s%s", home, spec + 1) > 0)
				ok = true;
		} else if (spec[0] == '/') {
			snprintf(path, sizeof(path), "%s", spec);
			ok = true;
		}
		if (ok && stat(path, &sb) == 0) {
			h = stamp_mix(h, (int64_t)sb.st_mtim.tv_sec);
			h = stamp_mix(h, (int64_t)sb.st_mtim.tv_nsec);
			h = stamp_mix(h, (int64_t)sb.st_size);
		}
	}
	return h;
}

static void config_check(struct bar_state *st, int64_t now) {
	if (now < st->next_config_check)
		return;
	st->next_config_check = now + 2000;
	bool changed = false;
	struct pconfig_stamp mt;
	pconfig_stamp_get(st->config_path, &mt);
	if (!pconfig_stamp_same(&mt, &st->config_mtime)) {
		st->config_mtime = mt;
		reload_config(st);
		changed = true;
	}
	uint64_t stamp = appearance_stamp(st);
	if (stamp != st->appearance_stamp) {
		st->appearance_stamp = stamp;
		st->app_icon_resolved = false;
		if (st->icons)
			pui_icon_cache_clear(st->icons);
		changed = true;
	}
	if (!changed)
		return;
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
	st->probe_fd = -1;
	st->probe_exit = -1;
	st->edit_drag_tok = -1;
	st->drag_pin = -1;
	char *dir = polaris_config_dir();
	st->config_path = dir ? path_join(dir, "config") : NULL;
	free(dir);
	{ const char *bo = getenv("POLARIS_BAR_OUTPUT"); if (bo) { const char *bp = strchr(bo, '|'); if (bp && bp[1]) snprintf(st->own_edge, sizeof(st->own_edge), "%s", bp+1); } } reload_config(st); pconfig_stamp_get(st->config_path, &st->config_mtime);
	st->appearance_stamp = appearance_stamp(st);
	st->next_config_check = now_ms() + 2000;
	clock_update(st);
	status_refresh(st);
	st->next_status_at = now_ms() + 5000;
	st->next_vol_at = now_ms();
	st->icons = pui_icon_cache_create();
	int pref_h = (st->config.bar_height > 0 ? st->config.bar_height : 32) + bar_tip_px(st);
	int pref_w = bar_is_vertical(st) ? (st->config.bar_height > 0 ? st->config.bar_height : 32) : 1024;
	if (bar_is_vertical(st))
		pref_h = 800;
	/* With bar_per_screen the compositor spawns one bar per output and passes
	 * POLARIS_BAR_OUTPUT; the output name rides in the app_id so the
	 * compositor can map this bar to its own output. */
	char bar_app_id[160];
	const char *bar_out = getenv("POLARIS_BAR_OUTPUT");
	if (bar_out && bar_out[0])
		snprintf(bar_app_id, sizeof(bar_app_id), "polaris-bar:%s", bar_out);
	else
		snprintf(bar_app_id, sizeof(bar_app_id), "polaris-bar");
	st->app = pui_app_create(bar_app_id, "Polaris Bar", pref_w, pref_h,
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
		probe_poll(st);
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
		/* Volume: start the async probe only once the bar has painted, then
		 * repeat every few seconds. The UI never waits for wpctl/pactl. */
		if (st->visible && st->probe_stage == PROBE_NONE && now >= st->next_vol_at)
			probe_start(st);
		/* Drive the hover fade: keep redrawing while it runs, then paint one
		 * final settled frame and go back to an idle timeout. */
		if (st->hover_animating) {
			if (!st->config.animations || st->style != BAR_STYLE_MODERN ||
					now >= st->hover_anim_start + HOVER_ANIM_MS) {
				st->hover_animating = false;
				st->hover_prev_type = HIT_NONE;
				st->hover_prev_index = 0;
				pui_app_request_redraw(st->app);
			} else {
				pui_app_request_redraw(st->app);
			}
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
		if (pshell_config_blur(&st->config) && !st->glass.have_rect) {
			if (pui_glass_sync(&st->glass, "polaris-bar", false))
				pui_app_request_redraw(st->app);
			if (timeout > 80)
				timeout = 80;
		}
		if (st->hover_animating) {
			int64_t rem = st->hover_anim_start + HOVER_ANIM_MS - now;
			if (rem < 4)
				rem = 4;
			if (timeout > rem)
				timeout = rem;
			/* Step at roughly 60 fps for a smooth fade. */
			if (timeout > 12)
				timeout = 12;
		}
		if (st->probe_stage != PROBE_NONE && timeout > 15)
			timeout = 15;
		if (st->visible && pshell_flow_tick(&st->config, false)) {
			pui_app_request_redraw(st->app);
			if (timeout > PSHELL_FLOW_FRAME_MS)
				timeout = PSHELL_FLOW_FRAME_MS;
		}
		if (pui_app_iterate(st->app, (int)timeout) < 0)
			break;
	}
	probe_shutdown(st);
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