#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define LOG_FILE_MAX (1024 * 1024)

static enum plog_level g_level = PLOG_INFO;
static const char *g_prog = "polaris";
static bool g_file_open = false;
static char g_log_path[1024];
static time_t g_rotate_checked;

void plog_set_prog(const char *name) {
	if (name && *name) {
		const char *slash = strrchr(name, '/');
		g_prog = slash ? slash + 1 : name;
	}
}

void plog_set_level(enum plog_level level) {
	g_level = level;
}

void plog_set_level_from_env(void) {
	const char *v = getenv("POLARIS_LOG");
	if (!v || !*v)
		return;
	if (strcmp(v, "error") == 0)
		g_level = PLOG_ERROR;
	else if (strcmp(v, "warn") == 0)
		g_level = PLOG_WARN;
	else if (strcmp(v, "info") == 0)
		g_level = PLOG_INFO;
	else if (strcmp(v, "debug") == 0)
		g_level = PLOG_DEBUG;
}

/* mkdir -p for a single private directory tree, best effort. */
static bool ensure_dir(const char *path) {
	if (!path || !*path)
		return false;
	char buf[1024];
	size_t len = strlen(path);
	if (len >= sizeof(buf))
		return false;
	memcpy(buf, path, len + 1);
	for (char *p = buf + 1; *p; p++) {
		if (*p != '/')
			continue;
		*p = 0;
		if (mkdir(buf, 0700) != 0 && errno != EEXIST)
			return false;
		*p = '/';
	}
	if (mkdir(buf, 0700) != 0 && errno != EEXIST)
		return false;
	struct stat st;
	return stat(buf, &st) == 0 && S_ISDIR(st.st_mode);
}

/* Send our diagnostics to a persistent file so failures that happen when no
 * terminal or journal is attached (greeter session, locker child, crash at
 * shutdown) are still recorded. Children inherit stderr and append to the same
 * file. POLARIS_LOG_FILE overrides the path; "0" or "none" disables the file.
 * Failures fall back silently to stderr. */
void plog_open_file(const char *name) {
	if (g_file_open)
		return;
	g_file_open = true;
	const char *env = getenv("POLARIS_LOG_FILE");
	if (env && (strcmp(env, "0") == 0 || strcmp(env, "none") == 0))
		return;
	char path[1024];
	if (env && *env) {
		snprintf(path, sizeof(path), "%s", env);
	} else {
		const char *base = getenv("XDG_STATE_HOME");
		char dir[768];
		if (base && *base) {
			snprintf(dir, sizeof(dir), "%s/polaris", base);
		} else {
			const char *home = getenv("HOME");
			if (!home || !*home)
				return;
			snprintf(dir, sizeof(dir), "%s/.local/state/polaris", home);
		}
		if (!ensure_dir(dir))
			return;
		snprintf(path, sizeof(path), "%s/%s.log", dir,
			name && *name ? name : "polaris");
	}
	char *slash = strrchr(path, '/');
	if (slash && slash != path) {
		*slash = 0;
		bool ok = ensure_dir(path);
		*slash = '/';
		if (!ok)
			return;
	}
	snprintf(g_log_path, sizeof(g_log_path), "%s", path);
	struct stat st;
	if (stat(path, &st) == 0 && st.st_size > LOG_FILE_MAX) {
		char old[1040];
		snprintf(old, sizeof(old), "%s.1", path);
		unlink(old);
		(void)rename(path, old);
	}
	int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	if (fd != STDERR_FILENO) {
		if (dup2(fd, STDERR_FILENO) < 0) {
			close(fd);
			return;
		}
		close(fd);
	}
	g_rotate_checked = time(NULL);
}

/* Rotate a long-running session's persistent log without restarting: checked
 * at most once every few seconds, only while something is actually logged, so
 * an idle compositor does no extra work. Children keep their inherited fd to
 * the old inode; the compositor continues in a fresh file. */
static void log_rotate_if_due(time_t now) {
	if (!g_log_path[0])
		return;
	if (g_rotate_checked != 0 && now - g_rotate_checked < 5)
		return;
	g_rotate_checked = now;
	struct stat st;
	if (stat(g_log_path, &st) != 0 || st.st_size <= LOG_FILE_MAX)
		return;
	char old[1040];
	snprintf(old, sizeof(old), "%s.1", g_log_path);
	unlink(old);
	if (rename(g_log_path, old) != 0)
		return;
	int fd = open(g_log_path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
	if (fd < 0)
		return;
	if (fd != STDERR_FILENO) {
		if (dup2(fd, STDERR_FILENO) < 0) {
			close(fd);
			return;
		}
		close(fd);
	}
}

void plog_write(enum plog_level level, const char *file, int line,
		const char *fmt, ...) {
	if (level > g_level)
		return;
	const char *base = strrchr(file, '/');
	base = base ? base + 1 : file;
	struct timespec ts;
	struct tm tm;
	char stamp[40] = "--:--:--";
	bool have_ts = clock_gettime(CLOCK_REALTIME, &ts) == 0;
	if (have_ts)
		log_rotate_if_due(ts.tv_sec);
	if (have_ts && localtime_r(&ts.tv_sec, &tm)) {
		char date[24];
		if (strftime(date, sizeof(date), "%m-%d %H:%M:%S", &tm) > 0)
			snprintf(stamp, sizeof(stamp), "%s.%03d", date,
				(int)(ts.tv_nsec / 1000000));
	}
	va_list ap;
	fprintf(stderr, "[%s] %s:%d: ", stamp, g_prog, line);
	(void)base;
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
