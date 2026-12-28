#include "server.h"
#include "util.h"
#include "log.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>
#include <unistd.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_input_device.h>
#include <wlr/types/wlr_switch.h>

#define CLIP_MAX (4096)

struct polaris_switch {
	struct wl_list link;
	struct polaris_server *server;
	struct wlr_switch *sw;
	struct wl_listener toggle;
	struct wl_listener destroy;
};

static int64_t mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void copy_text(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	dst[0] = 0;
	if (!src)
		return;
	size_t i = 0;
	for (const unsigned char *p = (const unsigned char *)src; *p && i + 1 < cap; p++) {
		unsigned char c = *p;
		if (c == '\n' || c == '\r' || c == '\t')
			c = ' ';
		else if (c < 0x20 || c == 0x7f)
			continue;
		dst[i++] = (char)c;
	}
	dst[i] = 0;
}

/* ------------------------------------------------------------------ notifications */

struct polaris_notification *services_notification_find(struct polaris_server *s, uint64_t id) {
	if (!s || id == 0)
		return NULL;
	for (int i = 0; i < s->notification_count; i++) {
		if (s->notifications[i].id == id)
			return &s->notifications[i];
	}
	return NULL;
}

uint64_t services_notify_ex(struct polaris_server *s, const char *app, const char *title,
		const char *body, int expire_timeout_ms, int urgency, uint64_t replaces_id) {
	if (!s)
		return 0;
	struct polaris_notification *n = replaces_id
		? services_notification_find(s, replaces_id) : NULL;
	if (n) {
		copy_text(n->app, sizeof(n->app), app);
		copy_text(n->title, sizeof(n->title), title && *title ? title : "(notification)");
		copy_text(n->body, sizeof(n->body), body);
		if (urgency < 0 || urgency > 2)
			urgency = 1;
		n->urgency = urgency;
		n->timestamp = (long long)time(NULL);
	} else {
		if (s->notification_count >= POLARIS_NOTIF_MAX) {
			struct polaris_notification old = s->notifications[0];
			memmove(&s->notifications[0], &s->notifications[1],
				sizeof(s->notifications[0]) * (POLARIS_NOTIF_MAX - 1));
			s->notification_count = POLARIS_NOTIF_MAX - 1;
			if (old.popup)
				notifications_emit_closed(s, old.id, 2);
		}
		n = &s->notifications[s->notification_count++];
		memset(n, 0, sizeof(*n));
		n->id = ++s->next_notification_id;
		n->timestamp = (long long)time(NULL);
		copy_text(n->app, sizeof(n->app), app);
		copy_text(n->title, sizeof(n->title), title && *title ? title : "(notification)");
		copy_text(n->body, sizeof(n->body), body);
		if (urgency < 0 || urgency > 2)
			urgency = 1;
		n->urgency = urgency;
	}
	n->popup = false;
	n->popup_deadline_ms = 0;
	if (!s->config.notifications_dnd) {
		int timeout = expire_timeout_ms;
		if (timeout < 0)
			timeout = 5000;
		if (timeout > 60000)
			timeout = 60000;
		n->popup = true;
		n->popup_deadline_ms = timeout == 0 ? 0 : mono_ms() + timeout;
	}
	notifications_ui_sync(s);
	server_notify_changed(s);
	return n->id;
}

bool services_notify(struct polaris_server *s, const char *title, const char *body) {
	return services_notify_ex(s, "Polaris", title, body, -1, 1, 0) != 0;
}

void services_notifications_clear(struct polaris_server *s) {
	if (!s || s->notification_count == 0) {
		if (s)
			notifications_ui_sync(s);
		return;
	}
	notifications_dismiss_all(s, 2);
	s->notification_count = 0;
	notifications_ui_sync(s);
	server_notify_changed(s);
}

static void append_notif_entry(struct strbuf *sb, const struct polaris_notification *n) {
	strbuf_appendf(sb, "{\"id\":%llu,\"timestamp\":%lld,\"title\":",
		(unsigned long long)n->id, n->timestamp);
	strbuf_append_json_string(sb, n->title);
	strbuf_append(sb, ",\"body\":");
	strbuf_append_json_string(sb, n->body);
	strbuf_append(sb, ",\"app\":");
	strbuf_append_json_string(sb, n->app);
	strbuf_appendf(sb, ",\"urgency\":%d}", n->urgency);
}

char *services_notifications_json(struct polaris_server *s) {
	if (!s)
		return NULL;
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "[");
	for (int i = 0; i < s->notification_count; i++) {
		if (i)
			strbuf_append(&sb, ",");
		append_notif_entry(&sb, &s->notifications[i]);
	}
	strbuf_append(&sb, "]");
	return sb.data;
}

