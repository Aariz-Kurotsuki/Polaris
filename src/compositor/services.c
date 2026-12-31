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

static void notif_clear_thumb(struct polaris_notification *n) {
	if (!n)
		return;
	free(n->thumb);
	n->thumb = NULL;
	n->thumb_w = 0;
	n->thumb_h = 0;
}

static uint64_t notify_add_internal(struct polaris_server *s, const char *app,
		const char *title, const char *body, int expire_timeout_ms, int urgency,
		uint64_t replaces_id, unsigned char *thumb, int thumb_w, int thumb_h) {
	if (!s) {
		free(thumb);
		return 0;
	}
	if (thumb && (thumb_w <= 0 || thumb_h <= 0 || thumb_w > 4096 || thumb_h > 4096 ||
			(size_t)thumb_w > SIZE_MAX / 4 / (size_t)thumb_h)) {
		free(thumb);
		thumb = NULL;
	}
	if (!thumb) {
		thumb_w = 0;
		thumb_h = 0;
	}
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
		free(n->thumb);
		n->thumb = thumb;
		n->thumb_w = thumb_w;
		n->thumb_h = thumb_h;
	} else {
		if (s->notification_count >= POLARIS_NOTIF_MAX) {
			struct polaris_notification old = s->notifications[0];
			memmove(&s->notifications[0], &s->notifications[1],
				sizeof(s->notifications[0]) * (POLARIS_NOTIF_MAX - 1));
			s->notification_count = POLARIS_NOTIF_MAX - 1;
			if (old.popup)
				notifications_emit_closed(s, old.id, 2);
			free(old.thumb);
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
		n->thumb = thumb;
		n->thumb_w = thumb_w;
		n->thumb_h = thumb_h;
	}
	n->popup = false;
	n->popup_deadline_ms = 0;
	if (!s->config.notifications_dnd && pconfig_notification_shown(&s->config, n->urgency)) {
		int timeout = expire_timeout_ms;
		if (timeout < 0)
			timeout = s->config.notifications_timeout * 1000;
		if (timeout > 60000)
			timeout = 60000;
		n->popup = true;
		n->popup_deadline_ms = timeout == 0 ? 0 : mono_ms() + timeout;
	}
	notifications_ui_sync(s);
	server_notify_changed(s);
	return n->id;
}

uint64_t services_notify_ex(struct polaris_server *s, const char *app, const char *title,
		const char *body, int expire_timeout_ms, int urgency, uint64_t replaces_id) {
	return notify_add_internal(s, app, title, body, expire_timeout_ms, urgency,
		replaces_id, NULL, 0, 0);
}

uint64_t services_notify_thumb(struct polaris_server *s, const char *app, const char *title,
		const char *body, int expire_timeout_ms, int urgency,
		unsigned char *thumb, int thumb_w, int thumb_h) {
	return notify_add_internal(s, app, title, body, expire_timeout_ms, urgency,
		0, thumb, thumb_w, thumb_h);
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
	for (int i = 0; i < s->notification_count; i++)
		notif_clear_thumb(&s->notifications[i]);
	s->notification_count = 0;
	notifications_ui_sync(s);
	server_notify_changed(s);
}

