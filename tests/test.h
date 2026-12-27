#ifndef POLARIS_TEST_H
#define POLARIS_TEST_H

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_failures = 0;

#define CHECK(cond) do { \
	if (!(cond)) { \
		fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
		g_failures++; \
	} \
} while (0)

#define CHECK_STR(a, b) do { \
	const char *_a = (a), *_b = (b); \
	if (!_a || !_b || strcmp(_a, _b) != 0) { \
		fprintf(stderr, "FAIL %s:%d: \"%s\" != \"%s\"\n", __FILE__, __LINE__, \
			_a ? _a : "(null)", _b ? _b : "(null)"); \
		g_failures++; \
	} \
} while (0)

#define TEST_MAIN_END() do { \
	if (g_failures) { \
		fprintf(stderr, "%d check(s) failed\n", g_failures); \
		return 1; \
	} \
	printf("ok\n"); \
	return 0; \
} while (0)

#endif
