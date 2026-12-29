#include "stall.h"
#include "log.h"

#include <time.h>

uint64_t stall_begin_ns(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

void stall_end_ns(uint64_t start_ns, const char *label) {
	if (start_ns == 0)
		return;
	uint64_t end_ns = stall_begin_ns();
	if (end_ns <= start_ns)
		return;
	double ms = (double)(end_ns - start_ns) / 1e6;
	if (ms > POLARIS_STALL_MS)
		LOG_WARN("stall: %s took %.1f ms", label ? label : "?", ms);
}
