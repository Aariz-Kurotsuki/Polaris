#include "state.h"
#include "util.h"
#include "log.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

void pinned_list_free(struct pinned_list *l) {
	if (!l)
		return;
	for (int i = 0; i < l->count; i++)
		free(l->ids[i]);
	free(l->ids);
	l->ids = NULL;
	l->count = 0;
}

int pinned_index_of(const struct pinned_list *l, const char *id) {
	if (!l || !id)
		return -1;
	for (int i = 0; i < l->count; i++)
		if (strcmp(l->ids[i], id) == 0)
			return i;
	return -1;
}

bool pinned_add(struct pinned_list *l, const char *id) {
	if (!l || !id || !*id || pinned_index_of(l, id) >= 0)
		return false;
	char **ni = realloc(l->ids, (size_t)(l->count + 1) * sizeof(*ni));
	if (!ni)
		return false;
	l->ids = ni;
	l->ids[l->count] = xstrdup(id);
	l->count++;
	return true;
}

bool pinned_remove(struct pinned_list *l, const char *id) {
	int idx = pinned_index_of(l, id);
	if (idx < 0)
		return false;
	free(l->ids[idx]);
	for (int i = idx; i + 1 < l->count; i++)
		l->ids[i] = l->ids[i + 1];
	l->count--;
	l->ids[l->count] = NULL;
	return true;
}

void pinned_parse_csv(const char *csv, struct pinned_list *out) {
	if (!out)
		return;
	memset(out, 0, sizeof(*out));
	if (!csv)
		return;
	char *copy = xstrdup(csv);
	char *save = NULL;
	for (char *tok = strtok_r(copy, ",", &save); tok; tok = strtok_r(NULL, ",", &save)) {
		char *t = trim_inplace(tok);
		if (*t)
			pinned_add(out, t);
	}
	free(copy);
}

char *pinned_path(void) {
	char *dir = polaris_state_dir();
	char *p = path_join(dir, "pinned");
	free(dir);
	return p;
}

char *recent_path(void) {
	char *dir = polaris_state_dir();
	char *p = path_join(dir, "recent-apps");
	free(dir);
	return p;
}

bool recent_load(struct pinned_list *out) {
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	char *path = recent_path();
	size_t len = 0;
	char *data = read_file(path, 64 * 1024, &len);
	free(path);
	if (!data)
		return false;
	char *p = data;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *line = trim_inplace(p);
		if (*line && *line != '#' && out->count < 12)
			pinned_add(out, line);
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	return true;
}

bool recent_touch(const char *id) {
	if (!id || !*id)
		return false;
	struct pinned_list old;
	recent_load(&old);
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, id);
	strbuf_append_ch(&sb, '\n');
	int kept = 0;
	for (int i = 0; i < old.count && kept < 11; i++) {
		if (!old.ids[i] || strcmp(old.ids[i], id) == 0)
			continue;
		strbuf_append(&sb, old.ids[i]);
		strbuf_append_ch(&sb, '\n');
		kept++;
	}
	char *path = recent_path();
	bool ok = write_file_atomic(path, sb.data ? sb.data : "", sb.len);
	free(path);
	strbuf_free(&sb);
	pinned_list_free(&old);
	return ok;
}

bool pinned_load(struct pinned_list *out) {
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	char *path = pinned_path();
	size_t len = 0;
	char *data = read_file(path, 64 * 1024, &len);
	free(path);
	if (!data)
		return false;
	char *p = data;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *line = trim_inplace(p);
		if (*line && *line != '#')
			pinned_add(out, line);
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	return true;
}

bool pinned_save(const struct pinned_list *l) {
	struct strbuf sb;
	strbuf_init(&sb);
	for (int i = 0; l && i < l->count; i++) {
		if (!l->ids[i] || !*l->ids[i])
			continue;
		strbuf_append(&sb, l->ids[i]);
		strbuf_append_ch(&sb, '\n');
	}
	char *path = pinned_path();
	bool ok = write_file_atomic(path, sb.data ? sb.data : "", sb.len);
	free(path);
	strbuf_free(&sb);
	return ok;
}

char *pinned_join_csv(const struct pinned_list *l) {
	struct strbuf sb;
	strbuf_init(&sb);
	for (int i = 0; l && i < l->count; i++) {
		if (i > 0)
			strbuf_append(&sb, ",");
		strbuf_append(&sb, l->ids[i]);
	}
	return sb.data ? sb.data : xstrdup("");
}

bool wallpaper_valid(const char *path) {
	if (!path || !*path)
		return false;
	struct stat st;
	return stat(path, &st) == 0 && S_ISREG(st.st_mode);
}

/* ------------------------------------------------------------------ cached state view */

char *polaris_state_path(void) {
	char *dir = polaris_cache_dir();
	char *p = path_join(dir, "state.json");
	free(dir);
	return p;
}

