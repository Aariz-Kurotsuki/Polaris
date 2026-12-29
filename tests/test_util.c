#include "test.h"
#include "util.h"

#include <cairo/cairo.h>
#include <dirent.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

	/* Private runtime dir: created 0700, tightened, rejects symlink/file. */
	char tmpl3[] = "/tmp/polaris-test-XXXXXX";
	char *pd = mkdtemp(tmpl3);
	CHECK(pd != NULL);
	if (pd) {
		char priv[300];
		snprintf(priv, sizeof(priv), "%s/priv", pd);
		CHECK(polaris_ensure_private_dir(priv));
		struct stat st;
		CHECK(lstat(priv, &st) == 0 && S_ISDIR(st.st_mode) &&
			(st.st_mode & 0777) == 0700);
		chmod(priv, 0755);
		CHECK(polaris_ensure_private_dir(priv));
		CHECK(lstat(priv, &st) == 0 && (st.st_mode & 0777) == 0700);
		char real[300], link[300], file[300];
		snprintf(real, sizeof(real), "%s/real", pd);
		snprintf(link, sizeof(link), "%s/link", pd);
		CHECK(mkdir(real, 0755) == 0);
		CHECK(symlink(real, link) == 0);
		CHECK(!polaris_ensure_private_dir(link));
		CHECK(lstat(real, &st) == 0 && (st.st_mode & 0777) == 0755);
		snprintf(file, sizeof(file), "%s/file", pd);
		FILE *ff = fopen(file, "w");
		CHECK(ff != NULL);
		if (ff) fclose(ff);
		CHECK(!polaris_ensure_private_dir(file));
		unlink(file);
		unlink(link);
		rmdir(real);
		rmdir(priv);
		rmdir(pd);
	}

	/* Atomic PNG write: 0600 file, no symlink following at destination. */
	char tmpl4[] = "/tmp/polaris-test-XXXXXX";
	char *d4 = mkdtemp(tmpl4);
	CHECK(d4 != NULL);
	if (d4) {
		char pngp[300], victim[300], pnglink[300], missing[300];
		snprintf(pngp, sizeof(pngp), "%s/out.png", d4);
		cairo_surface_t *cs = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 8, 8);
		CHECK(cairo_surface_status(cs) == CAIRO_STATUS_SUCCESS);
		CHECK(write_png_atomic(pngp, cs));
		struct stat st;
		CHECK(lstat(pngp, &st) == 0 && S_ISREG(st.st_mode) &&
			(st.st_mode & 0777) == 0600 && st.st_size > 8);
		DIR *dd = opendir(d4);
		CHECK(dd != NULL);
		int entries = 0;
		if (dd) {
			struct dirent *de;
			while ((de = readdir(dd)))
				if (strcmp(de->d_name, ".") && strcmp(de->d_name, ".."))
					entries++;
			closedir(dd);
		}
		CHECK(entries == 1);
		snprintf(victim, sizeof(victim), "%s/victim", d4);
		CHECK(write_file_atomic_str(victim, "keep"));
		snprintf(pnglink, sizeof(pnglink), "%s/link.png", d4);
		CHECK(symlink(victim, pnglink) == 0);
		CHECK(write_png_atomic(pnglink, cs));
		struct stat ls;
		CHECK(lstat(pnglink, &ls) == 0 && S_ISREG(ls.st_mode));
		size_t vl = 0;
		char *vdata = read_file(victim, 64, &vl);
		CHECK(vdata != NULL && vl == 4 && memcmp(vdata, "keep", 4) == 0);
		free(vdata);
		snprintf(missing, sizeof(missing), "%s/nope/x.png", d4);
		CHECK(!write_png_atomic(missing, cs));
		cairo_surface_t *bad = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 0, 0);
		CHECK(!write_png_atomic(pngp, bad));
		cairo_surface_destroy(bad);
		cairo_surface_destroy(cs);
		unlink(pnglink);
		unlink(victim);
		unlink(pngp);
		rmdir(d4);
	}

	TEST_MAIN_END();
}