char *services_notifications_text(struct polaris_server *s) {
	if (!s)
		return NULL;
	struct strbuf sb;
	strbuf_init(&sb);
	for (int i = 0; i < s->notification_count; i++) {
		const struct polaris_notification *n = &s->notifications[i];
		strbuf_appendf(&sb, "#%llu %s", (unsigned long long)n->id, n->title);
		if (n->body[0]) {
			strbuf_append(&sb, " | ");
			strbuf_append(&sb, n->body);
		}
		strbuf_append_ch(&sb, '\n');
	}
	if (sb.len == 0)
		strbuf_append(&sb, "none\n");
	return sb.data;
}

/* ------------------------------------------------------------------ clipboard (memory only) */

static const char *pick_clip_mime(struct wlr_data_source *source) {
	static const char *const prefs[] = {
		"text/plain;charset=utf-8", "text/plain;charset=UTF-8",
		"UTF8_STRING", "text/plain", NULL
	};
	if (!source || !source->mime_types.data)
		return NULL;
	char **mimes = source->mime_types.data;
	size_t count = source->mime_types.size / sizeof(char *);
	for (int p = 0; prefs[p]; p++) {
		for (size_t i = 0; i < count; i++) {
			if (mimes[i] && strcasecmp(mimes[i], prefs[p]) == 0)
				return mimes[i];
		}
	}
	return NULL;
}

static void clip_cancel_pending(struct polaris_server *s) {
	if (!s)
		return;
	if (s->clip_pending_src) {
		wl_event_source_remove(s->clip_pending_src);
		s->clip_pending_src = NULL;
	}
	if (s->clip_pending_timer) {
		wl_event_source_remove(s->clip_pending_timer);
		s->clip_pending_timer = NULL;
	}
	if (s->clip_pending_fd >= 0) {
		close(s->clip_pending_fd);
		s->clip_pending_fd = -1;
	}
	free(s->clip_pending_buf);
	s->clip_pending_buf = NULL;
	s->clip_pending_len = 0;
}

static void clip_push(struct polaris_server *s, const char *data, size_t len) {
	if (!s || !data || len == 0)
		return;
	while (len > 0 && (data[len - 1] == '\0'))
		len--;
	if (len == 0)
		return;
	if (len > CLIP_MAX)
		len = CLIP_MAX;
	if (s->clipboard_count > 0) {
		int last = s->clipboard_count - 1;
		if (s->clipboard[last] && s->clipboard_len[last] == len &&
			memcmp(s->clipboard[last], data, len) == 0)
			return;
	}
	if (s->clipboard_count >= POLARIS_CLIP_MAX) {
		free(s->clipboard[0]);
		memmove(&s->clipboard[0], &s->clipboard[1],
			sizeof(s->clipboard[0]) * (POLARIS_CLIP_MAX - 1));
		memmove(&s->clipboard_len[0], &s->clipboard_len[1],
			sizeof(s->clipboard_len[0]) * (POLARIS_CLIP_MAX - 1));
		s->clipboard_count = POLARIS_CLIP_MAX - 1;
	}
	char *copy = xmalloc(len + 1);
	if (!copy)
		return;
	memcpy(copy, data, len);
	copy[len] = 0;
	s->clipboard[s->clipboard_count] = copy;
	s->clipboard_len[s->clipboard_count] = len;
	s->clipboard_count++;
	server_notify_changed(s);
}

void services_clipboard_clear(struct polaris_server *s) {
	if (!s)
		return;
	for (int i = 0; i < s->clipboard_count; i++) {
		free(s->clipboard[i]);
		s->clipboard[i] = NULL;
		s->clipboard_len[i] = 0;
	}
	bool had = s->clipboard_count > 0;
	s->clipboard_count = 0;
	if (had)
		server_notify_changed(s);
}

static int clip_timeout_cb(void *data) {
	struct polaris_server *s = data;
	if (s)
		clip_cancel_pending(s);
	return 0;
}

