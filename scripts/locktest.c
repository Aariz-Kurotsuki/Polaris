/* Minimal ext-session-lock-v1 test client for Polaris headless tests.
 * Usage:
 *   locktest probe
 *   locktest lock [--color RRGGBB] [--expect-finished]
 * While locked, send SIGUSR1 to request unlock_and_destroy.
 * SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#define _POSIX_C_SOURCE 200809L
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>
#include <wayland-client.h>
#include "ext-session-lock-v1-client-protocol.h"

static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct wl_seat *seat;
static struct wl_pointer *pointer;
static struct wl_output *outputs[8];
static int noutputs;
static struct ext_session_lock_manager_v1 *manager;
static struct ext_session_lock_v1 *the_lock;
static bool manager_seen;
static uint32_t color = 0x30f060;
static volatile sig_atomic_t unlock_requested;
static bool expect_finished;
static bool locked_seen;
static bool done;

struct lsurf {
	struct wl_surface *surface;
	struct ext_session_lock_surface_v1 *role;
	uint32_t w, h;
	struct wl_buffer *buf;
	void *data;
	size_t size;
	struct lsurf *next;
};
static struct lsurf *surfaces;

static void print_event(const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	fputs("EVENT ", stdout);
	vprintf(fmt, ap);
	fputc('\n', stdout);
	fflush(stdout);
	va_end(ap);
}

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y,
		int32_t pw, int32_t ph, int32_t subpixel, const char *make,
		const char *model, int32_t transform) {
	(void)d; (void)o; (void)x; (void)y; (void)pw; (void)ph;
	(void)subpixel; (void)make; (void)model; (void)transform;
}
static void out_mode(void *d, struct wl_output *o, uint32_t flags,
		int32_t w, int32_t h, int32_t refresh) {
	(void)d; (void)o; (void)flags; (void)w; (void)h; (void)refresh;
}
static const struct wl_output_listener output_l = {
	.geometry = out_geometry,
	.mode = out_mode,
};

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	(void)d;
	if (strcmp(iface, "wl_compositor") == 0)
		compositor = wl_registry_bind(r, name, &wl_compositor_interface,
			ver < 4 ? ver : 4);
	else if (strcmp(iface, "wl_shm") == 0)
		shm = wl_registry_bind(r, name, &wl_shm_interface, 1);
	else if (strcmp(iface, "wl_seat") == 0 && !seat)
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	else if (strcmp(iface, "wl_output") == 0 && noutputs < 8) {
		struct wl_output *o = wl_registry_bind(r, name,
			&wl_output_interface, 1);
		wl_output_add_listener(o, &output_l, NULL);
		outputs[noutputs++] = o;
	}
	else if (strcmp(iface, "ext_session_lock_manager_v1") == 0) {
		manager_seen = true;
		manager = wl_registry_bind(r, name,
			&ext_session_lock_manager_v1_interface, 1);
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {
	(void)d; (void)r; (void)name;
}
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

static void seat_caps(void *d, struct wl_seat *s, uint32_t caps) {
	(void)d; (void)s; (void)caps;
}
static const struct wl_seat_listener seat_l = { .capabilities = seat_caps };

static void ptr_enter(void *d, struct wl_pointer *p, uint32_t serial,
		struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
	(void)d; (void)p; (void)serial; (void)surface; (void)sx; (void)sy;
	print_event("ptr-enter");
}
static void ptr_leave(void *d, struct wl_pointer *p, uint32_t serial,
		struct wl_surface *surface) {
	(void)d; (void)p; (void)serial; (void)surface;
	print_event("ptr-leave");
}
static void ptr_motion(void *d, struct wl_pointer *p, uint32_t time,
		wl_fixed_t sx, wl_fixed_t sy) {
	(void)d; (void)p; (void)time; (void)sx; (void)sy;
}
static void ptr_button(void *d, struct wl_pointer *p, uint32_t serial,
		uint32_t time, uint32_t button, uint32_t state) {
	(void)d; (void)p; (void)serial; (void)time;
	print_event("ptr-button %u %u", button, state);
}
static void ptr_axis(void *d, struct wl_pointer *p, uint32_t time,
		uint32_t axis, wl_fixed_t value) {
	(void)d; (void)p; (void)time; (void)axis; (void)value;
}
static const struct wl_pointer_listener pointer_l = {
	.enter = ptr_enter,
	.leave = ptr_leave,
	.motion = ptr_motion,
	.button = ptr_button,
	.axis = ptr_axis,
};

static struct wl_buffer *make_buffer(uint32_t w, uint32_t h,
		void **data_out, size_t *size_out) {
	size_t stride = (size_t)w * 4;
	size_t size = stride * h;
	int fd = memfd_create("locktest-buf", MFD_CLOEXEC);
	if (fd < 0)
		return NULL;
	if (ftruncate(fd, (off_t)size) < 0) {
		close(fd);
		return NULL;
	}
	void *data = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (data == MAP_FAILED) {
		close(fd);
		return NULL;
	}
	uint32_t px = 0xff000000u | (color & 0x00ffffffu);
	for (size_t i = 0; i < (size_t)w * h; i++)
		((uint32_t *)data)[i] = px;
	struct wl_shm_pool *pool = wl_shm_create_pool(shm, fd, (int)size);
	if (!pool) {
		munmap(data, size);
		close(fd);
		return NULL;
	}
	struct wl_buffer *buf = wl_shm_pool_create_buffer(pool, 0, (int32_t)w,
		(int32_t)h, (int32_t)stride, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	*data_out = data;
	*size_out = size;
	return buf;
}

static void ls_configure(void *data, struct ext_session_lock_surface_v1 *role,
		uint32_t serial, uint32_t w, uint32_t h) {
	struct lsurf *ls = data;
	(void)role;
	if (w == 0 || h == 0)
		return;
	ls->w = w;
	ls->h = h;
	void *mem = NULL;
	size_t sz = 0;
	struct wl_buffer *buf = make_buffer(w, h, &mem, &sz);
	if (!buf) {
		fprintf(stderr, "locktest: failed to create %ux%u buffer\n", w, h);
		exit(3);
	}
	ls->buf = buf;
	ls->data = mem;
	ls->size = sz;
	ext_session_lock_surface_v1_ack_configure(role, serial);
	wl_surface_attach(ls->surface, buf, 0, 0);
	wl_surface_damage_buffer(ls->surface, 0, 0, (int32_t)w, (int32_t)h);
	wl_surface_commit(ls->surface);
	print_event("configure %u %u", w, h);
}
static const struct ext_session_lock_surface_v1_listener ls_l = {
	.configure = ls_configure,
};

static void create_lock_surface(struct ext_session_lock_v1 *lock,
		struct wl_output *output) {
	struct lsurf *ls = calloc(1, sizeof(*ls));
	if (!ls)
		exit(3);
	ls->surface = wl_compositor_create_surface(compositor);
	ls->role = ext_session_lock_v1_get_lock_surface(lock, ls->surface, output);
	ext_session_lock_surface_v1_add_listener(ls->role, &ls_l, ls);
	ls->next = surfaces;
	surfaces = ls;
	print_event("new-surface");
}

static void lock_locked(void *data, struct ext_session_lock_v1 *lock) {
	(void)data;
	locked_seen = true;
	print_event("locked");
	if (noutputs == 0)
		print_event("no-outputs");
	for (int i = 0; i < noutputs; i++)
		create_lock_surface(lock, outputs[i]);
}

static void lock_finished(void *data, struct ext_session_lock_v1 *lock) {
	(void)data;
	if (expect_finished && !locked_seen)
		print_event("finished");
	else
		print_event("finished-unexpected");
	ext_session_lock_v1_destroy(lock);
	the_lock = NULL;
	done = true;
}

static const struct ext_session_lock_v1_listener lock_l = {
	.locked = lock_locked,
	.finished = lock_finished,
};

static void on_usr1(int sig) {
	(void)sig;
	unlock_requested = 1;
}

static void do_unlock(struct wl_display *dp) {
	if (the_lock) {
		ext_session_lock_v1_unlock_and_destroy(the_lock);
		the_lock = NULL;
	}
	for (struct lsurf *ls = surfaces; ls; ls = ls->next) {
		if (ls->role) {
			ext_session_lock_surface_v1_destroy(ls->role);
			ls->role = NULL;
		}
		if (ls->surface) {
			wl_surface_destroy(ls->surface);
			ls->surface = NULL;
		}
	}
	wl_display_flush(dp);
	/* Process the unlock request on the server side. */
	wl_display_roundtrip(dp);
	print_event("unlocked");
}

