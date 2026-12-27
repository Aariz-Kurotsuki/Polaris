.DEFAULT_GOAL := all
# Polaris — C99/Wayland window manager, bar, launcher, settings and control tool.

CC ?= cc
PKG_CONFIG ?= pkg-config
WAYLAND_SCANNER ?= wayland-scanner

BUILD ?= build
CFLAGS ?= -O2 -g
WARNINGS := -Wall -Wextra -Werror
CPPFLAGS += -D_POSIX_C_SOURCE=200809L -Isrc/common -I$(BUILD)/generated
LDFLAGS ?=

COMMON_PKGS := wayland-client cairo xkbcommon
WLROOTS_PKGS := wlroots-0.20 wayland-server pixman-1 xkbcommon cairo pangocairo libinput libdrm
UI_PKGS := cairo pangocairo pango wayland-client xkbcommon

COMMON_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(COMMON_PKGS))
COMMON_LIBS := $(shell $(PKG_CONFIG) --libs $(COMMON_PKGS))
WLROOTS_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(WLROOTS_PKGS) 2>/dev/null)
WLROOTS_LIBS := $(shell $(PKG_CONFIG) --libs wlroots-0.20 wayland-server pixman-1 xkbcommon 2>/dev/null)
UI_CFLAGS := $(shell $(PKG_CONFIG) --cflags $(UI_PKGS))
UI_LIBS := $(shell $(PKG_CONFIG) --libs $(UI_PKGS)) -lm
MATH_LIBS := -lm

ALL_CFLAGS := $(WARNINGS) $(CFLAGS) $(CPPFLAGS)
DEPS :=

# ---------------------------------------------------------------- generated protocol glue
$(BUILD)/generated/xdg-shell-client-protocol.h: protocols/xdg-shell.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) client-header $< $@

$(BUILD)/generated/xdg-shell-protocol.c: protocols/xdg-shell.xml
	@mkdir -p $(dir $@)
	$(WAYLAND_SCANNER) private-code $< $@

# ---------------------------------------------------------------- common library
COMMON_SRCS := \
	src/common/log.c \
	src/common/util.c \
	src/common/config.c \
	src/common/ipc.c \
	src/common/desktop.c \
	src/common/theme.c \
	src/common/state.c

COMMON_OBJS := $(patsubst src/%.c,$(BUILD)/obj/%.o,$(COMMON_SRCS))

$(BUILD)/obj/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(ALL_CFLAGS) $(COMMON_CFLAGS) -MMD -MP -c $< -o $@

$(BUILD)/libpolaris-common.a: $(COMMON_OBJS)
	@mkdir -p $(dir $@)
	$(AR) rcs $@ $^

# ---------------------------------------------------------------- binaries
BINS := polaris polaris-bar polaris-launcher polaris-settings polaris-ctl

all: $(addprefix $(BUILD)/,$(BINS))

$(BUILD)/polaris: $(BUILD)/obj/compositor/main.o $(BUILD)/libpolaris-common.a
	$(CC) $(LDFLAGS) -o $@ $^ $(COMMON_LIBS) $(MATH_LIBS)

$(BUILD)/polaris-bar: $(BUILD)/obj/bar/main.o $(BUILD)/libpolaris-common.a
	$(CC) $(LDFLAGS) -o $@ $^ $(UI_LIBS)

$(BUILD)/polaris-launcher: $(BUILD)/obj/launcher/main.o $(BUILD)/libpolaris-common.a
	$(CC) $(LDFLAGS) -o $@ $^ $(UI_LIBS)

$(BUILD)/polaris-settings: $(BUILD)/obj/settings/main.o $(BUILD)/libpolaris-common.a
	$(CC) $(LDFLAGS) -o $@ $^ $(UI_LIBS)

$(BUILD)/polaris-ctl: $(BUILD)/obj/ctl/main.o $(BUILD)/libpolaris-common.a
	$(CC) $(LDFLAGS) -o $@ $^ $(COMMON_LIBS)

# ---------------------------------------------------------------- tests
TESTS := test_util test_config test_ipc test_desktop test_state
TEST_BINS := $(addprefix $(BUILD)/tests/,$(TESTS))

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

clean:
	rm -rf $(BUILD) $(BUILD)-asan

-include $(COMMON_OBJS:.o=.d)
-include $(patsubst src/%.c,$(BUILD)/obj/%.d,$(filter src/compositor/% src/bar/% src/launcher/% src/settings/% src/ctl/%,$(wildcard src/*/*.c)))

.PHONY: all test asan clean
