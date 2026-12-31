#include "shellstyle.h"
#include "config.h"
#include "theme.h"
#include "water.h"

#include <math.h>
#include <string.h>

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
	return pshell_flow_active(cfg) && cfg->animations && !cfg->reduced_motion;
}

double pshell_flow_time(const struct pconfig *cfg) {
	return pshell_flow_animating(cfg) ? pwater_now() : 0.0;
}

bool pshell_style_fill_water(const struct pshell_style *st, struct pglass *backdrop,
		cairo_t *cr, double gx, double gy, double local_scale, uint32_t tint,
		bool backdrop_ok, const struct pconfig *cfg, const struct ptheme *theme,
		double time_sec) {
	bool water = pshell_flow_active(cfg) && theme != NULL;
	return shell_fill_impl(st, backdrop, cr, gx, gy, local_scale, tint,
		backdrop_ok, water, theme, time_sec);
}
