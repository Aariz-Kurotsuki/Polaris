#ifndef POLARIS_CLOCKCORE_H
#define POLARIS_CLOCKCORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Pure clock/alarm/timer/stopwatch helpers shared by polaris-clock and the unit
 * tests. No I/O, no timers, no globals. */

#define PCLOCK_MAX_ALARMS 8
#define PCLOCK_MAX_LAPS 64
#define PCLOCK_TIMER_MIN_S 5
#define PCLOCK_TIMER_MAX_S (24 * 3600)
#define PCLOCK_TIMER_DEFAULT_S 300

struct pclock_alarm {
	int h, m, s;
	bool on;
};

struct pclock_alarms {
	struct pclock_alarm a[PCLOCK_MAX_ALARMS];
	int count;
};

/* "HH:MM" or "HH:MM:SS" (strict digits, no spaces). */
bool pclock_parse_hms(const char *s, int *h, int *m, int *sec);
void pclock_fmt_hms(int h, int m, int s, char *out, size_t cap);

int pclock_alarm_secs(const struct pclock_alarm *a);
void pclock_alarm_set_secs(struct pclock_alarm *a, int total_secs); /* wraps mod 86400 */
void pclock_alarm_adjust(struct pclock_alarm *a, int delta_secs);

/* One alarm at 05:00:00, switched OFF (alarms are off by default). */
void pclock_alarms_default(struct pclock_alarms *al);
/* Appends an alarm; returns its index or -1 when the list is full/invalid. */
int pclock_alarms_add(struct pclock_alarms *al, int h, int m, int s, bool on);
bool pclock_alarms_remove(struct pclock_alarms *al, int idx);
bool pclock_alarms_any_on(const struct pclock_alarms *al);
/* Next enabled alarm strictly after "now": delta is 0..86399 seconds and *delta_out
 * (optional) receives it. An alarm at the current second yields 0. Returns the alarm
 * index, or -1 when no alarm is enabled. */
int pclock_alarms_next(const struct pclock_alarms *al, int now_secs, int *delta_out);

/* Versioned text state for "$XDG_STATE_HOME/polaris/clock.state":
 *   version=1
 *   tab=0
 *   timer=300
 *   alarms=1
 *   alarm=05:00:00:off
 * serialize() returns false when out is too small. parse() returns false (leaving the
 * outputs untouched) for corrupt or unsupported text; valid files with zero alarms or
 * unknown keys are accepted. */
bool pclock_state_serialize(const struct pclock_alarms *al, int tab, int timer_secs,
	char *out, size_t cap);
bool pclock_state_parse(const char *text, struct pclock_alarms *al, int *tab,
	int *timer_secs);

/* Countdown display: remaining ms rounded up to whole seconds ("MM:SS" or "H:MM:SS"). */
void pclock_fmt_timer(int64_t ms, char *out, size_t cap);
/* Stopwatch display: centiseconds ("MM:SS.cc" or "H:MM:SS.cc"), negative clamped. */
void pclock_fmt_stopwatch(int64_t ms, char *out, size_t cap);

#endif
