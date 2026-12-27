#include "test.h"
#include "ipc.h"

#include <stdlib.h>
#include <sys/socket.h>
#include <unistd.h>

int main(void) {
	int sv[2];
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
	CHECK(ipc_send_line(sv[0], "ok %d %s", 7, "hello"));
	CHECK(ipc_send_line(sv[0], "second line"));
	struct ipc_reader r;
	ipc_reader_init(&r, sv[1]);
	char buf[128];
	int n = ipc_reader_line(&r, buf, sizeof(buf));
	CHECK(n == 10);
	CHECK_STR(buf, "ok 7 hello");
	n = ipc_reader_line(&r, buf, sizeof(buf));
	CHECK(n == 11);
	CHECK_STR(buf, "second line");
	close(sv[0]);

	n = ipc_reader_line(&r, buf, sizeof(buf));
	CHECK(n == -1);

	/* Oversized line is reported as -2 and does not break the next line. */
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
	char *big = malloc(4096);
	CHECK(big != NULL);
	if (big) {
		memset(big, 'a', 4095);
		big[4095] = 0;
		ipc_write_all(sv[0], big, 300);
		ipc_write_all(sv[0], "\nshort\n", 7);
		ipc_reader_init(&r, sv[1]);
		n = ipc_reader_line(&r, buf, 64);
		CHECK(n == -2);
		n = ipc_reader_line(&r, buf, sizeof(buf));
		CHECK(n == 5);
		CHECK_STR(buf, "short");
		free(big);
	}
	close(sv[0]);
	close(sv[1]);

	/* CRLF is trimmed. */
	CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);
	ipc_write_all(sv[0], "hello\r\n", 7);
	ipc_reader_init(&r, sv[1]);
	n = ipc_reader_line(&r, buf, sizeof(buf));
	CHECK(n == 5);
	CHECK_STR(buf, "hello");
	close(sv[0]);
	close(sv[1]);

	char line[] = "  focus   12  extra ";
	char *argv[8];
	int argc = ipc_split(line, argv, 8);
	CHECK(argc == 3);
	CHECK_STR(argv[0], "focus");
	CHECK_STR(argv[1], "12");
	CHECK_STR(argv[2], "extra");
	CHECK_STR(ipc_tail("focus   foot --flag arg", 1), "foot --flag arg");
	CHECK_STR(ipc_tail("  one  ", 5), "");

	/* Socket path ends in polaris/ipc.sock and is heap allocated. */
	char *p = ipc_socket_path();
	CHECK(p != NULL && strlen(p) > 10);
	if (p) {
		CHECK(strstr(p, "ipc.sock") != NULL);
		free(p);
	}
	TEST_MAIN_END();
}
