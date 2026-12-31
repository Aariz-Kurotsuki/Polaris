#include "media.h"
#include "server.h"
#include "log.h"
#include "mediameta.h"

#include "wallpaper_pix.h"
#include "util.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <signal.h>
#include <sys/stat.h>
#include <systemd/sd-bus.h>
#include <unistd.h>
#include <wayland-server-core.h>

#define MEDIA_PREFIX "org.mpris.MediaPlayer2."
#define MEDIA_PREFIX_LEN (sizeof(MEDIA_PREFIX) - 1)
#define MEDIA_BUS_DEST "org.freedesktop.DBus"
#define MEDIA_BUS_PATH "/org/freedesktop/DBus"
#define MEDIA_MPRIS_PATH "/org/mpris/MediaPlayer2"
#define MEDIA_PLAYER_IFACE "org.mpris.MediaPlayer2.Player"
#define MEDIA_PROPS_IFACE "org.freedesktop.DBus.Properties"
#define MEDIA_MAX_PLAYERS 16
#define MEDIA_OWNER_MAX 256
#define MEDIA_RETRY_MIN_MS 500U
#define MEDIA_RETRY_MAX_MS 30000U
#define MEDIA_CALL_TIMEOUT_USEC 5000000ULL

#define MEDIA_MATCH_NAME_OWNER \
	"type='signal',sender='org.freedesktop.DBus'," \
	"interface='org.freedesktop.DBus',member='NameOwnerChanged'," \
	"arg0namespace='org.mpris.MediaPlayer2'"
#define MEDIA_MATCH_PROPERTIES \
	"type='signal',interface='org.freedesktop.DBus.Properties'," \
	"member='PropertiesChanged',path='/org/mpris/MediaPlayer2'," \
	"arg0='org.mpris.MediaPlayer2.Player'"

struct media_player {
	uint32_t id;
	uint64_t serial; /* discovery order, stable tie-breaker */
	bool ready;
	bool refresh_pending;
	bool can_control;
	bool can_play;
	bool can_pause;
	bool can_next;
	bool can_prev;
	char name[POLARIS_MEDIA_PLAYER_MAX];
	char owner[MEDIA_OWNER_MAX];
	char status[16];
	char title[POLARIS_MEDIA_TITLE_MAX];
	char artist[POLARIS_MEDIA_ARTIST_MAX];
	char album[POLARIS_MEDIA_ALBUM_MAX];
	char art[POLARIS_MEDIA_ART_MAX];
};

struct media_bridge {
	struct polaris_server *server;
	struct polaris_media state;
	sd_bus *bus;
	struct wl_event_source *fd_src;
	int bus_fd;
	struct wl_event_source *retry_timer;
	unsigned retry_ms;
	bool list_pending;
	uint32_t next_id;
	uint64_t next_serial;
	struct media_player players[MEDIA_MAX_PLAYERS];
	int nplayers;
	/* Local album-art decode runs in a short-lived child (one at a time) so a
	 * large or slow cover file can never stall the compositor's event loop. */
	pid_t art_pid;
	int art_fd;
	struct wl_event_source *art_fd_src;
	struct wl_event_source *art_timer;
	bool art_job_ok;
	char art_job_url[POLARIS_MEDIA_ART_MAX];
	char art_job_cache[POLARIS_MEDIA_ARTFILE_MAX];
	char art_pending_url[POLARIS_MEDIA_ART_MAX];
	char art_pending_cache[POLARIS_MEDIA_ARTFILE_MAX];
	char art_failed_cache[POLARIS_MEDIA_ARTFILE_MAX];
};

static struct media_bridge g_media = {
	.state = { .active = false, .status = "Stopped" },
};

