#include "server.h"
#include "util.h"
#include "log.h"
#include "shellstyle.h"

#include <cairo/cairo.h>
#include <dirent.h>
#include <drm_fourcc.h>
#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <pango/pangocairo.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <unistd.h>
#include <wlr/interfaces/wlr_buffer.h>
#include <scenefx/types/wlr_scene.h>
#include <xkbcommon/xkbcommon-keysyms.h>

/* Volume and brightness media-key handling with a small on-screen display.
 * Audio uses wpctl (PipeWire) or pactl (PulseAudio) if available; backlight uses
 * logind's Session.SetBrightness or a sysfs fallback when allowed. Tests point
 * POLARIS_SYSFS at a fake tree (which also keeps logind out of the loop) and
 * put a fake wpctl first in PATH. */

#define OSD_VOLUME_STEP 5
#define OSD_BRIGHTNESS_STEP 5
#define OSD_TIMEOUT_MS 1500
#define OSD_WIDTH 208.0
#define OSD_HEIGHT 48.0
#define OSD_PI 3.14159265358979323846
#define OSD_PI_2 1.57079632679489661923

struct soft_buffer {
	struct wlr_buffer base;
	unsigned char *data;
	size_t stride;
	int width, height;
};

static void soft_buffer_destroy(struct wlr_buffer *buf) {
	struct soft_buffer *sb = wl_container_of(buf, sb, base);
	free(sb->data);
	free(sb);
}

static bool soft_buffer_begin_access(struct wlr_buffer *buf, uint32_t flags,
	void **data, uint32_t *format, size_t *stride) {
	(void)flags;
	struct soft_buffer *sb = wl_container_of(buf, sb, base);
	*data = sb->data;
	*format = DRM_FORMAT_ARGB8888;
	*stride = sb->stride;
	return true;
}

static void soft_buffer_end_access(struct wlr_buffer *buf) {
	(void)buf;
}

static const struct wlr_buffer_impl soft_buffer_impl = {
	.destroy = soft_buffer_destroy,
	.begin_data_ptr_access = soft_buffer_begin_access,
	.end_data_ptr_access = soft_buffer_end_access,
};

static struct soft_buffer *soft_buffer_create(int w, int h) {
	if (w < 1)
		w = 1;
	if (h < 1)
		h = 1;
	if (w > 4096)
		w = 4096;
	if (h > 4096)
		h = 4096;
	struct soft_buffer *sb = xcalloc(1, sizeof(*sb));
	sb->stride = (size_t)w * 4;
	sb->data = xcalloc((size_t)h, sb->stride);
	sb->width = w;
	sb->height = h;
	wlr_buffer_init(&sb->base, &soft_buffer_impl, w, h);
	return sb;
}

static int64_t mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static double ui_scale(const struct polaris_server *s) {
	double sc = s ? s->config.ui_scale : 1.0;
	if (sc < 0.75)
		sc = 0.75;
	if (sc > 2.0)
		sc = 2.0;
	return sc;
}

static void set_source_hex(cairo_t *cr, uint32_t color, double alpha) {
	double r = 0, g = 0, b = 0, a = 1;
	ptheme_rgba(color, &r, &g, &b, &a);
	cairo_set_source_rgba(cr, r, g, b, a * alpha);
}

static void rounded_rect(cairo_t *cr, double x, double y, double w, double h, double r) {
	if (r > w / 2.0)
		r = w / 2.0;
	if (r > h / 2.0)
		r = h / 2.0;
	cairo_new_sub_path(cr);
	cairo_arc(cr, x + w - r, y + r, r, -OSD_PI_2, 0);
	cairo_arc(cr, x + w - r, y + h - r, r, 0, OSD_PI_2);
	cairo_arc(cr, x + r, y + h - r, r, OSD_PI_2, OSD_PI);
	cairo_arc(cr, x + r, y + r, r, OSD_PI, 3.0 * OSD_PI_2);
	cairo_close_path(cr);
}

/* ------------------------------------------------------------------ command capture */

