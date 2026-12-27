#include "test.h"
#include "util.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void) {
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "hello");
	strbuf_appendf(&sb, " %d %s", 42, "world");
	CHECK_STR(sb.data, "hello 42 world");
	strbuf_reset(&sb);
	CHECK(sb.len == 0 && sb.data[0] == 0);
	strbuf_free(&sb);

	char *pj = path_join("/a", "b");
	CHECK_STR(pj, "/a/b");
	free(pj);
	pj = path_join("/a/", "b");
	CHECK_STR(pj, "/a/b");
	free(pj);
	pj = path_join("/a", "/b");
	CHECK_STR(pj, "/b");
	free(pj);
	pj = path_dirname("/a/b/c");
	CHECK_STR(pj, "/a/b");
	free(pj);

	char t1[] = "  hi there \t";
	CHECK_STR(trim_inplace(t1), "hi there");
	CHECK(parse_bool("on", false) == true);
	CHECK(parse_bool("OFF", true) == false);
	CHECK(parse_bool("garbage", true) == true);
	CHECK(parse_bool("1", false) == true);
	CHECK(parse_double("2.5", 1.0, 0.75, 2.0) == 2.0);
	CHECK(parse_double("abc", 1.0, 0.75, 2.0) == 1.0);
	CHECK(parse_double("0.5", 1.0, 0.75, 2.0) == 0.75);
	CHECK(parse_int("999", 5, 0, 100) == 100);
	CHECK(parse_int("-3", 5, 0, 100) == 0);
	CHECK(parse_int("12x", 5, 0, 100) == 5);

	/* Atomic write + read round trip in a temp dir under /tmp. */
	char tmpl[] = "/tmp/polaris-test-XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	if (!dir) return 1;
	char path[256];
	snprintf(path, sizeof(path), "%s/sub/file.txt", dir);
	CHECK(write_file_atomic_str(path, "data\n"));
	size_t len = 0;
	char *got = read_file(path, 1024, &len);
	CHECK(got != NULL && len == 5);
	CHECK_STR(got, "data\n");
	free(got);
	CHECK(read_file("/nonexistent/polaris/nope", 1024, NULL) == NULL);
	unlink(path);
	char sub[256];
	snprintf(sub, sizeof(sub), "%s/sub", dir);
	rmdir(sub);
	rmdir(dir);

	/* Huge file is capped by max_bytes. */
	char tmpl2[] = "/tmp/polaris-test-XXXXXX";
	dir = mkdtemp(tmpl2);
	CHECK(dir != NULL);
	if (!dir) return 1;
	char p2[256];
	snprintf(p2, sizeof(p2), "%s/big", dir);
	FILE *f = fopen(p2, "w");
	CHECK(f != NULL);
	if (f) {
		for (int i = 0; i < 2000; i++)
			fputs("0123456789", f);
		fclose(f);
	}
	got = read_file(p2, 100, &len);
	CHECK(got != NULL && len == 100);
	free(got);
	unlink(p2);
	rmdir(dir);

	struct strbuf js;
	strbuf_init(&js);
	strbuf_append_json_string(&js, "a\"b\\c\n");
	CHECK_STR(js.data, "\"a\\\"b\\\\c\\n\"");
	strbuf_free(&js);

	char field[16];
	sanitize_line_field(field, sizeof(field), "hi\tthere\nnow");
	CHECK_STR(field, "hi there now");

	TEST_MAIN_END();
}
