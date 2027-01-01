#include "shellstyle.h"
#include "config.h"
#include "theme.h"
#include "water.h"

#include <math.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <dirent.h>
#include "util.h"

enum pshell_bg_mode pshell_bg_parse(const char *value) {
	if (value && strcmp(value, "opaque") == 0)
		return PSHELL_BG_OPAQUE;
	if (value && strcmp(value, "translucent") == 0)
		return PSHELL_BG_TRANSLUCENT;
	return PSHELL_BG_DEFAULT;
}

void pshell_style_resolve(struct pshell_style *out, const char *background,
		int bar_opacity, bool glass, bool bar_blur, int glass_strength,
		double local_base) {
	if (!out)
		return;
	if (!isfinite(local_base) || local_base < 0.0)
		local_base = 0.0;
	if (local_base > 1.0)
		local_base = 1.0;
	double op = (double)bar_opacity / 100.0;
	if (!isfinite(op) || op < 0.0)
		op = 0.0;
	if (op > 1.0)
		op = 1.0;

	struct pshell_style st;
	memset(&st, 0, sizeof(st));
	st.background = pshell_bg_parse(background);
	st.opaque = st.background == PSHELL_BG_OPAQUE;
	st.translucent = st.background == PSHELL_BG_TRANSLUCENT;

	if (st.translucent && op > 0.55)
		op = 0.55;
	/* bar_opacity always decides the fill; "opaque" only means no backdrop
	 * blur, so the opacity slider keeps working in every background mode. */
	st.opacity = op;
	st.tint = local_base * op;
	if (st.translucent && st.tint > 0.42)
		st.tint = 0.42;
	st.glass = !st.opaque && glass && bar_blur;
	st.glass_alpha = pglass_tint_alpha(st.tint, glass_strength);
	*out = st;
}

void pshell_style_resolve_config(struct pshell_style *out, const struct pconfig *cfg,
		double local_base) {
	if (!out)
		return;
	if (!cfg) {
		pshell_style_resolve(out, "default", 78, true, true, 50, local_base);
		return;
	}
	pshell_style_resolve(out, cfg->shell_background, cfg->shell_opacity,
		cfg->shell_glass, cfg->shell_blur, cfg->shell_glass_strength, local_base);
}

bool pshell_config_blur(const struct pconfig *cfg) {
	if (!cfg || !cfg->shell_glass || !cfg->shell_blur)
		return false;
	return pshell_bg_parse(cfg->shell_background) != PSHELL_BG_OPAQUE;
}