static void media_bridge_drop(struct media_bridge *b);
static bool media_bridge_connect(struct media_bridge *b);
static void media_bridge_schedule_retry(struct media_bridge *b);
static bool media_bridge_pump(struct media_bridge *b);
static int media_request_list(struct media_bridge *b);
static int media_request_get_all(struct media_bridge *b, struct media_player *p);
static int media_request_owner(struct media_bridge *b, struct media_player *p);
static void media_publish(struct media_bridge *b);
static int media_on_list_names(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int media_on_get_owner(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int media_on_get_all(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int media_on_name_owner_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int media_on_properties_changed(sd_bus_message *m, void *userdata, sd_bus_error *ret_error);
static int media_on_bus_fd(int fd, uint32_t mask, void *data);
static int media_on_retry_timer(void *data);

/* ------------------------------------------------------------------ snapshot */

static void media_state_reset(struct polaris_media *m) {
	if (!m)
		return;
	memset(m, 0, sizeof(*m));
	memcpy(m->status, "Stopped", sizeof("Stopped"));
}

struct polaris_media *media_dbus_get(struct polaris_server *s) {
	if (!s)
		return NULL;
	if (g_media.server && g_media.server != s)
		return NULL;
	return &g_media.state;
}

bool media_active(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	return m && m->active;
}

const char *media_title(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	return m ? m->title : "";
}

const char *media_artist(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	return m ? m->artist : "";
}

const char *media_album(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	return m ? m->album : "";
}

const char *media_status(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	return (m && m->status[0]) ? m->status : "Stopped";
}

const char *media_art(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	return m ? m->art : "";
}

const char *media_player(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	return m ? m->player : "";
}

static void media_copy_text(char *dst, size_t cap, const char *src) {
	if (!dst || cap == 0)
		return;
	if (!src) {
		dst[0] = 0;
		return;
	}
	size_t n = 0;
	while (n + 1 < cap && src[n])
		n++;
	if (src[n]) {
		/* Do not leave a partial UTF-8 sequence behind when truncating. */
		while (n > 0 && ((unsigned char)src[n] & 0xc0) == 0x80)
			n--;
	}
	memcpy(dst, src, n);
	dst[n] = 0;
}

static void media_status_set(char *dst, size_t cap, const char *src) {
	if (src && strcmp(src, "Playing") == 0)
		media_copy_text(dst, cap, "Playing");
	else if (src && strcmp(src, "Paused") == 0)
		media_copy_text(dst, cap, "Paused");
	else
		media_copy_text(dst, cap, "Stopped");
}

static int media_status_rank(const char *status) {
	if (!status)
		return 0;
	if (strcmp(status, "Playing") == 0)
		return 3;
	if (strcmp(status, "Paused") == 0)
		return 2;
	if (strcmp(status, "Stopped") == 0)
		return 1;
	return 0;
}

/* Only approved schemes and bounded, control-free URLs pass through. Nothing is
 * fetched or decoded here; the caller may hand file/http(s) URLs to its UI. */
static bool media_art_valid(const char *url, size_t cap) {
	if (!url || !*url)
		return false;
	size_t n = 0;
	for (; url[n]; n++) {
		if (n + 1 >= cap)
			return false;
		unsigned char c = (unsigned char)url[n];
		if (c < 0x20 || c == 0x7f)
			return false;
	}
	return strncasecmp(url, "file://", 7) == 0 ||
		strncasecmp(url, "http://", 7) == 0 ||
		strncasecmp(url, "https://", 8) == 0;
}

static void media_set_art(char *dst, size_t cap, const char *url) {
	if (!dst || cap == 0)
		return;
	if (media_art_valid(url, cap))
		media_copy_text(dst, cap, url);
	else
		dst[0] = 0;
}

/* ---- local album art (bounded decode + disk cache) ------------------- */

#define MEDIA_ART_MAX_FILE (8u * 1024u * 1024u)
#define MEDIA_ART_MAX_SRC_DIM 4096
#define MEDIA_ART_MAX_DIM 512
#define MEDIA_ART_CACHE_MAX_FILE (4u * 1024u * 1024u)

static bool media_hexval(char c, int *out) {
	if (c >= '0' && c <= '9') { *out = c - '0'; return true; }
	if (c >= 'a' && c <= 'f') { *out = c - 'a' + 10; return true; }
	if (c >= 'A' && c <= 'F') { *out = c - 'A' + 10; return true; }
	return false;
}

/* Converts a file:// URL to an absolute local path. Non-local hosts, control
 * bytes, malformed escapes and overlong paths are rejected; http(s) never
 * reaches this function. */
static bool media_art_local_path(const char *url, char *out, size_t cap) {
	if (!url || !out || cap < 2)
		return false;
	const char *p = url;
	if (strncasecmp(p, "file://", 7) != 0)
		return false;
	p += 7;
	if (strncasecmp(p, "localhost/", 10) == 0)
		p += 9; /* keep the leading slash */
	else if (*p != '/')
		return false;
	size_t o = 0;
	while (*p) {
		int c = (unsigned char)*p++;
		if (c == '%') {
			int hi = 0, lo = 0;
			if (!media_hexval(p[0], &hi) || !media_hexval(p[1], &lo))
				return false;
			c = hi * 16 + lo;
			p += 2;
		}
		if (c == 0 || c < 0x20 || c == 0x7f)
			return false;
		if (o + 1 >= cap)
			return false;
		out[o++] = (char)c;
	}
	out[o] = 0;
	return o > 0 && out[0] == '/';
}

static uint64_t media_art_hash(uint64_t h, const void *data, size_t n) {
	const unsigned char *p = data;
	for (size_t i = 0; i < n; i++) {
		h ^= p[i];
		h *= 1099511628211ULL;
	}
	return h;
}

static bool media_art_cache_ok(const char *path) {
	if (!path || !*path)
		return false;
	struct stat st;
	return lstat(path, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0 &&
		(unsigned long long)st.st_size <= MEDIA_ART_CACHE_MAX_FILE;
}

/* Prunes older cached covers, keeping only keep_name. The directory is our
 * private 0700 cache subdirectory and only art-*.png files are touched. */
static void media_art_prune(const char *dir, const char *keep_name) {
	if (!dir || !keep_name)
		return;
	DIR *dp = opendir(dir);
	if (!dp)
		return;
	struct dirent *de;
	while ((de = readdir(dp))) {
		if (strncmp(de->d_name, "art-", 4) != 0)
			continue;
		size_t n = strlen(de->d_name);
		if (n < 4 || strcmp(de->d_name + n - 4, ".png") != 0)
			continue;
		if (strcmp(de->d_name, keep_name) == 0)
			continue;
		char *p = path_join(dir, de->d_name);
		if (p) {
			unlink(p);
			free(p);
		}
	}
	closedir(dp);
}

/* Computes the cache path for a local file:// art URL without touching the
 * decoded image. Returns false when the URL is remote/invalid or the source is
 * missing/oversized/not a regular file; *exists reports whether a usable cached
 * PNG is already present. Cheap enough to run on the compositor thread. */
static bool media_art_prepare(const char *url, char *out, size_t cap, bool *exists) {
	if (exists)
		*exists = false;
	if (!out || cap < 2)
		return false;
	char local[POLARIS_MEDIA_ART_MAX];
	if (!media_art_local_path(url, local, sizeof(local)))
		return false;
	struct stat st;
	if (lstat(local, &st) != 0 || !S_ISREG(st.st_mode) || st.st_size <= 0 ||
			(unsigned long long)st.st_size > MEDIA_ART_MAX_FILE)
		return false;
	uint64_t h = 1469598103934665603ULL;
	h = media_art_hash(h, local, strlen(local));
	h = media_art_hash(h, &st.st_size, sizeof(st.st_size));
	h = media_art_hash(h, &st.st_mtim.tv_sec, sizeof(st.st_mtim.tv_sec));
	h = media_art_hash(h, &st.st_mtim.tv_nsec, sizeof(st.st_mtim.tv_nsec));
	char *base = polaris_cache_dir();
	if (!base)
		return false;
	char *dir = path_join(base, "media-art");
	free(base);
	if (!dir)
		return false;
	int pn = snprintf(out, cap, "%s/art-%016llx.png", dir, (unsigned long long)h);
	free(dir);
	if (pn <= 0 || (size_t)pn >= cap)
		return false;
	if (exists)
		*exists = media_art_cache_ok(out);
	return true;
}

/* Decodes the cover and writes the cached PNG. Runs only in the art worker
 * child (or synchronous callers), never on the compositor's event loop.
 * Returns a malloc'ed cache path, or NULL when decoding/writing fails. */
static char *media_art_cache(const char *url) {
	char cache[POLARIS_MEDIA_ARTFILE_MAX];
	bool exists = false;
	if (!media_art_prepare(url, cache, sizeof(cache), &exists))
		return NULL;
	if (exists)
		return xstrdup(cache);
	char dir[POLARIS_MEDIA_ARTFILE_MAX];
	char *slash = strrchr(cache, '/');
	if (!slash || slash == cache || (size_t)(slash - cache) >= sizeof(dir))
		return NULL;
	size_t dl = (size_t)(slash - cache);
	memcpy(dir, cache, dl);
	dir[dl] = 0;
	const char *name = slash + 1;
	char local[POLARIS_MEDIA_ART_MAX];
	if (!media_art_local_path(url, local, sizeof(local)))
		return NULL;
	if (!mkdir_p(dir, 0700))
		return NULL;
	cairo_surface_t *surf = pwall_load_image_bounded(local, MEDIA_ART_MAX_DIM,
		MEDIA_ART_MAX_FILE, MEDIA_ART_MAX_SRC_DIM);
	if (!surf)
		return NULL;
	int sw = cairo_image_surface_get_width(surf);
	int sh = cairo_image_surface_get_height(surf);
	bool ok = sw >= 1 && sh >= 1 && sw <= MEDIA_ART_MAX_DIM && sh <= MEDIA_ART_MAX_DIM;
	if (ok) {
		char *tmp = xasprintf("%s.tmp.%ld", cache, (long)getpid());
		ok = false;
		if (tmp) {
			if (cairo_surface_write_to_png(surf, tmp) == CAIRO_STATUS_SUCCESS &&
					chmod(tmp, 0600) == 0 && rename(tmp, cache) == 0)
				ok = true;
			else
				unlink(tmp);
			free(tmp);
		}
	}
	cairo_surface_destroy(surf);
	if (!ok)
		return NULL;
	media_art_prune(dir, name);
	return xstrdup(cache);
}

/* ---- asynchronous cover decode worker --------------------------------- */

static int media_art_fd_cb(int fd, uint32_t mask, void *data);
static int media_art_timer_cb(void *data);

static bool media_art_spawn(struct media_bridge *b, const char *url, const char *cache);

static void media_art_abort(struct media_bridge *b) {
	if (!b)
		return;
	if (b->art_fd_src) {
		wl_event_source_remove(b->art_fd_src);
		b->art_fd_src = NULL;
	}
	if (b->art_timer) {
		wl_event_source_remove(b->art_timer);
		b->art_timer = NULL;
	}
	if (b->art_fd >= 0) {
		close(b->art_fd);
		b->art_fd = -1;
	}
	if (b->art_pid > 0) {
		kill(b->art_pid, SIGKILL);
		b->art_pid = 0;
	}
	b->art_job_ok = false;
	b->art_job_url[0] = 0;
	b->art_job_cache[0] = 0;
	b->art_pending_url[0] = 0;
	b->art_pending_cache[0] = 0;
	b->art_failed_cache[0] = 0;
}

/* Ends the in-flight worker. A succeeded decode is picked up by the
 * media_publish() below from the cache file; a failure is remembered per
 * cache path so the same broken/undecodable source is never retried in a loop. */
static void media_art_job_end(struct media_bridge *b, bool timed_out) {
	if (!b)
		return;
	bool ok = !timed_out && b->art_job_ok;
	if (b->art_pid > 0) {
		if (timed_out)
			kill(b->art_pid, SIGKILL);
		b->art_pid = 0;
	}
	if (b->art_fd_src) {
		wl_event_source_remove(b->art_fd_src);
		b->art_fd_src = NULL;
	}
	if (b->art_timer) {
		wl_event_source_remove(b->art_timer);
		b->art_timer = NULL;
	}
	if (b->art_fd >= 0) {
		close(b->art_fd);
		b->art_fd = -1;
	}
	if (b->art_job_cache[0]) {
		if (ok && media_art_cache_ok(b->art_job_cache))
			b->art_failed_cache[0] = 0;
		else
			snprintf(b->art_failed_cache, sizeof(b->art_failed_cache), "%s",
				b->art_job_cache);
	}
	char p_url[POLARIS_MEDIA_ART_MAX];
	char p_cache[POLARIS_MEDIA_ARTFILE_MAX];
	snprintf(p_url, sizeof(p_url), "%s", b->art_pending_url);
	snprintf(p_cache, sizeof(p_cache), "%s", b->art_pending_cache);
	b->art_job_ok = false;
	b->art_job_url[0] = 0;
	b->art_job_cache[0] = 0;
	b->art_pending_url[0] = 0;
	b->art_pending_cache[0] = 0;
	if (p_cache[0] && strcmp(b->art_failed_cache, p_cache) != 0)
		(void)media_art_spawn(b, p_url, p_cache);
	media_publish(b);
}

static int media_art_fd_cb(int fd, uint32_t mask, void *data) {
	struct media_bridge *b = data;
	if (!b || fd != b->art_fd)
		return 0;
	char buf[8];
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n > 0) {
			for (ssize_t i = 0; i < n; i++)
				if (buf[i] == '1')
					b->art_job_ok = true;
			continue;
		}
		if (n == 0) {
			media_art_job_end(b, false);
			return 0;
		}
		if (errno == EINTR)
			continue;
		if (errno == EAGAIN || errno == EWOULDBLOCK)
			break;
		media_art_job_end(b, false);
		return 0;
	}
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR))
		media_art_job_end(b, false);
	return 0;
}

