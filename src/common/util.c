#include "util.h"
#include "log.h"

#include <cairo/cairo.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

int64_t polaris_now_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void oom(void) {
	fputs("polaris: out of memory\n", stderr);
	abort();
}

void *xmalloc(size_t n) {
	void *p = malloc(n ? n : 1);
	if (!p)
		oom();
	return p;
}

void *xcalloc(size_t n, size_t size) {
	void *p = calloc(n ? n : 1, size ? size : 1);
	if (!p)
		oom();
	return p;
}

void *xrealloc(void *p, size_t n) {
	void *q = realloc(p, n ? n : 1);
	if (!q)
		oom();
	return q;
}

char *xstrdup(const char *s) {
	if (!s)
		return NULL;
	size_t n = strlen(s) + 1;
	char *p = xmalloc(n);
	memcpy(p, s, n);
	return p;
}

char *xstrndup(const char *s, size_t n) {
	char *p = xmalloc(n + 1);
	memcpy(p, s, n);
	p[n] = 0;
	return p;
}

char *xvasprintf(const char *fmt, va_list ap) {
	char tmp[256];
	va_list ap2;
	va_copy(ap2, ap);
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap2);
	va_end(ap2);
	if (n < 0)
		return xstrdup("");
	if ((size_t)n < sizeof(tmp)) {
		char *out = xmalloc((size_t)n + 1);
		memcpy(out, tmp, (size_t)n + 1);
		return out;
	}
	char *out = xmalloc((size_t)n + 1);
	vsnprintf(out, (size_t)n + 1, fmt, ap);
	return out;
}

char *xasprintf(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	char *out = xvasprintf(fmt, ap);
	va_end(ap);
	return out;
}

void strbuf_init(struct strbuf *sb) {
	sb->data = NULL;
	sb->len = 0;
	sb->cap = 0;
}

void strbuf_free(struct strbuf *sb) {
	free(sb->data);
	sb->data = NULL;
	sb->len = sb->cap = 0;
}

void strbuf_reset(struct strbuf *sb) {
	sb->len = 0;
	if (sb->data)
		sb->data[0] = 0;
}

bool strbuf_reserve(struct strbuf *sb, size_t extra) {
	if (sb->len + extra + 1 <= sb->cap)
		return true;
	size_t cap = sb->cap ? sb->cap : 64;
	while (cap < sb->len + extra + 1)
		cap *= 2;
	char *p = realloc(sb->data, cap);
	if (!p)
		return false;
	sb->data = p;
	sb->cap = cap;
	return true;
}

void strbuf_append_n(struct strbuf *sb, const char *s, size_t n) {
	if (!s || n == 0)
		return;
	if (!strbuf_reserve(sb, n))
		return;
	memcpy(sb->data + sb->len, s, n);
	sb->len += n;
	sb->data[sb->len] = 0;
}

void strbuf_append(struct strbuf *sb, const char *s) {
	if (s)
		strbuf_append_n(sb, s, strlen(s));
}

void strbuf_append_ch(struct strbuf *sb, char c) {
	strbuf_append_n(sb, &c, 1);
}

void strbuf_appendf(struct strbuf *sb, const char *fmt, ...) {
	va_list ap, ap2;
	va_start(ap, fmt);
	va_copy(ap2, ap);
	char tmp[256];
	int n = vsnprintf(tmp, sizeof(tmp), fmt, ap);
	va_end(ap);
	if (n <= 0) {
		va_end(ap2);
		return;
	}
	if ((size_t)n < sizeof(tmp)) {
		strbuf_append_n(sb, tmp, (size_t)n);
	} else if (strbuf_reserve(sb, (size_t)n)) {
		vsnprintf(sb->data + sb->len, (size_t)n + 1, fmt, ap2);
		sb->len += (size_t)n;
	}
	va_end(ap2);
}

char *path_join(const char *a, const char *b) {
	if (!a || !*a)
		return xstrdup(b ? b : "");
	if (!b || !*b)
		return xstrdup(a);
	if (b[0] == '/')
		return xstrdup(b);
	if (a[strlen(a) - 1] == '/')
		return xasprintf("%s%s", a, b);
	return xasprintf("%s/%s", a, b);
}

char *path_dirname(const char *path) {
	const char *slash = path ? strrchr(path, '/') : NULL;
	if (!slash)
		return xstrdup(".");
	if (slash == path)
		return xstrdup("/");
	return xstrndup(path, (size_t)(slash - path));
}

