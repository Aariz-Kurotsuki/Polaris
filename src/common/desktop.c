#include "desktop.h"
#include "util.h"
#include "log.h"

#include <ctype.h>
#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#define DESKTOP_MAX_ENTRIES 4096
#define DESKTOP_MAX_FILE (64 * 1024)

void desktop_entry_free(struct desktop_entry *e) {
	if (!e)
		return;
	free(e->id);
	free(e->path);
	free(e->name);
	free(e->exec);
	free(e->icon);
	free(e->categories);
	memset(e, 0, sizeof(*e));
}

void desktop_list_free(struct desktop_list *l) {
	if (!l)
		return;
	for (int i = 0; i < l->count; i++)
		desktop_entry_free(&l->items[i]);
	free(l->items);
	l->items = NULL;
	l->count = 0;
}

static char *unescape_desktop_string(const char *s) {
	struct strbuf sb;
	strbuf_init(&sb);
	for (const char *p = s; p && *p; p++) {
		if (*p == '\\' && p[1]) {
			p++;
			switch (*p) {
			case 's': strbuf_append_ch(&sb, ' '); break;
			case 'n': strbuf_append_ch(&sb, '\n'); break;
			case 't': strbuf_append_ch(&sb, '\t'); break;
			case 'r': strbuf_append_ch(&sb, '\r'); break;
			case '\\': strbuf_append_ch(&sb, '\\'); break;
			default: strbuf_append_ch(&sb, *p); break;
			}
		} else {
			strbuf_append_ch(&sb, *p);
		}
	}
	return sb.data ? sb.data : xstrdup("");
}

bool desktop_parse_file(const char *path, const char *id, struct desktop_entry *out) {
	if (!path || !out)
		return false;
	memset(out, 0, sizeof(*out));
	out->id = xstrdup(id ? id : path);
	out->path = xstrdup(path);
	char *type = NULL;
	size_t len = 0;
	char *data = read_file(path, DESKTOP_MAX_FILE, &len);
	if (!data) {
		desktop_entry_free(out);
		return false;
	}
	/* Skip UTF-8 BOM. */
	char *p = data;
	if ((unsigned char)p[0] == 0xEF && (unsigned char)p[1] == 0xBB &&
			(unsigned char)p[2] == 0xBF)
		p += 3;
	bool in_entry = false;
	while (*p) {
		char *nl = strchr(p, '\n');
		if (nl)
			*nl = 0;
		char *line = p;
		size_t l = strlen(line);
		if (l > 0 && line[l - 1] == '\r')
			line[l - 1] = 0;
		if (l > 4096)
			line[4096] = 0;
		if (*line == '[') {
			in_entry = strcmp(line, "[Desktop Entry]") == 0;
		} else if (in_entry && *line && *line != '#') {
			char *eq = strchr(line, '=');
			if (eq) {
				*eq = 0;
				char *k = trim_inplace(line);
				char *v = eq + 1;
				while (*v == ' ' || *v == '\t')
					v++;
				if (strcmp(k, "Type") == 0) {
					free(type);
					type = xstrdup(v);
				} else if (strcmp(k, "Name") == 0 && !out->name) {
					out->name = unescape_desktop_string(v);
				} else if (strcmp(k, "Exec") == 0 && !out->exec) {
					out->exec = unescape_desktop_string(v);
				} else if (strcmp(k, "Icon") == 0 && !out->icon) {
					out->icon = unescape_desktop_string(v);
				} else if (strcmp(k, "Categories") == 0 && !out->categories) {
					out->categories = unescape_desktop_string(v);
				} else if (strcmp(k, "Terminal") == 0) {
					out->terminal = parse_bool(v, false);
				} else if (strcmp(k, "NoDisplay") == 0) {
					out->no_display = parse_bool(v, false);
				} else if (strcmp(k, "Hidden") == 0) {
					out->hidden = parse_bool(v, false);
				}
			}
		}
		if (!nl)
			break;
		p = nl + 1;
	}
	free(data);
	bool ok = type && strcmp(type, "Application") == 0 && out->name &&
		*out->name && out->exec && *out->exec;
	free(type);
	if (!ok) {
		desktop_entry_free(out);
		return false;
	}
	return true;
}

static int entry_cmp(const void *a, const void *b) {
	const struct desktop_entry *ea = a, *eb = b;
	int c = strcasecmp(ea->name, eb->name);
	if (c != 0)
		return c;
	return strcasecmp(ea->id, eb->id);
}

static bool list_has_id(const struct desktop_list *l, const char *id) {
	for (int i = 0; i < l->count; i++)
		if (strcmp(l->items[i].id, id) == 0)
			return true;
	return false;
}

