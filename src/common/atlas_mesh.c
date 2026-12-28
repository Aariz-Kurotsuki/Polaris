#include "atlas_mesh.h"
#include "wallpaper.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define ATLAS_MESH_STATUS_MAX (64 * 1024)

struct mesh_node_def {
	const char *id;
	const char *label;
};

static const struct mesh_node_def mesh_nodes[] = {
	{ "atlas-terminal", "Terminal" },
	{ "atfind", "AT-Find" },
	{ "atlas-bg", "Mira" },
	{ "atlas-sigil", "Sigil" },
	{ "atlas-edit", "Lyra" },
	{ "atlas-disk", "Quasar" },
	{ "atlas-monitor", "Orion" },
	{ "atex", "ATEX" },
};
#define MESH_NODE_COUNT ((int)(sizeof(mesh_nodes) / sizeof(mesh_nodes[0])))

const char *atlas_mesh_node_label(const char *node) {
	if (!node || !*node)
		return NULL;
	for (int i = 0; i < MESH_NODE_COUNT; i++)
		if (strcmp(mesh_nodes[i].id, node) == 0)
			return mesh_nodes[i].label;
	return NULL;
}

char *atlas_mesh_cache_root(void) {
	const char *v = getenv("ATLAS_CACHE_DIR");
	if (v && *v)
		return xstrdup(v);
	v = getenv("XDG_CACHE_HOME");
	if (v && *v)
		return xstrdup(v);
	const char *home = getenv("HOME");
	if (!home || !*home)
		return NULL;
	return path_join(home, ".cache");
}

static void copy_str(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	size_t i = 0;
	if (src) {
		while (src[i] && i + 1 < cap) {
			dst[i] = src[i];
			i++;
		}
	}
	dst[i] = 0;
}

static void copy_clean(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	size_t i = 0;
	if (src) {
		while (src[i] && i + 1 < cap) {
			unsigned char c = (unsigned char)src[i];
			dst[i] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
			i++;
		}
	}
	dst[i] = 0;
}

static void short_path(char *out, size_t cap, const char *path) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!path || !*path)
		return;
	const char *home = getenv("HOME");
	size_t hl = (home && *home) ? strlen(home) : 0;
	if (hl > 0 && strncmp(path, home, hl) == 0 &&
			(path[hl] == '/' || path[hl] == 0)) {
		struct strbuf sb;
		strbuf_init(&sb);
		strbuf_append(&sb, "~");
		strbuf_append(&sb, path + hl);
		copy_clean(out, cap, sb.data ? sb.data : "~");
		strbuf_free(&sb);
		return;
	}
	copy_clean(out, cap, path);
}

static const char *path_basename(const char *path) {
	if (!path || !*path)
		return "";
	const char *slash = strrchr(path, '/');
	return slash ? slash + 1 : path;
}

/* ------------------------------------------------------------------ pid liveness */

static bool pid_alive(long pid) {
	if (pid <= 0 || pid > 2147483647L)
		return false;
	if (kill((pid_t)pid, 0) != 0 && errno != EPERM)
		return false;
	char path[64];
	int n = snprintf(path, sizeof(path), "/proc/%ld/stat", pid);
	if (n < 0 || (size_t)n >= sizeof(path))
		return true;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return true;
	char buf[512];
	ssize_t r = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (r <= 0)
		return true;
	buf[r] = 0;
	/* Format: pid (comm) state ...; comm may contain spaces and ')'. */
	char *rp = strrchr(buf, ')');
	if (!rp || rp[1] != ' ')
		return true;
	char state = rp[2];
	return !(state == 'Z' || state == 'X' || state == 'x');
}

/* ------------------------------------------------------------------ JSON scanner */

struct jp {
	const char *p;
};

