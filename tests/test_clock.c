#include "test.h"
#include "clockcore.h"

#include <string.h>

int main(void) {
	/* HH:MM[:SS] parsing. */
	int h = -1, m = -1, s = -1;
	CHECK(pclock_parse_hms("05:30", &h, &m, &s));
	CHECK(h == 5 && m == 30 && s == 0);
	CHECK(pclock_parse_hms("23:59:58", &h, &m, &s));
	CHECK(h == 23 && m == 59 && s == 58);
	CHECK(pclock_parse_hms("7:05:00", &h, &m, &s));
	CHECK(h == 7 && m == 5 && s == 0);
	CHECK(!pclock_parse_hms("24:00", &h, &m, &s));
	CHECK(!pclock_parse_hms("05:60", &h, &m, &s));
	CHECK(!pclock_parse_hms("05:30:60", &h, &m, &s));
	CHECK(!pclock_parse_hms("05", &h, &m, &s));
	CHECK(!pclock_parse_hms("05:30:00:00", &h, &m, &s));
	CHECK(!pclock_parse_hms("ab:cd", &h, &m, &s));
	CHECK(!pclock_parse_hms("123:00", &h, &m, &s));
	CHECK(!pclock_parse_hms("05:30 ", &h, &m, &s));
	CHECK(!pclock_parse_hms("", &h, &m, &s));
	CHECK(!pclock_parse_hms(NULL, &h, &m, &s));

	char buf[64];
	pclock_fmt_hms(5, 3, 9, buf, sizeof(buf));
	CHECK_STR(buf, "05:03:09");

	/* Alarm arithmetic wraps around midnight. */
	struct pclock_alarm a = { .h = 23, .m = 55, .s = 0, .on = true };
	CHECK(pclock_alarm_secs(&a) == 23 * 3600 + 55 * 60);
	pclock_alarm_adjust(&a, 10 * 60);
	CHECK(a.h == 0 && a.m == 5 && a.s == 0);
	pclock_alarm_adjust(&a, -6 * 60);
	CHECK(a.h == 23 && a.m == 59 && a.s == 0);
	pclock_alarm_adjust(&a, 61);
	CHECK(a.h == 0 && a.m == 0 && a.s == 1);

	/* Defaults: one 05:00 alarm, off. */
	struct pclock_alarms al;
	pclock_alarms_default(&al);
	CHECK(al.count == 1);
	CHECK(al.a[0].h == 5 && al.a[0].m == 0 && al.a[0].s == 0);
	CHECK(!al.a[0].on);
	CHECK(!pclock_alarms_any_on(&al));
	CHECK(pclock_alarms_next(&al, 0, NULL) == -1);

	/* Add/remove/limits. */
	CHECK(pclock_alarms_add(&al, 7, 30, 0, true) == 1);
	CHECK(pclock_alarms_add(&al, 25, 0, 0, true) == -1);
	CHECK(pclock_alarms_add(&al, 7, 60, 0, true) == -1);
	for (int i = 2; i < PCLOCK_MAX_ALARMS; i++)
		CHECK(pclock_alarms_add(&al, i, 0, 0, false) == i);
	CHECK(pclock_alarms_add(&al, 1, 2, 3, false) == -1);
	CHECK(al.count == PCLOCK_MAX_ALARMS);
	CHECK(pclock_alarms_any_on(&al));
	CHECK(!pclock_alarms_remove(&al, -1));
	CHECK(!pclock_alarms_remove(&al, PCLOCK_MAX_ALARMS));
	CHECK(pclock_alarms_remove(&al, 1));
	CHECK(al.count == PCLOCK_MAX_ALARMS - 1);
	CHECK(al.a[1].h == 2); /* shifted left */
	al.count = 0;
	CHECK(pclock_alarms_add(&al, 6, 0, 0, true) == 0);
	CHECK(pclock_alarms_add(&al, 6, 30, 0, true) == 1);
	CHECK(pclock_alarms_add(&al, 5, 59, 59, true) == 2);

	/* Next enabled alarm: skips disabled, wraps midnight, ties pick lowest index. */
	int delta = -1;
	pclock_alarms_default(&al);
	pclock_alarms_add(&al, 23, 0, 0, false);
	pclock_alarms_add(&al, 6, 0, 0, true);
	CHECK(pclock_alarms_next(&al, 5 * 3600, &delta) == 2);
	CHECK(delta == 3600);
	CHECK(pclock_alarms_next(&al, 7 * 3600, &delta) == 2);
	CHECK(delta == 23 * 3600);
	CHECK(pclock_alarms_next(&al, 6 * 3600, &delta) == 2);
	CHECK(delta == 0);
	al.count = 0;
	pclock_alarms_add(&al, 8, 0, 0, true);
	pclock_alarms_add(&al, 8, 0, 0, true);
	CHECK(pclock_alarms_next(&al, 0, &delta) == 0);
	CHECK(delta == 8 * 3600);
	pclock_alarms_default(&al);

	/* State serialization round-trip (including zero alarms and tab/timer). */
	char state[1024];
	CHECK(pclock_state_serialize(&al, 1, 600, state, sizeof(state)));
	CHECK_STR(state,
		"version=1\ntab=1\ntimer=600\nalarms=1\nalarm=05:00:00:off\n");
	struct pclock_alarms al2;
	int tab = -1, timer = -1;
	CHECK(pclock_state_parse(state, &al2, &tab, &timer));
	CHECK(tab == 1 && timer == 600);
	CHECK(al2.count == 1 && al2.a[0].h == 5 && !al2.a[0].on);

	al2.count = 0;
	CHECK(pclock_alarms_add(&al2, 7, 15, 30, true) == 0);
	CHECK(pclock_alarms_add(&al2, 22, 0, 0, false) == 1);
	CHECK(pclock_state_serialize(&al2, 3, 30, state, sizeof(state)));
	struct pclock_alarms al3;
	tab = timer = -1;
	CHECK(pclock_state_parse(state, &al3, &tab, &timer));
	CHECK(tab == 3 && timer == 30);
	CHECK(al3.count == 2);
	CHECK(al3.a[0].h == 7 && al3.a[0].m == 15 && al3.a[0].s == 30 && al3.a[0].on);
	CHECK(al3.a[1].h == 22 && al3.a[1].m == 0 && al3.a[1].s == 0 && !al3.a[1].on);

	/* Zero alarms is a valid saved state. */
	al3.count = 0;
	CHECK(pclock_state_serialize(&al3, 0, PCLOCK_TIMER_DEFAULT_S, state, sizeof(state)));
	CHECK(strstr(state, "alarms=0\n") != NULL);
	struct pclock_alarms al4;
	al4.count = 7;
	CHECK(pclock_state_parse(state, &al4, &tab, &timer));
	CHECK(al4.count == 0 && tab == 0 && timer == PCLOCK_TIMER_DEFAULT_S);

	/* Corrupt/unsupported/missing version leaves outputs untouched. */
	al4.count = 3;
	tab = 2;
	timer = 99;
	CHECK(!pclock_state_parse("", &al4, &tab, &timer));
	CHECK(!pclock_state_parse("tab=1\n", &al4, &tab, &timer));
	CHECK(!pclock_state_parse("version=2\ntab=1\n", &al4, &tab, &timer));
	CHECK(!pclock_state_parse("version=1\nalarms=2\nalarm=05:00:00:off\n",
		&al4, &tab, &timer));
	CHECK(!pclock_state_parse("version=1\nalarm=bogus\n", &al4, &tab, &timer));
	CHECK(al4.count == 3 && tab == 2 && timer == 99);

	/* Unknown keys and out-of-range values for known keys are ignored. */
	CHECK(pclock_state_parse("version=1\nfuture=yes\ntab=9\ntimer=1\n"
		"alarms=1\nalarm=06:00:00:on\n", &al4, &tab, &timer));
	CHECK(al4.count == 1 && al4.a[0].h == 6 && al4.a[0].on);
	CHECK(tab == 0 && timer == PCLOCK_TIMER_DEFAULT_S);
	/* Truncated serialize buffer fails safely. */
	CHECK(!pclock_state_serialize(&al4, 0, 300, state, 10));

	/* Timer formatting (rounds up, hours when needed). */
	pclock_fmt_timer(0, buf, sizeof(buf));
	CHECK_STR(buf, "00:00");
	pclock_fmt_timer(-50, buf, sizeof(buf));
	CHECK_STR(buf, "00:00");
	pclock_fmt_timer(1, buf, sizeof(buf));
	CHECK_STR(buf, "00:01");
	pclock_fmt_timer(999, buf, sizeof(buf));
	CHECK_STR(buf, "00:01");
	pclock_fmt_timer(1000, buf, sizeof(buf));
	CHECK_STR(buf, "00:01");
	pclock_fmt_timer(299999, buf, sizeof(buf));
	CHECK_STR(buf, "05:00");
	pclock_fmt_timer(300000, buf, sizeof(buf));
	CHECK_STR(buf, "05:00");
	pclock_fmt_timer(3600000, buf, sizeof(buf));
	CHECK_STR(buf, "01:00:00");
	pclock_fmt_timer(86400000, buf, sizeof(buf));
	CHECK_STR(buf, "24:00:00");

	/* Stopwatch formatting (centiseconds floor). */
	pclock_fmt_stopwatch(0, buf, sizeof(buf));
	CHECK_STR(buf, "00:00.00");
	pclock_fmt_stopwatch(-5, buf, sizeof(buf));
	CHECK_STR(buf, "00:00.00");
	pclock_fmt_stopwatch(12345, buf, sizeof(buf));
	CHECK_STR(buf, "00:12.34");
	pclock_fmt_stopwatch(60000, buf, sizeof(buf));
	CHECK_STR(buf, "01:00.00");
	pclock_fmt_stopwatch(3600000 + 61050, buf, sizeof(buf));
	CHECK_STR(buf, "01:01:01.05");
	pclock_fmt_stopwatch(3599999, buf, sizeof(buf));
	CHECK_STR(buf, "59:59.99");

	TEST_MAIN_END();
}
