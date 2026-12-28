#include "server.h"
#include "theme.h"
#include "log.h"

#include <errno.h>
#include <string.h>
#include <systemd/sd-bus.h>

/* Best-effort one-shot read of org.freedesktop.appearance color-scheme from the
 * XDG desktop portal (or a session-bus settings service implementing it).
 * Publishes the hint consumed by ptheme_system_base(); when the portal or the
 * session bus is unavailable, any previous hint is kept and System resolves to
 * Black. Called once at compositor start: no polling, no extra daemon, 300 ms
 * cap so a stuck bus can never delay startup noticeably. */
void system_theme_init(void) {
	sd_bus *bus = NULL;
	int r = sd_bus_open_user(&bus);
	if (r < 0) {
		LOG_DEBUG("system theme: session bus unavailable: %s", strerror(-r));
		return;
	}
	sd_bus_set_method_call_timeout(bus, 300000);
	sd_bus_message *reply = NULL;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	r = sd_bus_call_method(bus, "org.freedesktop.portal.Desktop",
		"/org/freedesktop/portal/desktop", "org.freedesktop.portal.Settings", "Read",
		&err, &reply, "ss", "org.freedesktop.appearance", "color-scheme");
	if (r < 0) {
		LOG_DEBUG("system theme: portal colour-scheme unavailable: %s",
			err.message ? err.message : strerror(-r));
	} else if (reply) {
		uint32_t scheme = 0;
		bool got = false;
		/* The portal returns a variant holding a uint32. */
		if (sd_bus_message_enter_container(reply, 'v', "u") > 0) {
			if (sd_bus_message_read(reply, "u", &scheme) >= 0)
				got = true;
			sd_bus_message_exit_container(reply);
		} else if (sd_bus_message_enter_container(reply, 'v', "v") > 0) {
			if (sd_bus_message_enter_container(reply, 'v', "u") > 0) {
				if (sd_bus_message_read(reply, "u", &scheme) >= 0)
					got = true;
				sd_bus_message_exit_container(reply);
			}
			sd_bus_message_exit_container(reply);
		}
		if (got) {
			const char *v = scheme == 2 ? "light" : "dark";
			ptheme_set_system_appearance(v);
			LOG_DEBUG("system theme: colour-scheme %u (%s)", scheme,
				scheme == 1 ? "dark" : scheme == 2 ? "light" : "no preference, default dark");
		}
	}
	sd_bus_error_free(&err);
	if (reply)
		sd_bus_message_unref(reply);
	sd_bus_unref(bus);
}