static bool run_capture(char *const argv[], char *out, size_t cap, int timeout_ms) {
	if (out && cap > 0)
		out[0] = 0;
	if (!argv || !argv[0] || !out || cap == 0)
		return false;
	int pipefd[2];
	if (pipe(pipefd) < 0)
		return false;
	pid_t pid = fork();
	if (pid < 0) {
		close(pipefd[0]);
		close(pipefd[1]);
		return false;
	}
	if (pid == 0) {
		close(pipefd[0]);
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		dup2(pipefd[1], STDOUT_FILENO);
		if (pipefd[1] > 2)
			close(pipefd[1]);
		server_close_extra_fds();
		/* Do not leak the event loop's signal mask/dispositions into the helper. */
		signal(SIGPIPE, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pipefd[1]);
	size_t len = 0;
	int64_t deadline = mono_ms() + (timeout_ms < 0 ? 0 : timeout_ms);
	struct pollfd pfd = { .fd = pipefd[0], .events = POLLIN, .revents = 0 };
	for (;;) {
		int64_t remain = deadline - mono_ms();
		if (remain <= 0)
			break;
		int pr = poll(&pfd, 1, (int)remain);
		if (pr < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		if (pr == 0)
			break;
		if (pfd.revents & (POLLIN | POLLHUP)) {
			char chunk[512];
			ssize_t n = read(pipefd[0], chunk, sizeof(chunk));
			if (n <= 0)
				break;
			if (len + 1 < cap) {
				size_t take = (size_t)n;
				if (len + take >= cap)
					take = cap - 1 - len;
				memcpy(out + len, chunk, take);
				len += take;
			}
			if (len + 1 >= cap)
				break;
		} else {
			break;
		}
	}
	close(pipefd[0]);
	int status = 0;
	bool exited = false;
	for (int i = 0; i < 20; i++) {
		pid_t w = waitpid(pid, &status, WNOHANG);
		if (w == pid) {
			exited = true;
			break;
		}
		if (w < 0)
			break;
		struct timespec ts = { .tv_sec = 0, .tv_nsec = 1000000L };
		nanosleep(&ts, NULL);
	}
	if (!exited) {
		kill(pid, SIGKILL);
		waitpid(pid, &status, 0);
		return false;
	}
	while (len > 0 && (out[len - 1] == '\n' || out[len - 1] == '\r' || out[len - 1] == ' '))
		len--;
	out[len] = 0;
	return WIFEXITED(status) && WEXITSTATUS(status) == 0;
}

/* ------------------------------------------------------------------ audio */

enum audio_backend {
	AUDIO_NONE = 0,
	AUDIO_WPCTL,
	AUDIO_PACTL,
};

static int clamp_int(int v, int lo, int hi) {
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static bool volume_read(int *pct, bool *muted, enum audio_backend *backend) {
	char out[512];
	char *argv_wp[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
	if (run_capture(argv_wp, out, sizeof(out), 400)) {
		char *vp = strstr(out, "Volume:");
		if (vp) {
			double v = strtod(vp + 7, NULL);
			if (v < 0)
				v = 0;
			if (v > 1)
				v = 1;
			*pct = clamp_int((int)lround(v * 100.0), 0, 100);
			*muted = strstr(out, "MUTED") != NULL;
			*backend = AUDIO_WPCTL;
			return true;
		}
	}
	char *argv_pa[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
	if (run_capture(argv_pa, out, sizeof(out), 400)) {
		char *pctp = strchr(out, '%');
		if (pctp) {
			char *d = pctp;
			while (d > out && d[-1] >= '0' && d[-1] <= '9')
				d--;
			int pv = atoi(d);
			*pct = clamp_int(pv, 0, 100);
			bool m = false;
			char out2[128];
			char *argv_mute[] = { "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL };
			if (run_capture(argv_mute, out2, sizeof(out2), 400))
				m = strstr(out2, "yes") != NULL;
			*muted = m;
			*backend = AUDIO_PACTL;
			return true;
		}
	}
	*backend = AUDIO_NONE;
	return false;
}

static bool volume_write_level(enum audio_backend backend, int pct) {
	char out[128];
	if (backend == AUDIO_WPCTL) {
		char val[32];
		snprintf(val, sizeof(val), "%.2f", pct / 100.0);
		char *argv[] = { "wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", val, NULL };
		return run_capture(argv, out, sizeof(out), 400);
	}
	if (backend == AUDIO_PACTL) {
		char val[32];
		snprintf(val, sizeof(val), "%d%%", pct);
		char *argv[] = { "pactl", "set-sink-volume", "@DEFAULT_SINK@", val, NULL };
		return run_capture(argv, out, sizeof(out), 400);
	}
	return false;
}

static bool volume_write_mute(enum audio_backend backend, bool muted) {
	char out[128];
	if (backend == AUDIO_WPCTL) {
		char *argv[] = { "wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@", muted ? "1" : "0", NULL };
		return run_capture(argv, out, sizeof(out), 400);
	}
	if (backend == AUDIO_PACTL) {
		char *argv[] = { "pactl", "set-sink-mute", "@DEFAULT_SINK@", muted ? "1" : "0", NULL };
		return run_capture(argv, out, sizeof(out), 400);
	}
	return false;
}

/* ------------------------------------------------------------------ async audio */

/* Media keys must never block the compositor. Backend commands run in a small
 * child process watched by the event loop; key presses that arrive while a
 * command is in flight are coalesced into req_* and applied as soon as the
 * backend state is known. The OSD and cached state update immediately so the
 * feedback feels instant even if PipeWire/PulseAudio is slow to answer. */

enum audio_stage {
	AUDIO_STAGE_IDLE = 0,
	AUDIO_STAGE_READ_WPCTL,
	AUDIO_STAGE_READ_PACTL_VOL,
	AUDIO_STAGE_READ_PACTL_MUTE,
	AUDIO_STAGE_WRITE,
};

static void audio_cleanup(struct osd_state *o) {
	if (o->audio_fd_src) {
		wl_event_source_remove(o->audio_fd_src);
		o->audio_fd_src = NULL;
	}
	if (o->audio_timer) {
		wl_event_source_remove(o->audio_timer);
		o->audio_timer = NULL;
	}
	if (o->audio_fd >= 0) {
		close(o->audio_fd);
		o->audio_fd = -1;
	}
	o->audio_pid = 0;
}

static void show_volume(struct polaris_server *s, int pct, bool muted);
static void audio_stage_done(struct polaris_server *s);
static void audio_start_read(struct polaris_server *s);
static void audio_commit(struct polaris_server *s, bool from_read, int pct_in, bool muted_in);
static void audio_write_next(struct polaris_server *s);

static void audio_job_end(struct polaris_server *s, bool eof) {
	(void)eof;
	struct osd_state *o = &s->osd;
	audio_cleanup(o);
	if (o->audio_outlen >= sizeof(o->audio_out))
		o->audio_outlen = sizeof(o->audio_out) - 1;
	o->audio_out[o->audio_outlen] = 0;
	audio_stage_done(s);
}

static int audio_fd_cb(int fd, uint32_t mask, void *data) {
	struct polaris_server *s = data;
	struct osd_state *o = &s->osd;
	if (!s || !o)
		return 0;
	if (mask & WL_EVENT_READABLE) {
		for (;;) {
			char chunk[128];
			ssize_t n = read(fd, chunk, sizeof(chunk));
			if (n > 0) {
				if (o->audio_outlen + 1 < sizeof(o->audio_out)) {
					size_t space = sizeof(o->audio_out) - 1 - o->audio_outlen;
					size_t take = (size_t)n < space ? (size_t)n : space;
					memcpy(o->audio_out + o->audio_outlen, chunk, take);
					o->audio_outlen += take;
				}
				continue;
			}
			if (n == 0) {
				audio_job_end(s, true);
				return 0;
			}
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				break;
			audio_job_end(s, false);
			return 0;
		}
	}
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR))
		audio_job_end(s, false);
	return 0;
}

static int audio_timeout_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct osd_state *o = &s->osd;
	if (o->audio_stage == AUDIO_STAGE_IDLE)
		return 0;
	if (o->audio_pid > 0) {
		kill(o->audio_pid, SIGKILL);
		o->audio_pid = 0;
	}
	audio_job_end(s, false);
	return 0;
}

static bool audio_spawn(struct polaris_server *s, char *const argv[], int stage) {
	struct osd_state *o = &s->osd;
	if (!s || !s->loop || !argv || !argv[0] || o->audio_fd >= 0 || o->audio_fd_src)
		return false;
	int pfd[2];
	if (pipe(pfd) < 0)
		return false;
	(void)set_cloexec(pfd[0]);
	(void)set_cloexec(pfd[1]);
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return false;
	}
	if (pid == 0) {
		close(pfd[0]);
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		dup2(pfd[1], STDOUT_FILENO);
		if (pfd[1] > 2)
			close(pfd[1]);
		server_close_extra_fds();
		signal(SIGPIPE, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		execvp(argv[0], argv);
		_exit(127);
	}
	close(pfd[1]);
	(void)set_nonblock(pfd[0]);
	o->audio_fd = pfd[0];
	o->audio_pid = pid;
	o->audio_outlen = 0;
	o->audio_out[0] = 0;
	o->audio_stage = stage;
	o->audio_fd_src = wl_event_loop_add_fd(s->loop, pfd[0], WL_EVENT_READABLE,
		audio_fd_cb, s);
	o->audio_timer = wl_event_loop_add_timer(s->loop, audio_timeout_cb, s);
	if (!o->audio_fd_src || !o->audio_timer) {
		audio_cleanup(o);
		o->audio_stage = AUDIO_STAGE_IDLE;
		return false;
	}
	wl_event_source_timer_update(o->audio_timer, 700);
	return true;
}

static bool audio_parse_wpctl(const char *out, int *pct, bool *muted) {
	if (!out || !pct || !muted)
		return false;
	const char *vp = strstr(out, "Volume:");
	if (!vp)
		return false;
	double v = strtod(vp + 7, NULL);
	if (v < 0)
		v = 0;
	if (v > 1)
		v = 1;
	*pct = clamp_int((int)lround(v * 100.0), 0, 100);
	*muted = strstr(out, "MUTED") != NULL;
	return true;
}

static bool audio_parse_pactl_vol(const char *out, int *pct) {
	if (!out || !pct)
		return false;
	const char *pctp = strchr(out, '%');
	if (!pctp)
		return false;
	const char *d = pctp;
	while (d > out && d[-1] >= '0' && d[-1] <= '9')
		d--;
	*pct = clamp_int(atoi(d), 0, 100);
	return true;
}

static void audio_no_backend(struct polaris_server *s) {
	struct osd_state *o = &s->osd;
	o->audio_stage = AUDIO_STAGE_IDLE;
	o->req_delta = 0;
	o->req_set_valid = false;
	o->req_mute = false;
	o->need_level_write = false;
	o->need_mute_write = false;
	LOG_DEBUG("volume: no audio backend available");
}

static void audio_start_read(struct polaris_server *s) {
	struct osd_state *o = &s->osd;
	if (o->audio_stage != AUDIO_STAGE_IDLE || o->audio_fd >= 0)
		return;
	char *wp[] = { "wpctl", "get-volume", "@DEFAULT_AUDIO_SINK@", NULL };
	if (audio_spawn(s, wp, AUDIO_STAGE_READ_WPCTL))
		return;
	char *pa[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
	if (audio_spawn(s, pa, AUDIO_STAGE_READ_PACTL_VOL))
		return;
	audio_no_backend(s);
}

static void audio_write_next(struct polaris_server *s) {
	struct osd_state *o = &s->osd;
	o->audio_stage = AUDIO_STAGE_IDLE;
	while (o->need_level_write || o->need_mute_write) {
		char val[32];
		bool spawned = false;
		if (o->need_level_write) {
			o->need_level_write = false;
			if (o->audio_backend == AUDIO_WPCTL) {
				snprintf(val, sizeof(val), "%.2f", o->target_pct / 100.0);
				char *a[] = { "wpctl", "set-volume", "@DEFAULT_AUDIO_SINK@", val, NULL };
				spawned = audio_spawn(s, a, AUDIO_STAGE_WRITE);
			} else if (o->audio_backend == AUDIO_PACTL) {
				snprintf(val, sizeof(val), "%d%%", o->target_pct);
				char *a[] = { "pactl", "set-sink-volume", "@DEFAULT_SINK@", val, NULL };
				spawned = audio_spawn(s, a, AUDIO_STAGE_WRITE);
			}
			if (spawned)
				return;
			continue;
		}
		if (o->need_mute_write) {
			o->need_mute_write = false;
			if (o->audio_backend == AUDIO_WPCTL) {
				char *a[] = { "wpctl", "set-mute", "@DEFAULT_AUDIO_SINK@",
					o->target_muted ? "1" : "0", NULL };
				spawned = audio_spawn(s, a, AUDIO_STAGE_WRITE);
			} else if (o->audio_backend == AUDIO_PACTL) {
				char *a[] = { "pactl", "set-sink-mute", "@DEFAULT_SINK@",
					o->target_muted ? "1" : "0", NULL };
				spawned = audio_spawn(s, a, AUDIO_STAGE_WRITE);
			}
			if (spawned)
				return;
		}
	}
	o->audio_stage = AUDIO_STAGE_IDLE;
	if (o->req_delta != 0 || o->req_set_valid || o->req_mute)
		audio_commit(s, false, 0, false);
}

static void audio_commit(struct polaris_server *s, bool from_read, int pct_in, bool muted_in) {
	struct osd_state *o = &s->osd;
	int base_pct = from_read ? pct_in : o->volume_pct;
	bool base_muted = from_read ? muted_in : o->volume_muted;
	int delta = o->req_delta;
	bool have_set = o->req_set_valid;
	int setv = o->req_set;
	bool mtoggle = o->req_mute;
	o->req_delta = 0;
	o->req_set = 0;
	o->req_set_valid = false;
	o->req_mute = false;

	int new_pct = base_pct;
	bool new_muted = base_muted;
	bool level_needed = false, mute_needed = false;
	if (have_set) {
		if (setv != base_pct) {
			new_pct = setv;
			level_needed = true;
		}
	} else {
		if (delta != 0) {
			int target = clamp_int(base_pct + delta * OSD_VOLUME_STEP, 0, 100);
			if (target != base_pct) {
				new_pct = target;
				level_needed = true;
			}
			if (base_muted) {
				new_muted = false;
				mute_needed = true;
			}
		}
		if (mtoggle) {
			new_muted = !new_muted;
			mute_needed = true;
		}
	}
	o->target_pct = new_pct;
	o->target_muted = new_muted;
	o->need_level_write = level_needed;
	o->need_mute_write = mute_needed;
	o->audio_stage = AUDIO_STAGE_IDLE;
	show_volume(s, new_pct, new_muted);
	if (level_needed || mute_needed)
		audio_write_next(s);
}

static void audio_stage_done(struct polaris_server *s) {
	struct osd_state *o = &s->osd;
	int stage = o->audio_stage;
	o->audio_stage = AUDIO_STAGE_IDLE;
	if (stage == AUDIO_STAGE_READ_WPCTL) {
		int pct = 0;
		bool muted = false;
		if (audio_parse_wpctl(o->audio_out, &pct, &muted)) {
			o->audio_backend = AUDIO_WPCTL;
			audio_commit(s, true, pct, muted);
			return;
		}
		char *a[] = { "pactl", "get-sink-volume", "@DEFAULT_SINK@", NULL };
		if (!audio_spawn(s, a, AUDIO_STAGE_READ_PACTL_VOL))
			audio_no_backend(s);
		return;
	}
	if (stage == AUDIO_STAGE_READ_PACTL_VOL) {
		int pct = 0;
		if (!audio_parse_pactl_vol(o->audio_out, &pct)) {
			audio_no_backend(s);
			return;
		}
		o->audio_read_pct = pct;
		char *a[] = { "pactl", "get-sink-mute", "@DEFAULT_SINK@", NULL };
		if (!audio_spawn(s, a, AUDIO_STAGE_READ_PACTL_MUTE)) {
			o->audio_backend = AUDIO_PACTL;
			audio_commit(s, true, o->audio_read_pct, false);
		}
		return;
	}
	if (stage == AUDIO_STAGE_READ_PACTL_MUTE) {
		bool muted = strstr(o->audio_out, "yes") != NULL;
		o->audio_backend = AUDIO_PACTL;
		audio_commit(s, true, o->audio_read_pct, muted);
		return;
	}
	if (stage == AUDIO_STAGE_WRITE) {
		if (o->need_level_write || o->need_mute_write) {
			audio_write_next(s);
			return;
		}
		if (o->req_delta != 0 || o->req_set_valid || o->req_mute)
			audio_commit(s, false, 0, false);
	}
}

static void audio_optimistic_show(struct polaris_server *s) {
	struct osd_state *o = &s->osd;
	if (!o->volume_known)
		return;
	int pct = o->volume_pct;
	bool muted = o->volume_muted;
	if (o->req_set_valid) {
		pct = o->req_set;
	} else if (o->req_delta != 0) {
		pct = clamp_int(pct + o->req_delta * OSD_VOLUME_STEP, 0, 100);
		if (muted)
			muted = false;
	}
	if (o->req_mute)
		muted = !muted;
	osd_show_volume(s, pct, muted);
}

static void audio_request(struct polaris_server *s, int delta, bool have_set, int set_pct,
		bool mute_toggle) {
	struct osd_state *o = &s->osd;
	if (have_set) {
		o->req_set = clamp_int(set_pct, 0, 100);
		o->req_set_valid = true;
		o->req_delta = 0;
	} else if (delta != 0 && !o->req_set_valid) {
		o->req_delta += delta;
	}
	if (mute_toggle)
		o->req_mute = !o->req_mute;
	audio_optimistic_show(s);
	if (o->audio_stage == AUDIO_STAGE_IDLE && o->audio_fd < 0)
		audio_start_read(s);
}

static void volume_step_async(struct polaris_server *s, int delta) {
	if (!s || delta == 0)
		return;
	audio_request(s, delta, false, 0, false);
}

static void volume_mute_async(struct polaris_server *s) {
	if (!s)
		return;
	audio_request(s, 0, false, 0, true);
}

static void show_volume(struct polaris_server *s, int pct, bool muted) {
	s->osd.volume_known = true;
	s->osd.volume_pct = pct;
	s->osd.volume_muted = muted;
	LOG_INFO("volume %d%%%s", pct, muted ? " muted" : "");
	osd_show_volume(s, pct, muted);
}

bool osd_volume_step(struct polaris_server *s, int delta) {
	if (!s || delta == 0)
		return false;
	int pct = 0;
	bool muted = false;
	enum audio_backend backend = AUDIO_NONE;
	if (!volume_read(&pct, &muted, &backend)) {
		LOG_DEBUG("volume: no audio backend available");
		return false;
	}
	int target = clamp_int(pct + (delta > 0 ? OSD_VOLUME_STEP : -OSD_VOLUME_STEP), 0, 100);
	bool ok = true;
	if (target != pct)
		ok = volume_write_level(backend, target);
	if (ok && muted)
		ok = volume_write_mute(backend, false);
	if (!ok) {
		LOG_DEBUG("volume: backend command failed");
		return false;
	}
	show_volume(s, target, false);
	return true;
}

bool osd_volume_set(struct polaris_server *s, int percent) {
	if (!s || percent < 0 || percent > 100)
		return false;
	int pct = 0;
	bool muted = false;
	enum audio_backend backend = AUDIO_NONE;
	if (!volume_read(&pct, &muted, &backend)) {
		LOG_DEBUG("volume: no audio backend available");
		return false;
	}
	bool ok = true;
	if (percent != pct)
		ok = volume_write_level(backend, percent);
	if (!ok) {
		LOG_DEBUG("volume: backend command failed");
		return false;
	}
	show_volume(s, percent, muted);
	return true;
}

bool osd_volume_mute(struct polaris_server *s) {
	if (!s)
		return false;
	int pct = 0;
	bool muted = false;
	enum audio_backend backend = AUDIO_NONE;
	if (!volume_read(&pct, &muted, &backend)) {
		LOG_DEBUG("volume: no audio backend available");
		return false;
	}
	bool target_muted = !muted;
	if (!volume_write_mute(backend, target_muted)) {
		LOG_DEBUG("volume: mute command failed");
		return false;
	}
	show_volume(s, pct, target_muted);
	return true;
}

/* ------------------------------------------------------------------ brightness */

static bool read_int_file(const char *path, long *out) {
	if (!path || !out)
		return false;
	char *data = read_file(path, 64, NULL);
	if (!data)
		return false;
	char *p = data;
	while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
		p++;
	char *end = NULL;
	errno = 0;
	long v = strtol(p, &end, 10);
	bool ok = end != p && errno == 0 && v >= 0 && v <= 100000000L;
	if (ok) {
		while (*end == ' ' || *end == '\t' || *end == '\n' || *end == '\r')
			end++;
		ok = *end == 0;
	}
	if (ok)
		*out = v;
	free(data);
	return ok;
}

static bool brightness_find(char *dir, size_t dircap, char *name, size_t namecap,
		long *max_out, long *current_out) {
	const char *root = getenv("POLARIS_SYSFS");
	if (!root || !*root)
		root = "/sys";
	char base[1024];
	int n = snprintf(base, sizeof(base), "%s/class/backlight", root);
	if (n < 0 || (size_t)n >= sizeof(base))
		return false;
	DIR *d = opendir(base);
	if (!d)
		return false;
	bool found = false;
	struct dirent *de;
	while ((de = readdir(d)) != NULL) {
		if (!de->d_name[0] || de->d_name[0] == '.')
			continue;
		if (strchr(de->d_name, '/'))
			continue;
		char bdir[1024];
		n = snprintf(bdir, sizeof(bdir), "%s/%s", base, de->d_name);
		if (n < 0 || (size_t)n >= sizeof(bdir))
			continue;
		char maxpath[1100];
		n = snprintf(maxpath, sizeof(maxpath), "%s/max_brightness", bdir);
		if (n < 0 || (size_t)n >= sizeof(maxpath))
			continue;
		long maxv = 0;
		if (!read_int_file(maxpath, &maxv) || maxv <= 0)
			continue;
		char curpath[1100];
		n = snprintf(curpath, sizeof(curpath), "%s/brightness", bdir);
		if (n < 0 || (size_t)n >= sizeof(curpath))
			continue;
		long curv = 0;
		if (!read_int_file(curpath, &curv))
			continue;
		if (curv < 0)
			curv = 0;
		if (curv > maxv)
			curv = maxv;
		snprintf(dir, dircap, "%s", bdir);
		snprintf(name, namecap, "%s", de->d_name);
		*max_out = maxv;
		*current_out = curv;
		found = true;
		break;
	}
	closedir(d);
	return found;
}

static bool brightness_logind(const char *name, long value) {
	struct sd_bus *bus = NULL;
	int r = sd_bus_open_system(&bus);
	if (r < 0) {
		LOG_DEBUG("brightness: system bus unavailable: %s", strerror(-r));
		return false;
	}
	(void)sd_bus_set_method_call_timeout(bus, 500000);
	(void)sd_bus_set_allow_interactive_authorization(bus, 0);
	r = sd_bus_call_method(bus, "org.freedesktop.login1",
		"/org/freedesktop/login1/session/self", "org.freedesktop.login1.Session",
		"SetBrightness", NULL, NULL, "ssu", "backlight", name, (uint32_t)value);
	if (r < 0)
		LOG_DEBUG("brightness: logind SetBrightness failed: %s", strerror(-r));
	sd_bus_flush_close_unref(bus);
	return r >= 0;
}

static bool brightness_write_sysfs(const char *dir, long value) {
	char path[1100];
	int n = snprintf(path, sizeof(path), "%s/brightness", dir);
	if (n < 0 || (size_t)n >= sizeof(path))
		return false;
	int fd = open(path, O_WRONLY | O_CLOEXEC);
	if (fd < 0) {
		LOG_DEBUG("brightness: cannot open %s: %s", path, strerror(errno));
		return false;
	}
	char buf[32];
	int len = snprintf(buf, sizeof(buf), "%ld", value);
	bool ok = false;
	if (len > 0) {
		ssize_t w = write(fd, buf, (size_t)len);
		if (w == (ssize_t)len) {
			/* Real sysfs replaces the value by write count; a regular-file test
			 * stand-in keeps old trailing bytes unless we trim them. */
			struct stat st;
			if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode))
				(void)ftruncate(fd, (off_t)len);
			ok = true;
		}
	}
	close(fd);
	if (!ok)
		LOG_DEBUG("brightness: sysfs write failed");
	return ok;
}

/* logind SetBrightness can wait on the system bus; run it in a short-lived child
 * so a media key never stalls compositing. Only one writer runs at a time:
 * rapid presses update brightness_target_raw and are coalesced into the next
 * child once the current one exits, so writes stay ordered and the OSD uses
 * the requested target instead of re-reading a not-yet-updated sysfs value. */

static void brightness_cleanup(struct osd_state *o) {
	if (o->brightness_fd_src) {
		wl_event_source_remove(o->brightness_fd_src);
		o->brightness_fd_src = NULL;
	}
	if (o->brightness_timer) {
		wl_event_source_remove(o->brightness_timer);
		o->brightness_timer = NULL;
	}
	if (o->brightness_fd >= 0) {
		close(o->brightness_fd);
		o->brightness_fd = -1;
	}
	o->brightness_pid = 0;
	o->brightness_inflight = false;
}

static bool brightness_spawn(struct polaris_server *s, long value);
static void brightness_job_end(struct polaris_server *s, bool ok);

static int brightness_fd_cb(int fd, uint32_t mask, void *data) {
	struct polaris_server *s = data;
	struct osd_state *o = &s->osd;
	if (!s || !o)
		return 0;
	if (mask & WL_EVENT_READABLE) {
		for (;;) {
			char buf[16];
			ssize_t n = read(fd, buf, sizeof(buf));
			if (n > 0) {
				for (ssize_t i = 0; i < n; i++)
					if (buf[i] == '1')
						o->brightness_job_ok = true;
				continue;
			}
			if (n == 0) {
				brightness_job_end(s, o->brightness_job_ok);
				return 0;
			}
			if (errno == EINTR)
				continue;
			if (errno == EAGAIN || errno == EWOULDBLOCK)
				return 0;
			brightness_job_end(s, o->brightness_job_ok);
			return 0;
		}
	}
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR))
		brightness_job_end(s, o->brightness_job_ok);
	return 0;
}

