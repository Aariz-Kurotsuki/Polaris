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
#include <unistd.h>

#define DESKTOP_MAX_ENTRIES 4096
#define DESKTOP_MAX_SEEN (DESKTOP_MAX_ENTRIES * 2)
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
	free(e->try_exec);
	free(e->only_show_in);
	free(e->not_show_in);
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
				} else if (strcmp(k, "TryExec") == 0 && !out->try_exec) {
					out->try_exec = unescape_desktop_string(v);
					char *t = trim_inplace(out->try_exec);
					if (t != out->try_exec) {
						memmove(out->try_exec, t, strlen(t) + 1);
					}
				} else if (strcmp(k, "OnlyShowIn") == 0 && !out->only_show_in) {
					out->only_show_in = unescape_desktop_string(v);
				} else if (strcmp(k, "NotShowIn") == 0 && !out->not_show_in) {
					out->not_show_in = unescape_desktop_string(v);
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
	out->application = true;
	return true;
}

static int entry_cmp(const void *a, const void *b) {
	const struct desktop_entry *ea = a, *eb = b;
	int c = strcasecmp(ea->name, eb->name);
	if (c != 0)
		return c;
	return strcasecmp(ea->id, eb->id);
}

static bool is_executable_file(const char *path) {
	struct stat st;
	return path && *path && stat(path, &st) == 0 && S_ISREG(st.st_mode) &&
		access(path, X_OK) == 0;
}

bool desktop_default_resolver(const char *name, void *user) {
	(void)user;
	if (!name || !*name)
		return false;
	if (strchr(name, '/'))
		return is_executable_file(name);
	const char *path = getenv("PATH");
	if (!path || !*path)
		path = "/usr/bin:/bin";
	size_t nlen = strlen(name);
	const char *p = path;
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t dlen = colon ? (size_t)(colon - p) : strlen(p);
		if (dlen > 0 && dlen + 1 + nlen < 4096) {
			char buf[4096];
			memcpy(buf, p, dlen);
			buf[dlen] = '/';
			memcpy(buf + dlen + 1, name, nlen + 1);
			if (is_executable_file(buf))
				return true;
		}
		if (!colon)
			break;
		p = colon + 1;
	}
	return false;
}

/* True when token (length tlen) equals one of the ';'-separated items in list,
 * compared case-insensitively and ignoring surrounding blanks. */
static bool desktop_list_has(const char *list, const char *token, size_t tlen) {
	if (!list || !*list || tlen == 0)
		return false;
	const char *p = list;
	while (*p) {
		const char *semi = strchr(p, ';');
		size_t len = semi ? (size_t)(semi - p) : strlen(p);
		const char *s = p;
		while (len > 0 && (*s == ' ' || *s == '\t')) {
			s++;
			len--;
		}
		while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'))
			len--;
		if (len == tlen && strncasecmp(s, token, len) == 0)
			return true;
		if (!semi)
			break;
		p = semi + 1;
	}
	return false;
}

/* True when any ':'-separated component of current matches a ';'-separated item. */
static bool desktop_is_current(const char *list, const char *current) {
	if (!current || !*current)
		return false;
	const char *p = current;
	while (*p) {
		const char *colon = strchr(p, ':');
		size_t len = colon ? (size_t)(colon - p) : strlen(p);
		const char *s = p;
		while (len > 0 && (*s == ' ' || *s == '\t')) {
			s++;
			len--;
		}
		while (len > 0 && (s[len - 1] == ' ' || s[len - 1] == '\t'))
			len--;
		if (len > 0 && desktop_list_has(list, s, len))
			return true;
		if (!colon)
			break;
		p = colon + 1;
	}
	return false;
}

bool desktop_entry_should_show(const struct desktop_entry *e, const char *current_desktop,
		desktop_exec_resolver_fn resolver, void *resolver_user) {
	if (!e || !e->application || e->no_display || e->hidden)
		return false;
	if (e->only_show_in && *e->only_show_in &&
			!desktop_is_current(e->only_show_in, current_desktop))
		return false;
	if (e->not_show_in && *e->not_show_in &&
			desktop_is_current(e->not_show_in, current_desktop))
		return false;
	if (e->try_exec && *e->try_exec) {
		if (!resolver)
			resolver = desktop_default_resolver;
		if (!resolver(e->try_exec, resolver_user))
			return false;
	}
	return true;
}

static bool list_append(struct desktop_list *out, struct desktop_entry *e) {
	if (out->count >= DESKTOP_MAX_ENTRIES)
		return false;
	struct desktop_entry *ni = realloc(out->items,
		(size_t)(out->count + 1) * sizeof(*ni));
	if (!ni)
		return false;
	out->items = ni;
	out->items[out->count++] = *e;
	return true;
}

struct scan_state {
	struct desktop_list *out;
	char **seen;
	int nseen;
	const char *current_desktop;
};

/* Returns true when id has not been seen yet (and records it). Higher-priority
 * directories are scanned first, so every later file with the same id is
 * shadowed regardless of whether the first one ends up displayed. */
