#include "server.h"
#include "util.h"
#include "log.h"

#include <cairo/cairo.h>
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <unistd.h>
#include <wlr/util/log.h>

/* Asynchronous PNG encoder for screenshots. The compositor copies the captured
 * pixels and forks a short-lived worker that encodes, fsyncs and renames the
 * PNG off the main loop. Completion arrives over a pipe; the captured surface
 * is then handed to screenshot_fx_show() and any deferred IPC reply is sent. */

#define SHOT_JOB_TIMEOUT_MS 5000
#define SHOT_JOB_MAX 4

struct shot_job {
	struct wl_list link;
	struct polaris_server *server;
	struct wl_event_source *fd_src;
	struct wl_event_source *timer;
	int fd;
	pid_t pid;
	unsigned char *pixels;
	int width, height;
	int stride;
	bool xrgb;
	char *path;
	char *title;
	double fx_x, fx_y, fx_w, fx_h;
	bool want_fx;
	shot_done_fn done;
	void *ctx;
};

static cairo_surface_t *shot_surface(struct shot_job *job) {
	if (!job || !job->pixels || job->width < 1 || job->height < 1)
		return NULL;
	return cairo_image_surface_create_for_data(job->pixels,
		job->xrgb ? CAIRO_FORMAT_RGB24 : CAIRO_FORMAT_ARGB32,
		job->width, job->height, job->stride);
}

static void shot_job_free(struct shot_job *job) {
	if (!job)
		return;
	if (job->fd_src) {
		wl_event_source_remove(job->fd_src);
		job->fd_src = NULL;
	}
	if (job->timer) {
		wl_event_source_remove(job->timer);
		job->timer = NULL;
	}
	if (job->fd >= 0) {
		close(job->fd);
		job->fd = -1;
	}
	free(job->pixels);
	free(job->path);
	free(job->title);
	free(job);
}

/* Completes a job once: kills the worker only on timeout/shutdown, shows the
 * notification feedback on success, then notifies the owner (deferred reply). */
static void shot_job_finish(struct shot_job *job, bool ok, bool timed_out) {
	if (!job)
		return;
	struct polaris_server *s = job->server;
	wl_list_remove(&job->link);
	if (job->fd_src) {
		wl_event_source_remove(job->fd_src);
		job->fd_src = NULL;
	}
	if (job->timer) {
		wl_event_source_remove(job->timer);
		job->timer = NULL;
	}
	if (job->fd >= 0) {
		close(job->fd);
		job->fd = -1;
	}
	if (timed_out && job->pid > 0)
		kill(job->pid, SIGKILL);
	job->pid = 0;

	if (ok && job->want_fx && s) {
		cairo_surface_t *surf = shot_surface(job);
		if (surf && cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS) {
			cairo_surface_mark_dirty(surf);
			screenshot_fx_show(s, surf, job->fx_x, job->fx_y, job->fx_w,
				job->fx_h, job->path, job->title);
		}
		if (surf)
			cairo_surface_destroy(surf);
	}
	shot_done_fn done = job->done;
	void *ctx = job->ctx;
	job->done = NULL;
	job->ctx = NULL;
	/* Clear the ctx pointer in the client before the callback uses it. */
	if (done)
		done(ctx, ok);
	shot_job_free(job);
}

static int shot_fd_cb(int fd, uint32_t mask, void *data) {
	(void)mask;
	struct shot_job *job = data;
	if (!job)
		return 0;
	char status = 0;
	ssize_t n;
	for (;;) {
		n = read(fd, &status, 1);
		if (n < 0 && errno == EINTR)
			continue;
		break;
	}
	if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK))
		return 0;
	bool ok = n == 1 && status == '1';
	shot_job_finish(job, ok, false);
	return 0;
}

static int shot_timer_cb(void *data) {
	struct shot_job *job = data;
	if (!job)
		return 0;
	LOG_WARN("screenshot: writing '%s' timed out", job->path ? job->path : "");
	shot_job_finish(job, false, true);
	return 0;
}