static int brightness_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct osd_state *o = &s->osd;
	if (!o->brightness_inflight)
		return 0;
	if (o->brightness_pid > 0) {
		kill(o->brightness_pid, SIGKILL);
		o->brightness_pid = 0;
	}
	brightness_job_end(s, false);
	return 0;
}

static bool brightness_spawn(struct polaris_server *s, long value) {
	struct osd_state *o = &s->osd;
	if (!s->loop || o->brightness_inflight || o->brightness_fd >= 0)
		return false;
	const char *override = getenv("POLARIS_SYSFS");
	bool have_override = override && *override;
	const char *block = getenv("POLARIS_TEST_BRIGHTNESS_BLOCK");
	if (block && strcmp(block, "1") == 0)
		have_override = true;
	const char *tasync = getenv("POLARIS_TEST_BRIGHTNESS_ASYNC");
	bool test_async = tasync && strcmp(tasync, "1") == 0;
	/* A custom sysfs root is a synchronous test/sandbox path unless the async
	 * test hook asks for a delayed background write. */
	if (have_override && !test_async)
		return false;
	int pfd[2];
	if (pipe(pfd) < 0)
		return false;
	(void)set_cloexec(pfd[0]);
	(void)set_cloexec(pfd[1]);
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		return false;
	}
	if (pid == 0) {
		close(pfd[0]);
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > 2)
				close(devnull);
		}
		dup2(pfd[1], STDOUT_FILENO);
		if (pfd[1] > 2)
			close(pfd[1]);
		server_close_extra_fds();
		signal(SIGPIPE, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		bool ok;
		if (test_async) {
			int delay = 120;
			const char *d = getenv("POLARIS_TEST_BRIGHTNESS_DELAY_MS");
			if (d && *d) {
				int v = atoi(d);
				if (v > 0 && v < 5000)
					delay = v;
			}
			struct timespec ts = {
				.tv_sec = delay / 1000,
				.tv_nsec = (long)(delay % 1000) * 1000000L,
			};
			nanosleep(&ts, NULL);
			ok = brightness_write_sysfs(o->brightness_dir, value);
		} else {
			ok = brightness_logind(o->brightness_name, value) ||
				brightness_write_sysfs(o->brightness_dir, value);
		}
		char c = ok ? '1' : '0';
		ssize_t wr = write(STDOUT_FILENO, &c, 1);
		(void)wr;
		_exit(0);
	}
	close(pfd[1]);
	(void)set_nonblock(pfd[0]);
	o->brightness_fd = pfd[0];
	o->brightness_pid = pid;
	o->brightness_inflight = true;
	o->brightness_sent_raw = value;
	o->brightness_job_ok = false;
	o->brightness_fd_src = wl_event_loop_add_fd(s->loop, pfd[0], WL_EVENT_READABLE,
		brightness_fd_cb, s);
	o->brightness_timer = wl_event_loop_add_timer(s->loop, brightness_timer_cb, s);
	if (!o->brightness_fd_src || !o->brightness_timer) {
		if (pid > 0)
			kill(pid, SIGKILL);
		brightness_cleanup(o);
		return false;
	}
	wl_event_source_timer_update(o->brightness_timer, 1200);
	return true;
}

