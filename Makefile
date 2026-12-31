.DEFAULT_GOAL := all
# Polaris — C99/Wayland window manager, bar, launcher, settings and control tool.

CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

BUILD ?= build
CFLAGS ?= -O2 -g
WARNINGS := -Wall -Wextra -Werror
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -DWLR_USE_UNSTABLE -Isrc/common -Isrc/ui -I$(BUILD)/generated
LDFLAGS ?=

COMMON_PKGS := wayland-client cairo xkbcommon
WLROOTS_PKGS := wlroots-0.20 wayland-server pixman-1 xkbcommon cairo pangocairo libinput libdrm
UI_PKGS := cairo pangocairo pango wayland-client xkbcommon
ICON_PKGS := librsvg-2.0

COMMON_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(COMMON_PKGS))
COMMON_LIBS := $(shell $(PKG_CONFIG) --libs $(COMMON_PKGS))
WLROOTS_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(WLROOTS_PKGS) 2>/dev/null)
# SceneFX 0.5 provides the wlroots-compatible scene graph with GPU blur,
# rounded corners and shadows. Only the compositor links it.
SCENEFX_CFLAGS := $(shell $(PKG_CONFIG) --cflags scenefx-0.5)
SCENEFX_LIBS := $(shell $(PKG_CONFIG) --libs scenefx-0.5)
WLROOTS_LIBS := $(shell $(PKG_CONFIG) --libs wlroots-0.20 wayland-server pixman-1 xkbcommon cairo pangocairo libinput libdrm 2>/dev/null) -lwayland-server -lm
UI_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(UI_PKGS))
UI_LIBS := $(shell $(PKG_CONFIG) --libs $(UI_PKGS)) -lm
ICON_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(ICON_PKGS))
ICON_LIBS := $(shell $(PKG_CONFIG) --libs $(ICON_PKGS))
PAM_CFLAGS := $(shell $(PKG_CONFIG) --cflags pam 2>/dev/null)
PAM_LIBS := $(shell $(PKG_CONFIG) --libs pam 2>/dev/null || echo -lpam) -lpthread
# gdk-pixbuf decodes wallpaper images (PNG/JPG/WebP/...) in the compositor and the
# wallpaper picker only; the rest of Polaris stays free of it.
GDK_PIXBUF_CFLAGS := $(shell $(PKG_CONFIG) --cflags gdk-pixbuf-2.0)
GDK_PIXBUF_LIBS := $(shell $(PKG_CONFIG) --libs gdk-pixbuf-2.0)
MATH_LIBS := -lm
NOTIFY_LIBS := $(shell $(PKG_CONFIG) --libs libsystemd 2>/dev/null)

ALL_CFLAGS := $(WARNINGS) $(CFLAGS) $(CPPFLAGS)
DEPS :=

# ---------------------------------------------------------------- generated protocol glue
$(BUILD)/generated/xdg-shell-client-protocol.h: protocols/xdg-shell.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD)/generated/xdg-shell-protocol.c: protocols/xdg-shell.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD)/generated/wlr-layer-shell-unstable-v1-protocol.h: protocols/wlr-layer-shell-unstable-v1.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) server-header $< $@

$(BUILD)/generated/wlr-layer-shell-unstable-v1-protocol.c: protocols/wlr-layer-shell-unstable-v1.xml $(BUILD)/generated/wlr-layer-shell-unstable-v1-protocol.h
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD)/generated/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h: protocols/wlr-foreign-toplevel-management-unstable-v1.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD)/generated/wlr-foreign-toplevel-management-unstable-v1-protocol.c: protocols/wlr-foreign-toplevel-management-unstable-v1.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD)/generated/wlr-screencopy-unstable-v1-client-protocol.h: protocols/wlr-screencopy-unstable-v1.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD)/generated/wlr-screencopy-unstable-v1-protocol.c: protocols/wlr-screencopy-unstable-v1.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) private-code $< $@

$(BUILD)/generated/ext-session-lock-v1-client-protocol.h: protocols/ext-session-lock-v1.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD)/generated/ext-session-lock-v1-protocol.c: protocols/ext-session-lock-v1.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) private-code $< $@