struct shot_job *shot_job_start(struct polaris_server *s,
		const void *pixels, int width, int height, int stride, bool xrgb,
		const char *path, const char *title,
		double fx_x, double fx_y, double fx_w, double fx_h, bool want_fx,
		shot_done_fn done, void *ctx, char *err, size_t errcap) {
	if (err && errcap)
		err[0] = 0;
	if (!s || !s->loop || !pixels || !path || !*path) {
		if (err && errcap)
			snprintf(err, errcap, "bad screenshot request");
		return NULL;
	}
	if (width < 1 || height < 1 || width > 16384 || height > 16384 ||
			stride < width * 4 || (size_t)width > SIZE_MAX / 4u ||
			(size_t)height > SIZE_MAX / ((size_t)width * 4u)) {
		if (err && errcap)
			snprintf(err, errcap, "bad screenshot size");
		return NULL;
	}
	int count = 0;
	struct shot_job *it;
	wl_list_for_each(it, &s->shot_jobs, link) {
		if (++count >= SHOT_JOB_MAX) {
			if (err && errcap)
				snprintf(err, errcap, "too many screenshots in progress");
			return NULL;
		}
	}
	size_t dst_stride = (size_t)width * 4u;
	size_t len = dst_stride * (size_t)height;
	unsigned char *copy = malloc(len);
	if (!copy) {
		if (err && errcap)
			snprintf(err, errcap, "out of memory");
		return NULL;
	}
	const unsigned char *src = pixels;
	for (int y = 0; y < height; y++)
		memcpy(copy + (size_t)y * dst_stride, src + (size_t)y * (size_t)stride, dst_stride);

	int pfd[2];
	if (pipe(pfd) < 0) {
		free(copy);
		if (err && errcap)
			snprintf(err, errcap, "cannot create encoder pipe");
		return NULL;
	}
	(void)set_cloexec(pfd[0]);
	(void)set_cloexec(pfd[1]);
	(void)set_nonblock(pfd[0]);
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		free(copy);
		if (err && errcap)
			snprintf(err, errcap, "cannot start encoder");
		return NULL;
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
		signal(SIGHUP, SIG_DFL);
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);

		cairo_surface_t *surf = cairo_image_surface_create_for_data(copy,
			xrgb ? CAIRO_FORMAT_RGB24 : CAIRO_FORMAT_ARGB32,
			width, height, (int)dst_stride);
		bool ok = false;
		if (surf && cairo_surface_status(surf) == CAIRO_STATUS_SUCCESS) {
			cairo_surface_mark_dirty(surf);
			ok = write_png_atomic(path, surf);
		}
		if (surf)
			cairo_surface_destroy(surf);
		char st = ok ? '1' : '0';
		ssize_t ignored = write(STDOUT_FILENO, &st, 1);
		(void)ignored;
		_exit(0);
	}
	close(pfd[1]);

	struct shot_job *job = calloc(1, sizeof(*job));
	if (!job) {
		close(pfd[0]);
		kill(pid, SIGKILL);
		free(copy);
		if (err && errcap)
			snprintf(err, errcap, "out of memory");
		return NULL;
	}
	job->server = s;
	job->fd = pfd[0];
	job->pid = pid;
	job->pixels = copy;
	job->width = width;
	job->height = height;
	job->stride = (int)dst_stride;
	job->xrgb = xrgb;
	job->path = xstrdup(path);
	job->title = xstrdup(title && *title ? title : "");
	job->fx_x = fx_x;
	job->fx_y = fx_y;
	job->fx_w = fx_w;
	job->fx_h = fx_h;
	job->want_fx = want_fx;
	job->done = done;
	job->ctx = ctx;
	if (!job->path || !job->title) {
		kill(pid, SIGKILL);
		shot_job_free(job);
		if (err && errcap)
			snprintf(err, errcap, "out of memory");
		return NULL;
	}
	job->fd_src = wl_event_loop_add_fd(s->loop, job->fd, WL_EVENT_READABLE,
		shot_fd_cb, job);
	job->timer = wl_event_loop_add_timer(s->loop, shot_timer_cb, job);
	if (!job->fd_src || !job->timer) {
		/* job is not linked yet; shot_job_free cleans the other source. */
		kill(pid, SIGKILL);
		shot_job_free(job);
		if (err && errcap)
			snprintf(err, errcap, "cannot watch encoder");
		return NULL;
	}
	wl_event_source_timer_update(job->timer, SHOT_JOB_TIMEOUT_MS);
	wl_list_insert(&s->shot_jobs, &job->link);
	return job;
}

void shot_job_detach(struct shot_job *job) {
	if (!job)
		return;
	job->done = NULL;
	job->ctx = NULL;
}

void shot_jobs_fini(struct polaris_server *s) {
	if (!s)
		return;
	struct shot_job *job, *tmp;
	wl_list_for_each_safe(job, tmp, &s->shot_jobs, link) {
		bool had_owner = job->done != NULL;
		wl_list_remove(&job->link);
		if (job->fd_src) {
			wl_event_source_remove(job->fd_src);
			job->fd_src = NULL;
		}
		if (job->timer) {
			wl_event_source_remove(job->timer);
			job->timer = NULL;
		}
		if (job->fd >= 0) {
			close(job->fd);
			job->fd = -1;
		}
		if (job->pid > 0) {
			kill(job->pid, SIGKILL);
			job->pid = 0;
		}
		if (had_owner && job->done)
			job->done(job->ctx, false);
		wl_list_init(&job->link);
		shot_job_free(job);
	}
}
