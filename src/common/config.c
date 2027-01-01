#include "config.h"
#include "../lock/lockcore.h"
#include "util.h"
#include "log.h"
#include "theme.h"
#include "wallpaper.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

void pconfig_stamp_get(const char *path, struct pconfig_stamp *out) {
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (!path)
		return;
	struct stat sb;
	if (stat(path, &sb) != 0)
		return;
	out->exists = true;
	out->sec = (long long)sb.st_mtim.tv_sec;
	out->nsec = (long)sb.st_mtim.tv_nsec;
	out->size = (long long)sb.st_size;
	out->ino = (unsigned long long)sb.st_ino;
}

bool pconfig_stamp_same(const struct pconfig_stamp *a, const struct pconfig_stamp *b) {
	if (!a || !b)
		return false;
	return a->exists == b->exists && a->sec == b->sec && a->nsec == b->nsec &&
		a->size == b->size && a->ino == b->ino;
}

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	if (!src) {
		dst[0] = 0;
		return;
	}
	snprintf(dst, cap, "%s", src);
}

/* Copies a command line if it is short enough and has no control characters.
 * An empty value is valid and means "unset". The destination is untouched on
 * failure. */
static bool single_line_command(const char *value, char *dst, size_t cap) {
	if (!value || !dst || cap == 0)
		return false;
	size_t len = strlen(value);
	if (len >= cap)
		return false;
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)value[i];
		if (ch < 0x20 || ch == 0x7f)
			return false;
	}
	memcpy(dst, value, len + 1);
	return true;
}

void pconfig_defaults(struct pconfig *c) {
	memset(c, 0, sizeof(*c));
	copy_str(c->modifier, sizeof(c->modifier), "auto");
	copy_str(c->terminal, sizeof(c->terminal), "foot");
	c->bar_height = 45;
	copy_str(c->bar_position, sizeof(c->bar_position), "bottom");
	copy_str(c->bar_alignment, sizeof(c->bar_alignment), "center");
	copy_str(c->taskbar_style, sizeof(c->taskbar_style), "modern");
	copy_str(c->bar_length_mode, sizeof(c->bar_length_mode), "fill");
	copy_str(c->bar_background, sizeof(c->bar_background), "default");
	c->bar_extra_edges[0] = 0;
	c->bar_floating = true;
	c->bar_blur = true;
	c->bar_autohide = false;
	copy_str(c->bar_visibility, sizeof(c->bar_visibility), "always");
	c->bar_hide_delay_ms = 300;
	c->bar_labels = false;
	c->bar_grouping = true;
	c->bar_per_screen = false;
	c->bar_length = 0;
	c->bar_margin = 8;
	c->bar_radius = 18;
	c->bar_opacity = 78;
	c->bar_icon_size = 0;
	c->bar_spacing = 6;
	copy_str(c->bar_arrangement, sizeof(c->bar_arrangement),
		"left:start,showdesk,apps;center:workspaces;right:tray,notifications,mesh,clock");
	c->bar_show_start = true;
	c->bar_show_showdesk = true;
	c->bar_show_apps = true;
	c->bar_show_clock = true;
	c->bar_show_tray_volume = true;
	c->bar_show_tray_network = true;
	c->bar_show_tray_battery = true;
	c->bar_show_notifications = true;
	c->bar_show_mesh = true;
	copy_str(c->font, sizeof(c->font), "Sans 10");
	c->ui_scale = 1.0;
	c->gaps = 6;
	c->tiling = true;
	copy_str(c->theme, sizeof(c->theme), "system");
	copy_str(c->palette, sizeof(c->palette), "default");
	c->wallpaper[0] = 0;
	copy_str(c->wallpaper_fit, sizeof(c->wallpaper_fit), "cover");
	c->pinned[0] = 0;
	c->autostart[0] = 0;
	c->keybinds[0] = 0;
	c->output_scale = 1.0;
	c->mouse_natural_scroll = false;
	c->pointer_speed = 0.0;
	copy_str(c->pointer_accel, sizeof(c->pointer_accel), "adaptive");
	c->scroll_factor = 1.0;
	c->touchpad_natural_scroll = false;
	c->touchpad_tap_to_click = true;
	c->touchpad_tap_drag = true;
	c->touchpad_dwt = true;
	copy_str(c->keyboard_layout, sizeof(c->keyboard_layout), "us");
	c->keyboard_repeat_rate = 25;
	c->keyboard_repeat_delay = 600;
	copy_str(c->xwayland, sizeof(c->xwayland), "auto");
	c->lock_enabled = false;
	copy_str(c->lock_quote, sizeof(c->lock_quote), LOCK_QUOTE_DEFAULT);
	c->lock_show_monitor = true;
	c->lock_show_session = true;
	c->lock_show_power = true;
	c->lock_background[0] = 0;
	copy_str(c->lock_background_fit, sizeof(c->lock_background_fit), "cover");
	c->lock_background_dim = 0;
	c->lock_background_blur = false;
	c->idle_timeout = 0;
	c->blank_timeout = 0;
	c->suspend_timeout = 0;
	copy_str(c->lid_action, sizeof(c->lid_action), "ignore");
	c->notifications_dnd = false;
	c->notifications_timeout = 5;
	copy_str(c->notifications_position, sizeof(c->notifications_position), "top-right");
	copy_str(c->notifications_style, sizeof(c->notifications_style), "card");
	copy_str(c->notifications_urgency, sizeof(c->notifications_urgency), "all");
	c->notifications_opacity = 85;
	c->notifications_width = 0;
	c->notifications_radius = 12;
	c->notifications_shadow = true;
	c->quicksettings_clipboard = false;
	c->osd = true;
	c->osd_opacity = 85;
	c->osd_radius = 14;
	c->glass = true;
	c->window_solid_fullscreen = true;
	c->glass_strength = 50;
	c->window_transparency = 0;
	c->blur_passes = 2;
	c->blur_radius = 16;
	copy_str(c->blur_mode, sizeof(c->blur_mode), "cached");
	c->frame_log = false;
	c->animations = true;
	c->reduced_motion = false;
	c->clock_seconds = true;
	copy_str(c->night_light, sizeof(c->night_light), "off");
	c->night_light_temp = 3500;
	copy_str(c->night_light_from, sizeof(c->night_light_from), "19:00");
	copy_str(c->night_light_to, sizeof(c->night_light_to), "07:00");
	c->window_titlebar = true;
	copy_str(c->window_button_order, sizeof(c->window_button_order), "min,max,close");
	c->window_radius = 10;
	c->window_shadows = true;
	c->window_borders = true;
	c->window_animation_ms = 150;
	copy_str(c->focus_policy, sizeof(c->focus_policy), "click");
	c->focus_new_windows = true;
	c->focus_popups = true;
	copy_str(c->focus_stealing, sizeof(c->focus_stealing), "low");
	c->focus_rise_delay_ms = 0;
	copy_str(c->tiling_layout, sizeof(c->tiling_layout), "dwindle");
	c->tiling_master_size = 55;
	copy_str(c->new_window_placement, sizeof(c->new_window_placement), "smart");
	c->icon_theme[0] = 0;
	c->app_icon[0] = 0;
	c->cursor_theme[0] = 0;
	c->cursor_size = 24;
	c->accent_color[0] = 0;
	copy_str(c->shell_theme, sizeof(c->shell_theme), "black");
	copy_str(c->shell_palette, sizeof(c->shell_palette), "default");
	c->shell_accent_color[0] = 0;
	c->shell_glass = true;
	c->shell_blur = true;
	c->shell_glass_strength = 50;
	c->shell_opacity = 78;
	copy_str(c->shell_background, sizeof(c->shell_background), "default");
	c->shell_flow = true;
	c->menu_radius = 9;
	c->menu_opacity = 84;
	c->desktop_icons = true;
	c->desktop_icon_size = 48;
	c->desktop_auto_arrange = true;
	c->settings_advanced = false;
	c->window_rules[0] = 0;
	c->alt_tab_previews = true;
	c->snap_layout_picker = true;
	c->workspace_overview = true;
	c->workspace_switcher = true;
	c->hot_corners = true;
	c->touchpad_gestures = true;
	c->session_restore = true;
	c->launcher_calculator = true;
	copy_str(c->start_menu_style, sizeof(c->start_menu_style), "nova");
}

bool pconfig_parse_time(const char *spec, int *minutes_out) {
	if (!spec || !*spec)
		return false;
	const char *colon = strchr(spec, ':');
	if (!colon || colon == spec || strchr(colon + 1, ':'))
		return false;
	size_t hlen = (size_t)(colon - spec);
	if (hlen < 1 || hlen > 2)
		return false;
	for (size_t i = 0; i < hlen; i++) {
		if (!isdigit((unsigned char)spec[i]))
			return false;
	}
	const char *m = colon + 1;
	if (!isdigit((unsigned char)m[0]) || !isdigit((unsigned char)m[1]) || m[2] != 0)
		return false;
	int hh = (hlen == 2) ? (spec[0] - '0') * 10 + (spec[1] - '0') : (spec[0] - '0');
	int mm = (m[0] - '0') * 10 + (m[1] - '0');
	if (hh > 23 || mm > 59)
		return false;
	if (minutes_out)
		*minutes_out = hh * 60 + mm;
	return true;
}

bool pconfig_notification_shown(const struct pconfig *c, int urgency) {
	if (!c)
		return true;
	if (strcmp(c->notifications_urgency, "critical") == 0)
		return urgency >= 2;
	if (strcmp(c->notifications_urgency, "normal") == 0)
		return urgency >= 1;
	return true;
}

bool pconfig_night_active(int from_min, int to_min, int now_min) {
	if (from_min < 0 || from_min >= 1440 || to_min < 0 || to_min >= 1440)
		return false;
	if (now_min < 0 || now_min >= 1440)
		return false;
	if (from_min == to_min)
		return false;
	if (from_min < to_min)
		return now_min >= from_min && now_min < to_min;
	return now_min >= from_min || now_min < to_min;
}

