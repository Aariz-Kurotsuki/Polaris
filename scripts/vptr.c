/* Minimal virtual pointer injector for Polaris headless UI tests.
 * Requires the compositor to run with POLARIS_VIRTUAL_INPUT=1.
 * Usage: vptr move X Y | click X Y [button] | drag X1 Y1 X2 Y2 | scroll X Y STEPS
 * Coordinates are output pixels in the headless (single output) session.
 * SPDX-License-Identifier: MIT */
#define _POSIX_C_SOURCE 200809L
#include <linux/input-event-codes.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

static struct zwlr_virtual_pointer_manager_v1 *mgr;
static struct wl_seat *seat;
static uint32_t out_w = 1280, out_h = 720;

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	(void)d;
	if (strcmp(iface, "zwlr_virtual_pointer_manager_v1") == 0)
		mgr = wl_registry_bind(r, name, &zwlr_virtual_pointer_manager_v1_interface,
			ver < 2 ? ver : 2);
	else if (strcmp(iface, "wl_seat") == 0 && !seat)
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
	else if (strcmp(iface, "wl_output") == 0) {
		/* keep default output extent; tests use 1280x720 headless */
	}
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {
	(void)d; (void)r; (void)name;
}
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

static void sleep_ms(long ms) {
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

static uint32_t now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (uint32_t)(ts.tv_sec * 1000 + ts.tv_nsec / 1000000);
}

static void abs_move(struct zwlr_virtual_pointer_v1 *p, int x, int y) {
	zwlr_virtual_pointer_v1_motion_absolute(p, now_ms(), (uint32_t)x,
		(uint32_t)y, out_w, out_h);
	zwlr_virtual_pointer_v1_frame(p);
}

int main(int argc, char **argv) {
	if (argc < 4) {
		fprintf(stderr, "usage: vptr move X Y | click X Y [button] | dblclick X Y [button] | drag X1 Y1 X2 Y2\n");
		return 2;
	}
	if (getenv("VP_IN_W")) out_w = (uint32_t)atoi(getenv("VP_IN_W"));
	if (getenv("VP_IN_H")) out_h = (uint32_t)atoi(getenv("VP_IN_H"));
	struct wl_display *dp = wl_display_connect(NULL);
	if (!dp) {
		fprintf(stderr, "vptr: no Wayland display\n");
		return 1;
	}
	struct wl_registry *reg = wl_display_get_registry(dp);
	wl_registry_add_listener(reg, &reg_l, NULL);
	wl_display_roundtrip(dp);
	wl_display_roundtrip(dp);
	if (!mgr) {
		fprintf(stderr, "vptr: virtual pointer manager unavailable\n");
		return 1;
	}
	struct zwlr_virtual_pointer_v1 *ptr =
		zwlr_virtual_pointer_manager_v1_create_virtual_pointer(mgr, seat);
	wl_display_roundtrip(dp);
	int x = atoi(argv[2]), y = atoi(argv[3]);
	if (strcmp(argv[1], "move") == 0) {
		abs_move(ptr, x, y);
	} else if (strcmp(argv[1], "click") == 0) {
		uint32_t btn = argc > 4 ? (uint32_t)atoi(argv[4]) : BTN_LEFT;
		abs_move(ptr, x, y);
		wl_display_roundtrip(dp);
		sleep_ms(30);
		zwlr_virtual_pointer_v1_button(ptr, now_ms(), btn, 1);
		zwlr_virtual_pointer_v1_frame(ptr);
		wl_display_roundtrip(dp);
		sleep_ms(40);
		zwlr_virtual_pointer_v1_button(ptr, now_ms(), btn, 0);
		zwlr_virtual_pointer_v1_frame(ptr);
	} else if (strcmp(argv[1], "dblclick") == 0) {
		uint32_t btn = argc > 4 ? (uint32_t)atoi(argv[4]) : BTN_LEFT;
		abs_move(ptr, x, y);
		wl_display_roundtrip(dp);
		sleep_ms(30);
		for (int i = 0; i < 2; i++) {
			zwlr_virtual_pointer_v1_button(ptr, now_ms(), btn, 1);
			zwlr_virtual_pointer_v1_frame(ptr);
			wl_display_roundtrip(dp);
			sleep_ms(30);
			zwlr_virtual_pointer_v1_button(ptr, now_ms(), btn, 0);
			zwlr_virtual_pointer_v1_frame(ptr);
			wl_display_roundtrip(dp);
			if (i == 0)
				sleep_ms(50);
		}
	} else if (strcmp(argv[1], "scroll") == 0 && argc >= 5) {
		double steps = atof(argv[4]);
		abs_move(ptr, x, y);
		wl_display_roundtrip(dp);
		sleep_ms(30);
		zwlr_virtual_pointer_v1_axis_source(ptr, WL_POINTER_AXIS_SOURCE_WHEEL);
		zwlr_virtual_pointer_v1_axis(ptr, now_ms(),
			WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_double(steps));
		zwlr_virtual_pointer_v1_frame(ptr);
		wl_display_roundtrip(dp);
	} else if (strcmp(argv[1], "drag") == 0 && argc >= 6) {
		int x2 = atoi(argv[4]), y2 = atoi(argv[5]);
		abs_move(ptr, x, y);
		wl_display_roundtrip(dp);
		sleep_ms(30);
		zwlr_virtual_pointer_v1_button(ptr, now_ms(), BTN_LEFT, 1);
		zwlr_virtual_pointer_v1_frame(ptr);
		wl_display_roundtrip(dp);
		sleep_ms(30);
		for (int i = 1; i <= 12; i++) {
			int ix = x + (x2 - x) * i / 12;
			int iy = y + (y2 - y) * i / 12;
			abs_move(ptr, ix, iy);
			wl_display_roundtrip(dp);
			sleep_ms(25);
		}
		zwlr_virtual_pointer_v1_button(ptr, now_ms(), BTN_LEFT, 0);
		zwlr_virtual_pointer_v1_frame(ptr);
	} else {
		fprintf(stderr, "vptr: bad command\n");
		return 2;
	}
	wl_display_roundtrip(dp);
	sleep_ms(150);
	wl_display_roundtrip(dp);
	zwlr_virtual_pointer_v1_destroy(ptr);
	wl_display_roundtrip(dp);
	wl_display_disconnect(dp);
	return 0;
}