bool mkdir_p(const char *path, mode_t mode) {
	if (!path || !*path)
		return false;
	char *copy = xstrdup(path);
	size_t len = strlen(copy);
	while (len > 1 && copy[len - 1] == '/')
		copy[--len] = 0;
	for (char *p = copy + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = 0;
		if (mkdir(copy, mode) < 0 && errno != EEXIST) {
			free(copy);
			return false;
		}
		*p = '/';
	}
	bool ok = mkdir(copy, mode) == 0 || errno == EEXIST;
	free(copy);
	return ok;
}

bool polaris_ensure_private_dir(const char *path) {
	if (!path || !*path)
		return false;
	struct stat st;
	if (lstat(path, &st) != 0) {
		if (!mkdir_p(path, 0700))
			return false;
		if (lstat(path, &st) != 0)
			return false;
	}
	if (!S_ISDIR(st.st_mode)) {
		LOG_WARN("runtime path %s is not a directory", path);
		return false;
	}
	if (st.st_uid != getuid()) {
		LOG_WARN("runtime path %s is not owned by uid %u", path,
			(unsigned)getuid());
		return false;
	}
	if (chmod(path, 0700) != 0)
		return false;
	if (lstat(path, &st) != 0 || (st.st_mode & 0777) != 0700)
		return false;
	return true;
}

char *user_desktop_dir(void) {
	const char *home = getenv("HOME");
	if (!home || home[0] != '/')
		home = "/tmp";
	const char *cfg = getenv("XDG_CONFIG_HOME");
	char *cfgdir = (cfg && cfg[0] == '/') ? xstrdup(cfg) : path_join(home, ".config");
	char *path = path_join(cfgdir, "user-dirs.dirs");
	free(cfgdir);
	char *data = read_file(path, 64 * 1024, NULL);
	free(path);
	if (data) {
		char *p = data;
		while (p && *p) {
			char *nl = strchr(p, '\n');
			if (nl)
				*nl = 0;
			char *line = p;
			while (*line == ' ' || *line == '\t')
				line++;
			if (strncmp(line, "XDG_DESKTOP_DIR=", 16) == 0) {
				char *v = line + 16;
				while (*v == ' ' || *v == '\t')
					v++;
				size_t vl = strlen(v);
				if (vl >= 2 && v[0] == '"' && v[vl - 1] == '"') {
					v[vl - 1] = 0;
					v++;
				} else if (vl >= 2 && v[0] == '\'' && v[vl - 1] == '\'') {
					v[vl - 1] = 0;
					v++;
				}
				/* Expand a leading $HOME or ${HOME}. */
				const char *rest = NULL;
				if (strncmp(v, "$HOME/", 6) == 0)
					rest = v + 5;
				else if (strncmp(v, "${HOME}/", 8) == 0)
					rest = v + 7;
				else if (strcmp(v, "$HOME") == 0 || strcmp(v, "${HOME}") == 0)
					rest = "";
				if (rest) {
					char *out = *rest ? path_join(home, rest + 1) : xstrdup(home);
					free(data);
					return out;
				}
				if (v[0] == '/') {
					char *out = xstrdup(v);
					free(data);
					return out;
				}
			}
			if (!nl)
				break;
			p = nl + 1;
		}
		free(data);
	}
	return path_join(home, "Desktop");
}

static char *xdg_dir(const char *env, const char *fallback_rel, const char *name) {
	const char *base = getenv(env);
	if (base && base[0] == '/')
		return path_join(base, name);
	const char *home = getenv("HOME");
	if (!home || !*home)
		home = "/tmp";
	char *fb = path_join(home, fallback_rel);
	char *out = path_join(fb, name);
	free(fb);
	return out;
}

char *polaris_config_dir(void) {
	return xdg_dir("XDG_CONFIG_HOME", ".config", "polaris");
}

char *polaris_state_dir(void) {
	return xdg_dir("XDG_STATE_HOME", ".local/state", "polaris");
}

char *polaris_cache_dir(void) {
	return xdg_dir("XDG_CACHE_HOME", ".cache", "polaris");
}

char *polaris_runtime_dir(void) {
	const char *rt = getenv("XDG_RUNTIME_DIR");
	if (rt && rt[0] == '/')
		return path_join(rt, "polaris");
	char *fb = xasprintf("/tmp/polaris-%u", (unsigned)getuid());
	return fb;
}