GEN_OBJS := $(BUILD)/obj/generated/wlr-layer-shell-unstable-v1-protocol.o $(BUILD)/obj/generated/xdg-shell-protocol.o
PROTO_GEN := $(BUILD)/generated/wlr-foreign-toplevel-management-unstable-v1-client-protocol.h 	$(BUILD)/generated/wlr-foreign-toplevel-management-unstable-v1-protocol.c 	$(BUILD)/generated/wlr-screencopy-unstable-v1-client-protocol.h 	$(BUILD)/generated/wlr-screencopy-unstable-v1-protocol.c

$(BUILD)/obj/generated/%.o: $(BUILD)/generated/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) $(WLROOTS_CFLAGS) -c $< -o $@

# ---------------------------------------------------------------- common library
COMMON_SRCS := \
	src/common/log.c \
	src/common/util.c \
	src/common/config.c \
	src/common/apps.c \
	src/common/ipc.c \
	src/common/desktop.c \
	src/common/theme.c \
	src/common/state.c \
	src/common/glass.c \
	src/common/shellstyle.c \
	src/common/water.c \
	src/common/wallpaper.c \
	src/common/atlas_mesh.c \
	src/common/clockcore.c \
	src/common/locklayout.c \
	src/common/mediameta.c

COMMON_OBJS := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(COMMON_SRCS))
WALLPAPER_PIX_OBJ := $(BUILD)/obj/common/wallpaper_pix.o
$(WALLPAPER_PIX_OBJ): src/common/wallpaper_pix.c
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) $(GDK_PIXBUF_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/compositor/%.o: src/compositor/%.c $(BUILD)/generated/wlr-layer-shell-unstable-v1-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) $(WLROOTS_CFLAGS) $(SCENEFX_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/bar/%.o: src/bar/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/launcher/%.o: src/launcher/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/settings/%.o: src/settings/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/clock/%.o: src/clock/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/panel/%.o: src/panel/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/desktop/%.o: src/desktop/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/wallpaper/%.o: src/wallpaper/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) $(GDK_PIXBUF_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/ui/%.o: src/ui/%.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/lock/%.o: src/lock/%.c $(BUILD)/generated/ext-session-lock-v1-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) $(GDK_PIXBUF_CFLAGS) $(PAM_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/ctl/%.o: src/ctl/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/obj/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/libpolaris-common.a: $(COMMON_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

# ---------------------------------------------------------------- binaries
BINS := polaris polaris-bar polaris-launcher polaris-panel polaris-clip polaris-settings polaris-ctl polaris-clock polaris-desktop polaris-wallpaper polaris-lock

all: $(addprefix $(BUILD)/,$(BINS)) $(PROTO_GEN)

COMPOSITOR_SRCS := main.c output.c input.c xdg.c wm.c ipc.c state.c server.c titlebar.c menu.c area.c services.c notify.c notifydbus.c osd.c foreign.c nightlight.c systemtheme.c look.c mesh.c stall.c confirm.c fx.c extras.c frames.c shotfx.c shotjob.c pindrag.c lock.c media.c tray.c
COMPOSITOR_OBJS := $(patsubst %.c,$(BUILD)/obj/compositor/%.o,$(COMPOSITOR_SRCS))

$(BUILD)/polaris: $(COMPOSITOR_OBJS) $(WALLPAPER_PIX_OBJ) $(BUILD)/libpolaris-common.a $(GEN_OBJS) $(BUILD)/generated/wlr-layer-shell-unstable-v1-protocol.h
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(SCENEFX_LIBS) $(WLROOTS_LIBS) $(COMMON_LIBS) $(MATH_LIBS) $(NOTIFY_LIBS) $(GDK_PIXBUF_LIBS)

UI_SRCS := ui.c
UI_OBJS := $(patsubst %.c,$(BUILD)/obj/ui/%.o,$(UI_SRCS))
# Icon lookup/rendering (librsvg) is linked only into clients that draw app icons,
# so the other UI clients stay free of the extra library and its memory footprint.
ICON_OBJ := $(BUILD)/obj/ui/icons.o
$(ICON_OBJ): src/ui/icons.c $(BUILD)/generated/xdg-shell-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(UI_CFLAGS) $(ICON_CFLAGS) -MMD -MP -c $< -o $@
XDG_CLIENT_OBJS := $(BUILD)/obj/generated/xdg-shell-protocol.o

$(BUILD)/polaris-bar: $(BUILD)/obj/bar/main.o $(UI_OBJS) $(ICON_OBJ) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS) $(ICON_LIBS)

$(BUILD)/polaris-launcher: $(BUILD)/obj/launcher/main.o $(UI_OBJS) $(ICON_OBJ) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS) $(ICON_LIBS)

