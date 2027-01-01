#include "test.h"
#include "config.h"
#include "theme.h"
#include "util.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static double t_lin(double c) {
	return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
static double t_lum(uint32_t c) {
	return 0.2126 * t_lin((double)((c >> 24) & 0xff) / 255.0) +
		0.7152 * t_lin((double)((c >> 16) & 0xff) / 255.0) +
		0.0722 * t_lin((double)((c >> 8) & 0xff) / 255.0);
}
static double t_contrast(uint32_t a, uint32_t b) {
	double x = t_lum(a), y = t_lum(b);
	if (x < y) { double t = x; x = y; y = t; }
	return (x + 0.05) / (y + 0.05);
}
/* Writes a 96x64 PNG: solid colour with a vivid vertical band at x 32..63. */
static bool write_wall_png(const char *path, double r, double g, double b,
		double vr, double vg, double vb) {
	cairo_surface_t *img = cairo_image_surface_create(CAIRO_FORMAT_ARGB32,
		96, 64);
	if (cairo_surface_status(img) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(img);
		return false;
	}
	cairo_t *cr = cairo_create(img);
	cairo_set_source_rgb(cr, r, g, b);
	cairo_paint(cr);
	cairo_set_source_rgb(cr, vr, vg, vb);
	cairo_rectangle(cr, 32, 0, 32, 64);
	cairo_fill(cr);
	cairo_destroy(cr);
	cairo_status_t st = cairo_surface_write_to_png(img, path);
	cairo_surface_destroy(img);
	return st == CAIRO_STATUS_SUCCESS;
}