static void scan_dir(struct desktop_list *out, const char *base, const char *rel, int depth) {
	if (depth > 4 || out->count >= DESKTOP_MAX_ENTRIES)
		return;
	char *dirpath = rel && *rel ? path_join(base, rel) : xstrdup(base);
	DIR *d = opendir(dirpath);
	if (!d) {
		free(dirpath);
		return;
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (out->count >= DESKTOP_MAX_ENTRIES)
			break;
		if (de->d_name[0] == '.')
			continue;
		char *child_rel = rel && *rel ? path_join(rel, de->d_name) : xstrdup(de->d_name);
		char *full = path_join(dirpath, de->d_name);
		struct stat st;
		if (lstat(full, &st) == 0) {
			if (S_ISDIR(st.st_mode)) {
				scan_dir(out, base, child_rel, depth + 1);
			} else if (S_ISREG(st.st_mode)) {
				size_t n = strlen(de->d_name);
				if (n > 8 && strcmp(de->d_name + n - 8, ".desktop") == 0) {
					char *id = xstrdup(child_rel);
					for (char *q = id; *q; q++)
						if (*q == '/')
							*q = '-';
					if (!list_has_id(out, id)) {
						struct desktop_entry e;
						if (desktop_parse_file(full, id, &e)) {
							if (!e.no_display && !e.hidden) {
								struct desktop_entry *ni = realloc(out->items,
									(size_t)(out->count + 1) * sizeof(*ni));
								if (ni) {
									out->items = ni;
									out->items[out->count++] = e;
								} else {
									desktop_entry_free(&e);
								}
							} else {
								desktop_entry_free(&e);
							}
						}
					}
					free(id);
				}
			}
		}
		free(full);
		free(child_rel);
	}
	closedir(d);
	free(dirpath);
}

int desktop_list_load(struct desktop_list *out) {
	if (!out)
		return 0;
	memset(out, 0, sizeof(*out));
	const char *home = getenv("HOME");
	const char *data_home = getenv("XDG_DATA_HOME");
	char *dh = NULL;
	if (data_home && *data_home) {
		dh = path_join(data_home, "applications");
	} else {
		char *h = path_join(home && *home ? home : "/tmp", ".local/share");
		dh = path_join(h, "applications");
		free(h);
	}
	scan_dir(out, dh, "", 0);
	free(dh);
	const char *data_dirs = getenv("XDG_DATA_DIRS");
	if (!data_dirs || !*data_dirs)
		data_dirs = "/usr/local/share:/usr/share";
	char *copy = xstrdup(data_dirs);
	char *save = NULL;
	for (char *tok = strtok_r(copy, ":", &save); tok; tok = strtok_r(NULL, ":", &save)) {
		if (!*tok)
			continue;
		char *appdir = path_join(tok, "applications");
		scan_dir(out, appdir, "", 0);
		free(appdir);
	}
	free(copy);
	if (out->count > 1)
		qsort(out->items, (size_t)out->count, sizeof(out->items[0]), entry_cmp);
	return out->count;
}

struct desktop_entry *desktop_list_find(struct desktop_list *l, const char *id) {
	if (!l || !id)
		return NULL;
	for (int i = 0; i < l->count; i++)
		if (strcmp(l->items[i].id, id) == 0)
			return &l->items[i];
	return NULL;
}

static bool is_field_code(const char *tok, size_t len) {
	if (len != 2 || tok[0] != '%')
		return false;
	return strchr("fFuUi ck dDnNvm", tok[1]) != NULL && tok[1] != ' ';
}