static int media_art_timer_cb(void *data) {
	struct media_bridge *b = data;
	if (b && b->art_pid > 0)
		media_art_job_end(b, true);
	return 0;
}

/* Spawns one short-lived worker that decodes the cover and writes the cached
 * PNG. The compositor only waits on the pipe via the event loop (2.5 s cap). */
static bool media_art_spawn(struct media_bridge *b, const char *url, const char *cache) {
	if (!b || !b->server || !b->server->loop || !url || !*url || !cache || !*cache)
		return false;
	if (b->art_pid > 0 || b->art_fd >= 0 || b->art_fd_src || b->art_timer)
		return false;
	int pfd[2];
	if (pipe(pfd) < 0) {
		snprintf(b->art_failed_cache, sizeof(b->art_failed_cache), "%s", cache);
		return false;
	}
	(void)set_cloexec(pfd[0]);
	(void)set_cloexec(pfd[1]);
	pid_t pid = fork();
	if (pid < 0) {
		close(pfd[0]);
		close(pfd[1]);
		snprintf(b->art_failed_cache, sizeof(b->art_failed_cache), "%s", cache);
		return false;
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
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		char *cached = media_art_cache(url);
		char c = cached ? '1' : '0';
		free(cached);
		ssize_t wr = write(STDOUT_FILENO, &c, 1);
		(void)wr;
		_exit(0);
	}
	close(pfd[1]);
	(void)set_nonblock(pfd[0]);
	b->art_pid = pid;
	b->art_fd = pfd[0];
	b->art_job_ok = false;
	snprintf(b->art_job_url, sizeof(b->art_job_url), "%s", url);
	snprintf(b->art_job_cache, sizeof(b->art_job_cache), "%s", cache);
	b->art_fd_src = wl_event_loop_add_fd(b->server->loop, pfd[0], WL_EVENT_READABLE,
		media_art_fd_cb, b);
	b->art_timer = wl_event_loop_add_timer(b->server->loop, media_art_timer_cb, b);
	if (!b->art_fd_src || !b->art_timer) {
		if (b->art_fd_src) {
			wl_event_source_remove(b->art_fd_src);
			b->art_fd_src = NULL;
		}
		if (b->art_timer) {
			wl_event_source_remove(b->art_timer);
			b->art_timer = NULL;
		}
		close(b->art_fd);
		b->art_fd = -1;
		if (b->art_pid > 0) {
			kill(b->art_pid, SIGKILL);
			b->art_pid = 0;
		}
		b->art_job_url[0] = 0;
		b->art_job_cache[0] = 0;
		snprintf(b->art_failed_cache, sizeof(b->art_failed_cache), "%s", cache);
		return false;
	}
	wl_event_source_timer_update(b->art_timer, 2500);
	return true;
}

/* ------------------------------------------------------------------ JSON */

