#include "test.h"
#include "desktop.h"
#include "util.h"

#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static void write_entry(const char *dir, const char *file, const char *content) {
	char *p = path_join(dir, file);
	CHECK(write_file_atomic_str(p, content));
	free(p);
}

static void rm_entry(const char *dir, const char *file) {
	char *p = path_join(dir, file);
	unlink(p);
	free(p);
}

struct resolver_probe {
	const char *accept;
	int calls;
	char seen[64];
};

static bool probe_resolver(const char *name, void *user) {
	struct resolver_probe *p = user;
	p->calls++;
	snprintf(p->seen, sizeof(p->seen), "%s", name ? name : "");
	return p->accept && name && strcmp(name, p->accept) == 0;
}

int main(void) {
	char tmpl[] = "/tmp/polaris-desk-XXXXXX";
	char *root = mkdtemp(tmpl);
	CHECK(root != NULL);
	if (!root)
		return 1;

	char user_home[512], sys1[512], sys2[512], extra[512];
	snprintf(user_home, sizeof(user_home), "%s/user", root);
	snprintf(sys1, sizeof(sys1), "%s/sys1", root);
	snprintf(sys2, sizeof(sys2), "%s/sys2", root);
	snprintf(extra, sizeof(extra), "%s/extra", root);
	char apps[600], apps_kde[700], sys1_apps[600], sys2_apps[600];
	snprintf(apps, sizeof(apps), "%s/applications", user_home);
	snprintf(apps_kde, sizeof(apps_kde), "%s/kde", apps);
	snprintf(sys1_apps, sizeof(sys1_apps), "%s/applications", sys1);
	snprintf(sys2_apps, sizeof(sys2_apps), "%s/applications", sys2);
	CHECK(mkdir_p(apps_kde, 0700));
	CHECK(mkdir_p(sys1_apps, 0700));
	CHECK(mkdir_p(sys2_apps, 0700));
	CHECK(mkdir_p(extra, 0700));

	/* Executables used by TryExec tests (absolute and PATH lookup). */
	char exec_ok[600], no_exec[600], path_tool[600];
	snprintf(exec_ok, sizeof(exec_ok), "%s/exec-ok", root);
	snprintf(no_exec, sizeof(no_exec), "%s/noexec", root);
	snprintf(path_tool, sizeof(path_tool), "%s/polaris-tool", root);
	CHECK(write_file_atomic_str(exec_ok, "#!/bin/sh\n"));
	CHECK(write_file_atomic_str(no_exec, "not executable\n"));
	CHECK(write_file_atomic_str(path_tool, "#!/bin/sh\n"));
	CHECK(chmod(exec_ok, 0755) == 0);
	CHECK(chmod(path_tool, 0755) == 0);

	char buf[1024];

	/* ---------------- user dir: visible, hidden and shadowing entries. */
	write_entry(apps, "foot.desktop",
		"[Desktop Entry]\nType=Application\nName=Foot\n"
		"Exec=foot --server %u\nIcon=foot\nCategories=System;TerminalEmulator;\n");
	write_entry(apps, "firefox.desktop",
		"[Desktop Entry]\nType=Application\nName=Firefox\n"
		"Exec=firefox %u\nCategories=Network;WebBrowser;\n");
	write_entry(apps, "hidden.desktop",
		"[Desktop Entry]\nType=Application\nName=Hidden\nExec=hidden\nHidden=true\n");
	write_entry(apps, "nodisplay.desktop",
		"[Desktop Entry]\nType=Application\nName=NoDisplay\nExec=nodisplay\nNoDisplay=true\n");
	write_entry(apps, "bad.desktop", "not a desktop file\n");
	write_entry(apps, "link.desktop",
		"[Desktop Entry]\nType=Link\nName=Link\nExec=x\n");
	write_entry(apps, "quoted.desktop",
		"[Desktop Entry]\nType=Application\nName=Quoted App\n"
		"Exec=\"my app\" --opt='a b' --file=%f 100%%\n");
	/* Shadowing entries: the user file wins even though it is not displayed. */
	write_entry(apps, "shadow-hidden.desktop",
		"[Desktop Entry]\nType=Application\nName=User Hidden\nExec=uh\nHidden=true\n");
	write_entry(apps, "shadow-nodisplay.desktop",
		"[Desktop Entry]\nType=Application\nName=User NoDisplay\nExec=ud\nNoDisplay=true\n");
	write_entry(apps, "shadow-override.desktop",
		"[Desktop Entry]\nType=Application\nName=User Override\nExec=user-override\n"
		"Categories=Utility;\n");
	/* Desktop list filters. */
	write_entry(apps, "only-polaris.desktop",
		"[Desktop Entry]\nType=Application\nName=Only Polaris\nExec=op\n"
		"OnlyShowIn=Polaris;GNOME;\n");
	write_entry(apps, "only-gnome.desktop",
		"[Desktop Entry]\nType=Application\nName=Only GNOME\nExec=og\n"
		"OnlyShowIn=GNOME;KDE;\n");
	write_entry(apps, "not-polaris.desktop",
		"[Desktop Entry]\nType=Application\nName=Not Polaris\nExec=np\n"
		"NotShowIn=Polaris;\n");
	write_entry(apps, "not-other.desktop",
		"[Desktop Entry]\nType=Application\nName=Not Other\nExec=no\n"
		"NotShowIn=XFCE;\n");
	snprintf(buf, sizeof(buf),
		"[Desktop Entry]\nType=Application\nName=Try OK\nExec=tok\nTryExec=%s\n",
		exec_ok);
	write_entry(apps, "tryexec-ok.desktop", buf);
	write_entry(apps, "tryexec-missing.desktop",
		"[Desktop Entry]\nType=Application\nName=Try Missing\nExec=tm\n"
		"TryExec=/nonexistent-polaris-tryexec\n");
	snprintf(buf, sizeof(buf),
		"[Desktop Entry]\nType=Application\nName=Try NoExec\nExec=tne\nTryExec=%s\n",
		no_exec);
	write_entry(apps, "tryexec-noexec.desktop", buf);
	write_entry(apps_kde, "org.kde.kate.desktop",
		"[Desktop Entry]\nType=Application\nName=Kate\nExec=kate %F\n"
		"Categories=Utility;TextEditor;\n");

	/* Lower-priority dirs: duplicates must be suppressed by id. */
	write_entry(sys1_apps, "shadow-hidden.desktop",
		"[Desktop Entry]\nType=Application\nName=System Hidden Shadow\nExec=sh\n");
	write_entry(sys1_apps, "shadow-nodisplay.desktop",
		"[Desktop Entry]\nType=Application\nName=System NoDisplay Shadow\nExec=sn\n");
	write_entry(sys1_apps, "shadow-override.desktop",
		"[Desktop Entry]\nType=Application\nName=System Override\nExec=sys-override\n");
	write_entry(sys1_apps, "sysonly.desktop",
		"[Desktop Entry]\nType=Application\nName=Sysonly\nExec=sysonly\n");
	write_entry(sys2_apps, "sysonly.desktop",
		"[Desktop Entry]\nType=Application\nName=Sys2 Dup\nExec=sys2dup\n");
	write_entry(sys2_apps, "sys2only.desktop",
		"[Desktop Entry]\nType=Application\nName=Sys2 Only\nExec=sys2only\n");

	/* ---------------- standalone parser details. */
	struct desktop_entry e;
	char *fp = path_join(extra, "only.desktop");
	write_entry(extra, "only.desktop",
		"[Desktop Entry]\nType=Application\nName=Only\nExec=only\n"
		"OnlyShowIn=Polaris;GNOME;\n");
	CHECK(desktop_parse_file(fp, "only.desktop", &e));
	CHECK_STR(e.only_show_in, "Polaris;GNOME;");
	CHECK(e.application);
	CHECK(desktop_entry_should_show(&e, "Polaris", NULL, NULL));
	CHECK(desktop_entry_should_show(&e, "polaris:wlroots", NULL, NULL));
	CHECK(desktop_entry_should_show(&e, "gnome", NULL, NULL));
	CHECK(!desktop_entry_should_show(&e, "mango", NULL, NULL));
	CHECK(!desktop_entry_should_show(&e, NULL, NULL, NULL));
	CHECK(!desktop_entry_should_show(&e, "", NULL, NULL));
	desktop_entry_free(&e);
	free(fp);

	fp = path_join(extra, "not.desktop");
	write_entry(extra, "not.desktop",
		"[Desktop Entry]\nType=Application\nName=Not\nExec=not\n"
		"NotShowIn=XFCE;Polaris;\n");
	CHECK(desktop_parse_file(fp, "not.desktop", &e));
	CHECK_STR(e.not_show_in, "XFCE;Polaris;");
	CHECK(!desktop_entry_should_show(&e, "polaris", NULL, NULL));
	CHECK(!desktop_entry_should_show(&e, "mango:Polaris", NULL, NULL));
	CHECK(desktop_entry_should_show(&e, "mango", NULL, NULL));
	CHECK(desktop_entry_should_show(&e, NULL, NULL, NULL));
	desktop_entry_free(&e);
	free(fp);

	/* TryExec with an injected resolver: value passed through, false hides. */
	fp = path_join(extra, "try.desktop");
	write_entry(extra, "try.desktop",
		"[Desktop Entry]\nType=Application\nName=Try\nExec=try\nTryExec=mytool\n");
	CHECK(desktop_parse_file(fp, "try.desktop", &e));
	CHECK_STR(e.try_exec, "mytool");
	struct resolver_probe probe = { .accept = "mytool", .calls = 0, .seen = "" };
	CHECK(desktop_entry_should_show(&e, "Polaris", probe_resolver, &probe));
	CHECK(probe.calls == 1);
	CHECK_STR(probe.seen, "mytool");
	probe.accept = "other";
	CHECK(!desktop_entry_should_show(&e, "Polaris", probe_resolver, &probe));
	CHECK(probe.calls == 2);
	desktop_entry_free(&e);
	free(fp);

	/* TryExec default resolver: absolute path, permission bits, PATH lookup. */
	CHECK(desktop_default_resolver(exec_ok, NULL));
	CHECK(!desktop_default_resolver(no_exec, NULL));
	CHECK(!desktop_default_resolver("/nonexistent-polaris-tryexec", NULL));
	CHECK(!desktop_default_resolver("", NULL));
	const char *old_path = getenv("PATH");
	char *saved_path = old_path ? xstrdup(old_path) : NULL;
	setenv("PATH", root, 1);
	CHECK(desktop_default_resolver("polaris-tool", NULL));
	CHECK(!desktop_default_resolver("noexec", NULL));
	CHECK(!desktop_default_resolver("missing-tool", NULL));
	if (saved_path)
		setenv("PATH", saved_path, 1);
	else
		unsetenv("PATH");
	free(saved_path);

	/* NoDisplay / Hidden never show, even through the helper. */
	fp = path_join(extra, "nodisplay.desktop");
	write_entry(extra, "nodisplay.desktop",
		"[Desktop Entry]\nType=Application\nName=ND\nExec=nd\nNoDisplay=true\n");
	CHECK(desktop_parse_file(fp, "nodisplay.desktop", &e));
	CHECK(!desktop_entry_should_show(&e, "Polaris", NULL, NULL));
	desktop_entry_free(&e);
	free(fp);
	fp = path_join(extra, "hidden.desktop");
	write_entry(extra, "hidden.desktop",
		"[Desktop Entry]\nType=Application\nName=H\nExec=h\nHidden=true\n");
	CHECK(desktop_parse_file(fp, "hidden.desktop", &e));
	CHECK(!desktop_entry_should_show(&e, "Polaris", NULL, NULL));
	desktop_entry_free(&e);
	free(fp);

	/* Type must be Application; non-Application and missing Type fail to parse. */
	fp = path_join(extra, "link.desktop");
	write_entry(extra, "link.desktop",
		"[Desktop Entry]\nType=Link\nName=Link\nExec=x\nURL=http://x\n");
	CHECK(!desktop_parse_file(fp, "link.desktop", &e));
	free(fp);
	fp = path_join(extra, "notype.desktop");
	write_entry(extra, "notype.desktop", "[Desktop Entry]\nName=NoType\nExec=x\n");
	CHECK(!desktop_parse_file(fp, "notype.desktop", &e));
	free(fp);

	/* Plain Name= wins over localized names and other sections are ignored. */
	fp = path_join(extra, "loc.desktop");
	write_entry(extra, "loc.desktop",
		"[Desktop Entry]\nType=Application\nName[de]=Fuss\nName=Plain Name\n"
		"Name[fr]=Nom\nExec=loc %u\n[Desktop Action new]\nName=New Window\n"
		"Exec=loc --new\n");
	CHECK(desktop_parse_file(fp, "loc.desktop", &e));
	CHECK_STR(e.name, "Plain Name");
	CHECK_STR(e.exec, "loc %u");
	char **argv = NULL;
	int argc = 0;
	CHECK(desktop_build_argv(&e, &argv, &argc));
	CHECK(argc == 1);
	if (argc == 1)
		CHECK_STR(argv[0], "loc");
	desktop_argv_free(argv, argc);
	desktop_entry_free(&e);
	free(fp);

	/* should_show rejects entries not marked as applications. */
	struct desktop_entry fake;
	memset(&fake, 0, sizeof(fake));
	fake.name = (char *)"Fake";
	CHECK(!desktop_entry_should_show(&fake, "Polaris", NULL, NULL));
	fake.application = true;
	CHECK(desktop_entry_should_show(&fake, "Polaris", NULL, NULL));

	/* ---------------- full list load: priority, shadowing and filters. */
	setenv("XDG_DATA_HOME", user_home, 1);
	{
		char dirs[1600];
		snprintf(dirs, sizeof(dirs), "%s:/nonexistent-polaris-data-2:%s", sys1, sys2);
		setenv("XDG_DATA_DIRS", dirs, 1);
	}
	setenv("XDG_CURRENT_DESKTOP", "Polaris", 1);
	struct desktop_list list;
	int count = desktop_list_load(&list);
	/* Visible: foot, firefox, quoted, kde-org.kde.kate, shadow-override,
	 * only-polaris, not-other, tryexec-ok, sysonly, sys2only. */
	CHECK(count == 10);
	CHECK(desktop_list_find(&list, "nodisplay.desktop") == NULL);
	CHECK(desktop_list_find(&list, "hidden.desktop") == NULL);
	CHECK(desktop_list_find(&list, "bad.desktop") == NULL);
	CHECK(desktop_list_find(&list, "link.desktop") == NULL);
	CHECK(desktop_list_find(&list, "shadow-hidden.desktop") == NULL);
	CHECK(desktop_list_find(&list, "shadow-nodisplay.desktop") == NULL);
	CHECK(desktop_list_find(&list, "only-gnome.desktop") == NULL);
	CHECK(desktop_list_find(&list, "not-polaris.desktop") == NULL);
	CHECK(desktop_list_find(&list, "tryexec-missing.desktop") == NULL);
	CHECK(desktop_list_find(&list, "tryexec-noexec.desktop") == NULL);
	CHECK(desktop_list_find(&list, "kde-org.kde.kate.desktop") != NULL);
	struct desktop_entry *so = desktop_list_find(&list, "shadow-override.desktop");
	CHECK(so != NULL);
	if (so)
		CHECK_STR(so->name, "User Override");
	struct desktop_entry *sy = desktop_list_find(&list, "sysonly.desktop");
	CHECK(sy != NULL);
	if (sy)
		CHECK_STR(sy->name, "Sysonly");
	CHECK(desktop_list_find(&list, "sys2only.desktop") != NULL);
	CHECK(desktop_list_find(&list, "only-polaris.desktop") != NULL);
	CHECK(desktop_list_find(&list, "not-other.desktop") != NULL);
	CHECK(desktop_list_find(&list, "tryexec-ok.desktop") != NULL);

	/* Parser details for a scanned entry. */
	struct desktop_entry *f = desktop_list_find(&list, "foot.desktop");
	CHECK(f != NULL);
	if (f) {
		CHECK_STR(f->name, "Foot");
		CHECK(f->terminal == false);
		argv = NULL;
		argc = 0;
		CHECK(desktop_build_argv(f, &argv, &argc));
		CHECK(argc == 2);
		if (argc == 2) {
			CHECK_STR(argv[0], "foot");
			CHECK_STR(argv[1], "--server");
		}
		desktop_argv_free(argv, argc);
	}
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

	int idx[16];
	int n = desktop_search(&list, "", idx, 16);
	CHECK(n == 10);
	n = desktop_search(&list, "fire", idx, 16);
	CHECK(n >= 1);
	if (n >= 1)
		CHECK_STR(list.items[idx[0]].id, "firefox.desktop");
	n = desktop_search(&list, "term", idx, 16);
	CHECK(n >= 1);
	if (n >= 1)
		CHECK_STR(list.items[idx[0]].id, "foot.desktop");
	n = desktop_search(&list, "editor", idx, 16);
	CHECK(n >= 1);
	if (n >= 1)
		CHECK_STR(list.items[idx[0]].id, "kde-org.kde.kate.desktop");
	n = desktop_search(&list, "override", idx, 16);
	CHECK(n >= 1);
	if (n >= 1)
		CHECK_STR(list.items[idx[0]].id, "shadow-override.desktop");
	n = desktop_search(&list, "zzzznotfound", idx, 16);
	CHECK(n == 0);
	n = desktop_search(&list, "fire browser", idx, 16);
	CHECK(n == 1);
	n = desktop_search(&list, "fire terminal", idx, 16);
	CHECK(n == 0);
	desktop_list_free(&list);

	/* XDG_CURRENT_DESKTOP unset: OnlyShowIn hides, NotShowIn keeps. */
	unsetenv("XDG_CURRENT_DESKTOP");
	count = desktop_list_load(&list);
	/* only-polaris hides, not-polaris appears again: still 10 total. */
	CHECK(count == 10);
	CHECK(desktop_list_find(&list, "only-polaris.desktop") == NULL);
	CHECK(desktop_list_find(&list, "not-other.desktop") != NULL);
	CHECK(desktop_list_find(&list, "not-polaris.desktop") != NULL);
	desktop_list_free(&list);

	/* Multi-component XDG_CURRENT_DESKTOP matching (case-insensitive). */
	setenv("XDG_CURRENT_DESKTOP", "mango:XFCE", 1);
	count = desktop_list_load(&list);
	CHECK(count == 9);
	CHECK(desktop_list_find(&list, "only-polaris.desktop") == NULL);
	CHECK(desktop_list_find(&list, "not-other.desktop") == NULL);
	CHECK(desktop_list_find(&list, "not-polaris.desktop") != NULL);
	desktop_list_free(&list);

	/* ---------------- synthetic entries. */
	struct desktop_list small;
	memset(&small, 0, sizeof(small));
	CHECK(!desktop_list_add(&small, "", "X", "x", NULL, NULL));
	CHECK(!desktop_list_add(&small, "x.desktop", "", "x", NULL, NULL));
	CHECK(!desktop_list_add(&small, "x.desktop", "X", "", NULL, NULL));
	CHECK(!desktop_list_add(&small, NULL, "X", "x", NULL, NULL));
	CHECK(desktop_list_add(&small, "zeta.desktop", "Zeta", "zeta", NULL, NULL));
	CHECK(desktop_list_add(&small, "polaris-settings.desktop", "Settings",
		"/usr/local/bin/polaris-settings", "preferences-system", "Settings;System;"));
	CHECK(!desktop_list_add(&small, "polaris-settings.desktop", "Dup", "dup", NULL, NULL));
	CHECK(small.count == 2);
	struct desktop_entry *se = desktop_list_find(&small, "polaris-settings.desktop");
	CHECK(se != NULL);
	if (se) {
		CHECK_STR(se->name, "Settings");
		CHECK_STR(se->exec, "/usr/local/bin/polaris-settings");
		CHECK_STR(se->icon, "preferences-system");
		CHECK_STR(se->categories, "Settings;System;");
		CHECK(se->application);
	}
	int sidx[4];
	int sn = desktop_search(&small, "settings", sidx, 4);
	CHECK(sn == 1);
	if (sn >= 1)
		CHECK_STR(small.items[sidx[0]].id, "polaris-settings.desktop");
	sn = desktop_search(&small, "", sidx, 4);
	CHECK(sn == 2);
	if (sn == 2) {
		CHECK_STR(small.items[0].id, "polaris-settings.desktop");
		CHECK_STR(small.items[1].id, "zeta.desktop");
	}
	desktop_list_free(&small);

	/* ---------------- cleanup. */
	rm_entry(apps, "foot.desktop");
	rm_entry(apps, "firefox.desktop");
	rm_entry(apps, "hidden.desktop");
	rm_entry(apps, "nodisplay.desktop");
	rm_entry(apps, "bad.desktop");
	rm_entry(apps, "link.desktop");
	rm_entry(apps, "quoted.desktop");
	rm_entry(apps, "shadow-hidden.desktop");
	rm_entry(apps, "shadow-nodisplay.desktop");
	rm_entry(apps, "shadow-override.desktop");
	rm_entry(apps, "only-polaris.desktop");
	rm_entry(apps, "only-gnome.desktop");
	rm_entry(apps, "not-polaris.desktop");
	rm_entry(apps, "not-other.desktop");
	rm_entry(apps, "tryexec-ok.desktop");
	rm_entry(apps, "tryexec-missing.desktop");
	rm_entry(apps, "tryexec-noexec.desktop");
	rm_entry(apps_kde, "org.kde.kate.desktop");
	rm_entry(sys1_apps, "shadow-hidden.desktop");
	rm_entry(sys1_apps, "shadow-nodisplay.desktop");
	rm_entry(sys1_apps, "shadow-override.desktop");
	rm_entry(sys1_apps, "sysonly.desktop");
	rm_entry(sys2_apps, "sysonly.desktop");
	rm_entry(sys2_apps, "sys2only.desktop");
	rm_entry(extra, "only.desktop");
	rm_entry(extra, "not.desktop");
	rm_entry(extra, "try.desktop");
	rm_entry(extra, "nodisplay.desktop");
	rm_entry(extra, "hidden.desktop");
	rm_entry(extra, "link.desktop");
	rm_entry(extra, "notype.desktop");
	rm_entry(extra, "loc.desktop");
	unlink(exec_ok);
	unlink(no_exec);
	unlink(path_tool);
	rmdir(apps_kde);
	rmdir(apps);
	rmdir(sys1_apps);
	rmdir(sys2_apps);
	rmdir(extra);
	rmdir(user_home);
	rmdir(sys1);
	rmdir(sys2);
	rmdir(root);
	TEST_MAIN_END();
}
