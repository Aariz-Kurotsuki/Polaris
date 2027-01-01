#define _XOPEN_SOURCE 700
#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "shellstyle.h"
#include "ipc.h"
#include "clockcore.h"

#include <errno.h>
#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>

#define CLOCK_RING_MAX_SECONDS 600
#define CLOCK_WINDOW_W 480.0
#define CLOCK_WINDOW_H 470.0
#define CLOCK_MIN_W 264 /* 0.55 scale floor of the 480x470 layout */
#define CLOCK_MIN_H 259
#define CLOCK_PI 3.14159265358979323846
#define FLIP_DURATION_MS 300
#define FLIP_FRAME_MS 16

enum { TAB_CLOCK = 0, TAB_ALARMS, TAB_TIMER, TAB_STOPWATCH, TAB_COUNT };
enum { RING_NONE = 0, RING_ALARM, RING_TIMER };
enum {
	HIT_TAB = 1,
	HIT_ALARM_ROW,
	HIT_ALARM_TOGGLE,
	HIT_ALARM_DEL,
	HIT_ALARM_ADD,
	HIT_TIMER_PRESET,
	HIT_TIMER_START,
	HIT_TIMER_RESET,
	HIT_TIMER_MINUS,
	HIT_TIMER_PLUS,
	HIT_SW_PRIMARY,
	HIT_SW_LAP,
	HIT_SW_RESET,
};

struct clk_hit {
	double x, y, w, h;
	int kind;
	int arg;
};

struct clock_state {
	struct pui_app *app;
	struct pconfig config;
	struct ptheme theme;
	struct pui_glass glass;
	bool no_window;
	double sc;      /* effective scale of the current window */
	double base_sc; /* configured interface scale (preferred window size) */
	int win_w, win_h;
	int pref_w, pref_h;
	/* Remembered normal (non-maximized) window size, saved debounced. */
	int save_w, save_h;
	bool win_save_pending;
	int win_save_w, win_save_h;
	int64_t win_save_at;
	char family[96];
	double base_size;

	int tab;
	int hover_hit;

	struct pclock_alarms alarms;
	int alarm_sel;
	int alarm_scroll;

	/* Timer (monotonic clock; never uses system timers/alarms). */
	int timer_duration_ms;
	int timer_remaining_ms;
	int64_t timer_end_ms;
	bool timer_running;
	bool timer_finished;

	/* Stopwatch. */
	int64_t sw_acc_ms;
	int64_t sw_start_ms;
	bool sw_running;
	int64_t sw_lap_elapsed[PCLOCK_MAX_LAPS];
	int64_t sw_lap_split[PCLOCK_MAX_LAPS];
	int n_laps;
	int sw_scroll;

	/* Ringing sound. */
	int ring_kind;
	int ring_alarm;
	bool ringing;
	int64_t ring_start_ms;
	int64_t last_sound_ms;
	pid_t sound_pid;
	char player[256];
	char wav_path[512];
	long long last_fired[PCLOCK_MAX_ALARMS];

	int last_sec;
	int last_check_secs;
	char last_published[2048];

	/* Split-flap HH:MM animation. */
	int flip_old[4];
	int flip_new[4];
	int64_t flip_start_ms;
	bool flip_active;
	int flip_last_hm; /* wall-clock HH:MM as h*60+m; -1 until first seen */
	/* Config watcher (inotify on the config directory, no polling). */
	int cfg_inotify_fd;
	char *cfg_dir;

	struct clk_hit hits[48];
	int nhits;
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
	if (sc < 0.75)
		return 0.75;
	if (sc > 2.0)
		return 2.0;
	return sc;
}

/* Effective UI scale: the configured scale sizes the preferred 480x470
 * logical-unit layout; once the window has a size the whole layout scales to
 * fit it (growing on large windows, shrinking on small ones) within the same
 * 0.55 legibility floor and 2.0 ceiling. */
