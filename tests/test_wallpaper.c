#include "test.h"
#include "wallpaper.h"
#include "util.h"

#include <cairo.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void touch_file(const char *path) {
	FILE *f = fopen(path, "wb");
	if (f) {
		fputs("x", f);
		fclose(f);
	}
}

int main(void) {
	/* Fit names, labels and parsing round-trip. */
	CHECK_STR(pwall_fit_name(PWALL_FIT_COVER), "cover");
	CHECK_STR(pwall_fit_name(PWALL_FIT_CONTAIN), "contain");
	CHECK_STR(pwall_fit_name(PWALL_FIT_STRETCH), "stretch");
	CHECK_STR(pwall_fit_name(PWALL_FIT_CENTER), "center");
	CHECK_STR(pwall_fit_name(PWALL_FIT_TILE), "tile");
	CHECK_STR(pwall_fit_name(-1), "cover");
	CHECK_STR(pwall_fit_name(99), "cover");
	CHECK_STR(pwall_fit_label(PWALL_FIT_COVER), "Cover");
	CHECK_STR(pwall_fit_label(PWALL_FIT_TILE), "Tile");
	CHECK_STR(pwall_fit_label(42), "Cover");
	for (int i = 0; i < PWALL_FIT_COUNT; i++)
		CHECK(pwall_fit_from_name(pwall_fit_name(i)) == i);
	CHECK(pwall_fit_from_name("CONTAIN") == PWALL_FIT_CONTAIN);
	CHECK(pwall_fit_from_name("") == -1);
	CHECK(pwall_fit_from_name(NULL) == -1);
	CHECK(pwall_fit_from_name("stretchy") == -1);

	/* Image extensions (case-insensitive). */
	CHECK(pwall_is_image_name("a.png"));
	CHECK(pwall_is_image_name("/x/y/B.JPG"));
	CHECK(pwall_is_image_name("pic.jpeg"));
	CHECK(pwall_is_image_name("pic.WebP"));
	CHECK(pwall_is_image_name("pic.bmp"));
	CHECK(pwall_is_image_name("pic.tiff"));
	CHECK(pwall_is_image_name("pic.gif"));
	CHECK(!pwall_is_image_name("notes.txt"));
	CHECK(!pwall_is_image_name("noext"));
	CHECK(!pwall_is_image_name("archive.png.bak"));
	CHECK(!pwall_is_image_name(""));
	CHECK(!pwall_is_image_name(NULL));

	char tmp[] = "/tmp/polaris-test-wp-XXXXXX";
	char *t = mkdtemp(tmp);
	CHECK(t != NULL);
	if (!t) {
		TEST_MAIN_END();
	}
	char path[1024];

	/* Library scan: sorted, depth-limited, image-only, bounded. */
	snprintf(path, sizeof(path), "%s/lib", t);
	CHECK(mkdir(path, 0700) == 0);
	snprintf(path, sizeof(path), "%s/lib/sub", t);
	CHECK(mkdir(path, 0700) == 0);
	snprintf(path, sizeof(path), "%s/lib/sub/deep", t);
	CHECK(mkdir(path, 0700) == 0);
	snprintf(path, sizeof(path), "%s/lib/z.png", t); touch_file(path);
	snprintf(path, sizeof(path), "%s/lib/a.JPG", t); touch_file(path);
	snprintf(path, sizeof(path), "%s/lib/notes.txt", t); touch_file(path);
	snprintf(path, sizeof(path), "%s/lib/fake.png", t); CHECK(mkdir(path, 0700) == 0);
	snprintf(path, sizeof(path), "%s/lib/sub/b.webp", t); touch_file(path);
	snprintf(path, sizeof(path), "%s/lib/sub/deep/c.gif", t); touch_file(path);
	/* Too deep (depth 4): must not be scanned. */
	snprintf(path, sizeof(path), "%s/lib/sub/deep/d1", t); CHECK(mkdir(path, 0700) == 0);
	snprintf(path, sizeof(path), "%s/lib/sub/deep/d1/d2", t); CHECK(mkdir(path, 0700) == 0);
	snprintf(path, sizeof(path), "%s/lib/sub/deep/d1/d2/too.png", t); touch_file(path);

	snprintf(path, sizeof(path), "%s/lib", t);
	int count = -1;
	char **list = pwall_scan_images(path, 100, &count);
	CHECK(list != NULL);
	CHECK(count == 4);
	if (list && count == 4) {
		CHECK(strstr(list[0], "/lib/a.JPG") != NULL);
		CHECK(strstr(list[1], "/lib/sub/b.webp") != NULL);
		CHECK(strstr(list[2], "/lib/sub/deep/c.gif") != NULL);
		CHECK(strstr(list[3], "/lib/z.png") != NULL);
		CHECK(strstr(list[0], "too.png") == NULL);
	}
	pwall_list_free(list, count);

	int capped = -1;
	char **cl = pwall_scan_images(path, 2, &capped);
	CHECK(cl != NULL);
	CHECK(capped == 2);
	pwall_list_free(cl, capped);

	int zero = -1;
	CHECK(pwall_scan_images("/nonexistent/polaris-dir", 10, &zero) == NULL);
	CHECK(zero == 0);
	CHECK(pwall_scan_images(NULL, 10, NULL) == NULL);

	/* Built-in surface: size clamped, deterministic, non-uniform. */
	cairo_surface_t *s1 = pwall_builtin_surface(320, 180);
	CHECK(s1 != NULL);
	cairo_surface_t *s2 = pwall_builtin_surface(320, 180);
	CHECK(s2 != NULL);
	if (s1 && s2) {
		cairo_surface_flush(s1);
		unsigned char *p1 = cairo_image_surface_get_data(s1);
		unsigned char *p2 = cairo_image_surface_get_data(s2);
		int stride = cairo_image_surface_get_stride(s1);
		CHECK(cairo_image_surface_get_width(s1) == 320);
		CHECK(cairo_image_surface_get_height(s1) == 180);
		CHECK(p1 && p2 && memcmp(p1, p2, (size_t)stride * 180) == 0);
		/* Top of the sky and the horizon differ (gradient, not a flat fill). */
		unsigned char *top = p1 + (size_t)stride * 4;
		unsigned char *mid = p1 + (size_t)stride * 150;
		CHECK(memcmp(top, mid, 3) != 0);
	}
	cairo_surface_destroy(s1);
	cairo_surface_destroy(s2);
	cairo_surface_t *small = pwall_builtin_surface(4, 4);
	CHECK(small != NULL);
	if (small) {
		CHECK(cairo_image_surface_get_width(small) == 16);
		CHECK(cairo_image_surface_get_height(small) == 16);
	}
	cairo_surface_destroy(small);
	CHECK(pwall_builtin_surface(9000, 100) == NULL);

	/* Built-in PNG cache under XDG_CACHE_HOME/polaris, generated once. */
	char cache[256];
	snprintf(cache, sizeof(cache), "%s/cache", t);
	CHECK(mkdir(cache, 0700) == 0);
	setenv("XDG_CACHE_HOME", cache, 1);
	char *png = pwall_builtin_png();
	CHECK(png != NULL);
	if (png) {
		struct stat st;
		CHECK(stat(png, &st) == 0 && S_ISREG(st.st_mode));
		CHECK(st.st_size > 512);
		CHECK(strstr(png, "/polaris/default-wallpaper-v1.png") != NULL);
		struct timespec mt1 = st.st_mtim;
		off_t size1 = st.st_size;
		char *png2 = pwall_builtin_png();
		CHECK(png2 != NULL);
		if (png2) {
			CHECK_STR(png, png2);
			CHECK(stat(png2, &st) == 0);
			CHECK(st.st_size == size1);
			CHECK(st.st_mtim.tv_sec == mt1.tv_sec && st.st_mtim.tv_nsec == mt1.tv_nsec);
		}
		free(png2);
	}
	free(png);

	/* Mira cache/config directory precedence. */
	setenv("MIRA_CACHE_DIR", "/x/mira-cache", 1);
	char *d = pwall_mira_cache_dir();
	CHECK_STR(d, "/x/mira-cache");
	free(d);
	unsetenv("MIRA_CACHE_DIR");
	setenv("ATLAS_CACHE_DIR", "/x/atlas", 1);
	d = pwall_mira_cache_dir();
	CHECK_STR(d, "/x/atlas/atlas-bg");
	free(d);
	unsetenv("ATLAS_CACHE_DIR");
	d = pwall_mira_cache_dir();
	char exp[400];
	snprintf(exp, sizeof(exp), "%s/cache/atlas-bg", t);
	CHECK_STR(d, exp);
	free(d);
	setenv("MIRA_CONFIG_DIR", "/x/mira-cfg", 1);
	d = pwall_mira_config_dir();
	CHECK_STR(d, "/x/mira-cfg");
	free(d);
	unsetenv("MIRA_CONFIG_DIR");

	/* Mira status.json parsing. */
	char mdir[384], mfile[512];
	snprintf(mdir, sizeof(mdir), "%s/atlas-bg", cache);
	CHECK(mkdir(mdir, 0700) == 0);
	snprintf(mfile, sizeof(mfile), "%s/status.json", mdir);
	FILE *sf = fopen(mfile, "wb");
	CHECK(sf != NULL);
	if (sf) {
		fputs("{\"state\":\"live\",\"live_scene\":\"aurora\",\"wallpaper\":\"/x/w.png\"}", sf);
		fclose(sf);
	}
	struct pwall_mira_state ms;
	pwall_mira_read_status(&ms);
	CHECK(ms.present == true);
	CHECK(ms.live == true);
	CHECK_STR(ms.state, "live");
	CHECK_STR(ms.live_scene, "aurora");
	CHECK_STR(ms.wallpaper, "/x/w.png");
	pwall_mira_state_free(&ms);
	CHECK(ms.wallpaper == NULL);

	/* Empty / missing status.json degrades cleanly. */
	unlink(mfile);
	pwall_mira_read_status(&ms);
	CHECK(ms.present == false);
	CHECK(ms.live == false);
	CHECK_STR(ms.state, "");
	CHECK(ms.wallpaper == NULL);
	pwall_mira_state_free(&ms);
	/* live.pid that does not exist or is not a live Mira process is not active. */
	CHECK(pwall_mira_live_active() == false);

	/* PNG IHDR guard: valid small header accepted, huge/malformed rejected. */
	char pngp[1024], pnglink[1024];
	snprintf(pngp, sizeof(pngp), "%s/good.png", t);
	static const unsigned char good_hdr[24] = {
		0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
		0, 0, 0, 13, 'I', 'H', 'D', 'R',
		0, 0, 0x04, 0x38, 0, 0, 0x01, 0xe0 /* 1080 x 480 */
	};
	FILE *pf = fopen(pngp, "wb");
	CHECK(pf != NULL);
	if (pf) { fwrite(good_hdr, 1, sizeof(good_hdr), pf); fclose(pf); }
	int gw = -1, gh = -1;
	CHECK(pwall_png_dimensions(pngp, &gw, &gh) == 1);
	CHECK(gw == 1080 && gh == 480);
	snprintf(pnglink, sizeof(pnglink), "%s/good-link.png", t);
	CHECK(symlink(pngp, pnglink) == 0);
	CHECK(pwall_png_dimensions(pnglink, &gw, &gh) == -1);
	unlink(pnglink);
	static const unsigned char huge_hdr[24] = {
		0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
		0, 0, 0, 13, 'I', 'H', 'D', 'R',
		0x00, 0x01, 0x00, 0x00, 0, 0, 0x00, 0x10 /* 65536 x 16 */
	};
	pf = fopen(pngp, "wb");
	if (pf) { fwrite(huge_hdr, 1, sizeof(huge_hdr), pf); fclose(pf); }
	gw = gh = -1;
	CHECK(pwall_png_dimensions(pngp, &gw, &gh) == 0);
	CHECK(gw == 65536 && gh == 16);
	static const unsigned char zero_hdr[24] = {
		0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a,
		0, 0, 0, 13, 'I', 'H', 'D', 'R',
		0, 0, 0, 0, 0, 0, 0, 16
	};
	pf = fopen(pngp, "wb");
	if (pf) { fwrite(zero_hdr, 1, sizeof(zero_hdr), pf); fclose(pf); }
	CHECK(pwall_png_dimensions(pngp, NULL, NULL) == 0);
	pf = fopen(pngp, "wb");
	if (pf) { fputs("not a png at all, just text padding....", pf); fclose(pf); }
	CHECK(pwall_png_dimensions(pngp, NULL, NULL) == -1);
	CHECK(pwall_png_dimensions("/nonexistent/x.png", NULL, NULL) == -1);
	CHECK(pwall_png_dimensions(NULL, NULL, NULL) == -1);
	unlink(pngp);

	/* Clean up the temp tree. */
	snprintf(path, sizeof(path), "%s/lib/fake.png", t); rmdir(path);
	snprintf(path, sizeof(path), "%s/lib/sub/deep/d1/d2/too.png", t); unlink(path);
	snprintf(path, sizeof(path), "%s/lib/sub/deep/d1/d2", t); rmdir(path);
	snprintf(path, sizeof(path), "%s/lib/sub/deep/d1", t); rmdir(path);
	snprintf(path, sizeof(path), "%s/lib/sub/deep/c.gif", t); unlink(path);
	snprintf(path, sizeof(path), "%s/lib/sub/deep", t); rmdir(path);
	snprintf(path, sizeof(path), "%s/lib/sub/b.webp", t); unlink(path);
	snprintf(path, sizeof(path), "%s/lib/sub", t); rmdir(path);
	snprintf(path, sizeof(path), "%s/lib/z.png", t); unlink(path);
	snprintf(path, sizeof(path), "%s/lib/a.JPG", t); unlink(path);
	snprintf(path, sizeof(path), "%s/lib/notes.txt", t); unlink(path);
	snprintf(path, sizeof(path), "%s/lib", t); rmdir(path);
	snprintf(path, sizeof(path), "%s/polaris/default-wallpaper-v1.png", cache); unlink(path);
	snprintf(path, sizeof(path), "%s/polaris", cache); rmdir(path);
	snprintf(path, sizeof(path), "%s/atlas-bg/status.json", cache); unlink(path);
	snprintf(path, sizeof(path), "%s/atlas-bg", cache); rmdir(path);
	rmdir(cache);
	rmdir(t);
	TEST_MAIN_END();
}