static void jskip_ws(struct jp *j) {
	while (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r')
		j->p++;
}

static bool jstring(struct jp *j, char *out, size_t cap) {
	jskip_ws(j);
	if (*j->p != '"')
		return false;
	j->p++;
	size_t n = 0;
	if (out && cap)
		out[0] = 0;
	for (;;) {
		unsigned char c = (unsigned char)*j->p;
		if (!c)
			return false;
		j->p++;
		if (c == '"')
			break;
		if (c < 0x20)
			return false;
		if (c == '\\') {
			unsigned char e = (unsigned char)*j->p;
			if (!e)
				return false;
			j->p++;
			switch (e) {
			case '"': c = '"'; break;
			case '\\': c = '\\'; break;
			case '/': c = '/'; break;
			case 'b': c = '\b'; break;
			case 'f': c = '\f'; break;
			case 'n': c = '\n'; break;
			case 'r': c = '\r'; break;
			case 't': c = '\t'; break;
			case 'u': {
				unsigned v = 0;
				for (int k = 0; k < 4; k++) {
					unsigned char hc = (unsigned char)*j->p;
					if (!hc)
						return false;
					v <<= 4;
					if (hc >= '0' && hc <= '9')
						v |= (unsigned)(hc - '0');
					else if (hc >= 'a' && hc <= 'f')
						v |= (unsigned)(hc - 'a' + 10);
					else if (hc >= 'A' && hc <= 'F')
						v |= (unsigned)(hc - 'A' + 10);
					else
						return false;
					j->p++;
				}
				c = v < 0x80 ? (unsigned char)v : '?';
				break;
			}
			default:
				c = e;
				break;
			}
			if (c < 0x20)
				c = ' ';
		}
		if (out && cap && n + 1 < cap)
			out[n] = (char)c;
		n++;
	}
	if (out && cap)
		out[n < cap ? n : cap - 1] = 0;
	return true;
}

static bool jskip_composite(struct jp *j) {
	char stack[32];
	int sp = 0;
	if (*j->p == '{')
		stack[sp++] = '}';
	else if (*j->p == '[')
		stack[sp++] = ']';
	else
		return false;
	j->p++;
	while (*j->p) {
		char c = *j->p;
		if (c == '"') {
			if (!jstring(j, NULL, 0))
				return false;
			continue;
		}
		j->p++;
		if (c == '{') {
			if (sp >= (int)sizeof(stack))
				return false;
			stack[sp++] = '}';
		} else if (c == '[') {
			if (sp >= (int)sizeof(stack))
				return false;
			stack[sp++] = ']';
		} else if (c == '}' || c == ']') {
			if (sp == 0 || stack[sp - 1] != c)
				return false;
			sp--;
			if (sp == 0)
				return true;
		}
	}
	return false;
}

static bool jvalue(struct jp *j, char *out, size_t cap, bool *is_str) {
	jskip_ws(j);
	if (!*j->p)
		return false;
	if (*j->p == '"') {
		if (is_str)
			*is_str = true;
		return jstring(j, out, cap);
	}
	if (is_str)
		*is_str = false;
	const char *start = j->p;
	while (*j->p && *j->p != ',' && *j->p != '}' && *j->p != ']' &&
		*j->p != ' ' && *j->p != '\t' && *j->p != '\n' && *j->p != '\r')
		j->p++;
	size_t n = (size_t)(j->p - start);
	if (n == 0)
		return false;
	if (out && cap) {
		size_t c = n < cap - 1 ? n : cap - 1;
		memcpy(out, start, c);
		out[c] = 0;
	}
	return true;
}

static bool parse_ll(const char *s, long long *out) {
	if (!s || !*s)
		return false;
	char *end = NULL;
	errno = 0;
	long long v = strtoll(s, &end, 10);
	if (errno || !end || *end)
		return false;
	*out = v;
	return true;
}

static bool parse_ull(const char *s, unsigned long long *out) {
	if (!s || !*s || s[0] == '-')
		return false;
	char *end = NULL;
	errno = 0;
	unsigned long long v = strtoull(s, &end, 10);
	if (errno || !end || *end)
		return false;
	*out = v;
	return true;
}

static bool parse_dbl(const char *s, double *out) {
	if (!s || !*s)
		return false;
	char *end = NULL;
	errno = 0;
	double v = strtod(s, &end);
	if (errno || !end || *end || v != v)
		return false;
	*out = v;
	return true;
}

/* ------------------------------------------------------------------ parse */

static void build_summary(const char *node, const char *cwd, const char *branch,
		const char *state, const char *stage, const char *cipher,
		const char *wallpaper, const char *root, const char *path,
		bool modified, bool has_entries, unsigned long long entries,
		bool has_files, unsigned long long files, double cpu, double mem_pct,
		char *out, size_t cap) {
	struct strbuf sb;
	strbuf_init(&sb);
	char sp[ATLAS_MESH_CWD_LEN];
	if (strcmp(node, "atlas-terminal") == 0) {
		short_path(sp, sizeof(sp), cwd);
		if (sp[0])
			strbuf_append(&sb, sp);
		if (branch[0]) {
			if (sb.len)
				strbuf_append(&sb, " \xc2\xb7 ");
			strbuf_append(&sb, branch);
		}
	} else if (strcmp(node, "atfind") == 0) {
		if (has_entries)
			strbuf_appendf(&sb, "%llu entries", entries);
		short_path(sp, sizeof(sp), root);
		if (sp[0]) {
			if (sb.len)
				strbuf_append(&sb, " \xc2\xb7 ");
			strbuf_append(&sb, sp);
		}
	} else if (strcmp(node, "atlas-bg") == 0) {
		const char *base = path_basename(wallpaper);
		if (base && *base)
			strbuf_append(&sb, base);
		if (state[0]) {
			if (sb.len)
				strbuf_append(&sb, " \xc2\xb7 ");
			strbuf_append(&sb, state);
		}
	} else if (strcmp(node, "atlas-sigil") == 0) {
		if (stage[0])
			strbuf_append(&sb, stage);
		if (cipher[0]) {
			if (sb.len)
				strbuf_append(&sb, " \xc2\xb7 ");
			strbuf_append(&sb, cipher);
		}
	} else if (strcmp(node, "atlas-edit") == 0) {
		short_path(sp, sizeof(sp), path);
		strbuf_append(&sb, sp[0] ? sp : "untitled");
		if (modified)
			strbuf_append(&sb, " \xc2\xb7 modified");
	} else if (strcmp(node, "atlas-disk") == 0) {
		strbuf_append(&sb, state[0] ? state : "idle");
		if (has_files)
			strbuf_appendf(&sb, " \xc2\xb7 %llu files", files);
	} else if (strcmp(node, "atlas-monitor") == 0) {
		strbuf_append(&sb, state[0] ? state : "live");
		if (cpu >= 0.0)
			strbuf_appendf(&sb, " \xc2\xb7 cpu %.1f%%", cpu);
		if (mem_pct >= 0.0)
			strbuf_appendf(&sb, " \xc2\xb7 mem %.1f%%", mem_pct);
	} else if (strcmp(node, "atex") == 0) {
		short_path(sp, sizeof(sp), cwd);
		if (sp[0])
			strbuf_append(&sb, sp);
	}
	copy_clean(out, cap, sb.data ? sb.data : "");
	strbuf_free(&sb);
}

bool atlas_mesh_parse_status(const char *json, const char *expect_node,
		struct atlas_mesh_peer *out) {
	if (!json || !out)
		return false;
	memset(out, 0, sizeof(*out));
	char node[ATLAS_MESH_NODE_LEN] = "", version[ATLAS_MESH_VERSION_LEN] = "";
	char cwd[ATLAS_MESH_CWD_LEN] = "", branch[ATLAS_MESH_BRANCH_LEN] = "";
	char state[32] = "", stage[48] = "", cipher[64] = "";
	char wallpaper[512] = "", root[512] = "", path[512] = "";
	bool has_node = false, has_contract = false, has_present = false;
	bool has_pid = false, has_entries = false, has_files = false;
	bool present = false, modified = false;
	long long contract = 0, pid = 0, updated = 0;
	unsigned long long entries = 0, files = 0;
	double cpu = -1.0, mem_pct = -1.0;

	struct jp j = { json };
	jskip_ws(&j);
	if (*j.p != '{')
		return false;
	j.p++;
	jskip_ws(&j);
	if (*j.p == '}') {
		j.p++;
	} else {
		for (;;) {
			char key[40];
			if (!jstring(&j, key, sizeof(key)))
				return false;
			jskip_ws(&j);
			if (*j.p != ':')
				return false;
			j.p++;
			jskip_ws(&j);
			if (!*j.p)
				return false;
			if (*j.p == '{' || *j.p == '[') {
				if (!jskip_composite(&j))
					return false;
			} else {
				char val[512];
				bool is_str = false;
				if (!jvalue(&j, val, sizeof(val), &is_str))
					return false;
				if (strcmp(key, "node") == 0) {
					if (!is_str)
						return false;
					copy_str(node, sizeof(node), val);
					has_node = true;
				} else if (strcmp(key, "version") == 0) {
					if (is_str)
						copy_clean(version, sizeof(version), val);
				} else if (strcmp(key, "contract") == 0) {
					if (is_str || !parse_ll(val, &contract))
						return false;
					has_contract = true;
				} else if (strcmp(key, "present") == 0) {
					if (is_str)
						return false;
					if (strcmp(val, "true") == 0)
						present = true;
					else if (strcmp(val, "false") == 0)
						present = false;
					else
						return false;
					has_present = true;
				} else if (strcmp(key, "pid") == 0) {
					if (strcmp(val, "null") == 0) {
						has_pid = false;
					} else if (is_str || !parse_ll(val, &pid)) {
						return false;
					} else {
						has_pid = true;
					}
				} else if (strcmp(key, "updated") == 0) {
					long long u;
					if (!is_str && parse_ll(val, &u))
						updated = u;
				} else if (strcmp(key, "cwd") == 0) {
					if (is_str)
						copy_str(cwd, sizeof(cwd), val);
				} else if (strcmp(key, "branch") == 0) {
					if (is_str)
						copy_clean(branch, sizeof(branch), val);
				} else if (strcmp(key, "state") == 0) {
					if (is_str)
						copy_clean(state, sizeof(state), val);
				} else if (strcmp(key, "stage") == 0) {
					if (is_str)
						copy_clean(stage, sizeof(stage), val);
				} else if (strcmp(key, "cipher") == 0) {
					if (is_str)
						copy_clean(cipher, sizeof(cipher), val);
				} else if (strcmp(key, "wallpaper") == 0) {
					if (is_str)
						copy_str(wallpaper, sizeof(wallpaper), val);
				} else if (strcmp(key, "root") == 0) {
					if (is_str)
						copy_str(root, sizeof(root), val);
				} else if (strcmp(key, "path") == 0) {
					if (is_str)
						copy_str(path, sizeof(path), val);
				} else if (strcmp(key, "entries") == 0) {
					if (!is_str && parse_ull(val, &entries))
						has_entries = true;
				} else if (strcmp(key, "files") == 0) {
					if (!is_str && parse_ull(val, &files))
						has_files = true;
				} else if (strcmp(key, "modified") == 0) {
					if (!is_str) {
						if (strcmp(val, "true") == 0)
							modified = true;
						else if (strcmp(val, "false") == 0)
							modified = false;
					}
				} else if (strcmp(key, "cpu") == 0) {
					double d;
					if (!is_str && parse_dbl(val, &d))
						cpu = d;
				} else if (strcmp(key, "mem_pct") == 0) {
					double d;
					if (!is_str && parse_dbl(val, &d))
						mem_pct = d;
				}
			}
			jskip_ws(&j);
			if (*j.p == ',') {
				j.p++;
				jskip_ws(&j);
				continue;
			}
			if (*j.p == '}') {
				j.p++;
				break;
			}
			return false;
		}
	}
	jskip_ws(&j);
	if (*j.p != 0)
		return false;
	if (!has_node || !node[0])
		return false;
	if (expect_node && *expect_node && strcmp(node, expect_node) != 0)
		return false;
	const char *label = atlas_mesh_node_label(node);
	if (!label)
		return false;
	if (!has_contract || contract != 1)
		return false;
	if (!has_present || !present)
		return false;
	if (has_pid && (pid <= 0 || pid > 2147483647LL || !pid_alive((long)pid)))
		return false;

	copy_str(out->node, sizeof(out->node), node);
	copy_str(out->label, sizeof(out->label), label);
	copy_str(out->version, sizeof(out->version), version);
	copy_str(out->cwd, sizeof(out->cwd), cwd);
	copy_str(out->branch, sizeof(out->branch), branch);
	out->updated = updated;
	out->pid = has_pid ? (int)pid : 0;
	build_summary(node, cwd, branch, state, stage, cipher, wallpaper, root, path,
		modified, has_entries, entries, has_files, files, cpu, mem_pct,
		out->summary, sizeof(out->summary));
	return true;
}

/* ------------------------------------------------------------------ scan */

static char *node_status_path(const char *root, const char *node) {
	if (strcmp(node, "atlas-bg") == 0) {
		char *dir = pwall_mira_cache_dir();
		if (dir) {
			char *p = path_join(dir, "status.json");
			free(dir);
			return p;
		}
	}
	if (!root || !*root)
		return NULL;
	char *dir = path_join(root, node);
	if (!dir)
		return NULL;
	char *p = path_join(dir, "status.json");
	free(dir);
	return p;
}

static char *read_status_fd(int fd, const struct stat *st) {
	if (st->st_size < 0 || st->st_size > ATLAS_MESH_STATUS_MAX)
		return NULL;
	size_t cap = ATLAS_MESH_STATUS_MAX + 1;
	char *buf = malloc(cap);
	if (!buf)
		return NULL;
	size_t len = 0;
	for (;;) {
		if (len >= ATLAS_MESH_STATUS_MAX) {
			free(buf);
			return NULL;
		}
		ssize_t n = read(fd, buf + len, ATLAS_MESH_STATUS_MAX - len);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			free(buf);
			return NULL;
		}
		if (n == 0)
			break;
		len += (size_t)n;
	}
	buf[len] = 0;
	return buf;
}

