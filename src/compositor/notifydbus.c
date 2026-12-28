#include "server.h"
#include "util.h"
#include "log.h"

#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <systemd/sd-bus.h>
#include <time.h>
#include <wayland-server-core.h>

#define NOTIF_BUS_NAME "org.freedesktop.Notifications"
#define NOTIF_OBJ_PATH "/org/freedesktop/Notifications"

static int bus_dispatch(struct polaris_server *s);

static int notif_bus_fd_cb(int fd, uint32_t mask, void *data) {
	(void)fd;
	(void)mask;
	struct polaris_server *s = data;
	if (s && s->notif_bus)
		bus_dispatch(s);
	return 0;
}

static int notif_bus_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (s && s->notif_bus)
		bus_dispatch(s);
	return 0;
}

static void bus_update_sources(struct polaris_server *s) {
	struct sd_bus *bus = s->notif_bus;
	if (!bus)
		return;
	uint64_t timeout = 0;
	int r = sd_bus_get_timeout(bus, &timeout);
	if (r < 0)
		timeout = 0;
	if (s->notif_bus_timer) {
		if (timeout == UINT64_MAX) {
			wl_event_source_timer_update(s->notif_bus_timer, 0);
		} else {
			struct timespec ts;
			clock_gettime(CLOCK_MONOTONIC, &ts);
			uint64_t now = (uint64_t)ts.tv_sec * 1000000 + (uint64_t)ts.tv_nsec / 1000;
			int delay_ms = timeout > now ? (int)((timeout - now + 999) / 1000) : 0;
			if (delay_ms < 1)
				delay_ms = 1;
			if (delay_ms > 600000)
				delay_ms = 600000;
			wl_event_source_timer_update(s->notif_bus_timer, delay_ms);
		}
	}
	if (s->notif_bus_fd) {
		int events = sd_bus_get_events(bus);
		uint32_t mask = 0;
		if (events < 0)
			events = POLLIN;
		if (events & POLLIN)
			mask |= WL_EVENT_READABLE;
		if (events & POLLOUT)
			mask |= WL_EVENT_WRITABLE;
		if (!mask)
			mask = WL_EVENT_READABLE;
		wl_event_source_fd_update(s->notif_bus_fd, mask);
	}
}

static int bus_dispatch(struct polaris_server *s) {
	if (!s || !s->notif_bus)
		return 0;
	int r;
	do {
		r = sd_bus_process(s->notif_bus, NULL);
	} while (r > 0);
	if (r < 0) {
		LOG_DEBUG("notifications bus disconnected: %s", strerror(-r));
		notif_dbus_fini(s);
		return 0;
	}
	bus_update_sources(s);
	return 0;
}

static int method_get_capabilities(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)userdata;
	(void)ret_error;
	sd_bus_message *reply = NULL;
	int r = sd_bus_message_new_method_return(m, &reply);
	if (r < 0)
		return r;
	r = sd_bus_message_open_container(reply, 'a', "s");
	if (r < 0) {
		sd_bus_message_unref(reply);
		return r;
	}
	r = sd_bus_message_append(reply, "s", "body");
	if (r >= 0)
		r = sd_bus_message_close_container(reply);
	if (r < 0) {
		sd_bus_message_unref(reply);
		return r;
	}
	r = sd_bus_send(NULL, reply, NULL);
	sd_bus_message_unref(reply);
	return r;
}

static int method_get_server_information(sd_bus_message *m, void *userdata,
		sd_bus_error *ret_error) {
	(void)userdata;
	(void)ret_error;
	return sd_bus_reply_method_return(m, "ssss", "Polaris", "Polaris", "0.2", "1.2");
}

static int method_notify(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct polaris_server *s = userdata;
	if (!s)
		return -EINVAL;
	const char *app_name = NULL;
	const char *app_icon = NULL;
	const char *summary = NULL;
	const char *body = NULL;
	uint32_t replaces_id = 0;
	int32_t expire_timeout = -1;
	int r = sd_bus_message_read(m, "susss", &app_name, &replaces_id, &app_icon,
		&summary, &body);
	if (r < 0) {
		LOG_DEBUG("notify read header r=%d", r);
		return r;
	}
	r = sd_bus_message_skip(m, "as");
	if (r < 0) {
		LOG_DEBUG("notify skip actions r=%d", r);
		return r;
	}

	int urgency = 1;
	r = sd_bus_message_enter_container(m, 'a', "{sv}");
	if (r < 0) {
		LOG_DEBUG("notify enter hints r=%d", r);
		return r;
	}
	while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
		const char *key = NULL;
		r = sd_bus_message_read(m, "s", &key);
		if (r < 0) {
			sd_bus_message_exit_container(m);
			return r;
		}
		if (key && strcmp(key, "urgency") == 0) {
			uint8_t value = 1;
			r = sd_bus_message_read(m, "v", "y", &value);
			if (r >= 0)
				urgency = (int)value;
		} else {
			r = sd_bus_message_skip(m, "v");
		}
		if (r < 0) {
			sd_bus_message_exit_container(m);
			return r;
		}
		sd_bus_message_exit_container(m);
	}
	if (r < 0) {
		LOG_DEBUG("notify hints loop r=%d", r);
		return r;
	}
	r = sd_bus_message_exit_container(m);
	if (r < 0) {
		LOG_DEBUG("notify exit hints r=%d", r);
		return r;
	}
	r = sd_bus_message_read(m, "i", &expire_timeout);
	if (r < 0) {
		LOG_DEBUG("notify read timeout r=%d", r);
		return r;
	}

	const char *app = (app_name && *app_name) ? app_name : "Application";
	uint64_t id = services_notify_ex(s, app, summary, body, (int)expire_timeout,
		urgency, (uint64_t)replaces_id);
	if (id == 0)
		return -EIO;
	LOG_DEBUG("dbus notify '%s' from %s -> %llu", summary ? summary : "", app,
		(unsigned long long)id);
	return sd_bus_reply_method_return(m, "u", (uint32_t)id);
}

