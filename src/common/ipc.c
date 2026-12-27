#include "ipc.h"
#include "util.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

char *ipc_socket_path(void) {
	char *dir = polaris_runtime_dir();
	char *p = path_join(dir, "ipc.sock");
	free(dir);
	return p;
}

int ipc_connect(void) {
	char *path = ipc_socket_path();
	struct sockaddr_un addr;
	memset(&addr, 0, sizeof(addr));
	addr.sun_family = AF_UNIX;
	if (strlen(path) >= sizeof(addr.sun_path)) {
		free(path);
		return -1;
	}
	strcpy(addr.sun_path, path);
	free(path);
	int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
	if (fd < 0)
		return -1;
	if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

bool ipc_write_all(int fd, const char *data, size_t len) {
	size_t off = 0;
	while (off < len) {
		ssize_t n = send(fd, data + off, len - off, MSG_NOSIGNAL);
		if (n < 0) {
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				/* Small writes to a socket should not block long; use poll. */
				fd_set wfds;
				FD_ZERO(&wfds);
				FD_SET(fd, &wfds);
				if (select(fd + 1, NULL, &wfds, NULL, NULL) < 0 && errno != EINTR)
					return false;
				continue;
			}
			return false;
		}
		off += (size_t)n;
	}
	return true;
}

bool ipc_send_line(int fd, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	char *body = xvasprintf(fmt, ap);
	va_end(ap);
	if (!body)
		return false;
	size_t n = strlen(body);
	if (n > IPC_MAX_LINE) {
		free(body);
		return false;
	}
	char *buf = xmalloc(n + 2);
	memcpy(buf, body, n);
	buf[n] = '\n';
	bool ok = ipc_write_all(fd, buf, n + 1);
	free(buf);
	free(body);
	return ok;
}

void ipc_reader_init(struct ipc_reader *r, int fd) {
	r->fd = fd;
	r->start = r->end = 0;
	r->eof = false;
}

int ipc_reader_line(struct ipc_reader *r, char *out, size_t cap) {
	if (!out || cap == 0)
		return -1;
	size_t outlen = 0;
	bool overflow = false;
	for (;;) {
		if (r->start == r->end) {
			if (r->eof) {
				if (outlen == 0 && !overflow)
					return -1;
				out[outlen] = 0;
				return overflow ? -2 : (int)outlen;
			}
			ssize_t n = read(r->fd, r->buf, sizeof(r->buf));
			if (n < 0) {
				if (errno == EINTR)
					continue;
				if (errno == EAGAIN || errno == EWOULDBLOCK) {
					out[outlen] = 0;
					return overflow ? -2 : (int)outlen;
				}
				r->eof = true;
				if (outlen == 0 && !overflow)
					return -1;
				out[outlen] = 0;
				return overflow ? -2 : (int)outlen;
			}
			if (n == 0) {
				r->eof = true;
				if (outlen == 0 && !overflow)
					return -1;
				out[outlen] = 0;
				return overflow ? -2 : (int)outlen;
			}
			r->start = 0;
			r->end = (size_t)n;
		}
		char c = r->buf[r->start++];
		if (c == '\n') {
			if (outlen > 0 && out[outlen - 1] == '\r')
				outlen--;
			out[outlen] = 0;
			return overflow ? -2 : (int)outlen;
		}
		if (!overflow) {
			if (outlen + 1 < cap)
				out[outlen++] = c;
			else
				overflow = true;
		}
	}
}

int ipc_split(char *line, char **argv, int max) {
	int argc = 0;
	char *p = line;
	while (*p && argc < max) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		argv[argc++] = p;
		while (*p && *p != ' ' && *p != '\t')
			p++;
		if (*p)
			*p++ = 0;
	}
	return argc;
}

const char *ipc_tail(const char *line, int skip_tokens) {
	if (!line)
		return "";
	const char *p = line;
	for (int i = 0; i < skip_tokens; i++) {
		while (*p == ' ' || *p == '\t')
			p++;
		while (*p && *p != ' ' && *p != '\t')
			p++;
	}
	while (*p == ' ' || *p == '\t')
		p++;
	return p;
}