static void brightness_job_end(struct polaris_server *s, bool ok) {
	struct osd_state *o = &s->osd;
	brightness_cleanup(o);
	if (!ok)
		o->brightness_sent_raw = -1;
	if (ok && o->brightness_pending && o->brightness_target_raw != o->brightness_sent_raw) {
		if (brightness_spawn(s, o->brightness_target_raw))
			return;
	}
	o->brightness_pending = false;
}

static void show_brightness(struct polaris_server *s, int pct) {
	s->osd.brightness_known = true;
	s->osd.brightness_pct = pct;
	LOG_INFO("brightness %d%%", pct);
	osd_show_brightness(s, pct);
}

/* Apply a raw backlight target. In a real session the logind write runs in a
 * background child while the OSD updates immediately from the requested target;
 * with POLARIS_SYSFS / POLARIS_TEST_BRIGHTNESS_BLOCK the fake tree is written
 * synchronously so tests and sandboxes never talk to logind. */
static bool brightness_apply(struct polaris_server *s, const char *dir,
		const char *name, long maxv, long target, int pct) {
	struct osd_state *o = &s->osd;
	const char *override = getenv("POLARIS_SYSFS");
	bool have_override = override && *override;
	const char *block = getenv("POLARIS_TEST_BRIGHTNESS_BLOCK");
	if (block && strcmp(block, "1") == 0)
		have_override = true;
	const char *tasync = getenv("POLARIS_TEST_BRIGHTNESS_ASYNC");
	bool test_async = tasync && strcmp(tasync, "1") == 0;
	if (have_override && !test_async) {
		if (!brightness_write_sysfs(dir, target)) {
			LOG_DEBUG("brightness: cannot set %ld", target);
			return false;
		}
		show_brightness(s, pct);
		return true;
	}
	snprintf(o->brightness_dir, sizeof(o->brightness_dir), "%s", dir);
	snprintf(o->brightness_name, sizeof(o->brightness_name), "%s", name);
	o->brightness_max = maxv;
	o->brightness_target_raw = target;
	o->brightness_pending = true;
	if (!o->brightness_inflight && !brightness_spawn(s, target)) {
		o->brightness_pending = false;
		LOG_DEBUG("brightness: cannot start background writer");
	}
	show_brightness(s, pct);
	return true;
}