$(BUILD)/polaris-settings: $(BUILD)/obj/settings/main.o $(UI_OBJS) $(ICON_OBJ) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS) $(ICON_LIBS)

$(BUILD)/polaris-panel: $(BUILD)/obj/panel/main.o $(UI_OBJS) $(ICON_OBJ) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS) $(ICON_LIBS)

$(BUILD)/polaris-clip: $(BUILD)/obj/clip/main.o $(UI_OBJS) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS)

$(BUILD)/polaris-desktop: $(BUILD)/obj/desktop/main.o $(UI_OBJS) $(ICON_OBJ) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS) $(ICON_LIBS)

$(BUILD)/polaris-clock: $(BUILD)/obj/clock/main.o $(UI_OBJS) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS)

$(BUILD)/polaris-wallpaper: $(BUILD)/obj/wallpaper/main.o $(UI_OBJS) $(WALLPAPER_PIX_OBJ) $(BUILD)/libpolaris-common.a $(XDG_CLIENT_OBJS)
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS) $(GDK_PIXBUF_LIBS)

$(BUILD)/polaris-ctl: $(BUILD)/obj/ctl/main.o $(BUILD)/libpolaris-common.a
	$(CC) $(LDFLAGS) -o $@ $^ $(COMMON_LIBS)

# Native session-lock manager: one client for every output, PAM via libpam,
# cairo/pango glass drawing derived from the current wallpaper and theme.
LOCK_SRCS := main.c auth.c lockcore.c stats.c draw.c
LOCK_OBJS := $(patsubst %.c,$(BUILD)/obj/lock/%.o,$(LOCK_SRCS))
EXT_LOCK_OBJ := $(BUILD)/obj/generated/ext-session-lock-v1-protocol.o
$(EXT_LOCK_OBJ): $(BUILD)/generated/ext-session-lock-v1-protocol.c $(BUILD)/generated/ext-session-lock-v1-client-protocol.h
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) -c $< -o $@

$(BUILD)/polaris-lock: $(LOCK_OBJS) $(WALLPAPER_PIX_OBJ) $(EXT_LOCK_OBJ) $(BUILD)/libpolaris-common.a
	$(CC) $(LDFLAGS) -o $@ $(filter %.o %.a,$^) $(UI_LIBS) $(GDK_PIXBUF_LIBS) $(COMMON_LIBS) $(PAM_LIBS) $(MATH_LIBS)

# ---------------------------------------------------------------- tests
TESTS := test_util test_config test_theme test_apps test_ipc test_desktop test_state test_wallpaper test_clock test_mesh test_shellstyle test_lock test_locklayout test_mediameta
TEST_BINS := $(addprefix $(BUILD)/tests/,$(TESTS))

$(BUILD)/tests/test_lock: tests/test_lock.c $(BUILD)/obj/lock/auth.o $(BUILD)/obj/lock/lockcore.o $(BUILD)/obj/lock/stats.o $(BUILD)/libpolaris-common.a
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) $(PAM_CFLAGS) -Isrc/lock -Itests -o $@ tests/test_lock.c $(BUILD)/obj/lock/auth.o $(BUILD)/obj/lock/lockcore.o $(BUILD)/obj/lock/stats.o $(BUILD)/libpolaris-common.a $(COMMON_LIBS) $(PAM_LIBS) $(MATH_LIBS)

$(BUILD)/tests/%: tests/%.c $(BUILD)/libpolaris-common.a
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) -Itests -o $@ $< $(BUILD)/libpolaris-common.a $(COMMON_LIBS) $(MATH_LIBS)