char *read_file(const char *path, size_t max_bytes, size_t *len_out) {
	if (len_out)
		*len_out = 0;
	if (!path)
		return NULL;
	if (max_bytes == 0)
		max_bytes = 1024 * 1024;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return NULL;
	struct stat st;
	if (fstat(fd, &st) < 0 || !S_ISREG(st.st_mode)) {
		close(fd);
		return NULL;
	}
	size_t cap = 4096;
	if (st.st_size > 0 && (size_t)st.st_size < max_bytes)
		cap = (size_t)st.st_size + 1;
	char *buf = malloc(cap + 1);
	if (!buf) {
		close(fd);
		return NULL;
	}
	size_t len = 0;
	for (;;) {
		if (len >= max_bytes)
			break;
		if (len == cap) {
			size_t ncap = cap * 2;
			if (ncap > max_bytes + 1)
				ncap = max_bytes + 1;
			char *nb = realloc(buf, ncap + 1);
			if (!nb) {
				free(buf);
				close(fd);
				return NULL;
			}
			buf = nb;
			cap = ncap;
		}
		size_t want = cap - len;
		if (want > max_bytes - len)
			want = max_bytes - len;
		ssize_t n = read(fd, buf + len, want);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			free(buf);
			close(fd);
			return NULL;
		}
		if (n == 0)
			break;
		len += (size_t)n;
	}
	close(fd);
	buf[len] = 0;
	if (len_out)
		*len_out = len;
	return buf;
}

static bool write_file_atomic_impl(const char *path, const char *data, size_t len, bool sync) {
	if (!path || !data)
		return false;
	char *dir = path_dirname(path);
	if (!mkdir_p(dir, 0700)) {
		LOG_WARN("cannot create directory %s: %s", dir, strerror(errno));
		free(dir);
		return false;
	}
	char *tmp = NULL;
	int fd = -1;
	for (unsigned attempt = 0; attempt < 16; attempt++) {
		free(tmp);
		tmp = xasprintf("%s/.tmp.%ld.%u", dir, (long)getpid(),
			(unsigned)((rand() & 0xffff) + attempt));
		fd = open(tmp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
		if (fd >= 0 || errno != EEXIST)
			break;
	}
	if (fd < 0) {
		LOG_WARN("cannot create %s: %s", tmp ? tmp : dir, strerror(errno));
		free(tmp);
		free(dir);
		return false;
	}
	size_t off = 0;
	bool ok = true;
	while (off < len) {
		ssize_t n = write(fd, data + off, len - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			ok = false;
			break;
		}
		off += (size_t)n;
	}
	if (ok && sync && fsync(fd) < 0)
		ok = false;
	if (close(fd) < 0)
		ok = false;
	if (ok && rename(tmp, path) < 0) {
		LOG_WARN("cannot rename %s -> %s: %s", tmp, path, strerror(errno));
		ok = false;
	}
	if (!ok)
		unlink(tmp);
	else if (sync) {
		int dfd = open(dir, O_RDONLY | O_DIRECTORY | O_CLOEXEC);
		if (dfd >= 0) {
			(void)fsync(dfd);
			close(dfd);
		}
	}
	free(tmp);
	free(dir);
	return ok;
}

bool write_file_atomic(const char *path, const char *data, size_t len) {
	return write_file_atomic_impl(path, data, len, true);
}

bool write_file_atomic_str(const char *path, const char *data) {
	return write_file_atomic(path, data, data ? strlen(data) : 0);
}

bool write_file_atomic_nosync(const char *path, const char *data, size_t len) {
	return write_file_atomic_impl(path, data, len, false);
}

bool write_file_atomic_nosync_str(const char *path, const char *data) {
	return write_file_atomic_nosync(path, data, data ? strlen(data) : 0);
}

struct png_stream_ctx {
	int fd;
	bool ok;
};

static cairo_status_t png_stream_write(void *closure, const unsigned char *data,
		unsigned int length) {
	struct png_stream_ctx *ctx = closure;
	size_t off = 0;
	while (off < length) {
		ssize_t n = write(ctx->fd, data + off, length - off);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			ctx->ok = false;
			return CAIRO_STATUS_WRITE_ERROR;
		}
		off += (size_t)n;
	}
	return CAIRO_STATUS_SUCCESS;
}

