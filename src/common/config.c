#include "config.h"
#include "util.h"
#include "log.h"
#include "wallpaper.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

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
	c->idle_timeout = 0;
	copy_str(c->lid_action, sizeof(c->lid_action), "ignore");
	c->notifications_dnd = false;
	c->notifications_timeout = 5;
	copy_str(c->notifications_position, sizeof(c->notifications_position), "top-right");
	copy_str(c->notifications_style, sizeof(c->notifications_style), "card");
	copy_str(c->notifications_urgency, sizeof(c->notifications_urgency), "all");
	c->glass = true;
	c->glass_strength = 50;
	c->window_transparency = 0;
	c->performance_mode = false;
	c->animations = true;
	copy_str(c->night_light, sizeof(c->night_light), "off");
	c->night_light_temp = 3500;
	copy_str(c->night_light_from, sizeof(c->night_light_from), "19:00");
	copy_str(c->night_light_to, sizeof(c->night_light_to), "07:00");
	c->window_rules[0] = 0;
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
		if (strcmp(value, "bottom") == 0 || strcmp(value, "top") == 0)
			copy_str(c->bar_position, sizeof(c->bar_position), value);
		else {
			LOG_WARN("config: invalid bar_position '%s' (bottom|top)", value);
			return false;
		}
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
	} else if (strcmp(key, "idle_timeout") == 0) {
		c->idle_timeout = parse_int(value, c->idle_timeout, 0, 86400);
	} else if (strcmp(key, "lid_action") == 0) {
		if (one_of(value, "ignore", "suspend", "lock"))
			copy_str(c->lid_action, sizeof(c->lid_action), value);
		else {
			LOG_WARN("config: invalid lid_action '%s'", value);
			return false;
		}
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
	} else if (strcmp(key, "glass") == 0) {
		c->glass = parse_bool(value, c->glass);
	} else if (strcmp(key, "glass_strength") == 0) {
		c->glass_strength = parse_int(value, c->glass_strength, 0, 100);
	} else if (strcmp(key, "window_transparency") == 0) {
		c->window_transparency = parse_int(value, c->window_transparency, 0, 80);
	} else if (strcmp(key, "performance_mode") == 0) {
		c->performance_mode = parse_bool(value, c->performance_mode);
	} else if (strcmp(key, "animations") == 0) {
		c->animations = parse_bool(value, c->animations);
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

bool pconfig_load(struct pconfig *c, const char *path) {
	pconfig_defaults(c);
	size_t len = 0;
	char *data = read_file(path, PCONFIG_MAX_FILE, &len);
	if (!data)
		return false;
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
					if (*key && !pconfig_apply_kv(c, key, val))
						LOG_DEBUG("config: ignoring unknown key '%s'", key);
				}
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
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
	else if (strcmp(key, "idle_timeout") == 0) snprintf(out, cap, "%d", c->idle_timeout);
	else if (strcmp(key, "lid_action") == 0) copy_str(out, cap, c->lid_action);
	else if (strcmp(key, "notifications_dnd") == 0) copy_str(out, cap, c->notifications_dnd ? "on" : "off");
	else if (strcmp(key, "notifications_timeout") == 0) snprintf(out, cap, "%d", c->notifications_timeout);
	else if (strcmp(key, "notifications_position") == 0) copy_str(out, cap, c->notifications_position);
	else if (strcmp(key, "notifications_style") == 0) copy_str(out, cap, c->notifications_style);
	else if (strcmp(key, "notifications_urgency") == 0) copy_str(out, cap, c->notifications_urgency);
	else if (strcmp(key, "glass") == 0) copy_str(out, cap, c->glass ? "on" : "off");
	else if (strcmp(key, "glass_strength") == 0) snprintf(out, cap, "%d", c->glass_strength);
	else if (strcmp(key, "window_transparency") == 0) snprintf(out, cap, "%d", c->window_transparency);
	else if (strcmp(key, "performance_mode") == 0) copy_str(out, cap, c->performance_mode ? "on" : "off");
	else if (strcmp(key, "animations") == 0) copy_str(out, cap, c->animations ? "on" : "off");
	else if (strcmp(key, "night_light") == 0) copy_str(out, cap, c->night_light);
	else if (strcmp(key, "night_light_temp") == 0) snprintf(out, cap, "%d", c->night_light_temp);
	else if (strcmp(key, "night_light_from") == 0) copy_str(out, cap, c->night_light_from);
	else if (strcmp(key, "night_light_to") == 0) copy_str(out, cap, c->night_light_to);
	else if (strcmp(key, "window_rules") == 0) copy_str(out, cap, c->window_rules);
	else return false;
	return true;
}

bool pconfig_glass_active(const struct pconfig *c) {
	return c && c->glass && !c->performance_mode;
}

bool pconfig_write_key(const char *path, const char *key, const char *value) {
	if (!path || !key || !value || !*key)
		return false;
	if (strchr(key, '=') || strchr(key, '\n') || strchr(value, '\n'))
		return false;
	size_t len = 0;
	char *old = read_file(path, PCONFIG_MAX_FILE, &len);
	struct strbuf sb;
	strbuf_init(&sb);
	bool replaced = false;
	if (old) {
		char *p = old;
		while (*p) {
			char *nl = strchr(p, '\n');
			size_t l = nl ? (size_t)(nl - p) : strlen(p);
			char *line = xstrndup(p, l);
			char *trimmed = line;
			while (*trimmed == ' ' || *trimmed == '\t')
				trimmed++;
			bool match = false;
			if (*trimmed && *trimmed != '#') {
				char *eq = strchr(trimmed, '=');
				if (eq) {
					*eq = 0;
					char *k = trim_inplace(trimmed);
					match = strcmp(k, key) == 0;
				}
			}
			if (match) {
				if (!replaced) {
					strbuf_appendf(&sb, "%s = %s\n", key, value);
					replaced = true;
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
	if (!replaced)
		strbuf_appendf(&sb, "%s = %s\n", key, value);
	bool ok = write_file_atomic(path, sb.data ? sb.data : "", sb.len);
	strbuf_free(&sb);
	return ok;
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
		r.opacity = -1;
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
			} else if (strcasecmp(key, "opacity") == 0) {
				if (!rule_parse_int(val, 10, 100, &v)) {
					LOG_WARN("config: window_rules: opacity must be 10..100");
					ok = false;
				} else {
					r.opacity = v;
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