static double clock_scale(const struct clock_state *st) {
	double sc = st->base_sc > 0.0 ? st->base_sc : clamp_scale(st->config.ui_scale);
	if (st->win_w > 0 && st->win_h > 0) {
		double fit_w = (double)st->win_w / CLOCK_WINDOW_W;
		double fit_h = (double)st->win_h / CLOCK_WINDOW_H;
		sc = fit_w < fit_h ? fit_w : fit_h;
	}
	if (sc < 0.55)
		sc = 0.55;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static uint32_t blend_color(uint32_t c1, uint32_t c2, double t) {
	double r1, g1, b1, a1, r2, g2, b2, a2;
	ptheme_rgba(c1, &r1, &g1, &b1, &a1);
	ptheme_rgba(c2, &r2, &g2, &b2, &a2);
	(void)a1;
	(void)a2;
	if (t < 0)
		t = 0;
	if (t > 1)
		t = 1;
	unsigned r = (unsigned)((r1 + (r2 - r1) * t) * 255.0 + 0.5) & 0xffu;
	unsigned g = (unsigned)((g1 + (g2 - g1) * t) * 255.0 + 0.5) & 0xffu;
	unsigned b = (unsigned)((b1 + (b2 - b1) * t) * 255.0 + 0.5) & 0xffu;
	return (r << 24) | (g << 16) | (b << 8) | 0xffu;
}

static const char *tab_name(int tab) {
	switch (tab) {
	case TAB_CLOCK: return "clock";
	case TAB_ALARMS: return "alarms";
	case TAB_TIMER: return "timer";
	case TAB_STOPWATCH: return "stopwatch";
	default: return "clock";
	}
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

/* Synthesizes a 4 second alarm WAV if it is not already present. */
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
		if (s > 32767)
			s = 32767;
		if (s < -32768)
			s = -32768;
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
		if (!copy)
			break;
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

/* Best-effort desktop notification through the compositor's notify IPC. Never
 * blocks for long and silently does nothing when Polaris is not running. */
static void notify_async(const char *title, const char *body) {
	int fd = ipc_connect();
	if (fd < 0)
		return;
	if (ipc_send_line(fd, "notify %s\t%s", title, body)) {
		struct pollfd pfd = { .fd = fd, .events = POLLIN, .revents = 0 };
		if (poll(&pfd, 1, 300) > 0) {
			struct ipc_reader r;
			ipc_reader_init(&r, fd);
			char reply[128];
			for (int i = 0; i < 16; i++) {
				int n = ipc_reader_line(&r, reply, sizeof(reply));
				if (n < 0)
					break;
				if (strcmp(reply, "ok") == 0 || strncmp(reply, "err", 3) == 0)
					break;
			}
		}
	}
	close(fd);
}

static void dismiss_ring(struct clock_state *st) {
	if (!st->ringing)
		return;
	stop_sound(st);
	st->ringing = false;
	st->ring_kind = RING_NONE;
	st->ring_alarm = -1;
	st->ring_start_ms = 0;
	LOG_INFO("clock: alarm dismissed");
}

static void start_ring(struct clock_state *st, int kind, int alarm_idx) {
	if (st->ringing)
		return;
	st->ringing = true;
	st->ring_kind = kind;
	st->ring_alarm = alarm_idx;
	st->ring_start_ms = now_ms();
	if (kind == RING_ALARM) {
		if (alarm_idx < 0 || alarm_idx >= st->alarms.count)
			alarm_idx = st->alarms.count > 0 ? 0 : -1;
		st->ring_alarm = alarm_idx;
		if (alarm_idx >= 0) {
			const struct pclock_alarm *a = &st->alarms.a[alarm_idx];
			char t[16];
			pclock_fmt_hms(a->h, a->m, a->s, t, sizeof(t));
			LOG_INFO("clock: ALARM %s ringing", t);
			char title[64];
			if (a->s)
				snprintf(title, sizeof(title), "Alarm · %.5s", t);
			else
				snprintf(title, sizeof(title), "Alarm · %02d:%02d", a->h, a->m);
			notify_async(title, "Polaris Clock alarm — dismiss it in the clock window");
		} else {
			LOG_INFO("clock: ALARM (no alarm set) ringing");
			notify_async("Alarm", "Polaris Clock alarm — dismiss it in the clock window");
		}
	} else {
		LOG_INFO("clock: timer finished ringing");
		notify_async("Timer finished", "Your Polaris Clock timer is done");
	}
}

/* Keeps the sound playing in a loop while ringing; auto-stops after 10 min. */
static void ring_tick(struct clock_state *st) {
	if (!st->ringing)
		return;
	int64_t now = now_ms();
	if (st->ring_start_ms > 0 && now - st->ring_start_ms > CLOCK_RING_MAX_SECONDS * 1000) {
		LOG_INFO("clock: alarm timed out after %d seconds", CLOCK_RING_MAX_SECONDS);
		dismiss_ring(st);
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

/* ------------------------------------------------------------ timer/stopwatch */

static int64_t sw_elapsed(const struct clock_state *st) {
	int64_t e = st->sw_acc_ms;
	if (st->sw_running)
		e += now_ms() - st->sw_start_ms;
	return e < 0 ? 0 : e;
}

static int64_t timer_remaining_ms(const struct clock_state *st) {
	if (st->timer_running) {
		int64_t r = st->timer_end_ms - now_ms();
		return r > 0 ? r : 0;
	}
	return st->timer_remaining_ms;
}

static bool timer_paused(const struct clock_state *st) {
	return !st->timer_running && !st->timer_finished &&
		st->timer_remaining_ms > 0 && st->timer_remaining_ms < st->timer_duration_ms;
}

static void timer_start_pause(struct clock_state *st) {
	if (st->timer_running) {
		int64_t r = st->timer_end_ms - now_ms();
		st->timer_remaining_ms = r > 0 ? (int)r : 0;
		st->timer_running = false;
		return;
	}
	if (st->timer_finished || st->timer_remaining_ms <= 0) {
		st->timer_finished = false;
		st->timer_remaining_ms = st->timer_duration_ms;
	}
	st->sw_scroll = 0;
	st->timer_end_ms = now_ms() + st->timer_remaining_ms;
	st->timer_running = true;
}

static void timer_reset(struct clock_state *st) {
	st->timer_running = false;
	st->timer_finished = false;
	st->timer_remaining_ms = st->timer_duration_ms;
}

static void timer_set_duration_ms(struct clock_state *st, int64_t ms) {
	if (ms < PCLOCK_TIMER_MIN_S * 1000)
		ms = PCLOCK_TIMER_MIN_S * 1000;
	if (ms > PCLOCK_TIMER_MAX_S * 1000)
		ms = PCLOCK_TIMER_MAX_S * 1000;
	st->timer_duration_ms = (int)ms;
	if (!st->timer_running) {
		st->timer_finished = false;
		st->timer_remaining_ms = (int)ms;
	}
}

static bool timer_update(struct clock_state *st) {
	if (!st->timer_running)
		return false;
	if (now_ms() >= st->timer_end_ms) {
		st->timer_running = false;
		st->timer_remaining_ms = 0;
		st->timer_finished = true;
		start_ring(st, RING_TIMER, -1);
		return true;
	}
	return false;
}

static void sw_toggle(struct clock_state *st) {
	if (st->sw_running) {
		st->sw_acc_ms = sw_elapsed(st);
		st->sw_running = false;
	} else {
		st->sw_start_ms = now_ms();
		st->sw_running = true;
	}
}

static void sw_lap(struct clock_state *st) {
	if (!st->sw_running || st->n_laps >= PCLOCK_MAX_LAPS)
		return;
	int64_t e = sw_elapsed(st);
	int64_t prev = st->n_laps > 0 ? st->sw_lap_elapsed[st->n_laps - 1] : 0;
	st->sw_lap_elapsed[st->n_laps] = e;
	st->sw_lap_split[st->n_laps] = e - prev;
	st->n_laps++;
	st->sw_scroll = 0;
}

static void sw_reset(struct clock_state *st) {
	st->sw_running = false;
	st->sw_acc_ms = 0;
	st->n_laps = 0;
	st->sw_scroll = 0;
}

/* ------------------------------------------------------------ persistence */

static char *clock_state_path(void) {
	char *dir = polaris_state_dir();
	if (!dir)
		return NULL;
	char *path = path_join(dir, "clock.state");
	free(dir);
	return path;
}

static char *clock_window_path(void) {
	char *dir = polaris_state_dir();
	if (!dir)
		return NULL;
	char *path = path_join(dir, "clock.window");
	free(dir);
	return path;
}

/* Remembered normal window size (logical pixels); missing or invalid files
 * fall back to the configured default. Kept separate from clock.state so the
 * alarm/timer text format stays unchanged. */
static void load_window_size(int *w, int *h) {
	*w = 0;
	*h = 0;
	char *path = clock_window_path();
	if (!path)
		return;
	char *text = read_file(path, 128, NULL);
	free(path);
	if (!text)
		return;
	int ww = 0, hh = 0;
	if (sscanf(text, "%d %d", &ww, &hh) == 2 && ww > 0 && hh > 0) {
		if (ww < CLOCK_MIN_W) ww = CLOCK_MIN_W;
		if (hh < CLOCK_MIN_H) hh = CLOCK_MIN_H;
		if (ww > 16384) ww = 16384;
		if (hh > 16384) hh = 16384;
		*w = ww;
		*h = hh;
	}
	free(text);
}

static void save_window_size(int w, int h) {
	if (w < CLOCK_MIN_W) w = CLOCK_MIN_W;
	if (h < CLOCK_MIN_H) h = CLOCK_MIN_H;
	char *path = clock_window_path();
	if (!path)
		return;
	char buf[64];
	snprintf(buf, sizeof(buf), "%d %d\n", w, h);
	if (!write_file_atomic_str(path, buf))
		LOG_WARN("clock: cannot save window size to %s", path);
	free(path);
}

static void save_state(struct clock_state *st) {
	int secs = (st->timer_duration_ms + 999) / 1000;
	if (secs < PCLOCK_TIMER_MIN_S)
		secs = PCLOCK_TIMER_MIN_S;
	if (secs > PCLOCK_TIMER_MAX_S)
		secs = PCLOCK_TIMER_MAX_S;
	char buf[1024];
	if (!pclock_state_serialize(&st->alarms, st->tab, secs, buf, sizeof(buf)))
		return;
	char *path = clock_state_path();
	if (!path)
		return;
	if (!write_file_atomic_str(path, buf))
		LOG_WARN("clock: cannot save %s", path);
	free(path);
}

static void load_state(struct clock_state *st) {
	pclock_alarms_default(&st->alarms);
	st->timer_duration_ms = PCLOCK_TIMER_DEFAULT_S * 1000;
	st->timer_remaining_ms = st->timer_duration_ms;
	char *path = clock_state_path();
	if (!path)
		return;
	char *text = read_file(path, 64 * 1024, NULL);
	free(path);
	if (!text)
		return;
	struct pclock_alarms al;
	int tab = 0, timer = PCLOCK_TIMER_DEFAULT_S;
	if (pclock_state_parse(text, &al, &tab, &timer)) {
		st->alarms = al;
		st->tab = tab;
		st->timer_duration_ms = timer * 1000;
		st->timer_remaining_ms = st->timer_duration_ms;
	} else {
		LOG_WARN("clock: ignoring invalid clock.state (using defaults)");
	}
	free(text);
}

/* ------------------------------------------------------- live config watch */

/* Reloads the config when the compositor or Settings rewrites it, so palette,
 * font, reduced motion and clock_seconds changes apply to an open clock. */
static void reload_config(struct clock_state *st) {
	if (!st->cfg_dir)
		return;
	char *path = path_join(st->cfg_dir, "config");
	if (!path)
		return;
	struct pconfig cfg;
	pconfig_defaults(&cfg);
	pconfig_load(&cfg, path);
	free(path);
	st->config = cfg;
	ptheme_load_shell_config(&st->theme, &st->config);
	pconfig_parse_font(st->config.font, st->family, sizeof(st->family), &st->base_size);
	if (st->config.reduced_motion || !st->config.animations)
		st->flip_active = false;
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void cfg_event_cb(void *user) {
	struct clock_state *st = user;
	if (!st || st->cfg_inotify_fd < 0)
		return;
	char buf[4096];
	bool changed = false;
	for (;;) {
		ssize_t n = read(st->cfg_inotify_fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		for (ssize_t off = 0; off + (ssize_t)sizeof(struct inotify_event) <= n;) {
			const struct inotify_event *ev =
				(const struct inotify_event *)(buf + off);
			if (ev->len > 0 && strcmp(ev->name, "config") == 0)
				changed = true;
			off += (ssize_t)sizeof(struct inotify_event) + ev->len;
		}
	}
	if (changed)
		reload_config(st);
}

/* Watches the config directory (not the file) so atomic rewrites and renames
 * into place are noticed; the wakeup only happens when the config changes. */
static void config_watch_start(struct clock_state *st) {
	if (st->cfg_inotify_fd >= 0 || !st->cfg_dir)
		return;
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd < 0)
		return;
	int wd = inotify_add_watch(fd, st->cfg_dir,
		IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE);
	if (wd < 0) {
		mkdir_p(st->cfg_dir, 0700);
		wd = inotify_add_watch(fd, st->cfg_dir,
			IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE);
	}
	if (wd < 0) {
		close(fd);
		return;
	}
	st->cfg_inotify_fd = fd;
	if (st->app)
		pui_app_set_extra_fd(st->app, fd, cfg_event_cb, st);
}

static void config_watch_stop(struct clock_state *st) {
	if (st->cfg_inotify_fd >= 0)
		close(st->cfg_inotify_fd);
	st->cfg_inotify_fd = -1;
	free(st->cfg_dir);
	st->cfg_dir = NULL;
}

/* ------------------------------------------------------------ state publish */

static void publish_state(struct clock_state *st) {
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	char buf[2048];
	size_t off = 0;
	int n = snprintf(buf, sizeof(buf),
		"{\"version\":2,\"app\":\"polaris-clock\",\"time\":\"%02d:%02d:%02d\"",
		tmv.tm_hour, tmv.tm_min, tmv.tm_sec);
	if (n < 0 || (size_t)n >= sizeof(buf))
		return;
	off = (size_t)n;

	/* Backward-compatible primary alarm fields. */
	int now_secs = tmv.tm_hour * 3600 + tmv.tm_min * 60 + tmv.tm_sec;
	int next_i = pclock_alarms_next(&st->alarms, now_secs, NULL);
	int prim = next_i >= 0 ? next_i : (st->alarms.count > 0 ? 0 : -1);
	int ph = 0, pm = 0, ps = 0;
	if (prim >= 0) {
		ph = st->alarms.a[prim].h;
		pm = st->alarms.a[prim].m;
		ps = st->alarms.a[prim].s;
	}
	n = snprintf(buf + off, sizeof(buf) - off,
		",\"alarm\":\"%02d:%02d:%02d\",\"alarm_enabled\":%s,\"alarm_count\":%d,\"alarms\":[",
		ph, pm, ps, pclock_alarms_any_on(&st->alarms) ? "true" : "false",
		st->alarms.count);
	if (n < 0 || (size_t)n >= sizeof(buf) - off)
		return;
	off += (size_t)n;
	for (int i = 0; i < st->alarms.count; i++) {
		const struct pclock_alarm *a = &st->alarms.a[i];
		n = snprintf(buf + off, sizeof(buf) - off,
			"%s{\"time\":\"%02d:%02d:%02d\",\"enabled\":%s}",
			i ? "," : "", a->h, a->m, a->s, a->on ? "true" : "false");
		if (n < 0 || (size_t)n >= sizeof(buf) - off)
			return;
		off += (size_t)n;
	}

	const char *ring_kind = st->ring_kind == RING_ALARM ? "alarm"
		: (st->ring_kind == RING_TIMER ? "timer" : "");
	int64_t trem = timer_remaining_ms(st);
	int trem_s = trem > 0 ? (int)((trem + 999) / 1000) : 0;
	int64_t sw_ms = sw_elapsed(st);
	n = snprintf(buf + off, sizeof(buf) - off,
		"],\"ringing\":%s,\"ringing_kind\":\"%s\",\"tab\":\"%s\","
		"\"timer\":{\"duration\":%d,\"remaining\":%d,\"running\":%s,\"finished\":%s},"
		"\"stopwatch\":{\"elapsed_ms\":%lld,\"running\":%s,\"laps\":%d}}\n",
		st->ringing ? "true" : "false", ring_kind, tab_name(st->tab),
		st->timer_duration_ms / 1000, trem_s, st->timer_running ? "true" : "false",
		st->timer_finished ? "true" : "false",
		(long long)sw_ms, st->sw_running ? "true" : "false", st->n_laps);
	if (n < 0 || (size_t)n >= sizeof(buf) - off)
		return;
	off += (size_t)n;
	(void)off;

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

/* ------------------------------------------------------------ UI helpers */

static void add_hit(struct clock_state *st, int kind, int arg,
		double x, double y, double w, double h) {
	if (st->nhits >= (int)(sizeof(st->hits) / sizeof(st->hits[0])))
		return;
	struct clk_hit *hit = &st->hits[st->nhits++];
	hit->kind = kind;
	hit->arg = arg;
	hit->x = x;
	hit->y = y;
	hit->w = w;
	hit->h = h;
}

static const char *ui_font(const struct clock_state *st) {
	return st->config.font[0] ? st->config.font : "Sans 10";
}

static void draw_button(struct clock_state *st, cairo_t *cr, int kind, int arg,
		const char *label, double x, double y, double w, double h,
		int primary, bool enabled) {
	int idx = st->nhits;
	add_hit(st, kind, arg, x, y, w, h);
	bool hover = enabled && st->hover_hit == idx;
	double sc = st->sc;
	double rad = 9.0 * sc;
	uint32_t bgc, fgc;
	if (primary) {
		bgc = enabled ? st->theme.accent : st->theme.bg_alt;
		fgc = enabled ? ptheme_ink_on(bgc) : st->theme.fg_dim;
	} else {
		bgc = (hover && enabled) ? st->theme.accent : st->theme.bg_alt;
		fgc = (hover && enabled) ? ptheme_ink_on(st->theme.accent) : (enabled ? st->theme.fg : st->theme.fg_dim);
	}
	pui_rgba(cr, bgc);
	pui_rrect(cr, x, y, w, h, rad);
	cairo_fill(cr);
	if (!primary) {
		pui_rgba(cr, hover && enabled ? st->theme.accent : st->theme.border);
		cairo_set_line_width(cr, 1.0 * sc);
		pui_rrect(cr, x + 0.5 * sc, y + 0.5 * sc, w - sc, h - sc, rad);
		cairo_stroke(cr);
	}
	pui_draw_text(cr, ui_font(st), sc * 0.86, label, x, y, w, h, fgc, 1, true);
}

static double chip_width(double total_w, int n, double gap) {
	if (n <= 0)
		return 0;
	return (total_w - (n - 1) * gap) / n;
}

/* ------------------------------------------------------------ Clock tab */

static void flip_digits_from_hm(int hm, int out[4]) {
	if (hm < 0)
		hm = 0;
	int h = (hm / 60) % 24;
	int m = hm % 60;
	out[0] = h / 10;
	out[1] = h % 10;
	out[2] = m / 10;
	out[3] = m % 10;
}

static int flip_elapsed_ms(const struct clock_state *st) {
	if (!st->flip_active)
		return FLIP_DURATION_MS;
	int64_t el = now_ms() - st->flip_start_ms;
	if (el < 0)
		el = 0;
	if (el > FLIP_DURATION_MS)
		el = FLIP_DURATION_MS;
	return (int)el;
}

/* Notices wall-clock HH:MM changes. The first call only records the value so
 * the initial render never animates. Returns true when a flip just started. */
static bool flip_sync(struct clock_state *st, int hm, bool animate) {
	if (st->flip_last_hm == hm)
		return false;
	int oldd[4], newd[4];
	if (st->flip_last_hm < 0) {
		flip_digits_from_hm(hm, newd);
		for (int i = 0; i < 4; i++) {
			st->flip_old[i] = newd[i];
			st->flip_new[i] = newd[i];
		}
		st->flip_last_hm = hm;
		return false;
	}
	flip_digits_from_hm(st->flip_last_hm, oldd);
	flip_digits_from_hm(hm, newd);
	st->flip_last_hm = hm;
	bool changed = false;
	for (int i = 0; i < 4; i++) {
		if (oldd[i] != newd[i])
			changed = true;
	}
	if (!changed)
		return false;
	for (int i = 0; i < 4; i++) {
		st->flip_old[i] = oldd[i];
		st->flip_new[i] = animate ? newd[i] : oldd[i];
	}
	if (!animate) {
		st->flip_active = false;
		return false;
	}
	st->flip_start_ms = now_ms();
	st->flip_active = true;
	return true;
}

/* Draws one half of a digit in the full card box, clipped to top/bottom. */
static void draw_digit_half(cairo_t *cr, const char *digitfont, int digit,
		double x, double y, double w, double h, uint32_t color, bool top) {
	char txt[2] = { (char)('0' + digit), 0 };
	cairo_save(cr);
	cairo_rectangle(cr, x, top ? y : y + h / 2.0, w, h / 2.0);
	cairo_clip(cr);
	pui_draw_text(cr, digitfont, 1.0, txt, x, y, w, h, color, 1, false);
	cairo_restore(cr);
}

/* Old top half folding down toward the midline: vertical squash anchored at
 * the split, with the new digit's top half already showing behind it. */
static void draw_flap_top(cairo_t *cr, const char *digitfont, int digit,
		double x, double y, double w, double h, uint32_t color, double sy) {
	if (sy <= 0.002)
		return;
	if (sy > 1.0)
		sy = 1.0;
	char txt[2] = { (char)('0' + digit), 0 };
	double half = h / 2.0;
	double mid = y + half;
	cairo_save(cr);
	cairo_rectangle(cr, x, mid - half * sy, w, half * sy);
	cairo_clip(cr);
	cairo_translate(cr, 0, mid);
	cairo_scale(cr, 1.0, sy);
	cairo_translate(cr, 0, -mid);
	pui_draw_text(cr, digitfont, 1.0, txt, x, y, w, h, color, 1, false);
	cairo_restore(cr);
}

/* New bottom half unfolding downward from the midline over the old bottom. */
static void draw_flap_bottom(cairo_t *cr, const char *digitfont, int digit,
		double x, double y, double w, double h, uint32_t color, double sy) {
	if (sy <= 0.002)
		return;
	if (sy > 1.0)
		sy = 1.0;
	char txt[2] = { (char)('0' + digit), 0 };
	double half = h / 2.0;
	double mid = y + half;
	cairo_save(cr);
	cairo_rectangle(cr, x, mid, w, half * sy);
	cairo_clip(cr);
	cairo_translate(cr, 0, mid);
	cairo_scale(cr, 1.0, sy);
	cairo_translate(cr, 0, -mid);
	pui_draw_text(cr, digitfont, 1.0, txt, x, y, w, h, color, 1, false);
	cairo_restore(cr);
}

/* One split-flap card. ease runs 0..1 for the whole flip; a digit only moves
 * when it actually changed. */
static void draw_flip_card(struct clock_state *st, cairo_t *cr, double x,
		double y, double cw, double ch, int cur, int old, bool anim, double ease,
		const char *digitfont) {
	double sc = st->sc;
	double rad = 7.0 * sc;
	double mid = y + ch / 2.0;
	uint32_t fg = st->theme.fg;

	/* Card face: bg_alt with a subtle top highlight and bottom shade. */
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, x, y, cw, ch, rad);
	cairo_fill(cr);
	cairo_save(cr);
	pui_rrect(cr, x, y, cw, ch, rad);
	cairo_clip(cr);
	cairo_pattern_t *shade = cairo_pattern_create_linear(x, y, x, y + ch);
	if (shade) {
		cairo_pattern_add_color_stop_rgba(shade, 0.0, 1, 1, 1, 0.07);
		cairo_pattern_add_color_stop_rgba(shade, 0.46, 1, 1, 1, 0.0);
		cairo_pattern_add_color_stop_rgba(shade, 0.50, 0, 0, 0, 0.10);
		cairo_pattern_add_color_stop_rgba(shade, 1.0, 0, 0, 0, 0.03);
		cairo_set_source(cr, shade);
		cairo_paint(cr);
		cairo_pattern_destroy(shade);
	}
	cairo_restore(cr);

	bool moving = anim && old != cur;
	if (!moving) {
		draw_digit_half(cr, digitfont, cur, x, y, cw, ch, fg, true);
		draw_digit_half(cr, digitfont, cur, x, y, cw, ch, fg, false);
	} else if (ease < 0.5) {
		/* Folding half: the old top compresses onto the split while the new
		 * top half is revealed behind it; the bottom still shows the old digit. */
		double sy = 1.0 - ease * 2.0;
		draw_digit_half(cr, digitfont, cur, x, y, cw, ch, fg, true);
		draw_digit_half(cr, digitfont, old, x, y, cw, ch, fg, false);
		draw_flap_top(cr, digitfont, old, x, y, cw, ch, fg, sy);
	} else {
		/* Unfolding half: the new bottom unfolds from the split over the old. */
		double sy = (ease - 0.5) * 2.0;
		draw_digit_half(cr, digitfont, cur, x, y, cw, ch, fg, true);
		draw_digit_half(cr, digitfont, old, x, y, cw, ch, fg, false);
		draw_flap_bottom(cr, digitfont, cur, x, y, cw, ch, fg, sy);
	}

	/* Darker split line across the middle, then the hairline border. */
	pui_rgba(cr, blend_color(st->theme.bg_alt, 0x000000ff, 0.6));
	cairo_rectangle(cr, x, mid - 0.75 * sc, cw, 1.5 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, x + 0.5 * sc, y + 0.5 * sc, cw - sc, ch - sc, rad);
	cairo_stroke(cr);
}

static void draw_clock_tab(struct clock_state *st, cairo_t *cr, double w,
		double ct, double cb, double sc) {
	const char *font = ui_font(st);
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	double avail = cb - ct;
	double gap_date = 24.0 * sc;
	double r = 62.0 * sc;
	double block = 84.0 * sc + gap_date + 2.0 * r + 16.0 * sc + 20.0 * sc;
	double top = ct + ((avail > block) ? (avail - block) / 2.0 : 0.0);

	char datebuf[64];
	strftime(datebuf, sizeof(datebuf), "%A %d %B %Y", &tmv);

	/* Split-flap cards for HH:MM, colon between the pairs, seconds beside. */
	double card_w = 48.0 * sc;
	double card_h = 64.0 * sc;
	double pair_gap = 6.0 * sc;
	double colon_w = 26.0 * sc;
	double total_w = 4.0 * card_w + 2.0 * pair_gap + colon_w;
	double x0 = (w - total_w) / 2.0;
	double y0 = top;
	double colon_cx = x0 + 2.0 * card_w + pair_gap + colon_w / 2.0;

	char digitfont[160];
	snprintf(digitfont, sizeof(digitfont), "%s Bold %d", st->family,
		(int)lround(36.0 * sc));

	int cur[4] = { tmv.tm_hour / 10, tmv.tm_hour % 10,
		tmv.tm_min / 10, tmv.tm_min % 10 };
	int el = flip_elapsed_ms(st);
	bool anim = st->flip_active && el < FLIP_DURATION_MS && st->tab == TAB_CLOCK;
	double p = anim ? (double)el / (double)FLIP_DURATION_MS : 1.0;
	double ease = 1.0 - (1.0 - p) * (1.0 - p) * (1.0 - p);
	for (int i = 0; i < 4; i++) {
		double x = x0 + (double)i * (card_w + pair_gap) +
			(i >= 2 ? colon_w - pair_gap : 0.0);
		int shown = anim ? st->flip_new[i] : cur[i];
		int old = anim ? st->flip_old[i] : cur[i];
		draw_flip_card(st, cr, x, y0, card_w, card_h, shown, old, anim, ease,
			digitfont);
	}

	/* Colon between the hour and minute pairs. */
	pui_rgba(cr, st->theme.fg);
	cairo_new_path(cr);
	cairo_arc(cr, colon_cx, y0 + card_h / 2.0 - 9.0 * sc, 2.4 * sc, 0, 2.0 * CLOCK_PI);
	cairo_fill(cr);
	cairo_new_path(cr);
	cairo_arc(cr, colon_cx, y0 + card_h / 2.0 + 9.0 * sc, 2.4 * sc, 0, 2.0 * CLOCK_PI);
	cairo_fill(cr);

	/* Optional seconds chip right of the cards, bottom-aligned with them. */
	if (st->config.clock_seconds) {
		char secbuf[8];
		snprintf(secbuf, sizeof(secbuf), ":%02d", tmv.tm_sec);
		double sw = 34.0 * sc, sh = 24.0 * sc;
		double sx = x0 + total_w + 8.0 * sc;
		double sy = y0 + card_h - sh;
		double srad = 6.0 * sc;
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, sx, sy, sw, sh, srad);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.border);
		cairo_set_line_width(cr, 1.0 * sc);
		pui_rrect(cr, sx + 0.5 * sc, sy + 0.5 * sc, sw - sc, sh - sc, srad);
		cairo_stroke(cr);
		char secfont[160];
		snprintf(secfont, sizeof(secfont), "%s Bold %d", st->family,
			(int)lround(11.0 * sc));
		pui_draw_text(cr, secfont, 1.0, secbuf, sx, sy, sw, sh,
			st->theme.fg_dim, 1, false);
	}

	pui_draw_text(cr, font, sc * 0.95, datebuf, 0, top + 64.0 * sc, w, 20.0 * sc,
		st->theme.fg, 1, true);

	/* 24-hour day ring: progress, alarm markers, current-time knob. */
	double cx = w / 2.0;
	double ring_top = top + 84.0 * sc + gap_date;
	double cy = ring_top + r;
	int secs = tmv.tm_hour * 3600 + tmv.tm_min * 60 + tmv.tm_sec;
	double frac = (double)secs / 86400.0;
	double a0 = -CLOCK_PI / 2.0;

	cairo_save(cr);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	pui_rgba(cr, st->theme.bg_alt);
	cairo_set_line_width(cr, 7.0 * sc);
	cairo_new_path(cr);
	cairo_arc(cr, cx, cy, r, a0, a0 + 2.0 * CLOCK_PI);
	cairo_stroke(cr);
	if (frac > 0.0005) {
		pui_rgba(cr, st->theme.accent);
		cairo_set_line_width(cr, 7.0 * sc);
		cairo_new_path(cr);
		cairo_arc(cr, cx, cy, r, a0, a0 + 2.0 * CLOCK_PI * frac);
		cairo_stroke(cr);
	}
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_BUTT);
	for (int i = 0; i < st->alarms.count; i++) {
		const struct pclock_alarm *a = &st->alarms.a[i];
		double af = (double)pclock_alarm_secs(a) / 86400.0;
		double ang = a0 + 2.0 * CLOCK_PI * af;
		double mx = cx + cos(ang) * r;
		double my = cy + sin(ang) * r;
		pui_rgba(cr, st->theme.bg_alt);
		cairo_new_path(cr);
		cairo_arc(cr, mx, my, 5.5 * sc, 0, 2.0 * CLOCK_PI);
		cairo_fill(cr);
		pui_rgba(cr, a->on ? st->theme.accent : st->theme.fg_dim);
		cairo_new_path(cr);
		cairo_arc(cr, mx, my, 3.2 * sc, 0, 2.0 * CLOCK_PI);
		cairo_fill(cr);
	}
	{
		double ang = a0 + 2.0 * CLOCK_PI * frac;
		double kx = cx + cos(ang) * r;
		double ky = cy + sin(ang) * r;
		pui_rgba(cr, st->theme.bg);
		cairo_new_path(cr);
		cairo_arc(cr, kx, ky, 6.5 * sc, 0, 2.0 * CLOCK_PI);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.accent);
		cairo_new_path(cr);
		cairo_arc(cr, kx, ky, 4.5 * sc, 0, 2.0 * CLOCK_PI);
		cairo_fill(cr);
	}
	cairo_restore(cr);

	char pct[16];
	snprintf(pct, sizeof(pct), "%d%%", (int)(frac * 100.0 + 0.5));
	pui_draw_text(cr, font, sc * 1.35, pct, cx - 44.0 * sc, cy - 19.0 * sc,
		88.0 * sc, 24.0 * sc, st->theme.fg, 1, false);
	pui_draw_text(cr, font, sc * 0.72, "of day", cx - 44.0 * sc, cy + 4.0 * sc,
		88.0 * sc, 16.0 * sc, st->theme.fg_dim, 1, false);

	int delta = 0;
	int ni = pclock_alarms_next(&st->alarms, secs, &delta);
	char nextbuf[128];
	if (ni >= 0) {
		const struct pclock_alarm *a = &st->alarms.a[ni];
		char when[16];
		if (a->s)
			pclock_fmt_hms(a->h, a->m, a->s, when, sizeof(when));
		else
			snprintf(when, sizeof(when), "%02d:%02d", a->h, a->m);
		int dh = delta / 3600, dm = (delta % 3600) / 60;
		if (delta < 60)
			snprintf(nextbuf, sizeof(nextbuf), "Next alarm %s · in under a minute", when);
		else if (dh > 0)
			snprintf(nextbuf, sizeof(nextbuf), "Next alarm %s · in %dh %02dm", when, dh, dm);
		else
			snprintf(nextbuf, sizeof(nextbuf), "Next alarm %s · in %d min", when, dm);
	} else if (st->alarms.count == 0) {
		snprintf(nextbuf, sizeof(nextbuf), "No alarms — add one on the Alarms tab");
	} else if (pclock_alarms_any_on(&st->alarms)) {
		snprintf(nextbuf, sizeof(nextbuf), "No alarms on");
	} else {
		snprintf(nextbuf, sizeof(nextbuf), "All alarms off");
	}
	pui_draw_text(cr, font, sc * 0.82, nextbuf, 0, ring_top + 2.0 * r + 16.0 * sc, w, 20.0 * sc,
		ni >= 0 ? st->theme.accent : st->theme.fg_dim, 1, true);
}

/* ------------------------------------------------------------ Alarms tab */

static void draw_alarms_tab(struct clock_state *st, cairo_t *cr, double w,
		double ct, double cb, double sc, double pad) {
	const char *font = ui_font(st);
	double add_h = 34.0 * sc;
	double add_y = cb - add_h;
	double row_h = 44.0 * sc, gap = 6.0 * sc;
	double list_top = ct;
	double list_h = add_y - 8.0 * sc - list_top;
	int visible = (int)((list_h + gap) / (row_h + gap));
	if (visible < 1)
		visible = 1;
	if (visible > PCLOCK_MAX_ALARMS)
		visible = PCLOCK_MAX_ALARMS;

	if (st->alarm_sel >= st->alarms.count)
		st->alarm_sel = st->alarms.count - 1;
	if (st->alarm_sel < 0)
		st->alarm_sel = 0;
	int max_scroll = st->alarms.count > visible ? st->alarms.count - visible : 0;
	if (st->alarm_scroll > max_scroll)
		st->alarm_scroll = max_scroll;
	if (st->alarm_scroll < 0)
		st->alarm_scroll = 0;
	if (st->alarm_sel < st->alarm_scroll)
		st->alarm_scroll = st->alarm_sel;
	if (st->alarm_sel >= st->alarm_scroll + visible)
		st->alarm_scroll = st->alarm_sel - visible + 1;

	if (st->alarms.count == 0) {
		pui_draw_text(cr, font, sc * 1.25, "No alarms", pad, list_top + 26.0 * sc,
			w - 2.0 * pad, 26.0 * sc, st->theme.fg, 1, true);
		pui_draw_text(cr, font, sc * 0.85, "Press N or click Add alarm to create one",
			pad, list_top + 58.0 * sc, w - 2.0 * pad, 20.0 * sc,
			st->theme.fg_dim, 1, true);
	}

	for (int vi = 0; vi < visible; vi++) {
		int i = st->alarm_scroll + vi;
		if (i >= st->alarms.count)
			break;
		const struct pclock_alarm *a = &st->alarms.a[i];
		double rx = pad, rw = w - 2.0 * pad;
		double ry = list_top + (double)vi * (row_h + gap);
		int row_idx = st->nhits;
		add_hit(st, HIT_ALARM_ROW, i, rx, ry, rw, row_h);

		double del_size = 24.0 * sc;
		double del_x = rx + rw - 12.0 * sc - del_size;
		double del_y = ry + (row_h - del_size) / 2.0;
		int del_idx = st->nhits;
		add_hit(st, HIT_ALARM_DEL, i, del_x - 2.0 * sc, ry + (row_h - 32.0 * sc) / 2.0,
			del_size + 4.0 * sc, 32.0 * sc);
		double tw = 48.0 * sc, th = 24.0 * sc;
		double toggle_x = del_x - 8.0 * sc - tw;
		double toggle_y = ry + (row_h - th) / 2.0;
		int tog_idx = st->nhits;
		add_hit(st, HIT_ALARM_TOGGLE, i, toggle_x - 2.0 * sc, toggle_y - 4.0 * sc,
			tw + 4.0 * sc, th + 8.0 * sc);

		bool sel = (i == st->alarm_sel);
		bool hover_row = st->hover_hit == row_idx || st->hover_hit == tog_idx ||
			st->hover_hit == del_idx;
		double rad = 9.0 * sc;
		pui_rgba(cr, sel ? st->theme.selection : st->theme.bg_alt);
		pui_rrect(cr, rx, ry, rw, row_h, rad);
		cairo_fill(cr);
		pui_rgba(cr, sel || hover_row ? st->theme.accent : st->theme.border);
		cairo_set_line_width(cr, (sel ? 1.5 : 1.0) * sc);
		pui_rrect(cr, rx + 0.5 * sc, ry + 0.5 * sc, rw - sc, row_h - sc, rad);
		cairo_stroke(cr);

		char tbuf[16];
		if (a->s)
			pclock_fmt_hms(a->h, a->m, a->s, tbuf, sizeof(tbuf));
		else
			snprintf(tbuf, sizeof(tbuf), "%02d:%02d", a->h, a->m);
		char timefont[160];
		snprintf(timefont, sizeof(timefont), "%s Bold %d", st->family,
			(int)lround(16.0 * sc));
		pui_draw_text(cr, timefont, 1.0, tbuf, rx + 14.0 * sc, ry + 3.0 * sc,
			160.0 * sc, 26.0 * sc, a->on ? st->theme.fg : st->theme.fg_dim, 0, false);
		pui_draw_text(cr, font, sc * 0.68, "Daily", rx + 14.0 * sc, ry + 27.0 * sc,
			160.0 * sc, 14.0 * sc, st->theme.fg_dim, 0, false);

		/* ON/OFF pill. */
		bool tog_hover = st->hover_hit == tog_idx;
		pui_rgba(cr, a->on ? st->theme.accent : st->theme.bg);
		pui_rrect(cr, toggle_x, toggle_y, tw, th, th / 2.0);
		cairo_fill(cr);
		if (!a->on) {
			pui_rgba(cr, tog_hover ? st->theme.accent : st->theme.border);
			cairo_set_line_width(cr, 1.0 * sc);
			pui_rrect(cr, toggle_x + 0.5 * sc, toggle_y + 0.5 * sc, tw - sc,
				th - sc, th / 2.0);
			cairo_stroke(cr);
		}
		double knob_r = 8.0 * sc;
		double knob_cx = a->on ? toggle_x + tw - th / 2.0 : toggle_x + th / 2.0;
		pui_rgba(cr, a->on ? ptheme_ink_on(st->theme.accent) : st->theme.fg_dim);
		cairo_new_path(cr);
		cairo_arc(cr, knob_cx, toggle_y + th / 2.0, knob_r, 0, 2.0 * CLOCK_PI);
		cairo_fill(cr);
		pui_draw_text(cr, font, sc * 0.62, a->on ? "ON" : "OFF",
			a->on ? toggle_x + 5.0 * sc : toggle_x + th - 3.0 * sc,
			toggle_y, a->on ? th : tw - th + 2.0 * sc, th,
			a->on ? ptheme_ink_on(st->theme.accent) : st->theme.fg_dim, 1, false);

		/* Delete cross. */
		pui_draw_text(cr, font, sc * 1.1, "\xc3\x97", del_x, del_y, del_size, del_size,
			st->hover_hit == del_idx ? st->theme.urgent : st->theme.fg_dim, 1, false);
	}

	char addlabel[64];
	if (st->alarms.count >= PCLOCK_MAX_ALARMS)
		snprintf(addlabel, sizeof(addlabel), "Alarm limit reached (%d)", PCLOCK_MAX_ALARMS);
	else if (st->alarms.count == 0)
		snprintf(addlabel, sizeof(addlabel), "+ Add alarm");
	else
		snprintf(addlabel, sizeof(addlabel), "+ Add alarm  (%d/%d)",
			st->alarms.count, PCLOCK_MAX_ALARMS);
	draw_button(st, cr, HIT_ALARM_ADD, 0, addlabel, pad, add_y, w - 2.0 * pad,
		add_h, 0, st->alarms.count < PCLOCK_MAX_ALARMS);
}

/* ------------------------------------------------------------ Timer tab */

static void draw_timer_tab(struct clock_state *st, cairo_t *cr, double w,
		double ct, double cb, double sc, double pad) {
	static const int presets[] = { 60, 300, 600, 900, 1500, 1800 };
	static const char *plabels[] = { "1m", "5m", "10m", "15m", "25m", "30m" };
	const char *font = ui_font(st);
	double avail = cb - ct;
	double block = 214.0 * sc;
	double top = ct + ((avail > block + 24.0 * sc) ? 16.0 * sc : 0.0);

	int64_t rem = timer_remaining_ms(st);
	char tbuf[32];
	pclock_fmt_timer(rem, tbuf, sizeof(tbuf));
	char bigfont[160];
	snprintf(bigfont, sizeof(bigfont), "%s Bold %d", st->family,
		(int)lround(38.0 * sc));
	pui_draw_text(cr, bigfont, 1.0, tbuf, 0, top, w, 64.0 * sc,
		st->timer_finished ? st->theme.urgent : st->theme.fg, 1, true);

	/* Progress bar. */
	double bar_x = pad + 34.0 * sc;
	double bar_w = w - 2.0 * bar_x;
	double bar_y = top + 78.0 * sc;
	double bar_h = 8.0 * sc;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, bar_x, bar_y, bar_w, bar_h, bar_h / 2.0);
	cairo_fill(cr);
	double frac = 0.0;
	if (st->timer_duration_ms > 0) {
		frac = 1.0 - (double)rem / (double)st->timer_duration_ms;
		if (frac < 0)
			frac = 0;
		if (frac > 1)
			frac = 1;
	}
	if (frac > 0.002) {
		pui_rgba(cr, st->timer_finished ? st->theme.urgent : st->theme.accent);
		pui_rrect(cr, bar_x, bar_y, bar_w * frac, bar_h, bar_h / 2.0);
		cairo_fill(cr);
	}

	const char *status;
	uint32_t scol;
	if (st->timer_finished) {
		status = "Time's up — dismiss the banner to stop the alarm";
		scol = st->theme.urgent;
	} else if (st->timer_running) {
		status = "Running · Space to pause";
		scol = st->theme.accent;
	} else if (timer_paused(st)) {
		status = "Paused · Space to resume";
		scol = st->theme.fg;
	} else {
		status = "Ready · Space to start";
		scol = st->theme.fg_dim;
	}
	pui_draw_text(cr, font, sc * 0.82, status, pad, top + 92.0 * sc,
		w - 2.0 * pad, 20.0 * sc, scol, 1, true);

	/* Preset chips. */
	double gap = 6.0 * sc;
	double inner_w = w - 2.0 * pad;
	double cw = chip_width(inner_w, 6, gap);
	double py = top + 122.0 * sc;
	double ph = 30.0 * sc;
	for (int i = 0; i < 6; i++) {
		double x = pad + (double)i * (cw + gap);
		bool active = st->timer_duration_ms == presets[i] * 1000;
		draw_button(st, cr, HIT_TIMER_PRESET, presets[i], plabels[i], x, py, cw, ph,
			active, !st->timer_running);
	}

	/* Action buttons. */
	double by = top + 164.0 * sc;
	double bh = 38.0 * sc;
	double bgap = 8.0 * sc;
	double bw = chip_width(inner_w, 4, bgap);
	const char *primary_label;
	if (st->timer_running)
		primary_label = "Pause";
	else if (st->timer_finished)
		primary_label = "Restart";
	else if (timer_paused(st))
		primary_label = "Resume";
	else
		primary_label = "Start";
	int64_t dur_ms = st->timer_duration_ms;
	draw_button(st, cr, HIT_TIMER_START, 0, primary_label, pad, by, bw, bh, 1, true);
	draw_button(st, cr, HIT_TIMER_RESET, 0, "Reset", pad + (bw + bgap), by, bw, bh, 0,
		!st->timer_running && (st->timer_finished || rem != dur_ms));
	draw_button(st, cr, HIT_TIMER_MINUS, -60, "− 1 min", pad + 2.0 * (bw + bgap), by,
		bw, bh, 0, !st->timer_running);
	draw_button(st, cr, HIT_TIMER_PLUS, 60, "+ 1 min", pad + 3.0 * (bw + bgap), by,
		bw, bh, 0, !st->timer_running);
}