static int method_close_notification(sd_bus_message *m, void *userdata,
		sd_bus_error *ret_error) {
	(void)ret_error;
	struct polaris_server *s = userdata;
	uint32_t id = 0;
	int r = sd_bus_message_read(m, "u", &id);
	if (r < 0)
		return r;
	if (s && id)
		notifications_dismiss_id(s, (uint64_t)id, 3);
	return sd_bus_reply_method_return(m, NULL);
}

static const sd_bus_vtable notif_vtable[] = {
	SD_BUS_VTABLE_START(0),
	SD_BUS_METHOD("GetCapabilities", "", "as", method_get_capabilities,
		SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("GetServerInformation", "", "ssss",
		method_get_server_information, SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", method_notify,
		SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_METHOD("CloseNotification", "u", "", method_close_notification,
		SD_BUS_VTABLE_UNPRIVILEGED),
	SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
	SD_BUS_SIGNAL("ActionInvoked", "us", 0),
	SD_BUS_VTABLE_END
};

void notif_dbus_init(struct polaris_server *s) {
	if (!s || s->notif_bus)
		return;
	/* Coexistence: headless and nested sessions must not claim session-wide bus
	 * names (they may be running inside another desktop/WM). The compositor only
	 * requests the notification name while it is the running session shell, and
	 * tests/opt-in nested runs can enable it explicitly. No D-Bus activation or
	 * service files exist for Polaris, so nothing wakes when Polaris is not running. */
	if (s->nested || s->headless) {
		const char *allow = getenv("POLARIS_NOTIFICATIONS_BUS");
		if (!allow || strcmp(allow, "1") != 0) {
			LOG_DEBUG("notifications D-Bus skipped in %s mode (set POLARIS_NOTIFICATIONS_BUS=1 to enable)",
				s->nested ? "nested" : "headless");
			return;
		}
	}
	struct sd_bus *bus = NULL;
	int r = sd_bus_open_user(&bus);
	if (r < 0) {
		LOG_DEBUG("notifications D-Bus unavailable: %s", strerror(-r));
		return;
	}
	r = sd_bus_add_object_vtable(bus, NULL, NOTIF_OBJ_PATH, NOTIF_BUS_NAME,
		notif_vtable, s);
	if (r < 0) {
		LOG_WARN("notifications D-Bus vtable failed: %s", strerror(-r));
		sd_bus_unref(bus);
		return;
	}
	/* Never queue and never replace another daemon: if the name is already owned
	 * (e.g. another WM's notification daemon), quietly skip. */
	r = sd_bus_request_name(bus, NOTIF_BUS_NAME, 0);
	if (r < 0) {
		if (r == -EEXIST || r == -EALREADY)
			LOG_DEBUG("notifications bus name already owned; skipping");
		else
			LOG_DEBUG("notifications bus name busy or unavailable: %s", strerror(-r));
		sd_bus_unref(bus);
		return;
	}
	if (r == 0) {
		LOG_DEBUG("notifications bus name queued; skipping");
		sd_bus_unref(bus);
		return;
	}
	s->notif_bus = bus;
	s->notif_bus_fd = wl_event_loop_add_fd(s->loop, sd_bus_get_fd(bus),
		WL_EVENT_READABLE, notif_bus_fd_cb, s);
	s->notif_bus_timer = wl_event_loop_add_timer(s->loop, notif_bus_timer_cb, s);
	(void)sd_bus_flush(bus);
	bus_update_sources(s);
	LOG_DEBUG("notifications D-Bus service ready");
}

void notif_dbus_fini(struct polaris_server *s) {
	if (!s)
		return;
	if (s->notif_bus_fd) {
		wl_event_source_remove(s->notif_bus_fd);
		s->notif_bus_fd = NULL;
	}
	if (s->notif_bus_timer) {
		wl_event_source_remove(s->notif_bus_timer);
		s->notif_bus_timer = NULL;
	}
	if (s->notif_bus) {
		sd_bus_flush_close_unref(s->notif_bus);
		s->notif_bus = NULL;
	}
}

void notif_dbus_emit_closed(struct polaris_server *s, uint64_t id, uint32_t reason) {
	if (!s || !s->notif_bus)
		return;
	int r = sd_bus_emit_signal(s->notif_bus, NOTIF_OBJ_PATH, NOTIF_BUS_NAME,
		"NotificationClosed", "uu", (uint32_t)id, reason);
	if (r < 0)
		LOG_DEBUG("NotificationClosed signal failed: %s", strerror(-r));
	else
		(void)sd_bus_flush(s->notif_bus);
}