int pconfig_night_next_change(int from_min, int to_min, int now_min, int now_sec) {
	if (from_min < 0 || from_min >= 1440 || to_min < 0 || to_min >= 1440 ||
		from_min == to_min || now_min < 0 || now_min >= 1440)
		return -1;
	if (now_sec < 0)
		now_sec = 0;
	if (now_sec > 59)
		now_sec = 59;
	int best = -1;
	int bounds[2] = { from_min, to_min };
	for (int i = 0; i < 2; i++) {
		int b = bounds[i];
		int delta_min = b > now_min ? b - now_min : 1440 - now_min + b;
		int secs = delta_min * 60 - now_sec;
		if (secs < 1)
			secs = 1;
		if (best < 0 || secs < best)
			best = secs;
	}
	return best;
}

static bool layout_seg_ok(const char *s, size_t len) {
	if (len == 0 || len >= PCONFIG_LAYOUT_LEN)
		return false;
	for (size_t i = 0; i < len; i++) {
		unsigned char ch = (unsigned char)s[i];
		if (!isalnum(ch) && ch != '-' && ch != '_')
			return false;
	}
	return true;
}

/* Validates a comma-separated layout list and normalizes it to lowercase
 * without spaces. Returns false for empty/oversized/invalid segments. */
static bool normalize_layouts(const char *value, char *out, size_t cap) {
	if (!out || cap == 0 || !value)
		return false;
	out[0] = 0;
	const char *p = value;
	int count = 0;
	size_t used = 0;
	while (*p) {
		while (*p == ' ' || *p == '\t')
			p++;
		const char *start = p;
		while (*p && *p != ',')
			p++;
		const char *end = p;
		while (end > start && (end[-1] == ' ' || end[-1] == '\t'))
			end--;
		size_t len = (size_t)(end - start);
		if (!layout_seg_ok(start, len) || count >= PCONFIG_MAX_LAYOUTS)
			return false;
		if (used + len + (count > 0 ? 1 : 0) + 1 > cap)
			return false;
		if (count > 0)
			out[used++] = ',';
		for (size_t i = 0; i < len; i++)
			out[used + i] = (char)tolower((unsigned char)start[i]);
		used += len;
		out[used] = 0;
		count++;
		if (*p == ',') {
			p++;
			const char *q = p;
			while (*q == ' ' || *q == '\t')
				q++;
			if (!*q)
				return false;
		} else {
			break;
		}
	}
	return count > 0;
}

int pconfig_layout_count(const char *spec) {
	if (!spec || !*spec)
		return 0;
	int n = 1;
	for (const char *p = spec; *p; p++) {
		if (*p == ',') {
			if (++n > PCONFIG_MAX_LAYOUTS)
				return 0;
		}
		if (!isalnum((unsigned char)*p) && *p != ',' && *p != '-' && *p != '_')
			return 0;
	}
	return n;
}

bool pconfig_layout_at(const char *spec, int index, char *out, size_t cap) {
	if (!spec || !out || cap == 0 || index < 0)
		return false;
	const char *p = spec;
	int cur = 0;
	while (*p) {
		const char *start = p;
		while (*p && *p != ',')
			p++;
		size_t len = (size_t)(p - start);
		if (cur == index) {
			if (!layout_seg_ok(start, len) || len + 1 > cap)
				return false;
			memcpy(out, start, len);
			out[len] = 0;
			return true;
		}
		cur++;
		if (*p == ',')
			p++;
	}
	return false;
}

static bool one_of(const char *v, const char *a, const char *b, const char *c) {
	return (a && strcasecmp(v, a) == 0) || (b && strcasecmp(v, b) == 0) ||
		(c && strcasecmp(v, c) == 0);
}

/* Normalizes "#rrggbb" / "rrggbb" into "#rrggbb" (lowercase). Returns false on bad input. */
static bool normalize_hex_color(const char *in, char *out, size_t cap) {
	if (!in || !out || cap < 8)
		return false;
	if (*in == '#')
		in++;
	if (strlen(in) != 6)
		return false;
	for (int i = 0; i < 6; i++)
		if (!((in[i] >= '0' && in[i] <= '9') ||
				(in[i] >= 'a' && in[i] <= 'f') ||
				(in[i] >= 'A' && in[i] <= 'F')))
			return false;
	out[0] = '#';
	for (int i = 0; i < 6; i++) {
		char c = in[i];
		if (c >= 'A' && c <= 'F')
			c = (char)(c - 'A' + 'a');
		out[i + 1] = c;
	}
	out[7] = 0;
	return true;
}

