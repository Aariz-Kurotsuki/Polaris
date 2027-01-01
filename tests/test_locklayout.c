#include "test.h"
#include "locklayout.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_all(const char *path, const char *data) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	if (data && *data)
		CHECK(fwrite(data, 1, strlen(data), f) == strlen(data));
	fclose(f);
}

static char *read_all(const char *path) {
	FILE *f = fopen(path, "rb");
	if (!f)
		return NULL;
	fseek(f, 0, SEEK_END);
	long n = ftell(f);
	fseek(f, 0, SEEK_SET);
	if (n < 0) {
		fclose(f);
		return NULL;
	}
	char *buf = calloc(1, (size_t)n + 1);
	if (!buf) {
		fclose(f);
		return NULL;
	}
	if (n > 0)
		CHECK(fread(buf, 1, (size_t)n, f) == (size_t)n);
	fclose(f);
	return buf;
}

int main(void) {
	/* Defaults: four cards, media hidden, everything in range. */
	struct locklayout d;
	locklayout_defaults(&d);
	CHECK(d.version == LOCKLAYOUT_VERSION);
	CHECK(!d.dirty);
	CHECK(d.cards[LOCKLAYOUT_CARD_MONITOR].visible);
	CHECK(d.cards[LOCKLAYOUT_CARD_SESSION].visible);
	CHECK(d.cards[LOCKLAYOUT_CARD_QUOTE].visible);
	CHECK(!d.cards[LOCKLAYOUT_CARD_MEDIA].visible);
	CHECK_STR(d.cards[0].id, "monitor");
	CHECK_STR(d.cards[1].id, "session");
	CHECK_STR(d.cards[2].id, "quote");
	CHECK_STR(d.cards[3].id, "media");
	CHECK_STR(d.style.accent_color, ""); /* empty = follow shell accent */
	CHECK_STR(d.style.bg_color, "");
	CHECK_STR(d.style.fg_color, "");
	CHECK(d.style.opacity >= LOCKLAYOUT_OPACITY_MIN && d.style.opacity <= LOCKLAYOUT_OPACITY_MAX);
	CHECK(d.style.radius >= LOCKLAYOUT_RADIUS_MIN && d.style.radius <= LOCKLAYOUT_RADIUS_MAX);
	CHECK(d.style.font_scale >= LOCKLAYOUT_FONT_SCALE_MIN && d.style.font_scale <= LOCKLAYOUT_FONT_SCALE_MAX);
	for (int i = 0; i < LOCKLAYOUT_CARD_COUNT; i++) {
		const struct locklayout_card *c = &d.cards[i];
		CHECK(c->w >= LOCKLAYOUT_CARD_MIN_SIZE && c->h >= LOCKLAYOUT_CARD_MIN_SIZE);
		CHECK(c->x >= 0 && c->y >= 0 && c->x + c->w <= 1.0000001 && c->y + c->h <= 1.0000001);
	}
	locklayout_defaults(NULL); /* must not crash */

	/* Card lookup. */
	CHECK(locklayout_card_index("monitor") == LOCKLAYOUT_CARD_MONITOR);
	CHECK(locklayout_card_index("session") == LOCKLAYOUT_CARD_SESSION);
	CHECK(locklayout_card_index("quote") == LOCKLAYOUT_CARD_QUOTE);
	CHECK(locklayout_card_index("media") == LOCKLAYOUT_CARD_MEDIA);
	CHECK(locklayout_card_index("Monitor") == -1);
	CHECK(locklayout_card_index("nope") == -1);
	CHECK(locklayout_card_index(NULL) == -1);

	/* Validated card updates. */
	struct locklayout l;
	locklayout_defaults(&l);
	CHECK(locklayout_card_set(&l, "media", true, 0.25, 0.5, 0.3, 0.2));
	CHECK(l.cards[LOCKLAYOUT_CARD_MEDIA].visible);
	CHECK(l.dirty);
	CHECK(fabs(l.cards[LOCKLAYOUT_CARD_MEDIA].x - 0.25) < 1e-9);
	/* Invalid updates must leave the card untouched. */
	struct locklayout_card before = l.cards[LOCKLAYOUT_CARD_MEDIA];
	CHECK(!locklayout_card_set(&l, "media", true, -0.1, 0.5, 0.3, 0.2));
	CHECK(!locklayout_card_set(&l, "media", true, 0.8, 0.5, 0.3, 0.2));
	CHECK(!locklayout_card_set(&l, "media", true, 0.25, 0.9, 0.3, 0.2));
	CHECK(!locklayout_card_set(&l, "media", true, 0.25, 0.5, 0.001, 0.2));
	CHECK(!locklayout_card_set(&l, "media", true, NAN, 0.5, 0.3, 0.2));
	CHECK(!locklayout_card_set(&l, "unknown", true, 0.1, 0.1, 0.2, 0.2));
	CHECK(!locklayout_card_set(NULL, "media", true, 0.1, 0.1, 0.2, 0.2));
	CHECK(memcmp(&before, &l.cards[LOCKLAYOUT_CARD_MEDIA], sizeof(before)) == 0);

	/* JSON round trip preserves cards and style. */
	snprintf(l.style.bg_color, sizeof(l.style.bg_color), "#112233");
	snprintf(l.style.fg_color, sizeof(l.style.fg_color), "#ddeeff");
	snprintf(l.style.accent_color, sizeof(l.style.accent_color), "#ff8800");
	l.style.opacity = 0.7;
	l.style.radius = 14;
	l.style.font_scale = 1.1;
	l.style.grid_snap = 0.025;
	CHECK(locklayout_card_set(&l, "quote", false, 0.0, 0.0, 0.2, 0.1));
	char *json = locklayout_to_json(&l);
	CHECK(json != NULL);
	struct locklayout p;
	CHECK(locklayout_parse(json ? json : "", &p));
	CHECK(!p.dirty);
	CHECK(p.cards[LOCKLAYOUT_CARD_MEDIA].visible);
	CHECK(fabs(p.cards[LOCKLAYOUT_CARD_MEDIA].x - 0.25) < 1e-6);
	CHECK(fabs(p.cards[LOCKLAYOUT_CARD_MEDIA].y - 0.5) < 1e-6);
	CHECK(fabs(p.cards[LOCKLAYOUT_CARD_MEDIA].w - 0.3) < 1e-6);
	CHECK(!p.cards[LOCKLAYOUT_CARD_QUOTE].visible);
	CHECK_STR(p.style.bg_color, "#112233");
	CHECK_STR(p.style.fg_color, "#ddeeff");
	CHECK_STR(p.style.accent_color, "#ff8800");
	CHECK(fabs(p.style.opacity - 0.7) < 1e-6);
	CHECK(fabs(p.style.radius - 14.0) < 1e-6);
	CHECK(fabs(p.style.font_scale - 1.1) < 1e-6);
	CHECK(locklayout_to_json(NULL) == NULL);
	free(json);

	/* Corrupt / malformed / unsupported input falls back to defaults. */
	CHECK(!locklayout_parse("", &p));
	CHECK(p.cards[LOCKLAYOUT_CARD_MEDIA].visible == d.cards[LOCKLAYOUT_CARD_MEDIA].visible);
	CHECK(!locklayout_parse("{", &p));
	CHECK(!locklayout_parse("not json", &p));
	CHECK(!locklayout_parse("[]", &p));
	CHECK(!locklayout_parse("{\"version\":99}", &p));
	/* Wrong-typed optional sections are ignored, leaving defaults. */
	CHECK(locklayout_parse("{\"version\":1,\"cards\":\"bad\"}", &p));
	CHECK(p.cards[LOCKLAYOUT_CARD_MONITOR].visible);
	/* Unknown keys ignored; out-of-range values clamped; invalid colors ignored. */
	CHECK(locklayout_parse(
		"{\"version\":1,\"extra\":{\"deep\":[1,2,3]},"
		"\"style\":{\"opacity\":9,\"font_scale\":0.01,\"radius\":999,"
		"\"bg_color\":\"red\",\"fg_color\":\"#aabbcc\"}}", &p));
	CHECK(p.style.opacity <= LOCKLAYOUT_OPACITY_MAX);
	CHECK(p.style.font_scale >= LOCKLAYOUT_FONT_SCALE_MIN);
	CHECK(p.style.radius <= LOCKLAYOUT_RADIUS_MAX);
	CHECK(!strcmp(p.style.bg_color, d.style.bg_color));
	CHECK_STR(p.style.fg_color, "#aabbcc");

	/* File store in an isolated XDG_CONFIG_HOME. */
	char tmpl[] = "/tmp/polaris-ll-XXXXXX";
	char *root = mkdtemp(tmpl);
	CHECK(root != NULL);
	if (!root) {
		TEST_MAIN_END();
	}
	CHECK(setenv("XDG_CONFIG_HOME", root, 1) == 0);
	char path[LOCKLAYOUT_PATH_MAX];
	CHECK(locklayout_path(path, sizeof(path)) == path);
	CHECK(locklayout_path(path, 8) == NULL);
	struct locklayout loaded;
	CHECK(!locklayout_load(&loaded)); /* missing -> defaults */
	CHECK(loaded.cards[LOCKLAYOUT_CARD_MONITOR].visible);
	struct locklayout save = d;
	CHECK(locklayout_card_set(&save, "media", true, 0.3, 0.4, 0.25, 0.2));
	CHECK(locklayout_save(&save));
	CHECK(locklayout_path(path, sizeof(path)) != NULL);
	struct stat st;
	CHECK(stat(path, &st) == 0);
	CHECK((st.st_mode & 0777) == 0600);
	CHECK(locklayout_load(&loaded));
	CHECK(fabs(loaded.cards[LOCKLAYOUT_CARD_MEDIA].x - 0.3) < 1e-6);
	CHECK(loaded.cards[LOCKLAYOUT_CARD_MEDIA].visible);

	/* A symlink at the destination is replaced, and load refuses symlinks. */
	char victim[LOCKLAYOUT_PATH_MAX];
	snprintf(victim, sizeof(victim), "%s/victim.txt", root);
	write_all(victim, "keep");
	unlink(path);
	CHECK(symlink(victim, path) == 0);
	CHECK(!locklayout_load(&loaded)); /* symlink refused -> defaults */
	CHECK(!loaded.cards[LOCKLAYOUT_CARD_MEDIA].visible);
	struct locklayout save2 = d;
	CHECK(locklayout_card_set(&save2, "quote", false, 0.1, 0.1, 0.2, 0.1));
	CHECK(locklayout_save(&save2));
	CHECK(lstat(path, &st) == 0 && S_ISREG(st.st_mode));
	char *victim_data = read_all(victim);
	CHECK_STR(victim_data, "keep");
	free(victim_data);
	CHECK(locklayout_load(&loaded));
	CHECK(!loaded.cards[LOCKLAYOUT_CARD_QUOTE].visible);

	/* Corrupt file -> defaults + false. */
	write_all(path, "{\"version\":1,\"cards\":[{\"id\":\"monitor\"");
	CHECK(!locklayout_load(&loaded));
	CHECK(loaded.cards[LOCKLAYOUT_CARD_MONITOR].visible);

	/* Custom cards: defaults have none. */
	CHECK(d.custom_count == 0);
	locklayout_defaults(&d);
	CHECK(d.custom_count == 0);

	/* Custom card roundtrip, escaping and normalization. */
	{
		const char *cj =
			"{\"version\":1,\"custom_cards\":["
			"{\"id\":\"note-1\",\"type\":\"TEXT\",\"title\":\"Hi \\\"there\\\"\","
			"\"content\":\"line1\\nline2\\t\\\\end\",\"color\":\"#ff8800\","
			"\"visible\":true,\"x\":0.1,\"y\":0.2,\"w\":0.25,\"h\":0.15,"
			"\"opacity\":0.7,\"blur\":true,\"radius\":12,\"font_scale\":1.2},"
			"{\"type\":\"bogus\",\"x\":9,\"y\":-3,\"w\":5,\"h\":0.001,"
			"\"opacity\":9,\"radius\":-4,\"font_scale\":99,\"color\":\"bad\"},"
			"{\"id\":\"c3\",\"type\":\"stat\",\"title\":\"CPU\",\"content\":\"cpu\"},"
			"{\"type\":\"image\",\"content\":\"/tmp/x.png\"},"
			"{\"type\":\"clock\",\"content\":\"both\"},"
			"{\"type\":\"countdown\",\"content\":\"2030-01-01 00:00\"},"
			"{\"type\":\"weather\",\"content\":\"Clear\"},"
			"{\"type\":\"notifications\"},"
			"{\"type\":\"quote\",\"content\":\"overflow\"},"
			"{\"type\":\"notes\",\"content\":\"ninth\"}"
			"]}";
		struct locklayout cl;
		CHECK(locklayout_parse(cj, &cl));
		CHECK(cl.custom_count == LOCKLAYOUT_MAX_CUSTOM);
		CHECK_STR(cl.custom[0].id, "note-1");
		CHECK_STR(cl.custom[0].type, "text");
		CHECK_STR(cl.custom[0].title, "Hi \"there\"");
		CHECK_STR(cl.custom[0].content, "line1\nline2\t\\end");
		CHECK_STR(cl.custom[0].color, "#ff8800");
		CHECK(cl.custom[0].visible);
		CHECK(cl.custom[0].blur);
		CHECK(fabs(cl.custom[0].opacity - 0.7) < 1e-9);
		CHECK(fabs(cl.custom[0].font_scale - 1.2) < 1e-9);
		/* Invalid type falls back to text; out-of-range values clamp. */
		CHECK_STR(cl.custom[1].type, "text");
		CHECK(cl.custom[1].w <= LOCKLAYOUT_CARD_MAX_SIZE + 1e-9);
		CHECK(cl.custom[1].h >= LOCKLAYOUT_CUSTOM_CARD_MIN_H - 1e-9);
		CHECK(cl.custom[1].x >= 0 && cl.custom[1].y >= 0);
		CHECK(cl.custom[1].x + cl.custom[1].w <= 1.0000001);
		CHECK(cl.custom[1].y + cl.custom[1].h <= 1.0000001);
		CHECK(cl.custom[1].opacity <= LOCKLAYOUT_OPACITY_MAX + 1e-9);
		CHECK(cl.custom[1].radius >= LOCKLAYOUT_RADIUS_MIN - 1e-9);
		CHECK(cl.custom[1].font_scale <= LOCKLAYOUT_FONT_SCALE_MAX + 1e-9);
		CHECK_STR(cl.custom[1].color, "");
		CHECK(cl.custom[1].id[0] != 0);
		CHECK_STR(cl.custom[2].id, "c3");
		/* Serialize -> parse again preserves custom cards. */
		char *out = locklayout_to_json(&cl);
		CHECK(out != NULL);
		struct locklayout back;
		CHECK(locklayout_parse(out, &back));
		CHECK(back.custom_count == LOCKLAYOUT_MAX_CUSTOM);
		CHECK_STR(back.custom[0].title, "Hi \"there\"");
		CHECK_STR(back.custom[0].content, "line1\nline2\t\\end");
		CHECK_STR(back.custom[2].id, "c3");
		CHECK_STR(back.custom[2].type, "stat");
		CHECK_STR(back.custom[7].type, "notifications");
		free(out);
		/* Control characters are sanitized, unknown keys ignored. */
		const char *bad = "{\"version\":1,\"custom_cards\":[{\"type\":\"text\","
			"\"title\":\"a\\u0001b\",\"content\":\"ok\\r\\nnext\",\"junk\":{\"x\":[1,2]}}]}";
		struct locklayout cb;
		CHECK(locklayout_parse(bad, &cb));
		CHECK(cb.custom_count == 1);
		CHECK(strchr(cb.custom[0].title, 1) == NULL);
		CHECK(strlen(cb.custom[0].content) > 0);
		/* Not an array -> ignored, rest still parses. */
		const char *na = "{\"version\":1,\"custom_cards\":\"no\",\"cards\":[{\"id\":\"media\",\"visible\":true}]}";
		struct locklayout cn;
		CHECK(locklayout_parse(na, &cn));
		CHECK(cn.custom_count == 0);
		CHECK(cn.cards[LOCKLAYOUT_CARD_MEDIA].visible);
		/* Custom data survives save/load through the real file. */
		CHECK(locklayout_save(&cl));
		struct locklayout loaded2;
		CHECK(locklayout_load(&loaded2));
		CHECK(loaded2.custom_count == LOCKLAYOUT_MAX_CUSTOM);
		CHECK_STR(loaded2.custom[0].content, "line1\nline2\t\\end");
	}

	/* Clean up. */
	unlink(victim);
	unlink(path);
	char dir[LOCKLAYOUT_PATH_MAX];
	snprintf(dir, sizeof(dir), "%s/polaris", root);
	rmdir(dir);
	rmdir(root);
	TEST_MAIN_END();
}
