#include "mediameta.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "util.h"

static void sanitize_val(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	if (!src) {
		dst[0] = 0;
		return;
	}
	size_t o = 0;
	for (size_t i = 0; src[i] && o + 1 < cap; i++) {
		unsigned char c = (unsigned char)src[i];
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		if (c < 0x20)
			continue;
		dst[o++] = (char)c;
	}
	dst[o] = 0;
}

bool mediameta_read(struct mediameta *out) {
	if (!out)
		return false;
	memset(out, 0, sizeof(*out));
	snprintf(out->status, sizeof(out->status), "Stopped");
	char *dir = polaris_cache_dir();
	if (!dir)
		return false;
	char *path = path_join(dir, "media.state");
	free(dir);
	if (!path)
		return false;
	size_t len = 0;
	char *data = read_file(path, 16 * 1024, &len);
	free(path);
	if (!data || len >= 16 * 1024) {
		free(data);
		return false;
	}
	char *save = NULL;
	for (char *line = strtok_r(data, "\n", &save); line; line = strtok_r(NULL, "\n", &save)) {
		char *eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = 0;
		const char *val = eq + 1;
		if (strcmp(line, "active") == 0)
			out->active = strcmp(val, "1") == 0;
		else if (strcmp(line, "title") == 0)
			sanitize_val(out->title, sizeof(out->title), val);
		else if (strcmp(line, "artist") == 0)
			sanitize_val(out->artist, sizeof(out->artist), val);
		else if (strcmp(line, "status") == 0)
			sanitize_val(out->status, sizeof(out->status), val);
		else if (strcmp(line, "art_file") == 0)
			sanitize_val(out->art_file, sizeof(out->art_file), val);
	}
	free(data);
	if (!out->status[0])
		snprintf(out->status, sizeof(out->status), "Stopped");
	if (!out->active) {
		out->title[0] = 0;
		out->artist[0] = 0;
		out->art_file[0] = 0;
		snprintf(out->status, sizeof(out->status), "Stopped");
	}
	return true;
}

bool mediameta_write(const struct mediameta *m) {
	if (!m)
		return false;
	char title[MEDIAMETA_TITLE_MAX], artist[MEDIAMETA_ARTIST_MAX], status[MEDIAMETA_STATUS_MAX];
	char art_file[MEDIAMETA_ARTFILE_MAX];
	sanitize_val(title, sizeof(title), m->title);
	sanitize_val(artist, sizeof(artist), m->artist);
	sanitize_val(status, sizeof(status), m->status);
	sanitize_val(art_file, sizeof(art_file), m->art_file);
	char *dir = polaris_cache_dir();
	if (!dir)
		return false;
	mkdir_p(dir, 0700);
	char *path = path_join(dir, "media.state");
	free(dir);
	if (!path)
		return false;
	char *buf = xasprintf("active=%d\ntitle=%s\nartist=%s\nstatus=%s\nart_file=%s\n",
		m->active ? 1 : 0, title, artist, status, m->active ? art_file : "");
	bool ok = write_file_atomic_nosync_str(path, buf);
	free(buf);
	free(path);
	return ok;
}