static void shell_source_rgba(cairo_t *cr, uint32_t tint, double alpha) {
	double r = (double)((tint >> 24) & 0xff) / 255.0;
	double g = (double)((tint >> 16) & 0xff) / 255.0;
	double b = (double)((tint >> 8) & 0xff) / 255.0;
	double a = (double)(tint & 0xff) / 255.0;
	if (alpha < 0.0)
		alpha = 0.0;
	if (alpha > 1.0)
		alpha = 1.0;
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void shell_paint_tint(cairo_t *cr, uint32_t tint, double alpha,
		bool water, const struct ptheme *theme, double time_sec) {
	if (water && theme) {
		double r = (double)((tint >> 24) & 0xff) / 255.0;
		double g = (double)((tint >> 16) & 0xff) / 255.0;
		double b = (double)((tint >> 8) & 0xff) / 255.0;
		double ta = (double)(tint & 0xff) / 255.0;
		bool dark = (0.299 * r + 0.587 * g + 0.114 * b) < 0.4;
		if (pwater_paint(cr, tint, theme->accent, alpha * ta, time_sec, dark))
			return;
	}
	shell_source_rgba(cr, tint, alpha);
	cairo_paint(cr);
}

static bool shell_fill_impl(const struct pshell_style *st, struct pglass *backdrop,
		cairo_t *cr, double gx, double gy, double local_scale, uint32_t tint,
		bool backdrop_ok, bool water, const struct ptheme *theme, double time_sec) {
	if (!cr)
		return false;
	if (!st) {
		shell_paint_tint(cr, tint, 1.0, water, theme, time_sec);
		return false;
	}
	bool glass_on = st->glass && backdrop_ok;
	if (glass_on && pglass_gpu_enabled()) {
		/* SceneFX blur draws the backdrop; paint only the tint. */
		shell_paint_tint(cr, tint, st->glass_alpha, water, theme, time_sec);
		return true;
	}
	if (glass_on && backdrop && backdrop->ok) {
		pglass_paint(backdrop, cr, gx, gy, local_scale);
		shell_paint_tint(cr, tint, st->glass_alpha, water, theme, time_sec);
		return true;
	}
	/* No glass: a flat theme tint at the resolved taskbar opacity (which
	 * applies in every background mode, including opaque). */
	shell_paint_tint(cr, tint, st->opacity, water, theme, time_sec);
	return false;
}

bool pshell_style_fill(const struct pshell_style *st, struct pglass *backdrop,
		cairo_t *cr, double gx, double gy, double local_scale, uint32_t tint,
		bool backdrop_ok) {
	return shell_fill_impl(st, backdrop, cr, gx, gy, local_scale, tint,
		backdrop_ok, false, NULL, 0.0);
}

bool pshell_flow_active(const struct pconfig *cfg) {
	return cfg ? cfg->shell_flow : false;
}

bool pshell_flow_animating(const struct pconfig *cfg) {
	if (!pshell_flow_active(cfg) || !cfg->animations || cfg->reduced_motion)
		return false;
	return !pshell_flow_low_battery();
}

bool pshell_flow_animating_for(bool flow_on) {
	if (!flow_on)
		return false;
	return !pshell_flow_low_battery();
}

/* Low battery = a Battery supply discharging at <=15%. Mains/USB online
 * does not override a Discharging status. Cheap tiny sysfs reads; the
 * POLARIS_SYSFS override keeps tests hermetic. */
bool pshell_flow_low_battery(void) {
	const char *root = getenv("POLARIS_SYSFS");
	if (!root || !*root)
		root = "/sys";
	char dirpath[1024];
	snprintf(dirpath, sizeof(dirpath), "%s/class/power_supply", root);
	DIR *dir = opendir(dirpath);
	if (!dir)
		return false;
	bool low = false;
	struct dirent *de;
	while ((de = readdir(dir)) != NULL) {
		if (de->d_name[0] == '.')
			continue;
		char typepath[1200], type[32] = "";
		snprintf(typepath, sizeof(typepath), "%s/%.63s/type", dirpath, de->d_name);
		char *tdata = read_file(typepath, 64, NULL);
		if (!tdata)
			continue;
		snprintf(type, sizeof(type), "%s", tdata);
		free(tdata);
		char *nl = strchr(type, '\n');
		if (nl) *nl = 0;
		if (strcmp(type, "Battery") != 0)
			continue;
		char cappath[1200];
		snprintf(cappath, sizeof(cappath), "%s/%.63s/capacity", dirpath, de->d_name);
		char *cdata = read_file(cappath, 64, NULL);
		if (!cdata)
			continue;
		long pct = strtol(cdata, NULL, 10);
		free(cdata);
		char statpath[1200];
		snprintf(statpath, sizeof(statpath), "%s/%.63s/status", dirpath, de->d_name);
		char *sdata = read_file(statpath, 64, NULL);
		char status[32] = "";
		if (sdata) {
			snprintf(status, sizeof(status), "%s", sdata);
			free(sdata);
			char *snl = strchr(status, '\n');
			if (snl) *snl = 0;
		}
		if (pct <= 15 && pct >= 0 && strcmp(status, "Discharging") == 0) {
			low = true;
			break;
		}
	}
	closedir(dir);
	return low;
}

/* Accumulated ink time. Callers invoke pshell_flow_time() when drawing a
 * visible surface, which keeps updates visibility-gated: elapsed time is
 * credited between calls, capped so a hidden gap cannot jump the fill and
 * a low-battery pause does not bank time. */
static double g_flow_accum_sec;
static double g_flow_last_wall_sec;

static double flow_advance(bool animating) {
	double now = pwater_now();
	if (!animating) {
		g_flow_last_wall_sec = now;
		return g_flow_accum_sec;
	}
	if (g_flow_last_wall_sec > 0.0 && now > g_flow_last_wall_sec) {
		double dt = now - g_flow_last_wall_sec;
		if (dt > 10.0)
			dt = 10.0;
		g_flow_accum_sec += dt;
	}
	g_flow_last_wall_sec = now;
	return g_flow_accum_sec;
}

double pshell_flow_time(const struct pconfig *cfg) {
	return flow_advance(pshell_flow_animating(cfg));
}

bool pshell_flow_tick(const struct pconfig *cfg, bool suspended) {
	static double last_tick_sec;
	if (suspended || !pshell_flow_animating(cfg))
		return false;
	double now = pwater_now();
	if (last_tick_sec > 0.0 && now - last_tick_sec < (double)PSHELL_FLOW_FRAME_MS / 1000.0)
		return false;
	last_tick_sec = now;
	return true;
}

double pshell_flow_time_for(bool flow_on) {
	return flow_advance(pshell_flow_animating_for(flow_on));
}

bool pshell_style_fill_water(const struct pshell_style *st, struct pglass *backdrop,
		cairo_t *cr, double gx, double gy, double local_scale, uint32_t tint,
		bool backdrop_ok, const struct pconfig *cfg, const struct ptheme *theme,
		double time_sec) {
	bool water = pshell_flow_active(cfg) && theme != NULL;
	return shell_fill_impl(st, backdrop, cr, gx, gy, local_scale, tint,
		backdrop_ok, water, theme, time_sec);
}