bool pconfig_apply_kv(struct pconfig *c, const char *key, const char *value) {
	if (!c || !key || !value)
		return false;
	if (strcmp(key, "modifier") == 0) {
		if (one_of(value, "auto", "super", "alt"))
			copy_str(c->modifier, sizeof(c->modifier), value);
		else {
			LOG_WARN("config: invalid modifier '%s' (auto|super|alt)", value);
			return false;
		}
	} else if (strcmp(key, "terminal") == 0) {
		if (*value)
			copy_str(c->terminal, sizeof(c->terminal), value);
	} else if (strcmp(key, "default_browser") == 0 ||
	           strcmp(key, "default_file_manager") == 0 ||
	           strcmp(key, "default_editor") == 0) {
		char *dst = strcmp(key, "default_browser") == 0 ? c->default_browser :
		            strcmp(key, "default_file_manager") == 0 ? c->default_file_manager :
		            c->default_editor;
		if (!single_line_command(value, dst, 256)) {
			LOG_WARN("config: invalid %s (single-line command under 256 chars)", key);
			return false;
		}
	} else if (strcmp(key, "bar_height") == 0) {
		c->bar_height = parse_int(value, c->bar_height, 16, 96);
	} else if (strcmp(key, "bar_position") == 0) {
		if (strcmp(value, "bottom") == 0 || strcmp(value, "top") == 0 ||
		    strcmp(value, "left") == 0 || strcmp(value, "right") == 0)
			copy_str(c->bar_position, sizeof(c->bar_position), value);
		else {
			LOG_WARN("config: invalid bar_position '%s' (bottom|top|left|right)", value);
			return false;
		}
	} else if (strcmp(key, "bar_floating") == 0) {
		c->bar_floating = parse_bool(value, c->bar_floating);
	} else if (strcmp(key, "bar_blur") == 0) {
		c->bar_blur = parse_bool(value, c->bar_blur);
		c->shell_blur = c->bar_blur; /* legacy alias: shell_* is the live key */
	} else if (strcmp(key, "bar_autohide") == 0) {
		bool v = parse_bool(value, c->bar_autohide);
		c->bar_autohide = v;
		copy_str(c->bar_visibility, sizeof(c->bar_visibility), v ? "autohide" : "always");
	} else if (strcmp(key, "bar_visibility") == 0) {
		if (one_of(value, "always", "visible", "on")) copy_str(c->bar_visibility, sizeof(c->bar_visibility), "always");
		else if (one_of(value, "autohide", "auto-hide", NULL) || one_of(value, "auto_hide", NULL, NULL)) copy_str(c->bar_visibility, sizeof(c->bar_visibility), "autohide");
		else if (one_of(value, "dodge", "dodge-windows", NULL) || one_of(value, "dodge_windows", NULL, NULL)) copy_str(c->bar_visibility, sizeof(c->bar_visibility), "dodge");
		else if (one_of(value, "below", "windows-below", NULL) || one_of(value, "windows_below", "under", NULL)) copy_str(c->bar_visibility, sizeof(c->bar_visibility), "below");
		else { LOG_WARN("config: invalid bar_visibility '%s' (always|autohide|dodge|below)", value); return false; }
		c->bar_autohide = strcmp(c->bar_visibility, "autohide") == 0;
	} else if (strcmp(key, "bar_hide_delay_ms") == 0) {
		c->bar_hide_delay_ms = parse_int(value, c->bar_hide_delay_ms, 0, 5000);
	} else if (strcmp(key, "window_solid_fullscreen") == 0) {
		c->window_solid_fullscreen = parse_bool(value, c->window_solid_fullscreen);
	} else if (strcmp(key, "bar_labels") == 0) {
		c->bar_labels = parse_bool(value, c->bar_labels);
	} else if (strcmp(key, "bar_grouping") == 0) {
		c->bar_grouping = parse_bool(value, c->bar_grouping);
	} else if (strcmp(key, "bar_per_screen") == 0) {
		c->bar_per_screen = parse_bool(value, c->bar_per_screen);
	} else if (strcmp(key, "bar_length") == 0) {
		c->bar_length = parse_int(value, c->bar_length, 0, 4000);
	} else if (strcmp(key, "bar_length_mode") == 0) {
		if (one_of(value, "fill", "available", NULL)) copy_str(c->bar_length_mode, sizeof(c->bar_length_mode), "fill");
		else if (one_of(value, "fit", "fit-content", "content")) copy_str(c->bar_length_mode, sizeof(c->bar_length_mode), "fit");
		else if (one_of(value, "custom", NULL, NULL)) copy_str(c->bar_length_mode, sizeof(c->bar_length_mode), "custom");
		else { LOG_WARN("config: invalid bar_length_mode '%s' (fill|fit|custom)", value); return false; }
	} else if (strcmp(key, "bar_background") == 0) {
		if (one_of(value, "default", "adaptive", NULL)) copy_str(c->bar_background, sizeof(c->bar_background), "default");
		else if (one_of(value, "opaque", NULL, NULL)) copy_str(c->bar_background, sizeof(c->bar_background), "opaque");
		else if (one_of(value, "translucent", "transparent", NULL)) copy_str(c->bar_background, sizeof(c->bar_background), "translucent");
		else { LOG_WARN("config: invalid bar_background '%s' (default|opaque|translucent)", value); return false; }
		copy_str(c->shell_background, sizeof(c->shell_background), c->bar_background);
	} else if (strcmp(key, "bar_extra_edges") == 0) {
		/* Validate comma list of bottom|top|left|right, de-duped, <=3. */
		char cleaned[24]; cleaned[0] = 0; const char *edges[4] = { "bottom", "top", "left", "right" };
		if (value[0] && strcasecmp(value, "none") && strcasecmp(value, "off")) { const char *q = value; while (*q) { const char *comma = strchr(q, ','); size_t len = comma ? (size_t)(comma - q) : strlen(q); while (len && (q[0] == ' ' || q[0] == '	')) { q++; len--; } while (len && (q[len-1] == ' ' || q[len-1] == '	')) len--; if (len) { int ok = 0; for (int e = 0; e < 4; e++) if (strlen(edges[e]) == len && strncasecmp(q, edges[e], len) == 0) ok = 1; if (!ok) { LOG_WARN("config: invalid bar_extra_edges '%s'", value); return false; } char tmp[8]; if (len >= sizeof(tmp)) { LOG_WARN("config: invalid bar_extra_edges '%s'", value); return false; } memcpy(tmp, q, len); tmp[len] = 0; for (int e = 0; e < 4; e++) { char low[8]; size_t li = 0; for (; tmp[li] && li + 1 < sizeof(low); li++) low[li] = (char)tolower((unsigned char)tmp[li]); low[li] = 0; if (strcmp(low, edges[e]) == 0) { if (!strstr(cleaned, edges[e])) { if (cleaned[0]) strncat(cleaned, ",", sizeof(cleaned) - strlen(cleaned) - 1); strncat(cleaned, edges[e], sizeof(cleaned) - strlen(cleaned) - 1); } break; } } } if (!comma) break; q = comma + 1; } }
		copy_str(c->bar_extra_edges, sizeof(c->bar_extra_edges), cleaned);
	} else if (strcmp(key, "bar_margin") == 0) {
		c->bar_margin = parse_int(value, c->bar_margin, 0, 64);
	} else if (strcmp(key, "bar_radius") == 0) {
		c->bar_radius = parse_int(value, c->bar_radius, 0, 64);
	} else if (strcmp(key, "bar_opacity") == 0) {
		c->bar_opacity = parse_int(value, c->bar_opacity, 0, 100);
		c->shell_opacity = c->bar_opacity;
	} else if (strcmp(key, "bar_icon_size") == 0) {
		c->bar_icon_size = parse_int(value, c->bar_icon_size, 0, 96);
	} else if (strcmp(key, "bar_spacing") == 0) {
		c->bar_spacing = parse_int(value, c->bar_spacing, 0, 32);
	} else if (strcmp(key, "bar_arrangement") == 0) {
		bool ok = *value && strlen(value) < sizeof(c->bar_arrangement);
		for (const char *p = value; ok && *p; p++) {
			unsigned char ch = (unsigned char)*p;
			ok = isalnum(ch) || ch == ',' || ch == ';' || ch == ':' || ch == '_' || ch == '-';
		}
		if (ok)
			copy_str(c->bar_arrangement, sizeof(c->bar_arrangement), value);
		else {
			LOG_WARN("config: invalid bar_arrangement (single line under %zu chars)",
				sizeof(c->bar_arrangement));
			return false;
		}
	} else if (strcmp(key, "bar_show_start") == 0) {
		c->bar_show_start = parse_bool(value, c->bar_show_start);
	} else if (strcmp(key, "bar_show_showdesk") == 0) {
		c->bar_show_showdesk = parse_bool(value, c->bar_show_showdesk);
	} else if (strcmp(key, "bar_show_apps") == 0) {
		c->bar_show_apps = parse_bool(value, c->bar_show_apps);
	} else if (strcmp(key, "bar_show_clock") == 0) {
		c->bar_show_clock = parse_bool(value, c->bar_show_clock);
	} else if (strcmp(key, "bar_show_tray_volume") == 0) {
		c->bar_show_tray_volume = parse_bool(value, c->bar_show_tray_volume);
	} else if (strcmp(key, "bar_show_tray_network") == 0) {
		c->bar_show_tray_network = parse_bool(value, c->bar_show_tray_network);
	} else if (strcmp(key, "bar_show_tray_battery") == 0) {
		c->bar_show_tray_battery = parse_bool(value, c->bar_show_tray_battery);
	} else if (strcmp(key, "bar_show_notifications") == 0) {
		c->bar_show_notifications = parse_bool(value, c->bar_show_notifications);
	} else if (strcmp(key, "bar_show_mesh") == 0) {
		c->bar_show_mesh = parse_bool(value, c->bar_show_mesh);
	} else if (strcmp(key, "bar_alignment") == 0) {
		if (one_of(value, "center", "left", "right"))
			copy_str(c->bar_alignment, sizeof(c->bar_alignment), value);
		else {
			LOG_WARN("config: invalid bar_alignment '%s' (center|left|right)", value);
			return false;
		}
	} else if (strcmp(key, "taskbar_style") == 0) {
		/* Canonical values are modern|classic; friendly aliases are accepted. */
		if (one_of(value, "modern", "float", "glass"))
			copy_str(c->taskbar_style, sizeof(c->taskbar_style), "modern");
		else if (one_of(value, "classic", "top", "square"))
			copy_str(c->taskbar_style, sizeof(c->taskbar_style), "classic");
		else {
			LOG_WARN("config: invalid taskbar_style '%s' (modern|classic)", value);
			return false;
		}
	} else if (strcmp(key, "font") == 0) {
		if (*value)
			copy_str(c->font, sizeof(c->font), value);
	} else if (strcmp(key, "ui_scale") == 0) {
		c->ui_scale = parse_double(value, c->ui_scale, 0.75, 2.0);
	} else if (strcmp(key, "gaps") == 0) {
		c->gaps = parse_int(value, c->gaps, 0, 64);
	} else if (strcmp(key, "tiling") == 0) {
		c->tiling = parse_bool(value, c->tiling);
	} else if (strcmp(key, "theme") == 0) {
		if (strcasecmp(value, "system") == 0 || strcasecmp(value, "white") == 0 ||
		    strcasecmp(value, "black") == 0) {
			char low[16];
			snprintf(low, sizeof(low), "%s", value);
			for (char *p = low; *p; p++)
				*p = (char)tolower((unsigned char)*p);
			copy_str(c->theme, sizeof(c->theme), low);
		} else if (strcasecmp(value, "polestar") == 0) {
			/* Legacy default name: Polestar's dark look is the Black base. */
			copy_str(c->theme, sizeof(c->theme), "system");
		} else {
			LOG_WARN("config: invalid theme '%s' (system|white|black)", value);
			return false;
		}
	} else if (strcmp(key, "palette") == 0) {
		size_t n = strlen(value);
		bool ok = n > 0 && n < sizeof(c->palette);
		for (size_t i = 0; ok && i < n; i++) {
			unsigned char ch = (unsigned char)value[i];
			if (!(isalnum(ch) || ch == '-' || ch == '_'))
				ok = false;
		}
		if (ok) {
			char low[32];
			snprintf(low, sizeof(low), "%s", value);
			for (char *p = low; *p; p++)
				*p = (char)tolower((unsigned char)*p);
			copy_str(c->palette, sizeof(c->palette), low);
		} else {
			LOG_WARN("config: invalid palette '%s'", value);
			return false;
		}
	} else if (strcmp(key, "wallpaper") == 0) {
		copy_str(c->wallpaper, sizeof(c->wallpaper), value);
	} else if (strcmp(key, "wallpaper_fit") == 0) {
		if (pwall_fit_from_name(value) >= 0) {
			char low[16];
			snprintf(low, sizeof(low), "%s", value);
			for (char *p = low; *p; p++)
				*p = (char)tolower((unsigned char)*p);
			copy_str(c->wallpaper_fit, sizeof(c->wallpaper_fit), low);
		} else {
			LOG_WARN("config: invalid wallpaper_fit '%s' (cover|contain|stretch|center|tile)", value);
			return false;
		}
	} else if (strcmp(key, "pinned") == 0) {
		copy_str(c->pinned, sizeof(c->pinned), value);
	} else if (strcmp(key, "autostart") == 0) {
		copy_str(c->autostart, sizeof(c->autostart), value);
	} else if (strcmp(key, "keybinds") == 0) {
		copy_str(c->keybinds, sizeof(c->keybinds), value);
	} else if (strcmp(key, "output_scale") == 0) {
		c->output_scale = parse_double(value, c->output_scale, 0.5, 4.0);
	} else if (strcmp(key, "mouse_natural_scroll") == 0) {
		c->mouse_natural_scroll = parse_bool(value, c->mouse_natural_scroll);
	} else if (strcmp(key, "touchpad_natural_scroll") == 0) {
		c->touchpad_natural_scroll = parse_bool(value, c->touchpad_natural_scroll);
	} else if (strcmp(key, "pointer_speed") == 0) {
		c->pointer_speed = parse_double(value, c->pointer_speed, -1.0, 1.0);
	} else if (strcmp(key, "pointer_accel") == 0) {
		if (one_of(value, "adaptive", "flat", NULL)) {
			copy_str(c->pointer_accel, sizeof(c->pointer_accel),
				strcasecmp(value, "flat") == 0 ? "flat" : "adaptive");
		} else {
			LOG_WARN("config: invalid pointer_accel '%s' (adaptive|flat)", value);
			return false;
		}
	} else if (strcmp(key, "scroll_factor") == 0) {
		c->scroll_factor = parse_double(value, c->scroll_factor, 0.25, 2.0);
	} else if (strcmp(key, "touchpad_tap_to_click") == 0) {
		c->touchpad_tap_to_click = parse_bool(value, c->touchpad_tap_to_click);
	} else if (strcmp(key, "touchpad_tap_drag") == 0) {
		c->touchpad_tap_drag = parse_bool(value, c->touchpad_tap_drag);
	} else if (strcmp(key, "touchpad_dwt") == 0) {
		c->touchpad_dwt = parse_bool(value, c->touchpad_dwt);
	} else if (strcmp(key, "keyboard_layout") == 0) {
		char norm[sizeof(c->keyboard_layout)];
		if (*value && normalize_layouts(value, norm, sizeof(norm)))
			copy_str(c->keyboard_layout, sizeof(c->keyboard_layout), norm);
		else {
			LOG_WARN("config: invalid keyboard_layout '%s' (comma-separated layouts, max %d)",
				value, PCONFIG_MAX_LAYOUTS);
			return false;
		}
	} else if (strcmp(key, "keyboard_repeat_rate") == 0) {
		c->keyboard_repeat_rate = parse_int(value, c->keyboard_repeat_rate, 1, 100);
	} else if (strcmp(key, "keyboard_repeat_delay") == 0) {
		c->keyboard_repeat_delay = parse_int(value, c->keyboard_repeat_delay, 100, 5000);
	} else if (strcmp(key, "xwayland") == 0) {
		if (one_of(value, "auto", "off", NULL))
			copy_str(c->xwayland, sizeof(c->xwayland), value);
		else {
			LOG_WARN("config: invalid xwayland '%s' (auto|off)", value);
			return false;
		}
	} else if (strcmp(key, "lock_enabled") == 0) {
		c->lock_enabled = parse_bool(value, c->lock_enabled);
	} else if (strcmp(key, "lock_quote") == 0) {
		char clean[LOCK_QUOTE_MAX];
		sanitize_line_field(clean, sizeof(clean), value);
		char *tr = trim_inplace(clean);
		copy_str(c->lock_quote, sizeof(c->lock_quote), tr);
	} else if (strcmp(key, "lock_show_monitor") == 0) {
		c->lock_show_monitor = parse_bool(value, c->lock_show_monitor);
	} else if (strcmp(key, "lock_show_session") == 0) {
		c->lock_show_session = parse_bool(value, c->lock_show_session);
	} else if (strcmp(key, "lock_show_power") == 0) {
		c->lock_show_power = parse_bool(value, c->lock_show_power);
	} else if (strcmp(key, "lock_background") == 0) {
		copy_str(c->lock_background, sizeof(c->lock_background), value);
	} else if (strcmp(key, "lock_background_fit") == 0) {
		if (pwall_fit_from_name(value) >= 0) {
			char low[16];
			snprintf(low, sizeof(low), "%s", value);
			for (char *q = low; *q; q++)
				*q = (char)tolower((unsigned char)*q);
			copy_str(c->lock_background_fit,
				sizeof(c->lock_background_fit), low);
		} else {
			LOG_WARN("config: invalid lock_background_fit '%s' (cover|contain|stretch|center|tile)", value);
			return false;
		}
	} else if (strcmp(key, "lock_background_dim") == 0) {
		c->lock_background_dim = parse_int(value, c->lock_background_dim, 0, 90);
	} else if (strcmp(key, "lock_background_blur") == 0) {
		c->lock_background_blur = parse_bool(value, c->lock_background_blur);
	} else if (strcmp(key, "idle_timeout") == 0) {
		c->idle_timeout = parse_int(value, c->idle_timeout, 0, 86400);
	} else if (strcmp(key, "blank_timeout") == 0) {
		c->blank_timeout = parse_int(value, c->blank_timeout, 0, 86400);
	} else if (strcmp(key, "suspend_timeout") == 0) {
		c->suspend_timeout = parse_int(value, c->suspend_timeout, 0, 86400);
	} else if (strcmp(key, "lid_action") == 0) {
		if (one_of(value, "ignore", "suspend", "lock"))
			copy_str(c->lid_action, sizeof(c->lid_action), value);
		else {
			LOG_WARN("config: invalid lid_action '%s'", value);
			return false;
		}
	} else if (strcmp(key, "quicksettings_clipboard") == 0) {
		c->quicksettings_clipboard = parse_bool(value, c->quicksettings_clipboard);
	} else if (strcmp(key, "notifications_dnd") == 0) {
		c->notifications_dnd = parse_bool(value, c->notifications_dnd);
	} else if (strcmp(key, "notifications_timeout") == 0) {
		c->notifications_timeout = parse_int(value, c->notifications_timeout, 0, 60);
	} else if (strcmp(key, "notifications_position") == 0) {
		if (one_of(value, "top-right", "top-left", "bottom-right")) {
			copy_str(c->notifications_position, sizeof(c->notifications_position), value);
			for (char *p = c->notifications_position; *p; p++) *p = (char)tolower((unsigned char)*p);
		} else if (strcasecmp(value, "bottom-left") == 0) {
			copy_str(c->notifications_position, sizeof(c->notifications_position), "bottom-left");
		} else {
			LOG_WARN("config: invalid notifications_position '%s' (top-right|top-left|bottom-right|bottom-left)", value);
			return false;
		}
	} else if (strcmp(key, "notifications_style") == 0) {
		if (one_of(value, "card", "compact", NULL))
			copy_str(c->notifications_style, sizeof(c->notifications_style), strcasecmp(value, "compact") == 0 ? "compact" : "card");
		else {
			LOG_WARN("config: invalid notifications_style '%s' (card|compact)", value);
			return false;
		}
	} else if (strcmp(key, "notifications_urgency") == 0) {
		if (one_of(value, "all", "normal", "critical")) {
			copy_str(c->notifications_urgency, sizeof(c->notifications_urgency), value);
			for (char *p = c->notifications_urgency; *p; p++) *p = (char)tolower((unsigned char)*p);
		} else {
			LOG_WARN("config: invalid notifications_urgency '%s' (all|normal|critical)", value);
			return false;
		}
	} else if (strcmp(key, "notifications_opacity") == 0) {
		c->notifications_opacity = parse_int(value, c->notifications_opacity, 30, 100);
	} else if (strcmp(key, "notifications_width") == 0) {
		c->notifications_width = parse_int(value, c->notifications_width, 0, 560);
	} else if (strcmp(key, "notifications_radius") == 0) {
		c->notifications_radius = parse_int(value, c->notifications_radius, 0, 32);
	} else if (strcmp(key, "notifications_shadow") == 0) {
		c->notifications_shadow = parse_bool(value, c->notifications_shadow);
	} else if (strcmp(key, "osd") == 0) {
		c->osd = parse_bool(value, c->osd);
	} else if (strcmp(key, "osd_opacity") == 0) {
		c->osd_opacity = parse_int(value, c->osd_opacity, 30, 100);
	} else if (strcmp(key, "osd_radius") == 0) {
		c->osd_radius = parse_int(value, c->osd_radius, 0, 32);
	} else if (strcmp(key, "glass") == 0) {
		c->glass = parse_bool(value, c->glass);
	} else if (strcmp(key, "glass_strength") == 0) {
		c->glass_strength = parse_int(value, c->glass_strength, 0, 100);
	} else if (strcmp(key, "window_transparency") == 0) {
		c->window_transparency = parse_int(value, c->window_transparency, 0, 80);
	} else if (strcmp(key, "blur_passes") == 0) {
		c->blur_passes = parse_int(value, c->blur_passes, 1, 6);
	} else if (strcmp(key, "blur_radius") == 0) {
		c->blur_radius = parse_int(value, c->blur_radius, 1, 32);
	} else if (strcmp(key, "blur_mode") == 0) {
		if (strcasecmp(value, "live") == 0)
			copy_str(c->blur_mode, sizeof(c->blur_mode), "live");
		else if (strcasecmp(value, "cached") == 0)
			copy_str(c->blur_mode, sizeof(c->blur_mode), "cached");
		else if (strcasecmp(value, "hybrid") == 0)
			copy_str(c->blur_mode, sizeof(c->blur_mode), "hybrid");
		else {
			LOG_WARN("config: invalid blur_mode '%s' (live|cached|hybrid)", value);
			return false;
		}
	} else if (strcmp(key, "frame_log") == 0) {
		c->frame_log = parse_bool(value, c->frame_log);
	} else if (strcmp(key, "animations") == 0) {
		c->animations = parse_bool(value, c->animations);
	} else if (strcmp(key, "reduced_motion") == 0) {
		c->reduced_motion = parse_bool(value, c->reduced_motion);
	} else if (strcmp(key, "clock_seconds") == 0) {
		c->clock_seconds = parse_bool(value, c->clock_seconds);
	} else if (strcmp(key, "night_light") == 0) {
		if (one_of(value, "off", "on", "auto")) {
			const char *norm = strcasecmp(value, "on") == 0 ? "on" :
				(strcasecmp(value, "auto") == 0 ? "auto" : "off");
			copy_str(c->night_light, sizeof(c->night_light), norm);
		} else {
			LOG_WARN("config: invalid night_light '%s' (off|on|auto)", value);
			return false;
		}
	} else if (strcmp(key, "night_light_temp") == 0) {
		c->night_light_temp = parse_int(value, c->night_light_temp, 1500, 6500);
	} else if (strcmp(key, "night_light_from") == 0 || strcmp(key, "night_light_to") == 0) {
		int mins = 0;
		if (pconfig_parse_time(value, &mins)) {
			char norm[16];
			snprintf(norm, sizeof(norm), "%02d:%02d", mins / 60, mins % 60);
			if (strcmp(key, "night_light_from") == 0)
				copy_str(c->night_light_from, sizeof(c->night_light_from), norm);
			else
				copy_str(c->night_light_to, sizeof(c->night_light_to), norm);
		} else {
			LOG_WARN("config: invalid %s '%s' (HH:MM)", key, value);
			return false;
		}
	} else if (strcmp(key, "window_titlebar") == 0) {
		c->window_titlebar = parse_bool(value, c->window_titlebar);
	} else if (strcmp(key, "window_button_order") == 0) {
		unsigned seen = 0;
		bool ok = *value && strlen(value) < sizeof(c->window_button_order);
		const char *p = value;
		while (ok && *p) {
			const char *comma = strchr(p, ',');
			size_t n = comma ? (size_t)(comma - p) : strlen(p);
			int bit = -1;
			if (n == 3 && strncasecmp(p, "min", 3) == 0) bit = 1;
			else if (n == 3 && strncasecmp(p, "max", 3) == 0) bit = 2;
			else if (n == 5 && strncasecmp(p, "close", 5) == 0) bit = 4;
			if (bit < 0 || (seen & bit)) { ok = false; break; }
			seen |= bit;
			if (!comma) break;
			p = comma + 1;
			if (!*p) ok = false;
		}
		if (ok && seen)
			copy_str(c->window_button_order, sizeof(c->window_button_order), value);
		else {
			LOG_WARN("config: invalid window_button_order (comma list of min,max,close)");
			return false;
		}
	} else if (strcmp(key, "window_radius") == 0) {
		c->window_radius = parse_int(value, c->window_radius, 0, 32);
	} else if (strcmp(key, "window_shadows") == 0) {
		c->window_shadows = parse_bool(value, c->window_shadows);
	} else if (strcmp(key, "window_borders") == 0) {
		c->window_borders = parse_bool(value, c->window_borders);
	} else if (strcmp(key, "window_animation_ms") == 0) {
		c->window_animation_ms = parse_int(value, c->window_animation_ms, 0, 1000);
	} else if (strcmp(key, "focus_policy") == 0) {
		if (strcmp(value, "click") == 0 || strcmp(value, "follow") == 0)
			copy_str(c->focus_policy, sizeof(c->focus_policy), value);
		else {
			LOG_WARN("config: invalid focus_policy '%s' (click|follow)", value);
			return false;
		}
	} else if (strcmp(key, "focus_new_windows") == 0) {
		c->focus_new_windows = parse_bool(value, c->focus_new_windows);
	} else if (strcmp(key, "focus_popups") == 0) {
		c->focus_popups = parse_bool(value, c->focus_popups);
	} else if (strcmp(key, "focus_stealing") == 0) {
		if (strcmp(value, "off") == 0 || strcmp(value, "low") == 0 ||
				strcmp(value, "high") == 0)
			copy_str(c->focus_stealing, sizeof(c->focus_stealing), value);
		else {
			LOG_WARN("config: invalid focus_stealing '%s' (off|low|high)", value);
			return false;
		}
	} else if (strcmp(key, "focus_rise_delay_ms") == 0) {
		c->focus_rise_delay_ms = parse_int(value, c->focus_rise_delay_ms, 0, 2000);
	} else if (strcmp(key, "tiling_layout") == 0) {
		if (strcmp(value, "dwindle") == 0 || strcmp(value, "master-stack") == 0 ||
				strcmp(value, "columns") == 0 || strcmp(value, "grid") == 0)
			copy_str(c->tiling_layout, sizeof(c->tiling_layout), value);
		else {
			LOG_WARN("config: invalid tiling_layout '%s' (dwindle|master-stack|columns|grid)",
				value);
			return false;
		}
	} else if (strcmp(key, "tiling_master_size") == 0) {
		c->tiling_master_size = parse_int(value, c->tiling_master_size, 25, 75);
	} else if (strcmp(key, "new_window_placement") == 0) {
		if (strcmp(value, "smart") == 0 || strcmp(value, "center") == 0)
			copy_str(c->new_window_placement, sizeof(c->new_window_placement), value);
		else {
			LOG_WARN("config: invalid new_window_placement '%s' (smart|center)", value);
			return false;
		}
	} else if (strcmp(key, "icon_theme") == 0) {
		if (strlen(value) < sizeof(c->icon_theme) && strchr(value, '/') == NULL)
			copy_str(c->icon_theme, sizeof(c->icon_theme), value);
		else {
			LOG_WARN("config: invalid icon_theme (name under 64 chars)");
			return false;
		}
	} else if (strcmp(key, "app_icon") == 0) {
		if (!*value) {
			c->app_icon[0] = 0;
		} else if (!single_line_command(value, c->app_icon, sizeof(c->app_icon))) {
			LOG_WARN("config: invalid app_icon (single line under %zu chars)",
				sizeof(c->app_icon));
			return false;
		}
	} else if (strcmp(key, "cursor_theme") == 0) {
		if (strlen(value) < sizeof(c->cursor_theme) && strchr(value, '/') == NULL)
			copy_str(c->cursor_theme, sizeof(c->cursor_theme), value);
		else {
			LOG_WARN("config: invalid cursor_theme (name under 64 chars)");
			return false;
		}
	} else if (strcmp(key, "cursor_size") == 0) {
		c->cursor_size = parse_int(value, c->cursor_size, 16, 64);
	} else if (strcmp(key, "accent_color") == 0) {
		if (!*value) {
			c->accent_color[0] = 0;
		} else if (!normalize_hex_color(value, c->accent_color,
				sizeof(c->accent_color))) {
			LOG_WARN("config: invalid accent_color '%s' (use #rrggbb)", value);
			return false;
		}
	} else if (strcmp(key, "shell_theme") == 0) {
		if (strcasecmp(value, "white") == 0)
			copy_str(c->shell_theme, sizeof(c->shell_theme), "white");
		else if (strcasecmp(value, "black") == 0)
			copy_str(c->shell_theme, sizeof(c->shell_theme), "black");
		else if (strcasecmp(value, "wallpaper") == 0)
			copy_str(c->shell_theme, sizeof(c->shell_theme), "wallpaper");
		else {
			LOG_WARN("config: invalid shell_theme '%s' (white|black|wallpaper)", value);
			return false;
		}
	} else if (strcmp(key, "shell_palette") == 0) {
		size_t n = strlen(value);
		bool ok = n > 0 && n < sizeof(c->shell_palette);
		for (size_t i = 0; ok && i < n; i++) {
			unsigned char ch = (unsigned char)value[i];
			if (!(isalnum(ch) || ch == '-' || ch == '_'))
				ok = false;
		}
		if (ok) {
			char low[32];
			snprintf(low, sizeof(low), "%s", value);
			for (char *p = low; *p; p++)
				*p = (char)tolower((unsigned char)*p);
			copy_str(c->shell_palette, sizeof(c->shell_palette), low);
		} else {
			LOG_WARN("config: invalid shell_palette '%s'", value);
			return false;
		}
	} else if (strcmp(key, "shell_accent_color") == 0) {
		if (!*value) {
			c->shell_accent_color[0] = 0;
		} else if (!normalize_hex_color(value, c->shell_accent_color,
				sizeof(c->shell_accent_color))) {
			LOG_WARN("config: invalid shell_accent_color '%s' (use #rrggbb)", value);
			return false;
		}
	} else if (strcmp(key, "shell_glass") == 0) {
		c->shell_glass = parse_bool(value, c->shell_glass);
	} else if (strcmp(key, "shell_flow") == 0) {
		c->shell_flow = parse_bool(value, c->shell_flow);
	} else if (strcmp(key, "shell_blur") == 0) {
		c->shell_blur = parse_bool(value, c->shell_blur);
		c->bar_blur = c->shell_blur;
	} else if (strcmp(key, "shell_glass_strength") == 0) {
		c->shell_glass_strength = parse_int(value, c->shell_glass_strength, 0, 100);
	} else if (strcmp(key, "shell_opacity") == 0) {
		c->shell_opacity = parse_int(value, c->shell_opacity, 0, 100);
		c->bar_opacity = c->shell_opacity;
	} else if (strcmp(key, "shell_background") == 0) {
		if (one_of(value, "default", "adaptive", NULL)) copy_str(c->shell_background, sizeof(c->shell_background), "default");
		else if (one_of(value, "opaque", NULL, NULL)) copy_str(c->shell_background, sizeof(c->shell_background), "opaque");
		else if (one_of(value, "translucent", "transparent", NULL)) copy_str(c->shell_background, sizeof(c->shell_background), "translucent");
		else { LOG_WARN("config: invalid shell_background '%s' (default|opaque|translucent)", value); return false; }
		copy_str(c->bar_background, sizeof(c->bar_background), c->shell_background);
	} else if (strcmp(key, "menu_radius") == 0) {
		c->menu_radius = parse_int(value, c->menu_radius, 0, 24);
	} else if (strcmp(key, "menu_opacity") == 0) {
		c->menu_opacity = parse_int(value, c->menu_opacity, 30, 100);
	} else if (strcmp(key, "desktop_icons") == 0) {
		c->desktop_icons = parse_bool(value, c->desktop_icons);
	} else if (strcmp(key, "desktop_icon_size") == 0) {
		c->desktop_icon_size = parse_int(value, c->desktop_icon_size, 24, 128);
	} else if (strcmp(key, "desktop_auto_arrange") == 0) {
		c->desktop_auto_arrange = parse_bool(value, c->desktop_auto_arrange);
	} else if (strcmp(key, "settings_advanced") == 0) {
		c->settings_advanced = parse_bool(value, c->settings_advanced);
	} else if (strcmp(key, "alt_tab_previews") == 0) {
		c->alt_tab_previews = parse_bool(value, c->alt_tab_previews);
	} else if (strcmp(key, "snap_layout_picker") == 0) {
		c->snap_layout_picker = parse_bool(value, c->snap_layout_picker);
	} else if (strcmp(key, "workspace_overview") == 0) {
		c->workspace_overview = parse_bool(value, c->workspace_overview);
	} else if (strcmp(key, "workspace_switcher") == 0) {
		c->workspace_switcher = parse_bool(value, c->workspace_switcher);
	} else if (strcmp(key, "hot_corners") == 0) {
		c->hot_corners = parse_bool(value, c->hot_corners);
	} else if (strcmp(key, "touchpad_gestures") == 0) {
		c->touchpad_gestures = parse_bool(value, c->touchpad_gestures);
	} else if (strcmp(key, "session_restore") == 0) {
		c->session_restore = parse_bool(value, c->session_restore);
	} else if (strcmp(key, "launcher_calculator") == 0) {
		c->launcher_calculator = parse_bool(value, c->launcher_calculator);
	} else if (strcmp(key, "start_menu_style") == 0) {
		if (one_of(value, "auto", NULL, NULL))
			copy_str(c->start_menu_style, sizeof(c->start_menu_style), "auto");
		else if (one_of(value, "nova", NULL, NULL))
			copy_str(c->start_menu_style, sizeof(c->start_menu_style), "nova");
		else if (one_of(value, "orbit", NULL, NULL))
			copy_str(c->start_menu_style, sizeof(c->start_menu_style), "orbit");
		else {
			LOG_WARN("config: invalid start_menu_style '%s' (auto|nova|orbit)", value);
			return false;
		}
	} else if (strcmp(key, "window_rules") == 0) {
		if (*value && !single_line_command(value, c->window_rules, sizeof(c->window_rules))) {
			LOG_WARN("config: invalid window_rules (single line under %zu chars)",
				sizeof(c->window_rules));
			return false;
		}
		if (!*value)
			c->window_rules[0] = 0;
	} else {
		return false;
	}
	return true;
}