bool services_notification_remove(struct polaris_server *s, uint64_t id, uint32_t reason) {
	if (!s || id == 0)
		return false;
	for (int i = 0; i < s->notification_count; i++) {
		if (s->notifications[i].id != id)
			continue;
		struct polaris_notification old = s->notifications[i];
		if (i + 1 < s->notification_count)
			memmove(&s->notifications[i], &s->notifications[i + 1],
				sizeof(s->notifications[0]) * (size_t)(s->notification_count - i - 1));
		s->notification_count--;
		memset(&s->notifications[s->notification_count], 0, sizeof(s->notifications[0]));
		notif_clear_thumb(&old);
		notifications_emit_closed(s, old.id, reason);
		notifications_ui_sync(s);
		server_notify_changed(s);
		return true;
	}
	return false;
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

/* A compositor-owned selection source, used when the clipboard history window puts
 * an earlier entry back on the clipboard. Text is copied so the source outlives the
 * history entry being reordered. wlroots frees base.mime_types (strings + array)
 * itself before calling our destroy. */
struct polaris_clip_source {
	struct wlr_data_source base;
	char *data;
	size_t len;
};

static void clip_source_send(struct wlr_data_source *source, const char *mime_type, int32_t fd) {
	(void)mime_type;
	struct polaris_clip_source *cs = wl_container_of(source, cs, base);
	if (!cs || fd < 0)
		return;
	if (cs->data && cs->len > 0) {
		size_t off = 0;
		while (off < cs->len) {
			ssize_t n = write(fd, cs->data + off, cs->len - off);
			if (n > 0) {
				off += (size_t)n;
			} else if (n < 0 && errno == EINTR) {
				continue;
			} else {
				break;
			}
		}
	}
	close(fd);
}

static void clip_source_destroy(struct wlr_data_source *source) {
	struct polaris_clip_source *cs = wl_container_of(source, cs, base);
	if (!cs)
		return;
	free(cs->data);
	free(cs);
}

static const struct wlr_data_source_impl clip_source_impl = {
	.send = clip_source_send,
	.destroy = clip_source_destroy,
};

static struct wlr_data_source *clip_source_create(const char *data, size_t len) {
	struct polaris_clip_source *cs = xcalloc(1, sizeof(*cs));
	if (!cs)
		return NULL;
	cs->data = xmalloc(len + 1);
	if (!cs->data) {
		free(cs);
		return NULL;
	}
	memcpy(cs->data, data, len);
	cs->data[len] = 0;
	cs->len = len;
	wlr_data_source_init(&cs->base, &clip_source_impl);
	static const char *const mimes[] = {
		"text/plain;charset=utf-8", "text/plain;charset=UTF-8",
		"UTF8_STRING", "text/plain", NULL
	};
	for (int i = 0; mimes[i]; i++) {
		char *m = strdup(mimes[i]);
		if (!m)
			continue;
		char **slot = wl_array_add(&cs->base.mime_types, sizeof(char *));
		if (!slot) {
			free(m);
			continue;
		}
		*slot = m;
	}
	return &cs->base;
}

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
	/* The data source owns fds[1] and closes it when done (Xwayland may
	 * write asynchronously, so closing it here breaks the transfer). */
	wlr_data_source_send(source, mime, fds[1]);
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

/* One-line preview for the clipboard window: whitespace collapsed, control bytes
 * dropped, UTF-8 kept intact and never cut in the middle of a sequence. */
static void clip_preview(char *dst, size_t cap, const char *src, size_t len) {
	if (!dst || cap == 0)
		return;
	dst[0] = 0;
	if (!src)
		return;
	const unsigned char *p = (const unsigned char *)src;
	size_t o = 0, i = 0;
	bool space = false;
	while (i < len && p[i] && o + 1 < cap) {
		unsigned char c = p[i];
		if (c == ' ' || c == '\n' || c == '\r' || c == '\t' || c < 0x20 || c == 0x7f) {
			if (o > 0)
				space = true;
			i++;
			continue;
		}
		if (c >= 0x80 && c < 0xC0) {
			i++; /* stray continuation byte */
			continue;
		}
		int n = 1;
		if (c >= 0xF0)
			n = 4;
		else if (c >= 0xE0)
			n = 3;
		else if (c >= 0xC0)
			n = 2;
		bool ok = (i + (size_t)n <= len) && (o + (size_t)n + 1 <= cap);
		for (int k = 1; ok && k < n; k++) {
			if ((p[i + k] & 0xC0) != 0x80)
				ok = false;
		}
		if (!ok) {
			i++;
			continue;
		}
		if (space) {
			dst[o++] = ' ';
			space = false;
		}
		memcpy(dst + o, p + i, (size_t)n);
		o += (size_t)n;
		i += (size_t)n;
	}
	dst[o] = 0;
}

bool services_clipboard_set(struct polaris_server *s, int index) {
	if (!s || index < 0 || index >= s->clipboard_count || !s->clipboard[index])
		return false;
	if (!s->seat || !s->display)
		return false;
	clip_cancel_pending(s);
	/* Selected entry becomes the newest one (the window lists newest first). */
	char *data = s->clipboard[index];
	size_t len = s->clipboard_len[index];
	if (index != s->clipboard_count - 1) {
		for (int i = index; i < s->clipboard_count - 1; i++) {
			s->clipboard[i] = s->clipboard[i + 1];
			s->clipboard_len[i] = s->clipboard_len[i + 1];
		}
		s->clipboard[s->clipboard_count - 1] = data;
		s->clipboard_len[s->clipboard_count - 1] = len;
	}
	struct wlr_data_source *src = clip_source_create(data, len);
	if (!src)
		return false;
	wlr_seat_set_selection(s->seat, src, wl_display_next_serial(s->display));
	server_notify_changed(s);
	return true;
}

char *services_clipboard_view(struct polaris_server *s) {
	if (!s)
		return NULL;
	struct strbuf sb;
	strbuf_init(&sb);
	/* Newest first. Each line is "<index>\t<length>\t<preview>". */
	for (int i = s->clipboard_count - 1; i >= 0; i--) {
		char preview[161];
		clip_preview(preview, sizeof(preview),
			s->clipboard[i] ? s->clipboard[i] : "", s->clipboard_len[i]);
		strbuf_appendf(&sb, "%d\t%zu\t%s\n", i, s->clipboard_len[i], preview);
	}
	return sb.data;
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

#define IDLE_SCREEN_OFF_MS 15000
#define SUSPEND_LOCK_GRACE_MS 4000
#define SUSPEND_LOCK_STEP_MS 250

static struct wl_event_source *screen_off_timer;
static struct wl_event_source *blank_timer;
static bool outputs_blanked;
static struct wl_event_source *suspend_timer;
static struct polaris_server *suspend_server;
static int suspend_grace_ms;
static struct wl_event_source *auto_suspend_timer;

static bool outputs_power(struct polaris_server *s, bool on) {
	if (!s)
		return false;
	bool changed = false;
	struct polaris_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		if (!o->wlr_output)
			continue;
		struct wlr_output_state st;
		wlr_output_state_init(&st);
		wlr_output_state_set_enabled(&st, on);
		if (wlr_output_commit_state(o->wlr_output, &st))
			changed = true;
		wlr_output_state_finish(&st);
	}
	return changed;
}

/* Re-enable displays after idle blanking or before unlocking. */
void services_screen_wake(struct polaris_server *s) {
	if (screen_off_timer) {
		wl_event_source_remove(screen_off_timer);
		screen_off_timer = NULL;
	}
	if (!outputs_blanked || !s)
		return;
	outputs_blanked = false;
	outputs_power(s, true);
	LOG_INFO("idle: displays on");
}

static int screen_off_cb(void *data) {
	struct polaris_server *s = data;
	screen_off_timer = NULL;
	if (!s || !session_lock_active(s))
		return 0;
	if (outputs_power(s, false)) {
		outputs_blanked = true;
		LOG_INFO("idle: displays off (screen locked)");
	}
	return 0;
}

static void schedule_screen_off(struct polaris_server *s) {
	if (!s || !s->loop || screen_off_timer || outputs_blanked)
		return;
	screen_off_timer = wl_event_loop_add_timer(s->loop, screen_off_cb, s);
	if (!screen_off_timer)
		return;
	wl_event_source_timer_update(screen_off_timer, IDLE_SCREEN_OFF_MS);
}

static int blank_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || s->config.blank_timeout <= 0)
		return 0;
	int64_t need = (int64_t)s->config.blank_timeout * 1000;
	int64_t elapsed = mono_ms() - s->idle_last_ms;
	if (elapsed < need) {
		if (blank_timer)
			wl_event_source_timer_update(blank_timer, (int)(need - elapsed));
		return 0;
	}
	if (!outputs_blanked && outputs_power(s, false)) {
		outputs_blanked = true;
		LOG_INFO("idle: displays off (%d seconds idle)", s->config.blank_timeout);
	}
	return 0;
}

