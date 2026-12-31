#define _DEFAULT_SOURCE
#include "stats.h"
#include "lockcore.h"
#include "state.h"

#include <dirent.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>
#include <time.h>
#include <unistd.h>

static double mono_seconds(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0.0;
	return (double)ts.tv_sec + (double)ts.tv_nsec / 1e9;
}

static bool read_ull(const char *path, unsigned long long *out) {
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	unsigned long long v = 0;
	bool ok = fscanf(f, "%llu", &v) == 1;
	fclose(f);
	if (ok && out)
		*out = v;
	return ok;
}

static bool read_trim(const char *path, char *out, size_t cap) {
	FILE *f = fopen(path, "r");
	if (!f)
		return false;
	if (!fgets(out, (int)cap, f)) {
		fclose(f);
		return false;
	}
	fclose(f);
	size_t n = strlen(out);
	while (n > 0 && (out[n - 1] == '\n' || out[n - 1] == '\r' || out[n - 1] == ' '))
		out[--n] = 0;
	return true;
}

static void push_hist(struct lock_stats *st, double v) {
	if (v < 0.0)
		v = 0.0;
	if (v > 100.0)
		v = 100.0;
	if (st->hist_len < LOCK_STATS_HIST) {
		st->cpu_hist[st->hist_len++] = v;
		return;
	}
	memmove(st->cpu_hist, st->cpu_hist + 1,
		(size_t)(LOCK_STATS_HIST - 1) * sizeof(st->cpu_hist[0]));
	st->cpu_hist[LOCK_STATS_HIST - 1] = v;
}

static void sample_cpu(struct lock_stats *st) {
	FILE *f = fopen("/proc/stat", "r");
	if (!f)
		return;
	unsigned long long v[8] = {0};
	int n = fscanf(f, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
		&v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
	fclose(f);
	if (n < 4)
		return;
	unsigned long long idle = v[3] + v[4];
	unsigned long long total = idle;
	for (int i = 0; i < 8; i++)
		if (i != 3 && i != 4)
			total += v[i];
	if (st->have_cpu && total > st->prev_cpu_total) {
		unsigned long long dt = total - st->prev_cpu_total;
		unsigned long long di = idle >= st->prev_cpu_idle ? idle - st->prev_cpu_idle : 0;
		double usage = 100.0 * (double)(dt - (di > dt ? dt : di)) / (double)dt;
		st->cpu = usage;
		push_hist(st, usage);
	} else if (!st->have_cpu) {
		/* First snapshot: prime the counters and use the average since
		 * boot so the card never flashes a bogus 100% spike. */
		double usage = 0.0;
		if (total > 0)
			usage = 100.0 * (double)(total - (idle > total ? total : idle)) /
				(double)total;
		st->cpu = usage;
		push_hist(st, usage);
	}
	st->prev_cpu_total = total;
	st->prev_cpu_idle = idle;
	st->have_cpu = true;
}

static void sample_mem(struct lock_stats *st) {
	FILE *f = fopen("/proc/meminfo", "r");
	if (!f)
		return;
	char key[64];
	unsigned long long val = 0;
	char unit[16];
	unsigned long long total = 0, avail = 0;
	while (fscanf(f, "%63s %llu %15s", key, &val, unit) == 3) {
		if (strcmp(key, "MemTotal:") == 0)
			total = val;
		else if (strcmp(key, "MemAvailable:") == 0)
			avail = val;
		if (total && avail)
			break;
	}
	fclose(f);
	if (total > 0) {
		unsigned long long used = total > avail ? total - avail : 0;
		st->mem = 100.0 * (double)used / (double)total;
	}
}

static void sample_disk(struct lock_stats *st) {
	struct statvfs vfs;
	if (statvfs("/", &vfs) != 0 || vfs.f_blocks == 0)
		return;
	unsigned long long total = vfs.f_blocks;
	unsigned long long free_ = vfs.f_bfree;
	unsigned long long avail = vfs.f_bavail;
	unsigned long long used = total > free_ ? total - free_ : 0;
	unsigned long long denom = used + avail;
	if (denom > 0)
		st->disk = 100.0 * (double)used / (double)denom;
}

static void sample_net(struct lock_stats *st, double now) {
	DIR *d = opendir("/sys/class/net");
	if (!d) {
		st->net_available = false;
		return;
	}
	unsigned long long rx = 0, tx = 0;
	bool any = false;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.' || strcmp(de->d_name, "lo") == 0)
			continue;
		char path[512];
		unsigned long long a = 0, b = 0;
		snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/rx_bytes", de->d_name);
		if (!read_ull(path, &a))
			continue;
		snprintf(path, sizeof(path), "/sys/class/net/%s/statistics/tx_bytes", de->d_name);
		if (read_ull(path, &b))
			tx += b;
		rx += a;
		any = true;
	}
	closedir(d);
	st->net_available = any;
	if (!any)
		return;
	if (st->have_net && now > st->prev_time) {
		double dt = now - st->prev_time;
		double drx = rx >= st->prev_rx ? (double)(rx - st->prev_rx) / dt : 0.0;
		double dtx = tx >= st->prev_tx ? (double)(tx - st->prev_tx) / dt : 0.0;
		lock_format_rate(drx, st->rx_rate, sizeof(st->rx_rate));
		lock_format_rate(dtx, st->tx_rate, sizeof(st->tx_rate));
	} else {
		snprintf(st->rx_rate, sizeof(st->rx_rate), "0 B/s");
		snprintf(st->tx_rate, sizeof(st->tx_rate), "0 B/s");
	}
	st->prev_rx = rx;
	st->prev_tx = tx;
	st->prev_time = now;
	st->have_net = true;
}