bool write_png_atomic(const char *path, cairo_surface_t *surface) {
	if (!path || !*path || !surface)
		return false;
	if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS)
		return false;
	char *dir = path_dirname(path);
	if (!dir) {
		return false;
	}
	char *tmpl = xasprintf("%s/.polaris-png-XXXXXX", dir);
	free(dir);
	int fd = mkstemp(tmpl);
	if (fd < 0) {
		LOG_WARN("cannot create temp PNG for %s: %s", path, strerror(errno));
		free(tmpl);
		return false;
	}
	(void)fcntl(fd, F_SETFD, FD_CLOEXEC);
	struct png_stream_ctx ctx = { .fd = fd, .ok = true };
	cairo_status_t st = cairo_surface_write_to_png_stream(surface,
		png_stream_write, &ctx);
	bool ok = st == CAIRO_STATUS_SUCCESS && ctx.ok;
	(void)fsync(fd); /* durability is best-effort for screenshots */
	if (close(fd) != 0)
		ok = false;
	if (ok && rename(tmpl, path) < 0) {
		LOG_WARN("cannot rename temp PNG to %s: %s", path, strerror(errno));
		ok = false;
	}
	if (!ok)
		unlink(tmpl);
	free(tmpl);
	return ok;
}

char *trim_inplace(char *s) {
	if (!s)
		return NULL;
	while (*s && isspace((unsigned char)*s))
		s++;
	size_t n = strlen(s);
	while (n > 0 && isspace((unsigned char)s[n - 1]))
		s[--n] = 0;
	return s;
}

bool parse_bool(const char *s, bool fallback) {
	if (!s)
		return fallback;
	while (*s && isspace((unsigned char)*s))
		s++;
	if (strcasecmp(s, "on") == 0 || strcasecmp(s, "true") == 0 ||
			strcasecmp(s, "yes") == 0 || strcmp(s, "1") == 0)
		return true;
	if (strcasecmp(s, "off") == 0 || strcasecmp(s, "false") == 0 ||
			strcasecmp(s, "no") == 0 || strcmp(s, "0") == 0)
		return false;
	return fallback;
}

double parse_double(const char *s, double fallback, double min, double max) {
	if (!s || !*s)
		return fallback;
	char *end = NULL;
	errno = 0;
	double v = strtod(s, &end);
	if (errno != 0 || end == s)
		return fallback;
	while (*end && isspace((unsigned char)*end))
		end++;
	if (*end != 0)
		return fallback;
	if (v < min)
		v = min;
	if (v > max)
		v = max;
	return v;
}

int parse_int(const char *s, int fallback, int min, int max) {
	if (!s || !*s)
		return fallback;
	char *end = NULL;
	errno = 0;
	long v = strtol(s, &end, 10);
	if (errno != 0 || end == s)
		return fallback;
	while (*end && isspace((unsigned char)*end))
		end++;
	if (*end != 0)
		return fallback;
	if (v < min)
		v = min;
	if (v > max)
		v = max;
	return (int)v;
}

void strbuf_append_json_string(struct strbuf *sb, const char *s) {
	strbuf_append_ch(sb, '"');
	if (s) {
		for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
			switch (*p) {
			case '"': strbuf_append(sb, "\\\""); break;
			case '\\': strbuf_append(sb, "\\\\"); break;
			case '\n': strbuf_append(sb, "\\n"); break;
			case '\r': strbuf_append(sb, "\\r"); break;
			case '\t': strbuf_append(sb, "\\t"); break;
			default:
				if (*p < 0x20)
					strbuf_appendf(sb, "\\u%04x", *p);
				else
					strbuf_append_ch(sb, (char)*p);
			}
		}
	}
	strbuf_append_ch(sb, '"');
}

void sanitize_line_field(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	size_t i = 0;
	if (src) {
		size_t n = 0;
		for (const unsigned char *p = (const unsigned char *)src; *p && i + 1 < cap; p++, n++) {
			unsigned char c = *p;
			dst[i++] = (c < 0x20 || c == 0x7f) ? ' ' : (char)c;
		}
		/* Do not leave a partial UTF-8 sequence behind when the field was cut. */
		if (src[n] && i > 0) {
			while (i > 0 && ((unsigned char)src[i] & 0xc0) == 0x80)
				i--;
		}
	}
	dst[i] = 0;
}

bool set_cloexec(int fd) {
	int flags = fcntl(fd, F_GETFD);
	if (flags < 0)
		return false;
	return fcntl(fd, F_SETFD, flags | FD_CLOEXEC) == 0;
}

bool set_nonblock(int fd) {
	int flags = fcntl(fd, F_GETFL);
	if (flags < 0)
		return false;
	return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}
