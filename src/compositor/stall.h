#ifndef POLARIS_STALL_H
#define POLARIS_STALL_H

#include <stdint.h>

/* Low-cost main-loop stall detector. Records a monotonic timestamp; when the
 * elapsed time exceeds STALL_MS, logs the label with the duration. */
#define POLARIS_STALL_MS 16.0

uint64_t stall_begin_ns(void);
void stall_end_ns(uint64_t start_ns, const char *label);

#define STALL_BEGIN() stall_begin_ns()
#define STALL_END(t, label) stall_end_ns((t), (label))

#endif
