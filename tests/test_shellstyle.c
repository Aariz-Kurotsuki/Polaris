#include "test.h"
#include "shellstyle.h"
#include "config.h"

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

	TEST_MAIN_END();
}