/* ------------------------------------------------------------ Stopwatch tab */

static int sw_visible_for_height(double h, double sc) {
	double ct = 82.0 * sc;
	double cb = h - 36.0 * sc;
	double list_top = ct + 136.0 * sc;
	double lap_h = cb - list_top;
	double row_h = 26.0 * sc, gap = 3.0 * sc;
	int vis = (int)((lap_h + gap) / (row_h + gap));
	if (vis < 1)
		vis = 1;
	if (vis > PCLOCK_MAX_LAPS)
		vis = PCLOCK_MAX_LAPS;
	return vis;
}

static void draw_stopwatch_tab(struct clock_state *st, cairo_t *cr, double w,
		double ct, double cb, double sc, double pad) {
	const char *font = ui_font(st);
	int64_t elapsed = sw_elapsed(st);
	char tbuf[32];
	pclock_fmt_stopwatch(elapsed, tbuf, sizeof(tbuf));
	char bigfont[160];
	snprintf(bigfont, sizeof(bigfont), "%s Bold %d", st->family,
		(int)lround(36.0 * sc));
	pui_draw_text(cr, bigfont, 1.0, tbuf, 0, ct + 10.0 * sc, w, 62.0 * sc,
		st->theme.fg, 1, true);

	double inner_w = w - 2.0 * pad;
	double bgap = 8.0 * sc;
	double bw = chip_width(inner_w, 3, bgap);
	double by = ct + 82.0 * sc;
	double bh = 38.0 * sc;
	bool has_run = elapsed > 0 || st->n_laps > 0;
	draw_button(st, cr, HIT_SW_PRIMARY, 0, st->sw_running ? "Stop" : "Start",
		pad, by, bw, bh, 1, true);
	draw_button(st, cr, HIT_SW_LAP, 0, "Lap", pad + (bw + bgap), by, bw, bh, 0,
		st->sw_running);
	draw_button(st, cr, HIT_SW_RESET, 0, "Reset", pad + 2.0 * (bw + bgap), by, bw, bh,
		0, has_run);

	double list_top = ct + 136.0 * sc;
	double list_h = cb - list_top;
	double row_h = 26.0 * sc, gap = 3.0 * sc;
	int visible = (int)((list_h + gap) / (row_h + gap));
	if (visible < 1)
		visible = 1;
	if (visible > PCLOCK_MAX_LAPS)
		visible = PCLOCK_MAX_LAPS;
	int max_scroll = st->n_laps > visible ? st->n_laps - visible : 0;
	if (st->sw_scroll > max_scroll)
		st->sw_scroll = max_scroll;
	if (st->sw_scroll < 0)
		st->sw_scroll = 0;

	if (st->n_laps == 0) {
		pui_draw_text(cr, font, sc * 0.82,
			"No laps yet — Lap records a split while running",
			pad, list_top + 8.0 * sc, w - 2.0 * pad, 22.0 * sc,
			st->theme.fg_dim, 1, true);
		return;
	}
	int start = st->n_laps - visible - st->sw_scroll;
	if (start < 0)
		start = 0;
	for (int vi = 0; vi < visible; vi++) {
		int i = start + vi;
		if (i >= st->n_laps)
			break;
		double ry = list_top + (double)vi * (row_h + gap);
		double rx = pad, rw = w - 2.0 * pad;
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, rx, ry, rw, row_h, 6.0 * sc);
		cairo_fill(cr);
		char idx[16];
		snprintf(idx, sizeof(idx), "#%02d", i + 1);
		pui_draw_text(cr, font, sc * 0.82, idx, rx + 10.0 * sc, ry, 46.0 * sc,
			row_h, st->theme.fg_dim, 0, false);
		char lap[32];
		pclock_fmt_stopwatch(st->sw_lap_elapsed[i], lap, sizeof(lap));
		pui_draw_text(cr, font, sc * 0.86, lap, rx + 58.0 * sc, ry, 170.0 * sc,
			row_h, st->theme.fg, 0, false);
		char split[40];
		char sfmt[32];
		pclock_fmt_stopwatch(st->sw_lap_split[i], sfmt, sizeof(sfmt));
		snprintf(split, sizeof(split), "+%s", sfmt);
		pui_draw_text(cr, font, sc * 0.82, split, rx + rw - 10.0 * sc - 150.0 * sc,
			ry, 150.0 * sc, row_h, st->theme.fg_dim, 2, false);
	}
}

