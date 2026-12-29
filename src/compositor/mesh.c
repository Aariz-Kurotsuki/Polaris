#include "server.h"
#include "mesh.h"
#include "util.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static char *mesh_status_path(void) {
	char *root = atlas_mesh_cache_root();
	if (!root)
		return NULL;
	char *dir = path_join(root, "polaris");
	free(root);
	if (!dir)
		return NULL;
	char *p = path_join(dir, "status.json");
	free(dir);
	return p;
}

static char *build_status_body(struct polaris_server *s) {
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "{\"node\":\"polaris\",\"contract\":1,\"version\":\"");
	strbuf_append(&sb, POLARIS_VERSION);
	strbuf_appendf(&sb,
		"\",\"present\":true,\"pid\":%d,\"workspace\":%d,\"workspaces\":%d,",
		(int)getpid(), s->current_workspace + 1, POLARIS_WORKSPACES);
	int nwin = 0;
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (!t->mapped || t->is_bar || t->is_launcher || t->is_panel || t->is_desktop)
			continue;
		nwin++;
	}
	strbuf_appendf(&sb, "\"windows\":%d,\"active_app\":", nwin);
	const char *app = "";
	const char *title = "";
	if (s->focused && s->focused->mapped) {
		app = wm_toplevel_app_id(s->focused);
		title = s->focused->title;
	}
	if (!app)
		app = "";
	char clean_title[256];
	sanitize_line_field(clean_title, sizeof(clean_title), title ? title : "");
	strbuf_append_json_string(&sb, app);
	strbuf_append(&sb, ",\"active_title\":");
	strbuf_append_json_string(&sb, clean_title);
	strbuf_append(&sb, ",\"theme\":");
	strbuf_append_json_string(&sb, s->theme.name);
	strbuf_append(&sb, ",\"palette\":");
	strbuf_append_json_string(&sb, s->config.palette);
	strbuf_append(&sb, ",\"wallpaper\":");
	strbuf_append_json_string(&sb, s->look.wp_resolved);
	strbuf_appendf(&sb, ",\"bar\":\"%s\",\"notifications_dnd\":%s,\"unread\":%d",
		s->bar_mapped ? "mapped" : "down",
		s->config.notifications_dnd ? "true" : "false", s->notification_count);
	return sb.data ? sb.data : xstrdup("{}");
}

bool mesh_publish(struct polaris_server *s) {
	if (!s)
		return false;
	char *body = build_status_body(s);
	char *path = mesh_status_path();
	if (!path) {
		free(body);
		return false;
	}
	if (s->mesh.last_status_body && strcmp(body, s->mesh.last_status_body) == 0) {
		free(body);
		free(path);
		return true;
	}
	char *full = xasprintf("%s,\"updated\":%lld}\n", body, (long long)time(NULL));
	char *dir = path_dirname(path);
	bool ok = false;
	if (dir && mkdir_p(dir, 0700))
		ok = write_file_atomic_nosync_str(path, full);
	if (!ok)
		LOG_WARN("mesh: cannot write %s", path);
	free(dir);
	free(full);
	free(path);
	if (ok) {
		free(s->mesh.last_status_body);
		s->mesh.last_status_body = body;
		return true;
	}
	free(body);
	return false;
}

void mesh_refresh(struct polaris_server *s) {
	if (!s)
		return;
	atlas_mesh_scan(&s->mesh.list);
}

void mesh_fini(struct polaris_server *s) {
	if (!s)
		return;
	char *path = mesh_status_path();
	if (path) {
		size_t len = 0;
		char *data = read_file(path, 64 * 1024, &len);
		if (data) {
			const char *p = strstr(data, "\"pid\":");
			if (p) {
				long pid = strtol(p + 6, NULL, 10);
				if (pid == (long)getpid())
					unlink(path);
			}
			free(data);
		}
		free(path);
	}
	free(s->mesh.last_status_body);
	s->mesh.last_status_body = NULL;
	s->mesh.list.count = 0;
}

void mesh_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->mesh, 0, sizeof(s->mesh));
	mesh_refresh(s);
	mesh_publish(s);
}

void mesh_append_state_json(struct polaris_server *s, struct strbuf *sb) {
	if (!s || !sb)
		return;
	strbuf_append(sb, ",\"mesh\":");
	atlas_mesh_append_array(&s->mesh.list, sb);
}

char *mesh_peers_json(struct polaris_server *s) {
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "{\"node\":\"polaris\",\"contract\":1,\"mesh\":");
	atlas_mesh_append_array(s ? &s->mesh.list : NULL, &sb);
	strbuf_append_ch(&sb, '}');
	return sb.data ? sb.data : xstrdup("{\"node\":\"polaris\",\"contract\":1,\"mesh\":[]}");
}

char *mesh_text(struct polaris_server *s) {
	return atlas_mesh_text(s ? &s->mesh.list : NULL);
}

void mesh_append_snapshot_line(struct polaris_server *s, struct strbuf *sb) {
	if (!sb)
		return;
	/* The caller refreshes the peer list once before building a snapshot. */
	struct atlas_mesh_list empty;
	memset(&empty, 0, sizeof(empty));
	const struct atlas_mesh_list *list = s ? &s->mesh.list : &empty;
	strbuf_appendf(sb, "mesh %d ", list->count);
	atlas_mesh_labels(list, sb, " ");
	strbuf_append_ch(sb, '\n');
}

char *mesh_status_line(struct polaris_server *s) {
	mesh_refresh(s);
	struct strbuf sb;
	strbuf_init(&sb);
	struct atlas_mesh_list empty;
	memset(&empty, 0, sizeof(empty));
	const struct atlas_mesh_list *list = s ? &s->mesh.list : &empty;
	strbuf_appendf(&sb, "mesh %d ", list->count);
	atlas_mesh_labels(list, &sb, ", ");
	strbuf_append_ch(&sb, '\n');
	return sb.data ? sb.data : xstrdup("mesh 0 none\n");
}
