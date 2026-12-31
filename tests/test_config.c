#include "test.h"
#include "config.h"
#include "glass.h"
#include "theme.h"
#include "util.h"

#include <stdlib.h>
#include <unistd.h>

int main(void) {
	char tmpl[] = "/tmp/polaris-cfg-XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	if (!dir) return 1;
	char path[256];
	snprintf(path, sizeof(path), "%s/config", dir);

	struct pconfig c;
	pconfig_defaults(&c);
	CHECK(c.bar_height == 45);
	CHECK(c.ui_scale == 1.0);
	CHECK(c.gaps == 6);
	CHECK(c.tiling == true);
	CHECK_STR(c.theme, "system");
	CHECK_STR(c.palette, "default");
	CHECK_STR(c.terminal, "foot");

	/* Missing file keeps defaults. */
	CHECK(pconfig_load(&c, path) == false);
	CHECK(c.bar_height == 45);

	const char *cfg =
		"# comment\n"
		"\n"
		"bar_height = 40\n"
		"bar_position = top\n"
		"bar_alignment = left\n"
		"taskbar_style = classic\n"
		"  font =  JetBrains Mono 11  \n"
		"ui_scale = 5.0\n"
		"gaps = -4\n"
		"tiling = off\n"
		"theme = polestar\n"
		"palette = Cobalt\n"
		"pinned = foot.desktop, firefox.desktop\n"
		"unknown_key = whatever\n"
		"no_equals_line\n"
		"keyboard_layout = de\n"
		"mouse_natural_scroll = on\n";
	CHECK(write_file_atomic_str(path, cfg));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.bar_height == 40);
	CHECK_STR(c.bar_position, "top");
	CHECK_STR(c.bar_alignment, "left");
	CHECK_STR(c.taskbar_style, "classic");
	CHECK_STR(c.font, "JetBrains Mono 11");
	CHECK(c.ui_scale == 2.0);
	CHECK(c.gaps == 0);
	CHECK(c.tiling == false);
	CHECK_STR(c.theme, "system"); /* legacy "polestar" maps to system */
	CHECK_STR(c.palette, "cobalt"); /* palette tokens are lowercased */
	CHECK_STR(c.pinned, "foot.desktop, firefox.desktop");
	CHECK_STR(c.keyboard_layout, "de");
	CHECK(c.mouse_natural_scroll == true);
	CHECK(c.touchpad_tap_to_click == true);
	CHECK(c.pointer_speed == 0.0);
	CHECK_STR(c.pointer_accel, "adaptive");
	CHECK(c.scroll_factor == 1.0);
	CHECK(c.touchpad_tap_drag == true);
	CHECK(c.touchpad_dwt == true);
	CHECK(c.glass == true);
	CHECK(c.glass_strength == 50);
	CHECK(c.window_transparency == 0);
	CHECK(c.glass == true);

	/* Pointer/touchpad and personalization keys: defaults, clamping, formatting. */
	struct pconfig pc;
	pconfig_defaults(&pc);
	CHECK_STR(pc.start_menu_style, "nova");
	CHECK(pconfig_apply_kv(&pc, "pointer_speed", "0.35") == true);
	CHECK(pc.pointer_speed > 0.349 && pc.pointer_speed < 0.351);
	CHECK(pconfig_apply_kv(&pc, "pointer_speed", "9") == true);
	CHECK(pc.pointer_speed == 1.0);
	CHECK(pconfig_apply_kv(&pc, "pointer_speed", "-9") == true);
	CHECK(pc.pointer_speed == -1.0);
	CHECK(pconfig_apply_kv(&pc, "pointer_accel", "FLAT") == true);
	CHECK_STR(pc.pointer_accel, "flat");
	CHECK(pconfig_apply_kv(&pc, "pointer_accel", "adaptive") == true);
	CHECK_STR(pc.pointer_accel, "adaptive");
	CHECK(pconfig_apply_kv(&pc, "pointer_accel", "warp") == false);
	CHECK_STR(pc.pointer_accel, "adaptive");
	CHECK(pconfig_apply_kv(&pc, "scroll_factor", "0.75") == true);
	CHECK(pc.scroll_factor > 0.749 && pc.scroll_factor < 0.751);
	CHECK(pconfig_apply_kv(&pc, "scroll_factor", "0.01") == true);
	CHECK(pc.scroll_factor == 0.25);
	CHECK(pconfig_apply_kv(&pc, "scroll_factor", "9") == true);
	CHECK(pc.scroll_factor == 2.0);
	CHECK(pconfig_apply_kv(&pc, "touchpad_tap_drag", "off") == true);
	CHECK(pc.touchpad_tap_drag == false);
	CHECK(pconfig_apply_kv(&pc, "touchpad_dwt", "off") == true);
	CHECK(pc.touchpad_dwt == false);
	CHECK(pconfig_apply_kv(&pc, "glass_strength", "120") == true);
	CHECK(pc.glass_strength == 100);
	CHECK(pconfig_apply_kv(&pc, "glass_strength", "-5") == true);
	CHECK(pc.glass_strength == 0);
	CHECK(pconfig_apply_kv(&pc, "window_transparency", "95") == true);
	CHECK(pc.window_transparency == 80);
	CHECK(pconfig_apply_kv(&pc, "window_transparency", "-1") == true);
	CHECK(pc.window_transparency == 0);
	CHECK(pconfig_apply_kv(&pc, "window_transparency", "25") == true);
	CHECK(pc.window_transparency == 25);
	char npbuf[128];
	CHECK(pc.glass == true);
	CHECK(pconfig_apply_kv(&pc, "glass", "off") == true);
	CHECK(pc.glass == false);
	CHECK(pconfig_format_value(&pc, "glass", npbuf, sizeof(npbuf)) && strcmp(npbuf, "off") == 0);
	CHECK(pconfig_apply_kv(&pc, "glass", "on") == true);
	CHECK(pc.glass == true);
	CHECK(pconfig_format_value(&pc, "glass", npbuf, sizeof(npbuf)) && strcmp(npbuf, "on") == 0);
	CHECK(pconfig_format_value(&pc, "pointer_speed", npbuf, sizeof(npbuf)) && strcmp(npbuf, "-1.00") == 0);
	CHECK(pconfig_format_value(&pc, "pointer_accel", npbuf, sizeof(npbuf)) && strcmp(npbuf, "adaptive") == 0);
	CHECK(pconfig_format_value(&pc, "scroll_factor", npbuf, sizeof(npbuf)) && strcmp(npbuf, "2.00") == 0);
	CHECK(pconfig_format_value(&pc, "touchpad_tap_drag", npbuf, sizeof(npbuf)) && strcmp(npbuf, "off") == 0);
	/* Blur tunables/mode, frame log, focus rise delay and Start app icon. */
	CHECK(pc.blur_passes == 2 && pc.blur_radius == 16);
	CHECK_STR(pc.blur_mode, "cached");
	CHECK(pc.frame_log == false);
	CHECK(pc.focus_rise_delay_ms == 0);
	CHECK_STR(pc.app_icon, "");
	CHECK(pconfig_apply_kv(&pc, "blur_passes", "0") == true && pc.blur_passes == 1);
	CHECK(pconfig_apply_kv(&pc, "blur_passes", "99") == true && pc.blur_passes == 6);
	CHECK(pconfig_apply_kv(&pc, "blur_radius", "0") == true && pc.blur_radius == 1);
	CHECK(pconfig_apply_kv(&pc, "blur_radius", "99") == true && pc.blur_radius == 32);
	CHECK(pconfig_apply_kv(&pc, "blur_mode", "Cached") == true);
	CHECK_STR(pc.blur_mode, "cached");
	CHECK(pconfig_apply_kv(&pc, "blur_mode", "Hybrid") == true);
	CHECK_STR(pc.blur_mode, "hybrid");
	CHECK(pconfig_apply_kv(&pc, "blur_mode", "fast") == false);
	CHECK_STR(pc.blur_mode, "hybrid");
	CHECK(pconfig_apply_kv(&pc, "frame_log", "on") == true && pc.frame_log);
	CHECK(pconfig_apply_kv(&pc, "focus_rise_delay_ms", "5000") == true && pc.focus_rise_delay_ms == 2000);
	CHECK(pconfig_apply_kv(&pc, "focus_rise_delay_ms", "-5") == true && pc.focus_rise_delay_ms == 0);
	CHECK(pconfig_apply_kv(&pc, "app_icon", "~/.config/polaris/appearance/app-icon.svg") == true);
	CHECK_STR(pc.app_icon, "~/.config/polaris/appearance/app-icon.svg");
	CHECK(pconfig_apply_kv(&pc, "app_icon", "bad\nicon") == false);
	CHECK_STR(pc.app_icon, "~/.config/polaris/appearance/app-icon.svg");
	CHECK(pconfig_format_value(&pc, "blur_mode", npbuf, sizeof(npbuf)) && strcmp(npbuf, "hybrid") == 0);
	CHECK(pconfig_apply_kv(&pc, "start_menu_style", "Nova") == true);
	CHECK_STR(pc.start_menu_style, "nova");
	CHECK(pconfig_apply_kv(&pc, "start_menu_style", "bogus") == false);
	CHECK_STR(pc.start_menu_style, "nova");
	CHECK(pconfig_apply_kv(&pc, "start_menu_style", "auto") == true);
	CHECK_STR(pc.start_menu_style, "auto");
	CHECK(pconfig_format_value(&pc, "focus_rise_delay_ms", npbuf, sizeof(npbuf)) && strcmp(npbuf, "0") == 0);
	CHECK(pconfig_format_value(&pc, "frame_log", npbuf, sizeof(npbuf)) && strcmp(npbuf, "on") == 0);
	CHECK(pconfig_format_value(&pc, "app_icon", npbuf, sizeof(npbuf)) &&
		strcmp(npbuf, "~/.config/polaris/appearance/app-icon.svg") == 0);
	CHECK(pconfig_apply_kv(&pc, "app_icon", "") == true);
	CHECK_STR(pc.app_icon, "");
	CHECK(pconfig_format_value(&pc, "touchpad_dwt", npbuf, sizeof(npbuf)) && strcmp(npbuf, "off") == 0);
	CHECK(pconfig_format_value(&pc, "glass_strength", npbuf, sizeof(npbuf)) && strcmp(npbuf, "0") == 0);
	CHECK(pconfig_format_value(&pc, "window_transparency", npbuf, sizeof(npbuf)) && strcmp(npbuf, "25") == 0);
	CHECK(pglass_tint_alpha(0.80, 0) == 1.0);
	CHECK(pglass_tint_alpha(0.80, 50) > 0.799 && pglass_tint_alpha(0.80, 50) < 0.801);
	CHECK(pglass_tint_alpha(0.80, 100) > 0.399 && pglass_tint_alpha(0.80, 100) < 0.401);
	CHECK(pglass_tint_alpha(0.80, 75) > 0.599 && pglass_tint_alpha(0.80, 75) < 0.601);

	/* Invalid theme and palette values are ignored; other keys still load. */
	struct pconfig c2;
	pconfig_defaults(&c2);
	CHECK(write_file_atomic_str(path, "theme = midnight\npalette = bad value\nbar_height = 33\n"));
	CHECK(pconfig_load(&c2, path) == true);
	CHECK_STR(c2.theme, "system");
	CHECK_STR(c2.palette, "default");
	CHECK(c2.bar_height == 33);
	CHECK(write_file_atomic_str(path, "theme = white\npalette = moss\n"));
	CHECK(pconfig_load(&c2, path) == true);
	CHECK_STR(c2.theme, "white");
	CHECK_STR(c2.palette, "moss");
	char pbuf[32];
	CHECK(pconfig_format_value(&c2, "palette", pbuf, sizeof(pbuf)) && strcmp(pbuf, "moss") == 0);
	CHECK(pconfig_format_value(&c2, "theme", pbuf, sizeof(pbuf)) && strcmp(pbuf, "white") == 0);
	pbuf[0] = 0;
	CHECK(pconfig_apply_kv(&c2, "theme", "black") && strcmp(c2.theme, "black") == 0);
	CHECK(pconfig_apply_kv(&c2, "palette", "bloom") && strcmp(c2.palette, "bloom") == 0);
	CHECK(pconfig_apply_kv(&c2, "theme", "neon") == false);
	CHECK_STR(c2.theme, "black");
	CHECK(pconfig_apply_kv(&c2, "palette", "") == false);
	CHECK_STR(c2.palette, "bloom");

	/* Notification appearance settings: defaults, validation, formatting. */
	struct pconfig nc;
	pconfig_defaults(&nc);
	CHECK(nc.notifications_timeout == 5);
	CHECK_STR(nc.notifications_position, "top-right");
	CHECK_STR(nc.notifications_style, "card");
	CHECK_STR(nc.notifications_urgency, "all");
	CHECK(pconfig_notification_shown(&nc, 0));
	CHECK(pconfig_apply_kv(&nc, "notifications_timeout", "12"));
	CHECK(nc.notifications_timeout == 12);
	CHECK(pconfig_apply_kv(&nc, "notifications_timeout", "99"));
	CHECK(nc.notifications_timeout == 60);
	CHECK(pconfig_apply_kv(&nc, "notifications_timeout", "0"));
	CHECK(nc.notifications_timeout == 0);
	CHECK(pconfig_apply_kv(&nc, "notifications_position", "Bottom-Left"));
	CHECK_STR(nc.notifications_position, "bottom-left");
	CHECK(pconfig_apply_kv(&nc, "notifications_position", "middle") == false);
	CHECK_STR(nc.notifications_position, "bottom-left");
	CHECK(pconfig_apply_kv(&nc, "notifications_style", "Compact"));
	CHECK_STR(nc.notifications_style, "compact");
	CHECK(pconfig_apply_kv(&nc, "notifications_style", "fancy") == false);
	CHECK_STR(nc.notifications_style, "compact");
	CHECK(pconfig_apply_kv(&nc, "notifications_urgency", "normal"));
	CHECK_STR(nc.notifications_urgency, "normal");
	CHECK(!pconfig_notification_shown(&nc, 0));
	CHECK(pconfig_notification_shown(&nc, 1));
	CHECK(pconfig_notification_shown(&nc, 2));
	CHECK(pconfig_apply_kv(&nc, "notifications_urgency", "critical"));
	CHECK(!pconfig_notification_shown(&nc, 1));
	CHECK(pconfig_notification_shown(&nc, 2));
	CHECK(pconfig_apply_kv(&nc, "notifications_urgency", "loud") == false);
	CHECK_STR(nc.notifications_urgency, "critical");
	CHECK(nc.notifications_opacity == 85);
	CHECK(nc.notifications_width == 0);
	CHECK(nc.notifications_radius == 12);
	CHECK(nc.notifications_shadow);
	CHECK(nc.osd && nc.osd_opacity == 85 && nc.osd_radius == 14);
	CHECK(pconfig_apply_kv(&nc, "notifications_opacity", "10"));
	CHECK(nc.notifications_opacity == 30);
	CHECK(pconfig_apply_kv(&nc, "notifications_opacity", "120"));
	CHECK(nc.notifications_opacity == 100);
	CHECK(pconfig_apply_kv(&nc, "notifications_width", "999"));
	CHECK(nc.notifications_width == 560);
	CHECK(pconfig_apply_kv(&nc, "notifications_width", "-5"));
	CHECK(nc.notifications_width == 0);
	CHECK(pconfig_apply_kv(&nc, "notifications_radius", "50"));
	CHECK(nc.notifications_radius == 32);
	CHECK(pconfig_apply_kv(&nc, "notifications_shadow", "off"));
	CHECK(!nc.notifications_shadow);
	CHECK(pconfig_apply_kv(&nc, "osd", "off"));
	CHECK(!nc.osd);
	CHECK(pconfig_apply_kv(&nc, "osd_opacity", "1"));
	CHECK(nc.osd_opacity == 30);
	CHECK(pconfig_apply_kv(&nc, "osd_radius", "0"));
	CHECK(nc.osd_radius == 0);
	pbuf[0] = 0;
	CHECK(pconfig_format_value(&nc, "notifications_timeout", pbuf, sizeof(pbuf)) && strcmp(pbuf, "0") == 0);
	CHECK(pconfig_format_value(&nc, "notifications_position", pbuf, sizeof(pbuf)) && strcmp(pbuf, "bottom-left") == 0);
	CHECK(pconfig_format_value(&nc, "notifications_style", pbuf, sizeof(pbuf)) && strcmp(pbuf, "compact") == 0);
	CHECK(pconfig_format_value(&nc, "notifications_urgency", pbuf, sizeof(pbuf)) && strcmp(pbuf, "critical") == 0);
	CHECK(pconfig_format_value(&nc, "notifications_opacity", pbuf, sizeof(pbuf)) && strcmp(pbuf, "100") == 0);
	CHECK(pconfig_format_value(&nc, "notifications_width", pbuf, sizeof(pbuf)) && strcmp(pbuf, "0") == 0);
	CHECK(pconfig_format_value(&nc, "notifications_radius", pbuf, sizeof(pbuf)) && strcmp(pbuf, "32") == 0);
	CHECK(pconfig_format_value(&nc, "notifications_shadow", pbuf, sizeof(pbuf)) && strcmp(pbuf, "off") == 0);
	CHECK(pconfig_format_value(&nc, "osd", pbuf, sizeof(pbuf)) && strcmp(pbuf, "off") == 0);
	CHECK(pconfig_format_value(&nc, "osd_opacity", pbuf, sizeof(pbuf)) && strcmp(pbuf, "30") == 0);
	CHECK(pconfig_format_value(&nc, "osd_radius", pbuf, sizeof(pbuf)) && strcmp(pbuf, "0") == 0);

	/* Empty and garbage files never crash and keep defaults. */
	CHECK(write_file_atomic_str(path, ""));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.bar_height == 45);
	CHECK(write_file_atomic_str(path, "\x01\x02=====###\n=\nkey=\n"));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.bar_height == 45);

	/* Overlong line is ignored; huge file accepted without overrun. */
	struct strbuf big;
	strbuf_init(&big);
	for (int i = 0; i < 3000; i++)
		strbuf_append(&big, "# padding padding padding padding\n");
	strbuf_append(&big, "gaps = 3\n");
	CHECK(write_file_atomic_str(path, big.data));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.gaps == 3);
	strbuf_reset(&big);
	strbuf_append(&big, "bar_height = ");
	for (int i = 0; i < 5000; i++)
		strbuf_append_ch(&big, '9');
	strbuf_append(&big, "\ngaps = 4\n");
	CHECK(write_file_atomic_str(path, big.data));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.bar_height == 45);
	CHECK(c.gaps == 4);
	strbuf_free(&big);

	/* Writing a key preserves comments, other lines and unknown keys. */
	CHECK(write_file_atomic_str(path, "# my config\nfonts = none\nbar_height = 30\nbar_height = 31\n"));
	CHECK(pconfig_write_key(path, "bar_height", "40"));
	char *text = read_file(path, 4096, NULL);
	CHECK(text != NULL);
	if (text) {
		CHECK(strstr(text, "# my config") != NULL);
		CHECK(strstr(text, "fonts = none") != NULL);
		CHECK(strstr(text, "bar_height = 40") != NULL);
		CHECK(strstr(text, "bar_height = 30") == NULL);
		CHECK(strstr(text, "bar_height = 31") == NULL);
		free(text);
	}
	CHECK(pconfig_write_key(path, "ui_scale", "1.25"));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.bar_height == 40);
	CHECK(c.ui_scale == 1.25);

	/* Batching several keys rewrites the file once and still replaces in place. */
	CHECK(write_file_atomic_str(path, "# keep me\nbar_height = 30\ngaps = 2\nbar_height = 31\n"));
	{
		const char *keys[3] = { "bar_height", "gaps", "ui_scale" };
		const char *values[3] = { "48", "5", "1.50" };
		CHECK(pconfig_write_keys(path, keys, values, 3));
		text = read_file(path, 4096, NULL);
		CHECK(text != NULL);
		if (text) {
			CHECK(strstr(text, "# keep me") != NULL);
			CHECK(strstr(text, "bar_height = 48") != NULL);
			CHECK(strstr(text, "bar_height = 30") == NULL);
			CHECK(strstr(text, "bar_height = 31") == NULL);
			CHECK(strstr(text, "gaps = 5") != NULL);
			CHECK(strstr(text, "gaps = 2") == NULL);
			CHECK(strstr(text, "ui_scale = 1.50") != NULL);
			free(text);
		}
		CHECK(pconfig_load(&c, path) == true);
		CHECK(c.bar_height == 48 && c.gaps == 5 && c.ui_scale == 1.5);
		const char *bad_keys[2] = { "bar_height", "bad=key" };
		const char *bad_values[2] = { "10", "x" };
		CHECK(!pconfig_write_keys(path, bad_keys, bad_values, 2));
		CHECK(pconfig_load(&c, path) == true);
		CHECK(c.bar_height == 48);
	}

	/* Stamp distinguishes rewrites even when they land in the same second. */
	{
		struct pconfig_stamp a, b, missing;
		CHECK(write_file_atomic_str(path, "bar_height = 30\n"));
		pconfig_stamp_get(path, &a);
		CHECK(a.exists);
		CHECK(write_file_atomic_str(path, "bar_height = 31\n"));
		pconfig_stamp_get(path, &b);
		CHECK(b.exists);
		CHECK(!pconfig_stamp_same(&a, &b));
		pconfig_stamp_get("/nonexistent/polaris-config-test", &missing);
		CHECK(!missing.exists);
		CHECK(!pconfig_stamp_same(&a, &missing));
		pconfig_stamp_get(path, &b);
		CHECK(pconfig_stamp_same(&a, &a));
	}

	char fam[64];
	double pt = 0;
	pconfig_parse_font("JetBrains Mono 11", fam, sizeof(fam), &pt);
	CHECK_STR(fam, "JetBrains Mono");
	CHECK(pt == 11.0);
	pconfig_parse_font("Sans", fam, sizeof(fam), &pt);
	CHECK_STR(fam, "Sans");
	CHECK(pt == 10.0);
	pconfig_parse_font("", fam, sizeof(fam), &pt);
	CHECK_STR(fam, "Sans");
	CHECK(pt == 10.0);

	char val[32];
	CHECK(pconfig_format_value(&c, "tiling", val, sizeof(val)) && strcmp(val, "on") == 0);
	CHECK(pconfig_format_value(&c, "unknown", val, sizeof(val)) == false);

	/* Keyboard layout lists: normalized, validated, capped at 4. */
	pconfig_defaults(&c);
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", " US , de ") == true);
	CHECK_STR(c.keyboard_layout, "us,de");
	CHECK(pconfig_layout_count(c.keyboard_layout) == 2);
	char lname[PCONFIG_LAYOUT_LEN];
	CHECK(pconfig_layout_at(c.keyboard_layout, 0, lname, sizeof(lname)) && strcmp(lname, "us") == 0);
	CHECK(pconfig_layout_at(c.keyboard_layout, 1, lname, sizeof(lname)) && strcmp(lname, "de") == 0);
	CHECK(pconfig_layout_at(c.keyboard_layout, 2, lname, sizeof(lname)) == false);
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", "us,de,fr,gb") == true);
	CHECK(pconfig_layout_count(c.keyboard_layout) == 4);
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", "us,de,fr,gb,es") == false);
	CHECK_STR(c.keyboard_layout, "us,de,fr,gb");
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", "us;rm -rf /") == false);
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", "us,") == false);
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", ",us") == false);
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", "") == false);
	CHECK(pconfig_apply_kv(&c, "keyboard_layout", "de") == true);
	CHECK_STR(c.keyboard_layout, "de");

	/* Night light settings: mode, Kelvin clamping, HH:MM validation/wrap. */
	pconfig_defaults(&c);
	CHECK_STR(c.night_light, "off");
	CHECK(c.night_light_temp == 3500);
	CHECK_STR(c.night_light_from, "19:00");
	CHECK_STR(c.night_light_to, "07:00");
	CHECK(pconfig_apply_kv(&c, "night_light", "auto") == true);
	CHECK_STR(c.night_light, "auto");
	CHECK(pconfig_apply_kv(&c, "night_light", "always") == false);
	CHECK_STR(c.night_light, "auto");
	CHECK(pconfig_apply_kv(&c, "night_light", "ON") == true);
	CHECK(pconfig_apply_kv(&c, "night_light_temp", "900") == true);
	CHECK(c.night_light_temp == 1500);
	CHECK(pconfig_apply_kv(&c, "night_light_temp", "9000") == true);
	CHECK(c.night_light_temp == 6500);
	CHECK(pconfig_apply_kv(&c, "night_light_temp", "2700") == true);
	CHECK(c.night_light_temp == 2700);
	CHECK(pconfig_apply_kv(&c, "night_light_from", "21:30") == true);
	CHECK_STR(c.night_light_from, "21:30");
	CHECK(pconfig_apply_kv(&c, "night_light_to", "6:05") == true);
	CHECK_STR(c.night_light_to, "06:05");
	CHECK(pconfig_apply_kv(&c, "night_light_from", "24:00") == false);
	CHECK(pconfig_apply_kv(&c, "night_light_to", "12:60") == false);
	CHECK(pconfig_apply_kv(&c, "night_light_to", "noon") == false);
	CHECK(pconfig_apply_kv(&c, "night_light_to", "1230") == false);
	CHECK_STR(c.night_light_from, "21:30");
	CHECK_STR(c.night_light_to, "06:05");
	CHECK(pconfig_format_value(&c, "night_light", val, sizeof(val)) && strcmp(val, "on") == 0);
	CHECK(pconfig_format_value(&c, "night_light_temp", val, sizeof(val)) && strcmp(val, "2700") == 0);
	CHECK(pconfig_format_value(&c, "night_light_from", val, sizeof(val)) && strcmp(val, "21:30") == 0);
	CHECK(pconfig_format_value(&c, "night_light_to", val, sizeof(val)) && strcmp(val, "06:05") == 0);
	int mins = -1;
	CHECK(pconfig_parse_time("00:00", &mins) && mins == 0);
	CHECK(pconfig_parse_time("23:59", &mins) && mins == 1439);
	CHECK(pconfig_parse_time("7:05", &mins) && mins == 425);
	CHECK(!pconfig_parse_time("", &mins));
	CHECK(!pconfig_parse_time(":", &mins));
	CHECK(!pconfig_parse_time("12:5", &mins));
	CHECK(!pconfig_parse_time("-1:00", &mins));
	CHECK(!pconfig_parse_time("1:2:3", &mins));
	CHECK(!pconfig_parse_time("12:00x", &mins));
	/* Same-day window [07:00, 19:00) and wrap window [19:00, 07:00). */
	CHECK(pconfig_night_active(420, 1140, 480));
	CHECK(!pconfig_night_active(420, 1140, 1200));
	CHECK(pconfig_night_active(420, 1140, 420));
	CHECK(pconfig_night_active(1140, 420, 1200));
	CHECK(pconfig_night_active(1140, 420, 60));
	CHECK(!pconfig_night_active(1140, 420, 600));
	CHECK(!pconfig_night_active(1140, 420, 420));
	CHECK(!pconfig_night_active(600, 600, 600));
	/* Next boundary: strictly in the future, wraps past midnight. */
	CHECK(pconfig_night_next_change(1140, 420, 1100, 0) == 40 * 60);
	CHECK(pconfig_night_next_change(1140, 420, 1200, 30) == (1440 - 1200 + 420) * 60 - 30);
	CHECK(pconfig_night_next_change(1140, 420, 419, 10) == 60 - 10);
	CHECK(pconfig_night_next_change(1140, 420, 420, 0) == (1140 - 420) * 60);
	CHECK(pconfig_night_next_change(1140, 420, 420, 30) == (1140 - 420) * 60 - 30);
	CHECK(pconfig_night_next_change(600, 600, 100, 0) == -1);

	/* Default applications: command lines are optional, validated, and can be
	 * cleared with an empty value. */
	pconfig_defaults(&c);
	CHECK_STR(c.default_browser, "");
	CHECK_STR(c.default_file_manager, "");
	CHECK_STR(c.default_editor, "");
	CHECK(pconfig_apply_kv(&c, "default_browser", "firefox --new-window") == true);
	CHECK_STR(c.default_browser, "firefox --new-window");
	CHECK(pconfig_apply_kv(&c, "default_file_manager", "thunar") == true);
	CHECK_STR(c.default_file_manager, "thunar");
	CHECK(pconfig_apply_kv(&c, "default_editor", "'my editor' --wait") == true);
	CHECK_STR(c.default_editor, "'my editor' --wait");
	CHECK(pconfig_format_value(&c, "default_browser", val, sizeof(val)) && strcmp(val, "firefox --new-window") == 0);
	CHECK(pconfig_format_value(&c, "default_file_manager", val, sizeof(val)) && strcmp(val, "thunar") == 0);
	CHECK(pconfig_format_value(&c, "default_editor", val, sizeof(val)) && strcmp(val, "'my editor' --wait") == 0);
	/* Invalid values leave the previous value untouched. */
	char toolong[300];
	memset(toolong, 'x', sizeof(toolong) - 1);
	toolong[sizeof(toolong) - 1] = 0;
	CHECK(pconfig_apply_kv(&c, "default_browser", toolong) == false);
	CHECK_STR(c.default_browser, "firefox --new-window");
	CHECK(pconfig_apply_kv(&c, "default_browser", "fire\tfox") == false);
	CHECK(pconfig_apply_kv(&c, "default_browser", "fire\nfox") == false);
	CHECK_STR(c.default_browser, "firefox --new-window");
	CHECK(pconfig_apply_kv(&c, "default_editor", "wrap\001ped") == false);
	CHECK_STR(c.default_editor, "'my editor' --wait");
	/* A 255-character value fits; 256 does not. */
	memset(toolong, 'a', 255);
	toolong[255] = 0;
	CHECK(pconfig_apply_kv(&c, "default_browser", toolong) == true);
	CHECK(strlen(c.default_browser) == 255);
	memset(toolong, 'a', 256);
	toolong[256] = 0;
	CHECK(pconfig_apply_kv(&c, "default_browser", toolong) == false);
	/* Empty clears back to "unset" (xdg-open fallback). */
	CHECK(pconfig_apply_kv(&c, "default_browser", "") == true);
	CHECK_STR(c.default_browser, "");
	CHECK(pconfig_apply_kv(&c, "default_file_manager", "") == true);
	CHECK_STR(c.default_file_manager, "");
	CHECK(pconfig_format_value(&c, "default_file_manager", val, sizeof(val)) && strcmp(val, "") == 0);


	/* Window rules: key handling, glob matcher and parser. */
	char rval[1024];
	pconfig_defaults(&c);
	CHECK_STR(c.window_rules, "");
	CHECK(pconfig_apply_kv(&c, "window_rules",
		"app_id=firefox, float, x=40, y=30, w=900, h=600; title=*Picture in Picture*, no-titlebar, opacity=90") == true);
	CHECK(strstr(c.window_rules, "app_id=firefox") != NULL);
	CHECK(pconfig_format_value(&c, "window_rules", rval, sizeof(rval)) == true);
	CHECK(strcmp(rval, c.window_rules) == 0);
	CHECK(pconfig_apply_kv(&c, "window_rules", "app_id=a\napp_id=b") == false);
	CHECK(strstr(c.window_rules, "app_id=firefox") != NULL);
	CHECK(pconfig_apply_kv(&c, "window_rules", "") == true);
	CHECK_STR(c.window_rules, "");
	CHECK(pconfig_format_value(&c, "window_rules", rval, sizeof(rval)) && strcmp(rval, "") == 0);

	/* Glob match: case-insensitive, * and ?, empty pattern matches all. */
	CHECK(pconfig_glob_match("", "anything"));
	CHECK(pconfig_glob_match("*", ""));
	CHECK(pconfig_glob_match("*", "firefox"));
	CHECK(pconfig_glob_match("fire*", "Firefox"));
	CHECK(pconfig_glob_match("FIREFOX", "firefox"));
	CHECK(!pconfig_glob_match("fire", "firefox"));
	CHECK(pconfig_glob_match("*fox", "FireFox"));
	CHECK(pconfig_glob_match("f?refox", "firefox"));
	CHECK(!pconfig_glob_match("f?refox", "ffirefox"));
	CHECK(pconfig_glob_match("*Picture in*", "My Picture in Picture"));
	CHECK(pconfig_glob_match("a*b*c", "axxbyycc"));
	CHECK(!pconfig_glob_match("a*b*c", "axxbyy"));
	CHECK(pconfig_glob_match("**x**", "x"));
	CHECK(pconfig_glob_match("*?*", "a"));
	CHECK(!pconfig_glob_match("*?*", ""));

	struct pwindow_rule rules[PCONFIG_MAX_RULES];
	pconfig_defaults(&c);
	CHECK(pconfig_apply_kv(&c, "window_rules",
		"app_id=firefox, float, x=40, y=30, w=900, h=600; "
		"title=*Picture in Picture*, no-titlebar, opacity=90, workspace=2; "
		"role=popup?, maximize, tile; "
		"app_id=gem*, opacity=150, workspace=99, w=10, h=5, x=-20, y=100000") == true);
	int nr = pconfig_parse_window_rules(c.window_rules, rules, PCONFIG_MAX_RULES);
	CHECK(nr == 4);
	if (nr == 4) {
		CHECK_STR(rules[0].app_id, "firefox");
		CHECK(rules[0].floating == 1);
		CHECK(rules[0].has_x && rules[0].x == 40);
		CHECK(rules[0].has_y && rules[0].y == 30);
		CHECK(rules[0].has_w && rules[0].w == 900);
		CHECK(rules[0].has_h && rules[0].h == 600);
		CHECK(!rules[0].hide_titlebar && rules[0].opacity == -1);
		CHECK_STR(rules[1].title, "*Picture in Picture*");
		CHECK(rules[1].hide_titlebar && rules[1].opacity == 90);
		CHECK(rules[1].workspace == 2 && rules[1].floating == -1);
		CHECK_STR(rules[2].role, "popup?");
		CHECK(rules[2].maximize == 1 && rules[2].floating == 0);
		CHECK_STR(rules[3].app_id, "gem*");
		CHECK(rules[3].opacity == 100);   /* clamped 150 -> 100 */
		CHECK(rules[3].workspace == 9);   /* clamped 99 -> 9 */
		CHECK(rules[3].w == 50);          /* min width */
		CHECK(rules[3].h == 40);          /* min height */
		CHECK(rules[3].x == -20);
		CHECK(rules[3].y == 100000);
		CHECK(rules[0].focus == -1 && rules[1].focus == -1);
		/* Matchers: all non-empty match patterns must match. */
		CHECK(pconfig_window_rule_matches(&rules[0], "FireFox", "anything", ""));
		CHECK(!pconfig_window_rule_matches(&rules[0], "chrome", "anything", ""));
		CHECK(pconfig_window_rule_matches(&rules[1], "any", "My Picture in Picture", ""));
		CHECK(!pconfig_window_rule_matches(&rules[1], "any", "Video", ""));
		CHECK(pconfig_window_rule_matches(&rules[2], "any", "any", "popup1"));
		CHECK(!pconfig_window_rule_matches(&rules[2], "any", "any", "dialog"));
		CHECK(pconfig_window_rule_matches(&rules[2], "any", "any", "POPUP1"));
	}

	/* Focus clauses parse and default to unset. */
	CHECK(pconfig_parse_window_rules("app_id=a, focus=on; app_id=b, focus=off; app_id=c",
		rules, PCONFIG_MAX_RULES) == 3);
	CHECK(rules[0].focus == 1 && rules[1].focus == 0 && rules[2].focus == -1);
	CHECK(pconfig_parse_window_rules("app_id=a, focus=maybe", rules, PCONFIG_MAX_RULES) == 0);

	/* Blur and transparency action clauses, including clamping and defaults. */
	CHECK(pconfig_parse_window_rules(
		"app_id=a, blur=on, transparency=35; app_id=b, blur=OFF, transparency=0; app_id=c",
		rules, PCONFIG_MAX_RULES) == 3);
	CHECK(rules[0].blur == 1 && rules[0].transparency == 35);
	CHECK(rules[0].opacity == -1);
	CHECK(rules[1].blur == 0 && rules[1].transparency == 0);
	CHECK(rules[2].blur == -1 && rules[2].transparency == -1);
	CHECK(pconfig_parse_window_rules("app_id=a, transparency=200", rules, PCONFIG_MAX_RULES) == 1);
	CHECK(rules[0].transparency == 80);
	CHECK(pconfig_parse_window_rules("app_id=a, transparency=-10", rules, PCONFIG_MAX_RULES) == 1);
	CHECK(rules[0].transparency == 0);
	CHECK(pconfig_parse_window_rules("app_id=a, blur=maybe", rules, PCONFIG_MAX_RULES) == 0);
	CHECK(pconfig_parse_window_rules("app_id=a, blur", rules, PCONFIG_MAX_RULES) == 0);
	CHECK(pconfig_parse_window_rules("app_id=a, transparency=abc", rules, PCONFIG_MAX_RULES) == 0);

	/* Invalid rules are skipped; lower/upper opacity clamps to 10. */
	CHECK(pconfig_parse_window_rules(
		"app_id=x, bogus; app_id=y, opacity=1; float, tile; "
		"title=t, no-titlebar=1; app_id=q, tile, float, w=320",
		rules, PCONFIG_MAX_RULES) == 2);
	CHECK_STR(rules[0].app_id, "y");
	CHECK(rules[0].opacity == 10);
	CHECK_STR(rules[1].app_id, "q");
	CHECK(rules[1].floating == 1); /* later clause in the same rule wins */
	CHECK(rules[1].w == 320);
	CHECK(pconfig_parse_window_rules("", rules, PCONFIG_MAX_RULES) == 0);
	CHECK(pconfig_parse_window_rules("   ;  ; ", rules, PCONFIG_MAX_RULES) == 0);
	/* Capacity is respected. */
	CHECK(pconfig_parse_window_rules(
		"app_id=a; app_id=b; app_id=c", rules, 2) == 2);
	CHECK_STR(rules[0].app_id, "a");
	CHECK_STR(rules[1].app_id, "b");

	/* Rules round-trip through the config file. */
	pconfig_defaults(&c);
	snprintf(path, sizeof(path), "%s/rules-config", dir);
	CHECK(write_file_atomic_str(path,
		"window_rules = app_id=firefox, float, w=800; title=*PiP*, no-titlebar\n"));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(strcmp(c.window_rules, "app_id=firefox, float, w=800; title=*PiP*, no-titlebar") == 0);
	/* Bar, window and desktop option schema added for the Nova/Orbit/Custom layouts. */
	pconfig_defaults(&pc);
	CHECK_STR(pc.bar_arrangement, "left:start,showdesk,apps;center:workspaces;right:tray,notifications,mesh,clock");
	CHECK(pc.bar_floating && pc.bar_blur && !pc.bar_autohide && !pc.bar_labels);
	CHECK(pc.bar_grouping && !pc.bar_per_screen && pc.bar_opacity == 78);
	CHECK(pc.bar_show_start && pc.bar_show_showdesk && pc.bar_show_apps && pc.bar_show_clock);
	CHECK(pc.clock_seconds && !pc.reduced_motion);
	CHECK(pc.bar_show_tray_volume && pc.bar_show_tray_network && pc.bar_show_tray_battery);
	CHECK(pc.bar_show_notifications && pc.bar_show_mesh);
	CHECK(pc.window_titlebar && pc.window_shadows && pc.window_borders && pc.window_radius == 10);
	CHECK_STR(pc.window_button_order, "min,max,close");
	CHECK_STR(pc.focus_policy, "click");
	CHECK(pc.desktop_icons && pc.desktop_auto_arrange && pc.desktop_icon_size == 48);
	CHECK(pc.settings_advanced == false);
	/* Item 7: tiling/focus/appearance keys. */
	CHECK(pc.focus_new_windows == true);
	CHECK(pc.focus_popups == true);
	CHECK_STR(pc.focus_stealing, "low");
	CHECK_STR(pc.tiling_layout, "dwindle");
	CHECK(pc.tiling_master_size == 55);
	CHECK_STR(pc.new_window_placement, "smart");
	CHECK_STR(pc.icon_theme, "");
	CHECK_STR(pc.cursor_theme, "");
	CHECK(pc.cursor_size == 24);
	CHECK_STR(pc.accent_color, "");
	CHECK(pc.menu_radius == 9);
	CHECK(pc.menu_opacity == 84);
	CHECK(pconfig_apply_kv(&pc, "focus_new_windows", "off") == true && !pc.focus_new_windows);
	CHECK(pconfig_apply_kv(&pc, "focus_popups", "off") == true && !pc.focus_popups);
	CHECK(pconfig_apply_kv(&pc, "focus_popups", "on") == true && pc.focus_popups);
	CHECK(pconfig_apply_kv(&pc, "focus_stealing", "high") == true);
	CHECK_STR(pc.focus_stealing, "high");
	CHECK(pconfig_apply_kv(&pc, "focus_stealing", "bogus") == false);
	CHECK(pconfig_apply_kv(&pc, "tiling_layout", "grid") == true);
	CHECK_STR(pc.tiling_layout, "grid");
	CHECK(pconfig_apply_kv(&pc, "tiling_layout", "master-stack") == true);
	CHECK_STR(pc.tiling_layout, "master-stack");
	CHECK(pconfig_apply_kv(&pc, "tiling_layout", "spiral") == false);
	CHECK_STR(pc.tiling_layout, "master-stack");
	CHECK(pconfig_apply_kv(&pc, "tiling_master_size", "999") == true && pc.tiling_master_size == 75);
	CHECK(pconfig_apply_kv(&pc, "tiling_master_size", "1") == true && pc.tiling_master_size == 25);
	CHECK(pconfig_apply_kv(&pc, "new_window_placement", "center") == true);
	CHECK_STR(pc.new_window_placement, "center");
	CHECK(pconfig_apply_kv(&pc, "new_window_placement", "corner") == false);
	CHECK(pconfig_apply_kv(&pc, "icon_theme", "Papirus-Dark") == true);
	CHECK_STR(pc.icon_theme, "Papirus-Dark");
	CHECK(pconfig_apply_kv(&pc, "icon_theme", "bad/theme") == false);
	CHECK(pconfig_apply_kv(&pc, "cursor_theme", "Bibata") == true);
	CHECK_STR(pc.cursor_theme, "Bibata");
	CHECK(pconfig_apply_kv(&pc, "cursor_size", "999") == true && pc.cursor_size == 64);
	CHECK(pconfig_apply_kv(&pc, "cursor_size", "1") == true && pc.cursor_size == 16);
	CHECK(pconfig_apply_kv(&pc, "accent_color", "#A1B2C3") == true);
	CHECK_STR(pc.accent_color, "#a1b2c3");
	CHECK(pconfig_apply_kv(&pc, "accent_color", "red") == false);
	CHECK_STR(pc.accent_color, "#a1b2c3");
	CHECK(pconfig_apply_kv(&pc, "accent_color", "") == true);
	CHECK_STR(pc.accent_color, "");
	CHECK(pconfig_apply_kv(&pc, "menu_radius", "99") == true && pc.menu_radius == 24);
	CHECK(pconfig_apply_kv(&pc, "menu_opacity", "1") == true && pc.menu_opacity == 30);
	CHECK(pconfig_apply_kv(&pc, "menu_opacity", "150") == true && pc.menu_opacity == 100);
	CHECK(pconfig_apply_kv(&pc, "bar_position", "left") == true);
	CHECK_STR(pc.bar_position, "left");
	CHECK(pconfig_apply_kv(&pc, "bar_position", "right") == true);
	CHECK(pconfig_apply_kv(&pc, "bar_position", "middle") == false);
	CHECK_STR(pc.bar_position, "right");
	CHECK(pconfig_apply_kv(&pc, "bar_length", "5000") == true);
	CHECK(pc.bar_length == 4000);
	CHECK(pconfig_apply_kv(&pc, "bar_opacity", "-4") == true);
	CHECK(pc.bar_opacity == 0);
	CHECK(pconfig_apply_kv(&pc, "bar_margin", "999") == true);
	CHECK(pc.bar_margin == 64);
	CHECK(pconfig_apply_kv(&pc, "bar_radius", "999") == true);
	CHECK(pc.bar_radius == 64);
	CHECK(pconfig_apply_kv(&pc, "bar_icon_size", "999") == true);
	CHECK(pc.bar_icon_size == 96);
	CHECK(pconfig_apply_kv(&pc, "bar_spacing", "999") == true);
	CHECK(pc.bar_spacing == 32);
	CHECK(pconfig_apply_kv(&pc, "bar_autohide", "on") == true && pc.bar_autohide);
	CHECK_STR(pc.bar_visibility, "autohide");
	CHECK(pconfig_apply_kv(&pc, "bar_visibility", "dodge") == true && !pc.bar_autohide);
	CHECK_STR(pc.bar_visibility, "dodge");
	CHECK(pconfig_apply_kv(&pc, "bar_visibility", "below") == true);
	CHECK_STR(pc.bar_visibility, "below");
	CHECK(pconfig_apply_kv(&pc, "bar_visibility", "always") == true && !pc.bar_autohide);
	CHECK_STR(pc.bar_visibility, "always");
	CHECK(pc.bar_hide_delay_ms == 300 && pc.window_solid_fullscreen);
	CHECK(pconfig_apply_kv(&pc, "bar_labels", "on") == true && pc.bar_labels);
	CHECK(pconfig_apply_kv(&pc, "bar_grouping", "off") == true && !pc.bar_grouping);
	CHECK(pconfig_apply_kv(&pc, "bar_per_screen", "on") == true && pc.bar_per_screen);
	CHECK(pconfig_apply_kv(&pc, "bar_show_clock", "off") == true && !pc.bar_show_clock);
	CHECK(pconfig_apply_kv(&pc, "clock_seconds", "off") == true && !pc.clock_seconds);
	CHECK(pconfig_apply_kv(&pc, "clock_seconds", "on") == true && pc.clock_seconds);
	CHECK(pconfig_apply_kv(&pc, "reduced_motion", "on") == true && pc.reduced_motion);
	CHECK(pconfig_apply_kv(&pc, "reduced_motion", "off") == true && !pc.reduced_motion);
	CHECK(pconfig_apply_kv(&pc, "bar_arrangement", "left:start;center:apps;right:clock") == true);
	CHECK_STR(pc.bar_arrangement, "left:start;center:apps;right:clock");
	CHECK(pconfig_apply_kv(&pc, "bar_arrangement", "bad value") == false);
	CHECK(pconfig_apply_kv(&pc, "window_button_order", "close,max,min") == true);
	CHECK_STR(pc.window_button_order, "close,max,min");
	CHECK(pconfig_apply_kv(&pc, "window_button_order", "min,min") == false);
	CHECK(pconfig_apply_kv(&pc, "window_button_order", "min,bogus") == false);
	CHECK_STR(pc.window_button_order, "close,max,min");
	CHECK(pconfig_apply_kv(&pc, "window_titlebar", "off") == true && !pc.window_titlebar);
	CHECK(pconfig_apply_kv(&pc, "window_radius", "999") == true && pc.window_radius == 32);
	CHECK(pconfig_apply_kv(&pc, "window_shadows", "off") == true && !pc.window_shadows);
	CHECK(pconfig_apply_kv(&pc, "window_borders", "off") == true && !pc.window_borders);
	CHECK(pconfig_apply_kv(&pc, "window_animation_ms", "9999") == true && pc.window_animation_ms == 1000);
	CHECK(pconfig_apply_kv(&pc, "focus_policy", "follow") == true);
	CHECK_STR(pc.focus_policy, "follow");
	CHECK(pconfig_apply_kv(&pc, "focus_policy", "warp") == false);
	CHECK(pconfig_apply_kv(&pc, "desktop_icons", "off") == true && !pc.desktop_icons);
	CHECK(pconfig_apply_kv(&pc, "desktop_icon_size", "999") == true && pc.desktop_icon_size == 128);
	CHECK(pconfig_apply_kv(&pc, "desktop_auto_arrange", "off") == true && !pc.desktop_auto_arrange);
	CHECK(pconfig_apply_kv(&pc, "settings_advanced", "on") == true && pc.settings_advanced);
	CHECK(pc.alt_tab_previews && pc.snap_layout_picker && pc.workspace_overview &&
		pc.workspace_switcher && pc.hot_corners && pc.touchpad_gestures &&
		pc.session_restore && pc.launcher_calculator);
	CHECK(pconfig_apply_kv(&pc, "alt_tab_previews", "off") == true && !pc.alt_tab_previews);
	CHECK(pconfig_apply_kv(&pc, "snap_layout_picker", "off") == true && !pc.snap_layout_picker);
	CHECK(pconfig_apply_kv(&pc, "workspace_overview", "off") == true && !pc.workspace_overview);
	CHECK(pconfig_apply_kv(&pc, "workspace_switcher", "off") == true && !pc.workspace_switcher);
	CHECK(pconfig_apply_kv(&pc, "hot_corners", "off") == true && !pc.hot_corners);
	CHECK(pconfig_apply_kv(&pc, "touchpad_gestures", "off") == true && !pc.touchpad_gestures);
	CHECK(pconfig_apply_kv(&pc, "session_restore", "off") == true && !pc.session_restore);
	CHECK(pconfig_apply_kv(&pc, "launcher_calculator", "off") == true && !pc.launcher_calculator);
	CHECK(!pc.quicksettings_clipboard);
	CHECK(pconfig_apply_kv(&pc, "quicksettings_clipboard", "on") == true && pc.quicksettings_clipboard);
	char fbuf[320];
	CHECK(pconfig_format_value(&pc, "bar_position", fbuf, sizeof(fbuf)) && strcmp(fbuf, "right") == 0);
	CHECK(pconfig_format_value(&pc, "bar_arrangement", fbuf, sizeof(fbuf)) && strcmp(fbuf, "left:start;center:apps;right:clock") == 0);
	CHECK(pconfig_format_value(&pc, "window_button_order", fbuf, sizeof(fbuf)) && strcmp(fbuf, "close,max,min") == 0);
	CHECK(pconfig_format_value(&pc, "window_titlebar", fbuf, sizeof(fbuf)) && strcmp(fbuf, "off") == 0);
	CHECK(pconfig_format_value(&pc, "focus_policy", fbuf, sizeof(fbuf)) && strcmp(fbuf, "follow") == 0);
	CHECK(pconfig_format_value(&pc, "focus_popups", fbuf, sizeof(fbuf)) && strcmp(fbuf, "on") == 0);
	CHECK(pconfig_apply_kv(&pc, "focus_popups", "off") == true);
	CHECK(pconfig_format_value(&pc, "focus_popups", fbuf, sizeof(fbuf)) && strcmp(fbuf, "off") == 0);
	CHECK(pconfig_format_value(&pc, "desktop_icons", fbuf, sizeof(fbuf)) && strcmp(fbuf, "off") == 0);
	CHECK(pconfig_format_value(&pc, "settings_advanced", fbuf, sizeof(fbuf)) && strcmp(fbuf, "on") == 0);
	CHECK(pconfig_apply_kv(&pc, "tiling_layout", "columns") == true);
	CHECK(pconfig_format_value(&pc, "tiling_layout", fbuf, sizeof(fbuf)) && strcmp(fbuf, "columns") == 0);
	CHECK(pconfig_format_value(&pc, "cursor_size", fbuf, sizeof(fbuf)) && strcmp(fbuf, "16") == 0);
	CHECK(pconfig_format_value(&pc, "alt_tab_previews", fbuf, sizeof(fbuf)) && strcmp(fbuf, "off") == 0);
	CHECK(pconfig_format_value(&pc, "launcher_calculator", fbuf, sizeof(fbuf)) && strcmp(fbuf, "off") == 0);
	CHECK(pconfig_format_value(&pc, "quicksettings_clipboard", fbuf, sizeof(fbuf)) && strcmp(fbuf, "on") == 0);
	CHECK(pconfig_apply_kv(&pc, "quicksettings_clipboard", "off") == true && !pc.quicksettings_clipboard);
	CHECK(pc.idle_timeout == 0);
	CHECK(pc.blank_timeout == 0);
	CHECK(pc.suspend_timeout == 0);
	CHECK(pconfig_apply_kv(&pc, "idle_timeout", "300") == true && pc.idle_timeout == 300);
	CHECK(pconfig_apply_kv(&pc, "blank_timeout", "120") == true && pc.blank_timeout == 120);
	CHECK(pconfig_apply_kv(&pc, "suspend_timeout", "900") == true && pc.suspend_timeout == 900);
	CHECK(pconfig_format_value(&pc, "idle_timeout", fbuf, sizeof(fbuf)) && strcmp(fbuf, "300") == 0);
	CHECK(pconfig_format_value(&pc, "blank_timeout", fbuf, sizeof(fbuf)) && strcmp(fbuf, "120") == 0);
	CHECK(pconfig_format_value(&pc, "suspend_timeout", fbuf, sizeof(fbuf)) && strcmp(fbuf, "900") == 0);
	CHECK(pconfig_apply_kv(&pc, "blank_timeout", "999999") == true && pc.blank_timeout == 86400);
	CHECK(pconfig_apply_kv(&pc, "blank_timeout", "-5") == true && pc.blank_timeout == 0);
	CHECK(pconfig_apply_kv(&pc, "suspend_timeout", "999999") == true && pc.suspend_timeout == 86400);
	CHECK(pconfig_apply_kv(&pc, "suspend_timeout", "-5") == true && pc.suspend_timeout == 0);
	CHECK(pc.lock_enabled == false);
	CHECK_STR(pc.lid_action, "ignore");
	CHECK(pconfig_apply_kv(&pc, "lock_enabled", "on") == true && pc.lock_enabled);
	CHECK(pconfig_format_value(&pc, "lock_enabled", fbuf, sizeof(fbuf)) && strcmp(fbuf, "on") == 0);
	CHECK(pconfig_apply_kv(&pc, "lock_enabled", "off") == true && !pc.lock_enabled);
	CHECK(pconfig_format_value(&pc, "lock_enabled", fbuf, sizeof(fbuf)) && strcmp(fbuf, "off") == 0);
	CHECK(pconfig_apply_kv(&pc, "lid_action", "lock") == true);
	CHECK_STR(pc.lid_action, "lock");
	CHECK(pconfig_format_value(&pc, "lid_action", fbuf, sizeof(fbuf)) && strcmp(fbuf, "lock") == 0);
	CHECK(pconfig_apply_kv(&pc, "lid_action", "bogus") == false);
	CHECK_STR(pc.lid_action, "lock");
	CHECK(pconfig_apply_kv(&pc, "lid_action", "suspend") == true);
	CHECK_STR(pc.lid_action, "suspend");

	/* Independent Polaris Shell look keys: parsing, clamping, formatting. */
	struct pconfig sh;
	pconfig_defaults(&sh);
	CHECK_STR(sh.shell_theme, "black");
	CHECK_STR(sh.shell_palette, "default");
	CHECK_STR(sh.shell_accent_color, "");
	CHECK(sh.shell_glass && sh.shell_blur);
	CHECK(sh.shell_glass_strength == 50 && sh.shell_opacity == 78);
	CHECK_STR(sh.shell_background, "default");
	CHECK(sh.shell_flow == true);
	CHECK(pconfig_apply_kv(&sh, "shell_flow", "off") == true && sh.shell_flow == false);
	CHECK(pconfig_apply_kv(&sh, "shell_flow", "bogus") == true && sh.shell_flow == false);
	CHECK(pconfig_apply_kv(&sh, "shell_flow", "on") == true && sh.shell_flow == true);
	CHECK(pconfig_apply_kv(&sh, "shell_theme", "White") == true);
	CHECK_STR(sh.shell_theme, "white");
	CHECK(pconfig_apply_kv(&sh, "shell_theme", "system") == false);
	CHECK_STR(sh.shell_theme, "white");
	CHECK(pconfig_apply_kv(&sh, "shell_theme", "Wallpaper") == true);
	CHECK_STR(sh.shell_theme, "wallpaper");
	CHECK(pconfig_apply_kv(&sh, "shell_theme", "black") == true);
	CHECK(pconfig_apply_kv(&sh, "shell_theme", "white") == true);
	CHECK(pconfig_apply_kv(&sh, "shell_palette", "Cobalt") == true);
	CHECK_STR(sh.shell_palette, "cobalt");
	CHECK(pconfig_apply_kv(&sh, "shell_palette", "bad value") == false);
	CHECK_STR(sh.shell_palette, "cobalt");
	CHECK(pconfig_apply_kv(&sh, "shell_accent_color", "#a1B2c3") == true);
	CHECK_STR(sh.shell_accent_color, "#a1b2c3");
	CHECK(pconfig_apply_kv(&sh, "shell_accent_color", "not-a-colour") == false);
	CHECK_STR(sh.shell_accent_color, "#a1b2c3");
	CHECK(pconfig_apply_kv(&sh, "shell_glass", "off") == true && !sh.shell_glass);
	CHECK(pconfig_apply_kv(&sh, "shell_blur", "off") == true && !sh.shell_blur);
	CHECK(pconfig_apply_kv(&sh, "shell_glass_strength", "999") == true && sh.shell_glass_strength == 100);
	CHECK(pconfig_apply_kv(&sh, "shell_glass_strength", "-5") == true && sh.shell_glass_strength == 0);
	CHECK(pconfig_apply_kv(&sh, "shell_opacity", "120") == true && sh.shell_opacity == 100);
	CHECK(pconfig_apply_kv(&sh, "shell_background", "Opaque") == true);
	CHECK_STR(sh.shell_background, "opaque");
	CHECK(pconfig_apply_kv(&sh, "shell_background", "adapt") == false);
	char shbuf[64];
	CHECK(pconfig_format_value(&sh, "shell_theme", shbuf, sizeof(shbuf)) && strcmp(shbuf, "white") == 0);
	CHECK(pconfig_format_value(&sh, "shell_palette", shbuf, sizeof(shbuf)) && strcmp(shbuf, "cobalt") == 0);
	CHECK(pconfig_format_value(&sh, "shell_accent_color", shbuf, sizeof(shbuf)) && strcmp(shbuf, "#a1b2c3") == 0);
	CHECK(pconfig_format_value(&sh, "shell_glass", shbuf, sizeof(shbuf)) && strcmp(shbuf, "off") == 0);
	CHECK(pconfig_format_value(&sh, "shell_blur", shbuf, sizeof(shbuf)) && strcmp(shbuf, "off") == 0);
	CHECK(pconfig_format_value(&sh, "shell_glass_strength", shbuf, sizeof(shbuf)) && strcmp(shbuf, "0") == 0);
	CHECK(pconfig_format_value(&sh, "shell_opacity", shbuf, sizeof(shbuf)) && strcmp(shbuf, "100") == 0);
	CHECK(pconfig_format_value(&sh, "shell_background", shbuf, sizeof(shbuf)) && strcmp(shbuf, "opaque") == 0);
	CHECK(pconfig_apply_kv(&sh, "shell_flow", "off") == true);
	CHECK(pconfig_format_value(&sh, "shell_flow", shbuf, sizeof(shbuf)) && strcmp(shbuf, "off") == 0);
	CHECK(pconfig_apply_kv(&sh, "shell_flow", "on") == true);
	CHECK(pconfig_format_value(&sh, "shell_flow", shbuf, sizeof(shbuf)) && strcmp(shbuf, "on") == 0);

	/* Migration: a pre-Shell config keeps its look in the shell_* keys and the
	 * migrated values are persisted for later loads. A legacy system theme is
	 * frozen to the resolved base rather than followed live. */
	CHECK(write_file_atomic_str(path,
		"theme = white\n"
		"palette = cobalt\n"
		"accent_color = #112233\n"
		"glass = off\n"
		"bar_blur = off\n"
		"glass_strength = 25\n"
		"bar_opacity = 64\n"
		"bar_background = translucent\n"));
	struct pconfig mig;
	pconfig_defaults(&mig);
	CHECK(pconfig_load(&mig, path) == true);
	CHECK_STR(mig.shell_theme, "white");
	CHECK_STR(mig.shell_palette, "cobalt");
	CHECK_STR(mig.shell_accent_color, "#112233");
	CHECK(!mig.shell_glass && !mig.shell_blur);
	CHECK(mig.shell_glass_strength == 25 && mig.shell_opacity == 64);
	CHECK_STR(mig.shell_background, "translucent");
	size_t mlen = 0;
	char *mraw = read_file(path, 1 << 20, &mlen);
	CHECK(mraw != NULL);
	if (mraw) {
		CHECK(strstr(mraw, "shell_theme = white") != NULL);
		CHECK(strstr(mraw, "shell_palette = cobalt") != NULL);
		CHECK(strstr(mraw, "shell_background = translucent") != NULL);
		free(mraw);
	}
	/* Changing the legacy/window look later must not change the frozen shell look. */
	CHECK(write_file_atomic_str(path,
		"theme = black\n"
		"palette = moss\n"
		"glass = on\n"
		"bar_blur = on\n"
		"bar_opacity = 20\n"
		"bar_background = opaque\n"
		"shell_theme = white\n"
		"shell_palette = cobalt\n"
		"shell_glass = off\n"
		"shell_blur = off\n"
		"shell_opacity = 64\n"
		"shell_background = translucent\n"));
	CHECK(pconfig_load(&mig, path) == true);
	CHECK_STR(mig.shell_theme, "white");
	CHECK_STR(mig.shell_palette, "cobalt");
	CHECK(!mig.shell_glass && !mig.shell_blur);
	CHECK_STR(mig.shell_background, "translucent");
	/* Legacy theme = system freezes to the current resolved base. */
	setenv("POLARIS_SYSTEM_APPEARANCE", "light", 1);
	CHECK(write_file_atomic_str(path, "theme = system\n"));
	struct pconfig mig2;
	pconfig_defaults(&mig2);
	CHECK(pconfig_load(&mig2, path) == true);
	CHECK_STR(mig2.shell_theme, "white");
	setenv("POLARIS_SYSTEM_APPEARANCE", "dark", 1);
	CHECK(write_file_atomic_str(path, "theme = system\n"));
	CHECK(pconfig_load(&mig2, path) == true);
	CHECK_STR(mig2.shell_theme, "black");
	unsetenv("POLARIS_SYSTEM_APPEARANCE");
	unlink(path);
	unlink(path);
	rmdir(dir);
	TEST_MAIN_END();
}