/* ------------------------------------------------------------ draw */

static void draw_clock(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct clock_state *st = user;
	if (width <= 0 || height <= 0)
		return;
	st->win_w = width;
	st->win_h = height;
	st->sc = clock_scale(st);
	st->nhits = 0;
	double sc = st->sc;
	double w = width, h = height;
	const char *font = ui_font(st);
	double pad = 18.0 * sc;

	/* Polaris Shell card background (independent shell glass settings). */
	struct pshell_style shell_style;
	pshell_style_resolve_config(&shell_style, &st->config, 0.74);
	if (shell_style.glass)
		pui_glass_sync(&st->glass, "polaris-clock", false);
	double radius = 12.0 * sc;
	double pulse = 0.0;
	if (st->ringing)
		pulse = 0.5 + 0.5 * sin((double)(now_ms() % 1000) / 1000.0 * 2.0 * CLOCK_PI * 1.5);
	cairo_save(cr);
	pui_rrect(cr, 0, 0, w, h, radius);
	cairo_clip(cr);
	pshell_style_fill_water(&shell_style, &st->glass.g, cr, st->glass.x, st->glass.y, 1.0,
		st->theme.bg, st->glass.have_rect, &st->config, &st->theme,
		pshell_flow_time(&st->config));
	cairo_restore(cr);
	pui_rgba(cr, st->ringing ? blend_color(st->theme.border, st->theme.urgent, 0.4 + 0.6 * pulse)
		: st->theme.border);
	cairo_set_line_width(cr, (st->ringing ? 1.8 : 1.0) * sc);
	pui_rrect(cr, 0.5 * sc, 0.5 * sc, w - sc, h - sc, radius);
	cairo_stroke(cr);

	/* Tabs. */
	static const char *tab_labels[TAB_COUNT] = { "Clock", "Alarms", "Timer", "Stopwatch" };
	const char *header = (st->tab >= 0 && st->tab < TAB_COUNT) ? tab_labels[st->tab] : "Clock";

	/* Header: title follows the active tab. */
	pui_draw_text(cr, font, sc * 1.25, header, pad, 9.0 * sc,
		w - 2.0 * pad, 26.0 * sc, st->theme.fg, 0, true);
	double ty = 41.0 * sc, th = 28.0 * sc;
	double tgap = 6.0 * sc;
	double cw = chip_width(w - 2.0 * pad, TAB_COUNT, tgap);
	for (int i = 0; i < TAB_COUNT; i++) {
		double x = pad + (double)i * (cw + tgap);
		int idx = st->nhits;
		add_hit(st, HIT_TAB, i, x, ty, cw, th);
		bool active = st->tab == i;
		bool hover = st->hover_hit == idx;
		double trad = th / 2.0;
		if (active)
			pui_rgba(cr, st->theme.accent);
		else
			pui_rgba(cr, hover ? st->theme.selection : st->theme.bg_alt);
		pui_rrect(cr, x, ty, cw, th, trad);
		cairo_fill(cr);
		if (!active) {
			pui_rgba(cr, hover ? st->theme.accent : st->theme.border);
			cairo_set_line_width(cr, 1.0 * sc);
			pui_rrect(cr, x + 0.5 * sc, ty + 0.5 * sc, cw - sc, th - sc, trad);
			cairo_stroke(cr);
		}
		pui_draw_text(cr, font, sc * 0.82, tab_labels[i], x, ty, cw, th,
			active ? ptheme_ink_on(st->theme.accent) : (hover ? st->theme.fg : st->theme.fg_dim),
			1, true);
	}

	double ct = 82.0 * sc;
	double cb = h - 36.0 * sc;

	/* Ringing banner (always on top, dismiss with Space/Enter/Esc/click). */
	if (st->ringing) {
		double bh = 30.0 * sc;
		pui_rgba(cr, blend_color(st->theme.urgent, st->theme.bg, pulse * 0.3));
		pui_rrect(cr, pad, ct, w - 2.0 * pad, bh, 8.0 * sc);
		cairo_fill(cr);
		char btxt[128];
		if (st->ring_kind == RING_ALARM && st->ring_alarm >= 0 &&
				st->ring_alarm < st->alarms.count) {
			const struct pclock_alarm *a = &st->alarms.a[st->ring_alarm];
			char t[16];
			pclock_fmt_hms(a->h, a->m, a->s, t, sizeof(t));
			if (a->s)
				snprintf(btxt, sizeof(btxt), "ALARM %s — Space or click to dismiss", t);
			else
				snprintf(btxt, sizeof(btxt), "ALARM %02d:%02d — Space or click to dismiss",
					a->h, a->m);
		} else if (st->ring_kind == RING_TIMER) {
			snprintf(btxt, sizeof(btxt), "TIMER FINISHED — Space or click to dismiss");
		} else {
			snprintf(btxt, sizeof(btxt), "ALARM — Space or click to dismiss");
		}
		pui_draw_text(cr, font, sc * 0.86, btxt, pad, ct, w - 2.0 * pad, bh,
			st->theme.bg, 1, true);
		ct += bh + 8.0 * sc;
	}

	switch (st->tab) {
	case TAB_ALARMS:
		draw_alarms_tab(st, cr, w, ct, cb, sc, pad);
		break;
	case TAB_TIMER:
		draw_timer_tab(st, cr, w, ct, cb, sc, pad);
		break;
	case TAB_STOPWATCH:
		draw_stopwatch_tab(st, cr, w, ct, cb, sc, pad);
		break;
	case TAB_CLOCK:
	default:
		draw_clock_tab(st, cr, w, ct, cb, sc);
		break;
	}

	/* Footer hints. */
	const char *hint;
	switch (st->tab) {
	case TAB_ALARMS:
		hint = st->ringing ? "Space / Esc dismiss   Ctrl+Q close"
			: "Space on/off   ←→ ±5 min (Shift ±1)   N add   Del remove   Esc close";
		break;
	case TAB_TIMER:
		hint = st->ringing ? "Space / Esc dismiss   Ctrl+Q close"
			: "Space start/pause   R reset   ←→ ±1 min   Tab tabs   Esc close";
		break;
	case TAB_STOPWATCH:
		hint = st->ringing ? "Space / Esc dismiss   Ctrl+Q close"
			: "Space start/stop   L lap   R reset   ↑↓ scroll laps   Tab tabs";
		break;
	case TAB_CLOCK:
	default:
		hint = st->ringing ? "Space / Esc dismiss   Ctrl+Q close"
			: "1–4 or Tab switch tabs   Esc close   Ctrl+Q quit";
		break;
	}
	pui_draw_text(cr, font, sc * 0.76, hint, pad, h - 32.0 * sc,
		w - 2.0 * pad, 22.0 * sc, st->theme.fg_dim, 0, true);
}