bool osd_brightness_step(struct polaris_server *s, int delta) {
	if (!s || delta == 0)
		return false;
	char dir[1024], name[256];
	long maxv = 0, curv = 0;
	if (!brightness_find(dir, sizeof(dir), name, sizeof(name), &maxv, &curv)) {
		LOG_DEBUG("brightness: no backlight device found");
		return false;
	}
	struct osd_state *o = &s->osd;
	long base = curv;
	if ((o->brightness_pending || o->brightness_inflight) && o->brightness_target_raw > 0)
		base = o->brightness_target_raw;
	if (base < 1)
		base = 1;
	if (base > maxv)
		base = maxv;
	long step = (long)lround((double)maxv * OSD_BRIGHTNESS_STEP / 100.0);
	if (step < 1)
		step = 1;
	long target = base + (delta > 0 ? step : -step);
	if (target < 1)
		target = 1;
	if (target > maxv)
		target = maxv;
	int pct = clamp_int((int)lround((double)target * 100.0 / (double)maxv), 0, 100);
	if (target == base) {
		show_brightness(s, pct);
		return true;
	}
	return brightness_apply(s, dir, name, maxv, target, pct);
}

bool osd_brightness_set(struct polaris_server *s, int percent) {
	if (!s || percent < 0 || percent > 100)
		return false;
	char dir[1024], name[256];
	long maxv = 0, curv = 0;
	if (!brightness_find(dir, sizeof(dir), name, sizeof(name), &maxv, &curv)) {
		LOG_DEBUG("brightness: no backlight device found");
		return false;
	}
	struct osd_state *o = &s->osd;
	long base = curv;
	if ((o->brightness_pending || o->brightness_inflight) && o->brightness_target_raw > 0)
		base = o->brightness_target_raw;
	if (base < 1)
		base = 1;
	if (base > maxv)
		base = maxv;
	long target = (long)lround((double)maxv * (double)percent / 100.0);
	if (target < 1)
		target = 1;
	if (target > maxv)
		target = maxv;
	int pct = clamp_int((int)lround((double)target * 100.0 / (double)maxv), 0, 100);
	if (target == base) {
		show_brightness(s, pct);
		return true;
	}
	return brightness_apply(s, dir, name, maxv, target, pct);
}