static bool scan_mark_seen(struct scan_state *st, const char *id) {
	for (int i = 0; i < st->nseen; i++)
		if (strcmp(st->seen[i], id) == 0)
			return false;
	if (st->nseen >= DESKTOP_MAX_SEEN)
		return false;
	st->seen[st->nseen++] = xstrdup(id);
	return true;
}

static void scan_dir(struct scan_state *st, const char *base, const char *rel, int depth) {
	if (depth > 4 || st->out->count >= DESKTOP_MAX_ENTRIES ||
			st->nseen >= DESKTOP_MAX_SEEN)
		return;
	char *dirpath = rel && *rel ? path_join(base, rel) : xstrdup(base);
	DIR *d = opendir(dirpath);
	if (!d) {
		free(dirpath);
		return;
	}
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (st->out->count >= DESKTOP_MAX_ENTRIES || st->nseen >= DESKTOP_MAX_SEEN)
			break;
		if (de->d_name[0] == '.')
			continue;
		char *child_rel = rel && *rel ? path_join(rel, de->d_name) : xstrdup(de->d_name);
		char *full = path_join(dirpath, de->d_name);
		struct stat sb;
		if (lstat(full, &sb) == 0) {
			if (S_ISDIR(sb.st_mode)) {
				scan_dir(st, base, child_rel, depth + 1);
			} else if (S_ISREG(sb.st_mode)) {
				size_t n = strlen(de->d_name);
				if (n > 8 && strcmp(de->d_name + n - 8, ".desktop") == 0) {
					char *id = xstrdup(child_rel);
					for (char *q = id; *q; q++)
						if (*q == '/')
							*q = '-';
					if (scan_mark_seen(st, id)) {
						struct desktop_entry e;
						if (desktop_parse_file(full, id, &e)) {
							if (desktop_entry_should_show(&e,
									st->current_desktop, NULL, NULL)) {
								if (!list_append(st->out, &e))
									desktop_entry_free(&e);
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
	struct scan_state st;
	memset(&st, 0, sizeof(st));
	st.out = out;
	st.current_desktop = getenv("XDG_CURRENT_DESKTOP");
	st.seen = calloc(DESKTOP_MAX_SEEN, sizeof(*st.seen));
	if (!st.seen)
		return 0;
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
	scan_dir(&st, dh, "", 0);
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
		scan_dir(&st, appdir, "", 0);
		free(appdir);
	}
	free(copy);
	for (int i = 0; i < st.nseen; i++)
		free(st.seen[i]);
	free(st.seen);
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

bool desktop_list_add(struct desktop_list *l, const char *id, const char *name,
		const char *exec, const char *icon, const char *categories) {
	if (!l || !id || !*id || !name || !*name || !exec || !*exec)
		return false;
	if (l->count >= DESKTOP_MAX_ENTRIES || desktop_list_find(l, id))
		return false;
	struct desktop_entry e;
	memset(&e, 0, sizeof(e));
	e.id = xstrdup(id);
	e.path = xstrdup("");
	e.name = xstrdup(name);
	e.exec = xstrdup(exec);
	e.icon = icon && *icon ? xstrdup(icon) : NULL;
	e.categories = categories && *categories ? xstrdup(categories) : NULL;
	e.application = true;
	if (!list_append(l, &e)) {
		desktop_entry_free(&e);
		return false;
	}
	if (l->count > 1)
		qsort(l->items, (size_t)l->count, sizeof(l->items[0]), entry_cmp);
	return true;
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

/* Scores one entry against pre-tokenized query words (avoids per-entry
 * tokenization during interactive typing). */
static int score_entry(const struct desktop_entry *e, char *const *tokens, int ntokens) {
	int total = 0;
	for (int i = 0; i < ntokens; i++) {
		const char *tok = tokens[i];
		int s = fuzzy_score(e->name, tok);
		int si = fuzzy_score(e->id, tok);
		if (si > s)
			s = si;
		int sc = fuzzy_score(e->categories, tok);
		if (sc > s)
			s = sc;
		if (s == 0)
			return 0;
		total += s;
	}
	return ntokens == 0 ? 1 : total;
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
	/* Tokenize once (at most one token per two query bytes plus one) and reuse
	 * the word array for every entry. */
	size_t qlen = strlen(query);
	char *copy = xstrdup(query);
	char **tokens = xmalloc((qlen / 2 + 2) * sizeof(*tokens));
	int ntokens = 0;
	char *save = NULL;
	for (char *tok = strtok_r(copy, " \t", &save); tok; tok = strtok_r(NULL, " \t", &save))
		tokens[ntokens++] = tok;
	struct search_hit *hits = xcalloc((size_t)(l->count > 0 ? l->count : 1), sizeof(*hits));
	int nh = 0;
	for (int i = 0; i < l->count && nh < l->count; i++) {
		int s = score_entry(&l->items[i], tokens, ntokens);
		if (s > 0) {
			hits[nh].idx = i;
			hits[nh].score = s;
			nh++;
		}
	}
	free(tokens);
	free(copy);
	qsort(hits, (size_t)nh, sizeof(*hits), hit_cmp);
	int n = nh < max_out ? nh : max_out;
	for (int i = 0; i < n; i++)
		out_idx[i] = hits[i].idx;
	free(hits);
	return n;
}