/* ------------------------------------------------------------ actions */

static int hit_at(const struct clock_state *st, double px, double py) {
	for (int i = st->nhits - 1; i >= 0; i--) {
		const struct clk_hit *h = &st->hits[i];
		if (px >= h->x && px < h->x + h->w && py >= h->y && py < h->y + h->h)
			return i;
	}
	return -1;
}

static void add_alarm_ui(struct clock_state *st) {
	if (st->alarms.count >= PCLOCK_MAX_ALARMS)
		return;
	/* New alarm: next full hour, switched on so it is immediately useful. */
	time_t now = time(NULL);
	struct tm tmv;
	localtime_r(&now, &tmv);
	int idx = pclock_alarms_add(&st->alarms, (tmv.tm_hour + 1) % 24, 0, 0, true);
	if (idx < 0)
		return;
	st->alarm_sel = idx;
	save_state(st);
}

static void remove_alarm_ui(struct clock_state *st, int idx) {
	if (!pclock_alarms_remove(&st->alarms, idx))
		return;
	if (st->alarm_sel >= st->alarms.count)
		st->alarm_sel = st->alarms.count - 1;
	if (st->alarm_sel < 0)
		st->alarm_sel = 0;
	save_state(st);
}

static void set_sel_alarm_adjusted(struct clock_state *st, int step_secs) {
	if (st->alarm_sel < 0 || st->alarm_sel >= st->alarms.count)
		return;
	pclock_alarm_adjust(&st->alarms.a[st->alarm_sel], step_secs);
	save_state(st);
}

