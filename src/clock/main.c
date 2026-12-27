#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#define CLOCK_ALARM_MAX_SECONDS 600

struct clock_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	bool no_window;
	bool have_ui_time;
	int last_sec;
	int alarm_hour;
	int alarm_min;
	int alarm_sec;
	bool alarm_on;
	bool ringing;
	int64_t ring_start_ms;
	int64_t last_sound_ms;
	pid_t sound_pid;
	char player[256];
	char wav_path[512];
	time_t last_fired_minute;
	char last_published[320];
};

static volatile sig_atomic_t g_stop;
static void on_signal(int sig) { (void)sig; g_stop = 1; }

static void sleep_ms(int ms) {
	struct timespec ts;
	ts.tv_sec = ms / 1000;
	ts.tv_nsec = (long)(ms % 1000) * 1000000L;
	nanosleep(&ts, NULL);
}

static int64_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double clamp_scale(double sc) {
	if (sc < 0.75) return 0.75;
	if (sc > 2.0) return 2.0;
	return sc;
}

/* ------------------------------------------------------------ alarm sound */

static void wav_u16(unsigned char *p, unsigned v) {
	p[0] = (unsigned char)(v & 0xff);
	p[1] = (unsigned char)((v >> 8) & 0xff);
}
static void wav_u32(unsigned char *p, uint32_t v) {
	p[0] = (unsigned char)(v & 0xff);
	p[1] = (unsigned char)((v >> 8) & 0xff);
	p[2] = (unsigned char)((v >> 16) & 0xff);
	p[3] = (unsigned char)((v >> 24) & 0xff);
}

/* Synthesizes a loud 4 second alarm WAV if it is not already present. */
static bool alarm_wav_ensure(char *out, size_t cap) {
	char *dir = polaris_cache_dir();
	if (!dir)
		return false;
	if (!mkdir_p(dir, 0700)) {
		free(dir);
		return false;
	}
	char *path = path_join(dir, "alarm.wav");
	free(dir);
	if (!path)
		return false;
	snprintf(out, cap, "%s", path);
	struct stat st;
	if (stat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 40000) {
		free(path);
		return true;
	}
	const int rate = 44100;
	const int secs = 4;
	const size_t samples = (size_t)rate * secs;
	const size_t data_bytes = samples * 2;
	const size_t total = 44 + data_bytes;
	unsigned char *buf = malloc(total);
	if (!buf) {
		free(path);
		return false;
	}
	memcpy(buf, "RIFF", 4);
	wav_u32(buf + 4, (uint32_t)(total - 8));
	memcpy(buf + 8, "WAVEfmt ", 8);
	wav_u32(buf + 16, 16);
	wav_u16(buf + 20, 1);
	wav_u16(buf + 22, 1);
	wav_u32(buf + 24, (uint32_t)rate);
	wav_u32(buf + 28, (uint32_t)rate * 2);
	wav_u16(buf + 32, 2);
	wav_u16(buf + 34, 16);
	memcpy(buf + 36, "data", 4);
	wav_u32(buf + 40, (uint32_t)data_bytes);
	for (size_t i = 0; i < samples; i++) {
		double t = (double)i / (double)rate;
		double frac = t - floor(t);
		bool on = (frac >= 0.00 && frac < 0.18) || (frac >= 0.24 && frac < 0.42) ||
			(frac >= 0.48 && frac < 0.66) || (frac >= 0.72 && frac < 0.90);
		double v = 0.0;
		if (on) {
			double f1 = (frac < 0.24 || (frac >= 0.48 && frac < 0.72)) ? 880.0 : 1320.0;
			double phase = fmod(t * f1, 1.0);
			double sq = phase < 0.5 ? 1.0 : -1.0;
			double phase2 = fmod(t * f1 * 1.5, 1.0);
			double sq2 = phase2 < 0.5 ? 1.0 : -1.0;
			v = 0.85 * (0.7 * sq + 0.3 * sq2);
		}
		int s = (int)lround(v * 32767.0);
		if (s > 32767) s = 32767;
		if (s < -32768) s = -32768;
		buf[44 + i * 2] = (unsigned char)(s & 0xff);
		buf[44 + i * 2 + 1] = (unsigned char)((s >> 8) & 0xff);
	}
	bool ok = write_file_atomic(path, (const char *)buf, total);
	free(buf);
	free(path);
	return ok;
}

