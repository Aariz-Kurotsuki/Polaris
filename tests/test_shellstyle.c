#include "test.h"
#include "shellstyle.h"
#include "config.h"
#include "theme.h"
#include "water.h"

#include <math.h>
#include <cairo.h>

static void check_near(double got, double want, double eps) {
	if (!(fabs(got - want) <= eps)) {
		fprintf(stderr, "FAIL near: got %.6f want %.6f\n", got, want);
		g_failures++;
	}
}

static int pixel_alpha(const struct pshell_style *st, uint32_t tint) {
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 4, 4);
	cairo_t *cr = cairo_create(surf);
	pshell_style_fill(st, NULL, cr, 0, 0, 1.0, tint, false);
	cairo_destroy(cr);
	cairo_surface_flush(surf);
	unsigned char *px = cairo_image_surface_get_data(surf);
	int alpha = px[3];
	cairo_surface_destroy(surf);
	return alpha;
}

struct wimg {
	int w, h;
	unsigned char *px;
};

static struct wimg render_water(const struct pshell_style *st, uint32_t tint,
		const struct pconfig *cfg, const struct ptheme *theme, double t, int w, int h) {
	struct wimg img;
	img.w = w;
	img.h = h;
	img.px = NULL;
	cairo_surface_t *surf = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, w, h);
	cairo_t *cr = cairo_create(surf);
	pshell_style_fill_water(st, NULL, cr, 0, 0, 1.0, tint, false, cfg, theme, t);
	cairo_destroy(cr);
	cairo_surface_flush(surf);
	int stride = cairo_image_surface_get_stride(surf);
	unsigned char *src = cairo_image_surface_get_data(surf);
	if (src) {
		img.px = malloc((size_t)stride * (size_t)h);
		if (img.px)
			memcpy(img.px, src, (size_t)stride * (size_t)h);
	}
	cairo_surface_destroy(surf);
	return img;
}