int main(void) {
	/* Built-in palettes ("pellets") in display order. */
	CHECK(ptheme_palette_count() == 7);
	CHECK(ptheme_palette_name(-1) == NULL);
	CHECK(ptheme_palette_name(999) == NULL);
	CHECK(ptheme_palette_label(-1) == NULL);
	CHECK(ptheme_palette_label(999) == NULL);
	static const char *const pnames[] = { "default", "cobalt", "bloom", "ember", "moss", "deepblack", "deepred" };
	static const char *const plabels[] = { "Default", "Cobalt", "Bloom", "Ember", "Moss", "Deep Black", "Deep Red" };
	for (int i = 0; i < 7; i++) {
		CHECK_STR(ptheme_palette_name(i), pnames[i]);
		CHECK_STR(ptheme_palette_label(i), plabels[i]);
	}

	/* Isolated config/state dirs. */
	char tmpl[] = "/tmp/polaris-theme-XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	if (!dir)
		return 1;
	CHECK(setenv("XDG_CONFIG_HOME", dir, 1) == 0);
	CHECK(setenv("XDG_STATE_HOME", dir, 1) == 0);
	unsetenv("POLARIS_SYSTEM_APPEARANCE");

	/* Defaults are the Black base. */
	struct ptheme a, b;
	ptheme_defaults(&a);
	CHECK_STR(a.name, "black");
	CHECK(a.bg == 0x0e1014ff);
	CHECK(a.bg_alt == 0x171a21ff);
	CHECK(a.fg == 0xeef0f4ff);
	CHECK(a.fg_dim == 0x949badff);
	CHECK(a.accent == 0x7aa2f7ff);
	CHECK(a.urgent == 0xf7768eff);
	CHECK(a.border == 0x262b36ff);
	CHECK(a.selection == 0x232d45ff);

	/* Bases. */
	CHECK(ptheme_base(&b, "white"));
	CHECK_STR(b.name, "white");
	CHECK(b.bg == 0xf6f7f9ff && b.fg == 0x1d2129ff && b.accent == 0x2f6fedff);
	CHECK(ptheme_base(&b, "Black"));
	CHECK_STR(b.name, "black");
	CHECK(b.bg == 0x0e1014ff);
	CHECK(ptheme_base(&b, "nope") == false);

	/* System: no env, no hint -> Black. */
	CHECK_STR(ptheme_system_base(), "black");
	CHECK(ptheme_base(&b, "system"));
	CHECK(b.bg == 0x0e1014ff);
	/* State hint light -> White. */
	CHECK(ptheme_set_system_appearance("light"));
	CHECK_STR(ptheme_system_base(), "white");
	CHECK(ptheme_base(&b, "system"));
	CHECK_STR(b.name, "white");
	CHECK(b.bg == 0xf6f7f9ff);
	/* dark hint overrides env light; env wins when valid. */
	CHECK(ptheme_set_system_appearance("dark"));
	CHECK_STR(ptheme_system_base(), "black");
	CHECK(setenv("POLARIS_SYSTEM_APPEARANCE", "light", 1) == 0);
	CHECK_STR(ptheme_system_base(), "white");
	CHECK(setenv("POLARIS_SYSTEM_APPEARANCE", "dark", 1) == 0);
	CHECK_STR(ptheme_system_base(), "black");
	CHECK(setenv("POLARIS_SYSTEM_APPEARANCE", "bogus", 1) == 0);
	/* Bogus env falls through to the state hint ("dark"). */
	CHECK_STR(ptheme_system_base(), "black");
	unsetenv("POLARIS_SYSTEM_APPEARANCE");
	CHECK(ptheme_set_system_appearance("light"));
	CHECK(ptheme_set_system_appearance("bogus") == false);
	CHECK(ptheme_set_system_appearance(NULL) == false);

	/* ptheme_config_dark. */
	struct pconfig cfg;
	pconfig_defaults(&cfg);
	CHECK_STR(cfg.theme, "system");
	CHECK_STR(cfg.palette, "default");
	CHECK(ptheme_config_dark(&cfg) == false); /* system + light hint */
	snprintf(cfg.theme, sizeof(cfg.theme), "white");
	CHECK(ptheme_config_dark(&cfg) == false);
	snprintf(cfg.theme, sizeof(cfg.theme), "black");
	CHECK(ptheme_config_dark(&cfg) == true);

	/* Palettes: default follows the base, presets have light and dark sets. */
	CHECK(ptheme_palette_apply(&b, "default", false));
	CHECK(b.bg == 0xf6f7f9ff);
	CHECK(ptheme_palette_apply(&b, "default", true));
	CHECK(b.bg == 0x0e1014ff);
	CHECK(ptheme_palette_apply(&b, "cobalt", false));
	CHECK(b.bg == 0xf7f9fdff && b.fg == 0x142033ff && b.accent == 0x1b4ed8ff &&
	      b.urgent == 0xd6334fff && b.selection == 0xd3e2fcff);
	CHECK(ptheme_palette_apply(&b, "cobalt", true));
	CHECK(b.bg == 0x0a1424ff && b.bg_alt == 0x11223aff && b.fg == 0xe8f1ffff &&
	      b.fg_dim == 0x8ba6c9ff && b.accent == 0x3d8bfdff && b.urgent == 0xff6b81ff &&
	      b.border == 0x1f3a5fff && b.selection == 0x1b3f6eff);
	CHECK(ptheme_palette_apply(&b, "bloom", true));
	CHECK(b.bg == 0x1a151fff && b.accent == 0xf472b6ff);
	CHECK(ptheme_palette_apply(&b, "bloom", false));
	CHECK(b.bg == 0xfdf7fdff && b.accent == 0xdb2777ff);
	CHECK(ptheme_palette_apply(&b, "ember", false));
	CHECK(b.bg == 0xfdf9f4ff && b.accent == 0xd97706ff);
	CHECK(ptheme_palette_apply(&b, "ember", true));
	CHECK(b.bg == 0x17130eff && b.accent == 0xf59e0bff);
	CHECK(ptheme_palette_apply(&b, "moss", false));
	CHECK(b.bg == 0xf6faf5ff && b.accent == 0x16803cff);
	CHECK(ptheme_palette_apply(&b, "moss", true));
	CHECK(b.bg == 0x0d1510ff && b.accent == 0x4ade80ff);
	CHECK(ptheme_palette_apply(&b, "deepblack", true));
	CHECK(b.bg == 0x000000ff && b.bg_alt == 0x0b0b0bff && b.fg == 0xf5f5f5ff &&
	      b.fg_dim == 0x9b9b9bff && b.accent == 0xf5f5f5ff && b.urgent == 0xff4d4dff &&
	      b.border == 0x1e1e1eff && b.selection == 0x242424ff);
	CHECK(ptheme_palette_apply(&b, "deepblack", false));
	CHECK(b.bg == 0xf2f2f2ff && b.fg == 0x0a0a0aff && b.accent == 0x111111ff);
	CHECK(ptheme_palette_apply(&b, "deepred", true));
	CHECK(b.bg == 0x110505ff && b.bg_alt == 0x1a0808ff && b.fg == 0xf6ebebff &&
	      b.fg_dim == 0xb59a9aff && b.accent == 0xd9363eff && b.urgent == 0xff7a7aff &&
	      b.border == 0x3d1414ff && b.selection == 0x380808ff);
	CHECK(ptheme_palette_apply(&b, "deepred", false));
	CHECK(b.bg == 0xfdf6f6ff && b.bg_alt == 0xf5e4e4ff && b.fg == 0x2b0e0eff &&
	      b.fg_dim == 0x7d5656ff && b.accent == 0xa8181fff && b.urgent == 0xc62828ff &&
	      b.border == 0xe8c7c7ff && b.selection == 0xf3d2d2ff);
	CHECK(ptheme_palette_apply(&b, "DeepRed", true) && b.selection == 0x380808ff);
	CHECK(ptheme_palette_apply(&b, "Cobalt", true) && b.bg == 0x0a1424ff);
	CHECK(ptheme_palette_apply(&b, "unknown", true) == false);
	CHECK(ptheme_palette_apply(NULL, "cobalt", true) == false);

	/* Low-level ptheme_load: bases, palettes (dark variant), files. */
	CHECK(ptheme_load(&b, "white") && b.bg == 0xf6f7f9ff);
	CHECK(ptheme_load(&b, "black") && b.bg == 0x0e1014ff);
	CHECK(ptheme_load(&b, "system"));
	CHECK_STR(b.name, "white"); /* hint light */
	CHECK(ptheme_load(&b, "cobalt") && b.bg == 0x0a1424ff);
	CHECK_STR(b.name, "cobalt");
	CHECK(ptheme_load(&b, "Cobalt") && b.bg == 0x0a1424ff);
	CHECK(ptheme_load(&b, "default") && b.bg == 0x0e1014ff);
	CHECK(ptheme_load(&b, "") && b.bg == 0x0e1014ff);
	CHECK(ptheme_load(&b, NULL) && b.bg == 0x0e1014ff);
	ptheme_defaults(&b);
	CHECK(ptheme_load(&b, "does-not-exist") == false);
	CHECK(b.bg == 0x0e1014ff); /* untouched on miss */

	/* ptheme_load_config combinations. */
	snprintf(cfg.theme, sizeof(cfg.theme), "white");
	snprintf(cfg.palette, sizeof(cfg.palette), "default");
	ptheme_load_config(&b, &cfg);
	CHECK_STR(b.name, "white");
	CHECK(b.bg == 0xf6f7f9ff);
	snprintf(cfg.theme, sizeof(cfg.theme), "black");
	ptheme_load_config(&b, &cfg);
	CHECK_STR(b.name, "black");
	CHECK(b.bg == 0x0e1014ff);
	snprintf(cfg.palette, sizeof(cfg.palette), "cobalt");
	ptheme_load_config(&b, &cfg);
	CHECK_STR(b.name, "cobalt");
	CHECK(b.bg == 0x0a1424ff);
	snprintf(cfg.theme, sizeof(cfg.theme), "white");
	ptheme_load_config(&b, &cfg);
	CHECK(b.bg == 0xf7f9fdff && b.accent == 0x1b4ed8ff); /* cobalt light */
	snprintf(cfg.theme, sizeof(cfg.theme), "system"); /* hint light -> white */
	ptheme_load_config(&b, &cfg);
	CHECK(b.bg == 0xf7f9fdff);
	snprintf(cfg.palette, sizeof(cfg.palette), "unknown");
	ptheme_load_config(&b, &cfg);
	CHECK_STR(b.name, "white");
	CHECK(b.bg == 0xf6f7f9ff);
	ptheme_load_config(&b, NULL);
	CHECK_STR(b.name, "black");

	/* Glass text lift: built-in themes brighten text slightly while glass is
	 * on (dark) or darken it slightly (light); background and accent stay
	 * untouched, glass off restores the exact base colours. */
	snprintf(cfg.theme, sizeof(cfg.theme), "black");
	snprintf(cfg.palette, sizeof(cfg.palette), "default");
	cfg.glass = false;
	ptheme_load_config(&b, &cfg);
	CHECK(b.fg == 0xeef0f4ff && b.fg_dim == 0x949badff);
	CHECK(b.bg == 0x0e1014ff && b.accent == 0x7aa2f7ff);
	cfg.glass = true;
	ptheme_load_config(&b, &cfg);
	CHECK(b.bg == 0x0e1014ff && b.accent == 0x7aa2f7ff);
	CHECK(b.fg != 0xeef0f4ff && b.fg_dim != 0x949badff);
	CHECK(((b.fg >> 24) & 0xff) > 0xee && ((b.fg >> 24) & 0xff) <= 0xf5);
	CHECK(((b.fg_dim >> 24) & 0xff) > 0x94 && ((b.fg_dim >> 24) & 0xff) <= 0xb0);
	snprintf(cfg.theme, sizeof(cfg.theme), "white");
	cfg.glass = false;
	ptheme_load_config(&b, &cfg);
	CHECK(b.fg == 0x1d2129ff && b.fg_dim == 0x5c6472ff);
	cfg.glass = true;
	ptheme_load_config(&b, &cfg);
	CHECK(b.bg == 0xf6f7f9ff && b.accent == 0x2f6fedff);
	CHECK(((b.fg >> 24) & 0xff) < 0x1d);
	CHECK(((b.fg_dim >> 24) & 0xff) < 0x5c);
	/* Custom theme files keep their exact colours even with glass on. */
	snprintf(cfg.palette, sizeof(cfg.palette), "default");

	/* User theme files become extra pellets. */
	char *pdir = polaris_config_dir();
	CHECK(pdir != NULL);
	char *themes = path_join(pdir, "themes");
	CHECK(themes != NULL);
	CHECK(mkdir_p(themes, 0700));

	char *cob = path_join(themes, "cobalt");
	struct ptheme custom;
	ptheme_defaults(&custom);
	snprintf(custom.name, sizeof(custom.name), "cobalt");
	custom.bg = 0x01020304;
	custom.accent = 0x00112233;
	CHECK(ptheme_write_file(&custom, cob));

	/* Low-level load: a user file overrides a built-in palette name. */
	CHECK(ptheme_load(&b, "cobalt"));
	CHECK_STR(b.name, "cobalt");
	CHECK(b.bg == 0x01020304 && b.accent == 0x00112233);
	CHECK(b.fg == 0xeef0f4ff); /* missing keys keep the base */
	/* Config load: built-in palette wins over a same-named user file. */
	snprintf(cfg.theme, sizeof(cfg.theme), "black");
	snprintf(cfg.palette, sizeof(cfg.palette), "cobalt");
	ptheme_load_config(&b, &cfg);
	CHECK(b.bg == 0x0a1424ff);

	/* A non-built-in user file is used as a palette. */
	char *mine = path_join(themes, "my-theme_1");
	struct ptheme w;
	ptheme_defaults(&w);
	snprintf(w.name, sizeof(w.name), "my-theme_1");
	w.bg = 0x112233ff;
	w.bg_alt = 0x223344ff;
	w.fg = 0xffffffff;
	w.fg_dim = 0xaabbccff;
	w.accent = 0x123456ff;
	w.urgent = 0xabcdef01;
	w.border = 0x00000080;
	w.selection = 0x998877ff;
	CHECK(ptheme_write_file(&w, mine));
	snprintf(cfg.theme, sizeof(cfg.theme), "white");
	snprintf(cfg.palette, sizeof(cfg.palette), "my-theme_1");
	ptheme_load_config(&b, &cfg);
	CHECK_STR(b.name, "my-theme_1");
	CHECK(b.bg == w.bg && b.bg_alt == w.bg_alt && b.fg == w.fg &&
	      b.fg_dim == w.fg_dim && b.accent == w.accent && b.urgent == w.urgent &&
	      b.border == w.border);
	/* selection is always derived from the accent (fix 5), so the file's
	 * stored selection is replaced by an accent tint. */
	CHECK(b.selection != w.selection);
	struct ptheme r;
	CHECK(ptheme_load(&r, "my-theme_1"));
	CHECK_STR(r.name, "my-theme_1");
	CHECK(r.bg == w.bg && r.accent == w.accent);

	/* Written file content is the documented key = #rrggbbaa format. */
	size_t len = 0;
	char *raw = read_file(mine, 65536, &len);
	CHECK(raw != NULL);
	if (raw) {
		CHECK(strstr(raw, "background = #112233ff") != NULL);
		CHECK(strstr(raw, "accent = #123456ff") != NULL);
		CHECK(strstr(raw, "selection = #998877ff") != NULL);
		CHECK(strstr(raw, "name = my-theme_1") != NULL);
		free(raw);
	}

	/* Bad colour lines log a warning and keep the default for that slot. */
	char *broken = path_join(themes, "broken");
	CHECK(write_file_atomic_str(broken,
		"# comment\n"
		"accent = not-a-colour\n"
		"background = #zzzzzz\n"
		"foreground = #12345\n"
		"unknown_key = ignored\n"
		"selection = #a0b0c0ff\n"
		"no equals sign\n"));
	CHECK(ptheme_load(&r, "broken"));
	CHECK(r.accent == 0x7aa2f7ff);
	CHECK(r.bg == 0x0e1014ff);
	CHECK(r.fg == 0xeef0f4ff);
	CHECK(r.selection == 0xa0b0c0ff);
	CHECK_STR(r.name, "broken");

	/* Empty and garbage files load safely with defaults. */
	char *empty = path_join(themes, "empty");
	CHECK(write_file_atomic_str(empty, ""));
	CHECK(ptheme_load(&r, "empty"));
	CHECK(r.bg == 0x0e1014ff && r.accent == 0x7aa2f7ff);
	CHECK(write_file_atomic_str(empty, "garbage\n\n\x01\x02\n"));
	CHECK(ptheme_load(&r, "empty"));
	CHECK(r.bg == 0x0e1014ff);

	/* Missing file for an unknown name fails; unwritable paths fail cleanly. */
	CHECK(ptheme_load(&r, "missing") == false);
	CHECK(ptheme_write_file(&w, "/proc/definitely/not/writable/theme") == false);
	CHECK(ptheme_write_file(NULL, mine) == false);
	CHECK(ptheme_write_file(&w, NULL) == false);

	/* Loading by explicit path (contains '/') works too. */
	struct ptheme p;
	CHECK(ptheme_load(&p, mine));
	CHECK(p.bg == w.bg);
	CHECK_STR(p.name, "my-theme_1");
	CHECK(ptheme_load(&p, "/nonexistent/theme-file") == false);

	/* Example default file is valid and uses the Black base colours. */
	char *deffile = path_join(themes, "example");
	CHECK(ptheme_write_default_file(deffile));
	CHECK(ptheme_load_file(&p, deffile));
	CHECK_STR(p.name, "custom");
	CHECK(p.bg == 0x0e1014ff && p.accent == 0x7aa2f7ff);

	/* Independent Shell theme: shell_theme never follows the system/window
	 * theme; shell_palette, shell_glass text lift and shell_accent_color are
	 * isolated from the legacy look keys. */
	struct pconfig shc;
	pconfig_defaults(&shc);
	setenv("POLARIS_SYSTEM_APPEARANCE", "light", 1);
	snprintf(shc.theme, sizeof(shc.theme), "system");
	snprintf(shc.palette, sizeof(shc.palette), "cobalt");
	snprintf(shc.shell_theme, sizeof(shc.shell_theme), "black");
	snprintf(shc.shell_palette, sizeof(shc.shell_palette), "default");
	ptheme_load_shell_config(&b, &shc);
	CHECK_STR(b.name, "black");
	CHECK(b.bg == 0x0e1014ff);
	snprintf(shc.theme, sizeof(shc.theme), "black");
	snprintf(shc.shell_theme, sizeof(shc.shell_theme), "white");
	ptheme_load_shell_config(&b, &shc);
	CHECK_STR(b.name, "white");
	CHECK(b.bg == 0xf6f7f9ff);
	CHECK(ptheme_config_shell_dark(&shc) == false);
	snprintf(shc.shell_palette, sizeof(shc.shell_palette), "cobalt");
	ptheme_load_shell_config(&b, &shc);
	CHECK_STR(b.name, "cobalt");
	CHECK(b.bg == 0xf7f9fdff && b.accent == 0x1b4ed8ff);
	snprintf(shc.shell_theme, sizeof(shc.shell_theme), "black");
	ptheme_load_shell_config(&b, &shc);
	CHECK(b.bg == 0x0a1424ff && b.accent == 0x3d8bfdff);
	snprintf(shc.shell_accent_color, sizeof(shc.shell_accent_color), "#112233");
	ptheme_load_shell_config(&b, &shc);
	CHECK(b.accent == 0x112233ff);
	CHECK(b.bg == 0x0a1424ff);
	snprintf(shc.shell_palette, sizeof(shc.shell_palette), "default");
	shc.shell_glass = false;
	shc.glass = true;
	ptheme_load_shell_config(&b, &shc);
	CHECK(b.fg == 0xeef0f4ff && b.fg_dim == 0x949badff);
	shc.shell_glass = true;
	shc.glass = false;
	ptheme_load_shell_config(&b, &shc);
	CHECK(b.fg != 0xeef0f4ff && b.fg_dim != 0x949badff);
	/* A legacy "system" shell_theme is treated as dark, never light. */
	snprintf(shc.shell_theme, sizeof(shc.shell_theme), "system");
	ptheme_load_shell_config(&b, &shc);
	CHECK_STR(b.name, "black");
	CHECK(ptheme_config_shell_dark(&shc) == true);
	ptheme_load_shell_config(&b, NULL);
	CHECK_STR(b.name, "black");
	shc.shell_glass = false;
	shc.shell_accent_color[0] = 0;

	/* Wallpaper-derived shell theme: shell_theme = wallpaper derives a
	 * readable palette from the configured image, caches it under the
	 * Polaris cache dir, honours an accent override and never follows the
	 * system theme. */
	char cdir[512];
	snprintf(cdir, sizeof(cdir), "%s/cache", dir);
	CHECK(setenv("XDG_CACHE_HOME", cdir, 1) == 0);
	char *wdark = path_join(dir, "dark-wall.png");
	char *wlight = path_join(dir, "light-wall.png");
	CHECK(write_wall_png(wdark, 0.05, 0.08, 0.20, 0.90, 0.20, 0.10));
	CHECK(write_wall_png(wlight, 0.93, 0.90, 0.82, 0.10, 0.45, 0.85));
	snprintf(shc.shell_theme, sizeof(shc.shell_theme), "wallpaper");
	snprintf(shc.shell_palette, sizeof(shc.shell_palette), "default");
	snprintf(shc.wallpaper, sizeof(shc.wallpaper), "%s", wdark);
	shc.shell_glass = false;
	shc.glass = false;
	setenv("POLARIS_SYSTEM_APPEARANCE", "light", 1);
	ptheme_load_shell_config(&b, &shc);
	CHECK_STR(b.name, "wallpaper");
	CHECK(t_lum(b.bg) < 0.08); /* dark image -> dark shell even if system light */
	CHECK(t_contrast(b.fg, b.bg) >= 7.0);
	CHECK(t_contrast(b.fg_dim, b.bg) >= 4.5);
	CHECK(t_contrast(b.accent, b.bg) >= 3.2);
	CHECK(t_contrast(b.urgent, b.bg) >= 3.0);
	/* Accent from the vivid red band, not the blue base. */
	CHECK(((b.accent >> 24) & 0xff) > ((b.accent >> 8) & 0xff));
	/* Cache file exists and a second load returns identical colours. */
	struct ptheme b2;
	ptheme_defaults(&b2);
	CHECK(ptheme_load_wallpaper_config(&b2, &shc, NULL));
	CHECK(memcmp(&b2, &b, sizeof(b)) == 0);
	char cachefile[1024];
	snprintf(cachefile, sizeof(cachefile), "%s/polaris", cdir);
	struct stat cst;
	CHECK(stat(cachefile, &cst) == 0 && S_ISDIR(cst.st_mode));
	/* Accent override changes the accent only. */
	ptheme_load_wallpaper_config(&b2, &shc, "#22cc88");
	CHECK(b2.accent == 0x22cc88ff);
	CHECK(b2.bg == b.bg && b2.fg == b.fg && b2.fg_dim == b.fg_dim);
	/* Light image -> light palette with dark readable text. */
	snprintf(shc.wallpaper, sizeof(shc.wallpaper), "%s", wlight);
	ptheme_load_shell_config(&b, &shc);
	CHECK_STR(b.name, "wallpaper");
	CHECK(t_lum(b.bg) > 0.65);
	CHECK(t_contrast(b.fg, b.bg) >= 7.0);
	CHECK(t_contrast(b.fg_dim, b.bg) >= 4.5);
	CHECK(t_contrast(b.accent, b.bg) >= 3.2);
	/* A missing wallpaper falls back to the built-in sky or dark palette,
	 * never the system theme, and still produces readable colours. */
	snprintf(shc.wallpaper, sizeof(shc.wallpaper), "/nonexistent/polaris-wall.png");
	char homebuf[512];
	snprintf(homebuf, sizeof(homebuf), "%s/nohome", dir);
	CHECK(setenv("HOME", homebuf, 1) == 0);
	ptheme_load_shell_config(&b, &shc);
	CHECK(t_contrast(b.fg, b.bg) >= 7.0);
	CHECK(t_contrast(b.accent, b.bg) >= 3.2);
	unsetenv("POLARIS_SYSTEM_APPEARANCE");
	unsetenv("XDG_CACHE_HOME");
	free(wdark);
	free(wlight);


	/* KDE .colors import: BreezeDark-style file maps View bg/fg + accent. */
	{
		char kdepath[1024];
		snprintf(kdepath, sizeof(kdepath), "%s/TestDark.colors", dir);
		FILE *kf = fopen(kdepath, "w");
		CHECK(kf != NULL);
		if (kf) {
			fputs("[Colors:View]\nBackgroundNormal=20,22,24\nBackgroundAlternate=29,31,34\nForegroundNormal=252,252,252\nForegroundInactive=161,169,177\nDecorationFocus=61,174,233\nForegroundNegative=218,68,83\n", kf);
			fputs("[Colors:Window]\nBackgroundNormal=32,35,38\n", kf);
			fclose(kf);
			struct ptheme kt;
			CHECK(ptheme_load_kde_colors(&kt, kdepath));
			CHECK(kt.bg == 0x141618ff);
			CHECK(kt.bg_alt == 0x1d1f22ff);
			CHECK(kt.fg == 0xfcfcfcff);
			CHECK(kt.fg_dim == 0xa1a9b1ff);
			CHECK(kt.accent == 0x3daee9ff);
			CHECK(kt.urgent == 0xda4453ff);
			char *pal = ptheme_import_kde_colors(kdepath);
			CHECK(pal != NULL);
			if (pal) {
				CHECK_STR(pal, "kde-TestDark");
				char imp[1200];
				snprintf(imp, sizeof(imp), "%s/polaris/themes/kde-TestDark", dir);
				struct stat st;
				CHECK(stat(imp, &st) == 0);
				struct ptheme rt;
				CHECK(ptheme_load_file(&rt, imp));
				CHECK(rt.bg == 0x141618ff);
				CHECK(rt.accent == 0x3daee9ff);
				free(pal);
			}
			unlink(kdepath);
			/* No usable View/Window background -> rejection. */
			kf = fopen(kdepath, "w");
			CHECK(kf != NULL);
			if (kf) {
				fputs("[General]\nName=Nope\n", kf);
				fclose(kf);
				CHECK(!ptheme_load_kde_colors(&kt, kdepath));
				unlink(kdepath);
			}
		}
	}

	/* Colour parser accepts only #rrggbb / #rrggbbaa. */
	uint32_t col = 0;
	CHECK(ptheme_parse_color("#3d8bfd", 0, &col) && col == 0x3d8bfdff);
	CHECK(ptheme_parse_color("#11223344", 0, &col) && col == 0x11223344);
	CHECK(ptheme_parse_color("  #AABBCC  ", 0, &col) && col == 0xaabbccff);
	CHECK(ptheme_parse_color("3d8bfd", 0, &col) == false);
	CHECK(ptheme_parse_color("#3d8bf", 0, &col) == false);
	CHECK(ptheme_parse_color("#3d8bfd1", 0, &col) == false);
	CHECK(ptheme_parse_color("#3d8bfdzz", 0, &col) == false);
	CHECK(ptheme_parse_color("", 0, &col) == false);
	CHECK(ptheme_parse_color(NULL, 0, &col) == false);

	free(deffile);
	free(empty);
	free(broken);
	free(mine);
	free(cob);
	free(themes);
	free(pdir);
	TEST_MAIN_END();
}
