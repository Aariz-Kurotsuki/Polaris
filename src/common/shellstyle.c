#include "shellstyle.h"
#include "config.h"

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

bool pshell_style_fill(const struct pshell_style *st, struct pglass *backdrop,
		cairo_t *cr, double gx, double gy, double local_scale, uint32_t tint,
		bool backdrop_ok) {
	if (!cr)
		return false;
	if (!st) {
		shell_source_rgba(cr, tint, 1.0);
		cairo_paint(cr);
		return false;
	}
	bool glass_on = st->glass && backdrop_ok;
	if (glass_on && pglass_gpu_enabled()) {
		/* SceneFX blur draws the backdrop; paint only the tint. */
		shell_source_rgba(cr, tint, st->glass_alpha);
		cairo_paint(cr);
		return true;
	}
	if (glass_on && backdrop && backdrop->ok) {
		pglass_paint(backdrop, cr, gx, gy, local_scale);
		shell_source_rgba(cr, tint, st->glass_alpha);
		cairo_paint(cr);
		return true;
	}
	/* No glass: a flat theme tint at the resolved taskbar opacity (which
	 * applies in every background mode, including opaque). */
	shell_source_rgba(cr, tint, st->opacity);
	cairo_paint(cr);
	return false;
}