static const char *const shell_config_keys[8] = {
	"shell_theme", "shell_palette", "shell_accent_color", "shell_glass",
	"shell_blur", "shell_glass_strength", "shell_opacity", "shell_background",
};

/* Fills one missing shell_* key from the legacy window/taskbar look so an
 * existing configuration keeps its current appearance when shell style becomes
 * independent. A legacy `theme = system` is frozen to the resolved base. */
static void shell_migrate_key(struct pconfig *c, const char *key) {
	if (strcmp(key, "shell_theme") == 0) {
		const char *base = "black";
		if (strcasecmp(c->theme, "white") == 0)
			base = "white";
		else if (strcasecmp(c->theme, "black") == 0)
			base = "black";
		else
			base = ptheme_system_base();
		copy_str(c->shell_theme, sizeof(c->shell_theme), base);
	} else if (strcmp(key, "shell_palette") == 0) {
		copy_str(c->shell_palette, sizeof(c->shell_palette), c->palette);
	} else if (strcmp(key, "shell_accent_color") == 0) {
		copy_str(c->shell_accent_color, sizeof(c->shell_accent_color), c->accent_color);
	} else if (strcmp(key, "shell_glass") == 0) {
		c->shell_glass = c->glass;
	} else if (strcmp(key, "shell_blur") == 0) {
		c->shell_blur = c->bar_blur;
	} else if (strcmp(key, "shell_glass_strength") == 0) {
		c->shell_glass_strength = c->glass_strength;
	} else if (strcmp(key, "shell_opacity") == 0) {
		c->shell_opacity = c->bar_opacity;
	} else if (strcmp(key, "shell_background") == 0) {
		copy_str(c->shell_background, sizeof(c->shell_background), c->bar_background);
	}
}