static int clip_read_cb(int fd, uint32_t mask, void *data) {
	(void)mask;
	struct polaris_server *s = data;
	if (!s)
		return 0;
	char tmp[512];
	for (;;) {
		ssize_t n = read(fd, tmp, sizeof(tmp));
		if (n > 0) {
			for (ssize_t i = 0; i < n; i++) {
				if (tmp[i] == '\0')
					continue;
				if (s->clip_pending_len < CLIP_MAX)
					s->clip_pending_buf[s->clip_pending_len++] = tmp[i];
			}
			s->clip_pending_buf[s->clip_pending_len] = 0;
			if (s->clip_pending_len >= CLIP_MAX) {
				clip_push(s, s->clip_pending_buf, s->clip_pending_len);
				clip_cancel_pending(s);
				return 0;
			}
			continue;
		}
		if (n == 0) {
			if (s->clip_pending_buf && s->clip_pending_len > 0)
				clip_push(s, s->clip_pending_buf, s->clip_pending_len);
			clip_cancel_pending(s);
			return 0;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			return 0;
		clip_cancel_pending(s);
		return 0;
	}
}

void services_clipboard_selection(struct polaris_server *s, struct wlr_data_source *source) {
	if (!s || !s->loop)
		return;
	clip_cancel_pending(s);
	if (!source)
		return;
	const char *mime = pick_clip_mime(source);
	if (!mime)
		return;
	int fds[2];
	if (pipe(fds) < 0)
		return;
	int fl = fcntl(fds[0], F_GETFL, 0);
	if (fl >= 0)
		fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
	fcntl(fds[0], F_SETFD, FD_CLOEXEC);
	fcntl(fds[1], F_SETFD, FD_CLOEXEC);
	s->clip_pending_buf = xcalloc(1, CLIP_MAX + 1);
	if (!s->clip_pending_buf) {
		close(fds[0]);
		close(fds[1]);
		return;
	}
	s->clip_pending_len = 0;
	wlr_data_source_send(source, mime, fds[1]);
	close(fds[1]);
	s->clip_pending_fd = fds[0];
	s->clip_pending_src = wl_event_loop_add_fd(s->loop, fds[0], WL_EVENT_READABLE,
		clip_read_cb, s);
	s->clip_pending_timer = wl_event_loop_add_timer(s->loop, clip_timeout_cb, s);
	if (!s->clip_pending_src || !s->clip_pending_timer) {
		clip_cancel_pending(s);
		return;
	}
	wl_event_source_timer_update(s->clip_pending_timer, 1000);
}

char *services_clipboard_json(struct polaris_server *s) {
	if (!s)
		return NULL;
	struct strbuf sb;
	strbuf_init(&sb);
	strbuf_append(&sb, "[");
	for (int i = 0; i < s->clipboard_count; i++) {
		if (i)
			strbuf_append(&sb, ",");
		strbuf_append_json_string(&sb, s->clipboard[i] ? s->clipboard[i] : "");
	}
	strbuf_append(&sb, "]");
	return sb.data;
}

char *services_clipboard_text(struct polaris_server *s) {
	if (!s)
		return NULL;
	struct strbuf sb;
	strbuf_init(&sb);
	for (int i = 0; i < s->clipboard_count; i++) {
		char preview[129];
		copy_text(preview, sizeof(preview), s->clipboard[i] ? s->clipboard[i] : "");
		strbuf_appendf(&sb, "#%d %zu %s\n", i, s->clipboard_len[i], preview);
	}
	if (sb.len == 0)
		strbuf_append(&sb, "none\n");
	return sb.data;
}

/* ------------------------------------------------------------------ idle */

static int idle_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || s->config.idle_timeout <= 0)
		return 0;
	int64_t need = (int64_t)s->config.idle_timeout * 1000;
	int64_t elapsed = mono_ms() - s->idle_last_ms;
	if (elapsed < need) {
		if (s->idle_timer)
			wl_event_source_timer_update(s->idle_timer, (int)(need - elapsed));
		return 0;
	}
	if (!s->idle) {
		s->idle = true;
		LOG_INFO("idle: %d seconds without input", s->config.idle_timeout);
		server_notify_changed(s);
	}
	return 0;
}

void server_apply_idle_config(struct polaris_server *s) {
	if (!s)
		return;
	bool was_idle = s->idle;
	s->idle_last_ms = mono_ms();
	s->idle = false;
	if (s->config.idle_timeout > 0 && s->loop) {
		if (!s->idle_timer)
			s->idle_timer = wl_event_loop_add_timer(s->loop, idle_timer_cb, s);
		if (s->idle_timer)
			wl_event_source_timer_update(s->idle_timer, s->config.idle_timeout * 1000);
	} else if (s->idle_timer) {
		wl_event_source_timer_update(s->idle_timer, 0);
	}
	if (was_idle)
		server_notify_changed(s);
}

void server_activity(struct polaris_server *s) {
	if (!s)
		return;
	s->idle_last_ms = mono_ms();
	if (s->idle) {
		s->idle = false;
		LOG_INFO("idle: woke on input");
		if (s->config.idle_timeout > 0 && s->idle_timer)
			wl_event_source_timer_update(s->idle_timer, s->config.idle_timeout * 1000);
		server_notify_changed(s);
	}
}

/* ------------------------------------------------------------------ switch / lid */