void atlas_mesh_scan(struct atlas_mesh_list *list) {
	if (!list)
		return;
	struct atlas_mesh_list prev = *list;
	struct atlas_mesh_list next;
	memset(&next, 0, sizeof(next));
	char *root = atlas_mesh_cache_root();
	for (int k = 0; k < MESH_NODE_COUNT; k++) {
		const char *id = mesh_nodes[k].id;
		char *path = node_status_path(root, id);
		if (!path)
			continue;
		int fd = open(path, O_RDONLY | O_CLOEXEC);
		free(path);
		if (fd < 0)
			continue;
		struct stat st;
		if (fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
			close(fd);
			continue;
		}
		const struct atlas_mesh_peer *old = NULL;
		for (int i = 0; i < prev.count; i++) {
			if (strcmp(prev.peers[i].node, id) == 0) {
				old = &prev.peers[i];
				break;
			}
		}
		if (old && old->inode == (unsigned long long)st.st_ino &&
				old->size == (long long)st.st_size &&
				old->mtime_sec == (long long)st.st_mtim.tv_sec &&
				old->mtime_nsec == (long)st.st_mtim.tv_nsec) {
			close(fd);
			/* An unchanged file is reused without reparsing, but the owning
			 * process may have exited since the last scan: drop it if dead. */
			if (old->pid > 0 && !pid_alive(old->pid))
				continue;
			if (next.count < ATLAS_MESH_MAX)
				next.peers[next.count++] = *old;
			continue;
		}
		char *data = read_status_fd(fd, &st);
		close(fd);
		if (!data)
			continue;
		struct atlas_mesh_peer peer;
		bool ok = atlas_mesh_parse_status(data, id, &peer);
		free(data);
		if (!ok)
			continue;
		peer.inode = (unsigned long long)st.st_ino;
		peer.size = (long long)st.st_size;
		peer.mtime_sec = (long long)st.st_mtim.tv_sec;
		peer.mtime_nsec = (long)st.st_mtim.tv_nsec;
		if (next.count < ATLAS_MESH_MAX)
			next.peers[next.count++] = peer;
	}
	free(root);
	*list = next;
}