static bool find_player(char *out, size_t cap) {
	static const char *names[] = { "pw-play", "paplay", "aplay", NULL };
	const char *path = getenv("PATH");
	if (!path || !*path)
		path = "/usr/bin:/bin";
	for (int i = 0; names[i]; i++) {
		char *copy = xstrdup(path);
		char *save = NULL;
		for (char *d = strtok_r(copy, ":", &save); d; d = strtok_r(NULL, ":", &save)) {
			char *full = path_join(d, names[i]);
			if (full && access(full, X_OK) == 0) {
				snprintf(out, cap, "%s", full);
				free(full);
				free(copy);
				return true;
			}
			free(full);
		}
		free(copy);
	}
	out[0] = 0;
	return false;
}

static void stop_sound(struct clock_state *st) {
	if (st->sound_pid > 0) {
		kill(st->sound_pid, SIGTERM);
		for (int i = 0; i < 20; i++) {
			int status = 0;
			pid_t r = waitpid(st->sound_pid, &status, WNOHANG);
			if (r == st->sound_pid || (r < 0 && errno == ECHILD))
				break;
			sleep_ms(5);
		}
		/* Reap without blocking forever if the player ignores SIGTERM. */
		int status = 0;
		if (waitpid(st->sound_pid, &status, WNOHANG) == 0) {
			kill(st->sound_pid, SIGKILL);
			waitpid(st->sound_pid, &status, 0);
		}
		st->sound_pid = -1;
	}
}

static void start_sound(struct clock_state *st) {
	if (!st->player[0] || !st->wav_path[0])
		return;
	pid_t pid = fork();
	if (pid < 0) {
		LOG_WARN("clock: cannot fork alarm player");
		return;
	}
	if (pid == 0) {
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		signal(SIGPIPE, SIG_DFL);
		const char *base = strrchr(st->player, '/');
		base = base ? base + 1 : st->player;
		const char *vol = "--volume=1.0";
		if (strcmp(base, "aplay") == 0) {
			execl(st->player, st->player, "-q", st->wav_path, (char *)NULL);
		} else if (strcmp(base, "paplay") == 0) {
			execl(st->player, st->player, st->wav_path, (char *)NULL);
		} else {
			execl(st->player, st->player, vol, st->wav_path, (char *)NULL);
		}
		_exit(127);
	}
	st->sound_pid = pid;
	st->last_sound_ms = now_ms();
	LOG_INFO("clock: alarm sound pid %d via %s", (int)pid, st->player);
}

static void dismiss_alarm(struct clock_state *st) {
	if (!st->ringing)
		return;
	stop_sound(st);
	st->ringing = false;
	st->ring_start_ms = 0;
	LOG_INFO("clock: alarm dismissed");
}

static void start_ringing(struct clock_state *st) {
	if (st->ringing)
		return;
	st->ringing = true;
	st->ring_start_ms = now_ms();
	LOG_INFO("clock: ALARM %02d:%02d:%02d ringing", st->alarm_hour, st->alarm_min, st->alarm_sec);
}

/* Keeps the alarm sound playing in a loop while ringing; auto-stops after 10 min. */
static void ring_tick(struct clock_state *st) {
	if (!st->ringing)
		return;
	int64_t now = now_ms();
	if (st->ring_start_ms > 0 && now - st->ring_start_ms > CLOCK_ALARM_MAX_SECONDS * 1000) {
		LOG_INFO("clock: alarm timed out after %d seconds", CLOCK_ALARM_MAX_SECONDS);
		dismiss_alarm(st);
		return;
	}
	if (st->sound_pid > 0) {
		int status = 0;
		pid_t r = waitpid(st->sound_pid, &status, WNOHANG);
		if (r == st->sound_pid || (r < 0 && errno == ECHILD))
			st->sound_pid = -1;
	}
	/* Start the next play once the previous player exits; rate-limit failures. */
	if (st->sound_pid <= 0 && now - st->last_sound_ms >= 250)
		start_sound(st);
}

/* ------------------------------------------------------------ state file */