static void usage(void) {
	fprintf(stderr,
		"usage: locktest probe | locktest lock [--color RRGGBB] [--expect-finished]\n");
}

int main(int argc, char **argv) {
	setvbuf(stdout, NULL, _IOLBF, 0);
	if (argc < 2) {
		usage();
		return 2;
	}
	bool probe = strcmp(argv[1], "probe") == 0;
	bool lock_mode = strcmp(argv[1], "lock") == 0;
	if (!probe && !lock_mode) {
		usage();
		return 2;
	}
	for (int i = 2; i < argc; i++) {
		if (strcmp(argv[i], "--expect-finished") == 0)
			expect_finished = true;
		else if (strcmp(argv[i], "--color") == 0 && i + 1 < argc)
			color = (uint32_t)strtoul(argv[++i], NULL, 16);
		else {
			usage();
			return 2;
		}
	}
	struct wl_display *dp = wl_display_connect(NULL);
	if (!dp) {
		fprintf(stderr, "locktest: no Wayland display\n");
		return 1;
	}
	struct wl_registry *reg = wl_display_get_registry(dp);
	wl_registry_add_listener(reg, &reg_l, NULL);
	wl_display_roundtrip(dp);
	wl_display_roundtrip(dp);
	if (probe) {
		printf("manager=%d\n", manager_seen ? 1 : 0);
		wl_display_disconnect(dp);
		return 0;
	}
	if (!manager || !compositor || !shm) {
		fprintf(stderr, "locktest: missing globals manager=%d compositor=%d shm=%d\n",
			manager != NULL, compositor != NULL, shm != NULL);
		wl_display_disconnect(dp);
		return 2;
	}
	if (seat) {
		wl_seat_add_listener(seat, &seat_l, NULL);
		pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(pointer, &pointer_l, NULL);
	}
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = on_usr1;
	sigaction(SIGUSR1, &sa, NULL);
	the_lock = ext_session_lock_manager_v1_lock(manager);
	ext_session_lock_v1_add_listener(the_lock, &lock_l, NULL);
	wl_display_flush(dp);
	int fd = wl_display_get_fd(dp);
	while (!done) {
		if (unlock_requested && locked_seen) {
			do_unlock(dp);
			break;
		}
		while (wl_display_prepare_read(dp) != 0) {
			if (wl_display_dispatch_pending(dp) < 0) {
				done = true;
				break;
			}
		}
		if (done)
			break;
		if (wl_display_flush(dp) < 0 && errno != EAGAIN) {
			perror("locktest: flush");
			break;
		}
		struct pollfd pfd = { .fd = fd, .events = POLLIN };
		int pr = poll(&pfd, 1, 50);
		if (pr > 0 && (pfd.revents & POLLIN)) {
			if (wl_display_read_events(dp) < 0) {
				perror("locktest: read");
				break;
			}
			if (wl_display_dispatch_pending(dp) < 0)
				break;
		} else {
			wl_display_cancel_read(dp);
			if (pr < 0 && errno != EINTR)
				break;
		}
	}
	wl_display_disconnect(dp);
	return 0;
}