static size_t media_json_escaped_len(const char *s) {
	size_t n = 0;
	if (!s)
		return 0;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		switch (*p) {
		case '"':
		case '\\':
		case '\b':
		case '\f':
		case '\n':
		case '\r':
		case '\t':
			n += 2;
			break;
		default:
			n += *p < 0x20 ? 6 : 1;
			break;
		}
	}
	return n;
}

static char *media_json_escaped(char *out, const char *s) {
	if (!s)
		return out;
	for (const unsigned char *p = (const unsigned char *)s; *p; p++) {
		switch (*p) {
		case '"':
			*out++ = '\\';
			*out++ = '"';
			break;
		case '\\':
			*out++ = '\\';
			*out++ = '\\';
			break;
		case '\b':
			*out++ = '\\';
			*out++ = 'b';
			break;
		case '\f':
			*out++ = '\\';
			*out++ = 'f';
			break;
		case '\n':
			*out++ = '\\';
			*out++ = 'n';
			break;
		case '\r':
			*out++ = '\\';
			*out++ = 'r';
			break;
		case '\t':
			*out++ = '\\';
			*out++ = 't';
			break;
		default:
			if (*p < 0x20) {
				snprintf(out, 7, "\\u%04x", (unsigned)*p);
				out += 6;
			} else {
				*out++ = (char)*p;
			}
			break;
		}
	}
	return out;
}

static char *media_json_raw(char *out, const char *s) {
	size_t n = strlen(s);
	memcpy(out, s, n);
	return out + n;
}

char *media_state_json(struct polaris_server *s) {
	struct polaris_media *m = media_dbus_get(s);
	bool active = m && m->active;
	const char *title = active ? (m ? m->title : "") : "";
	const char *artist = active ? (m ? m->artist : "") : "";
	const char *album = active ? (m ? m->album : "") : "";
	const char *status = active && m && m->status[0] ? m->status : "Stopped";
	const char *art = active ? (m ? m->art : "") : "";
	const char *art_file = active ? (m ? m->art_file : "") : "";
	const char *player = active ? (m ? m->player : "") : "";
	size_t need = 160;
	need += media_json_escaped_len(title) + media_json_escaped_len(artist) +
		media_json_escaped_len(album) + media_json_escaped_len(status) +
		media_json_escaped_len(art) + media_json_escaped_len(art_file) +
		media_json_escaped_len(player);
	char *out = malloc(need);
	if (!out)
		return NULL;
	char *p = out;
	p = media_json_raw(p, "{\"active\":");
	p = media_json_raw(p, active ? "true" : "false");
	p = media_json_raw(p, ",\"title\":\"");
	p = media_json_escaped(p, title);
	p = media_json_raw(p, "\",\"artist\":\"");
	p = media_json_escaped(p, artist);
	p = media_json_raw(p, "\",\"album\":\"");
	p = media_json_escaped(p, album);
	p = media_json_raw(p, "\",\"status\":\"");
	p = media_json_escaped(p, status);
	p = media_json_raw(p, "\",\"art\":\"");
	p = media_json_escaped(p, art);
	p = media_json_raw(p, "\",\"art_file\":\"");
	p = media_json_escaped(p, art_file);
	p = media_json_raw(p, "\",\"player\":\"");
	p = media_json_escaped(p, player);
	p = media_json_raw(p, "\"}");
	*p = 0;
	return out;
}

/* ------------------------------------------------------------------ D-Bus parsing */

/* Variant readers return 1 when a value was consumed, 0 when a value of an
 * unexpected type was skipped, and a negative errno on a malformed message. */
static int media_read_variant_bool(sd_bus_message *m, bool *out) {
	char type = 0;
	const char *sig = NULL;
	int r = sd_bus_message_peek_type(m, &type, &sig);
	if (r <= 0)
		return r;
	if (type != 'v' || !sig || strcmp(sig, "b") != 0) {
		r = sd_bus_message_skip(m, "v");
		return r < 0 ? r : 0;
	}
	r = sd_bus_message_enter_container(m, 'v', "b");
	if (r <= 0)
		return r;
	int v = 0;
	r = sd_bus_message_read(m, "b", &v);
	if (r < 0)
		return r;
	r = sd_bus_message_exit_container(m);
	if (r < 0)
		return r;
	*out = v != 0;
	return 1;
}

static void media_append_piece(char *dst, size_t cap, size_t *used, const char *src) {
	if (*used >= cap)
		return;
	if (*used > 0 && *used + 2 < cap) {
		dst[(*used)++] = ',';
		dst[(*used)++] = ' ';
	}
	media_copy_text(dst + *used, cap - *used, src);
	*used += strlen(dst + *used);
}

static int media_read_variant_text(sd_bus_message *m, char *dst, size_t cap) {
	char type = 0;
	const char *sig = NULL;
	int r = sd_bus_message_peek_type(m, &type, &sig);
	if (r <= 0)
		return r;
	if (type != 'v' || !sig) {
		r = sd_bus_message_skip(m, "v");
		return r < 0 ? r : 0;
	}
	if (strcmp(sig, "s") == 0) {
		const char *v = NULL;
		r = sd_bus_message_enter_container(m, 'v', "s");
		if (r <= 0)
			return r;
		r = sd_bus_message_read(m, "s", &v);
		if (r < 0)
			return r;
		media_copy_text(dst, cap, v);
		r = sd_bus_message_exit_container(m);
		return r < 0 ? r : 1;
	}
	if (strcmp(sig, "as") == 0) {
		const char *v = NULL;
		size_t used = 0;
		dst[0] = 0;
		r = sd_bus_message_enter_container(m, 'v', "as");
		if (r <= 0)
			return r;
		r = sd_bus_message_enter_container(m, 'a', "s");
		if (r < 0)
			return r;
		if (r > 0) {
			while ((r = sd_bus_message_read(m, "s", &v)) > 0)
				media_append_piece(dst, cap, &used, v);
			if (r < 0)
				return r;
			r = sd_bus_message_exit_container(m);
			if (r < 0)
				return r;
		}
		r = sd_bus_message_exit_container(m);
		return r < 0 ? r : 1;
	}
	r = sd_bus_message_skip(m, "v");
	return r < 0 ? r : 0;
}

static int media_read_variant_url(sd_bus_message *m, char *dst, size_t cap) {
	char type = 0;
	const char *sig = NULL;
	int r = sd_bus_message_peek_type(m, &type, &sig);
	if (r <= 0)
		return r;
	if (type != 'v' || !sig || strcmp(sig, "s") != 0) {
		r = sd_bus_message_skip(m, "v");
		return r < 0 ? r : 0;
	}
	const char *v = NULL;
	r = sd_bus_message_enter_container(m, 'v', "s");
	if (r <= 0)
		return r;
	r = sd_bus_message_read(m, "s", &v);
	if (r < 0)
		return r;
	media_set_art(dst, cap, v);
	r = sd_bus_message_exit_container(m);
	return r < 0 ? r : 1;
}