char *polaris_state_read(size_t *len_out) {
	char *path = polaris_state_path();
	if (!path)
		return NULL;
	size_t len = 0;
	char *data = read_file(path, 1024 * 1024, &len);
	free(path);
	if (data && len_out)
		*len_out = len;
	return data;
}

static const char *j_skip_ws(const char *p, const char *end) {
	while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r'))
		p++;
	return p;
}

static const char *j_string_end(const char *p, const char *end) {
	if (p >= end || *p != '"')
		return NULL;
	p++;
	while (p < end) {
		if (*p == '\\') {
			if (p + 1 >= end)
				return NULL;
			p += 2;
			continue;
		}
		if (*p == '"')
			return p + 1;
		p++;
	}
	return NULL;
}

static const char *j_value_end(const char *p, const char *end) {
	p = j_skip_ws(p, end);
	if (p >= end)
		return NULL;
	if (*p == '"')
		return j_string_end(p, end);
	if (*p == '{' || *p == '[') {
		char stack[32];
		int sp = 0;
		while (p < end) {
			if (*p == '"') {
				const char *e = j_string_end(p, end);
				if (!e)
					return NULL;
				p = e;
				continue;
			}
			if (*p == '{' || *p == '[') {
				if (sp >= (int)sizeof(stack))
					return NULL;
				stack[sp++] = (*p == '{') ? '}' : ']';
				p++;
				continue;
			}
			if (*p == '}' || *p == ']') {
				if (sp == 0 || stack[sp - 1] != *p)
					return NULL;
				sp--;
				p++;
				if (sp == 0)
					return p;
				continue;
			}
			p++;
		}
		return NULL;
	}
	while (p < end && *p != ',' && *p != '}' && *p != ']' &&
		*p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
		p++;
	return p;
}

/* Finds a key in a JSON object whose opening brace is at obj. */
static const char *j_object_get(const char *obj, const char *end, const char *key) {
	if (!obj || obj >= end || *obj != '{' || !key)
		return NULL;
	size_t klen = strlen(key);
	const char *p = j_skip_ws(obj + 1, end);
	while (p < end && *p != '}') {
		const char *ke = j_string_end(p, end);
		if (!ke)
			return NULL;
		bool match = (size_t)(ke - p - 2) == klen && memcmp(p + 1, key, klen) == 0;
		p = j_skip_ws(ke, end);
		if (p >= end || *p != ':')
			return NULL;
		p = j_skip_ws(p + 1, end);
		const char *ve = j_value_end(p, end);
		if (!ve)
			return NULL;
		if (match)
			return p;
		p = j_skip_ws(ve, end);
		if (p < end && *p == ',')
			p = j_skip_ws(p + 1, end);
	}
	return NULL;
}

static bool j_get_int(const char *obj, const char *end, const char *key, long *out) {
	const char *v = j_object_get(obj, end, key);
	if (!v)
		return false;
	char *e = NULL;
	long n = strtol(v, &e, 10);
	if (e == v)
		return false;
	if (out)
		*out = n;
	return true;
}

static bool j_get_bool(const char *obj, const char *end, const char *key, bool *out) {
	const char *v = j_object_get(obj, end, key);
	if (!v)
		return false;
	if (strncmp(v, "true", 4) == 0) {
		if (out) *out = true;
		return true;
	}
	if (strncmp(v, "false", 5) == 0) {
		if (out) *out = false;
		return true;
	}
	return false;
}

static bool j_get_string(const char *obj, const char *end, const char *key, char *out, size_t cap) {
	const char *v = j_object_get(obj, end, key);
	if (!v || *v != '"' || cap == 0)
		return false;
	const char *p = v + 1;
	size_t i = 0;
	while (p < end && *p != '"') {
		unsigned char c = (unsigned char)*p;
		if (c == '\\' && p + 1 < end) {
			p++;
			char e = *p;
			if (e == 'n') c = '\n';
			else if (e == 'r') c = '\r';
			else if (e == 't') c = '\t';
			else if (e == 'b') c = '\b';
			else if (e == 'f') c = '\f';
			else if (e == 'u' && p + 4 < end) {
				p += 4;
				c = '?';
			} else c = (unsigned char)e;
		}
		if (c < 0x20)
			c = ' ';
		if (i + 1 < cap)
			out[i++] = (char)c;
		p++;
	}
	out[i] = 0;
	return true;
}

char *polaris_state_json_to_text(const char *json) {
	if (!json)
		return NULL;
	const char *end = json + strlen(json);
	const char *root = j_skip_ws(json, end);
	if (root >= end || *root != '{')
		return NULL;
	const char *root_end = j_value_end(root, end);
	if (!root_end || root_end <= root || root_end[-1] != '}')
		return NULL;

	struct strbuf sb;
	strbuf_init(&sb);
	long ws = 0, wsc = 0, focused = -1;
	bool tiling = false;
	if (!j_get_int(root, root_end, "workspace", &ws) ||
			!j_get_int(root, root_end, "workspace_count", &wsc))
		goto bad;
	j_get_bool(root, root_end, "tiling", &tiling);
	j_get_int(root, root_end, "focused", &focused);
	strbuf_append(&sb, "cached state (compositor not running)\n");
	strbuf_appendf(&sb, "workspace %ld/%ld tiling %s\n", ws, wsc, tiling ? "on" : "off");
	strbuf_appendf(&sb, "focused %ld\n", focused);

	const char *outs = j_object_get(root, root_end, "outputs");
	if (outs && *outs == '[') {
		const char *oe = j_value_end(outs, root_end);
		const char *p = j_skip_ws(outs + 1, oe);
		while (p < oe && *p == '{') {
			const char *pe = j_value_end(p, oe);
			if (!pe)
				break;
			char name[128] = "?";
			long x = 0, y = 0, w = 0, h = 0;
			j_get_string(p, pe, "name", name, sizeof(name));
			j_get_int(p, pe, "width", &w);
			j_get_int(p, pe, "height", &h);
			j_get_int(p, pe, "x", &x);
			j_get_int(p, pe, "y", &y);
			(void)x;
			(void)y;
			strbuf_appendf(&sb, "output %s %ldx%ld\n", name, w, h);
			p = j_skip_ws(pe, oe);
			if (p < oe && *p == ',')
				p = j_skip_ws(p + 1, oe);
		}
	}

	const char *bar = j_object_get(root, root_end, "bar");
	if (bar && *bar == '{') {
		const char *be = j_value_end(bar, root_end);
		bool mapped = false;
		long bh = 0, bpid = 0;
		j_get_bool(bar, be, "mapped", &mapped);
		j_get_int(bar, be, "height", &bh);
		j_get_int(bar, be, "pid", &bpid);
		strbuf_appendf(&sb, "bar %s height %ld pid %ld\n", mapped ? "mapped" : "down", bh, bpid);
	}
	bool launcher_open = false;
	j_get_bool(root, root_end, "launcher_open", &launcher_open);
	strbuf_appendf(&sb, "launcher %s\n", launcher_open ? "open" : "closed");

	const char *wins = j_object_get(root, root_end, "windows");
	if (wins && *wins == '[') {
		const char *we = j_value_end(wins, root_end);
		const char *p = j_skip_ws(wins + 1, we);
		int count = 0;
		while (p < we && *p == '{') {
			const char *pe = j_value_end(p, we);
			if (!pe)
				break;
			long id = 0, w = 0, h = 0, x = 0, y = 0, wsn = 0;
			bool active = false;
			char app[128] = "", title[256] = "", state[32] = "";
			j_get_int(p, pe, "id", &id);
			j_get_int(p, pe, "workspace", &wsn);
			j_get_int(p, pe, "x", &x);
			j_get_int(p, pe, "y", &y);
			j_get_int(p, pe, "width", &w);
			j_get_int(p, pe, "height", &h);
			j_get_bool(p, pe, "active", &active);
			j_get_string(p, pe, "app_id", app, sizeof(app));
			j_get_string(p, pe, "title", title, sizeof(title));
			j_get_string(p, pe, "state", state, sizeof(state));
			if (!state[0])
				snprintf(state, sizeof(state), "tiled");
			strbuf_appendf(&sb, "%ld %ld %s %s %ldx%ld+%ld+%ld %s%s\n",
				id, wsn, state, app, w, h, x, y, title, active ? " [active]" : "");
			count++;
			p = j_skip_ws(pe, we);
			if (p < we && *p == ',')
				p = j_skip_ws(p + 1, we);
		}
		if (count == 0)
			strbuf_append(&sb, "none\n");
	} else {
		strbuf_append(&sb, "none\n");
	}

	const char *mesh = j_object_get(root, root_end, "mesh");
	if (mesh && *mesh == '[') {
		const char *me = j_value_end(mesh, root_end);
		const char *p = j_skip_ws(mesh + 1, me);
		struct strbuf labels;
		strbuf_init(&labels);
		int mcount = 0;
		while (p < me && *p == '{') {
			const char *pe = j_value_end(p, me);
			if (!pe)
				break;
			char label[64] = "";
			j_get_string(p, pe, "label", label, sizeof(label));
			if (label[0]) {
				if (labels.len)
					strbuf_append(&labels, ", ");
				strbuf_append(&labels, label);
				mcount++;
			}
			p = j_skip_ws(pe, me);
			if (p < me && *p == ',')
				p = j_skip_ws(p + 1, me);
		}
		strbuf_appendf(&sb, "mesh %d %s\n", mcount, labels.len ? labels.data : "none");
		strbuf_free(&labels);
	} else {
		strbuf_append(&sb, "mesh 0 none\n");
	}
	return sb.data;
bad:
	strbuf_free(&sb);
	return NULL;
}