static void switch_toggle(struct wl_listener *listener, void *data) {
	struct polaris_switch *sw = wl_container_of(listener, sw, toggle);
	struct wlr_switch_toggle_event *ev = data;
	if (!sw || !sw->server || !ev)
		return;
	if (ev->switch_type != WLR_SWITCH_TYPE_LID)
		return;
	bool closed = ev->switch_state == WLR_SWITCH_STATE_ON;
	struct polaris_server *s = sw->server;
	LOG_INFO("lid %s (lid_action %s)", closed ? "closed" : "opened", s->config.lid_action);
	if (!closed)
		return;
	if (strcmp(s->config.lid_action, "suspend") == 0) {
		services_run_power(s, "suspend");
	} else if (strcmp(s->config.lid_action, "lock") == 0) {
		LOG_INFO("lid: lock screen is disabled; ignoring lock action");
	}
}

static void switch_destroy(struct wl_listener *listener, void *data) {
	(void)data;
	struct polaris_switch *sw = wl_container_of(listener, sw, destroy);
	wl_list_remove(&sw->toggle.link);
	wl_list_remove(&sw->destroy.link);
	wl_list_remove(&sw->link);
	free(sw);
}

void services_handle_switch(struct polaris_server *s, struct wlr_input_device *dev) {
	if (!s || !dev)
		return;
	struct wlr_switch *wsw = wlr_switch_from_input_device(dev);
	if (!wsw)
		return;
	struct polaris_switch *sw = xcalloc(1, sizeof(*sw));
	if (!sw)
		return;
	sw->server = s;
	sw->sw = wsw;
	sw->toggle.notify = switch_toggle;
	wl_signal_add(&wsw->events.toggle, &sw->toggle);
	sw->destroy.notify = switch_destroy;
	wl_signal_add(&dev->events.destroy, &sw->destroy);
	wl_list_insert(&s->switches, &sw->link);
}

/* ------------------------------------------------------------------ power */

bool services_run_power(struct polaris_server *s, const char *action) {
	if (!s || !action)
		return false;
	if (strcmp(action, "logout") == 0) {
		server_request_quit(s);
		return true;
	}
	if (strcmp(action, "suspend") != 0 && strcmp(action, "reboot") != 0 &&
		strcmp(action, "poweroff") != 0)
		return false;
	/* Test-only safety: on the headless backend, log instead of running systemctl
	 * so UI tests can exercise the confirm flow without touching the machine. */
	const char *block = getenv("POLARIS_TEST_POWER_BLOCK");
	const char *backends = getenv("WLR_BACKENDS");
	if (block && strcmp(block, "1") == 0 && backends && strstr(backends, "headless")) {
		LOG_INFO("power (test block): %s requested", action);
		return true;
	}
	LOG_INFO("power: %s requested", action);
	char *argv[] = { "systemctl", "--no-ask-password", (char *)action, NULL };
	return server_spawn_argv(s, argv, NULL);
}

/* ------------------------------------------------------------------ state */

void services_append_state_json(struct polaris_server *s, struct strbuf *sb) {
	if (!s || !sb)
		return;
	strbuf_appendf(sb, ",\"idle\":%s,\"clipboard_count\":%d,\"notifications_dnd\":%s,\"notifications\":[",
		s->idle ? "true" : "false", s->clipboard_count,
		s->config.notifications_dnd ? "true" : "false");
	for (int i = 0; i < s->notification_count; i++) {
		if (i)
			strbuf_append(sb, ",");
		append_notif_entry(sb, &s->notifications[i]);
	}
	strbuf_append(sb, "]");
}

/* ------------------------------------------------------------------ lifecycle */

void services_init(struct polaris_server *s) {
	if (!s)
		return;
	s->clip_pending_fd = -1;
	wl_list_init(&s->switches);
	notifications_ui_init(s);
	notif_dbus_init(s);
	server_apply_idle_config(s);
}

void services_fini(struct polaris_server *s) {
	if (!s)
		return;
	clip_cancel_pending(s);
	if (s->idle_timer) {
		wl_event_source_remove(s->idle_timer);
		s->idle_timer = NULL;
	}
	while (!wl_list_empty(&s->switches)) {
		struct polaris_switch *sw = wl_container_of(s->switches.next, sw, link);
		wl_list_remove(&sw->toggle.link);
		wl_list_remove(&sw->destroy.link);
		wl_list_remove(&sw->link);
		free(sw);
	}
	services_clipboard_clear(s);
	notif_dbus_fini(s);
	notifications_ui_fini(s);
	for (int i = 0; i < s->notification_count; i++)
		memset(&s->notifications[i], 0, sizeof(s->notifications[i]));
	s->notification_count = 0;
}
