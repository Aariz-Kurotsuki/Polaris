#ifndef POLARIS_STALL_H
#define POLARIS_STALL_H

#include <stdint.h>

/* Low-cost main-loop stall detector. Records a monotonic timestamp; when the
 * elapsed time exceeds STALL_MS, logs the label with the duration. */
#define POLARIS_STALL_MS 16.0

uint64_t stall_begin_ns(void);
void stall_end_ns(uint64_t start_ns, const char *label);

/* In-progress watchdog: logs a still-running callback after 1 s via a
 * signal-safe write, while completed callbacks keep using STALL_END. */
void stall_watchdog_init(void);
void stall_watchdog_fini(void);
void stall_watchdog_arm(const char *label, uint64_t start_ns);
void stall_watchdog_disarm(void);

#define STALL_BEGIN() stall_begin_ns()
#define STALL_END(t, label) stall_end_ns((t), (label))

#endif
