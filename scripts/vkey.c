/* Minimal virtual keyboard injector for Polaris headless UI tests.
 * Requires the compositor to run with POLARIS_VIRTUAL_INPUT=1.
 * Usage: vkey type TEXT | key NAME | combo ctrl NAME
 * Keys are typed with the default XKB keymap, using Shift for level-1
 * symbols. NAME is a single character or Return, Escape, BackSpace.
 * SPDX-License-Identifier: MIT */
#define _GNU_SOURCE
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include "wlr-virtual-keyboard-unstable-v1-client-protocol.h"

static struct zwp_virtual_keyboard_manager_v1 *mgr;
static struct wl_seat *seat;
static struct xkb_keymap *keymap;
static uint32_t shift_mask, ctrl_mask, alt_mask, super_mask;

static void reg_global(void *d, struct wl_registry *r, uint32_t name,
		const char *iface, uint32_t ver) {
	(void)d;
	if (strcmp(iface, "zwp_virtual_keyboard_manager_v1") == 0)
		mgr = wl_registry_bind(r, name, &zwp_virtual_keyboard_manager_v1_interface, 1);
	else if (strcmp(iface, "wl_seat") == 0 && !seat)
		seat = wl_registry_bind(r, name, &wl_seat_interface, 1);
}
static void reg_remove(void *d, struct wl_registry *r, uint32_t name) {
	(void)d; (void)r; (void)name;
}
static const struct wl_registry_listener reg_l = { reg_global, reg_remove };

static long now_ms(void) {
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return ts.tv_sec * 1000L + ts.tv_nsec / 1000000L;
}

static void sleep_ms(long ms) {
	struct timespec ts = { ms / 1000, (ms % 1000) * 1000000L };
	nanosleep(&ts, NULL);
}

static uint32_t find_keycode(xkb_keysym_t sym, int *needs_shift) {
	*needs_shift = 0;
	for (xkb_keycode_t kc = 9; kc < 256; kc++) {
		const xkb_keysym_t *syms = NULL;
		int n = xkb_keymap_key_get_syms_by_level(keymap, kc, 0, 0, &syms);
		for (int i = 0; i < n; i++) {
			if (syms[i] == sym) {
				*needs_shift = 0;
				return (uint32_t)(kc - 8);
			}
		}
	}
	for (xkb_keycode_t kc = 9; kc < 256; kc++) {
		const xkb_keysym_t *syms = NULL;
		int n = xkb_keymap_key_get_syms_by_level(keymap, kc, 0, 1, &syms);
		for (int i = 0; i < n; i++) {
			if (syms[i] == sym) {
				*needs_shift = 1;
				return (uint32_t)(kc - 8);
			}
		}
	}
	return 0;
}

static void set_mods(struct wl_display *dp, struct zwp_virtual_keyboard_v1 *vk,
		uint32_t depressed) {
	zwp_virtual_keyboard_v1_modifiers(vk, depressed, 0, 0, 0);
	wl_display_roundtrip(dp);
}

static void tap(struct wl_display *dp, struct zwp_virtual_keyboard_v1 *vk, uint32_t key) {
	zwp_virtual_keyboard_v1_key(vk, (uint32_t)now_ms(), key, 1);
	wl_display_roundtrip(dp);
	sleep_ms(18);
	zwp_virtual_keyboard_v1_key(vk, (uint32_t)now_ms(), key, 0);
	wl_display_roundtrip(dp);
	sleep_ms(18);
}

static int tap_sym(struct wl_display *dp, struct zwp_virtual_keyboard_v1 *vk,
		xkb_keysym_t sym, int shift_held) {
	int shift = 0;
	uint32_t kc = find_keycode(sym, &shift);
	if (!kc) {
		fprintf(stderr, "vkey: no keycode for keysym 0x%x\n", (unsigned)sym);
		return -1;
	}
	if (shift && !shift_held)
		set_mods(dp, vk, shift_mask);
	uint32_t key = kc;
	zwp_virtual_keyboard_v1_key(vk, (uint32_t)now_ms(), key, 1);
	wl_display_roundtrip(dp);
	sleep_ms(18);
	zwp_virtual_keyboard_v1_key(vk, (uint32_t)now_ms(), key, 0);
	wl_display_roundtrip(dp);
	sleep_ms(18);
	if (shift && !shift_held)
		set_mods(dp, vk, 0);
	return 0;
}

