#include "test.h"
#include "config.h"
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
	CHECK(c.bar_height == 32);
	CHECK(c.ui_scale == 1.0);
	CHECK(c.gaps == 6);
	CHECK(c.tiling == true);
	CHECK_STR(c.theme, "polestar");
	CHECK_STR(c.terminal, "foot");

	/* Missing file keeps defaults. */
	CHECK(pconfig_load(&c, path) == false);
	CHECK(c.bar_height == 32);

	const char *cfg =
		"# comment\n"
		"\n"
		"bar_height = 40\n"
		"bar_position = top\n"
		"bar_alignment = left\n"
		"  font =  JetBrains Mono 11  \n"
		"ui_scale = 5.0\n"
		"gaps = -4\n"
		"tiling = off\n"
		"theme = midnight\n"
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
	CHECK_STR(c.font, "JetBrains Mono 11");
	CHECK(c.ui_scale == 2.0);
	CHECK(c.gaps == 0);
	CHECK(c.tiling == false);
	CHECK_STR(c.theme, "midnight");
	CHECK_STR(c.pinned, "foot.desktop, firefox.desktop");
	CHECK_STR(c.keyboard_layout, "de");
	CHECK(c.mouse_natural_scroll == true);
	CHECK(c.touchpad_tap_to_click == true);

	/* Empty and garbage files never crash and keep defaults. */
	CHECK(write_file_atomic_str(path, ""));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.bar_height == 32);
	CHECK(write_file_atomic_str(path, "\x01\x02=====###\n=\nkey=\n"));
	CHECK(pconfig_load(&c, path) == true);
	CHECK(c.bar_height == 32);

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
	CHECK(c.bar_height == 32);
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

	unlink(path);
	rmdir(dir);
	TEST_MAIN_END();
}