/* ------------------------------------------------------------------ rendering */

static void draw_text_line(cairo_t *cr, const char *family, double fsize, PangoWeight weight,
		uint32_t color, double alpha, double x, double y, double w, double h, int align,
		const char *text) {
	if (!cr || !text || !*text)
		return;
	PangoLayout *layout = pango_cairo_create_layout(cr);
	PangoFontDescription *desc = pango_font_description_new();
	pango_font_description_set_family(desc, family && *family ? family : "Sans");
	pango_font_description_set_size(desc, (int)lround(fsize * PANGO_SCALE));
	pango_font_description_set_weight(desc, weight);
	pango_layout_set_font_description(layout, desc);
	pango_font_description_free(desc);
	pango_layout_set_text(layout, text, -1);
	pango_layout_set_single_paragraph_mode(layout, TRUE);
	pango_layout_set_width(layout, (int)(w * PANGO_SCALE));
	pango_layout_set_ellipsize(layout, PANGO_ELLIPSIZE_END);
	int tw = 0, th = 0;
	pango_layout_get_pixel_size(layout, &tw, &th);
	double tx = x;
	if (align == 1)
		tx = x + (w - (double)tw) / 2.0;
	else if (align == 2)
		tx = x + w - (double)tw;
	if (tx < x)
		tx = x;
	double ty = y + (h - (double)th) / 2.0;
	set_source_hex(cr, color, alpha);
	cairo_move_to(cr, tx, ty);
	pango_cairo_show_layout(cr, layout);
	g_object_unref(layout);
}

static void draw_volume_icon(cairo_t *cr, double cx, double cy, double sc, int pct,
		uint32_t color, bool muted) {
	set_source_hex(cr, color, 1.0);
	/* Speaker body (stays compact so the card can be small). */
	cairo_move_to(cr, cx - 10.5 * sc, cy - 3.2 * sc);
	cairo_line_to(cr, cx - 5.6 * sc, cy - 3.2 * sc);
	cairo_line_to(cr, cx - 0.4 * sc, cy - 8.2 * sc);
	cairo_line_to(cr, cx - 0.4 * sc, cy + 8.2 * sc);
	cairo_line_to(cr, cx - 5.6 * sc, cy + 3.2 * sc);
	cairo_line_to(cr, cx - 10.5 * sc, cy + 3.2 * sc);
	cairo_close_path(cr);
	cairo_fill(cr);
	cairo_set_line_width(cr, 1.7 * sc);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	if (muted) {
		cairo_move_to(cr, cx + 3.2 * sc, cy - 3.4 * sc);
		cairo_line_to(cr, cx + 9.6 * sc, cy + 3.4 * sc);
		cairo_move_to(cr, cx + 9.6 * sc, cy - 3.4 * sc);
		cairo_line_to(cr, cx + 3.2 * sc, cy + 3.4 * sc);
		cairo_stroke(cr);
		return;
	}
	/* Wave count follows the volume level: none at 0%, then 1/2/3 arcs. */
	int p = clamp_int(pct, 0, 100);
	int waves = p <= 0 ? 0 : (p <= 40 ? 1 : (p <= 75 ? 2 : 3));
	for (int i = 0; i < waves; i++) {
		double r = (4.0 + (double)i * 3.1) * sc;
		double span = 0.78 + (double)i * 0.06;
		cairo_arc(cr, cx + 1.2 * sc, cy, r, -span, span);
		cairo_stroke(cr);
	}
}

static void draw_brightness_icon(cairo_t *cr, double cx, double cy, double sc, int pct,
		uint32_t color) {
	int p = clamp_int(pct, 0, 100);
	double frac = (double)p / 100.0;
	set_source_hex(cr, color, 1.0);
	double core = (3.1 + 1.0 * frac) * sc;
	cairo_arc(cr, cx, cy, core, 0, 2.0 * OSD_PI);
	cairo_fill(cr);
	cairo_set_line_width(cr, 1.7 * sc);
	cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
	/* Rays lengthen with the brightness level so the icon itself changes. */
	double r_in = (5.4 + 0.5 * frac) * sc;
	double r_out = (7.0 + 3.3 * frac) * sc;
	for (int k = 0; k < 8; k++) {
		double a = (double)k * OSD_PI / 4.0;
		cairo_move_to(cr, cx + cos(a) * r_in, cy + sin(a) * r_in);
		cairo_line_to(cr, cx + cos(a) * r_out, cy + sin(a) * r_out);
	}
	cairo_stroke(cr);
}