int atlas_mesh_find(const struct atlas_mesh_list *list, const char *node) {
	if (!list || !node)
		return -1;
	for (int i = 0; i < list->count; i++)
		if (strcmp(list->peers[i].node, node) == 0)
			return i;
	return -1;
}

/* ------------------------------------------------------------------ output */

void atlas_mesh_append_array(const struct atlas_mesh_list *list, struct strbuf *sb) {
	if (!sb)
		return;
	strbuf_append_ch(sb, '[');
	if (list) {
		for (int i = 0; i < list->count; i++) {
			const struct atlas_mesh_peer *p = &list->peers[i];
			if (i > 0)
				strbuf_append_ch(sb, ',');
			strbuf_append(sb, "{\"node\":");
			strbuf_append_json_string(sb, p->node);
			strbuf_append(sb, ",\"label\":");
			strbuf_append_json_string(sb, p->label);
			strbuf_append(sb, ",\"version\":");
			strbuf_append_json_string(sb, p->version);
			strbuf_append(sb, ",\"summary\":");
			strbuf_append_json_string(sb, p->summary);
			strbuf_append(sb, ",\"cwd\":");
			strbuf_append_json_string(sb, p->cwd);
			strbuf_append(sb, ",\"branch\":");
			strbuf_append_json_string(sb, p->branch);
			strbuf_appendf(sb, ",\"updated\":%lld,\"pid\":%d}",
				p->updated, p->pid);
		}
	}
	strbuf_append_ch(sb, ']');
}