static void publish_state(struct clock_state *st, const struct tm *tmv) {
	char buf[320];
	snprintf(buf, sizeof(buf),
		"{\"version\":1,\"app\":\"polaris-clock\",\"time\":\"%02d:%02d:%02d\","
		"\"alarm\":\"%02d:%02d:%02d\",\"alarm_enabled\":%s,\"ringing\":%s}\n",
		tmv->tm_hour, tmv->tm_min, tmv->tm_sec,
		st->alarm_hour, st->alarm_min, st->alarm_sec,
		st->alarm_on ? "true" : "false", st->ringing ? "true" : "false");
	if (strcmp(buf, st->last_published) == 0)
		return;
	char *dir = polaris_cache_dir();
	if (!dir)
		return;
	mkdir_p(dir, 0700);
	char *path = path_join(dir, "clock.json");
	if (path)
		write_file_atomic_str(path, buf);
	free(path);
	free(dir);
	snprintf(st->last_published, sizeof(st->last_published), "%s", buf);
}

/* ------------------------------------------------------------ UI */

static void draw_clock(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct clock_state *st = user;
	double sc = clamp_scale(st->config.ui_scale);
	double w = width, h = height;
	char family[96] = "Sans";
	double base_size = 10;
	pconfig_parse_font(st->config.font, family, sizeof(family), &base_size);
	double t = (double)(now_ms() % 1000) / 1000.0;

	uint32_t bg = st->theme.bg;
	if (st->ringing) {
		/* Pulse between bg and urgent while the alarm rings. */
		double pulse = 0.45 + 0.35 * sin(t * 6.2831853 * 1.5);
		if (pulse < 0) pulse = 0;
		if (pulse > 1) pulse = 1;
		double r1, g1, b1, a1, r2, g2, b2, a2;
		ptheme_rgba(st->theme.bg, &r1, &g1, &b1, &a1);
		ptheme_rgba(st->theme.urgent, &r2, &g2, &b2, &a2);
		unsigned rr = (unsigned)((r1 + (r2 - r1) * pulse) * 255.0 + 0.5) & 0xff;
		unsigned gg = (unsigned)((g1 + (g2 - g1) * pulse) * 255.0 + 0.5) & 0xff;
		unsigned bb = (unsigned)((b1 + (b2 - b1) * pulse) * 255.0 + 0.5) & 0xff;
		(void)a1; (void)a2;
		bg = (rr << 24) | (gg << 16) | (bb << 8) | 0xff;
	}
	pui_rgba(cr, bg);
	cairo_paint(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	cairo_rectangle(cr, 0.5 * sc, 0.5 * sc, w - 1.0 * sc, h - 1.0 * sc);
	cairo_stroke(cr);

	double pad = 18.0 * sc;
	char timebuf[32] = "--:--:--";
	char datebuf[64] = "";
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	strftime(timebuf, sizeof(timebuf), "%H:%M:%S", &tmv);
	strftime(datebuf, sizeof(datebuf), "%A %d %B %Y", &tmv);

	pui_draw_text(cr, st->config.font, sc * 1.15, "Polaris Clock", pad, pad * 0.6,
		w - pad * 2.0, 26.0 * sc, st->theme.fg, 0, true);

	/* Big time. */
	char bigfont[160];
	snprintf(bigfont, sizeof(bigfont), "%s Bold %d", family, (int)lround(56.0 * sc));
	pui_draw_text(cr, bigfont, 1.0, timebuf, pad, h * 0.18, w - pad * 2.0, h * 0.34,
		st->ringing ? st->theme.bg : st->theme.fg, 1, false);

	/* Date. */
	pui_draw_text(cr, st->config.font, sc, datebuf, pad, h * 0.53, w - pad * 2.0, 24.0 * sc,
		st->theme.fg, 1, true);

	/* Alarm card. */
	double card_y = h * 0.64;
	double card_h = 54.0 * sc;
	double card_x = pad;
	double card_w = w - pad * 2.0;
	pui_rgba(cr, st->ringing ? st->theme.urgent : st->theme.bg_alt);
	pui_rrect(cr, card_x, card_y, card_w, card_h, 8.0 * sc);
	cairo_fill(cr);
	char alarm_text[128];
	if (st->ringing)
		snprintf(alarm_text, sizeof(alarm_text), "ALARM %02d:%02d — Space or click to dismiss",
			st->alarm_hour, st->alarm_min);
	else if (st->alarm_sec == 0)
		snprintf(alarm_text, sizeof(alarm_text), "Alarm %02d:%02d · %s",
			st->alarm_hour, st->alarm_min, st->alarm_on ? "ON" : "OFF");
	else
		snprintf(alarm_text, sizeof(alarm_text), "Alarm %02d:%02d:%02d · %s",
			st->alarm_hour, st->alarm_min, st->alarm_sec, st->alarm_on ? "ON" : "OFF");
	pui_draw_text(cr, st->config.font, sc, alarm_text, card_x + 12.0 * sc, card_y,
		card_w - 24.0 * sc, card_h,
		st->ringing ? st->theme.bg : (st->alarm_on ? st->theme.accent : st->theme.fg_dim),
		1, true);

	double foot_y = h - 34.0 * sc;
	pui_draw_text(cr, st->config.font, sc * 0.82,
		st->ringing ? "Space / Esc dismiss   Ctrl+Q close"
		            : "Space on/off   ←→ ±5 min   ↑↓ ±1 min   Esc close",
		pad, foot_y, w - pad * 2.0, 24.0 * sc, st->theme.fg_dim, 1, true);
}

static void key_cb(struct pui_app *app, xkb_keysym_t sym, const char *text, uint32_t mods,
		bool pressed, void *user) {
	(void)text;
	(void)mods;
	struct clock_state *st = user;
	if (!pressed)
		return;
	if (st->ringing) {
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_space || sym == XKB_KEY_Return) {
			dismiss_alarm(st);
			pui_app_request_redraw(app);
		}
		return;
	}
	int step = 0;
	switch (sym) {
	case XKB_KEY_Escape:
		pui_app_quit(app);
		return;
	case XKB_KEY_space:
		st->alarm_on = !st->alarm_on;
		if (!st->alarm_on)
			stop_sound(st);
		break;
	case XKB_KEY_Left:
		step = -5;
		break;
	case XKB_KEY_Right:
		step = 5;
		break;
	case XKB_KEY_Up:
		step = 1;
		break;
	case XKB_KEY_Down:
		step = -1;
		break;
	default:
		return;
	}
	if (step != 0) {
		int total = st->alarm_hour * 3600 + st->alarm_min * 60 + st->alarm_sec + step * 60;
		if (total < 0) total += 24 * 3600;
		total %= 24 * 3600;
		st->alarm_hour = total / 3600;
		st->alarm_min = (total % 3600) / 60;
		st->alarm_sec = total % 60;
	}
	pui_app_request_redraw(app);
}

