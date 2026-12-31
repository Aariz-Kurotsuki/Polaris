#include "stall.h"
#include "log.h"

#include <signal.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* In-progress watchdog: one-shot timer armed only while the main loop is
 * dispatching events. If a callback has not returned when the timer fires, the
 * signal handler writes a single line straight to stderr (async-signal-safe,
 * no stdio/locks) so a hung callback is named while it is still hung, not only
 * after it eventually returns. An idle compositor never arms the timer. */
#define STALL_WATCHDOG_MS 1000

static timer_t g_watch_timer;
static bool g_watch_timer_ready;
static volatile sig_atomic_t g_watch_armed;
static volatile sig_atomic_t g_watch_reported;
static volatile uint64_t g_watch_start;
static const char *volatile g_watch_label;

static uint64_t mono_ns(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static void append_raw(char *buf, size_t cap, size_t *len, const char *s) {
	if (!s)
		return;
	while (*s && *len + 1 < cap)
		buf[(*len)++] = *s++;
}

static void stall_watch_signal(int sig) {
	(void)sig;
	if (!g_watch_armed || g_watch_reported)
		return;
	const char *label = g_watch_label;
	uint64_t start = g_watch_start;
	uint64_t now = mono_ns();
	if (!label || !start || now <= start)
		return;
	uint64_t ms = (now - start) / 1000000ull;
	g_watch_reported = 1;
	char buf[192];
	size_t n = 0;
	append_raw(buf, sizeof(buf), &n, "stall: still running: ");
	size_t label_len = 0;
	while (label[label_len] && label_len < 64 && n + 1 < sizeof(buf))
		buf[n++] = label[label_len++];
	append_raw(buf, sizeof(buf), &n, " (");
	char digits[24];
	size_t nd = 0;
	uint64_t v = ms;
	do {
		digits[nd++] = (char)('0' + (v % 10));
		v /= 10;
	} while (v && nd < sizeof(digits));
	while (nd > 0 && n + 1 < sizeof(buf))
		buf[n++] = digits[--nd];
	append_raw(buf, sizeof(buf), &n, " ms), still running\n");
	ssize_t ignored = write(STDERR_FILENO, buf, n);
	(void)ignored;
}

uint64_t stall_begin_ns(void) {
	return mono_ns();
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

void stall_watchdog_init(void) {
	if (g_watch_timer_ready)
		return;
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = stall_watch_signal;
	sigemptyset(&sa.sa_mask);
	sa.sa_flags = SA_RESTART;
	if (sigaction(SIGALRM, &sa, NULL) != 0)
		return;
	struct sigevent sev;
	memset(&sev, 0, sizeof(sev));
	sev.sigev_notify = SIGEV_SIGNAL;
	sev.sigev_signo = SIGALRM;
	if (timer_create(CLOCK_MONOTONIC, &sev, &g_watch_timer) != 0)
		return;
	g_watch_timer_ready = true;
}

void stall_watchdog_fini(void) {
	stall_watchdog_disarm();
	if (g_watch_timer_ready) {
		timer_delete(g_watch_timer);
		g_watch_timer_ready = false;
	}
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = SIG_DFL;
	sigemptyset(&sa.sa_mask);
	(void)sigaction(SIGALRM, &sa, NULL);
}

void stall_watchdog_arm(const char *label, uint64_t start_ns) {
	if (!g_watch_timer_ready)
		return;
	g_watch_label = label;
	g_watch_start = start_ns;
	g_watch_reported = 0;
	g_watch_armed = 1;
	struct itimerspec its;
	memset(&its, 0, sizeof(its));
	its.it_value.tv_sec = STALL_WATCHDOG_MS / 1000;
	its.it_value.tv_nsec = (long)(STALL_WATCHDOG_MS % 1000) * 1000000L;
	(void)timer_settime(g_watch_timer, 0, &its, NULL);
}

void stall_watchdog_disarm(void) {
	g_watch_armed = 0;
	g_watch_label = NULL;
	if (!g_watch_timer_ready)
		return;
	struct itimerspec its;
	memset(&its, 0, sizeof(its));
	(void)timer_settime(g_watch_timer, 0, &its, NULL);
}