static void set_tab(struct clock_state *st, int tab) {
	if (tab < 0 || tab >= TAB_COUNT)
		return;
	if (st->tab == tab)
		return;
	st->tab = tab;
	st->hover_hit = -1;
	save_state(st);
}

static bool alarm_ring_check(struct clock_state *st, const struct tm *tmv) {
	int now_secs = tmv->tm_hour * 3600 + tmv->tm_min * 60 + tmv->tm_sec;
	/* Window of seconds since the previous tick, so an alarm still fires if a
	 * loaded machine stalls across its exact second. Large gaps (clock jump,
	 * resume) only consider the current second. */
	int elapsed = 1;
	if (st->ringing) {
		st->last_check_secs = now_secs;
		return false;
	}
	if (st->last_check_secs >= 0) {
		elapsed = (now_secs - st->last_check_secs + 86400) % 86400;
		if (elapsed == 0)
			return false;
		if (elapsed > 120)
			elapsed = 1;
	}
	st->last_check_secs = now_secs;
	time_t wall = time(NULL);
	for (int i = 0; i < st->alarms.count; i++) {
		const struct pclock_alarm *a = &st->alarms.a[i];
		if (!a->on)
			continue;
		int d = (now_secs - pclock_alarm_secs(a) + 86400) % 86400;
		if (d >= elapsed)
			continue;
		if (st->last_fired[i] > 0 && (long long)wall - st->last_fired[i] < 60)
			continue;
		st->last_fired[i] = (long long)wall;
		start_ring(st, RING_ALARM, i);
		return true;
	}
	return false;
}

