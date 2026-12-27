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