static void arm_blank_timer(struct polaris_server *s, int delay_ms) {
	if (!s)
		return;
	if (s->config.blank_timeout <= 0) {
		if (blank_timer)
			wl_event_source_timer_update(blank_timer, 0);
		return;
	}
	if (!s->loop)
		return;
	if (!blank_timer)
		blank_timer = wl_event_loop_add_timer(s->loop, blank_cb, s);
	if (!blank_timer)
		return;
	wl_event_source_timer_update(blank_timer, delay_ms > 0 ? delay_ms : 1);
}

static int auto_suspend_cb(void *data);

static void arm_auto_suspend(struct polaris_server *s, int delay_ms) {
	if (!s)
		return;
	if (s->config.suspend_timeout <= 0) {
		if (auto_suspend_timer)
			wl_event_source_timer_update(auto_suspend_timer, 0);
		return;
	}
	if (!s->loop)
		return;
	if (!auto_suspend_timer)
		auto_suspend_timer = wl_event_loop_add_timer(s->loop, auto_suspend_cb, s);
	if (!auto_suspend_timer)
		return;
	wl_event_source_timer_update(auto_suspend_timer, delay_ms > 0 ? delay_ms : 1);
}

static int auto_suspend_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || s->config.suspend_timeout <= 0)
		return 0;
	int64_t need = (int64_t)s->config.suspend_timeout * 1000;
	int64_t elapsed = mono_ms() - s->idle_last_ms;
	if (elapsed < need) {
		arm_auto_suspend(s, (int)(need - elapsed));
		return 0;
	}
	LOG_INFO("idle: %d seconds without input, suspending", s->config.suspend_timeout);
	/* Restart the idle window so a failed or cancelled suspend retries only
	 * after another full timeout, and a resume waits for inactivity again. */
	s->idle_last_ms = mono_ms();
	arm_auto_suspend(s, s->config.suspend_timeout * 1000);
	services_run_power(s, "suspend");
	return 0;
}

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
	/* Auto-lock first, regardless of blank_timeout. (The old short-circuit on
	 * blank_timeout <= 0 skipped session_lock_request whenever a blank timeout
	 * was configured, so the display blanked without ever locking.) An
	 * explicit blank_timeout owns idle blanking; without one, switch the
	 * displays off 15 s after the lock engages. */
	bool locked = session_lock_active(s) ||
		(session_lock_enabled(s) && session_lock_request(s));
	if (s->config.blank_timeout <= 0 && locked)
		schedule_screen_off(s);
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
	if (s->config.blank_timeout > 0)
		arm_blank_timer(s, s->config.blank_timeout * 1000);
	else
		arm_blank_timer(s, 0);
	if (s->config.suspend_timeout > 0)
		arm_auto_suspend(s, s->config.suspend_timeout * 1000);
	else
		arm_auto_suspend(s, 0);
	if (was_idle)
		server_notify_changed(s);
}