static int media_parse_metadata(sd_bus_message *m, struct media_player *p) {
	char type = 0;
	const char *sig = NULL;
	int r = sd_bus_message_peek_type(m, &type, &sig);
	if (r <= 0)
		return r;
	if (type != 'v' || !sig || strcmp(sig, "a{sv}") != 0) {
		r = sd_bus_message_skip(m, "v");
		return r < 0 ? r : 0;
	}
	char title[POLARIS_MEDIA_TITLE_MAX] = { 0 };
	char artist[POLARIS_MEDIA_ARTIST_MAX] = { 0 };
	char album[POLARIS_MEDIA_ALBUM_MAX] = { 0 };
	char art[POLARIS_MEDIA_ART_MAX] = { 0 };
	r = sd_bus_message_enter_container(m, 'v', "a{sv}");
	if (r <= 0)
		return r;
	r = sd_bus_message_enter_container(m, 'a', "{sv}");
	if (r < 0)
		return r;
	if (r > 0) {
		while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
			const char *key = NULL;
			r = sd_bus_message_read(m, "s", &key);
			if (r < 0)
				return r;
			int q = 0;
			if (key && strcmp(key, "xesam:title") == 0) {
				q = media_read_variant_text(m, title, sizeof(title));
			} else if (key && strcmp(key, "xesam:artist") == 0) {
				q = media_read_variant_text(m, artist, sizeof(artist));
			} else if (key && strcmp(key, "xesam:album") == 0) {
				q = media_read_variant_text(m, album, sizeof(album));
			} else if (key && strcmp(key, "mpris:artUrl") == 0) {
				q = media_read_variant_url(m, art, sizeof(art));
			} else {
				q = sd_bus_message_skip(m, "v");
				if (q >= 0)
					q = 0;
			}
			if (q < 0)
				return q;
			r = sd_bus_message_exit_container(m);
			if (r < 0)
				return r;
		}
		if (r < 0)
			return r;
		r = sd_bus_message_exit_container(m);
		if (r < 0)
			return r;
	}
	r = sd_bus_message_exit_container(m); /* variant */
	if (r < 0)
		return r;
	media_copy_text(p->title, sizeof(p->title), title);
	media_copy_text(p->artist, sizeof(p->artist), artist);
	media_copy_text(p->album, sizeof(p->album), album);
	media_copy_text(p->art, sizeof(p->art), art);
	return 1;
}

static void media_player_clear_values(struct media_player *p) {
	p->ready = false;
	p->can_control = false;
	p->can_play = false;
	p->can_pause = false;
	p->can_next = false;
	p->can_prev = false;
	p->status[0] = 0;
	p->title[0] = 0;
	p->artist[0] = 0;
	p->album[0] = 0;
	p->art[0] = 0;
}

/* Reads a{sv} at the current position, applying only properties that exist. */
static int media_parse_props_dict(sd_bus_message *m, struct media_player *p) {
	int r = sd_bus_message_enter_container(m, 'a', "{sv}");
	if (r < 0)
		return r;
	if (r > 0) {
		while ((r = sd_bus_message_enter_container(m, 'e', "sv")) > 0) {
			const char *key = NULL;
			r = sd_bus_message_read(m, "s", &key);
			if (r < 0)
				return r;
			int q = 0;
			if (key && strcmp(key, "PlaybackStatus") == 0) {
				char st[16] = { 0 };
				q = media_read_variant_text(m, st, sizeof(st));
				if (q > 0)
					media_status_set(p->status, sizeof(p->status), st);
			} else if (key && strcmp(key, "Metadata") == 0) {
				q = media_parse_metadata(m, p);
			} else if (key && strcmp(key, "CanControl") == 0) {
				bool v = false;
				q = media_read_variant_bool(m, &v);
				if (q > 0)
					p->can_control = v;
			} else if (key && strcmp(key, "CanPlay") == 0) {
				bool v = false;
				q = media_read_variant_bool(m, &v);
				if (q > 0)
					p->can_play = v;
			} else if (key && strcmp(key, "CanPause") == 0) {
				bool v = false;
				q = media_read_variant_bool(m, &v);
				if (q > 0)
					p->can_pause = v;
			} else if (key && strcmp(key, "CanGoNext") == 0) {
				bool v = false;
				q = media_read_variant_bool(m, &v);
				if (q > 0)
					p->can_next = v;
			} else if (key && strcmp(key, "CanGoPrevious") == 0) {
				bool v = false;
				q = media_read_variant_bool(m, &v);
				if (q > 0)
					p->can_prev = v;
			} else {
				q = sd_bus_message_skip(m, "v");
				if (q >= 0)
					q = 0;
			}
			if (q < 0)
				return q;
			r = sd_bus_message_exit_container(m);
			if (r < 0)
				return r;
		}
		if (r < 0)
			return r;
		r = sd_bus_message_exit_container(m);
		if (r < 0)
			return r;
	}
	return 0;
}

/* ------------------------------------------------------------------ player table */

static bool media_is_player_name(const char *name) {
	return name && strncmp(name, MEDIA_PREFIX, MEDIA_PREFIX_LEN) == 0 &&
		name[MEDIA_PREFIX_LEN] != 0;
}

static struct media_player *media_find_id(struct media_bridge *b, uint32_t id) {
	if (!b || id == 0)
		return NULL;
	for (int i = 0; i < b->nplayers; i++) {
		if (b->players[i].id == id)
			return &b->players[i];
	}
	return NULL;
}

static struct media_player *media_find_name(struct media_bridge *b, const char *name) {
	if (!b || !name)
		return NULL;
	for (int i = 0; i < b->nplayers; i++) {
		if (strcmp(b->players[i].name, name) == 0)
			return &b->players[i];
	}
	return NULL;
}

static struct media_player *media_find_owner(struct media_bridge *b, const char *owner) {
	if (!b || !owner || !*owner)
		return NULL;
	for (int i = 0; i < b->nplayers; i++) {
		if (b->players[i].owner[0] && strcmp(b->players[i].owner, owner) == 0)
			return &b->players[i];
	}
	return NULL;
}

static void media_remove_player(struct media_bridge *b, struct media_player *p) {
	if (!b || !p)
		return;
	int idx = (int)(p - b->players);
	if (idx < 0 || idx >= b->nplayers)
		return;
	int tail = b->nplayers - idx - 1;
	if (tail > 0)
		memmove(&b->players[idx], &b->players[idx + 1],
			(size_t)tail * sizeof(b->players[0]));
	b->nplayers--;
	if (tail > 0)
		memset(&b->players[b->nplayers], 0, sizeof(b->players[0]));
}

static struct media_player *media_best_player(struct media_bridge *b, int min_rank) {
	struct media_player *best = NULL;
	int best_rank = 0;
	for (int i = 0; i < b->nplayers; i++) {
		struct media_player *p = &b->players[i];
		if (!p->ready)
			continue;
		int rank = media_status_rank(p->status);
		if (rank < min_rank || rank <= 0)
			continue;
		if (!best || rank > best_rank ||
				(rank == best_rank && p->serial < best->serial)) {
			best = p;
			best_rank = rank;
		}
	}
	return best;
}

