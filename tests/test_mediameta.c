#include "test.h"
#include "mediameta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

int main(void) {
	char tmpl[] = "/tmp/polaris-mm-XXXXXX";
	char *root = mkdtemp(tmpl);
	CHECK(root != NULL);
	if (!root) {
		TEST_MAIN_END();
	}
	CHECK(setenv("XDG_CACHE_HOME", root, 1) == 0);

	/* Missing file: inactive, Stopped, no crash on NULL. */
	struct mediameta m;
	CHECK(!mediameta_read(&m));
	CHECK(!m.active);
	CHECK_STR(m.status, "Stopped");
	CHECK(!mediameta_read(NULL));
	CHECK(!mediameta_write(NULL));

	/* Round trip through the atomic cache file. */
	memset(&m, 0, sizeof(m));
	m.active = true;
	snprintf(m.title, sizeof(m.title), "Song \"One\"\nline2");
	snprintf(m.artist, sizeof(m.artist), "Artist\tName");
	snprintf(m.status, sizeof(m.status), "Playing");
	snprintf(m.art_file, sizeof(m.art_file), "/tmp/cache/polaris/media-art/art-0123456789abcdef.png");
	CHECK(mediameta_write(&m));
	char path[512];
	snprintf(path, sizeof(path), "%s/polaris/media.state", root);
	struct stat st;
	CHECK(stat(path, &st) == 0);
	struct mediameta r;
	CHECK(mediameta_read(&r));
	CHECK(r.active);
	CHECK_STR(r.title, "Song \"One\" line2");
	CHECK_STR(r.artist, "Artist Name");
	CHECK_STR(r.status, "Playing");
	CHECK_STR(r.art_file, "/tmp/cache/polaris/media-art/art-0123456789abcdef.png");

	/* Inactive snapshots clear title/artist/art regardless of file contents. */
	FILE *f = fopen(path, "wb");
	CHECK(f != NULL);
	if (f) {
		fputs("active=0\ntitle=Hidden\nartist=Ghost\nstatus=Playing\nart_file=/tmp/leak.png\n", f);
		fclose(f);
	}
	CHECK(mediameta_read(&r));
	CHECK(!r.active);
	CHECK_STR(r.title, "");
	CHECK_STR(r.artist, "");
	CHECK_STR(r.status, "Stopped");
	CHECK_STR(r.art_file, "");

	/* Unknown keys ignored; control bytes stripped; missing status defaults. */
	f = fopen(path, "wb");
	CHECK(f != NULL);
	if (f) {
		fputs("active=1\nfoo=bar\ntitle=A\x01" "B\nstatus=\nart_file=/tmp/a\x02" "b\tc.png\n", f);
		fclose(f);
	}
	CHECK(mediameta_read(&r));
	CHECK(r.active);
	CHECK_STR(r.title, "AB");
	CHECK_STR(r.status, "Stopped");
	CHECK_STR(r.art_file, "/tmp/ab c.png");

	/* Oversized file is rejected without loading huge data. */
	f = fopen(path, "wb");
	if (f) {
		for (int i = 0; i < 40000; i++)
			fputc('x', f);
		fclose(f);
	}
	CHECK(!mediameta_read(&r));

	unlink(path);
	char dir[512];
	snprintf(dir, sizeof(dir), "%s/polaris", root);
	rmdir(dir);
	rmdir(root);
	TEST_MAIN_END();
}