void server_activity(struct polaris_server *s) {
	if (!s)
		return;
	s->idle_last_ms = mono_ms();
	if (s->config.blank_timeout > 0)
		arm_blank_timer(s, s->config.blank_timeout * 1000);
	if (s->config.suspend_timeout > 0)
		arm_auto_suspend(s, s->config.suspend_timeout * 1000);
	if (outputs_blanked)
		services_screen_wake(s);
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
		if (!session_lock_request(s))
			LOG_WARN("lid: lock request failed");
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

static bool services_power_direct(struct polaris_server *s, const char *action) {
	if (!s || !action)
		return false;
	if (strcmp(action, "logout") == 0) {
		server_request_quit(s);
		return true;
	}
	if (strcmp(action, "suspend") != 0 && strcmp(action, "reboot") != 0 &&
		strcmp(action, "poweroff") != 0)
		return false;
	LOG_INFO("power: %s requested", action);
	char *argv[] = { "systemctl", "--no-ask-password", (char *)action, NULL };
	return server_spawn_argv(s, argv, NULL);
}

static int suspend_lock_cb(void *data) {
	struct polaris_server *s = data;
	suspend_timer = NULL;
	suspend_server = NULL;
	if (!s)
		return 0;
	if (session_lock_active(s)) {
		LOG_INFO("secure suspend: lock engaged, suspending");
		services_power_direct(s, "suspend");
		return 0;
	}
	suspend_grace_ms -= SUSPEND_LOCK_STEP_MS;
	if (suspend_grace_ms <= 0) {
		LOG_ERR("secure suspend: lock did not engage; suspend cancelled");
		return 0;
	}
	if (!session_lock_request(s) && !session_lock_active(s)) {
		LOG_ERR("secure suspend: cannot lock; suspend cancelled");
		return 0;
	}
	suspend_timer = wl_event_loop_add_timer(s->loop, suspend_lock_cb, s);
	if (!suspend_timer)
		return 0;
	suspend_server = s;
	wl_event_source_timer_update(suspend_timer, SUSPEND_LOCK_STEP_MS);
	return 0;
}

bool services_run_power(struct polaris_server *s, const char *action) {
	if (!s || !action)
		return false;
	if (strcmp(action, "logout") == 0)
		return services_power_direct(s, action);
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
	/* Never suspend an unlocked session: request the lock and let the timer
	 * wait for it before handing control to logind. */
	if (strcmp(action, "suspend") == 0 && session_lock_enabled(s) &&
			!session_lock_active(s)) {
		if (suspend_timer) {
			wl_event_source_remove(suspend_timer);
			suspend_timer = NULL;
		}
		suspend_server = s;
		suspend_grace_ms = SUSPEND_LOCK_GRACE_MS;
		if (!session_lock_request(s)) {
			LOG_ERR("secure suspend: cannot start locker; suspend cancelled");
			suspend_server = NULL;
			return false;
		}
		LOG_INFO("secure suspend: waiting for screen lock");
		suspend_timer = wl_event_loop_add_timer(s->loop, suspend_lock_cb, s);
		if (!suspend_timer) {
			LOG_ERR("secure suspend: timer unavailable; suspend cancelled");
			suspend_server = NULL;
			return false;
		}
		wl_event_source_timer_update(suspend_timer, SUSPEND_LOCK_STEP_MS);
		return true;
	}
	return services_power_direct(s, action);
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
	/* notif_dbus_init() is deferred until after the first frame by main.c. */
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
	if (blank_timer) {
		wl_event_source_remove(blank_timer);
		blank_timer = NULL;
	}
	if (auto_suspend_timer) {
		wl_event_source_remove(auto_suspend_timer);
		auto_suspend_timer = NULL;
	}
	services_screen_wake(s);
	if (suspend_timer && suspend_server == s) {
		wl_event_source_remove(suspend_timer);
		suspend_timer = NULL;
		suspend_server = NULL;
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
	for (int i = 0; i < s->notification_count; i++) {
		notif_clear_thumb(&s->notifications[i]);
		memset(&s->notifications[i], 0, sizeof(s->notifications[i]));
	}
	s->notification_count = 0;
}
