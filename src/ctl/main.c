#include "ipc.h"
#include "util.h"
#include "log.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void usage(FILE *f) {
	fprintf(f,
		"Usage: polaris-ctl [--json] <command> [args...]\n"
		"  --json        request JSON output (status) and print only the JSON line\n"
		"  --version     print version\n"
		"Commands: version, status, windows, focus, close, spawn, spawn-desktop, snap,\n"
		"  maximize, fullscreen, minimize, restore, float, tile, move, resize,\n"
		"  workspace, movetoworkspace, tiling, switch, launcher, reload, quit,\n"
		"  screenshot, set-config, subscribe\n");
}

int main(int argc, char **argv) {
	plog_set_prog("polaris-ctl");
	plog_set_level_from_env();
	bool json = false;
	int argi = 1;
	for (; argi < argc; argi++) {
		if (strcmp(argv[argi], "--json") == 0 || strcmp(argv[argi], "-j") == 0) {
			json = true;
		} else if (strcmp(argv[argi], "--help") == 0 || strcmp(argv[argi], "-h") == 0) {
			usage(stdout);
			return 0;
		} else if (strcmp(argv[argi], "--version") == 0) {
			printf("polaris-ctl %s\n", POLARIS_VERSION);
			return 0;
		} else if (strcmp(argv[argi], "--") == 0) {
			argi++;
			break;
		} else {
			break;
		}
	}
	if (argi >= argc) {
		usage(stderr);
		return 2;
	}
	struct strbuf sb;
	strbuf_init(&sb);
	for (int i = argi; i < argc; i++) {
		if (i > argi)
			strbuf_append_ch(&sb, ' ');
		strbuf_append(&sb, argv[i]);
	}
	if (json) {
		/* Insert --json after the command word for status. */
		if (strcmp(argv[argi], "status") == 0) {
			struct strbuf j;
			strbuf_init(&j);
			strbuf_append(&j, "status --json");
			for (int i = argi + 1; i < argc; i++) {
				strbuf_append(&j, argv[i]);
			}
			strbuf_free(&sb);
			sb = j;
		}
	}
	if (strchr(sb.data ? sb.data : "", '\n') || strchr(sb.data ? sb.data : "", '\r')) {
		fprintf(stderr, "polaris-ctl: command must be a single line\n");
		strbuf_free(&sb);
		return 2;
	}
	int fd = ipc_connect();
	if (fd < 0) {
		fprintf(stderr, "polaris-ctl: cannot connect to Polaris (%s)\n", strerror(errno));
		strbuf_free(&sb);
		return 1;
	}
	if (!ipc_send_line(fd, "%s", sb.data ? sb.data : "")) {
		fprintf(stderr, "polaris-ctl: send failed\n");
		close(fd);
		strbuf_free(&sb);
		return 1;
	}
	strbuf_free(&sb);

	struct ipc_reader r;
	ipc_reader_init(&r, fd);
	bool subscribe = strcmp(argv[argi], "subscribe") == 0;
	bool ok = false, got_err = false;
	char line[IPC_MAX_LINE + 2];
	for (;;) {
		int n = ipc_reader_line(&r, line, sizeof(line));
		if (n == -1)
			break;
		if (n == -2) {
			fprintf(stderr, "polaris-ctl: protocol error (line too long)\n");
			got_err = true;
			break;
		}
		if (n < 0)
			break;
		if (n == 0)
			continue;
		if (strcmp(line, "ok") == 0) {
			ok = true;
			if (!subscribe)
				break;
			continue;
		}
		if (strncmp(line, "err", 3) == 0 && (line[3] == ' ' || line[3] == 0)) {
			fprintf(stderr, "polaris-ctl: %s\n", line + (line[3] ? 4 : 3));
			got_err = true;
			if (!subscribe)
				break;
			continue;
		}
		if (json && line[0] == '{') {
			printf("%s\n", line);
		} else {
			printf("%s\n", line);
		}
		fflush(stdout);
	}
	close(fd);
	if (got_err || !ok)
		return 1;
	return 0;
}