static xkb_keysym_t named_sym(const char *name) {
	if (strcmp(name, "Return") == 0 || strcmp(name, "Enter") == 0)
		return XKB_KEY_Return;
	if (strcmp(name, "Escape") == 0 || strcmp(name, "Esc") == 0)
		return XKB_KEY_Escape;
	if (strcmp(name, "BackSpace") == 0 || strcmp(name, "Backspace") == 0)
		return XKB_KEY_BackSpace;
	if (strcmp(name, "Tab") == 0)
		return XKB_KEY_Tab;
	if (strcmp(name, "space") == 0)
		return XKB_KEY_space;
	if (strcmp(name, "Left") == 0)
		return XKB_KEY_Left;
	if (strcmp(name, "Right") == 0)
		return XKB_KEY_Right;
	if (strcmp(name, "Up") == 0)
		return XKB_KEY_Up;
	if (strcmp(name, "Down") == 0)
		return XKB_KEY_Down;
	if (strcmp(name, "Home") == 0)
		return XKB_KEY_Home;
	if (strcmp(name, "End") == 0)
		return XKB_KEY_End;
	if (strcmp(name, "Delete") == 0)
		return XKB_KEY_Delete;
	if (strcmp(name, "Print") == 0)
		return XKB_KEY_Print;
	if (strcmp(name, "grave") == 0)
		return XKB_KEY_grave;
	if (strlen(name) == 1)
		return (xkb_keysym_t)(unsigned char)name[0];
	return XKB_KEY_NoSymbol;
}

/* Sends a real key press/release for a modifier keysym (Shift_L etc). */
static void mod_key(struct wl_display *dp, struct zwp_virtual_keyboard_v1 *vk,
		xkb_keysym_t sym, int down) {
	int dummy = 0;
	uint32_t kc = find_keycode(sym, &dummy);
	if (!kc)
		return;
	zwp_virtual_keyboard_v1_key(vk, (uint32_t)now_ms(), kc, down ? 1u : 0u);
	wl_display_roundtrip(dp);
	sleep_ms(8);
}

/* combo MODS KEY: MODS is a comma or plus separated list of shift, ctrl,
 * alt, super. Sends real modifier key events so overlays like Alt+Tab see
 * the held modifier release. */
static int do_combo(struct wl_display *dp, struct zwp_virtual_keyboard_v1 *vk,
		const char *mods, const char *keyname) {
	uint32_t mask = 0;
	xkb_keysym_t modsyms[4];
	int nmods = 0;
	char buf[128];
	snprintf(buf, sizeof(buf), "%s", mods);
	char *save = NULL;
	for (char *tok = strtok_r(buf, ",+", &save); tok; tok = strtok_r(NULL, ",+", &save)) {
		xkb_keysym_t ms = XKB_KEY_NoSymbol;
		uint32_t bit = 0;
		if (strcasecmp(tok, "shift") == 0) {
			ms = XKB_KEY_Shift_L; bit = shift_mask;
		} else if (strcasecmp(tok, "ctrl") == 0 || strcasecmp(tok, "control") == 0) {
			ms = XKB_KEY_Control_L; bit = ctrl_mask;
		} else if (strcasecmp(tok, "alt") == 0) {
			ms = XKB_KEY_Alt_L; bit = alt_mask;
		} else if (strcasecmp(tok, "super") == 0 || strcasecmp(tok, "logo") == 0 ||
				strcasecmp(tok, "meta") == 0 || strcasecmp(tok, "win") == 0) {
			ms = XKB_KEY_Super_L; bit = super_mask;
		} else {
			fprintf(stderr, "vkey: unknown modifier '%s'\n", tok);
			return -1;
		}
		if (nmods >= 4)
			return -1;
		modsyms[nmods++] = ms;
		mask |= bit;
	}
	xkb_keysym_t sym = named_sym(keyname);
	int shift = 0;
	uint32_t key = find_keycode(sym, &shift);
	if (!key) {
		fprintf(stderr, "vkey: no keycode for '%s'\n", keyname);
		return -1;
	}
	for (int i = 0; i < nmods; i++)
		mod_key(dp, vk, modsyms[i], 1);
	set_mods(dp, vk, mask);
	tap(dp, vk, key);
	set_mods(dp, vk, 0);
	for (int i = nmods - 1; i >= 0; i--)
		mod_key(dp, vk, modsyms[i], 0);
	return 0;
}