test: $(TEST_BINS)
	@for t in $(TEST_BINS); do \
		echo "RUN $$t"; \
		timeout 20 $$t || exit 1; \
	done
	@echo "ALL TESTS PASSED"

# ---------------------------------------------------------------- sanitizer build
asan:
	$(MAKE) BUILD=$(BUILD)-asan \
		CFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer" \
		LDFLAGS="-fsanitize=address,undefined" all test

# ---------------------------------------------------------------- install
PREFIX ?= /usr/local
BINDIR ?= $(PREFIX)/bin
SESSIONDIR ?= $(PREFIX)/share/wayland-sessions
APPDIR ?= $(PREFIX)/share/applications
ICONDIR ?= $(PREFIX)/share/polaris/icons/iconoir
PORTALCONFDIR ?= $(PREFIX)/share/xdg-desktop-portal
DESTDIR ?=

install: all
	@for b in $(BINS); do install -Dm755 "$(BUILD)/$$b" "$(DESTDIR)$(BINDIR)/$$b" || exit 1; done
	install -Dm755 contrib/polaris-session "$(DESTDIR)$(BINDIR)/polaris-session"
	@mkdir -p "$(DESTDIR)$(SESSIONDIR)"
	@sed -e 's|^Exec=.*|Exec=$(BINDIR)/polaris-session|' 		-e 's|^TryExec=.*|TryExec=$(BINDIR)/polaris-session|' 		contrib/polaris.desktop > "$(DESTDIR)$(SESSIONDIR)/polaris.desktop"
	@chmod 644 "$(DESTDIR)$(SESSIONDIR)/polaris.desktop"
	install -Dm644 contrib/polaris-settings.desktop "$(DESTDIR)$(APPDIR)/polaris-settings.desktop"
	install -Dm644 contrib/polaris-clock.desktop "$(DESTDIR)$(APPDIR)/polaris-clock.desktop"
	install -Dm644 contrib/polaris-portals.conf "$(DESTDIR)$(PORTALCONFDIR)/polaris-portals.conf"
	@for f in assets/icons/iconoir/*.svg assets/icons/iconoir/LICENSE assets/icons/README.md; do \
		install -Dm644 "$$f" "$(DESTDIR)$(ICONDIR)/$${f##*/}" || exit 1; \
	done
	@echo "installed $(BINS) and polaris-session in $(DESTDIR)$(BINDIR)"
	@echo "installed session entry $(DESTDIR)$(SESSIONDIR)/polaris.desktop"
	@echo "installed app entry $(DESTDIR)$(APPDIR)/polaris-settings.desktop"
	@echo "installed app entry $(DESTDIR)$(APPDIR)/polaris-clock.desktop"
	@echo "installed portal config $(DESTDIR)$(PORTALCONFDIR)/polaris-portals.conf"
	@echo "installed bundled icons in $(DESTDIR)$(ICONDIR)"

uninstall:
	@for b in $(BINS) polaris-session; do rm -f "$(DESTDIR)$(BINDIR)/$$b"; done
	rm -f "$(DESTDIR)$(SESSIONDIR)/polaris.desktop"
	rm -f "$(DESTDIR)$(APPDIR)/polaris-settings.desktop"
	rm -f "$(DESTDIR)$(APPDIR)/polaris-clock.desktop"
	rm -f "$(DESTDIR)$(PORTALCONFDIR)/polaris-portals.conf"
	rm -f "$(DESTDIR)$(ICONDIR)"/*.svg "$(DESTDIR)$(ICONDIR)/LICENSE" "$(DESTDIR)$(ICONDIR)/README.md"
	-rmdir "$(DESTDIR)$(ICONDIR)" 2>/dev/null || true

clean:
	rm -rf $(BUILD) $(BUILD)-asan

-include $(COMMON_OBJS:.o=.d) $(WALLPAPER_PIX_OBJ:.o=.d)
-include $(patsubst src/%.c,$(BUILD)/obj/%.d,$(filter src/compositor/% src/bar/% src/launcher/% src/panel/% src/clip/% src/desktop/% src/settings/% src/ctl/% src/ui/% src/clock/% src/wallpaper/% src/lock/%,$(wildcard src/*/*.c)))

.PHONY: all test asan clean install uninstall
