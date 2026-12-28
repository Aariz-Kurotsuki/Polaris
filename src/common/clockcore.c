#include "clockcore.h"

#include <stdio.h>
#include <string.h>

static bool parse_uint_part(const char **pp, int *out) {
	const char *p = *pp;
	if (*p < '0' || *p > '9')
		return false;
	int v = 0, n = 0;
	while (*p >= '0' && *p <= '9') {
		if (n >= 2)
			return false;
		v = v * 10 + (*p - '0');
		p++;
		n++;
	}
	*out = v;
	*pp = p;
	return true;
}

bool pclock_parse_hms(const char *s, int *h, int *m, int *sec) {
	if (!s || !*s)
		return false;
	const char *p = s;
	int hh = 0, mm = 0, ss = 0;
	if (!parse_uint_part(&p, &hh) || *p != ':')
		return false;
	p++;
	if (!parse_uint_part(&p, &mm))
		return false;
	if (*p == ':') {
		p++;
		if (!parse_uint_part(&p, &ss))
			return false;
	}
	if (*p != 0)
		return false;
	if (hh > 23 || mm > 59 || ss > 59)
		return false;
	if (h)
		*h = hh;
	if (m)
		*m = mm;
	if (sec)
		*sec = ss;
	return true;
}

void pclock_fmt_hms(int h, int m, int s, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	snprintf(out, cap, "%02d:%02d:%02d", h, m, s);
}

int pclock_alarm_secs(const struct pclock_alarm *a) {
	if (!a)
		return 0;
	return a->h * 3600 + a->m * 60 + a->s;
}

void pclock_alarm_set_secs(struct pclock_alarm *a, int total_secs) {
	if (!a)
		return;
	int t = total_secs % 86400;
	if (t < 0)
		t += 86400;
	a->h = t / 3600;
	a->m = (t % 3600) / 60;
	a->s = t % 60;
}

void pclock_alarm_adjust(struct pclock_alarm *a, int delta_secs) {
	if (!a)
		return;
	pclock_alarm_set_secs(a, pclock_alarm_secs(a) + delta_secs);
}

void pclock_alarms_default(struct pclock_alarms *al) {
	if (!al)
		return;
	memset(al, 0, sizeof(*al));
	al->count = 1;
	al->a[0].h = 5;
	al->a[0].m = 0;
	al->a[0].s = 0;
	al->a[0].on = false; /* alarms are off by default */
}

int pclock_alarms_add(struct pclock_alarms *al, int h, int m, int s, bool on) {
	if (!al || al->count >= PCLOCK_MAX_ALARMS)
		return -1;
	if (h < 0 || h > 23 || m < 0 || m > 59 || s < 0 || s > 59)
		return -1;
	struct pclock_alarm *a = &al->a[al->count];
	a->h = h;
	a->m = m;
	a->s = s;
	a->on = on;
	return al->count++;
}

bool pclock_alarms_remove(struct pclock_alarms *al, int idx) {
	if (!al || idx < 0 || idx >= al->count)
		return false;
	for (int i = idx; i + 1 < al->count; i++)
		al->a[i] = al->a[i + 1];
	al->count--;
	return true;
}

bool pclock_alarms_any_on(const struct pclock_alarms *al) {
	if (!al)
		return false;
	for (int i = 0; i < al->count; i++)
		if (al->a[i].on)
			return true;
	return false;
}

int pclock_alarms_next(const struct pclock_alarms *al, int now_secs, int *delta_out) {
	if (!al)
		return -1;
	int now = now_secs % 86400;
	if (now < 0)
		now += 86400;
	int best = -1, best_delta = 86401;
	for (int i = 0; i < al->count; i++) {
		if (!al->a[i].on)
			continue;
		int delta = (pclock_alarm_secs(&al->a[i]) - now + 86400) % 86400;
		if (delta < best_delta) {
			best_delta = delta;
			best = i;
		}
	}
	if (best >= 0 && delta_out)
		*delta_out = best_delta;
	return best;
}

static bool starts_with(const char *s, size_t len, const char *prefix) {
	size_t pl = strlen(prefix);
	return len >= pl && memcmp(s, prefix, pl) == 0;
}

static bool slice_streq(const char *s, size_t len, const char *lit) {
	return len == strlen(lit) && memcmp(s, lit, len) == 0;
}

static bool slice_int(const char *s, size_t len, int *out) {
	if (len == 0 || len > 9)
		return false;
	int v = 0;
	for (size_t i = 0; i < len; i++) {
		if (s[i] < '0' || s[i] > '9')
			return false;
		v = v * 10 + (s[i] - '0');
	}
	*out = v;
	return true;
}

