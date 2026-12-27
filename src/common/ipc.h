#ifndef POLARIS_IPC_H
#define POLARIS_IPC_H

#include <stdbool.h>
#include <stddef.h>

#define IPC_MAX_LINE 65536
#define IPC_MAX_ARGS 32

/* $XDG_RUNTIME_DIR/polaris/ipc.sock (or /tmp/polaris-<uid>/ipc.sock fallback). */
char *ipc_socket_path(void);

/* Connect to a running compositor. Returns fd or -1. */
int ipc_connect(void);
bool ipc_write_all(int fd, const char *data, size_t len);
bool ipc_send_line(int fd, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

struct ipc_reader {
	int fd;
	char buf[8192];
	size_t start;
	size_t end;
	bool eof;
};

void ipc_reader_init(struct ipc_reader *r, int fd);
/* Reads one line (without newline). Returns length >= 0, -1 on EOF, -2 if the line
 * exceeded cap (the rest of that line is discarded). */
int ipc_reader_line(struct ipc_reader *r, char *out, size_t cap);

/* Splits line in place on spaces/tabs. Returns argument count. */
int ipc_split(char *line, char **argv, int max);
/* Returns pointer to the remainder of line after n already-split tokens (read only
 * after ipc_split is unsafe); instead call ipc_remainder on the original copy. */
const char *ipc_tail(const char *line, int skip_tokens);

#endif