void atlas_mesh_labels(const struct atlas_mesh_list *list, struct strbuf *sb,
		const char *sep) {
	if (!sb)
		return;
	if (!list || list->count <= 0) {
		strbuf_append(sb, "none");
		return;
	}
	if (!sep)
		sep = " ";
	for (int i = 0; i < list->count; i++) {
		if (i > 0)
			strbuf_append(sb, sep);
		strbuf_append(sb, list->peers[i].label);
	}
}

char *atlas_mesh_text(const struct atlas_mesh_list *list) {
	struct strbuf sb;
	strbuf_init(&sb);
	if (!list || list->count <= 0) {
		strbuf_append(&sb, "mesh 0 (no peers)\n");
		return sb.data ? sb.data : xstrdup("mesh 0 (no peers)\n");
	}
	strbuf_appendf(&sb, "mesh %d\n", list->count);
	for (int i = 0; i < list->count; i++) {
		const struct atlas_mesh_peer *p = &list->peers[i];
		strbuf_appendf(&sb, "%s  %s", p->label, p->summary[0] ? p->summary : p->node);
		if (p->version[0])
			strbuf_appendf(&sb, "  (v%s)", p->version);
		if (p->pid > 0)
			strbuf_appendf(&sb, "  [pid %d]", p->pid);
		strbuf_append_ch(&sb, '\n');
	}
	return sb.data ? sb.data : xstrdup("");
}