int main(void) {
	CHECK(pshell_bg_parse("opaque") == PSHELL_BG_OPAQUE);
	CHECK(pshell_bg_parse("translucent") == PSHELL_BG_TRANSLUCENT);
	CHECK(pshell_bg_parse("default") == PSHELL_BG_DEFAULT);
	CHECK(pshell_bg_parse("adaptive") == PSHELL_BG_DEFAULT);
	CHECK(pshell_bg_parse(NULL) == PSHELL_BG_DEFAULT);
	CHECK(pshell_bg_parse("bogus") == PSHELL_BG_DEFAULT);

	struct pshell_style st;
	/* Default: local tint scaled by taskbar opacity, glass needs both switches. */
	pshell_style_resolve(&st, "default", 78, true, true, 50, 0.74);
	CHECK(st.background == PSHELL_BG_DEFAULT && !st.opaque && !st.translucent);
	check_near(st.opacity, 0.78, 1e-9);
	check_near(st.tint, 0.74 * 0.78, 1e-9);
	check_near(st.glass_alpha, 0.74 * 0.78, 1e-9);
	CHECK(st.glass);

	/* Glass strength maps the resolved tint: 0 = solid tint, 100 = half alpha. */
	pshell_style_resolve(&st, "default", 78, true, true, 0, 0.74);
	check_near(st.glass_alpha, 1.0, 1e-9);
	CHECK(st.glass);
	pshell_style_resolve(&st, "default", 78, true, true, 100, 0.74);
	check_near(st.glass_alpha, 0.74 * 0.78 * 0.5, 1e-9);

	/* Glass off or blur off: flat fill still follows taskbar opacity. */
	pshell_style_resolve(&st, "default", 78, false, true, 50, 0.72);
	CHECK(!st.glass);
	check_near(st.opacity, 0.78, 1e-9);
	pshell_style_resolve(&st, "default", 78, true, false, 50, 0.72);
	CHECK(!st.glass);
	check_near(st.opacity, 0.78, 1e-9);

	/* Opaque: no backdrop blur, but bar_opacity still controls the fill. */
	pshell_style_resolve(&st, "opaque", 30, true, true, 50, 0.74);
	CHECK(st.opaque && !st.translucent && !st.glass);
	check_near(st.opacity, 0.30, 1e-9);
	check_near(st.tint, 0.74 * 0.30, 1e-9);
	pshell_style_resolve(&st, "opaque", 100, true, true, 50, 0.74);
	CHECK(st.opaque && !st.glass);
	check_near(st.opacity, 1.0, 1e-9);
	check_near(st.tint, 0.74, 1e-9);

	/* Translucent: opacity capped at 0.55, tint capped at 0.42. */
	pshell_style_resolve(&st, "translucent", 90, true, true, 50, 0.74);
	CHECK(st.translucent && st.glass);
	check_near(st.opacity, 0.55, 1e-9);
	check_near(st.tint, 0.74 * 0.55, 1e-9);
	pshell_style_resolve(&st, "translucent", 90, true, true, 50, 0.90);
	check_near(st.opacity, 0.55, 1e-9);
	check_near(st.tint, 0.42, 1e-9);
	/* Lower taskbar opacity still lowers a translucent surface. */
	pshell_style_resolve(&st, "translucent", 30, true, true, 50, 0.74);
	check_near(st.opacity, 0.30, 1e-9);
	check_near(st.tint, 0.74 * 0.30, 1e-9);
	pshell_style_resolve(&st, "translucent", 90, false, false, 50, 0.74);
	CHECK(!st.glass);
	check_near(st.opacity, 0.55, 1e-9);

	/* Clamping and malformed inputs. */
	pshell_style_resolve(&st, "default", 250, true, true, 50, 2.0);
	check_near(st.opacity, 1.0, 1e-9);
	check_near(st.tint, 1.0, 1e-9);
	pshell_style_resolve(&st, "default", -20, true, true, 50, -1.0);
	check_near(st.opacity, 0.0, 1e-9);
	check_near(st.tint, 0.0, 1e-9);
	pshell_style_resolve(&st, "default", 78, true, true, 500, -0.5);
	check_near(st.tint, 0.0, 1e-9);
	pshell_style_resolve(NULL, "default", 78, true, true, 50, 0.74);

	/* Flat fallback alpha: opaque follows bar_opacity (20% ~51, 100 = 255),
	 * default 50% ~128, translucent cap. */
	pshell_style_resolve(&st, "opaque", 20, false, false, 50, 0.74);
	int o20 = pixel_alpha(&st, 0x112233ff);
	CHECK(o20 >= 50 && o20 <= 52);
	pshell_style_resolve(&st, "opaque", 100, false, false, 50, 0.74);
	CHECK(pixel_alpha(&st, 0x112233ff) == 255);
	pshell_style_resolve(&st, "default", 50, false, false, 50, 0.74);
	int a50 = pixel_alpha(&st, 0x112233ff);
	CHECK(a50 >= 127 && a50 <= 128);
	pshell_style_resolve(&st, "translucent", 100, false, false, 50, 0.74);
	int a55 = pixel_alpha(&st, 0x112233ff);
	CHECK(a55 >= 139 && a55 <= 141);
	pshell_style_resolve(&st, "default", 78, true, true, 50, 0.74);
	/* No backdrop passed: must still paint a flat card, not vanish. */
	int a78 = pixel_alpha(&st, 0x112233ff);
	CHECK(a78 >= 198 && a78 <= 200);

	/* Shell config resolver: reads only shell_* keys, never the window glass
	 * or legacy taskbar look; window blur switches stay untouched. */
	struct pconfig cfg;
	pconfig_defaults(&cfg);
	CHECK(pshell_config_blur(&cfg));
	snprintf(cfg.bar_background, sizeof(cfg.bar_background), "opaque");
	cfg.bar_opacity = 10;
	cfg.glass = false;
	cfg.bar_blur = false;
	cfg.glass_strength = 100;
	snprintf(cfg.shell_background, sizeof(cfg.shell_background), "default");
	cfg.shell_opacity = 78;
	cfg.shell_glass = true;
	cfg.shell_blur = true;
	cfg.shell_glass_strength = 50;
	CHECK(pshell_config_blur(&cfg));
	pshell_style_resolve_config(&st, &cfg, 0.74);
	CHECK(st.glass && st.background == PSHELL_BG_DEFAULT);
	check_near(st.opacity, 0.78, 1e-9);
	check_near(st.tint, 0.74 * 0.78, 1e-9);
	check_near(st.glass_alpha, 0.74 * 0.78, 1e-9);
	CHECK(cfg.glass == false && cfg.bar_blur == false); /* window look untouched */
	/* Shell glass off: shell blur is off even when window glass/blur are on. */
	cfg.shell_glass = false;
	cfg.glass = true;
	cfg.bar_blur = true;
	CHECK(!pshell_config_blur(&cfg));
	pshell_style_resolve_config(&st, &cfg, 0.72);
	CHECK(!st.glass);
	/* Shell blur off also disables shell backdrop blur. */
	cfg.shell_glass = true;
	cfg.shell_blur = false;
	CHECK(!pshell_config_blur(&cfg));
	/* Opaque shell background disables shell backdrop blur. */
	cfg.shell_blur = true;
	snprintf(cfg.shell_background, sizeof(cfg.shell_background), "opaque");
	CHECK(!pshell_config_blur(&cfg));
	pshell_style_resolve_config(&st, &cfg, 0.72);
	CHECK(st.opaque && !st.glass);
	/* Translucent shell background keeps backdrop blur on. */
	snprintf(cfg.shell_background, sizeof(cfg.shell_background), "translucent");
	cfg.shell_opacity = 90;
	CHECK(pshell_config_blur(&cfg));
	pshell_style_resolve_config(&st, &cfg, 0.74);
	CHECK(st.translucent && st.glass);
	check_near(st.opacity, 0.55, 1e-9);
	/* Missing config uses safe shell defaults. */
	pshell_style_resolve_config(&st, NULL, 0.74);
	CHECK(st.glass);
	check_near(st.opacity, 0.78, 1e-9);
	CHECK(!pshell_config_blur(NULL));

	/* ---- water flow -------------------------------------------------- */
	struct ptheme th;
	ptheme_defaults(&th);
	th.accent = 0x3d8bfdff;
	pconfig_defaults(&cfg);
	CHECK(pshell_flow_active(&cfg) && pshell_flow_animating(&cfg));
	/* Accumulated ink time starts at 0 (half full), grows between calls while
	 * animating, and freezes (same value returned) when paused. */
	{
		double t0 = pshell_flow_time(&cfg);
		double t1 = pshell_flow_time(&cfg);
		CHECK(t0 >= 0.0 && t1 >= t0);
		cfg.shell_flow = false;
		CHECK(!pshell_flow_active(&cfg) && !pshell_flow_animating(&cfg));
		CHECK(pshell_flow_time(&cfg) == t1);
		cfg.shell_flow = true;
		cfg.animations = false;
		CHECK(pshell_flow_active(&cfg) && !pshell_flow_animating(&cfg));
		CHECK(pshell_flow_time(&cfg) == t1);
		cfg.animations = true;
		cfg.reduced_motion = true;
		CHECK(!pshell_flow_animating(&cfg) && pshell_flow_time(&cfg) == t1);
		cfg.reduced_motion = false;
	}
	CHECK(!pshell_flow_active(NULL) && !pshell_flow_animating(NULL));

	/* Flow off must paint exactly the old flat tint. */
	cfg.shell_flow = false;
	pshell_style_resolve(&st, "default", 78, false, false, 50, 0.74);
	struct wimg flat = render_water(&st, 0x112233ff, &cfg, &th, 0.0, 48, 24);
	struct wimg off = render_water(&st, 0x112233ff, &cfg, &th, 12.0, 48, 24);
	CHECK(flat.px && off.px);
	if (flat.px && off.px) {
		CHECK(memcmp(flat.px, off.px, (size_t)48 * 24 * 4) == 0);
		CHECK(flat.px[3] >= 198 && flat.px[3] <= 200);
	}
	free(flat.px);
	free(off.px);

	/* Flow on: static at t=0, moves with time, keeps the alpha budget in
	 * every background mode (opaque at 100 = fully solid, translucent <= 55%). */
	cfg.shell_flow = true;
	pshell_style_resolve(&st, "default", 50, false, false, 50, 0.74);
	struct wimg w0 = render_water(&st, 0x112233ff, &cfg, &th, 0.0, 64, 32);
	struct wimg w0b = render_water(&st, 0x112233ff, &cfg, &th, 0.0, 64, 32);
	struct wimg w4 = render_water(&st, 0x112233ff, &cfg, &th, 4.0, 64, 32);
	CHECK(w0.px && w0b.px && w4.px);
	if (w0.px && w0b.px && w4.px) {
		CHECK(memcmp(w0.px, w0b.px, (size_t)64 * 32 * 4) == 0);
		CHECK(memcmp(w0.px, w4.px, (size_t)64 * 32 * 4) != 0);
		CHECK(w0.px[3] >= 127 && w0.px[3] <= 128);
	}
	free(w0.px);
	free(w0b.px);
	free(w4.px);

	struct wimg wo = render_water(&st, 0x112233ff, &cfg, &th, 0.0, 16, 16);
	free(wo.px);
	pshell_style_resolve(&st, "opaque", 100, true, true, 50, 0.74);
	wo = render_water(&st, 0x112233ff, &cfg, &th, 0.0, 16, 16);
	CHECK(wo.px && wo.px[3] == 255);
	free(wo.px);
	pshell_style_resolve(&st, "translucent", 100, false, false, 50, 0.74);
	wo = render_water(&st, 0x112233ff, &cfg, &th, 0.0, 16, 16);
	CHECK(wo.px && wo.px[3] >= 139 && wo.px[3] <= 141);
	free(wo.px);

	/* Direct renderer sanity: degenerate inputs are refused, alpha respected. */
	cairo_surface_t *s2 = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
	cairo_t *cr2 = cairo_create(s2);
	CHECK(!pwater_paint(NULL, 0x112233ff, 0x3d8bfdff, 0.5, 0.0, true));
	CHECK(!pwater_paint(cr2, 0x112233ff, 0x3d8bfdff, 0.0, 0.0, true));
	CHECK(!pwater_paint(cr2, 0x112233ff, 0x3d8bfdff, NAN, 0.0, true));
	CHECK(pwater_paint(cr2, 0x112233ff, 0x3d8bfdff, 0.5, 1.0, false));
	cairo_destroy(cr2);
	cairo_surface_destroy(s2);

	/* Ink fill curve: half full at 0, rising, approaching 1 over hours. */
	CHECK(pwater_fill_fraction(0.0) > 0.49 && pwater_fill_fraction(0.0) < 0.51);
	CHECK(pwater_fill_fraction(60.0) > pwater_fill_fraction(0.0));
	CHECK(pwater_fill_fraction(3600.0) > 0.80 && pwater_fill_fraction(3600.0) < 0.86);
	CHECK(pwater_fill_fraction(36000.0) > 0.99);
	CHECK(pwater_fill_fraction(-5.0) == pwater_fill_fraction(0.0));
	/* Low battery helper is hermetic: no battery in fake sysfs = false. */
	CHECK(!pshell_flow_low_battery());

	TEST_MAIN_END();
}
