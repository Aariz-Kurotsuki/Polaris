#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"

#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>

#define S_MAX_THEMES 16
#define S_MAX_BINDS 10

enum skind { K_FLOAT, K_INT, K_BOOL, K_ENUM, K_TEXT, K_KEYBIND, K_ACTION };

struct srow {
	const char *label;
	const char *key;
	enum skind kind;
	double min, max, step;
	const char *const *enums;
	int nenums;
};

struct ssection {
	const char *name;
	const struct srow *rows;
	int nrows;
};

static const char *const enum_theme[] = { "polestar" };
static const char *const enum_modifier[] = { "auto", "super", "alt" };
static const char *const enum_xwayland[] = { "auto", "off" };
static const char *const enum_layout[] = { "us", "gb", "de", "fr", "es", "ru", "tr" };
static const char *const enum_lid[] = { "ignore", "suspend", "lock" };

static const struct srow rows_appearance[] = {
	{ "UI scale", "ui_scale", K_FLOAT, 0.75, 2.0, 0.05, NULL, 0 },
	{ "Theme", "theme", K_ENUM, 0, 0, 1, enum_theme, 1 },
	{ "Font", "font", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Bar height", "bar_height", K_INT, 16, 96, 1, NULL, 0 },
	{ "Window gaps", "gaps", K_INT, 0, 64, 2, NULL, 0 },
	{ "Wallpaper path", "wallpaper", K_TEXT, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_display[] = {
	{ "Output scale", "output_scale", K_FLOAT, 0.5, 4.0, 0.25, NULL, 0 },
	{ "XWayland", "xwayland", K_ENUM, 0, 0, 1, enum_xwayland, 2 },
	{ "Modifier key", "modifier", K_ENUM, 0, 0, 1, enum_modifier, 3 },
};
static const struct srow rows_input[] = {
	{ "Mouse natural scroll", "mouse_natural_scroll", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Touchpad natural scroll", "touchpad_natural_scroll", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Touchpad tap to click", "touchpad_tap_to_click", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Keyboard layout", "keyboard_layout", K_ENUM, 0, 0, 1, enum_layout, 7 },
	{ "Key repeat rate", "keyboard_repeat_rate", K_INT, 1, 100, 1, NULL, 0 },
	{ "Key repeat delay", "keyboard_repeat_delay", K_INT, 100, 5000, 50, NULL, 0 },
};
static const struct srow rows_keybinds[] = {
	{ "Terminal", "terminal", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Launcher", "launcher", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Close window", "close", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Toggle tiling", "tiling", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Fullscreen", "fullscreen", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Reload config", "reload", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Quit Polaris", "quit", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Screenshot", "screenshot", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Screenshot area", "screenshot-area", K_KEYBIND, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_apps[] = {
	{ "Pinned apps (CSV ids)", "pinned", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Autostart (cmd; cmd)", "autostart", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Terminal command", "terminal", K_TEXT, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_system[] = {
	{ "Idle timeout (seconds)", "idle_timeout", K_INT, 0, 3600, 30, NULL, 0 },
	{ "Lid action", "lid_action", K_ENUM, 0, 0, 1, enum_lid, 3 },
	{ "Do not disturb", "notifications_dnd", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Log out", "logout", K_ACTION, 0, 0, 0, NULL, 0 },
	{ "Suspend", "suspend", K_ACTION, 0, 0, 0, NULL, 0 },
	{ "Reboot", "reboot", K_ACTION, 0, 0, 0, NULL, 0 },
	{ "Power off", "poweroff", K_ACTION, 0, 0, 0, NULL, 0 },
};

static const struct ssection sections[] = {
	{ "Appearance", rows_appearance, (int)(sizeof(rows_appearance) / sizeof(rows_appearance[0])) },
	{ "Display", rows_display, (int)(sizeof(rows_display) / sizeof(rows_display[0])) },
	{ "Input", rows_input, (int)(sizeof(rows_input) / sizeof(rows_input[0])) },
	{ "Keybinds", rows_keybinds, (int)(sizeof(rows_keybinds) / sizeof(rows_keybinds[0])) },
	{ "Apps", rows_apps, (int)(sizeof(rows_apps) / sizeof(rows_apps[0])) },
	{ "System", rows_system, (int)(sizeof(rows_system) / sizeof(rows_system[0])) },
};
#define S_NSECTIONS ((int)(sizeof(sections) / sizeof(sections[0])))

static const char *const bind_actions[S_MAX_BINDS] = {
	"terminal", "launcher", "close", "tiling", "fullscreen", "reload", "quit",
	"screenshot", "screenshot-area", NULL
};
static const char *const bind_defaults[S_MAX_BINDS] = {
	"Return", "d", "q", "t", "f", "Shift+r", "Shift+e", "s", "Shift+s", NULL
};

struct settings_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	int section;
	int selected;
	int scroll_top;
	int hover;
	char message[160];
	char message_kind[16];

	/* editable values */
	char editing_key[64];
	char edit_buf[512];
	char capturing_action[32];
	char confirm_action[32];

	/* key bindings, parallel to bind_actions */
	char binds[S_MAX_BINDS][64];

	/* theme discovery */
	char themes[S_MAX_THEMES][64];
	const char *theme_ptrs[S_MAX_THEMES];
	int nthemes;

	/* layout from last draw */
	double side_w, panel_x, panel_w, row_y, row_h, rows_h;
	int vis_rows;
	int section_y0;
	double section_h;
};

static double ui_scale(const struct settings_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75) sc = 0.75;
	if (sc > 2.0) sc = 2.0;
	return sc;
}

static char *config_path(void) {
	char *dir = polaris_config_dir();
	char *p = dir ? path_join(dir, "config") : NULL;
	free(dir);
	return p;
}

static int action_index(const char *name) {
	for (int i = 0; bind_actions[i]; i++)
		if (strcmp(bind_actions[i], name) == 0)
			return i;
	return -1;
}

static void binds_init(struct settings_state *st) {
	for (int i = 0; i < S_MAX_BINDS && bind_actions[i]; i++)
		snprintf(st->binds[i], sizeof(st->binds[i]), "%s", bind_defaults[i]);
	if (!st->config.keybinds[0])
		return;
	char *copy = xstrdup(st->config.keybinds);
	char *save = NULL;
	for (char *part = strtok_r(copy, ";", &save); part; part = strtok_r(NULL, ";", &save)) {
		char *eq = strchr(part, '=');
		if (!eq)
			continue;
		*eq = 0;
		char *name = trim_inplace(part);
		char *val = trim_inplace(eq + 1);
		int idx = action_index(name);
		if (idx >= 0 && *val)
			snprintf(st->binds[idx], sizeof(st->binds[idx]), "%s", val);
	}
	free(copy);
}

static void binds_serialize(const struct settings_state *st, char *out, size_t cap) {
	out[0] = 0;
	size_t used = 0;
	for (int i = 0; i < S_MAX_BINDS && bind_actions[i]; i++) {
		int n = snprintf(out + used, cap > used ? cap - used : 0, "%s%s=%s",
			i > 0 ? ";" : "", bind_actions[i], st->binds[i]);
		if (n < 0 || (size_t)n >= (cap > used ? cap - used : 0)) {
			/* Truncate safely at the previous entry. */
			if (used > 0 && used < cap)
				out[used > 0 ? used - 1 : 0] = 0;
			break;
		}
		used += (size_t)n;
	}
}

static void themes_discover(struct settings_state *st) {
	st->nthemes = 0;
	snprintf(st->themes[st->nthemes++], sizeof(st->themes[0]), "polestar");
	char *dir = polaris_config_dir();
	char *tdir = dir ? path_join(dir, "themes") : NULL;
	free(dir);
	DIR *d = tdir ? opendir(tdir) : NULL;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) != NULL && st->nthemes < S_MAX_THEMES) {
			const char *n = de->d_name;
			if (!n || !*n || n[0] == '.')
				continue;
			if (strcmp(n, "polestar") == 0)
				continue;
			char *full = path_join(tdir, n);
			struct stat sb;
			bool reg = full && stat(full, &sb) == 0 && S_ISREG(sb.st_mode);
			free(full);
			if (!reg)
				continue;
			snprintf(st->themes[st->nthemes++], sizeof(st->themes[0]), "%.63s", n);
		}
		closedir(d);
	}
	free(tdir);
	for (int i = 0; i < st->nthemes; i++)
		st->theme_ptrs[i] = st->themes[i];
}

static const char *const *row_enums(struct settings_state *st, const struct srow *row, int *n) {
	if (strcmp(row->key, "theme") == 0) {
		*n = st->nthemes;
		return st->theme_ptrs;
	}
	*n = row->nenums;
	return row->enums;
}

static void set_message(struct settings_state *st, const char *kind, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(st->message, sizeof(st->message), fmt, ap);
	va_end(ap);
	snprintf(st->message_kind, sizeof(st->message_kind), "%s", kind);
}

/* Applies key=value to the local config, then pushes it to a running compositor
 * (which writes the config file and reloads live). If no compositor is reachable,
 * writes the config file directly. */
static bool apply_value(struct settings_state *st, const char *key, const char *value) {
	struct pconfig next = st->config;
	if (!pconfig_apply_kv(&next, key, value)) {
		set_message(st, "urgent", "Unknown setting: %s", key);
		pui_app_request_redraw(st->app);
		return false;
	}
	char formatted[1024];
	if (!pconfig_format_value(&next, key, formatted, sizeof(formatted))) {
		set_message(st, "urgent", "Cannot store %s", key);
		pui_app_request_redraw(st->app);
		return false;
	}
	st->config = next;
	int fd = ipc_connect();
	if (fd >= 0) {
		ipc_send_line(fd, "set-config %s %s", key, formatted);
		close(fd);
	} else {
		char *path = config_path();
		if (path) {
			pconfig_write_key(path, key, formatted);
			free(path);
		}
	}
	if (strcmp(key, "theme") == 0) {
		if (!ptheme_load(&st->theme, st->config.theme))
			ptheme_load(&st->theme, "polestar");
	}
	set_message(st, "ok", "%s = %s", key, formatted);
	pui_app_request_redraw(st->app);
	return true;
}

static void apply_keybinds(struct settings_state *st) {
	char out[512];
	binds_serialize(st, out, sizeof(out));
	if (apply_value(st, "keybinds", out))
		set_message(st, "ok", "Key binding updated");
}

static void section_changed(struct settings_state *st) {
	st->selected = 0;
	st->scroll_top = 0;
	st->hover = -1;
	st->editing_key[0] = 0;
	st->capturing_action[0] = 0;
	st->confirm_action[0] = 0;
	st->message[0] = 0;
	pui_app_request_redraw(st->app);
}

/* Power action: only reached on the second explicit activation of the same row. */
static void run_power_action(struct settings_state *st, const char *action, const char *label) {
	int fd = ipc_connect();
	if (fd < 0) {
		set_message(st, "urgent", "No compositor reachable for %s", label);
		pui_app_request_redraw(st->app);
		return;
	}
	ipc_send_line(fd, "power %s --yes", action);
	close(fd);
	set_message(st, "ok", "%s requested", label);
	pui_app_request_redraw(st->app);
}

static void adjust_row(struct settings_state *st, int idx, int dir, bool activate) {
	if (st->section < 0 || st->section >= S_NSECTIONS)
		return;
	const struct ssection *sec = &sections[st->section];
	if (idx < 0 || idx >= sec->nrows)
		return;
	const struct srow *row = &sec->rows[idx];
	char cur[1024] = "";
	pconfig_format_value(&st->config, row->key, cur, sizeof(cur));

	switch (row->kind) {
	case K_BOOL: {
		if (!activate && dir == 0)
			return;
		bool v = strcasecmp(cur, "on") == 0;
		apply_value(st, row->key, v ? "off" : "on");
		return;
	}
	case K_FLOAT: {
		double v = strtod(cur, NULL);
		v += (double)dir * row->step;
		if (v < row->min) v = row->min;
		if (v > row->max) v = row->max;
		char buf[64];
		snprintf(buf, sizeof(buf), "%.2f", v);
		apply_value(st, row->key, buf);
		return;
	}
	case K_INT: {
		long v = strtol(cur, NULL, 10);
		v += (long)dir * (long)row->step;
		if (v < (long)row->min) v = (long)row->min;
		if (v > (long)row->max) v = (long)row->max;
		char buf[64];
		snprintf(buf, sizeof(buf), "%ld", v);
		apply_value(st, row->key, buf);
		return;
	}
	case K_ENUM: {
		int n = 0;
		const char *const *vals = row_enums(st, row, &n);
		if (n <= 0 || !vals)
			return;
		int at = -1;
		for (int i = 0; i < n; i++)
			if (vals[i] && strcmp(vals[i], cur) == 0) {
				at = i;
				break;
			}
		int step = (dir == 0) ? 1 : dir;
		int next = at < 0 ? 0 : (at + step) % n;
		if (next < 0) next += n;
		if (vals[next])
			apply_value(st, row->key, vals[next]);
		return;
	}
	case K_TEXT:
		if (activate) {
			snprintf(st->editing_key, sizeof(st->editing_key), "%s", row->key);
			snprintf(st->edit_buf, sizeof(st->edit_buf), "%.511s", cur);
			st->capturing_action[0] = 0;
			set_message(st, "ok", "Editing %s — Enter saves, Esc cancels", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	case K_KEYBIND:
		if (activate) {
			snprintf(st->capturing_action, sizeof(st->capturing_action), "%s", row->key);
			st->editing_key[0] = 0;
			st->confirm_action[0] = 0;
			set_message(st, "ok", "Press a key for %s (Esc cancels)", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	case K_ACTION:
		if (!activate || dir != 0)
			return;
		if (strcmp(st->confirm_action, row->key) == 0) {
			st->confirm_action[0] = 0;
			run_power_action(st, row->key, row->label);
		} else {
			snprintf(st->confirm_action, sizeof(st->confirm_action), "%s", row->key);
			set_message(st, "urgent", "Press Enter again to confirm: %s (any other key cancels)", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	}
}

static void format_bind_display(const struct settings_state *st, const char *spec,
		char *out, size_t cap) {
	const char *mod = strcmp(st->config.modifier, "alt") == 0 ? "Alt" : "Super";
	char key[64];
	snprintf(key, sizeof(key), "%s", spec ? spec : "");
	/* Uppercase only a single-letter key (for example d -> D) for readability. */
	char *plus = strrchr(key, '+');
	char *last = plus ? plus + 1 : key;
	if (last[0] >= 'a' && last[0] <= 'z' && last[1] == 0)
		last[0] = (char)(last[0] - 'a' + 'A');
	if (strncmp(key, "Shift+", 6) == 0)
		snprintf(out, cap, "%s+%s", mod, key);
	else
		snprintf(out, cap, "%s+%s", mod, key);
}

static void get_row_value(const struct settings_state *st, const struct srow *row, char *out, size_t cap) {
	if (row->kind == K_KEYBIND) {
		int ai = action_index(row->key);
		if (ai >= 0)
			format_bind_display(st, st->binds[ai], out, cap);
		else
			snprintf(out, cap, "—");
		return;
	}
	if (!pconfig_format_value(&st->config, row->key, out, cap) || !out[0])
		snprintf(out, cap, "(not set)");
}

static void draw_settings(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct settings_state *st = user;
	double sc = ui_scale(st);
	double w = width, h = height;
	double pad = 14.0 * sc;

	pui_rgba(cr, st->theme.bg);
	cairo_paint(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0);
	cairo_rectangle(cr, 0.5, 0.5, w - 1.0, h - 1.0);
	cairo_stroke(cr);

	/* Sidebar. */
	double side_w = 158.0 * sc;
	if (side_w > w * 0.42) side_w = w * 0.42;
	st->side_w = side_w;
	pui_rgba(cr, st->theme.bg_alt);
	cairo_rectangle(cr, 1.0, 1.0, side_w - 1.0, h - 2.0);
	cairo_fill(cr);

	pui_draw_text(cr, st->config.font, sc * 1.02, "Polaris Settings", pad * 0.7, pad * 0.5,
		side_w - pad, 26.0 * sc, st->theme.fg, 0, true);

	double sy = 52.0 * sc;
	st->section_y0 = (int)sy;
	st->section_h = 34.0 * sc;
	for (int i = 0; i < S_NSECTIONS; i++) {
		double y = sy + (double)i * st->section_h;
		bool sel = i == st->section;
		if (sel) {
			pui_rgba(cr, st->theme.selection);
			pui_rrect(cr, 6.0 * sc, y + 2.0 * sc, side_w - 12.0 * sc,
				st->section_h - 4.0 * sc, 6.0 * sc);
			cairo_fill(cr);
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, 6.0 * sc, y + 6.0 * sc, 3.0 * sc,
				st->section_h - 12.0 * sc, 1.5 * sc);
			cairo_fill(cr);
		}
		pui_draw_text(cr, st->config.font, sc, sections[i].name,
			16.0 * sc, y, side_w - 24.0 * sc, st->section_h,
			sel ? st->theme.fg : st->theme.fg_dim, 0, true);
	}

	/* Panel. */
	double px = side_w + 16.0 * sc;
	double pw = w - px - 14.0 * sc;
	if (pw < 40.0) pw = 40.0;
	st->panel_x = px;
	st->panel_w = pw;
	const struct ssection *sec = &sections[st->section];
	if (st->selected >= sec->nrows)
		st->selected = sec->nrows > 0 ? sec->nrows - 1 : 0;
	if (st->selected < 0)
		st->selected = 0;

	pui_draw_text(cr, st->config.font, sc * 1.15, sec->name, px, 8.0 * sc,
		pw, 30.0 * sc, st->theme.fg, 0, true);
	pui_rgba(cr, st->theme.border);
	cairo_rectangle(cr, px, 42.0 * sc, pw, 1.0);
	cairo_fill(cr);

	double ry0 = 50.0 * sc;
	double row_h = 38.0 * sc;
	double footer_h = 30.0 * sc;
	double avail = h - ry0 - footer_h - 4.0 * sc;
	if (avail < row_h) avail = row_h;
	int vis = (int)(avail / row_h);
	if (vis < 1) vis = 1;
	st->row_y = ry0;
	st->row_h = row_h;
	st->rows_h = avail;
	st->vis_rows = vis;

	if (st->selected < st->scroll_top)
		st->scroll_top = st->selected;
	if (st->selected >= st->scroll_top + vis)
		st->scroll_top = st->selected - vis + 1;
	int max_top = sec->nrows > vis ? sec->nrows - vis : 0;
	if (st->scroll_top > max_top)
		st->scroll_top = max_top;
	if (st->scroll_top < 0)
		st->scroll_top = 0;

	for (int r = 0; r < vis; r++) {
		int idx = st->scroll_top + r;
		if (idx >= sec->nrows)
			break;
		const struct srow *row = &sec->rows[idx];
		double y = ry0 + (double)r * row_h;
		bool sel = idx == st->selected;
		bool hov = idx == st->hover && !sel;
		if (sel || hov) {
			pui_rgba(cr, sel ? st->theme.selection : st->theme.bg_alt);
			pui_rrect(cr, px - 4.0 * sc, y + 2.0 * sc, pw + 8.0 * sc,
				row_h - 4.0 * sc, 6.0 * sc);
			cairo_fill(cr);
		}
		double label_w = pw * 0.50;
		pui_draw_text(cr, st->config.font, sc, row->label, px + 4.0 * sc, y,
			label_w - 4.0 * sc, row_h, st->theme.fg, 0, true);

		char val[1024];
		bool editing = st->editing_key[0] && strcmp(st->editing_key, row->key) == 0;
		bool capturing = st->capturing_action[0] &&
			strcmp(st->capturing_action, row->key) == 0 &&
			row->kind == K_KEYBIND;
		if (editing) {
			char shown[560];
			snprintf(shown, sizeof(shown), "%s|", st->edit_buf);
			pui_rgba(cr, st->theme.bg);
			pui_rrect(cr, px + label_w, y + 4.0 * sc, pw - label_w - 4.0 * sc,
				row_h - 8.0 * sc, 5.0 * sc);
			cairo_fill(cr);
			pui_rgba(cr, st->theme.accent);
			cairo_set_line_width(cr, 1.5);
			cairo_rectangle(cr, px + label_w, y + 4.0 * sc, pw - label_w - 4.0 * sc,
				row_h - 8.0 * sc);
			cairo_stroke(cr);
			pui_draw_text(cr, st->config.font, sc, shown, px + label_w + 8.0 * sc, y,
				pw - label_w - 18.0 * sc, row_h, st->theme.fg, 0, true);
		} else if (capturing) {
			pui_draw_text(cr, st->config.font, sc, "Press a key...", px + label_w, y,
				pw - label_w - 8.0 * sc, row_h, st->theme.accent, 2, true);
		} else if (row->kind == K_ACTION) {
			bool armed = strcmp(st->confirm_action, row->key) == 0;
			pui_draw_text(cr, st->config.font, sc,
				armed ? "Press Enter to confirm" : "Enter", px + label_w, y,
				pw - label_w - 8.0 * sc, row_h,
				armed ? st->theme.urgent : st->theme.accent, 2, true);
		} else {
			get_row_value(st, row, val, sizeof(val));
			bool on = row->kind == K_BOOL && strcasecmp(val, "on") == 0;
			uint32_t color = st->theme.fg;
			if (row->kind == K_BOOL)
				color = on ? st->theme.accent : st->theme.fg_dim;
			else if (row->kind == K_KEYBIND || row->kind == K_ENUM || row->kind == K_TEXT)
				color = st->theme.accent;
			const char *fmt = val;
			char decorated[1088];
			if (row->kind == K_FLOAT || row->kind == K_INT || row->kind == K_ENUM) {
				snprintf(decorated, sizeof(decorated), "‹  %s  ›", val);
				fmt = decorated;
			}
			pui_draw_text(cr, st->config.font, sc, fmt, px + label_w, y,
				pw - label_w - 8.0 * sc, row_h, color, 2, true);
		}
	}

	if (sec->nrows > vis) {
		double track_x = w - 8.0 * sc;
		double track_y = ry0 + 2.0 * sc;
		double track_h = (double)vis * row_h - 4.0 * sc;
		if (track_h > 4.0 * sc) {
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, track_x, track_y, 3.0 * sc, track_h, 1.5 * sc);
			cairo_fill(cr);
			double thumb_h = track_h * (double)vis / (double)sec->nrows;
			if (thumb_h < 10.0 * sc) thumb_h = 10.0 * sc;
			double denom = sec->nrows > vis ? (double)(sec->nrows - vis) : 1.0;
			double thumb_y = track_y + (track_h - thumb_h) *
				(double)st->scroll_top / denom;
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, track_x, thumb_y, 3.0 * sc, thumb_h, 1.5 * sc);
			cairo_fill(cr);
		}
	}

	/* Footer. */
	double fy = h - footer_h;
	pui_rgba(cr, st->theme.border);
	cairo_rectangle(cr, px, fy - 2.0 * sc, pw, 1.0);
	cairo_fill(cr);
	char counter[48];
	snprintf(counter, sizeof(counter), "%d / %d", st->selected + 1, sec->nrows);
	double cw = pui_text_width(cr, st->config.font, sc * 0.82, counter) + 8.0 * sc;
	pui_draw_text(cr, st->config.font, sc * 0.82, counter, w - 14.0 * sc - cw, fy,
		cw, footer_h, st->theme.fg_dim, 2, false);
	double mw = pw - cw - 12.0 * sc;
	if (st->message[0] && mw > 20.0 * sc) {
		uint32_t mc = strcmp(st->message_kind, "urgent") == 0 ? st->theme.urgent :
			(st->message[0] ? st->theme.accent : st->theme.fg_dim);
		pui_draw_text(cr, st->config.font, sc * 0.82, st->message, px, fy, mw,
			footer_h, mc, 0, true);
	} else {
		pui_draw_text(cr, st->config.font, sc * 0.82,
			"↑↓ select   ←→ change   Enter edit   Tab section   Esc close",
			px, fy, pw - 8.0 * sc, footer_h, st->theme.fg_dim, 0, true);
	}
}

/* ------------------------------------------------------------ input */

static void trim_utf8(char *s) {
	size_t n = strlen(s);
	if (n == 0)
		return;
	n--;
	while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
		n--;
	s[n] = 0;
}

static bool is_modifier_keysym(xkb_keysym_t sym) {
	switch (sym) {
	case XKB_KEY_Shift_L: case XKB_KEY_Shift_R:
	case XKB_KEY_Control_L: case XKB_KEY_Control_R:
	case XKB_KEY_Alt_L: case XKB_KEY_Alt_R:
	case XKB_KEY_Super_L: case XKB_KEY_Super_R:
	case XKB_KEY_Meta_L: case XKB_KEY_Meta_R:
	case XKB_KEY_ISO_Level3_Shift: case XKB_KEY_Caps_Lock:
	case XKB_KEY_Num_Lock:
		return true;
	default:
		return false;
	}
}

static void key_cb(struct pui_app *app, xkb_keysym_t sym, const char *text, uint32_t mods,
		bool pressed, void *user) {
	struct settings_state *st = user;
	if (!pressed)
		return;

	/* Keybinding capture. */
	if (st->capturing_action[0]) {
		if (sym == XKB_KEY_Escape) {
			st->capturing_action[0] = 0;
			set_message(st, "ok", "Key capture cancelled");
			pui_app_request_redraw(app);
			return;
		}
		if (is_modifier_keysym(sym))
			return;
		char name[64] = "";
		if (xkb_keysym_get_name(sym, name, sizeof(name)) <= 0 || !name[0]) {
			set_message(st, "urgent", "Unsupported key");
			pui_app_request_redraw(app);
			return;
		}
		int ai = action_index(st->capturing_action);
		if (ai >= 0) {
			bool shift = (mods & (1u << 0)) != 0; /* Shift is modifier index 0 */
			if (shift)
				snprintf(st->binds[ai], sizeof(st->binds[ai]), "Shift+%.57s", name);
			else
				snprintf(st->binds[ai], sizeof(st->binds[ai]), "%s", name);
		}
		st->capturing_action[0] = 0;
		apply_keybinds(st);
		return;
	}

	/* Text editing. */
	if (st->editing_key[0]) {
		if (sym == XKB_KEY_Escape) {
			st->editing_key[0] = 0;
			set_message(st, "ok", "Edit cancelled");
			pui_app_request_redraw(app);
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			char key[64];
			snprintf(key, sizeof(key), "%s", st->editing_key);
			st->editing_key[0] = 0;
			apply_value(st, key, st->edit_buf);
			return;
		}
		if (sym == XKB_KEY_BackSpace) {
			trim_utf8(st->edit_buf);
			pui_app_request_redraw(app);
			return;
		}
		if (text && *text && (mods & ((1u << 2) | (1u << 3))) == 0 /* Control/Alt */) {
			size_t cur = strlen(st->edit_buf);
			size_t add = strlen(text);
			if (cur + add + 1 < sizeof(st->edit_buf)) {
				memcpy(st->edit_buf + cur, text, add + 1);
				pui_app_request_redraw(app);
			}
			return;
		}
		return;
	}

	const struct ssection *sec = &sections[st->section];
	/* Any key other than Enter/space disarms a pending power confirmation. */
	if (st->confirm_action[0] && sym != XKB_KEY_Return &&
	    sym != XKB_KEY_KP_Enter && sym != XKB_KEY_space) {
		st->confirm_action[0] = 0;
		st->message[0] = 0;
		pui_app_request_redraw(app);
	}
	switch (sym) {
	case XKB_KEY_Escape:
		pui_app_quit(app);
		return;
	case XKB_KEY_Tab:
		if (mods & (1u << 0))
			st->section = (st->section + S_NSECTIONS - 1) % S_NSECTIONS;
		else
			st->section = (st->section + 1) % S_NSECTIONS;
		section_changed(st);
		return;
	case XKB_KEY_ISO_Left_Tab:
		st->section = (st->section + S_NSECTIONS - 1) % S_NSECTIONS;
		section_changed(st);
		return;
	case XKB_KEY_Page_Down:
		st->section = (st->section + 1) % S_NSECTIONS;
		section_changed(st);
		return;
	case XKB_KEY_Page_Up:
		st->section = (st->section + S_NSECTIONS - 1) % S_NSECTIONS;
		section_changed(st);
		return;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
		if (sec->nrows > 0)
			st->selected = (st->selected + 1) % sec->nrows;
		st->message[0] = 0;
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
		if (sec->nrows > 0)
			st->selected = (st->selected + sec->nrows - 1) % sec->nrows;
		st->message[0] = 0;
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_Home:
		st->selected = 0;
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_End:
		st->selected = sec->nrows > 0 ? sec->nrows - 1 : 0;
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_Left:
	case XKB_KEY_KP_Left:
		adjust_row(st, st->selected, -1, false);
		return;
	case XKB_KEY_Right:
	case XKB_KEY_KP_Right:
		adjust_row(st, st->selected, 1, false);
		return;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
	case XKB_KEY_space:
		adjust_row(st, st->selected, 0, true);
		return;
	default:
		break;
	}
}

static void pointer_button_cb(struct pui_app *app, double x, double y, uint32_t button,
		bool pressed, void *user) {
	struct settings_state *st = user;
	if (!pressed || button != 0x110) /* BTN_LEFT */
		return;
	double sc = ui_scale(st);
	if (x < st->side_w) {
		int idx = (int)((y - (double)st->section_y0) / st->section_h);
		if (idx >= 0 && idx < S_NSECTIONS && idx != st->section) {
			st->section = idx;
			section_changed(st);
		}
		return;
	}
	const struct ssection *sec = &sections[st->section];
	if (y >= st->row_y && y < st->row_y + st->rows_h) {
		int r = (int)((y - st->row_y) / st->row_h);
		int idx = st->scroll_top + r;
		if (idx < 0 || idx >= sec->nrows)
			return;
		if (idx != st->selected)
			st->confirm_action[0] = 0;
		st->selected = idx;
		st->message[0] = 0;
		double rel = (x - st->panel_x) / (st->panel_w > 1 ? st->panel_w : 1);
		if (rel < 0.34)
			adjust_row(st, idx, -1, false);
		else if (rel > 0.66)
			adjust_row(st, idx, 1, false);
		else if (sec->rows[idx].kind == K_BOOL || sec->rows[idx].kind == K_ACTION)
			adjust_row(st, idx, 0, true);
		pui_app_request_redraw(app);
	} else if (st->confirm_action[0]) {
		st->confirm_action[0] = 0;
		st->message[0] = 0;
		pui_app_request_redraw(app);
	}
	(void)sc;
}

static void pointer_motion_cb(struct pui_app *app, double x, double y, void *user) {
	struct settings_state *st = user;
	int hov = -1;
	if (x >= st->panel_x && y >= st->row_y && y < st->row_y + st->rows_h) {
		int r = (int)((y - st->row_y) / st->row_h);
		int idx = st->scroll_top + r;
		const struct ssection *sec = &sections[st->section];
		if (idx >= 0 && idx < sec->nrows)
			hov = idx;
	}
	if (hov != st->hover) {
		st->hover = hov;
		if (!st->app) (void)app;
		pui_app_request_redraw(app);
	}
}

static void pointer_axis_cb(struct pui_app *app, double x, double y, uint32_t axis,
		double value, void *user) {
	(void)x; (void)y;
	if (axis != 0) /* vertical */
		return;
	struct settings_state *st = user;
	int dir = value < 0 ? 1 : -1;
	adjust_row(st, st->selected, dir, false);
	pui_app_request_redraw(app);
}

static const struct pui_callbacks settings_callbacks = {
	.draw = draw_settings,
	.key = key_cb,
	.pointer_button = pointer_button_cb,
	.pointer_motion = pointer_motion_cb,
	.pointer_axis = pointer_axis_cb,
};

/* ------------------------------------------------------------ main */

static void usage(void) {
	printf("Usage: polaris-settings [options]\n"
		"  --section NAME   open Appearance|Display|Input|Keybinds|Apps|System\n"
		"  --print          print current config values and exit\n"
		"  --version        print version\n"
		"  --help           show this help\n");
}

static int print_values(const struct settings_state *st) {
	for (int s = 0; s < S_NSECTIONS; s++) {
		printf("[%s]\n", sections[s].name);
		for (int r = 0; r < sections[s].nrows; r++) {
			char val[1024];
			get_row_value(st, &sections[s].rows[r], val, sizeof(val));
			printf("%s = %s\n", sections[s].rows[r].key, val);
		}
	}
	return 0;
}

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	plog_set_prog("polaris-settings");
	plog_set_level_from_env();
	struct settings_state *st = xcalloc(1, sizeof(*st));
	if (!st)
		return 1;
	char *dir = polaris_config_dir();
	char *cfgpath = dir ? path_join(dir, "config") : NULL;
	pconfig_defaults(&st->config);
	if (cfgpath)
		pconfig_load(&st->config, cfgpath);
	free(cfgpath);
	free(dir);
	if (!ptheme_load(&st->theme, st->config.theme))
		ptheme_load(&st->theme, "polestar");
	themes_discover(st);
	binds_init(st);
	st->selected = 0;

	bool print_only = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0) {
			usage();
			free(st);
			return 0;
		} else if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-settings %s\n", POLARIS_VERSION);
			free(st);
			return 0;
		} else if (strcmp(argv[i], "--print") == 0) {
			print_only = true;
		} else if (strcmp(argv[i], "--section") == 0 && i + 1 < argc) {
			const char *name = argv[++i];
			bool found = false;
			for (int s = 0; s < S_NSECTIONS; s++)
				if (strcasecmp(sections[s].name, name) == 0) {
					st->section = s;
					found = true;
					break;
				}
			if (!found) {
				fprintf(stderr, "polaris-settings: unknown section '%s'\n", name);
				free(st);
				return 2;
			}
		} else {
			fprintf(stderr, "polaris-settings: unknown option '%s'\n", argv[i]);
			usage();
			free(st);
			return 2;
		}
	}
	if (print_only)
		return print_values(st);

	double sc = ui_scale(st);
	int pref_w = (int)lround(760.0 * sc);
	int pref_h = (int)lround(560.0 * sc);
	st->app = pui_app_create("polaris-settings", "Polaris Settings", pref_w, pref_h,
		&settings_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-settings: cannot create Wayland window");
		free(st);
		return 1;
	}
	pui_app_request_redraw(st->app);
	while (!pui_app_should_quit(st->app)) {
		if (pui_app_iterate(st->app, -1) < 0)
			break;
	}
	pui_app_destroy(st->app);
	free(st);
	return 0;
}
