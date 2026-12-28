#include "test.h"
#include "apps.h"

#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_file(const char *path, const void *data, size_t len) {
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (!f)
		return;
	if (len)
		CHECK(fwrite(data, 1, len, f) == len);
	fclose(f);
}

int main(void) {
	/* Name table: directories and browser documents. */
	CHECK(papps_kind_from_name("/home/u/Desktop", true) == PAPPS_KIND_DIRECTORY);
	CHECK(papps_kind_from_name("/tmp/a/", true) == PAPPS_KIND_DIRECTORY);
	CHECK(papps_kind_from_name("/tmp/page.html", false) == PAPPS_KIND_BROWSER);
	CHECK(papps_kind_from_name("/tmp/PAGE.HTM", false) == PAPPS_KIND_BROWSER);
	CHECK(papps_kind_from_name("site.xhtml", false) == PAPPS_KIND_BROWSER);

	/* Editor documents by extension (case-insensitive). */
	CHECK(papps_kind_from_name("/tmp/notes.txt", false) == PAPPS_KIND_EDITOR);
	CHECK(papps_kind_from_name("/tmp/README.MD", false) == PAPPS_KIND_EDITOR);
	CHECK(papps_kind_from_name("/tmp/code.c", false) == PAPPS_KIND_EDITOR);
	CHECK(papps_kind_from_name("/tmp/cfg.toml", false) == PAPPS_KIND_EDITOR);
	CHECK(papps_kind_from_name("/tmp/run.sh", false) == PAPPS_KIND_EDITOR);

	/* Extension-less well-known text names. */
	CHECK(papps_kind_from_name("Makefile", false) == PAPPS_KIND_EDITOR);
	CHECK(papps_kind_from_name("/src/Dockerfile", false) == PAPPS_KIND_EDITOR);
	CHECK(papps_kind_from_name("LICENSE", false) == PAPPS_KIND_EDITOR);
	/* Dot-files have no extension: unknown -> sniffed later. */
	CHECK(papps_kind_from_name(".bashrc", false) == PAPPS_KIND_UNKNOWN);

	/* Known binary/media types are never sniffed. */
	CHECK(papps_kind_from_name("/tmp/pic.png", false) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_name("/tmp/doc.pdf", false) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_name("/tmp/song.MP3", false) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_name("/tmp/archive.tar.gz", false) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_name("/tmp/sheet.xlsx", false) == PAPPS_KIND_OTHER);

	/* Unknown extensions need a content sniff. */
	CHECK(papps_kind_from_name("/tmp/thing.xyzzy", false) == PAPPS_KIND_UNKNOWN);
	CHECK(papps_kind_from_name("", false) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_name(NULL, false) == PAPPS_KIND_OTHER);

	/* Sniffing: text-like bytes -> editor, binary bytes -> other. */
	const unsigned char text[] = "hello world\n\tindented line\r\nutf8: \xc3\xa9\n";
	CHECK(papps_kind_from_bytes(text, sizeof(text) - 1) == PAPPS_KIND_EDITOR);
	CHECK(papps_kind_from_bytes((const unsigned char *)"", 0) == PAPPS_KIND_EDITOR);
	const unsigned char nul[] = { 'a', 'b', 0, 'c' };
	CHECK(papps_kind_from_bytes(nul, sizeof(nul)) == PAPPS_KIND_OTHER);
	const unsigned char ctl[] = { 'a', 1, 2, 3 };
	CHECK(papps_kind_from_bytes(ctl, sizeof(ctl)) == PAPPS_KIND_OTHER);
	const unsigned char esc[] = { 'a', 0x1b, '[', '3', '1', 'm' };
	CHECK(papps_kind_from_bytes(esc, sizeof(esc)) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_bytes((const unsigned char *)"%PDF-1.7\n", 9) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_bytes((const unsigned char *)"%!PS-Adobe-3.0", 14) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_from_bytes(NULL, 4) == PAPPS_KIND_OTHER);

	/* Path-based classification against real temporary files. */
	char tmpl[] = "/tmp/polaris-apps-XXXXXX";
	char *dir = mkdtemp(tmpl);
	CHECK(dir != NULL);
	if (!dir)
		TEST_MAIN_END();
	char p[512];
	snprintf(p, sizeof(p), "%s", dir);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_DIRECTORY);

	snprintf(p, sizeof(p), "%s/page.html", dir);
	write_file(p, "<html></html>", 13);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_BROWSER);

	snprintf(p, sizeof(p), "%s/notes.txt", dir);
	write_file(p, "text\n", 5);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_EDITOR);

	snprintf(p, sizeof(p), "%s/blob.xyzzy", dir);
	write_file(p, "plain looking text\n", 19);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_EDITOR);

	snprintf(p, sizeof(p), "%s/README", dir);
	write_file(p, "read me\n", 8);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_EDITOR);

	snprintf(p, sizeof(p), "%s/.bashrc", dir);
	write_file(p, "export A=1\n", 11);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_EDITOR);

	snprintf(p, sizeof(p), "%s/empty", dir);
	write_file(p, "", 0);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_EDITOR);

	snprintf(p, sizeof(p), "%s/data.xyzzy", dir);
	const unsigned char bin[] = { 0x7f, 'E', 'L', 'F', 2, 1, 1, 0 };
	write_file(p, bin, sizeof(bin));
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_OTHER);

	snprintf(p, sizeof(p), "%s/pic.png", dir);
	const unsigned char png[] = { 0x89, 'P', 'N', 'G', 0x0d, 0x0a, 0x1a, 0x0a };
	write_file(p, png, sizeof(png));
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_OTHER);

	snprintf(p, sizeof(p), "%s/missing.txt", dir);
	CHECK(papps_kind_for_path(p) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_for_path(NULL) == PAPPS_KIND_OTHER);
	CHECK(papps_kind_for_path("") == PAPPS_KIND_OTHER);

	/* Names. */
	CHECK_STR(papps_kind_name(PAPPS_KIND_DIRECTORY), "directory");
	CHECK_STR(papps_kind_name(PAPPS_KIND_BROWSER), "browser");
	CHECK_STR(papps_kind_name(PAPPS_KIND_EDITOR), "editor");
	CHECK_STR(papps_kind_name(PAPPS_KIND_OTHER), "other");
	CHECK_STR(papps_kind_name(PAPPS_KIND_UNKNOWN), "unknown");

	/* Clean up the temporary files. */
	static const char *files[] = { "page.html", "notes.txt", "blob.xyzzy", "README",
		".bashrc", "empty", "data.xyzzy", "pic.png" };
	for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
		snprintf(p, sizeof(p), "%s/%s", dir, files[i]);
		unlink(p);
	}
	rmdir(dir);
	TEST_MAIN_END();
}