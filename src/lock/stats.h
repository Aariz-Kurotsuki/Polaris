#ifndef POLARIS_LOCK_STATS_H
#define POLARIS_LOCK_STATS_H

#include <stdbool.h>

#define LOCK_STATS_HIST 48

/* Lightweight system monitor data read directly from /proc and /sys. No
 * helper process or service is involved. */
struct lock_stats {
	double cpu;          /* percent 0..100 */
	double mem;          /* percent 0..100 */
	double disk;         /* percent 0..100, root filesystem */
	double cpu_hist[LOCK_STATS_HIST];
	int hist_len;
	unsigned long long uptime;
	bool has_battery;
	int battery_pct;
	bool charging;
	bool ac;
	char rx_rate[24];    /* formatted receive rate */
	char tx_rate[24];    /* formatted transmit rate */
	bool net_available;
	int notification_count;   /* unread notifications from cached state */
	bool notification_valid;  /* state file read and parsed */
	double prev_notif_time;
	bool want_notifications; /* true while a notifications card is visible */
	/* private deltas */
	unsigned long long prev_cpu_total, prev_cpu_idle;
	unsigned long long prev_rx, prev_tx;
	double prev_time;
	unsigned long long prev_uptime;
	bool have_cpu;
	bool have_net;
};

void lock_stats_init(struct lock_stats *st);
/* Samples again. first=false only: call after lock_stats_init on each timer. */
void lock_stats_sample(struct lock_stats *st);
/* Tells the sampler whether any visible card needs the notification count;
 * when false the cached state file is not read at all. */
void lock_stats_want_notifications(struct lock_stats *st, bool want);
/* True only when actually running on a low, discharging battery. AC power or
 * a charging/full battery never pauses the lock animation. */
bool lock_stats_low_battery(const struct lock_stats *st);

#endif