bool desktop_build_argv(const struct desktop_entry *e, char ***argv_out, int *argc_out) {
	if (!e || !e->exec || !argv_out || !argc_out)
		return false;
	const char *p = e->exec;
	char **argv = NULL;
	int argc = 0, cap = 0;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\n')
			p++;
		if (!*p)
			break;
		struct strbuf tok;
		strbuf_init(&tok);
		bool any = false;
		while (*p && *p != ' ' && *p != '\t' && *p != '\n') {
			if (*p == '\'' || *p == '"') {
				char q = *p++;
				any = true;
				while (*p && *p != q) {
					if (q == '"' && *p == '\\' && p[1]) {
						p++;
						strbuf_append_ch(&tok, *p++);
					} else {
						strbuf_append_ch(&tok, *p++);
					}
				}
				if (*p == q)
					p++;
			} else if (*p == '\\' && p[1]) {
				p++;
				strbuf_append_ch(&tok, *p++);
				any = true;
			} else if (*p == '%' && p[1]) {
				/* Handle %% and strip field codes like %f, %U. */
				if (p[1] == '%') {
					strbuf_append_ch(&tok, '%');
					any = true;
				} else if (strchr("fFuUickdDnNvm", p[1])) {
					p += 2;
					continue;
				} else {
					strbuf_append_ch(&tok, *p++);
					any = true;
					continue;
				}
				p += 2;
			} else {
				strbuf_append_ch(&tok, *p++);
				any = true;
			}
		}
		if (any && tok.len > 0 && !(tok.len == 2 && is_field_code(tok.data, tok.len))) {
			if (argc + 2 > cap) {
				cap = cap ? cap * 2 : 8;
				char **na = realloc(argv, (size_t)cap * sizeof(*na));
				if (!na) {
					strbuf_free(&tok);
					desktop_argv_free(argv, argc);
					return false;
				}
				argv = na;
			}
			argv[argc++] = tok.data ? tok.data : xstrdup("");
			argv[argc] = NULL;
			/* ownership transferred; avoid free below */
			tok.data = NULL;
		} else {
			strbuf_free(&tok);
		}
	}
	if (argc == 0) {
		free(argv);
		return false;
	}
	*argv_out = argv;
	*argc_out = argc;
	return true;
}

void desktop_argv_free(char **argv, int argc) {
	if (!argv)
		return;
	for (int i = 0; i < argc; i++)
		free(argv[i]);
	free(argv);
}

static int fuzzy_score(const char *hay, const char *needle) {
	if (!needle || !*needle)
		return 1;
	if (!hay || !*hay)
		return 0;
	/* Case-insensitive substring plus prefix and word-boundary bonuses. */
	size_t nl = strlen(needle), hl = strlen(hay);
	if (nl > hl)
		return 0;
	for (size_t i = 0; i + nl <= hl; i++) {
		if (strncasecmp(hay + i, needle, nl) == 0) {
			int score = 100 - (int)i;
			if (i == 0)
				score += 100;
			else if (hay[i - 1] == ' ' || hay[i - 1] == '-' || hay[i - 1] == '_')
				score += 60;
			return score;
		}
	}
	/* Subsequence match on word starts. */
	size_t ni = 0;
	int score = 0;
	bool prev_sep = true;
	for (size_t i = 0; i < hl && ni < nl; i++) {
		char hc = (char)tolower((unsigned char)hay[i]);
		char nc = (char)tolower((unsigned char)needle[ni]);
		if (hc == nc) {
			ni++;
			score += prev_sep ? 12 : 4;
		}
		prev_sep = (hay[i] == ' ' || hay[i] == '-' || hay[i] == '_');
	}
	return ni == nl ? score : 0;
}

static int score_entry(const struct desktop_entry *e, const char *query) {
	char *copy = xstrdup(query);
	char *save = NULL;
	int total = 0;
	int tokens = 0;
	for (char *tok = strtok_r(copy, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save)) {
		tokens++;
		int s = fuzzy_score(e->name, tok);
		int si = fuzzy_score(e->id, tok);
		if (si > s)
			s = si;
		int sc = fuzzy_score(e->categories, tok);
		if (sc > s)
			s = sc;
		if (s == 0) {
			total = 0;
			break;
		}
		total += s;
	}
	free(copy);
	if (tokens == 0)
		return 1;
	return total;
}

struct search_hit {
	int idx;
	int score;
};

static int hit_cmp(const void *a, const void *b) {
	const struct search_hit *ha = a, *hb = b;
	if (ha->score != hb->score)
		return hb->score - ha->score;
	return ha->idx - hb->idx;
}

int desktop_search(const struct desktop_list *l, const char *query, int *out_idx, int max_out) {
	if (!l || !out_idx || max_out <= 0)
		return 0;
	if (!query || !*query) {
		int n = l->count < max_out ? l->count : max_out;
		for (int i = 0; i < n; i++)
			out_idx[i] = i;
		return n;
	}
	struct search_hit *hits = xcalloc((size_t)(l->count > 0 ? l->count : 1), sizeof(*hits));
	int nh = 0;
	for (int i = 0; i < l->count && nh < l->count; i++) {
		int s = score_entry(&l->items[i], query);
		if (s > 0) {
			hits[nh].idx = i;
			hits[nh].score = s;
			nh++;
		}
	}
	qsort(hits, (size_t)nh, sizeof(*hits), hit_cmp);
	int n = nh < max_out ? nh : max_out;
	for (int i = 0; i < n; i++)
		out_idx[i] = hits[i].idx;
	free(hits);
	return n;
}
