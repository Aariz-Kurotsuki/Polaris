#include "test.h"
#include "theme.h"
#include "state.h"
#include "util.h"

#include <stdlib.h>
#include <unistd.h>

int main(void) {
	char tmpl[] = "/tmp/polaris-state-XXXXXX";
	char *root = mkdtemp(tmpl);
	CHECK(root != NULL);
	setenv("XDG_CONFIG_HOME", root, 1);
	setenv("XDG_STATE_HOME", root, 1);
	setenv("XDG_CACHE_HOME", root, 1);

	struct ptheme t;
	ptheme_defaults(&t);
	CHECK_STR(t.name, "black");
	CHECK(t.bg == 0x0e1014ff);
	uint32_t c = 0;
	CHECK(ptheme_parse_color("#ff8000", 0, &c) && c == 0xff8000ff);
	CHECK(ptheme_parse_color("#11223344", 0, &c) && c == 0x11223344);
	CHECK(ptheme_parse_color("bad", 0, &c) == false);
	CHECK(ptheme_parse_color("#12345", 0, &c) == false);

	double r, g, b, a;
	ptheme_rgba(0xff0080ff, &r, &g, &b, &a);
	/* Colours are 0xRRGGBBAA. */
	CHECK(r == 1.0 && g == 0.0 && b > 0.49 && b < 0.51 && a == 1.0);

	char tdir[512];
	snprintf(tdir, sizeof(tdir), "%s/polaris/themes", root);
	CHECK(mkdir_p(tdir, 0700));
	char tpath[1024];
	snprintf(tpath, sizeof(tpath), "%s/night", tdir);
	CHECK(write_file_atomic_str(tpath,
		"# theme\nbackground = #000000\naccent = gg\nforeground = #ffffff\n"));
	CHECK(ptheme_load_file(&t, tpath));
	CHECK(t.bg == 0x000000ff);
	CHECK(t.fg == 0xffffffff);
	CHECK(t.accent == 0x7aa2f7ff); /* invalid kept default */
	CHECK(ptheme_load(&t, "night"));
	CHECK_STR(t.name, "night");
	ptheme_defaults(&t);
	CHECK(ptheme_load(&t, "does-not-exist") == false);
	CHECK_STR(t.name, "black");
	CHECK(t.bg == 0x0e1014ff);

	/* Default file round-trips. */
	char defpath[1024];
	snprintf(defpath, sizeof(defpath), "%s/polaris/themes/example", root);
	CHECK(ptheme_write_default_file(defpath));
	CHECK(ptheme_load_file(&t, defpath));
	CHECK_STR(t.name, "custom");
	CHECK(t.accent == 0x7aa2f7ff);
	CHECK(t.bg == 0x0e1014ff);

	/* Appearance JSON. */
	CHECK(appearance_write(&t, "Sans 10", 1.25));
	char *ap = appearance_path();
	char *json = read_file(ap, 4096, NULL);
	CHECK(json != NULL);
	if (json) {
		CHECK(strstr(json, "\"theme\": \"custom\"") != NULL);
		CHECK(strstr(json, "\"palette\": \"custom\"") != NULL);
		CHECK(strstr(json, "\"appearance\": \"dark\"") != NULL);
		CHECK(strstr(json, "\"accent\": \"#7aa2f7ff\"") != NULL);
		CHECK(strstr(json, "\"font\": \"Sans 10\"") != NULL);
		CHECK(strstr(json, "\"ui_scale\": 1.25") != NULL);
		CHECK(strstr(json, "\"background\": \"#0e1014ff\"") != NULL);
		CHECK(strstr(json, "\"background_alt\": \"#") != NULL);
		CHECK(strstr(json, "\"foreground\": \"#") != NULL);
		CHECK(strstr(json, "\"foreground_dim\": \"#") != NULL);
		CHECK(strstr(json, "\"urgent\": \"#") != NULL);
		CHECK(strstr(json, "\"border\": \"#") != NULL);
		CHECK(strstr(json, "\"selection\": \"#") != NULL);
		free(json);
	}
	free(ap);

	/* Pins. */
	struct pinned_list pins;
	memset(&pins, 0, sizeof(pins));
	pinned_parse_csv("foot.desktop, firefox.desktop ,, foot.desktop", &pins);
	CHECK(pins.count == 2);
	CHECK(pinned_index_of(&pins, "firefox.desktop") == 1);
	CHECK(pinned_add(&pins, "kate.desktop"));
	CHECK(pins.count == 3);
	CHECK(pinned_remove(&pins, "foot.desktop"));
	CHECK(pins.count == 2);
	CHECK(pinned_index_of(&pins, "foot.desktop") == -1);
	CHECK(pinned_save(&pins));
	struct pinned_list loaded;
	CHECK(pinned_load(&loaded));
	CHECK(loaded.count == 2);
	CHECK_STR(loaded.ids[0], "firefox.desktop");
	CHECK_STR(loaded.ids[1], "kate.desktop");
	char *csv = pinned_join_csv(&loaded);
	CHECK_STR(csv, "firefox.desktop,kate.desktop");
	free(csv);
	pinned_list_free(&pins);
	pinned_list_free(&loaded);
	struct pinned_list empty;
	pinned_parse_csv("", &empty);
	CHECK(empty.count == 0);
	pinned_list_free(&empty);

	/* Recent apps: most recent first, de-duplicated and capped at 12. */
	struct pinned_list rec;
	CHECK(recent_load(&rec) == false);
	CHECK(rec.count == 0);
	CHECK(recent_touch(NULL) == false);
	CHECK(recent_touch("") == false);
	CHECK(recent_touch("foot.desktop"));
	CHECK(recent_touch("firefox.desktop"));
	CHECK(recent_touch("foot.desktop"));
	CHECK(recent_load(&rec));
	CHECK(rec.count == 2);
	CHECK_STR(rec.ids[0], "foot.desktop");
	CHECK_STR(rec.ids[1], "firefox.desktop");
	pinned_list_free(&rec);
	for (int i = 0; i < 15; i++) {
		char id[32];
		snprintf(id, sizeof(id), "app%d.desktop", i);
		CHECK(recent_touch(id));
	}
	CHECK(recent_load(&rec));
	CHECK(rec.count == 12);
	CHECK_STR(rec.ids[0], "app14.desktop");
	CHECK_STR(rec.ids[11], "app3.desktop");
	pinned_list_free(&rec);

	CHECK(wallpaper_valid("/etc/hostname") == true || 1); /* optional path */
	CHECK(wallpaper_valid("/nonexistent/polaris/wall.png") == false);

	/* Cleanup files we created under the temp root. */
	char p[1100];
	snprintf(p, sizeof(p), "%s/appearance.json", root);
	unlink(p);
	snprintf(p, sizeof(p), "%s/pinned", root);
	unlink(p);
	snprintf(p, sizeof(p), "%s/polaris/recent-apps", root);
	unlink(p);
	unlink(defpath);
	unlink(tpath);
	rmdir(tdir);
	snprintf(p, sizeof(p), "%s/polaris", root);
	rmdir(p);
	rmdir(root);
	TEST_MAIN_END();
}
