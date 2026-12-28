#include "test.h"
#include "atlas_mesh.h"
#include "util.h"

#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void put_file(const char *dir, const char *node, const char *json) {
	char sub[512];
	snprintf(sub, sizeof(sub), "%s/%s", dir, node);
	mkdir_p(sub, 0700);
	char path[700];
	snprintf(path, sizeof(path), "%s/status.json", sub);
	write_file_atomic_str(path, json);
}

int main(void) {
	char tmpl[] = "/tmp/polaris-mesh-XXXXXX";
	char *root = mkdtemp(tmpl);
	CHECK(root != NULL);
	unsetenv("MIRA_CACHE_DIR");
	setenv("ATLAS_CACHE_DIR", root, 1);
	setenv("HOME", "/home/user", 1);

	CHECK_STR(atlas_mesh_node_label("atlas-terminal"), "Terminal");
	CHECK_STR(atlas_mesh_node_label("atfind"), "AT-Find");
	CHECK_STR(atlas_mesh_node_label("atlas-bg"), "Mira");
	CHECK_STR(atlas_mesh_node_label("atlas-sigil"), "Sigil");
	CHECK_STR(atlas_mesh_node_label("atlas-edit"), "Lyra");
	CHECK_STR(atlas_mesh_node_label("atlas-disk"), "Quasar");
	CHECK_STR(atlas_mesh_node_label("atlas-monitor"), "Orion");
	CHECK_STR(atlas_mesh_node_label("atex"), "ATEX");
	CHECK(atlas_mesh_node_label("nope") == NULL);

	char *cr = atlas_mesh_cache_root();
	CHECK(cr != NULL && strcmp(cr, root) == 0);
	free(cr);
	unsetenv("ATLAS_CACHE_DIR");
	setenv("XDG_CACHE_HOME", "/tmp/xdg-cache", 1);
	cr = atlas_mesh_cache_root();
	CHECK(cr != NULL && strcmp(cr, "/tmp/xdg-cache") == 0);
	free(cr);
	unsetenv("XDG_CACHE_HOME");
	cr = atlas_mesh_cache_root();
	CHECK(cr != NULL && strcmp(cr, "/home/user/.cache") == 0);
	free(cr);
	setenv("ATLAS_CACHE_DIR", root, 1);

	char js[1024];
	pid_t me = getpid();
	snprintf(js, sizeof(js),
		"{\"node\":\"atlas-terminal\",\"contract\":1,\"version\":\"0.9.0\","
		"\"present\":true,\"pid\":%d,\"updated\":1700000001,\"windows\":2,"
		"\"cwd\":\"/home/user/project\",\"branch\":\"main\",\"theme\":\"atlas\"}",
		(int)me);
	put_file(root, "atlas-terminal", js);
	put_file(root, "atfind",
		"{\"node\":\"atfind\",\"contract\":1,\"version\":\"0.3.0\","
		"\"present\":true,\"index\":4,\"entries\":4510,"
		"\"root\":\"/home/user/Projects\"}");
	snprintf(js, sizeof(js),
		"{\"node\":\"atlas-bg\",\"contract\":1,\"version\":\"0.8.0\","
		"\"present\":true,\"pid\":%d,\"updated\":1700000002,"
		"\"wallpaper\":\"/pics/aurora.png\",\"state\":\"live\"}",
		(int)me);
	put_file(root, "atlas-bg", js);
	put_file(root, "atlas-sigil",
		"{\"node\":\"atlas-sigil\",\"contract\":1,\"version\":\"0.9.0\","
		"\"present\":true,\"updated\":1700000003,\"stage\":\"prototype\","
		"\"cipher\":\"sigil-core-v0.1\"}");
	snprintf(js, sizeof(js),
		"{\"node\":\"atlas-edit\",\"contract\":1,\"version\":\"0.6.0\","
		"\"present\":true,\"pid\":%d,\"updated\":1700000004,"
		"\"path\":\"/home/user/x.c\",\"modified\":true,\"line\":12}",
		(int)me);
	put_file(root, "atlas-edit", js);
	snprintf(js, sizeof(js),
		"{\"node\":\"atlas-disk\",\"contract\":1,\"version\":\"0.4.0\","
		"\"present\":true,\"pid\":%d,\"state\":\"scanning\",\"files\":123}",
		(int)me);
	put_file(root, "atlas-disk", js);
	snprintf(js, sizeof(js),
		"{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\"0.5.0\","
		"\"present\":true,\"pid\":%d,\"updated\":1700000001,\"state\":\"live\","
		"\"cpu\":12.5,\"mem_pct\":31.8}",
		(int)me);
	put_file(root, "atlas-monitor", js);
	snprintf(js, sizeof(js),
		"{\"node\":\"atex\",\"contract\":1,\"version\":\"0.1.0\","
		"\"present\":true,\"pid\":%d,\"cwd\":\"/home/user/atex\"}",
		(int)me);
	put_file(root, "atex", js);

	/* Parser validation. */
	struct atlas_mesh_peer p;
	/* Use our own pid so liveness is deterministic. */
	char good[512];
	snprintf(good, sizeof(good),
		"{\"node\":\"atlas-terminal\",\"contract\":1,\"present\":true,"
		"\"version\":\"1.0\",\"pid\":%d,\"cwd\":\"/tmp/a\",\"branch\":null}",
		(int)me);
	CHECK(atlas_mesh_parse_status(good, "atlas-terminal", &p));
	CHECK_STR(p.node, "atlas-terminal");
	CHECK_STR(p.label, "Terminal");
	CHECK_STR(p.version, "1.0");
	CHECK_STR(p.cwd, "/tmp/a");
	CHECK_STR(p.branch, "");
	CHECK(p.pid == (int)me);
	CHECK(!atlas_mesh_parse_status(good, "atlas-edit", &p));
	CHECK(!atlas_mesh_parse_status(
		"{\"node\":\"atlas-terminal\",\"contract\":2,\"present\":true}", NULL, &p));
	CHECK(!atlas_mesh_parse_status(
		"{\"node\":\"atlas-terminal\",\"contract\":1,\"present\":false}", NULL, &p));
	CHECK(!atlas_mesh_parse_status(
		"{\"node\":\"atlas-terminal\",\"contract\":1,\"present\":true,"
		"\"pid\":2147483647}", "atlas-terminal", &p));
	CHECK(!atlas_mesh_parse_status(
		"{\"node\":\"atlas-terminal\",\"contract\":1,\"present\":true", NULL, &p));
	CHECK(!atlas_mesh_parse_status(
		"{\"node\":\"atlas-terminal\",\"contract\":1,\"present\":true} junk",
		NULL, &p));
	CHECK(!atlas_mesh_parse_status(
		"{\"node\":\"unknown-node\",\"contract\":1,\"present\":true}", NULL, &p));
	CHECK(atlas_mesh_parse_status(
		"{\"node\":\"atfind\",\"contract\":1,\"present\":true,"
		"\"entries\":10,\"root\":\"/a\"}", "atfind", &p));
	CHECK(p.pid == 0 && strstr(p.summary, "10 entries") != NULL);
	/* Nested values and escaped strings are tolerated. */
	CHECK(atlas_mesh_parse_status(
		"{\"node\":\"atlas-edit\",\"meta\":{\"a\":[1,2,{\"b\":\"x}\"}]},"
		"\"contract\":1,\"present\":true,\"path\":\"/tmp/a\\\"b.c\","
		"\"modified\":false}", "atlas-edit", &p));
	CHECK_STR(p.cwd, "");
	CHECK(strstr(p.summary, "modified") == NULL);

	struct atlas_mesh_list list;
	memset(&list, 0, sizeof(list));
	atlas_mesh_scan(&list);
	CHECK(list.count == 8);

	int i = atlas_mesh_find(&list, "atlas-terminal");
	CHECK(i >= 0);
	if (i >= 0) {
		CHECK_STR(list.peers[i].label, "Terminal");
		CHECK(list.peers[i].pid == (int)me);
		CHECK(list.peers[i].updated == 1700000001);
		CHECK_STR(list.peers[i].cwd, "/home/user/project");
		CHECK_STR(list.peers[i].branch, "main");
		CHECK(strstr(list.peers[i].summary, "~/project") != NULL);
		CHECK(strstr(list.peers[i].summary, "main") != NULL);
	}
	i = atlas_mesh_find(&list, "atfind");
	CHECK(i >= 0 && list.peers[i].pid == 0);
	if (i >= 0) CHECK(strstr(list.peers[i].summary, "4510 entries") != NULL &&
		strstr(list.peers[i].summary, "~/Projects") != NULL);
	i = atlas_mesh_find(&list, "atlas-bg");
	CHECK(i >= 0);
	if (i >= 0) CHECK(strstr(list.peers[i].summary, "aurora.png") != NULL &&
		strstr(list.peers[i].summary, "live") != NULL);
	i = atlas_mesh_find(&list, "atlas-sigil");
	CHECK(i >= 0 && list.peers[i].pid == 0);
	if (i >= 0) CHECK(strstr(list.peers[i].summary, "prototype") != NULL &&
		strstr(list.peers[i].summary, "sigil-core") != NULL);
	i = atlas_mesh_find(&list, "atlas-edit");
	CHECK(i >= 0);
	if (i >= 0) CHECK(strstr(list.peers[i].summary, "x.c") != NULL &&
		strstr(list.peers[i].summary, "modified") != NULL);
	i = atlas_mesh_find(&list, "atlas-disk");
	CHECK(i >= 0);
	if (i >= 0) CHECK(strstr(list.peers[i].summary, "scanning") != NULL &&
		strstr(list.peers[i].summary, "123 files") != NULL);
	i = atlas_mesh_find(&list, "atlas-monitor");
	CHECK(i >= 0);
	if (i >= 0) CHECK(strstr(list.peers[i].summary, "cpu 12.5%") != NULL &&
		strstr(list.peers[i].summary, "mem 31.8%") != NULL);
	i = atlas_mesh_find(&list, "atex");
	CHECK(i >= 0 && strstr(list.peers[i].summary, "~/atex") != NULL);

	/* Unchanged files (same inode/size/mtime) reuse the parsed entry. */
	char mpath[700];
	snprintf(mpath, sizeof(mpath), "%s/atlas-monitor/status.json", root);
	struct stat mst;
	CHECK(stat(mpath, &mst) == 0);
	char alt[1024];
	snprintf(alt, sizeof(alt),
		"{\"node\":\"atlas-monitor\",\"contract\":1,\"version\":\"0.5.0\","
		"\"present\":true,\"pid\":%d,\"updated\":1700000099,\"state\":\"live\","
		"\"cpu\":98.5,\"mem_pct\":31.8}", (int)me);
	/* Pad/trim to the exact previous length so the stat identity matches. */
	CHECK(strlen(alt) <= (size_t)mst.st_size);
	while (strlen(alt) < (size_t)mst.st_size) {
		size_t l = strlen(alt);
		if (l + 2 >= sizeof(alt)) break;
		alt[l] = ' ';
		alt[l + 1] = 0;
	}
	if (strlen(alt) == (size_t)mst.st_size) {
		int fd = open(mpath, O_WRONLY | O_TRUNC);
		CHECK(fd >= 0);
		if (fd >= 0) {
			CHECK(write(fd, alt, strlen(alt)) == (ssize_t)strlen(alt));
			close(fd);
			struct timespec ts[2];
			ts[0] = mst.st_atim;
			ts[1] = mst.st_mtim;
			CHECK(utimensat(AT_FDCWD, mpath, ts, 0) == 0);
			atlas_mesh_scan(&list);
			i = atlas_mesh_find(&list, "atlas-monitor");
			CHECK(i >= 0);
			if (i >= 0) {
				CHECK(list.peers[i].updated == 1700000001);
				CHECK(strstr(list.peers[i].summary, "cpu 12.5%") != NULL);
			}
		}
	}

	/* Dead pid, present:false, wrong contract, corrupt file and missing file
	 * all drop out on the next scan. */
	snprintf(js, sizeof(js),
		"{\"node\":\"atlas-terminal\",\"contract\":1,\"present\":true,"
		"\"pid\":2147483647,\"cwd\":\"/x\"}");
	put_file(root, "atlas-terminal", js);
	put_file(root, "atlas-bg",
		"{\"node\":\"atlas-bg\",\"contract\":1,\"present\":false,\"pid\":1}");
	put_file(root, "atfind",
		"{\"node\":\"atfind\",\"contract\":2,\"present\":true,\"entries\":1}");
	put_file(root, "atlas-sigil", "{not json");
	unlink("/dev/null/nope");
	atlas_mesh_scan(&list);
	CHECK(atlas_mesh_find(&list, "atlas-terminal") < 0);
	CHECK(atlas_mesh_find(&list, "atlas-bg") < 0);
	CHECK(atlas_mesh_find(&list, "atfind") < 0);
	CHECK(atlas_mesh_find(&list, "atlas-sigil") < 0);
	CHECK(list.count == 4);

	/* Output helpers. */
	struct strbuf sb;
	strbuf_init(&sb);
	atlas_mesh_append_array(&list, &sb);
	CHECK(sb.data && strstr(sb.data, "\"node\":\"atlas-monitor\"") != NULL);
	CHECK(strstr(sb.data, "\"label\":\"Orion\"") != NULL);
	strbuf_reset(&sb);
	atlas_mesh_labels(&list, &sb, ", ");
	CHECK(sb.data && strstr(sb.data, "Lyra") != NULL);
	CHECK(strstr(sb.data, "Quasar") != NULL);
	strbuf_free(&sb);
	char *text = atlas_mesh_text(&list);
	CHECK(text && strstr(text, "mesh 4") != NULL);
	CHECK(text && strstr(text, "Orion") != NULL);
	free(text);

	struct atlas_mesh_list empty;
	memset(&empty, 0, sizeof(empty));
	strbuf_init(&sb);
	atlas_mesh_labels(&empty, &sb, " ");
	CHECK_STR(sb.data, "none");
	atlas_mesh_append_array(&empty, &sb);
	CHECK(strstr(sb.data, "[]") != NULL);
	strbuf_free(&sb);
	text = atlas_mesh_text(&empty);
	CHECK(text && strstr(text, "mesh 0") != NULL);
	free(text);

	/* Own cache dir cleanup not needed under /tmp. */
	return g_failures ? 1 : 0;
}