static void osd_render(struct polaris_server *s) {
	struct osd_state *o = &s->osd;
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output || !s->layer_overlay)
		return;
	struct wlr_box wa = server_overlay_area(s, po->wlr_output);
	if (wa.width < 64 || wa.height < 64)
		return;
	double sc = ui_scale(s);
	int buf_w = (int)lround(OSD_WIDTH * sc);
	int buf_h = (int)lround(OSD_HEIGHT * sc);
	if (buf_w < 1)
		buf_w = 1;
	if (buf_h < 1)
		buf_h = 1;
	double x = wa.x + (wa.width - buf_w) / 2.0;
	double y = wa.y + wa.height - buf_h - 34.0 * sc;
	if (x < wa.x + 4.0)
		x = wa.x + 4.0;
	if (y < wa.y + 4.0)
		y = wa.y + 4.0;
	struct soft_buffer *sb = soft_buffer_create(buf_w, buf_h);
	cairo_surface_t *surf = cairo_image_surface_create_for_data(sb->data,
		CAIRO_FORMAT_ARGB32, buf_w, buf_h, (int)sb->stride);
	if (cairo_surface_status(surf) != CAIRO_STATUS_SUCCESS) {
		cairo_surface_destroy(surf);
		wlr_buffer_drop(&sb->base);
		return;
	}
	cairo_t *cr = cairo_create(surf);
	if (cairo_status(cr) == CAIRO_STATUS_SUCCESS) {
		cairo_set_operator(cr, CAIRO_OPERATOR_SOURCE);
		cairo_set_source_rgba(cr, 0, 0, 0, 0);
		cairo_paint(cr);
		cairo_set_operator(cr, CAIRO_OPERATOR_OVER);
		double rad = s->config.osd_radius * sc;
		double max_rad = (fmin((double)buf_w, (double)buf_h) - 6.0 * sc) / 2.0;
		if (rad > max_rad)
			rad = max_rad;
		if (rad < 0)
			rad = 0;
		for (int k = 2; k >= 1; k--) {
			rounded_rect(cr, 3.0 * sc, 3.0 * sc + k * 0.8 * sc,
				buf_w - 6.0 * sc, buf_h - 6.0 * sc, rad);
			cairo_set_source_rgba(cr, 0, 0, 0, 0.12);
			cairo_fill(cr);
		}
		/* Polaris Shell OSD card: taskbar Look background/opacity/blur and
		 * global glass settings apply too. */
		double osd_base = s->config.osd_opacity / 100.0;
		if (osd_base < 0.3)
			osd_base = 0.3;
		if (osd_base > 1.0)
			osd_base = 1.0;
		struct pshell_style shell_style;
		pshell_style_resolve_config(&shell_style, &s->config, osd_base);
		cairo_save(cr);
		rounded_rect(cr, 1.0 * sc, 1.0 * sc, buf_w - 2.0 * sc, buf_h - 2.0 * sc, rad);
		cairo_clip(cr);
		pshell_style_fill(&shell_style, &s->look.glass, cr, x, y, sc,
			s->shell_theme.bg_alt, s->look.glass.ok);
		cairo_restore(cr);
		rounded_rect(cr, 1.0 * sc, 1.0 * sc, buf_w - 2.0 * sc, buf_h - 2.0 * sc, rad);
		set_source_hex(cr, s->shell_theme.border, 1.0);
		cairo_set_line_width(cr, 1.0 * sc);
		cairo_stroke(cr);

		bool is_volume = o->kind == 0;
		bool muted = is_volume && o->muted;
		int shown = muted ? 0 : clamp_int(o->value, 0, 100);
		uint32_t accent = muted ? s->shell_theme.fg_dim : s->shell_theme.accent;

		double icon_cx = 24.0 * sc;
		double icon_cy = 21.0 * sc;
		if (is_volume)
			draw_volume_icon(cr, icon_cx, icon_cy, sc, shown,
				muted ? s->shell_theme.fg_dim : s->shell_theme.fg, muted);
		else
			draw_brightness_icon(cr, icon_cx, icon_cy, sc, shown,
				shown <= 0 ? s->shell_theme.fg_dim : s->shell_theme.fg);

		char family[128];
		double fsize = 10.0;
		pconfig_parse_font(s->config.font[0] ? s->config.font : "Sans 10", family,
			sizeof(family), &fsize);
		if (fsize < 4)
			fsize = 10;
		char right[32];
		snprintf(right, sizeof(right), "%d%%", shown);
		double pad = 13.0 * sc;
		double right_w = 72.0 * sc;
		double row_y = 5.0 * sc;
		double row_h = 27.0 * sc;
		draw_text_line(cr, family, fsize * sc, PANGO_WEIGHT_SEMIBOLD,
			muted ? s->shell_theme.fg_dim : s->shell_theme.fg, 1.0,
			(double)buf_w - pad - right_w, row_y, right_w, row_h, 2, right);

		double bar_x = pad;
		double bar_y = 34.0 * sc;
		double bar_w = (double)buf_w - 2.0 * pad;
		double bar_h = 5.0 * sc;
		if (bar_w < 8.0 * sc)
			bar_w = 8.0 * sc;
		rounded_rect(cr, bar_x, bar_y, bar_w, bar_h, bar_h / 2.0);
		set_source_hex(cr, s->shell_theme.selection, 1.0);
		cairo_fill(cr);
		if (shown > 0) {
			double fw = bar_w * (double)shown / 100.0;
			if (fw < bar_h)
				fw = bar_h;
			if (fw > bar_w)
				fw = bar_w;
			rounded_rect(cr, bar_x, bar_y, fw, bar_h, bar_h / 2.0);
			set_source_hex(cr, accent, 1.0);
			cairo_fill(cr);
		}
	}
	cairo_destroy(cr);
	cairo_surface_destroy(surf);

	struct wlr_scene_tree *osd_parent = s->layer_osd ? s->layer_osd : s->layer_overlay;
	if (s->layer_osd) {
		/* The lock screen disables the normal layers; the OSD keeps its own
		 * tree and is raised above the lock surface while locked. */
		wlr_scene_node_set_enabled(&s->layer_osd->node, true);
		if (session_lock_active(s))
			wlr_scene_node_raise_to_top(&s->layer_osd->node);
	}
	if (!o->buffer) {
		o->buffer = wlr_scene_buffer_create(osd_parent, NULL);
		if (o->buffer) {
			o->shadow = fx_shadow_create(osd_parent, 0.0f);
			o->blur = fx_blur_create(osd_parent, o->buffer);
		}
	}
	if (!o->buffer) {
		wlr_buffer_drop(&sb->base);
		return;
	}
	o->x = (int)lround(x);
	o->y = (int)lround(y);
	o->w = buf_w;
	o->h = buf_h;
	wlr_scene_buffer_set_buffer(o->buffer, &sb->base);
	wlr_buffer_drop(&sb->base);
	wlr_scene_buffer_set_dest_size(o->buffer, buf_w, buf_h);
	wlr_scene_node_set_position(&o->buffer->node, o->x, o->y);
	wlr_scene_node_set_enabled(&o->buffer->node, true);
	double fxr = s->config.osd_radius * sc;
	double fx_max = (fmin((double)buf_w, (double)buf_h) - 6.0 * sc) / 2.0;
	if (fxr > fx_max)
		fxr = fx_max;
	if (fxr < 0)
		fxr = 0;
	int fx_rad = (int)lround(fxr);
	fx_shadow_sync(o->shadow, o->x, o->y, o->w, o->h, fx_rad, 0.0f);
	wlr_scene_node_set_enabled(&o->shadow->node, true);
	fx_blur_sync(o->blur, o->x, o->y, o->w, o->h, 0);
	wlr_scene_node_set_enabled(&o->blur->node, pshell_config_blur(&s->config));
	if (o->fading_in && o->fade_timer) {
		wlr_scene_buffer_set_opacity(o->buffer, 0.0f);
		fx_blur_alpha(o->blur, 0.0f);
		fx_shadow_alpha(o->shadow, 0.0f);
		wl_event_source_timer_update(o->fade_timer, 16);
	} else {
		o->fading_in = false;
		wlr_scene_buffer_set_opacity(o->buffer, 1.0f);
		fx_blur_alpha(o->blur, 1.0f);
		fx_shadow_alpha(o->shadow, 1.0f);
	}
	fx_raise(o->shadow, pshell_config_blur(&s->config) ? o->blur : NULL, o->buffer);
}

