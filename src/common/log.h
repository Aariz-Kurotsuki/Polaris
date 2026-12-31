#ifndef POLARIS_LOG_H
#define POLARIS_LOG_H

enum plog_level {
	PLOG_ERROR = 0,
	PLOG_WARN = 1,
	PLOG_INFO = 2,
	PLOG_DEBUG = 3,
};

void plog_set_prog(const char *name);
void plog_set_level(enum plog_level level);
void plog_set_level_from_env(void);
/* Redirect stderr (and inherited child stderr) to a persistent log file. */
void plog_open_file(const char *name);
void plog_write(enum plog_level level, const char *file, int line,
	const char *fmt, ...) __attribute__((format(printf, 4, 5)));

#define LOG_ERR(...) plog_write(PLOG_ERROR, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_WARN(...) plog_write(PLOG_WARN, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_INFO(...) plog_write(PLOG_INFO, __FILE__, __LINE__, __VA_ARGS__)
#define LOG_DEBUG(...) plog_write(PLOG_DEBUG, __FILE__, __LINE__, __VA_ARGS__)

#endif