/* ------------------------------------------------------------ input */

static void pointer_motion_cb(struct pui_app *app, double x, double y, void *user) {
	struct clock_state *st = user;
	int idx = hit_at(st, x, y);
	if (idx != st->hover_hit) {
		st->hover_hit = idx;
		pui_app_request_redraw(app);
	}
}

static void pointer_leave_cb(struct pui_app *app, void *user) {
	struct clock_state *st = user;
	if (st->hover_hit != -1) {
		st->hover_hit = -1;
		pui_app_request_redraw(app);
	}
}

static void pointer_button_cb(struct pui_app *app, double x, double y, uint32_t button,
		bool pressed, void *user) {
	struct clock_state *st = user;
	if (!pressed || button != BTN_LEFT)
		return;
	if (st->ringing) {
		dismiss_ring(st);
		publish_state(st);
		pui_app_request_redraw(app);
		return;
	}
	int idx = hit_at(st, x, y);
	if (idx < 0)
		return;
	const struct clk_hit *h = &st->hits[idx];
	switch (h->kind) {
	case HIT_TAB:
		set_tab(st, h->arg);
		break;
	case HIT_ALARM_ROW:
		st->alarm_sel = h->arg;
		break;
	case HIT_ALARM_TOGGLE:
		if (h->arg >= 0 && h->arg < st->alarms.count) {
			st->alarm_sel = h->arg;
			st->alarms.a[h->arg].on = !st->alarms.a[h->arg].on;
			save_state(st);
		}
		break;
	case HIT_ALARM_DEL:
		remove_alarm_ui(st, h->arg);
		break;
	case HIT_ALARM_ADD:
		add_alarm_ui(st);
		break;
	case HIT_TIMER_PRESET:
		if (!st->timer_running) {
			timer_set_duration_ms(st, (int64_t)h->arg * 1000);
			save_state(st);
		}
		break;
	case HIT_TIMER_START:
		timer_start_pause(st);
		break;
	case HIT_TIMER_RESET:
		timer_reset(st);
		break;
	case HIT_TIMER_MINUS:
	case HIT_TIMER_PLUS:
		if (!st->timer_running) {
			timer_set_duration_ms(st, (int64_t)st->timer_duration_ms +
				(h->kind == HIT_TIMER_PLUS ? 60000 : -60000));
			save_state(st);
		}
		break;
	case HIT_SW_PRIMARY:
		sw_toggle(st);
		break;
	case HIT_SW_LAP:
		sw_lap(st);
		break;
	case HIT_SW_RESET:
		sw_reset(st);
		break;
	default:
		break;
	}
	publish_state(st);
	pui_app_request_redraw(app);
}

static void pointer_axis_cb(struct pui_app *app, double x, double y, uint32_t axis,
		double value, void *user) {
	(void)x;
	(void)y;
	struct clock_state *st = user;
	if (axis != 0 || value == 0.0 || st->ringing)
		return;
	if (st->tab == TAB_ALARMS) {
		if (value > 0) {
			if (st->alarm_sel > 0)
				st->alarm_sel--;
		} else if (st->alarm_sel + 1 < st->alarms.count) {
			st->alarm_sel++;
		}
		pui_app_request_redraw(app);
	} else if (st->tab == TAB_STOPWATCH) {
		int vis = sw_visible_for_height((double)pui_app_height(app), st->sc);
		int max_scroll = st->n_laps > vis ? st->n_laps - vis : 0;
		if (value > 0) {
			if (st->sw_scroll < max_scroll)
				st->sw_scroll++;
		} else if (st->sw_scroll > 0) {
			st->sw_scroll--;
		}
		pui_app_request_redraw(app);
	}
}

static void key_cb(struct pui_app *app, xkb_keysym_t sym, const char *text, uint32_t mods,
		bool pressed, void *user) {
	(void)text;
	struct clock_state *st = user;
	if (!pressed)
		return;
	bool shift = (mods & 1u) != 0;              /* Shift is modifier index 0 */
	bool ctrl = (mods & (1u << 2)) != 0;        /* Control is modifier index 2 */
	bool alt = (mods & (1u << 3)) != 0;         /* Alt is modifier index 3 */
	if (ctrl && (sym == XKB_KEY_q || sym == XKB_KEY_Q)) {
		pui_app_quit(app);
		return;
	}
	if (alt)
		return;
	if (st->ringing) {
		if (sym == XKB_KEY_Escape || sym == XKB_KEY_space ||
				sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			dismiss_ring(st);
			publish_state(st);
			pui_app_request_redraw(app);
		}
		return;
	}
	if (sym == XKB_KEY_Escape) {
		pui_app_quit(app);
		return;
	}
	if (sym >= XKB_KEY_1 && sym <= XKB_KEY_4) {
		set_tab(st, (int)(sym - XKB_KEY_1));
		publish_state(st);
		pui_app_request_redraw(app);
		return;
	}
	if (sym == XKB_KEY_Tab || sym == XKB_KEY_ISO_Left_Tab) {
		int dir = (sym == XKB_KEY_ISO_Left_Tab || shift) ? -1 : 1;
		set_tab(st, (st->tab + dir + TAB_COUNT) % TAB_COUNT);
		publish_state(st);
		pui_app_request_redraw(app);
		return;
	}

	bool handled = true;
	switch (st->tab) {
	case TAB_ALARMS:
		if (sym == XKB_KEY_Up) {
			if (st->alarm_sel > 0)
				st->alarm_sel--;
		} else if (sym == XKB_KEY_Down) {
			if (st->alarm_sel + 1 < st->alarms.count)
				st->alarm_sel++;
		} else if (sym == XKB_KEY_space || sym == XKB_KEY_Return ||
				sym == XKB_KEY_KP_Enter) {
			if (st->alarm_sel >= 0 && st->alarm_sel < st->alarms.count) {
				st->alarms.a[st->alarm_sel].on = !st->alarms.a[st->alarm_sel].on;
				save_state(st);
			}
		} else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
			int step = shift ? 60 : 300;
			set_sel_alarm_adjusted(st, sym == XKB_KEY_Left ? -step : step);
		} else if (sym == XKB_KEY_n || sym == XKB_KEY_N || sym == XKB_KEY_Insert) {
			add_alarm_ui(st);
		} else if (sym == XKB_KEY_Delete || sym == XKB_KEY_BackSpace) {
			remove_alarm_ui(st, st->alarm_sel);
		} else {
			handled = false;
		}
		break;
	case TAB_TIMER:
		if (sym == XKB_KEY_space || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			timer_start_pause(st);
		} else if (sym == XKB_KEY_r || sym == XKB_KEY_R) {
			timer_reset(st);
		} else if (sym == XKB_KEY_Left || sym == XKB_KEY_Right) {
			if (!st->timer_running) {
				int step = shift ? 10 : 60;
				timer_set_duration_ms(st, (int64_t)st->timer_duration_ms +
					(sym == XKB_KEY_Left ? -step : step) * 1000);
				save_state(st);
			}
		} else {
			handled = false;
		}
		break;
	case TAB_STOPWATCH:
		if (sym == XKB_KEY_space || sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			sw_toggle(st);
		} else if (sym == XKB_KEY_l || sym == XKB_KEY_L) {
			sw_lap(st);
		} else if (sym == XKB_KEY_r || sym == XKB_KEY_R) {
			sw_reset(st);
		} else if (sym == XKB_KEY_Up || sym == XKB_KEY_Down) {
			int vis = sw_visible_for_height((double)pui_app_height(app), st->sc);
			int max_scroll = st->n_laps > vis ? st->n_laps - vis : 0;
			if (sym == XKB_KEY_Up) {
				if (st->sw_scroll < max_scroll)
					st->sw_scroll++;
			} else if (st->sw_scroll > 0) {
				st->sw_scroll--;
			}
		} else {
			handled = false;
		}
		break;
	case TAB_CLOCK:
	default:
		handled = false;
		break;
	}
	if (!handled)
		return;
	publish_state(st);
	pui_app_request_redraw(app);
}

static void configure_cb(struct pui_app *app, int width, int height, void *user) {
	struct clock_state *st = user;
	st->win_w = width;
	st->win_h = height;
	st->sc = clock_scale(st);
	/* Remember the normal size only; maximizing or fullscreening must not
	 * overwrite the size to restore later. Saves are debounced by the loop. */
	if (!pui_app_maximized(app) && !pui_app_fullscreen(app) &&
			(width != st->save_w || height != st->save_h)) {
		st->save_w = width;
		st->save_h = height;
		st->win_save_w = width;
		st->win_save_h = height;
		st->win_save_at = now_ms() + 350;
		st->win_save_pending = true;
	}
	pui_app_request_redraw(app);
}

static void closed_cb(struct pui_app *app, void *user) {
	(void)app;
	(void)user;
}

static const struct pui_callbacks clock_callbacks = {
	.draw = draw_clock,
	.key = key_cb,
	.pointer_motion = pointer_motion_cb,
	.pointer_button = pointer_button_cb,
	.pointer_axis = pointer_axis_cb,
	.pointer_leave = pointer_leave_cb,
	.configure = configure_cb,
	.closed = closed_cb,
};

/* ------------------------------------------------------------ main */

