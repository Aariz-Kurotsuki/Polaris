#include "test.h"
#include "desktop.h"
#include "util.h"

#include <stdlib.h>
#include <unistd.h>

static void write_entry(const char *dir, const char *file, const char *content) {
	char *p = path_join(dir, file);
	CHECK(write_file_atomic_str(p, content));
	free(p);
}

int main(void) {
	char tmpl[] = "/tmp/polaris-desk-XXXXXX";
	char *root = mkdtemp(tmpl);
	CHECK(root != NULL);
	if (!root) return 1;
	char apps[256];
	snprintf(apps, sizeof(apps), "%s/applications", root);
	char sub[256];
	snprintf(sub, sizeof(sub), "%s/applications/kde", root);
	CHECK(mkdir_p(sub, 0700));
	write_entry(apps, "foot.desktop",
		"[Desktop Entry]\nType=Application\nName=Foot\n"
		"Exec=foot --server %u\nIcon=foot\nCategories=System;TerminalEmulator;\n");
	write_entry(apps, "firefox.desktop",
		"[Desktop Entry]\nType=Application\nName=Firefox\n"
		"Exec=firefox %u\nCategories=Network;WebBrowser;\n");
	write_entry(apps, "hidden.desktop",
		"[Desktop Entry]\nType=Application\nName=Hidden\nExec=hidden\nNoDisplay=true\n");
	write_entry(apps, "bad.desktop", "not a desktop file\n");
	write_entry(apps, "link.desktop",
		"[Desktop Entry]\nType=Link\nName=Link\nExec=x\n");
	write_entry(apps, "quoted.desktop",
		"[Desktop Entry]\nType=Application\nName=Quoted App\n"
		"Exec=\"my app\" --opt='a b' --file=%f 100%%\n");
	write_entry(sub, "org.kde.kate.desktop",
		"[Desktop Entry]\nType=Application\nName=Kate\nExec=kate %F\n"
		"Categories=Utility;TextEditor;\n");

	/* Parser details. */
	struct desktop_entry e;
	char *fp = path_join(apps, "foot.desktop");
	CHECK(desktop_parse_file(fp, "foot.desktop", &e));
	CHECK_STR(e.name, "Foot");
	CHECK(e.terminal == false);
	char **argv = NULL;
	int argc = 0;
	CHECK(desktop_build_argv(&e, &argv, &argc));
	CHECK(argc == 2);
	if (argc == 2) {
		CHECK_STR(argv[0], "foot");
		CHECK_STR(argv[1], "--server");
	}
	desktop_argv_free(argv, argc);
	desktop_entry_free(&e);

	setenv("XDG_DATA_HOME", root, 1);
	setenv("XDG_DATA_DIRS", "/nonexistent-polaris-data", 1);
	struct desktop_list list;
	int count = desktop_list_load(&list);
	CHECK(count == 4); /* foot, firefox, quoted, kde-org.kde.kate */
	CHECK(desktop_list_find(&list, "hidden.desktop") == NULL);
	CHECK(desktop_list_find(&list, "bad.desktop") == NULL);
	CHECK(desktop_list_find(&list, "kde-org.kde.kate.desktop") != NULL);

	struct desktop_entry *q = desktop_list_find(&list, "quoted.desktop");
	CHECK(q != NULL);
	if (q) {
		CHECK(desktop_build_argv(q, &argv, &argc));
		CHECK(argc == 4);
		if (argc == 4) {
			CHECK_STR(argv[0], "my app");
			CHECK_STR(argv[1], "--opt=a b");
			CHECK_STR(argv[2], "--file=");
			CHECK_STR(argv[3], "100%");
		}
		desktop_argv_free(argv, argc);
	}

	int idx[8];
	int n = desktop_search(&list, "", idx, 8);
	CHECK(n == 4);
	n = desktop_search(&list, "fire", idx, 8);
	CHECK(n >= 1);
	if (n >= 1) {
		struct desktop_entry *m = &list.items[idx[0]];
		CHECK_STR(m->id, "firefox.desktop");
	}
	n = desktop_search(&list, "term", idx, 8);
	CHECK(n >= 1);
	if (n >= 1)
		CHECK_STR(list.items[idx[0]].id, "foot.desktop");
	n = desktop_search(&list, "editor", idx, 8);
	CHECK(n >= 1);
	if (n >= 1)
		CHECK_STR(list.items[idx[0]].id, "kde-org.kde.kate.desktop");
	n = desktop_search(&list, "zzzznotfound", idx, 8);
	CHECK(n == 0);
	/* Multi-token match must match all tokens. */
	n = desktop_search(&list, "fire browser", idx, 8);
	CHECK(n == 1);
	n = desktop_search(&list, "fire terminal", idx, 8);
	CHECK(n == 0);

	desktop_list_free(&list);
	unlink(fp);
	free(fp);
	char *p;
	p = path_join(apps, "hidden.desktop"); unlink(p); free(p);
	p = path_join(apps, "bad.desktop"); unlink(p); free(p);
	p = path_join(apps, "link.desktop"); unlink(p); free(p);
	p = path_join(apps, "quoted.desktop"); unlink(p); free(p);
	p = path_join(apps, "foot.desktop"); unlink(p); free(p);
	p = path_join(apps, "firefox.desktop"); unlink(p); free(p);
	p = path_join(sub, "org.kde.kate.desktop"); unlink(p); free(p);
	rmdir(sub);
	rmdir(apps);
	rmdir(root);
	TEST_MAIN_END();
}