static void pointer_button_cb(struct pui_app *app, double x, double y, uint32_t button,
		bool pressed, void *user) {
	(void)x; (void)y; (void)button;
	struct clock_state *st = user;
	if (!pressed || !st->ringing)
		return;
	dismiss_alarm(st);
	pui_app_request_redraw(app);
}

static const struct pui_callbacks clock_callbacks = {
	.draw = draw_clock,
	.key = key_cb,
	.pointer_button = pointer_button_cb,
};

/* ------------------------------------------------------------ main loop */

static void clock_tick(struct clock_state *st, struct tm *tmv_out, bool *sec_changed) {
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	if (tmv_out)
		*tmv_out = tmv;
	*sec_changed = tmv.tm_sec != st->last_sec;
	st->last_sec = tmv.tm_sec;
	int64_t minute_key = (int64_t)tmv.tm_mday * 1440 + tmv.tm_hour * 60 + tmv.tm_min;
	if (st->alarm_on && !st->ringing &&
			tmv.tm_hour == st->alarm_hour && tmv.tm_min == st->alarm_min &&
			tmv.tm_sec == st->alarm_sec && st->last_fired_minute != minute_key) {
		st->last_fired_minute = minute_key;
		start_ringing(st);
		*sec_changed = true;
	}
	ring_tick(st);
	publish_state(st, &tmv);
}

static bool parse_alarm(const char *s, int *h, int *m, int *sec) {
	if (!s)
		return false;
	int hh = -1, mm = -1, ss = 0;
	int n = sscanf(s, "%d:%d:%d", &hh, &mm, &ss);
	if (n < 2 || hh < 0 || hh > 23 || mm < 0 || mm > 59 || ss < 0 || ss > 59)
		return false;
	*h = hh; *m = mm; *sec = ss;
	return true;
}