/* A Playing player always beats a Paused one; Stopped players are not shown
 * (active stays false) but remain available as a target for media_cmd(play). */
static void media_publish(struct media_bridge *b) {
	struct polaris_media old = b->state;
	struct media_player *p = media_best_player(b, 2);
	if (!p) {
		media_state_reset(&b->state);
		if (old.active) {
			struct mediameta mm;
			memset(&mm, 0, sizeof(mm));
			snprintf(mm.status, sizeof(mm.status), "Stopped");
			mediameta_write(&mm);
			if (b->server)
				server_notify_changed(b->server);
		}
		return;
	}
	/* Resolve local cover art before resetting the snapshot so an unchanged
	 * track reuses the already-cached PNG without touching the disk. */
	char art_file[POLARIS_MEDIA_ARTFILE_MAX] = { 0 };
	if (p && p->art[0]) {
		char cache[POLARIS_MEDIA_ARTFILE_MAX];
		bool exists = false;
		if (media_art_prepare(p->art, cache, sizeof(cache), &exists)) {
			if (old.art_file[0] && strcmp(old.art, p->art) == 0 &&
					media_art_cache_ok(old.art_file) &&
					strlen(old.art_file) < sizeof(art_file)) {
				snprintf(art_file, sizeof(art_file), "%s", old.art_file);
			} else if (exists) {
				snprintf(art_file, sizeof(art_file), "%s", cache);
			} else if (strcmp(b->art_failed_cache, cache) != 0) {
				/* Decode in the background; the next media_publish() after the
				 * worker finishes picks up the cache file. */
				if (b->art_pid <= 0 && b->art_fd < 0) {
					(void)media_art_spawn(b, p->art, cache);
				} else if (strcmp(b->art_job_cache, cache) != 0) {
					snprintf(b->art_pending_url, sizeof(b->art_pending_url), "%s",
						p->art);
					snprintf(b->art_pending_cache, sizeof(b->art_pending_cache),
						"%s", cache);
				}
			}
		}
	}
	struct polaris_media *m = &b->state;
	memset(m, 0, sizeof(*m));
	m->active = true;
	media_copy_text(m->title, sizeof(m->title), p->title);
	media_copy_text(m->artist, sizeof(m->artist), p->artist);
	media_copy_text(m->album, sizeof(m->album), p->album);
	media_status_set(m->status, sizeof(m->status), p->status);
	media_copy_text(m->art, sizeof(m->art), p->art);
	media_copy_text(m->art_file, sizeof(m->art_file), art_file);
	media_copy_text(m->player, sizeof(m->player), p->name);
	m->can_control = p->can_control;
	m->can_play = p->can_play;
	m->can_pause = p->can_pause;
	m->can_next = p->can_next;
	m->can_prev = p->can_prev;
	if (memcmp(&old, m, sizeof(old)) == 0)
		return;
	/* Publish the lock-screen snapshot and tell the bar to refresh. */
	struct mediameta mm;
	memset(&mm, 0, sizeof(mm));
	mm.active = m->active;
	snprintf(mm.title, sizeof(mm.title), "%s", m->title);
	snprintf(mm.artist, sizeof(mm.artist), "%s", m->artist);
	snprintf(mm.status, sizeof(mm.status), "%s", m->status);
	snprintf(mm.art_file, sizeof(mm.art_file), "%s", m->art_file);
	mediameta_write(&mm);
	if (b->server)
		server_notify_changed(b->server);
}

static int media_request_get_all(struct media_bridge *b, struct media_player *p) {
	if (!b || !b->bus || !p || p->refresh_pending || !p->name[0])
		return 0;
	sd_bus_message *m = NULL;
	int r = sd_bus_message_new_method_call(b->bus, &m, p->name,
		MEDIA_MPRIS_PATH, MEDIA_PROPS_IFACE, "GetAll");
	if (r < 0)
		return r;
	r = sd_bus_message_append(m, "s", MEDIA_PLAYER_IFACE);
	if (r >= 0) {
		r = sd_bus_call_async(b->bus, NULL, m, media_on_get_all,
			(void *)(uintptr_t)p->id, 0);
	}
	sd_bus_message_unref(m);
	if (r >= 0)
		p->refresh_pending = true;
	return r;
}

static int media_request_owner(struct media_bridge *b, struct media_player *p) {
	if (!b || !b->bus || !p || !p->name[0])
		return 0;
	sd_bus_message *m = NULL;
	int r = sd_bus_message_new_method_call(b->bus, &m, MEDIA_BUS_DEST,
		MEDIA_BUS_PATH, MEDIA_BUS_DEST, "GetNameOwner");
	if (r < 0)
		return r;
	r = sd_bus_message_append(m, "s", p->name);
	if (r >= 0) {
		r = sd_bus_call_async(b->bus, NULL, m, media_on_get_owner,
			(void *)(uintptr_t)p->id, 0);
	}
	sd_bus_message_unref(m);
	return r;
}

static struct media_player *media_add_player(struct media_bridge *b, const char *name,
		const char *owner) {
	if (!b || !media_is_player_name(name))
		return NULL;
	if (b->nplayers >= MEDIA_MAX_PLAYERS) {
		LOG_DEBUG("media: player table full, ignoring %s", name);
		return NULL;
	}
	struct media_player *p = &b->players[b->nplayers++];
	memset(p, 0, sizeof(*p));
	p->id = ++b->next_id;
	if (p->id == 0)
		p->id = ++b->next_id;
	p->serial = ++b->next_serial;
	media_copy_text(p->name, sizeof(p->name), name);
	media_copy_text(p->owner, sizeof(p->owner), owner ? owner : "");
	media_status_set(p->status, sizeof(p->status), "Stopped");
	int r = p->owner[0] ? media_request_get_all(b, p) : media_request_owner(b, p);
	if (r < 0) {
		LOG_DEBUG("media: request for %s failed: %s", name, strerror(-r));
		b->nplayers--;
		memset(p, 0, sizeof(*p));
		return NULL;
	}
	return p;
}

static void media_remove_by_name(struct media_bridge *b, const char *name) {
	struct media_player *p = media_find_name(b, name);
	if (p)
		media_remove_player(b, p);
}

static int media_request_list(struct media_bridge *b) {
	if (!b || !b->bus || b->list_pending)
		return 0;
	sd_bus_message *m = NULL;
	int r = sd_bus_message_new_method_call(b->bus, &m, MEDIA_BUS_DEST,
		MEDIA_BUS_PATH, MEDIA_BUS_DEST, "ListNames");
	if (r < 0)
		return r;
	r = sd_bus_call_async(b->bus, NULL, m, media_on_list_names, b, 0);
	sd_bus_message_unref(m);
	if (r >= 0)
		b->list_pending = true;
	return r;
}