static void sample_power(struct lock_stats *st) {
	st->has_battery = false;
	st->charging = false;
	st->ac = false;
	const char *root = getenv("POLARIS_SYSFS");
	if (!root || !*root)
		root = "/sys";
	char dirpath[512];
	snprintf(dirpath, sizeof(dirpath), "%s/class/power_supply", root);
	DIR *d = opendir(dirpath);
	if (!d)
		return;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (de->d_name[0] == '.')
			continue;
		char base[512], path[600], type[32] = {0};
		snprintf(base, sizeof(base), "%s/class/power_supply/%s", root, de->d_name);
		snprintf(path, sizeof(path), "%s/type", base);
		if (!read_trim(path, type, sizeof(type)))
			continue;
		if (strcmp(type, "Battery") == 0 && !st->has_battery) {
			unsigned long long cap = 0;
			snprintf(path, sizeof(path), "%s/capacity", base);
			if (!read_ull(path, &cap)) {
				unsigned long long now = 0, full = 0;
				snprintf(path, sizeof(path), "%s/energy_now", base);
				bool en = read_ull(path, &now);
				snprintf(path, sizeof(path), "%s/energy_full", base);
				bool ef = read_ull(path, &full);
				if (!en || !ef) {
					snprintf(path, sizeof(path), "%s/charge_now", base);
					en = read_ull(path, &now);
					snprintf(path, sizeof(path), "%s/charge_full", base);
					ef = read_ull(path, &full);
				}
				if (en && ef && full > 0)
					cap = now * 100 / full;
				else
					continue;
			}
			if (cap > 100)
				cap = 100;
			char status[32] = {0};
			snprintf(path, sizeof(path), "%s/status", base);
			read_trim(path, status, sizeof(status));
			st->has_battery = true;
			st->battery_pct = (int)cap;
			st->charging = strcmp(status, "Charging") == 0 ||
				strcmp(status, "Full") == 0;
		} else if (strcmp(type, "Mains") == 0 || strcmp(type, "USB") == 0 ||
				strcmp(type, "USB_C") == 0) {
			unsigned long long online = 0;
			snprintf(path, sizeof(path), "%s/online", base);
			if (read_ull(path, &online) && online)
				st->ac = true;
		}
	}
	closedir(d);
}

static void sample_uptime(struct lock_stats *st);

/* Counts entries in the top-level "notifications" array of the cached
 * compositor state. Reads at most once every two seconds. */
static void sample_notifications(struct lock_stats *st, double now) {
	if (!st->want_notifications)
		return;
	if (st->prev_notif_time > 0.0 && now - st->prev_notif_time < 2.0)
		return;
	st->prev_notif_time = now;
	st->notification_count = 0;
	st->notification_valid = false;
	size_t len = 0;
	char *json = polaris_state_read(&len);
	if (!json)
		return;
	const char *p = strstr(json, "\"notifications\":");
	if (p && (p = strchr(p, '[')) != NULL) {
		p++;
		int depth = 0, count = 0;
		bool instr = false;
		for (; *p; p++) {
			char ch = *p;
			if (instr) {
				if (ch == '\\' && p[1])
					p++;
				else if (ch == '"')
					instr = false;
				continue;
			}
			if (ch == '"') {
				instr = true;
			} else if (ch == '[' || ch == '{') {
				if (depth == 0 && ch == '{')
					count++;
				depth++;
			} else if (ch == ']' || ch == '}') {
				if (depth == 0)
					break;
				depth--;
			}
		}
		st->notification_count = count > 9999 ? 9999 : count;
		st->notification_valid = true;
	}
	free(json);
}

void lock_stats_want_notifications(struct lock_stats *st, bool want) {
	if (st)
		st->want_notifications = want;
}

bool lock_stats_low_battery(const struct lock_stats *st) {
	return st && st->has_battery && !st->charging && !st->ac &&
		st->battery_pct <= 15;
}

void lock_stats_sample(struct lock_stats *st) {
	if (!st)
		return;
	double now = mono_seconds();
	sample_cpu(st);
	sample_mem(st);
	sample_disk(st);
	sample_net(st, now);
	sample_power(st);
	sample_uptime(st);
	sample_notifications(st, now);
}

static void sample_uptime(struct lock_stats *st) {
	struct timespec ts;
	if (clock_gettime(CLOCK_BOOTTIME, &ts) == 0)
		st->uptime = (unsigned long long)ts.tv_sec;
	/* On failure keep the last known value rather than guessing a delta. */
}

void lock_stats_init(struct lock_stats *st) {
	if (!st)
		return;
	memset(st, 0, sizeof(*st));
	snprintf(st->rx_rate, sizeof(st->rx_rate), "0 B/s");
	snprintf(st->tx_rate, sizeof(st->tx_rate), "0 B/s");
	/* Prime CPU and network counters without computing a delta over the
	 * near-zero interval between two back-to-back calls. The first real
	 * CPU and network rates arrive one STATS_INTERVAL later. */
	sample_cpu(st);
	sample_mem(st);
	sample_disk(st);
	sample_net(st, mono_seconds());
	sample_power(st);
	sample_uptime(st);
}
