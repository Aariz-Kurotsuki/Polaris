#include "log.h"

#include <stdarg.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static enum plog_level g_level = PLOG_INFO;
static const char *g_prog = "polaris";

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

void plog_write(enum plog_level level, const char *file, int line,
		const char *fmt, ...) {
	if (level > g_level)
		return;
	static const char *names[] = { "E", "W", "I", "D" };
	const char *base = strrchr(file, '/');
	base = base ? base + 1 : file;
	va_list ap;
	fprintf(stderr, "[%s] %s:%d: ", g_prog, base, line);
	(void)names[level <= PLOG_DEBUG ? level : PLOG_DEBUG];
	va_start(ap, fmt);
	vfprintf(stderr, fmt, ap);
	va_end(ap);
	fputc('\n', stderr);
}