bool pclock_state_serialize(const struct pclock_alarms *al, int tab, int timer_secs,
		char *out, size_t cap) {
	if (!al || !out || cap == 0)
		return false;
	int n_al = al->count;
	if (n_al < 0)
		n_al = 0;
	if (n_al > PCLOCK_MAX_ALARMS)
		n_al = PCLOCK_MAX_ALARMS;
	if (tab < 0 || tab > 3)
		tab = 0;
	if (timer_secs < PCLOCK_TIMER_MIN_S || timer_secs > PCLOCK_TIMER_MAX_S)
		timer_secs = PCLOCK_TIMER_DEFAULT_S;
	size_t off = (size_t)snprintf(out, cap, "version=1\ntab=%d\ntimer=%d\nalarms=%d\n",
		tab, timer_secs, n_al);
	if (off >= cap)
		return false;
	for (int i = 0; i < n_al; i++) {
		const struct pclock_alarm *a = &al->a[i];
		int n = snprintf(out + off, cap - off, "alarm=%02d:%02d:%02d:%s\n",
			a->h, a->m, a->s, a->on ? "on" : "off");
		if (n < 0 || (size_t)n >= cap - off)
			return false;
		off += (size_t)n;
	}
	return true;
}

static bool parse_state_alarm(const char *s, size_t len, struct pclock_alarm *out) {
	/* HH:MM:SS:on|off */
	const char *last = NULL;
	for (size_t i = 0; i < len; i++)
		if (s[i] == ':')
			last = s + i;
	if (!last || last == s)
		return false;
	size_t tlen = (size_t)(last - s);
	if (tlen >= 16)
		return false;
	char tbuf[16];
	memcpy(tbuf, s, tlen);
	tbuf[tlen] = 0;
	int h = 0, m = 0, sec = 0;
	if (!pclock_parse_hms(tbuf, &h, &m, &sec))
		return false;
	const char *flag = last + 1;
	size_t flen = len - tlen - 1;
	bool on;
	if (slice_streq(flag, flen, "on"))
		on = true;
	else if (slice_streq(flag, flen, "off"))
		on = false;
	else
		return false;
	out->h = h;
	out->m = m;
	out->s = sec;
	out->on = on;
	return true;
}

bool pclock_state_parse(const char *text, struct pclock_alarms *al, int *tab,
		int *timer_secs) {
	if (!text)
		return false;
	struct pclock_alarms tmp;
	memset(&tmp, 0, sizeof(tmp));
	int ttab = 0, ttimer = PCLOCK_TIMER_DEFAULT_S;
	bool have_version = false;
	int declared = -1;
	const char *p = text;
	while (*p) {
		const char *e = strchr(p, '\n');
		if (!e)
			e = p + strlen(p);
		const char *s = p, *end = e;
		while (s < end && (*s == ' ' || *s == '\t' || *s == '\r'))
			s++;
		while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r'))
			end--;
		size_t len = (size_t)(end - s);
		if (len > 0) {
			if (starts_with(s, len, "version=")) {
				if (!slice_streq(s, len, "version=1"))
					return false;
				have_version = true;
			} else if (starts_with(s, len, "tab=")) {
				int v = 0;
				if (slice_int(s + 4, len - 4, &v) && v >= 0 && v <= 3)
					ttab = v;
			} else if (starts_with(s, len, "timer=")) {
				int v = 0;
				if (slice_int(s + 6, len - 6, &v) &&
						v >= PCLOCK_TIMER_MIN_S && v <= PCLOCK_TIMER_MAX_S)
					ttimer = v;
			} else if (starts_with(s, len, "alarms=")) {
				int v = 0;
				if (!slice_int(s + 7, len - 7, &v) || v < 0 || v > PCLOCK_MAX_ALARMS)
					return false;
				declared = v;
			} else if (starts_with(s, len, "alarm=")) {
				struct pclock_alarm a;
				if (parse_state_alarm(s + 6, len - 6, &a)) {
					if (tmp.count >= PCLOCK_MAX_ALARMS)
						return false;
					tmp.a[tmp.count++] = a;
				} else {
					return false;
				}
			}
			/* Unknown keys are ignored. */
		}
		if (!*e)
			break;
		p = e + 1;
	}
	if (!have_version)
		return false;
	if (declared >= 0 && declared != tmp.count)
		return false;
	if (al)
		*al = tmp;
	if (tab)
		*tab = ttab;
	if (timer_secs)
		*timer_secs = ttimer;
	return true;
}

void pclock_fmt_timer(int64_t ms, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	if (ms <= 0) {
		snprintf(out, cap, "00:00");
		return;
	}
	int64_t total_s = (ms + 999) / 1000;
	int h = (int)(total_s / 3600);
	int m = (int)((total_s % 3600) / 60);
	int s = (int)(total_s % 60);
	if (h > 0)
		snprintf(out, cap, "%02d:%02d:%02d", h, m, s);
	else
		snprintf(out, cap, "%02d:%02d", m, s);
}

void pclock_fmt_stopwatch(int64_t ms, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	if (ms < 0)
		ms = 0;
	int64_t cs_total = ms / 10;
	int cs = (int)(cs_total % 100);
	int64_t total_s = cs_total / 100;
	int s = (int)(total_s % 60);
	int m = (int)((total_s / 60) % 60);
	int h = (int)(total_s / 3600);
	if (h > 0)
		snprintf(out, cap, "%02d:%02d:%02d.%02d", h, m, s, cs);
	else
		snprintf(out, cap, "%02d:%02d.%02d", m, s, cs);
}