/* ------------------------------------------------------------------ D-Bus callbacks */

static int media_on_list_names(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct media_bridge *b = userdata;
	if (b != &g_media)
		return 0;
	b->list_pending = false;
	if (sd_bus_message_is_method_error(m, NULL))
		return 0;
	const char *name = NULL;
	int r = sd_bus_message_enter_container(m, 'a', "s");
	if (r <= 0)
		return 0;
	while ((r = sd_bus_message_read(m, "s", &name)) > 0) {
		if (!media_is_player_name(name) || media_find_name(b, name))
			continue;
		(void)media_add_player(b, name, "");
	}
	if (r >= 0)
		(void)sd_bus_message_exit_container(m);
	media_publish(b);
	return 0;
}

static int media_on_get_owner(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct media_bridge *b = &g_media;
	uint32_t id = (uint32_t)(uintptr_t)userdata;
	struct media_player *p = media_find_id(b, id);
	if (!p || p->owner[0])
		return 0;
	if (sd_bus_message_is_method_error(m, NULL)) {
		media_remove_player(b, p);
		media_publish(b);
		return 0;
	}
	const char *owner = NULL;
	int r = sd_bus_message_read(m, "s", &owner);
	if (r < 0 || !owner || !*owner) {
		media_remove_player(b, p);
		media_publish(b);
		return 0;
	}
	media_copy_text(p->owner, sizeof(p->owner), owner);
	r = media_request_get_all(b, p);
	if (r < 0)
		media_remove_player(b, p);
	media_publish(b);
	return 0;
}

static int media_on_get_all(sd_bus_message *m, void *userdata, sd_bus_error *ret_error) {
	(void)ret_error;
	struct media_bridge *b = &g_media;
	uint32_t id = (uint32_t)(uintptr_t)userdata;
	struct media_player *p = media_find_id(b, id);
	if (!p)
		return 0;
	p->refresh_pending = false;
	struct media_player tmp = *p;
	bool failed = sd_bus_message_is_method_error(m, NULL);
	media_player_clear_values(&tmp);
	if (!failed) {
		const char *sender = sd_bus_message_get_sender(m);
		if (sender && *sender)
			media_copy_text(tmp.owner, sizeof(tmp.owner), sender);
		int r = media_parse_props_dict(m, &tmp);
		if (r < 0)
			media_player_clear_values(&tmp);
	}
	if (!tmp.status[0])
		media_status_set(tmp.status, sizeof(tmp.status), "Stopped");
	tmp.ready = true;
	tmp.refresh_pending = false;
	*p = tmp;
	media_publish(b);
	return 0;
}

static int media_on_name_owner_changed(sd_bus_message *m, void *userdata,
		sd_bus_error *ret_error) {
	(void)ret_error;
	struct media_bridge *b = userdata;
	if (b != &g_media)
		return 0;
	const char *name = NULL, *old_owner = NULL, *new_owner = NULL;
	if (sd_bus_message_read(m, "sss", &name, &old_owner, &new_owner) < 0)
		return 0;
	(void)old_owner;
	if (!media_is_player_name(name))
		return 0;
	/* Always replace the candidate so callbacks from the previous owner are
	 * ignored by id and the new owner's properties are fetched from scratch. */
	media_remove_by_name(b, name);
	if (new_owner && *new_owner)
		(void)media_add_player(b, name, new_owner);
	media_publish(b);
	return 0;
}

static int media_on_properties_changed(sd_bus_message *m, void *userdata,
		sd_bus_error *ret_error) {
	(void)ret_error;
	struct media_bridge *b = userdata;
	if (b != &g_media)
		return 0;
	const char *iface = NULL;
	if (sd_bus_message_read(m, "s", &iface) < 0 || !iface ||
			strcmp(iface, MEDIA_PLAYER_IFACE) != 0)
		return 0;
	const char *sender = sd_bus_message_get_sender(m);
	struct media_player *p = media_find_owner(b, sender);
	if (!p)
		return 0;
	if (media_parse_props_dict(m, p) < 0)
		return 0;
	bool invalidated = false;
	const char *prop = NULL;
	int r = sd_bus_message_enter_container(m, 'a', "s");
	if (r > 0) {
		while ((r = sd_bus_message_read(m, "s", &prop)) > 0) {
			if (prop && *prop)
				invalidated = true;
		}
		if (r >= 0)
			(void)sd_bus_message_exit_container(m);
	}
	if (invalidated && !p->refresh_pending) {
		int q = media_request_get_all(b, p);
		if (q < 0)
			LOG_DEBUG("media: refresh for %s failed: %s", p->name, strerror(-q));
	}
	media_publish(b);
	return 0;
}

/* ------------------------------------------------------------------ event loop integration */

static void media_bridge_drop(struct media_bridge *b) {
	if (!b)
		return;
	media_art_abort(b);
	if (b->fd_src) {
		wl_event_source_remove(b->fd_src);
		b->fd_src = NULL;
	}
	b->bus_fd = -1;
	if (b->bus) {
		/* Do not flush here: teardown/reconnect must never block the compositor. */
		sd_bus_close(b->bus);
		sd_bus_unref(b->bus);
		b->bus = NULL;
	}
	b->nplayers = 0;
	b->list_pending = false;
	b->next_serial = 0;
	b->next_id = 0;
	media_state_reset(&b->state);
}

static void media_bridge_schedule_retry(struct media_bridge *b) {
	if (!b || !b->server || !b->server->loop)
		return;
	if (!b->retry_timer) {
		b->retry_timer = wl_event_loop_add_timer(b->server->loop,
			media_on_retry_timer, b);
		if (!b->retry_timer)
			return;
	}
	unsigned delay = b->retry_ms;
	if (delay < MEDIA_RETRY_MIN_MS)
		delay = MEDIA_RETRY_MIN_MS;
	if (delay > MEDIA_RETRY_MAX_MS)
		delay = MEDIA_RETRY_MAX_MS;
	wl_event_source_timer_update(b->retry_timer, (int)delay);
	b->retry_ms = delay > MEDIA_RETRY_MAX_MS / 2 ? MEDIA_RETRY_MAX_MS : delay * 2;
}

static bool media_bridge_update_sources(struct media_bridge *b) {
	if (!b || !b->bus || !b->server || !b->server->loop)
		return false;
	int fd = sd_bus_get_fd(b->bus);
	if (fd < 0)
		return false;
	int events = sd_bus_get_events(b->bus);
	if (events < 0)
		return false;
	uint32_t mask = 0;
	if (events & POLLIN)
		mask |= WL_EVENT_READABLE;
	if (events & POLLOUT)
		mask |= WL_EVENT_WRITABLE;
	if (!mask)
		mask = WL_EVENT_READABLE;
	if (b->fd_src && b->bus_fd != fd) {
		wl_event_source_remove(b->fd_src);
		b->fd_src = NULL;
		b->bus_fd = -1;
	}
	if (!b->fd_src) {
		b->fd_src = wl_event_loop_add_fd(b->server->loop, fd, mask,
			media_on_bus_fd, b);
		if (!b->fd_src)
			return false;
		b->bus_fd = fd;
	} else if (wl_event_source_fd_update(b->fd_src, mask) < 0) {
		return false;
	}
	return true;
}