bool pconfig_load(struct pconfig *c, const char *path) {
	pconfig_defaults(c);
	size_t len = 0;
	char *data = read_file(path, PCONFIG_MAX_FILE, &len);
	if (!data)
		return false;
	bool shell_seen[8] = { false };
	char *p = data;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		size_t linelen = strlen(p);
		if (linelen > 0 && p[linelen - 1] == '\r')
			p[linelen - 1] = 0;
		if (linelen <= PCONFIG_MAX_LINE) {
			char *line = trim_inplace(p);
			if (*line && *line != '#') {
				char *eq = strchr(line, '=');
				if (eq) {
					*eq = 0;
					char *key = trim_inplace(line);
					char *val = trim_inplace(eq + 1);
					if (*key) {
						if (pconfig_apply_kv(c, key, val)) {
							for (int i = 0; i < 8; i++)
								if (strcmp(key, shell_config_keys[i]) == 0)
									shell_seen[i] = true;
						} else {
							LOG_DEBUG("config: ignoring unknown key '%s'", key);
						}
					}
				}
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	/* Migrate a pre-shell-look config and persist the missing shell keys so the
	 * frozen look survives later legacy/system theme changes. All missing keys
	 * are written with one atomic rewrite (one fsync) to keep startup cheap. */
	const char *missing_keys[8];
	const char *missing_values[8];
	char formatted[8][64];
	int nmissing = 0;
	for (int i = 0; i < 8; i++) {
		if (shell_seen[i])
			continue;
		shell_migrate_key(c, shell_config_keys[i]);
		if (!path || !*path)
			continue;
		if (!pconfig_format_value(c, shell_config_keys[i], formatted[nmissing], sizeof(formatted[nmissing])))
			continue;
		missing_keys[nmissing] = shell_config_keys[i];
		missing_values[nmissing] = formatted[nmissing];
		nmissing++;
	}
	if (nmissing > 0)
		pconfig_write_keys(path, missing_keys, missing_values, nmissing);
	return true;
}

bool pconfig_format_value(const struct pconfig *c, const char *key, char *out, size_t cap) {
	if (!c || !key || !out || cap == 0)
		return false;
	if (strcmp(key, "modifier") == 0) copy_str(out, cap, c->modifier);
	else if (strcmp(key, "terminal") == 0) copy_str(out, cap, c->terminal);
	else if (strcmp(key, "default_browser") == 0) copy_str(out, cap, c->default_browser);
	else if (strcmp(key, "default_file_manager") == 0) copy_str(out, cap, c->default_file_manager);
	else if (strcmp(key, "default_editor") == 0) copy_str(out, cap, c->default_editor);
	else if (strcmp(key, "bar_height") == 0) snprintf(out, cap, "%d", c->bar_height);
	else if (strcmp(key, "bar_position") == 0) copy_str(out, cap, c->bar_position);
	else if (strcmp(key, "bar_alignment") == 0) copy_str(out, cap, c->bar_alignment);
	else if (strcmp(key, "taskbar_style") == 0) copy_str(out, cap, c->taskbar_style);
	else if (strcmp(key, "bar_floating") == 0) copy_str(out, cap, c->bar_floating ? "on" : "off");
	else if (strcmp(key, "bar_blur") == 0) copy_str(out, cap, c->bar_blur ? "on" : "off");
	else if (strcmp(key, "bar_autohide") == 0) copy_str(out, cap, c->bar_autohide ? "on" : "off");
	else if (strcmp(key, "bar_visibility") == 0) copy_str(out, cap, c->bar_visibility);
	else if (strcmp(key, "bar_hide_delay_ms") == 0) snprintf(out, cap, "%d", c->bar_hide_delay_ms);
	else if (strcmp(key, "window_solid_fullscreen") == 0) copy_str(out, cap, c->window_solid_fullscreen ? "on" : "off");
	else if (strcmp(key, "bar_labels") == 0) copy_str(out, cap, c->bar_labels ? "on" : "off");
	else if (strcmp(key, "bar_grouping") == 0) copy_str(out, cap, c->bar_grouping ? "on" : "off");
	else if (strcmp(key, "bar_per_screen") == 0) copy_str(out, cap, c->bar_per_screen ? "on" : "off");
	else if (strcmp(key, "bar_length_mode") == 0) copy_str(out, cap, c->bar_length_mode);
	else if (strcmp(key, "bar_background") == 0) copy_str(out, cap, c->bar_background);
	else if (strcmp(key, "bar_extra_edges") == 0) copy_str(out, cap, c->bar_extra_edges);
	else if (strcmp(key, "bar_length") == 0) snprintf(out, cap, "%d", c->bar_length);
	else if (strcmp(key, "bar_margin") == 0) snprintf(out, cap, "%d", c->bar_margin);
	else if (strcmp(key, "bar_radius") == 0) snprintf(out, cap, "%d", c->bar_radius);
	else if (strcmp(key, "bar_opacity") == 0) snprintf(out, cap, "%d", c->bar_opacity);
	else if (strcmp(key, "bar_icon_size") == 0) snprintf(out, cap, "%d", c->bar_icon_size);
	else if (strcmp(key, "bar_spacing") == 0) snprintf(out, cap, "%d", c->bar_spacing);
	else if (strcmp(key, "bar_arrangement") == 0) copy_str(out, cap, c->bar_arrangement);
	else if (strcmp(key, "bar_show_start") == 0) copy_str(out, cap, c->bar_show_start ? "on" : "off");
	else if (strcmp(key, "bar_show_showdesk") == 0) copy_str(out, cap, c->bar_show_showdesk ? "on" : "off");
	else if (strcmp(key, "bar_show_apps") == 0) copy_str(out, cap, c->bar_show_apps ? "on" : "off");
	else if (strcmp(key, "bar_show_clock") == 0) copy_str(out, cap, c->bar_show_clock ? "on" : "off");
	else if (strcmp(key, "bar_show_tray_volume") == 0) copy_str(out, cap, c->bar_show_tray_volume ? "on" : "off");
	else if (strcmp(key, "bar_show_tray_network") == 0) copy_str(out, cap, c->bar_show_tray_network ? "on" : "off");
	else if (strcmp(key, "bar_show_tray_battery") == 0) copy_str(out, cap, c->bar_show_tray_battery ? "on" : "off");
	else if (strcmp(key, "bar_show_notifications") == 0) copy_str(out, cap, c->bar_show_notifications ? "on" : "off");
	else if (strcmp(key, "bar_show_mesh") == 0) copy_str(out, cap, c->bar_show_mesh ? "on" : "off");
	else if (strcmp(key, "font") == 0) copy_str(out, cap, c->font);
	else if (strcmp(key, "ui_scale") == 0) snprintf(out, cap, "%.2f", c->ui_scale);
	else if (strcmp(key, "gaps") == 0) snprintf(out, cap, "%d", c->gaps);
	else if (strcmp(key, "tiling") == 0) copy_str(out, cap, c->tiling ? "on" : "off");
	else if (strcmp(key, "theme") == 0) copy_str(out, cap, c->theme);
	else if (strcmp(key, "palette") == 0) copy_str(out, cap, c->palette);
	else if (strcmp(key, "wallpaper") == 0) copy_str(out, cap, c->wallpaper);
	else if (strcmp(key, "wallpaper_fit") == 0) copy_str(out, cap, c->wallpaper_fit);
	else if (strcmp(key, "pinned") == 0) copy_str(out, cap, c->pinned);
	else if (strcmp(key, "autostart") == 0) copy_str(out, cap, c->autostart);
	else if (strcmp(key, "keybinds") == 0) copy_str(out, cap, c->keybinds);
	else if (strcmp(key, "output_scale") == 0) snprintf(out, cap, "%.2f", c->output_scale);
	else if (strcmp(key, "mouse_natural_scroll") == 0) copy_str(out, cap, c->mouse_natural_scroll ? "on" : "off");
	else if (strcmp(key, "touchpad_natural_scroll") == 0) copy_str(out, cap, c->touchpad_natural_scroll ? "on" : "off");
	else if (strcmp(key, "pointer_speed") == 0) snprintf(out, cap, "%.2f", c->pointer_speed);
	else if (strcmp(key, "pointer_accel") == 0) copy_str(out, cap, c->pointer_accel);
	else if (strcmp(key, "scroll_factor") == 0) snprintf(out, cap, "%.2f", c->scroll_factor);
	else if (strcmp(key, "touchpad_tap_to_click") == 0) copy_str(out, cap, c->touchpad_tap_to_click ? "on" : "off");
	else if (strcmp(key, "touchpad_tap_drag") == 0) copy_str(out, cap, c->touchpad_tap_drag ? "on" : "off");
	else if (strcmp(key, "touchpad_dwt") == 0) copy_str(out, cap, c->touchpad_dwt ? "on" : "off");
	else if (strcmp(key, "keyboard_layout") == 0) copy_str(out, cap, c->keyboard_layout);
	else if (strcmp(key, "keyboard_repeat_rate") == 0) snprintf(out, cap, "%d", c->keyboard_repeat_rate);
	else if (strcmp(key, "keyboard_repeat_delay") == 0) snprintf(out, cap, "%d", c->keyboard_repeat_delay);
	else if (strcmp(key, "xwayland") == 0) copy_str(out, cap, c->xwayland);
	else if (strcmp(key, "lock_enabled") == 0) copy_str(out, cap, c->lock_enabled ? "on" : "off");
	else if (strcmp(key, "lock_quote") == 0) copy_str(out, cap, c->lock_quote);
	else if (strcmp(key, "lock_show_monitor") == 0) copy_str(out, cap, c->lock_show_monitor ? "on" : "off");
	else if (strcmp(key, "lock_show_session") == 0) copy_str(out, cap, c->lock_show_session ? "on" : "off");
	else if (strcmp(key, "lock_show_power") == 0) copy_str(out, cap, c->lock_show_power ? "on" : "off");
	else if (strcmp(key, "lock_background") == 0) copy_str(out, cap, c->lock_background);
	else if (strcmp(key, "lock_background_fit") == 0) copy_str(out, cap, c->lock_background_fit);
	else if (strcmp(key, "lock_background_dim") == 0) snprintf(out, cap, "%d", c->lock_background_dim);
	else if (strcmp(key, "lock_background_blur") == 0) copy_str(out, cap, c->lock_background_blur ? "on" : "off");
	else if (strcmp(key, "idle_timeout") == 0) snprintf(out, cap, "%d", c->idle_timeout);
	else if (strcmp(key, "blank_timeout") == 0) snprintf(out, cap, "%d", c->blank_timeout);
	else if (strcmp(key, "suspend_timeout") == 0) snprintf(out, cap, "%d", c->suspend_timeout);
	else if (strcmp(key, "lid_action") == 0) copy_str(out, cap, c->lid_action);
	else if (strcmp(key, "quicksettings_clipboard") == 0) copy_str(out, cap, c->quicksettings_clipboard ? "on" : "off");
	else if (strcmp(key, "notifications_dnd") == 0) copy_str(out, cap, c->notifications_dnd ? "on" : "off");
	else if (strcmp(key, "notifications_timeout") == 0) snprintf(out, cap, "%d", c->notifications_timeout);
	else if (strcmp(key, "notifications_position") == 0) copy_str(out, cap, c->notifications_position);
	else if (strcmp(key, "notifications_style") == 0) copy_str(out, cap, c->notifications_style);
	else if (strcmp(key, "notifications_urgency") == 0) copy_str(out, cap, c->notifications_urgency);
	else if (strcmp(key, "notifications_opacity") == 0) snprintf(out, cap, "%d", c->notifications_opacity);
	else if (strcmp(key, "notifications_width") == 0) snprintf(out, cap, "%d", c->notifications_width);
	else if (strcmp(key, "notifications_radius") == 0) snprintf(out, cap, "%d", c->notifications_radius);
	else if (strcmp(key, "notifications_shadow") == 0) copy_str(out, cap, c->notifications_shadow ? "on" : "off");
	else if (strcmp(key, "osd") == 0) copy_str(out, cap, c->osd ? "on" : "off");
	else if (strcmp(key, "osd_opacity") == 0) snprintf(out, cap, "%d", c->osd_opacity);
	else if (strcmp(key, "osd_radius") == 0) snprintf(out, cap, "%d", c->osd_radius);
	else if (strcmp(key, "glass") == 0) copy_str(out, cap, c->glass ? "on" : "off");
	else if (strcmp(key, "glass_strength") == 0) snprintf(out, cap, "%d", c->glass_strength);
	else if (strcmp(key, "window_transparency") == 0) snprintf(out, cap, "%d", c->window_transparency);
	else if (strcmp(key, "blur_passes") == 0) snprintf(out, cap, "%d", c->blur_passes);
	else if (strcmp(key, "blur_radius") == 0) snprintf(out, cap, "%d", c->blur_radius);
	else if (strcmp(key, "blur_mode") == 0) copy_str(out, cap, c->blur_mode);
	else if (strcmp(key, "frame_log") == 0) copy_str(out, cap, c->frame_log ? "on" : "off");
	else if (strcmp(key, "animations") == 0) copy_str(out, cap, c->animations ? "on" : "off");
	else if (strcmp(key, "reduced_motion") == 0) copy_str(out, cap, c->reduced_motion ? "on" : "off");
	else if (strcmp(key, "clock_seconds") == 0) copy_str(out, cap, c->clock_seconds ? "on" : "off");
	else if (strcmp(key, "night_light") == 0) copy_str(out, cap, c->night_light);
	else if (strcmp(key, "night_light_temp") == 0) snprintf(out, cap, "%d", c->night_light_temp);
	else if (strcmp(key, "night_light_from") == 0) copy_str(out, cap, c->night_light_from);
	else if (strcmp(key, "night_light_to") == 0) copy_str(out, cap, c->night_light_to);
	else if (strcmp(key, "window_titlebar") == 0) copy_str(out, cap, c->window_titlebar ? "on" : "off");
	else if (strcmp(key, "window_button_order") == 0) copy_str(out, cap, c->window_button_order);
	else if (strcmp(key, "window_radius") == 0) snprintf(out, cap, "%d", c->window_radius);
	else if (strcmp(key, "window_shadows") == 0) copy_str(out, cap, c->window_shadows ? "on" : "off");
	else if (strcmp(key, "window_borders") == 0) copy_str(out, cap, c->window_borders ? "on" : "off");
	else if (strcmp(key, "window_animation_ms") == 0) snprintf(out, cap, "%d", c->window_animation_ms);
	else if (strcmp(key, "focus_policy") == 0) copy_str(out, cap, c->focus_policy);
	else if (strcmp(key, "focus_new_windows") == 0) copy_str(out, cap, c->focus_new_windows ? "on" : "off");
	else if (strcmp(key, "focus_popups") == 0) copy_str(out, cap, c->focus_popups ? "on" : "off");
	else if (strcmp(key, "focus_stealing") == 0) copy_str(out, cap, c->focus_stealing);
	else if (strcmp(key, "focus_rise_delay_ms") == 0) snprintf(out, cap, "%d", c->focus_rise_delay_ms);
	else if (strcmp(key, "tiling_layout") == 0) copy_str(out, cap, c->tiling_layout);
	else if (strcmp(key, "tiling_master_size") == 0) snprintf(out, cap, "%d", c->tiling_master_size);
	else if (strcmp(key, "new_window_placement") == 0) copy_str(out, cap, c->new_window_placement);
	else if (strcmp(key, "icon_theme") == 0) copy_str(out, cap, c->icon_theme);
	else if (strcmp(key, "app_icon") == 0) copy_str(out, cap, c->app_icon);
	else if (strcmp(key, "cursor_theme") == 0) copy_str(out, cap, c->cursor_theme);
	else if (strcmp(key, "cursor_size") == 0) snprintf(out, cap, "%d", c->cursor_size);
	else if (strcmp(key, "accent_color") == 0) copy_str(out, cap, c->accent_color);
	else if (strcmp(key, "shell_theme") == 0) copy_str(out, cap, c->shell_theme);
	else if (strcmp(key, "shell_palette") == 0) copy_str(out, cap, c->shell_palette);
	else if (strcmp(key, "shell_accent_color") == 0) copy_str(out, cap, c->shell_accent_color);
	else if (strcmp(key, "shell_glass") == 0) copy_str(out, cap, c->shell_glass ? "on" : "off");
	else if (strcmp(key, "shell_blur") == 0) copy_str(out, cap, c->shell_blur ? "on" : "off");
	else if (strcmp(key, "shell_glass_strength") == 0) snprintf(out, cap, "%d", c->shell_glass_strength);
	else if (strcmp(key, "shell_opacity") == 0) snprintf(out, cap, "%d", c->shell_opacity);
	else if (strcmp(key, "shell_background") == 0) copy_str(out, cap, c->shell_background);
	else if (strcmp(key, "shell_flow") == 0) copy_str(out, cap, c->shell_flow ? "on" : "off");
	else if (strcmp(key, "menu_radius") == 0) snprintf(out, cap, "%d", c->menu_radius);
	else if (strcmp(key, "menu_opacity") == 0) snprintf(out, cap, "%d", c->menu_opacity);
	else if (strcmp(key, "desktop_icons") == 0) copy_str(out, cap, c->desktop_icons ? "on" : "off");
	else if (strcmp(key, "desktop_icon_size") == 0) snprintf(out, cap, "%d", c->desktop_icon_size);
	else if (strcmp(key, "desktop_auto_arrange") == 0) copy_str(out, cap, c->desktop_auto_arrange ? "on" : "off");
	else if (strcmp(key, "settings_advanced") == 0) copy_str(out, cap, c->settings_advanced ? "on" : "off");
	else if (strcmp(key, "alt_tab_previews") == 0) copy_str(out, cap, c->alt_tab_previews ? "on" : "off");
	else if (strcmp(key, "snap_layout_picker") == 0) copy_str(out, cap, c->snap_layout_picker ? "on" : "off");
	else if (strcmp(key, "workspace_overview") == 0) copy_str(out, cap, c->workspace_overview ? "on" : "off");
	else if (strcmp(key, "workspace_switcher") == 0) copy_str(out, cap, c->workspace_switcher ? "on" : "off");
	else if (strcmp(key, "hot_corners") == 0) copy_str(out, cap, c->hot_corners ? "on" : "off");
	else if (strcmp(key, "touchpad_gestures") == 0) copy_str(out, cap, c->touchpad_gestures ? "on" : "off");
	else if (strcmp(key, "session_restore") == 0) copy_str(out, cap, c->session_restore ? "on" : "off");
	else if (strcmp(key, "launcher_calculator") == 0) copy_str(out, cap, c->launcher_calculator ? "on" : "off");
	else if (strcmp(key, "start_menu_style") == 0) copy_str(out, cap, c->start_menu_style);
	else if (strcmp(key, "window_rules") == 0) copy_str(out, cap, c->window_rules);
	else return false;
	return true;
}

bool pconfig_write_keys(const char *path, const char *const *keys,
	const char *const *values, int count) {
	if (!path || !keys || !values || count <= 0 || count > 32)
		return false;
	for (int i = 0; i < count; i++) {
		const char *key = keys[i];
		const char *value = values[i];
		if (!key || !value || !*key)
			return false;
		if (strchr(key, '=') || strchr(key, '\n') || strchr(value, '\n'))
			return false;
	}
	bool replaced[32] = { false };
	size_t len = 0;
	char *old = read_file(path, PCONFIG_MAX_FILE, &len);
	struct strbuf sb;
	strbuf_init(&sb);
	if (old) {
		char *p = old;
		while (*p) {
			char *nl = strchr(p, '\n');
			size_t l = nl ? (size_t)(nl - p) : strlen(p);
			char *line = xstrndup(p, l);
			char *trimmed = line;
			while (*trimmed == ' ' || *trimmed == '\t')
				trimmed++;
			int match = -1;
			if (*trimmed && *trimmed != '#') {
				char *eq = strchr(trimmed, '=');
				if (eq) {
					*eq = 0;
					char *k = trim_inplace(trimmed);
					for (int i = 0; i < count; i++)
						if (strcmp(k, keys[i]) == 0) {
							match = i;
							break;
						}
				}
			}
			if (match >= 0) {
				if (!replaced[match]) {
					strbuf_appendf(&sb, "%s = %s\n", keys[match], values[match]);
					replaced[match] = true;
				}
			} else {
				strbuf_append_n(&sb, p, l);
				strbuf_append_ch(&sb, '\n');
			}
			free(line);
			if (!nl)
				break;
			p = nl + 1;
		}
		free(old);
	}
	for (int i = 0; i < count; i++)
		if (!replaced[i])
			strbuf_appendf(&sb, "%s = %s\n", keys[i], values[i]);
	bool ok = write_file_atomic(path, sb.data ? sb.data : "", sb.len);
	strbuf_free(&sb);
	return ok;
}

bool pconfig_write_key(const char *path, const char *key, const char *value) {
	const char *keys[1] = { key };
	const char *values[1] = { value };
	return pconfig_write_keys(path, keys, values, 1);
}

void pconfig_parse_font(const char *spec, char *family, size_t family_cap, double *size_out) {
	if (size_out)
		*size_out = 10.0;
	if (!family || family_cap == 0)
		return;
	family[0] = 0;
	if (!spec || !*spec) {
		copy_str(family, family_cap, "Sans");
		return;
	}
	char *copy = xstrdup(spec);
	char *t = trim_inplace(copy);
	char *last_space = strrchr(t, ' ');
	bool have_size = false;
	if (last_space && last_space[1]) {
		char *end = NULL;
		double v = strtod(last_space + 1, &end);
		if (end && *end == 0 && v >= 4.0 && v <= 72.0) {
			have_size = true;
			if (size_out)
				*size_out = v;
			*last_space = 0;
		}
	}
	t = trim_inplace(t);
	if (!*t) {
		copy_str(t, strlen(t), "Sans");
		t = "Sans";
	}
	copy_str(family, family_cap, *t ? t : "Sans");
	(void)have_size;
	free(copy);
}

static bool rule_parse_int(const char *s, int min, int max, int *out) {
	if (!s || !*s || !out)
		return false;
	char *end = NULL;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (errno || !end || *end != 0)
		return false;
	if (v < min)
		v = min;
	if (v > max)
		v = max;
	*out = (int)v;
	return true;
}

bool pconfig_glob_match(const char *pattern, const char *text) {
	if (!pattern || !*pattern)
		return true;
	if (!text)
		text = "";
	const char *p = pattern, *s = text;
	const char *star = NULL, *backtrack = NULL;
	while (*s) {
		if (*p == '*') {
			star = p++;
			backtrack = s;
		} else if (*p == '?' ||
				tolower((unsigned char)*p) == tolower((unsigned char)*s)) {
			p++;
			s++;
		} else if (star) {
			p = star + 1;
			s = ++backtrack;
		} else {
			return false;
		}
	}
	while (*p == '*')
		p++;
	return *p == 0;
}

bool pconfig_window_rule_matches(const struct pwindow_rule *r, const char *app_id,
		const char *title, const char *role) {
	if (!r || !r->has_match)
		return false;
	if (r->app_id[0] && !pconfig_glob_match(r->app_id, app_id ? app_id : ""))
		return false;
	if (r->title[0] && !pconfig_glob_match(r->title, title ? title : ""))
		return false;
	if (r->role[0] && !pconfig_glob_match(r->role, role ? role : ""))
		return false;
	return true;
}

int pconfig_parse_window_rules(const char *spec, struct pwindow_rule *out, int max) {
	if (!spec || !*spec || !out || max <= 0)
		return 0;
	char *copy = xstrdup(spec);
	int count = 0;
	bool warned_full = false;
	char *rsave = NULL;
	for (char *rtext = strtok_r(copy, ";", &rsave); rtext;
			rtext = strtok_r(NULL, ";", &rsave)) {
		rtext = trim_inplace(rtext);
		if (!*rtext)
			continue;
		struct pwindow_rule r;
		memset(&r, 0, sizeof(r));
		r.floating = -1;
		r.maximize = -1;
		r.focus = -1;
		r.opacity = -1;
		r.transparency = -1;
		r.blur = -1;
		r.workspace = -1;
		bool ok = true;
		char *csave = NULL;
		for (char *cl = strtok_r(rtext, ",", &csave); cl && ok;
				cl = strtok_r(NULL, ",", &csave)) {
			cl = trim_inplace(cl);
			if (!*cl)
				continue;
			char *eq = strchr(cl, '=');
			char *val = NULL;
			if (eq) {
				*eq = 0;
				val = trim_inplace(eq + 1);
			}
			char *key = trim_inplace(cl);
			int v = 0;
			if (strcasecmp(key, "app_id") == 0) {
				if (!val || !*val || strlen(val) >= sizeof(r.app_id)) {
					LOG_WARN("config: window_rules: invalid app_id pattern");
					ok = false;
				} else {
					copy_str(r.app_id, sizeof(r.app_id), val);
				}
			} else if (strcasecmp(key, "title") == 0) {
				if (!val || !*val || strlen(val) >= sizeof(r.title)) {
					LOG_WARN("config: window_rules: invalid title pattern");
					ok = false;
				} else {
					copy_str(r.title, sizeof(r.title), val);
				}
			} else if (strcasecmp(key, "role") == 0) {
				if (!val || !*val || strlen(val) >= sizeof(r.role)) {
					LOG_WARN("config: window_rules: invalid role pattern");
					ok = false;
				} else {
					copy_str(r.role, sizeof(r.role), val);
				}
			} else if (strcasecmp(key, "float") == 0) {
				if (val && *val) {
					LOG_WARN("config: window_rules: float takes no value");
					ok = false;
				} else {
					r.floating = 1;
				}
			} else if (strcasecmp(key, "tile") == 0) {
				if (val && *val) {
					LOG_WARN("config: window_rules: tile takes no value");
					ok = false;
				} else {
					r.floating = 0;
				}
			} else if (strcasecmp(key, "maximize") == 0) {
				if (val && *val) {
					LOG_WARN("config: window_rules: maximize takes no value");
					ok = false;
				} else {
					r.maximize = 1;
				}
			} else if (strcasecmp(key, "no-titlebar") == 0) {
				if (val && *val) {
					LOG_WARN("config: window_rules: no-titlebar takes no value");
					ok = false;
				} else {
					r.hide_titlebar = true;
				}
			} else if (strcasecmp(key, "focus") == 0) {
				if (!val || !*val) {
					LOG_WARN("config: window_rules: focus needs on or off");
					ok = false;
				} else if (strcasecmp(val, "on") == 0 ||
						strcasecmp(val, "yes") == 0 || strcmp(val, "1") == 0 ||
						strcasecmp(val, "true") == 0) {
					r.focus = 1;
				} else if (strcasecmp(val, "off") == 0 ||
						strcasecmp(val, "no") == 0 || strcmp(val, "0") == 0 ||
						strcasecmp(val, "false") == 0) {
					r.focus = 0;
				} else {
					LOG_WARN("config: window_rules: focus needs on or off");
					ok = false;
				}
			} else if (strcasecmp(key, "opacity") == 0) {
				if (!rule_parse_int(val, 10, 100, &v)) {
					LOG_WARN("config: window_rules: opacity must be 10..100");
					ok = false;
				} else {
					r.opacity = v;
				}
			} else if (strcasecmp(key, "transparency") == 0) {
				if (!rule_parse_int(val, 0, 80, &v)) {
					LOG_WARN("config: window_rules: transparency must be 0..80");
					ok = false;
				} else {
					r.transparency = v;
				}
			} else if (strcasecmp(key, "blur") == 0) {
				if (!val || !*val) {
					LOG_WARN("config: window_rules: blur needs on or off");
					ok = false;
				} else if (strcasecmp(val, "on") == 0 ||
						strcasecmp(val, "yes") == 0 || strcmp(val, "1") == 0 ||
						strcasecmp(val, "true") == 0) {
					r.blur = 1;
				} else if (strcasecmp(val, "off") == 0 ||
						strcasecmp(val, "no") == 0 || strcmp(val, "0") == 0 ||
						strcasecmp(val, "false") == 0) {
					r.blur = 0;
				} else {
					LOG_WARN("config: window_rules: blur needs on or off");
					ok = false;
				}
			} else if (strcasecmp(key, "workspace") == 0) {
				if (!rule_parse_int(val, 1, 9, &v)) {
					LOG_WARN("config: window_rules: workspace must be 1..9");
					ok = false;
				} else {
					r.workspace = v;
				}
			} else if (strcasecmp(key, "x") == 0 || strcasecmp(key, "y") == 0 ||
					strcasecmp(key, "w") == 0 || strcasecmp(key, "h") == 0) {
				int min = strcasecmp(key, "w") == 0 ? 50 :
					(strcasecmp(key, "h") == 0 ? 40 : -100000);
				int vmax = (strcasecmp(key, "x") == 0 || strcasecmp(key, "y") == 0)
					? 100000 : 10000;
				if (!rule_parse_int(val, min, vmax, &v)) {
					LOG_WARN("config: window_rules: invalid %s value", key);
					ok = false;
				} else if (strcasecmp(key, "x") == 0) {
					r.x = v;
					r.has_x = true;
				} else if (strcasecmp(key, "y") == 0) {
					r.y = v;
					r.has_y = true;
				} else if (strcasecmp(key, "w") == 0) {
					r.w = v;
					r.has_w = true;
				} else {
					r.h = v;
					r.has_h = true;
				}
			} else {
				LOG_WARN("config: window_rules: unknown clause '%.60s'", key);
				ok = false;
			}
		}
		if (!ok)
			continue;
		if (!r.app_id[0] && !r.title[0] && !r.role[0]) {
			LOG_WARN("config: window_rules: rule ignored (needs app_id, title or role)");
			continue;
		}
		r.has_match = true;
		if (count >= max) {
			if (!warned_full) {
				LOG_WARN("config: window_rules: only the first %d rules are used", max);
				warned_full = true;
			}
			continue;
		}
		out[count++] = r;
	}
	free(copy);
	return count;
}