static void usage(void) {
	printf("Usage: polaris-clock [options]\n"
		"  --alarm HH:MM[:SS]   alarm time (default 05:00)\n"
		"  --no-window          run as an alarm-only daemon (no Wayland window)\n"
		"  --ring-now           start ringing immediately (test / manual alarm)\n"
		"  --version            print version\n"
		"  --help               show this help\n");
}

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	signal(SIGTERM, on_signal);
	signal(SIGINT, on_signal);
	plog_set_prog("polaris-clock");
	plog_set_level_from_env();

	struct clock_state *st = xcalloc(1, sizeof(*st));
	if (!st)
		return 1;
	st->sound_pid = -1;
	st->last_sec = -1;
	st->last_fired_minute = -1;
	st->alarm_hour = 5;
	st->alarm_min = 0;
	st->alarm_sec = 0;
	st->alarm_on = true;
	bool ring_now = false;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0) {
			usage();
			free(st);
			return 0;
		} else if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-clock %s\n", POLARIS_VERSION);
			free(st);
			return 0;
		} else if (strcmp(argv[i], "--no-window") == 0) {
			st->no_window = true;
		} else if (strcmp(argv[i], "--ring-now") == 0) {
			ring_now = true;
		} else if (strcmp(argv[i], "--alarm") == 0 && i + 1 < argc) {
			if (!parse_alarm(argv[++i], &st->alarm_hour, &st->alarm_min, &st->alarm_sec)) {
				fprintf(stderr, "polaris-clock: invalid alarm time (use HH:MM[:SS])\n");
				free(st);
				return 2;
			}
		} else {
			fprintf(stderr, "polaris-clock: unknown option '%s'\n", argv[i]);
			usage();
			free(st);
			return 2;
		}
	}

	char *cdir = polaris_config_dir();
	char *cfgpath = cdir ? path_join(cdir, "config") : NULL;
	pconfig_defaults(&st->config);
	if (cfgpath)
		pconfig_load(&st->config, cfgpath);
	free(cfgpath);
	free(cdir);
	if (!ptheme_load(&st->theme, st->config.theme))
		ptheme_load(&st->theme, "polestar");

	find_player(st->player, sizeof(st->player));
	if (!alarm_wav_ensure(st->wav_path, sizeof(st->wav_path)))
		LOG_WARN("clock: cannot prepare alarm sound");
	if (!st->player[0])
		LOG_WARN("clock: no audio player found (pw-play/paplay/aplay)");

	if (!st->no_window) {
		double sc = clamp_scale(st->config.ui_scale);
		int pref_w = (int)lround(460.0 * sc);
		int pref_h = (int)lround(330.0 * sc);
		st->app = pui_app_create("polaris-clock", "Polaris Clock", pref_w, pref_h,
			&clock_callbacks, st);
		if (!st->app) {
			LOG_ERR("polaris-clock: cannot create Wayland window");
			free(st);
			return 1;
		}
		pui_app_request_redraw(st->app);
	}
	if (ring_now)
		start_ringing(st);

	int exit_code = 0;
	struct tm tmv;
	bool sec_changed = true;
	clock_tick(st, &tmv, &sec_changed);
	while (!g_stop && (!st->app || !pui_app_should_quit(st->app))) {
		if (st->app) {
			if (pui_app_iterate(st->app, 100) < 0)
				break;
		} else {
			sleep_ms(100);
		}
		bool tick_changed = false;
		clock_tick(st, &tmv, &sec_changed);
		bool pulse = st->ringing && (now_ms() - st->last_sound_ms >= 0);
		if (st->app && (sec_changed || tick_changed || pulse) && (sec_changed || pulse))
			pui_app_request_redraw(st->app);
	}
	dismiss_alarm(st);
	time_t endnow = time(NULL);
	struct tm endtm;
	localtime_r(&endnow, &endtm);
	publish_state(st, &endtm);
	if (st->app)
		pui_app_destroy(st->app);
	if (exit_code < 0)
		exit_code = 1;
	free(st);
	return exit_code;
}