#define OSD_FADE_MS 130

static int osd_fade_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct osd_state *o = &s->osd;
	if (!o->visible || !o->buffer || !o->fading_in) {
		o->fading_in = false;
		if (o->fade_timer)
			wl_event_source_timer_update(o->fade_timer, 0);
		return 0;
	}
	int64_t elapsed = mono_ms() - o->fade_start_ms;
	double t = (double)elapsed / (double)OSD_FADE_MS;
	if (t >= 1.0) {
		o->fading_in = false;
		wlr_scene_buffer_set_opacity(o->buffer, 1.0f);
		fx_blur_alpha(o->blur, 1.0f);
		fx_shadow_alpha(o->shadow, 1.0f);
		wl_event_source_timer_update(o->fade_timer, 0);
		return 0;
	}
	if (t < 0)
		t = 0;
	double ease = 1.0 - (1.0 - t) * (1.0 - t);
	wlr_scene_buffer_set_opacity(o->buffer, (float)ease);
	fx_blur_alpha(o->blur, (float)ease);
	fx_shadow_alpha(o->shadow, (float)ease);
	wl_event_source_timer_update(o->fade_timer, 16);
	return 0;
}

/* Hides the OSD card and clears any pending timeout. Safe to call when the
 * card is already hidden (no-op apart from the state notification). */
static void osd_do_hide(struct polaris_server *s) {
	struct osd_state *o = &s->osd;
	o->visible = false;
	o->hide_deadline_ms = 0;
	o->fading_in = false;
	if (o->fade_timer)
		wl_event_source_timer_update(o->fade_timer, 0);
	if (o->buffer) {
		wlr_scene_node_set_enabled(&o->buffer->node, false);
		wlr_scene_buffer_set_buffer(o->buffer, NULL);
	}
	if (o->shadow)
		wlr_scene_node_set_enabled(&o->shadow->node, false);
	if (o->blur)
		wlr_scene_node_set_enabled(&o->blur->node, false);
	if (o->timer)
		wl_event_source_timer_update(o->timer, 0);
	server_notify_changed(s);
}

static int osd_timeout_cb(void *data) {
	struct polaris_server *s = data;
	if (!s)
		return 0;
	struct osd_state *o = &s->osd;
	if (!o->visible)
		return 0;
	osd_do_hide(s);
	return 0;
}

void osd_show_volume(struct polaris_server *s, int pct, bool muted) {
	if (!s)
		return;
	struct osd_state *o = &s->osd;
	o->kind = 0;
	o->value = clamp_int(pct, 0, 100);
	o->muted = muted;
	if (!s->config.osd) {
		/* OSD disabled: keep the media state current without drawing. */
		if (o->visible)
			osd_do_hide(s);
		else
			server_notify_changed(s);
		return;
	}
	bool was_visible = o->visible;
	o->visible = true;
	o->hide_deadline_ms = mono_ms() + OSD_TIMEOUT_MS;
	o->fading_in = !was_visible && s->config.animations;
	o->fade_start_ms = mono_ms();
	osd_render(s);
	if (o->timer)
		wl_event_source_timer_update(o->timer, OSD_TIMEOUT_MS);
	server_notify_changed(s);
}

void osd_show_brightness(struct polaris_server *s, int pct) {
	if (!s)
		return;
	struct osd_state *o = &s->osd;
	o->kind = 1;
	o->value = clamp_int(pct, 0, 100);
	o->muted = false;
	if (!s->config.osd) {
		if (o->visible)
			osd_do_hide(s);
		else
			server_notify_changed(s);
		return;
	}
	bool was_visible = o->visible;
	o->visible = true;
	o->hide_deadline_ms = mono_ms() + OSD_TIMEOUT_MS;
	o->fading_in = !was_visible && s->config.animations;
	o->fade_start_ms = mono_ms();
	osd_render(s);
	if (o->timer)
		wl_event_source_timer_update(o->timer, OSD_TIMEOUT_MS);
	server_notify_changed(s);
}

void osd_apply_config(struct polaris_server *s) {
	if (!s)
		return;
	if (!s->config.osd) {
		if (s->osd.visible)
			osd_do_hide(s);
		return;
	}
	if (!s->osd.visible)
		return;
	osd_render(s);
}

void osd_init(struct polaris_server *s) {
	if (!s)
		return;
	memset(&s->osd, 0, sizeof(s->osd));
	s->osd.audio_fd = -1;
	s->osd.brightness_fd = -1;
	s->osd.brightness_sent_raw = -1;
	if (s->loop) {
		s->osd.timer = wl_event_loop_add_timer(s->loop, osd_timeout_cb, s);
		s->osd.fade_timer = wl_event_loop_add_timer(s->loop, osd_fade_cb, s);
	}
}

void osd_fini(struct polaris_server *s) {
	if (!s)
		return;
	struct osd_state *o = &s->osd;
	if (o->audio_pid > 0)
		kill(o->audio_pid, SIGKILL);
	audio_cleanup(o);
	if (o->brightness_pid > 0)
		kill(o->brightness_pid, SIGKILL);
	brightness_cleanup(o);
	if (o->timer) {
		wl_event_source_remove(o->timer);
		o->timer = NULL;
	}
	if (o->fade_timer) {
		wl_event_source_remove(o->fade_timer);
		o->fade_timer = NULL;
	}
	if (o->buffer) {
		wlr_scene_node_destroy(&o->buffer->node);
		o->buffer = NULL;
	}
	if (o->blur) {
		wlr_scene_node_destroy(&o->blur->node);
		o->blur = NULL;
	}
	if (o->shadow) {
		wlr_scene_node_destroy(&o->shadow->node);
		o->shadow = NULL;
	}
	o->visible = false;
	o->hide_deadline_ms = 0;
}

bool osd_handle_media_key(struct polaris_server *s, uint32_t keysym) {
	if (!s)
		return false;
	switch (keysym) {
	case XKB_KEY_XF86AudioRaiseVolume:
		volume_step_async(s, 1);
		return true;
	case XKB_KEY_XF86AudioLowerVolume:
		volume_step_async(s, -1);
		return true;
	case XKB_KEY_XF86AudioMute:
		volume_mute_async(s);
		return true;
	case XKB_KEY_XF86MonBrightnessUp:
		(void)osd_brightness_step(s, 1);
		return true;
	case XKB_KEY_XF86MonBrightnessDown:
		(void)osd_brightness_step(s, -1);
		return true;
	default:
		return false;
	}
}

void osd_append_state_json(struct polaris_server *s, struct strbuf *sb) {
	if (!s || !sb)
		return;
	struct osd_state *o = &s->osd;
	strbuf_appendf(sb,
		",\"volume_known\":%s,\"volume_pct\":%d,\"volume_muted\":%s,"
		"\"brightness_known\":%s,\"brightness_pct\":%d,"
		"\"osd_visible\":%s,\"osd_kind\":\"%s\",\"osd_value\":%d",
		o->volume_known ? "true" : "false", o->volume_pct,
		o->volume_muted ? "true" : "false",
		o->brightness_known ? "true" : "false", o->brightness_pct,
		o->visible ? "true" : "false",
		o->visible ? (o->kind == 0 ? "volume" : "brightness") : "none",
		o->visible ? o->value : 0);
}
