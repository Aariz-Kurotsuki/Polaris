#ifndef POLARIS_UTIL_H
#define POLARIS_UTIL_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define POLARIS_VERSION "0.1.0"

/* Monotonic milliseconds since an arbitrary epoch; 0 if the clock fails. */
int64_t polaris_now_ms(void);

struct strbuf {
	char *data;
	size_t len;
	size_t cap;
};

void strbuf_init(struct strbuf *sb);
void strbuf_free(struct strbuf *sb);
void strbuf_reset(struct strbuf *sb);
bool strbuf_reserve(struct strbuf *sb, size_t extra);
void strbuf_append(struct strbuf *sb, const char *s);
void strbuf_append_n(struct strbuf *sb, const char *s, size_t n);
void strbuf_append_ch(struct strbuf *sb, char c);
void strbuf_appendf(struct strbuf *sb, const char *fmt, ...)
	__attribute__((format(printf, 2, 3)));

void *xmalloc(size_t n);
void *xcalloc(size_t n, size_t size);
void *xrealloc(void *p, size_t n);
char *xstrdup(const char *s);
char *xstrndup(const char *s, size_t n);
char *xasprintf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
#include <stdarg.h>
char *xvasprintf(const char *fmt, va_list ap);

/* Paths: returned strings are heap-allocated and must be freed. */
char *polaris_config_dir(void);
char *polaris_state_dir(void);
char *polaris_cache_dir(void);
char *polaris_runtime_dir(void);
char *path_join(const char *a, const char *b);
char *path_dirname(const char *path);
bool mkdir_p(const char *path, mode_t mode);
/* Create/open a directory that must be a real directory owned by this user with
 * mode 0700 (never follows a final symlink). Used for runtime/IPC directories. */
bool polaris_ensure_private_dir(const char *path);
/* Desktop directory from $XDG_CONFIG_HOME/user-dirs.dirs (XDG_DESKTOP_DIR),
 * falling back to $HOME/Desktop. Always heap-allocated and absolute when HOME is. */
char *user_desktop_dir(void);

/* Read a whole file, limited to max_bytes (0 = default 1 MiB).
 * Returns NULL on any error. Result is NUL-terminated. */
char *read_file(const char *path, size_t max_bytes, size_t *len_out);
/* Atomic write: temp file in the same directory, fsync, rename. */
bool write_file_atomic(const char *path, const char *data, size_t len);
bool write_file_atomic_str(const char *path, const char *data);
/* Same atomic temp-file+rename, without fsync; for regenerable cache/status
 * files where a stall on the main loop would hurt more than a lost update. */
bool write_file_atomic_nosync(const char *path, const char *data, size_t len);
bool write_file_atomic_nosync_str(const char *path, const char *data);
struct _cairo_surface;
/* Atomically write a PNG via a mkstemp temp file + rename in the target's
 * directory (does not follow symlinks at the destination). */
bool write_png_atomic(const char *path, struct _cairo_surface *surface);

char *trim_inplace(char *s);
bool parse_bool(const char *s, bool fallback);
double parse_double(const char *s, double fallback, double min, double max);
int parse_int(const char *s, int fallback, int min, int max);

/* JSON string escaping into sb (adds quotes). */
void strbuf_append_json_string(struct strbuf *sb, const char *s);

/* Replace tabs/newlines/control chars with spaces into dst (size cap). */
void sanitize_line_field(char *dst, size_t cap, const char *src);

bool set_cloexec(int fd);
bool set_nonblock(int fd);

#endif