static void media_bridge_disconnect(struct media_bridge *b, int err) {
	LOG_DEBUG("media: session bus disconnected: %s",
		strerror(err < 0 ? -err : err));
	media_bridge_drop(b);
	media_bridge_schedule_retry(b);
}

static bool media_bridge_pump(struct media_bridge *b) {
	if (!b || !b->bus)
		return false;
	int r;
	do {
		r = sd_bus_process(b->bus, NULL);
	} while (r > 0);
	if (r < 0) {
		media_bridge_disconnect(b, r);
		return false;
	}
	if (!media_bridge_update_sources(b)) {
		media_bridge_disconnect(b, -EIO);
		return false;
	}
	return true;
}

static int media_on_bus_fd(int fd, uint32_t mask, void *data) {
	(void)fd;
	struct media_bridge *b = data;
	if (!b || !b->bus)
		return 0;
	if (mask & (WL_EVENT_HANGUP | WL_EVENT_ERROR)) {
		media_bridge_disconnect(b, -ECONNRESET);
		return 0;
	}
	if (mask & WL_EVENT_WRITABLE) {
		int r = sd_bus_flush(b->bus);
		if (r < 0) {
			media_bridge_disconnect(b, r);
			return 0;
		}
	}
	(void)media_bridge_pump(b);
	return 0;
}

static int media_on_retry_timer(void *data) {
	struct media_bridge *b = data;
	if (!b || !b->server)
		return 0;
	if (!b->bus) {
		if (media_bridge_connect(b)) {
			LOG_DEBUG("media: session bus reconnected");
			return 0;
		}
		media_bridge_schedule_retry(b);
	}
	return 0;
}

static bool media_bridge_connect(struct media_bridge *b) {
	if (!b || !b->server || !b->server->loop)
		return false;
	if (b->bus)
		return true;
	sd_bus *bus = NULL;
	int r = sd_bus_open_user(&bus);
	if (r < 0) {
		LOG_DEBUG("media: session bus unavailable: %s", strerror(-r));
		return false;
	}
	(void)sd_bus_set_method_call_timeout(bus, MEDIA_CALL_TIMEOUT_USEC);
	b->bus = bus;
	b->bus_fd = -1;
	b->list_pending = false;
	b->nplayers = 0;
	b->next_id = 0;
	b->next_serial = 0;
	b->retry_ms = MEDIA_RETRY_MIN_MS;
	media_state_reset(&b->state);
	r = sd_bus_add_match(bus, NULL, MEDIA_MATCH_NAME_OWNER,
		media_on_name_owner_changed, b);
	if (r >= 0) {
		r = sd_bus_add_match(bus, NULL, MEDIA_MATCH_PROPERTIES,
			media_on_properties_changed, b);
	}
	if (r >= 0)
		r = media_request_list(b);
	if (r < 0 || !media_bridge_update_sources(b)) {
		LOG_DEBUG("media: session bus setup failed: %s",
			strerror(r < 0 ? -r : EIO));
		media_bridge_drop(b);
		return false;
	}
	if (b->retry_timer)
		wl_event_source_timer_update(b->retry_timer, 0);
	return true;
}

/* ------------------------------------------------------------------ public API */

static bool media_test_env_enabled(void) {
	const char *v = getenv("POLARIS_TEST_MEDIA");
	return v && strcmp(v, "1") == 0;
}

void media_dbus_init(struct polaris_server *s) {
	if (!s || !s->loop)
		return;
	if (g_media.server == s)
		return;
	if (g_media.server)
		media_dbus_fini(g_media.server);
	/* Nested/test compositors may live inside another desktop whose session bus
	 * belongs to someone else; stay passive unless explicitly opted in. */
	if ((s->nested || s->headless) && !media_test_env_enabled()) {
		LOG_DEBUG("media D-Bus skipped in %s mode (set POLARIS_TEST_MEDIA=1 to enable)",
			s->nested ? "nested" : "headless");
		return;
	}
	memset(&g_media, 0, sizeof(g_media));
	g_media.art_fd = -1;
	media_state_reset(&g_media.state);
	g_media.server = s;
	g_media.retry_ms = MEDIA_RETRY_MIN_MS;
	if (!media_bridge_connect(&g_media)) {
		media_bridge_schedule_retry(&g_media);
		return;
	}
	LOG_DEBUG("media: MPRIS D-Bus client ready");
}

void media_dbus_fini(struct polaris_server *s) {
	if (!s || g_media.server != s) {
		if (!g_media.server)
			media_state_reset(&g_media.state);
		return;
	}
	media_bridge_drop(&g_media);
	if (g_media.retry_timer) {
		wl_event_source_remove(g_media.retry_timer);
		g_media.retry_timer = NULL;
	}
	memset(&g_media, 0, sizeof(g_media));
	g_media.art_fd = -1;
	media_state_reset(&g_media.state);
}

void media_dbus_sync(struct polaris_server *s) {
	if (!s || g_media.server != s)
		return;
	if (!g_media.bus) {
		if (!media_bridge_connect(&g_media))
			return;
	} else if (media_request_list(&g_media) < 0) {
		LOG_DEBUG("media: ListNames refresh failed");
	}
	(void)media_bridge_pump(&g_media);
}

bool media_cmd(struct polaris_server *s, const char *cmd) {
	if (!s || !cmd || g_media.server != s || !g_media.bus)
		return false;
	const char *member = NULL;
	if (strcmp(cmd, "prev") == 0)
		member = "Previous";
	else if (strcmp(cmd, "play") == 0)
		member = "Play";
	else if (strcmp(cmd, "next") == 0)
		member = "Next";
	else if (strcmp(cmd, "play-pause") == 0)
		member = "PlayPause";
	else
		return false;
	/* Prefer the currently shown player; if playback is stopped, let Play (or
	 * PlayPause) start the best Stopped candidate instead. */
	struct media_player *p = media_best_player(&g_media, 2);
	if (!p)
		p = media_best_player(&g_media, 1);
	if (!p)
		return false;
	sd_bus_message *m = NULL;
	int r = sd_bus_message_new_method_call(g_media.bus, &m, p->name,
		MEDIA_MPRIS_PATH, MEDIA_PLAYER_IFACE, member);
	if (r < 0)
		return false;
	(void)sd_bus_message_set_expect_reply(m, 0);
	r = sd_bus_send(g_media.bus, m, NULL);
	sd_bus_message_unref(m);
	if (r < 0) {
		LOG_DEBUG("media: %s to %s failed: %s", member, p->name, strerror(-r));
		return false;
	}
	(void)media_bridge_pump(&g_media);
	return true;
}
