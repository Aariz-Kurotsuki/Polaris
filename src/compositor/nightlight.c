#include "server.h"
#include "config.h"
#include "log.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* Night light: a warm translucent overlay drawn above all scene content.
 * Not a colour-space-accurate gamma LUT: the scene compositor is 8-bit sRGB
 * and headless/pixman outputs may lack output colour transforms, so a top
 * scene rect keeps the feature portable and verifiable. Blacks are lifted by
 * the overlay alpha, so the maximum alpha stays modest. */

#define NIGHT_MAX_ALPHA 0.30

/* Approximate blackbody colour (Tanner Helland style fit), RGB in 0..1. */
static void kelvin_rgb(int kelvin, float out[3]) {
	double t = (double)kelvin / 100.0;
	double r, g, b;
	if (t <= 66.0) {
		r = 255.0;
		g = 99.4708025861 * log(t) - 161.1195681661;
		b = t <= 19.0 ? 0.0 : 138.5177312231 * log(t - 10.0) - 305.0447927307;
	} else {
		r = 329.698727446 * pow(t - 60.0, -0.1332047592);
		g = 288.1221695283 * pow(t - 60.0, -0.0755148492);
		b = 255.0;
	}
	if (r < 0.0) r = 0.0;
	if (r > 255.0) r = 255.0;
	if (g < 0.0) g = 0.0;
	if (g > 255.0) g = 255.0;
	if (b < 0.0) b = 0.0;
	if (b > 255.0) b = 255.0;
	out[0] = (float)(r / 255.0);
	out[1] = (float)(g / 255.0);
	out[2] = (float)(b / 255.0);
}

/* Premultiplied RGBA for the scene rect. 6500 K is neutral (alpha 0). */
static void night_tint(int kelvin, float rgba[4]) {
	if (kelvin < 1500) kelvin = 1500;
	if (kelvin > 6500) kelvin = 6500;
	float rgb[3];
	kelvin_rgb(kelvin, rgb);
	double strength = (6500.0 - (double)kelvin) / 5000.0;
	if (strength < 0.0) strength = 0.0;
	if (strength > 1.0) strength = 1.0;
	float a = (float)(NIGHT_MAX_ALPHA * strength);
	rgba[0] = rgb[0] * a;
	rgba[1] = rgb[1] * a;
	rgba[2] = rgb[2] * a;
	rgba[3] = a;
}

static int now_minutes(int *sec_out) {
	time_t now = time(NULL);
	struct tm tmv;
	if (!localtime_r(&now, &tmv)) {
		if (sec_out)
			*sec_out = 0;
		return 0;
	}
	if (sec_out)
		*sec_out = tmv.tm_sec;
	return tmv.tm_hour * 60 + tmv.tm_min;
}

static bool night_schedule(const struct polaris_server *s, int *from, int *to) {
	if (!s)
		return false;
	return pconfig_parse_time(s->config.night_light_from, from) &&
		pconfig_parse_time(s->config.night_light_to, to);
}

static void nightlight_schedule_timer(struct polaris_server *s) {
	if (!s || !s->night_timer)
		return;
	if (strcmp(s->config.night_light, "auto") != 0) {
		wl_event_source_timer_update(s->night_timer, 0);
		return;
	}
	int from = 0, to = 0, sec = 0;
	if (!night_schedule(s, &from, &to)) {
		wl_event_source_timer_update(s->night_timer, 0);
		return;
	}
	int now = now_minutes(&sec);
	int delay = pconfig_night_next_change(from, to, now, sec);
	if (delay < 1) {
		wl_event_source_timer_update(s->night_timer, 0);
		return;
	}
	if (delay > 86400)
		delay = 86400;
	wl_event_source_timer_update(s->night_timer, (int64_t)delay * 1000);
}

void nightlight_apply(struct polaris_server *s) {
	if (!s)
		return;
	int now = now_minutes(NULL);
	bool active = false;
	const char *mode = s->config.night_light;
	if (strcmp(mode, "on") == 0) {
		active = true;
	} else if (strcmp(mode, "auto") == 0) {
		int from = 0, to = 0;
		if (night_schedule(s, &from, &to))
			active = pconfig_night_active(from, to, now);
	}
	bool was_active = s->night_light_active;
	s->night_light_active = active;
	if (s->night_rect) {
		float rgba[4];
		night_tint(s->config.night_light_temp, rgba);
		bool visible = active && rgba[3] > 0.001f && !session_lock_active(s);
		if (visible) {
			wlr_scene_rect_set_color(s->night_rect, rgba);
			if (!s->night_rect->node.enabled)
				wlr_scene_node_set_enabled(&s->night_rect->node, true);
		} else if (s->night_rect->node.enabled) {
			wlr_scene_node_set_enabled(&s->night_rect->node, false);
		}
		nightlight_update_geometry(s);
	}
	nightlight_schedule_timer(s);
	if (was_active != active)
		LOG_INFO("night light %s (%s, %dK)", active ? "on" : "off", mode,
			s->config.night_light_temp);
}

static int night_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (s)
		nightlight_apply(s);
	return 0;
}

void nightlight_update_geometry(struct polaris_server *s) {
	if (!s || !s->night_rect || !s->output_layout)
		return;
	struct wlr_box lb = {0};
	wlr_output_layout_get_box(s->output_layout, NULL, &lb);
	if (lb.width < 1 || lb.height < 1) {
		lb.x = 0;
		lb.y = 0;
		lb.width = 1280;
		lb.height = 800;
	}
	wlr_scene_rect_set_size(s->night_rect, lb.width, lb.height);
	wlr_scene_node_set_position(&s->night_rect->node, lb.x, lb.y);
}

/* Screenshots normally skip the tint so captures match the untinted scene.
 * Setting POLARIS_SCREENSHOT_TINT=1 keeps the overlay (used by tests and by
 * anyone who wants a capture that looks like the screen at night). */
bool nightlight_capture_hide(struct polaris_server *s) {
	if (!s || !s->night_rect || !s->night_rect->node.enabled)
		return false;
	const char *keep = getenv("POLARIS_SCREENSHOT_TINT");
	if (keep && *keep)
		return false;
	wlr_scene_node_set_enabled(&s->night_rect->node, false);
	return true;
}

void nightlight_capture_restore(struct polaris_server *s, bool hidden) {
	if (s && hidden && s->night_rect)
		wlr_scene_node_set_enabled(&s->night_rect->node, true);
}

void nightlight_init(struct polaris_server *s) {
	if (!s || !s->scene)
		return;
	if (!s->night_rect) {
		/* Created after the layer trees, so it is the topmost node in the
		 * scene (above overlay popups, menus, OSD and the area overlay). */
		float clear[4] = {0, 0, 0, 0};
		s->night_rect = wlr_scene_rect_create(&s->scene->tree, 1280, 800, clear);
		if (s->night_rect) {
			wlr_scene_node_set_enabled(&s->night_rect->node, false);
		} else {
			LOG_WARN("night light overlay unavailable");
		}
	}
	if (!s->night_timer && s->loop)
		s->night_timer = wl_event_loop_add_timer(s->loop, night_timer_cb, s);
	nightlight_apply(s);
}