int main(int argc, char **argv) {
	if (argc < 3) {
		fprintf(stderr, "usage: vkey type TEXT | key NAME | combo ctrl NAME\n");
		return 2;
	}
	struct wl_display *dp = wl_display_connect(NULL);
	if (!dp) {
		fprintf(stderr, "vkey: no Wayland display\n");
		return 1;
	}
	struct wl_registry *reg = wl_display_get_registry(dp);
	wl_registry_add_listener(reg, &reg_l, NULL);
	wl_display_roundtrip(dp);
	wl_display_roundtrip(dp);
	if (!mgr || !seat) {
		fprintf(stderr, "vkey: virtual keyboard manager unavailable\n");
		return 1;
	}
	struct xkb_context *ctx = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
	keymap = xkb_keymap_new_from_names(ctx, NULL, XKB_KEYMAP_COMPILE_NO_FLAGS);
	if (!ctx || !keymap) {
		fprintf(stderr, "vkey: cannot create default keymap\n");
		return 1;
	}
	int shift_idx = xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_SHIFT);
	int ctrl_idx = xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_CTRL);
	int alt_idx = xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_ALT);
	int super_idx = xkb_keymap_mod_get_index(keymap, XKB_MOD_NAME_LOGO);
	shift_mask = shift_idx >= 0 ? (1u << shift_idx) : 0;
	ctrl_mask = ctrl_idx >= 0 ? (1u << ctrl_idx) : 0;
	alt_mask = alt_idx >= 0 ? (1u << alt_idx) : 0;
	super_mask = super_idx >= 0 ? (1u << super_idx) : 0;
	char *map = xkb_keymap_get_as_string(keymap, XKB_KEYMAP_FORMAT_TEXT_V1);
	if (!map)
		return 1;
	size_t map_len = strlen(map) + 1;
	int fd = (int)syscall(SYS_memfd_create, "vkey-keymap", 1u);
	if (fd < 0 || ftruncate(fd, (off_t)map_len) != 0) {
		fprintf(stderr, "vkey: keymap fd failed\n");
		return 1;
	}
	void *m = mmap(NULL, map_len, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
	if (m == MAP_FAILED)
		return 1;
	memcpy(m, map, map_len);
	munmap(m, map_len);
	struct zwp_virtual_keyboard_v1 *vk =
		zwp_virtual_keyboard_manager_v1_create_virtual_keyboard(mgr, seat);
	zwp_virtual_keyboard_v1_keymap(vk, WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1, fd, (uint32_t)map_len);
	close(fd);
	free(map);
	wl_display_roundtrip(dp);
	sleep_ms(60);

	int rc = 0;
	if (strcmp(argv[1], "type") == 0) {
		const char *p = argv[2];
		int shift = 0;
		while (*p && rc == 0) {
			uint32_t cp = (unsigned char)*p;
			int extra = 0;
			if (cp < 0x80) {
				extra = 0;
			} else if ((cp & 0xE0) == 0xC0) {
				cp &= 0x1F; extra = 1;
			} else if ((cp & 0xF0) == 0xE0) {
				cp &= 0x0F; extra = 2;
			} else if ((cp & 0xF8) == 0xF0) {
				cp &= 0x07; extra = 3;
			}
			for (int i = 0; i < extra && p[1]; i++) {
				p++;
				cp = (cp << 6) | ((unsigned char)*p & 0x3F);
			}
			p++;
			if (cp == '\n') {
				rc = tap_sym(dp, vk, XKB_KEY_Return, 0);
				continue;
			}
			xkb_keysym_t sym = xkb_utf32_to_keysym(cp);
			if (sym == XKB_KEY_NoSymbol) {
				fprintf(stderr, "vkey: unsupported character U+%04X\n", cp);
				rc = -1;
				break;
			}
			/* Shift is sent inside tap_sym for level-1 symbols. */
			(void)shift;
			rc = tap_sym(dp, vk, sym, 0);
		}
	} else if (strcmp(argv[1], "key") == 0) {
		xkb_keysym_t sym = named_sym(argv[2]);
		if (sym == XKB_KEY_NoSymbol)
			rc = -1;
		else
			rc = tap_sym(dp, vk, sym, 0);
	} else if (strcmp(argv[1], "combo") == 0 && argc >= 4) {
		rc = do_combo(dp, vk, argv[2], argv[3]);
	} else {
		fprintf(stderr, "vkey: bad command\n");
		rc = 2;
	}
	sleep_ms(80);
	wl_display_roundtrip(dp);
	zwp_virtual_keyboard_v1_destroy(vk);
	wl_display_roundtrip(dp);
	wl_display_disconnect(dp);
	xkb_keymap_unref(keymap);
	xkb_context_unref(ctx);
	return rc ? 1 : 0;
}