static bool parse_alarm_arg(const char *s, int *h, int *m, int *sec) {
	return pclock_parse_hms(s, h, m, sec);
}

static void usage(void) {
	printf("Usage: polaris-clock [options]\n"
		"  --alarm HH:MM[:SS]   add an enabled alarm at this time (not saved to disk)\n"
		"  --timer SECONDS      set the timer duration (not saved to disk)\n"
		"  --timer-run          start the timer immediately\n"
		"  --no-window          run without a Wayland window (clock/alarm daemon)\n"
		"  --ring-now           start ringing immediately (test / manual alarm)\n"
		"  --version            print version\n"
		"  --help               show this help\n"
		"\n"
		"Alarms are off by default. State is kept in\n"
		"$XDG_STATE_HOME/polaris/clock.state and published to\n"
		"$XDG_CACHE_HOME/polaris/clock.json. No system timers or alarms are created.\n");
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
	st->last_check_secs = -1;
	st->ring_alarm = -1;
	st->flip_last_hm = -1;
	st->cfg_inotify_fd = -1;
	for (int i = 0; i < PCLOCK_MAX_ALARMS; i++)
		st->last_fired[i] = -1;
	bool ring_now = false;
	bool timer_run = false;
	int cli_alarm_count = 0;
	int cli_alarms[PCLOCK_MAX_ALARMS][3];
	int cli_timer_secs = -1;

	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0 || strcmp(argv[i], "-h") == 0) {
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
		} else if (strcmp(argv[i], "--timer-run") == 0) {
			timer_run = true;
		} else if (strcmp(argv[i], "--alarm") == 0 && i + 1 < argc) {
			int h = 0, m = 0, s = 0;
			if (!parse_alarm_arg(argv[++i], &h, &m, &s)) {
				fprintf(stderr, "polaris-clock: invalid alarm time (use HH:MM[:SS])\n");
				free(st);
				return 2;
			}
			if (cli_alarm_count >= PCLOCK_MAX_ALARMS) {
				fprintf(stderr, "polaris-clock: too many --alarm options\n");
				free(st);
				return 2;
			}
			cli_alarms[cli_alarm_count][0] = h;
			cli_alarms[cli_alarm_count][1] = m;
			cli_alarms[cli_alarm_count][2] = s;
			cli_alarm_count++;
		} else if (strcmp(argv[i], "--timer") == 0 && i + 1 < argc) {
			const char *arg = argv[++i];
			char *end = NULL;
			long v = strtol(arg, &end, 10);
			if (!end || *end != 0 || v < 1 || v > PCLOCK_TIMER_MAX_S) {
				fprintf(stderr, "polaris-clock: invalid timer duration (1..%d seconds)\n",
					PCLOCK_TIMER_MAX_S);
				free(st);
				return 2;
			}
			cli_timer_secs = (int)v;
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
	st->cfg_dir = cdir; /* kept for live config reload; freed in config_watch_stop */
	ptheme_load_shell_config(&st->theme, &st->config);
	st->sc = clamp_scale(st->config.ui_scale);
	st->base_sc = st->sc;
	pconfig_parse_font(st->config.font, st->family, sizeof(st->family), &st->base_size);

	load_state(st);
	for (int i = 0; i < cli_alarm_count; i++) {
		if (pclock_alarms_add(&st->alarms, cli_alarms[i][0], cli_alarms[i][1],
				cli_alarms[i][2], true) < 0)
			LOG_WARN("clock: alarm list full; ignoring --alarm");
	}
	if (cli_timer_secs > 0) {
		st->timer_duration_ms = cli_timer_secs * 1000;
		st->timer_remaining_ms = st->timer_duration_ms;
		st->timer_finished = false;
	}

	find_player(st->player, sizeof(st->player));
	if (!alarm_wav_ensure(st->wav_path, sizeof(st->wav_path)))
		LOG_WARN("clock: cannot prepare alarm sound");
	if (!st->player[0])
		LOG_WARN("clock: no audio player found (pw-play/paplay/aplay)");

	if (timer_run) {
		st->timer_end_ms = now_ms() + st->timer_remaining_ms;
		st->timer_running = true;
		st->timer_finished = false;
	}

	if (!st->no_window) {
		int saved_w = 0, saved_h = 0;
		load_window_size(&saved_w, &saved_h);
		st->pref_w = saved_w > 0 ? saved_w : (int)lround(CLOCK_WINDOW_W * st->base_sc);
		st->pref_h = saved_h > 0 ? saved_h : (int)lround(CLOCK_WINDOW_H * st->base_sc);
		st->save_w = st->pref_w;
		st->save_h = st->pref_h;
		st->app = pui_app_create("polaris-clock", "Polaris Clock", st->pref_w,
			st->pref_h, &clock_callbacks, st);
		if (!st->app) {
			LOG_ERR("polaris-clock: cannot create Wayland window");
			config_watch_stop(st);
			free(st);
			return 1;
		}
		pui_app_set_min_size(st->app, CLOCK_MIN_W, CLOCK_MIN_H);
		config_watch_start(st);
		pui_app_request_redraw(st->app);
	}
	if (ring_now) {
		int idx = -1;
		for (int i = 0; i < st->alarms.count; i++) {
			if (st->alarms.a[i].on) {
				idx = i;
				break;
			}
		}
		if (idx < 0 && st->alarms.count > 0)
			idx = 0;
		start_ring(st, RING_ALARM, idx);
	}

	publish_state(st);

	int exit_code = 0;
	int64_t last_frame_ms = 0;
	bool last_ringing = st->ringing;
	while (!g_stop && (!st->app || !pui_app_should_quit(st->app))) {
		int64_t nowm = now_ms();
		time_t wall = time(NULL);
		struct tm tmv;
		localtime_r(&wall, &tmv);
		bool sec_changed = false;
		if (tmv.tm_sec != st->last_sec) {
			st->last_sec = tmv.tm_sec;
			sec_changed = true;
		}
		/* The window is visible only when it exists and is not suspended
		 * (minimized). While hidden we keep alarms/timers running but skip
		 * repaints and flip animation entirely. */
		bool visible = st->app && !pui_app_suspended(st->app);
		bool animate = visible && st->tab == TAB_CLOCK &&
			st->config.animations && !st->config.reduced_motion;
		bool seconds_tick = visible && st->config.clock_seconds;
		bool any_alarm = pclock_alarms_any_on(&st->alarms);

		/* Split-flap clock: animate minute (and hour) changes on the Clock
		 * tab; unchanged digits stay put. Reduced motion switches instantly. */
		int hm = tmv.tm_hour * 60 + tmv.tm_min;
		bool flip_started = flip_sync(st, hm, animate);
		bool flip_finished = false;
		if (st->flip_active && (nowm - st->flip_start_ms >= FLIP_DURATION_MS ||
				!animate)) {
			st->flip_active = false;
			flip_finished = true;
		}
		bool fired = alarm_ring_check(st, &tmv);
		bool tfinished = timer_update(st);
		bool was_ringing = st->ringing;
		ring_tick(st);
		/* Publish once a second while the seconds are on screen, a timer or
		 * stopwatch runs, or alarms are armed; otherwise only on changes. */
		bool publish_tick = sec_changed && (seconds_tick || st->timer_running ||
			st->sw_running || (visible && any_alarm));
		if (publish_tick || fired || tfinished)
			publish_state(st);
		if (!st->ringing && was_ringing)
			publish_state(st);

		/* Decide whether this tick needs a repaint and how long we can sleep. */
		bool redraw = visible && (sec_changed || fired || tfinished || flip_started ||
			flip_finished || (st->ringing != last_ringing));
		if (st->flip_active && visible && nowm - last_frame_ms >= FLIP_FRAME_MS)
			redraw = true;
		if (st->tab == TAB_STOPWATCH && st->sw_running && visible &&
				nowm - last_frame_ms >= 40)
			redraw = true;
		if (st->ringing && nowm - last_frame_ms >= 80)
			redraw = true;
		if (visible && pshell_flow_animating(&st->config) &&
				nowm - last_frame_ms >= PSHELL_FLOW_FRAME_MS)
			redraw = true;
		if (redraw && st->app) {
			pui_app_request_redraw(st->app);
			last_frame_ms = nowm;
		}
		last_ringing = st->ringing;

		int timeout = 1000;
		if (st->flip_active && visible) {
			timeout = FLIP_FRAME_MS;
		} else if (st->ringing) {
			timeout = 80;
		} else if (st->timer_running) {
			timeout = 100;
		} else if (st->tab == TAB_STOPWATCH && st->sw_running && visible) {
			timeout = 40;
		} else if (seconds_tick || any_alarm) {
			/* Tick each second for the seconds chip or second-precision
			 * alarms. */
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			int ms = (int)((1000 - ts.tv_nsec / 1000000) % 1000);
			timeout = ms + 5;
			if (timeout < 10)
				timeout = 10;
			if (timeout > 1000)
				timeout = 1000;
		} else {
			/* Seconds hidden (or window minimized/suspended): sleep until
			 * just after the next wall-clock minute. */
			struct timespec ts;
			clock_gettime(CLOCK_REALTIME, &ts);
			int ms = 60000 - (int)(ts.tv_sec % 60) * 1000 -
				(int)(ts.tv_nsec / 1000000);
			timeout = ms + 5;
			if (timeout < 10)
				timeout = 10;
			if (timeout > 60000)
				timeout = 60000;
		}
		if (visible && pshell_flow_animating(&st->config) &&
				timeout > PSHELL_FLOW_FRAME_MS)
			timeout = PSHELL_FLOW_FRAME_MS;
		if (st->win_save_pending) {
			int64_t left = st->win_save_at - nowm;
			if (left <= 0) {
				save_window_size(st->win_save_w, st->win_save_h);
				st->win_save_pending = false;
			} else {
				int wait_ms = left > 1000 ? 1000 : (int)left;
				if (timeout > wait_ms)
					timeout = wait_ms;
			}
		}
		if (st->app) {
			if (pui_app_iterate(st->app, timeout) < 0)
				break;
		} else {
			sleep_ms(timeout > 200 ? 200 : timeout);
		}
	}
	if (st->win_save_pending) {
		save_window_size(st->win_save_w, st->win_save_h);
		st->win_save_pending = false;
	}
	dismiss_ring(st);
	publish_state(st);
	if (st->app)
		pui_app_destroy(st->app);
	config_watch_stop(st);
	pui_glass_free(&st->glass);
	if (exit_code < 0)
		exit_code = 1;
	free(st);
	return exit_code;
}
