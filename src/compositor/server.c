#include "server.h"
#include "util.h"
#include "log.h"
#include "desktop.h"
#include "apps.h"
#include "state.h"
#include "stall.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/xwayland.h>

#define POLARIS_SETTINGS_DESKTOP_ID "polaris-settings.desktop"
#define POLARIS_SETTINGS_BIN "polaris-settings"

static bool desktop_id_is_settings(const char *id) {
	if (!id || !*id)
		return false;
	return strcasecmp(id, POLARIS_SETTINGS_DESKTOP_ID) == 0 ||
		strcasecmp(id, POLARIS_SETTINGS_BIN) == 0;
}

/* Seed the default taskbar pin with Settings on first run. An existing pinned
 * file (even an empty one after the user unpinned everything) and an explicit
 * `pinned =` config key both win, so the default never fights the user. */
static void pinned_apply_defaults(struct polaris_server *s) {
	if (!s || s->pinned.count > 0)
		return;
	if (s->config.pinned[0]) {
		pinned_parse_csv(s->config.pinned, &s->pinned);
		return;
	}
	char *path = pinned_path();
	bool has_file = path && access(path, F_OK) == 0;
	free(path);
	if (!has_file)
		pinned_add(&s->pinned, POLARIS_SETTINGS_DESKTOP_ID);
}

/* ------------------------------------------------------------------ config and reload */

static void server_parse_window_rules(struct polaris_server *s) {
	if (!s)
		return;
	s->nrules = pconfig_parse_window_rules(s->config.window_rules, s->rules,
		PCONFIG_MAX_RULES);
}

static void watch_appearance_dir(struct polaris_server *s, int fd) {
	if (!s || fd < 0)
		return;
	char *dir = polaris_config_dir();
	if (!dir)
		return;
	char *app = path_join(dir, "appearance");
	free(dir);
	if (!app)
		return;
	if (!mkdir_p(app, 0700)) {
		free(app);
		return;
	}
	int wd = inotify_add_watch(fd, app, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE |
		IN_DELETE | IN_MOVED_FROM);
	if (wd >= 0)
		s->appearance_wd = wd;
	free(app);
}

static int config_inotify_cb(int fd, uint32_t mask, void *data) {
	struct polaris_server *s = data;
	(void)mask;
	if (!s || fd < 0)
		return 0;
	char buf[4096];
	bool reload = false;
	bool appearance = false;
	bool appearance_dir_event = false;
	for (;;) {
		ssize_t n = read(fd, buf, sizeof(buf));
		if (n <= 0)
			break;
		for (char *p = buf; p < buf + n; ) {
			struct inotify_event *ev = (struct inotify_event *)p;
			if (s->appearance_wd >= 0 && ev->wd == s->appearance_wd) {
				appearance = true;
				if (ev->mask & IN_IGNORED)
					s->appearance_wd = -1;
			} else if (ev->len > 0) {
				if (strcmp(ev->name, "config") == 0 ||
						strcmp(ev->name, "theme") == 0 ||
						strcmp(ev->name, "themes") == 0)
					reload = true;
				if (strcmp(ev->name, "appearance") == 0)
					appearance_dir_event = true;
			}
			p += sizeof(struct inotify_event) + ev->len;
		}
	}
	if (appearance_dir_event) {
		watch_appearance_dir(s, fd);
		appearance = true;
	}
	if (reload)
		server_reload(s);
	else if (appearance)
		server_notify_changed(s);
	return 0;
}

static void setup_config_watch(struct polaris_server *s) {
	int fd = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	if (fd < 0) {
		LOG_WARN("config watch unavailable: %s", strerror(errno));
		return;
	}
	char *dir = polaris_config_dir();
	if (!mkdir_p(dir, 0700)) {
		close(fd);
		free(dir);
		return;
	}
	int wd = inotify_add_watch(fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_CREATE |
		IN_DELETE | IN_MOVED_FROM);
	if (wd < 0) {
		LOG_WARN("config watch failed for %s: %s", dir, strerror(errno));
		close(fd);
		free(dir);
		return;
	}
	s->inotify_fd = fd;
	s->config_dir_wd = wd;
	s->appearance_wd = -1;
	watch_appearance_dir(s, fd);
	char *themes = path_join(dir, "themes");
	if (access(themes, F_OK) == 0)
		s->config_wd = inotify_add_watch(fd, themes, IN_CLOSE_WRITE | IN_MOVED_TO |
			IN_CREATE | IN_DELETE);
	free(themes);
	free(dir);
	s->config_watch = wl_event_loop_add_fd(s->loop, fd, WL_EVENT_READABLE,
		config_inotify_cb, s);
}

void server_init_config(struct polaris_server *s) {
	if (!s)
		return;
	s->config_wd = -1;
	s->config_dir_wd = -1;
	s->appearance_wd = -1;
	char *dir = polaris_config_dir();
	if (!mkdir_p(dir, 0700)) {
		/* Continue with defaults; the directory may be read-only. */
	}
	s->config_path = path_join(dir, "config");
	s->theme_path = path_join(dir, "theme");
	free(dir);
	pconfig_defaults(&s->config);
	pconfig_load(&s->config, s->config_path);
	server_parse_window_rules(s);
	ptheme_load_config(&s->theme, &s->config);
	ptheme_load_shell_config(&s->shell_theme, &s->config);
	pinned_load(&s->pinned);
	/* Pinned file wins; otherwise config `pinned`, otherwise the Settings default. */
	pinned_apply_defaults(s);
	setup_config_watch(s);
}

void server_update_bar_metrics(struct polaris_server *s) {
	wm_update_bar(s);
}

void server_publish_appearance(struct polaris_server *s) {
	if (!s)
		return;
	if (!appearance_write_ex(&s->theme, s->config.font, s->config.ui_scale,
		s->config.shell_flow, s->config.shell_background, s->config.shell_glass,
		s->config.shell_blur, s->config.shell_opacity, s->config.shell_glass_strength))
		LOG_WARN("could not write appearance.json");
}

/* Publish the session environment to the D-Bus activation environment.
 * D-Bus-activated services (notably the xdg-desktop-portal backend that opens
 * the ATEX file chooser) do not inherit the compositor's environment, so
 * without this they get no WAYLAND_DISPLAY and cannot create a window. Runs
 * as a short-lived forked helper so the event loop never blocks, and fails
 * quietly when the helper or session bus is unavailable. */
void server_publish_session_env(struct polaris_server *s) {
	if (!s || s->terminating)
		return;
	static const char *const names[] = {
		"WAYLAND_DISPLAY", "XDG_CURRENT_DESKTOP", "XDG_SESSION_DESKTOP",
		"XDG_SESSION_TYPE", "DESKTOP_SESSION", "XDG_RUNTIME_DIR",
		"XDG_DATA_DIRS", "XDG_CONFIG_HOME", "XDG_DATA_HOME",
		"XDG_CACHE_HOME", "XDG_STATE_HOME", "XCURSOR_THEME",
		"XCURSOR_SIZE",
	};
	const char *display = s->xwayland && s->xwayland->display_name &&
		s->xwayland->display_name[0] ? s->xwayland->display_name : NULL;
	char display_env[64];
	const char *argv[sizeof(names) / sizeof(names[0]) + 3];
	size_t argc = 0;
	argv[argc++] = "dbus-update-activation-environment";
	for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
		const char *v = getenv(names[i]);
		if (v && *v)
			argv[argc++] = names[i];
	}
	/* Only ever publish our own XWayland display, never an outer X session's;
	 * an explicit empty value clears a stale DISPLAY until XWayland is ready. */
	if (display) {
		snprintf(display_env, sizeof(display_env), "DISPLAY=%s", display);
		argv[argc++] = display_env;
	} else {
		argv[argc++] = "DISPLAY=";
	}
	if (argc <= 1)
		return;
	argv[argc] = NULL;
	pid_t pid = fork();
	if (pid < 0) {
		LOG_DEBUG("could not fork dbus-update-activation-environment");
		return;
	}
	if (pid == 0) {
		(void)setsid();
		server_close_extra_fds();
		int devnull = open("/dev/null", O_RDWR);
		if (devnull >= 0) {
			dup2(devnull, STDIN_FILENO);
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			if (devnull > STDERR_FILENO)
				close(devnull);
		}
		signal(SIGPIPE, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		signal(SIGHUP, SIG_DFL);
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		execvp(argv[0], (char *const *)argv);
		_exit(127);
	}
	LOG_DEBUG("published session environment to the D-Bus activation daemon");
}

void server_reload(struct polaris_server *s) {
	if (!s)
		return;
	uint64_t stall_t0 = STALL_BEGIN();
	LOG_INFO("reloading configuration");
	bool lock_was = session_lock_enabled(s);
	pconfig_defaults(&s->config);
	pconfig_load(&s->config, s->config_path);
	if (s->config.lock_enabled != lock_was)
		LOG_WARN("lock: lock_enabled = %s takes effect after Polaris is restarted",
			s->config.lock_enabled ? "on" : "off");
	server_parse_window_rules(s);
	ptheme_load_config(&s->theme, &s->config);
	ptheme_load_shell_config(&s->shell_theme, &s->config);
	s->use_alt = s->nested || strcmp(s->config.modifier, "alt") == 0;
	pinned_list_free(&s->pinned);
	pinned_load(&s->pinned);
	pinned_apply_defaults(s);
	server_apply_keyboard_config(s);
	server_apply_pointer_config(s);
	server_cursor_reload(s);
	server_apply_idle_config(s);
	server_output_apply_scale(s);
	server_update_bg(s);
	server_look_reload(s);
	server_blur_config_apply(s);
	server_frame_apply_config(s);
	nightlight_apply(s);
	wm_apply_theme(s);
	wm_window_rules_refresh(s);
	wm_apply_window_style(s);
	wm_apply_window_transparency(s);
	notifications_ui_apply_config(s);
	osd_apply_config(s);
	server_sync_bars(s);
	wm_update_bar(s);
	wm_bar_visibility_changed(s);
	wm_update_launcher(s);
	extras_reload(s);
	server_publish_appearance(s);
	server_publish_session_env(s);
	if (s->confirm.active)
		confirm_redraw(s);
	server_notify_changed(s);
	STALL_END(stall_t0, "server reload");
}

static int notify_timer_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->running || s->terminating)
		return 0;
	server_notify_flush(s);
	return 0;
}

void server_notify_changed(struct polaris_server *s) {
	if (!s || s->terminating)
		return;
	s->notify_pending = true;
	if (s->notify_timer) {
		/* One-shot; resetting to 15ms coalesces a burst of state changes
		 * into a single JSON build, state write and mesh publish. */
		wl_event_source_timer_update(s->notify_timer, 15);
	} else {
		server_notify_flush(s);
	}
}

void server_notify_flush(struct polaris_server *s) {
	if (!s || s->terminating || !s->notify_pending)
		return;
	s->notify_pending = false;
	if (s->notify_timer)
		wl_event_source_timer_update(s->notify_timer, 0);
	uint64_t t0 = STALL_BEGIN();
	mesh_refresh(s);
	char *j = ipc_state_json(s);
	if (j) {
		if (!s->last_state_json || strcmp(j, s->last_state_json) != 0) {
			if (server_state_write(s, j)) {
				free(s->last_state_json);
				s->last_state_json = j;
				j = NULL;
			}
		}
		free(j);
	}
	STALL_END(t0, "notify state write");
	uint64_t t1 = STALL_BEGIN();
	mesh_publish(s);
	STALL_END(t1, "notify mesh publish");
	uint64_t t2 = STALL_BEGIN();
	ipc_broadcast_snapshot(s);
	STALL_END(t2, "notify snapshot broadcast");
}

void server_notify_init(struct polaris_server *s) {
	if (!s || !s->loop || s->notify_timer)
		return;
	s->notify_timer = wl_event_loop_add_timer(s->loop, notify_timer_cb, s);
}

void server_request_quit(struct polaris_server *s) {
	if (!s || s->terminating)
		return;
	s->terminating = true;
	s->running = false;
	if (s->display)
		wl_display_terminate(s->display);
}

void server_terminate(struct polaris_server *s) {
	server_request_quit(s);
}

/* ------------------------------------------------------------------ spawning */

void server_close_extra_fds(void) {
	int maxfd = (int)sysconf(_SC_OPEN_MAX);
	if (maxfd < 0 || maxfd > 65536)
		maxfd = 1024;
	for (int fd = 3; fd < maxfd; fd++)
		close(fd);
}

/* Runs in a freshly forked child before any disk I/O or exec. Everything a
 * spawned app needs is set up here, so the parent compositor never waits on a
 * slow/failing disk while opening apps. */
static void spawn_child_prepare(struct polaris_server *s, const char *env_name,
		const char *env_val) {
	/* Give every spawned app its own session and process group so signals
	 * aimed at a process group (Ctrl-C, kill -- -PGID, terminal hangup) can
	 * never reach the compositor or its other children. */
	(void)setsid();
	server_close_extra_fds();
	signal(SIGPIPE, SIG_DFL);
	signal(SIGCHLD, SIG_DFL);
	signal(SIGTERM, SIG_DFL);
	signal(SIGINT, SIG_DFL);
	signal(SIGHUP, SIG_DFL);
	sigset_t empty;
	sigemptyset(&empty);
	sigprocmask(SIG_SETMASK, &empty, NULL);
	/* Children talk to our XWayland only; never leak an outer DISPLAY. */
	if (s && s->xwayland && s->xwayland->display_name && s->xwayland->display_name[0])
		setenv("DISPLAY", s->xwayland->display_name, 1);
	else
		unsetenv("DISPLAY");
	if (env_name) {
		if (env_val)
			setenv(env_name, env_val, 1);
		else
			unsetenv(env_name);
	}
}

bool server_spawn_argv_env(struct polaris_server *s, char *const argv[],
		const char *env_name, const char *env_val, pid_t *pid_out) {
	if (!argv || !argv[0] || !argv[0][0])
		return false;
	pid_t pid = fork();
	if (pid < 0) {
		LOG_ERR("fork failed: %s", strerror(errno));
		return false;
	}
	if (pid == 0) {
		spawn_child_prepare(s, env_name, env_val);
		execvp(argv[0], argv);
		_exit(127);
	}
	if (pid_out)
		*pid_out = pid;
	return true;
}

bool server_spawn_argv(struct polaris_server *s, char *const argv[], pid_t *pid_out) {
	return server_spawn_argv_env(s, argv, NULL, NULL, pid_out);
}

/* Splits a command line into argv without invoking a shell. Supports single/double quotes
 * and backslash escapes. Returns heap argv (NULL-terminated) or NULL. */
static char **split_command_line(const char *line, int *argc_out) {
	if (!line)
		return NULL;
	int cap = 16, argc = 0;
	char **argv = xcalloc((size_t)cap, sizeof(char *));
	struct strbuf cur;
	strbuf_init(&cur);
	bool in_token = false;
	char quote = 0;
	for (const char *p = line; ; p++) {
		char ch = *p;
		if (ch == 0 || (ch == ' ' && !quote) || (ch == '\t' && !quote)) {
			if (in_token) {
				if (argc + 2 > cap) {
					cap *= 2;
					argv = xrealloc(argv, (size_t)cap * sizeof(char *));
				}
				argv[argc++] = xstrdup(cur.data ? cur.data : "");
				strbuf_reset(&cur);
				in_token = false;
			}
			if (ch == 0)
				break;
			continue;
		}
		if (quote) {
			if (ch == quote) {
				quote = 0;
			} else if (ch == '\\' && quote == '"' && p[1]) {
				p++;
				strbuf_append_ch(&cur, *p);
			} else {
				strbuf_append_ch(&cur, ch);
			}
			in_token = true;
			continue;
		}
		if (ch == '"' || ch == '\'') {
			quote = ch;
			in_token = true;
			continue;
		}
		if (ch == '\\' && p[1]) {
			p++;
			strbuf_append_ch(&cur, *p);
			in_token = true;
			continue;
		}
		strbuf_append_ch(&cur, ch);
		in_token = true;
	}
	strbuf_free(&cur);
	if (argc == 0) {
		free(argv);
		if (argc_out)
			*argc_out = 0;
		return NULL;
	}
	argv[argc] = NULL;
	if (argc_out)
		*argc_out = argc;
	return argv;
}

bool server_spawn_line(struct polaris_server *s, const char *line, pid_t *pid_out) {
	int argc = 0;
	char **argv = split_command_line(line, &argc);
	if (!argv || argc == 0)
		return false;
	bool ok = server_spawn_argv(s, argv, pid_out);
	for (int i = 0; i < argc; i++)
		free(argv[i]);
	free(argv);
	return ok;
}

bool server_spawn_settings_section(struct polaris_server *s, const char *section) {
	if (!s)
		return false;
	if (section && section[0]) {
		char opt[128];
		snprintf(opt, sizeof(opt), "--section=%s", section);
		if (s->settings_path && s->settings_path[0]) {
			char *argv[] = { s->settings_path, opt, NULL };
			return server_spawn_argv(s, argv, NULL);
		}
		char *line = xasprintf("%s %s", POLARIS_SETTINGS_BIN, opt);
		bool ok = server_spawn_line(s, line, NULL);
		free(line);
		return ok;
	}
	if (s->settings_path && s->settings_path[0]) {
		char *argv[] = { s->settings_path, NULL };
		return server_spawn_argv(s, argv, NULL);
	}
	return server_spawn_line(s, POLARIS_SETTINGS_BIN, NULL);
}

bool server_spawn_settings(struct polaris_server *s) {
	return server_spawn_settings_section(s, NULL);
}

/* Desktop-entry lookup scans every applications directory and reads every
 * .desktop file. Do that in the forked child, not in the compositor's event
 * loop: on a failing/slow HDD a synchronous scan freezes the pointer and every
 * input event for seconds while an app opens. */
static void spawn_desktop_child(struct polaris_server *s, const char *desktop_id) {
	spawn_child_prepare(s, NULL, NULL);
	struct desktop_list list;
	memset(&list, 0, sizeof(list));
	desktop_list_load(&list);
	struct desktop_entry *e = desktop_list_find(&list, desktop_id);
	char *with_suffix = NULL;
	if (!e) {
		with_suffix = xasprintf("%s.desktop", desktop_id);
		e = desktop_list_find(&list, with_suffix);
	}
	if (!e) {
		free(with_suffix);
		desktop_list_free(&list);
		/* Settings is built in; launch it even when no desktop entry is
		 * installed yet (source checkout, custom prefix, minimal distro). */
		if (desktop_id_is_settings(desktop_id)) {
			recent_touch(desktop_id);
			if (s->settings_path && s->settings_path[0]) {
				char *argv[] = { s->settings_path, NULL };
				execvp(argv[0], argv);
			} else {
				char *argv[] = { (char *)POLARIS_SETTINGS_BIN, NULL };
				execvp(argv[0], argv);
			}
		}
		_exit(127);
	}
	recent_touch(e->id && e->id[0] ? e->id : desktop_id);
	char **argv = NULL;
	int argc = 0;
	if (desktop_build_argv(e, &argv, &argc) && argc > 0) {
		if (e->terminal) {
			char *term = server_default_terminal(s);
			if (term) {
				int tcap = argc + 4;
				char **targv = xcalloc((size_t)tcap, sizeof(char *));
				int ti = 0;
				targv[ti++] = term;
				targv[ti++] = "-e";
				for (int i = 0; i < argc; i++)
					targv[ti++] = argv[i];
				targv[ti] = NULL;
				execvp(targv[0], targv);
			}
		} else {
			execvp(argv[0], argv);
		}
	}
	_exit(127);
}

bool server_spawn_desktop(struct polaris_server *s, const char *desktop_id) {
	if (!desktop_id || !*desktop_id)
		return false;
	pid_t pid = fork();
	if (pid < 0) {
		LOG_ERR("fork failed: %s", strerror(errno));
		return false;
	}
	if (pid == 0)
		spawn_desktop_child(s, desktop_id);
	return true;
}

/* True when prog is an executable path or found on PATH. */
static bool program_available(const char *prog) {
	if (!prog || !*prog)
		return false;
	if (strchr(prog, '/'))
		return access(prog, X_OK) == 0;
	const char *path = getenv("PATH");
	if (!path || !*path)
		path = "/usr/bin:/bin";
	char *copy = xstrdup(path);
	bool ok = false;
	char *save = NULL;
	for (char *dir = strtok_r(copy, ":", &save); dir && !ok; dir = strtok_r(NULL, ":", &save)) {
		if (!*dir)
			continue;
		char *full = path_join(dir, prog);
		if (access(full, X_OK) == 0)
			ok = true;
		free(full);
	}
	free(copy);
	return ok;
}

/* Runs the configured command line with the path appended as its own argv
 * element (never through a shell). Returns false only when the program cannot
 * be found or cannot be spawned, so the caller can fall back to xdg-open. */
static bool server_spawn_default_app(struct polaris_server *s, const char *cmdline,
		const char *path, int kind) {
	int argc = 0;
	char **argv = split_command_line(cmdline, &argc);
	if (!argv || argc == 0) {
		for (int i = 0; i < argc; i++)
			free(argv[i]);
		free(argv);
		LOG_WARN("open-path: empty %s command; falling back to xdg-open", papps_kind_name(kind));
		return false;
	}
	bool ok = false;
	if (!program_available(argv[0])) {
		LOG_WARN("open-path: %s app '%s' not found; falling back to xdg-open",
			papps_kind_name(kind), argv[0]);
	} else {
		char **full = xcalloc((size_t)argc + 2, sizeof(char *));
		for (int i = 0; i < argc; i++)
			full[i] = argv[i];
		full[argc] = (char *)path;
		full[argc + 1] = NULL;
		ok = server_spawn_argv(s, full, NULL);
		if (ok)
			LOG_INFO("open-path: opened %s with %s", papps_kind_name(kind), argv[0]);
		free(full);
	}
	for (int i = 0; i < argc; i++)
		free(argv[i]);
	free(argv);
	return ok;
}

bool server_open_path(struct polaris_server *s, const char *path) {
	if (!s || !path || !*path)
		return false;
	char clean[4096];
	while (*path == ' ' || *path == '\t')
		path++;
	snprintf(clean, sizeof(clean), "%s", path);
	size_t cl = strlen(clean);
	while (cl > 0 && (clean[cl - 1] == ' ' || clean[cl - 1] == '\t' || clean[cl - 1] == '\n'))
		clean[--cl] = 0;
	if (!clean[0])
		return false;
	struct stat st;
	if (stat(clean, &st) != 0)
		return false;
	size_t len = strlen(clean);
	if (S_ISREG(st.st_mode) && len > 8 && strcmp(clean + len - 8, ".desktop") == 0) {
		const char *base = strrchr(clean, '/');
		base = base ? base + 1 : clean;
		struct desktop_entry e;
		memset(&e, 0, sizeof(e));
		if (desktop_parse_file(clean, base, &e)) {
			char **argv = NULL;
			int argc = 0;
			bool ok = false;
			if (desktop_build_argv(&e, &argv, &argc) && argc > 0) {
				if (e.terminal) {
					char *term = server_default_terminal(s);
					if (term) {
						char **targv = xcalloc((size_t)argc + 4, sizeof(char *));
						int ti = 0;
						targv[ti++] = term;
						targv[ti++] = "-e";
						for (int i = 0; i < argc; i++)
							targv[ti++] = argv[i];
						targv[ti] = NULL;
						ok = server_spawn_argv(s, targv, NULL);
						free(targv);
					}
				} else {
					ok = server_spawn_argv(s, argv, NULL);
				}
				desktop_argv_free(argv, argc);
			}
			desktop_entry_free(&e);
			if (ok)
				return true;
		}
	}
	int kind = papps_kind_for_path(clean);
	const char *app = NULL;
	if (kind == PAPPS_KIND_DIRECTORY)
		app = s->config.default_file_manager;
	else if (kind == PAPPS_KIND_BROWSER)
		app = s->config.default_browser;
	else if (kind == PAPPS_KIND_EDITOR)
		app = s->config.default_editor;
	if (app && app[0] && server_spawn_default_app(s, app, clean, kind))
		return true;
	char *argv[] = { (char *)"xdg-open", clean, NULL };
	if (server_spawn_argv(s, argv, NULL))
		return true;
	LOG_WARN("open-path: cannot launch xdg-open for %s", clean);
	return false;
}

void server_start_desktop(struct polaris_server *s) {
	if (!s || s->no_desktop || s->desktop_pid > 0 || s->desktop_toplevel)
		return;
	/* Desktop needs a real output: starting it before the first DRM output
	 * exists leaves it sized to a fallback box and racing the login. It is
	 * started from server_handle_new_output once an output is present. */
	if (!server_primary_output(s)) {
		LOG_DEBUG("desktop launch deferred until an output exists");
		return;
	}
	if (!s->desktop_path || access(s->desktop_path, X_OK) != 0) {
		LOG_WARN("desktop binary not available at %s", s->desktop_path ? s->desktop_path : "?");
		return;
	}
	char *argv[] = { s->desktop_path, NULL };
	if (server_spawn_argv(s, argv, &s->desktop_pid)) {
		LOG_INFO("started desktop (pid %d)", (int)s->desktop_pid);
	} else {
		s->desktop_pid = 0;
	}
}

bool server_start_wallpaper_picker(struct polaris_server *s) {
	if (!s)
		return false;
	if (s->wallpaper_picker_pid > 0 && kill(s->wallpaper_picker_pid, 0) == 0)
		return true;
	s->wallpaper_picker_pid = 0;
	if (s->wallpaper_picker_path && access(s->wallpaper_picker_path, X_OK) == 0) {
		char *argv[] = { s->wallpaper_picker_path, NULL };
		if (server_spawn_argv(s, argv, &s->wallpaper_picker_pid))
			return true;
		s->wallpaper_picker_pid = 0;
		return false;
	}
	if (server_spawn_line(s, "polaris-wallpaper", &s->wallpaper_picker_pid))
		return true;
	s->wallpaper_picker_pid = 0;
	return false;
}

void server_stop_desktop(struct polaris_server *s) {
	if (!s)
		return;
	if (s->desktop_pid > 0)
		kill(s->desktop_pid, SIGTERM);
	s->desktop_pid = 0;
	s->desktop_toplevel = NULL;
}

char *server_default_terminal(struct polaris_server *s) {
	if (s && s->config.terminal[0])
		return xstrdup(s->config.terminal);
	static const char *candidates[] = { "foot", "alacritty", "kitty", "wezterm",
		"weston-terminal", "xterm", NULL };
	const char *path = getenv("PATH");
	if (!path)
		path = "/usr/bin:/bin";
	for (int i = 0; candidates[i]; i++) {
		char *copy = xstrdup(path);
		char *save = NULL;
		for (char *dir = strtok_r(copy, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
			char *full = path_join(dir, candidates[i]);
			if (access(full, X_OK) == 0) {
				free(copy);
				return full;
			}
			free(full);
		}
		free(copy);
	}
	return NULL;
}

void server_startup_apps(struct polaris_server *s) {
	if (!s || !s->config.autostart[0])
		return;
	char *copy = xstrdup(s->config.autostart);
	char *save = NULL;
	for (char *cmd = strtok_r(copy, ";", &save); cmd; cmd = strtok_r(NULL, ";", &save)) {
		char *trimmed = trim_inplace(cmd);
		if (*trimmed)
			server_spawn_line(s, trimmed, NULL);
	}
	free(copy);
}

/* ------------------------------------------------------------------ launcher and bar */

static bool launcher_toplevel_mapped(struct polaris_server *s) {
	struct polaris_toplevel *t;
	wl_list_for_each(t, &s->toplevels, link) {
		if (t->is_launcher && t->mapped)
			return true;
	}
	return false;
}

void server_ensure_launcher(struct polaris_server *s, bool menu_mode) {
	if (!s)
		return;
	if (s->launcher_pid > 0) {
		/* Existing process: let a freshly spawned launcher finish mapping. A
		 * live pid that has stayed unmapped past the grace period is stuck
		 * (blocked before creating its window); replace it instead of
		 * silently ignoring every future launcher request. */
		if (kill(s->launcher_pid, 0) == 0) {
			if (launcher_toplevel_mapped(s))
				return;
			int64_t waited = s->launcher_spawn_ms > 0 ? polaris_now_ms() - s->launcher_spawn_ms : 0;
			if (waited < 800)
				return;
			LOG_WARN("launcher process %d did not map within %lld ms; replacing it",
				(int)s->launcher_pid, (long long)waited);
			kill(s->launcher_pid, SIGKILL);
		}
		s->launcher_pid = 0;
	}
	if (!s->launcher_path || !s->launcher_path[0]) {
		LOG_WARN("launcher binary not available");
		return;
	}
	s->launcher_menu = menu_mode;
	char *argv[] = { s->launcher_path, menu_mode ? (char *)"--menu" : (char *)"--apps", NULL };
	if (server_spawn_argv(s, argv, &s->launcher_pid)) {
		s->launcher_spawn_ms = polaris_now_ms();
		LOG_INFO("started launcher %s (pid %d)", menu_mode ? "menu" : "apps",
			(int)s->launcher_pid);
	} else {
		s->launcher_pid = 0;
		s->launcher_spawn_ms = 0;
		LOG_ERR("could not spawn launcher (%s)", s->launcher_path);
	}
}

void server_toggle_launcher(struct polaris_server *s, bool menu_mode) {
	if (!s)
		return;
	if (s->launcher_open || (s->focused && s->focused->is_launcher)) {
		server_close_launcher(s);
		return;
	}
	server_ensure_launcher(s, menu_mode);
}

void server_close_launcher(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t = s->focused;
	if (t && t->is_launcher)
		wm_toplevel_close(t);
	struct polaris_toplevel *iter;
	wl_list_for_each(iter, &s->toplevels, link) {
		if (iter->is_launcher && iter->mapped && iter != t)
			wm_toplevel_close(iter);
	}
	s->launcher_open = false;
	s->launcher_menu = false;
	wm_bar_visibility_changed(s);
	if (s->cursor)
		wm_bar_autohide_motion(s, s->cursor->x, s->cursor->y);
	server_notify_changed(s);
}

static struct polaris_bar *bar_find_output(struct polaris_server *s, const char *output) {
	if (!s || !output)
		return NULL;
	for (int i = 0; i < s->nbars; i++) {
		if (strcmp(s->bars[i].output, output) == 0)
			return &s->bars[i];
	}
	return NULL;
}

static bool edge_name_ok(const char *e) { return e && (!strcmp(e,"bottom")||!strcmp(e,"top")||!strcmp(e,"left")||!strcmp(e,"right")); }
bool server_bar_edge_is_top(const char *edge) { return edge && strcmp(edge,"top")==0; }
bool server_bar_edge_is_vertical(const char *edge) { return edge && (!strcmp(edge,"left")||!strcmp(edge,"right")); }
const char *server_bar_slot_edge(const struct polaris_bar *slot) { return slot && slot->edge[0] ? slot->edge : NULL; }
bool server_bar_slot_has_edge(const struct polaris_bar *slot, const char *edge) {
	if (!slot || !edge) return false;
	return slot->edge[0] ? strcmp(slot->edge, edge)==0 : true; /* primary slot handled by caller via config */
}
static struct polaris_bar *bar_find_slot(struct polaris_server *s, const char *output, const char *edge) {
	if (!s) return NULL;
	const char *o = output ? output : "";
	const char *e = edge && edge[0] ? edge : "";
	for (int i = 0; i < s->nbars; i++) {
		const char *se = s->bars[i].edge[0] ? s->bars[i].edge : "";
		if (strcmp(s->bars[i].output, o)==0 && strcmp(se, e)==0) return &s->bars[i];
	}
	return NULL;
}
const char *server_toplevel_bar_edge(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!t) return s ? s->config.bar_position : "bottom";
	if (t->bar_edge[0]) return t->bar_edge;
	return s ? s->config.bar_position : "bottom";
}
static struct polaris_bar *bar_alloc_slot2(struct polaris_server *s, const char *output, const char *edge) {
	if (!s)
		return NULL;
	struct polaris_bar *slot = bar_find_slot(s, output, edge);
	if (slot)
		return slot;
	if (s->nbars >= POLARIS_MAX_BARS)
		return NULL;
	slot = &s->bars[s->nbars++];
	memset(slot, 0, sizeof(*slot));
	snprintf(slot->output, sizeof(slot->output), "%s", output ? output : "");
	if (edge && edge[0] && edge_name_ok(edge)) snprintf(slot->edge, sizeof(slot->edge), "%s", edge);
	/* A bar created while auto-hide is already active starts tucked away. */
	slot->hidden = strcmp(s->config.bar_visibility, "autohide") == 0;
	slot->vis_target = strcmp(s->config.bar_visibility, "autohide") == 0 ? -1 : 0;
	return slot;
}

static struct polaris_bar *bar_alloc_slot(struct polaris_server *s, const char *output) { return bar_alloc_slot2(s, output, ""); }
static void bar_free_slot(struct polaris_server *s, struct polaris_bar *slot) {
	if (!s || !slot)
		return;
	if (slot->pid > 0)
		kill(slot->pid, SIGTERM);
	slot->pid = 0;
	slot->spawn_ms = 0;
	slot->toplevel = NULL;
	slot->hidden = false;
	slot->vis_offset = 0;
	slot->vis_target = 0;
	slot->vis_deadline_ms = 0;
	slot->restarts = 0;
	slot->restart_window = 0;
	slot->output[0] = 0; slot->edge[0] = 0;
	slot->has_start_anchor = false;
	slot->start_x = slot->start_y = slot->start_w = slot->start_h = 0;
}

static bool bar_output_exists(struct polaris_server *s, const char *output) {
	if (!output || !*output)
		return !s->config.bar_per_screen;
	struct polaris_output *o;
	wl_list_for_each(o, &s->outputs, link) {
		const char *name = o->wlr_output && o->wlr_output->name ? o->wlr_output->name : "";
		if (strcmp(name, output) == 0)
			return true;
	}
	return false;
}

static bool bar_spawn_slot(struct polaris_server *s, struct polaris_bar *slot);
static bool bar_spawn_slot_impl(struct polaris_server *s, struct polaris_bar *slot) {
	if (!s || !slot || !s->bar_path || access(s->bar_path, X_OK) != 0) {
		LOG_WARN("bar binary not available at %s", s->bar_path ? s->bar_path : "?");
		return false;
	}
	char *argv[] = { s->bar_path, NULL };
	const char *env = slot->output[0] ? slot->output : NULL;
	/* Extra edges encode output+edge in one env value: "<output>|<edge>" (output may be empty). */
	char combined[96]; const char *env_out = env;
	if (slot->edge[0]) { snprintf(combined, sizeof(combined), "%s|%s", slot->output, slot->edge); env_out = combined; }
	if (server_spawn_argv_env(s, argv, "POLARIS_BAR_OUTPUT", env_out, &slot->pid)) {
		slot->spawn_ms = polaris_now_ms();
		LOG_INFO("started bar for %s (pid %d)", slot->output[0] ? slot->output : "primary",
			(int)slot->pid);
		return true;
	}
	slot->pid = 0;
	slot->spawn_ms = 0;
	return false;
}

static bool bar_spawn_slot(struct polaris_server *s, struct polaris_bar *slot) { return bar_spawn_slot_impl(s, slot); }
struct polaris_bar *server_bar_slot_by_pid(struct polaris_server *s, pid_t pid) {
	if (!s || pid <= 0)
		return NULL;
	for (int i = 0; i < s->nbars; i++) {
		if (s->bars[i].pid == pid)
			return &s->bars[i];
	}
	return NULL;
}

struct polaris_bar *server_bar_slot_for_toplevel(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t)
		return NULL;
	for (int i = 0; i < s->nbars; i++) {
		if (s->bars[i].toplevel == t)
			return &s->bars[i];
	}
	return bar_find_slot(s, t->bar_output[0] ? t->bar_output : "", t->bar_edge[0] ? t->bar_edge : "");
}

struct polaris_bar *server_bar_primary_slot(struct polaris_server *s) {
	if (!s)
		return NULL;
	if (!s->config.bar_per_screen)
		return bar_find_output(s, "");
	struct polaris_output *po = server_primary_output(s);
	if (!po || !po->wlr_output || !po->wlr_output->name)
		return NULL;
	return bar_find_output(s, po->wlr_output->name);
}

struct polaris_output *server_bar_output(struct polaris_server *s, struct polaris_toplevel *bar) {
	if (!s || !bar)
		return NULL;
	if (bar->bar_output[0]) {
		struct polaris_output *o;
		wl_list_for_each(o, &s->outputs, link) {
			const char *name = o->wlr_output && o->wlr_output->name ? o->wlr_output->name : "";
			if (strcmp(name, bar->bar_output) == 0)
				return o;
		}
		return server_primary_output(s);
	}
	return server_primary_output(s);
}

void server_bar_sync_mirrors(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_bar *primary = server_bar_primary_slot(s);
	/* Never leave a slot's toplevel dangling after a teardown. */
	s->bar_toplevel = primary ? primary->toplevel : NULL;
	s->bar_pid = primary ? primary->pid : 0;
	s->bar_mapped = primary && primary->toplevel && primary->toplevel->mapped;
	s->bar_hidden = primary ? primary->hidden : false;
}

void server_bar_attach_toplevel(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t)
		return;
	const char *name = t->bar_output[0] ? t->bar_output : "";
	struct polaris_bar *slot = bar_find_slot(s, name, t->bar_edge[0] ? t->bar_edge : "");
	if (!slot) {
		/* A bar without a matching slot (e.g. a stale process from an older
		 * config): adopt it so it still gets sized and tracked. */
		slot = bar_alloc_slot2(s, name, t->bar_edge[0] ? t->bar_edge : "");
	}
	if (slot)
		slot->toplevel = t;
	server_bar_sync_mirrors(s);
}

void server_bar_detach_toplevel(struct polaris_server *s, struct polaris_toplevel *t) {
	if (!s || !t)
		return;
	for (int i = 0; i < s->nbars; i++) {
		if (s->bars[i].toplevel == t) {
			s->bars[i].toplevel = NULL;
			s->bars[i].has_start_anchor = false;
		}
	}
	server_bar_sync_mirrors(s);
}

int server_bar_height_px(struct polaris_server *s) {
	if (!s)
		return 0;
	double sc = s->config.ui_scale;
	if (sc < 0.5)
		sc = 0.5;
	if (sc > 2.0)
		sc = 2.0;
	int base = s->config.bar_height;
	if (base < 16)
		base = 16;
	if (base > 96)
		base = 96;
	int h = (int)lround(base * sc);
	if (h < 12)
		h = 12;
	if (h > 200)
		h = 200;
	return h;
}

bool server_output_has_bar(struct polaris_server *s, struct polaris_output *o) {
	if (!s || !o || !o->wlr_output)
		return false;
	const char *name = o->wlr_output->name ? o->wlr_output->name : "";
	for (int i = 0; i < s->nbars; i++) {
		struct polaris_bar *slot = &s->bars[i];
		bool match = s->config.bar_per_screen ? strcmp(slot->output, name)==0 : (o == server_primary_output(s) && slot->output[0]==0);
		/* extra-edge slots share the primary output name "" when not perscreen */
		if (!match && !s->config.bar_per_screen && o == server_primary_output(s)) match = true;
		if (!match && s->config.bar_per_screen && slot->output[0]==0) match = (o == server_primary_output(s));
		if (match && (slot->pid > 0 || (slot->toplevel && slot->toplevel->mapped))) return true;
	}
	return false;
}
/* Parse bar_extra_edges into edge names (max 3). Returns count. */
static int bar_extra_edge_list(const char *spec, char out[][8], int max) {
	int n = 0; if (!spec) return 0; const char *q = spec;
	while (*q && n < max) { const char *c = strchr(q, ','); size_t len = c ? (size_t)(c-q) : strlen(q); while (len && (*q==' '||*q=='	')) { q++; len--; } while (len && (q[len-1]==' '||q[len-1]=='	')) len--; if (len && len < 8) { memcpy(out[n], q, len); out[n][len]=0; n++; } if (!c) break; q = c+1; }
	return n;
}

/* Make the set of running bar processes match the current outputs and the
 * bar_per_screen setting: one primary bar normally, one per output when on. */
void server_sync_bars(struct polaris_server *s) {
	if (!s)
		return;
	if (s->no_bar) {
		for (int i = 0; i < s->nbars; i++)
			bar_free_slot(s, &s->bars[i]);
		s->nbars = 0;
		server_bar_sync_mirrors(s);
		return;
	}
	bool perscreen = s->config.bar_per_screen;
	char extras[3][8]; int nextra = bar_extra_edge_list(s->config.bar_extra_edges, extras, 3);
	/* Drop slots that no longer match the mode or a present output. */
	for (int i = 0; i < s->nbars; i++) {
		struct polaris_bar *slot = &s->bars[i];
		bool keep;
		bool is_extra = slot->edge[0] != 0;
		bool extra_ok = false;
		for (int e = 0; e < nextra; e++) if (edge_name_ok(slot->edge) && strcmp(slot->edge, extras[e])==0 && strcmp(slot->edge, s->config.bar_position)!=0) extra_ok = true;
		if (is_extra) keep = extra_ok && (perscreen ? (slot->output[0] != 0 && bar_output_exists(s, slot->output)) : slot->output[0] == 0);
		else if (!perscreen)
			keep = slot->output[0] == 0;
		else
			keep = slot->output[0] != 0 && bar_output_exists(s, slot->output);
		if (!keep) {
			bar_free_slot(s, slot);
			/* Shift the remaining slots down. */
			s->bars[i] = s->bars[s->nbars - 1];
			s->nbars--;
			i--;
		}
	}
	/* Bars need a real output: spawning before the first DRM output exists
	 * leaves the bar at a fallback size; the first output calls sync_bars. */
	bool have_output = server_primary_output(s) != NULL;
	if (!perscreen) {
		struct polaris_bar *slot = bar_alloc_slot(s, "");
		if (have_output && slot && slot->pid <= 0 && !slot->toplevel) {
			if (!bar_spawn_slot(s, slot) && s->bar_retry_timer)
				wl_event_source_timer_update(s->bar_retry_timer, s->bar_retry_ms);
		}
	} else {
		struct polaris_output *o;
		wl_list_for_each(o, &s->outputs, link) {
			const char *name = o->wlr_output && o->wlr_output->name ? o->wlr_output->name : "";
			if (!*name)
				continue;
			struct polaris_bar *slot = bar_alloc_slot(s, name);
			if (!slot)
				continue;
			if (slot->pid <= 0 && !slot->toplevel) {
				if (!bar_spawn_slot(s, slot) && s->bar_retry_timer)
					wl_event_source_timer_update(s->bar_retry_timer, s->bar_retry_ms);
			}
		}
	}
	/* Extra panels: one per extra edge on each relevant output (same screens as primary bars). */
	for (int e = 0; e < nextra; e++) {
		if (strcmp(extras[e], s->config.bar_position)==0) continue;
		if (!edge_name_ok(extras[e])) continue;
		if (!perscreen) { struct polaris_bar *slot = bar_alloc_slot2(s, "", extras[e]); if (have_output && slot && slot->pid <= 0 && !slot->toplevel) { if (!bar_spawn_slot(s, slot) && s->bar_retry_timer) wl_event_source_timer_update(s->bar_retry_timer, s->bar_retry_ms); } }
		else { struct polaris_output *o; wl_list_for_each(o, &s->outputs, link) { const char *name = o->wlr_output && o->wlr_output->name ? o->wlr_output->name : ""; if (!*name) continue; struct polaris_bar *slot = bar_alloc_slot2(s, name, extras[e]); if (!slot) continue; if (slot->pid <= 0 && !slot->toplevel) { if (!bar_spawn_slot(s, slot) && s->bar_retry_timer) wl_event_source_timer_update(s->bar_retry_timer, s->bar_retry_ms); } } }
	}
	server_bar_sync_mirrors(s);
}

void server_start_bar(struct polaris_server *s) {
	if (!s || s->no_bar)
		return;
	server_sync_bars(s);
	wm_update_bar(s);
}

void server_stop_bar(struct polaris_server *s) {
	if (!s)
		return;
	for (int i = 0; i < s->nbars; i++)
		bar_free_slot(s, &s->bars[i]);
	s->nbars = 0;
	server_bar_sync_mirrors(s);
}

/* ------------------------------------------------------------------ panels */

void server_close_panel(struct polaris_server *s) {
	if (!s)
		return;
	struct polaris_toplevel *t = s->panel_toplevel;
	if (!t) {
		if (strcmp(s->panel_mode, "clipboard") == 0) {
			if (s->clip_pid > 0) {
				/* Clipboard panel spawned but not mapped yet: stop it. */
				kill(s->clip_pid, SIGTERM);
				s->clip_pid = 0;
			}
		} else if (s->panel_pid > 0) {
			/* Panel process spawned but not mapped yet: stop it. */
			kill(s->panel_pid, SIGTERM);
			s->panel_pid = 0;
		}
		s->panel_prev_focus = NULL;
		if (s->panel_open) {
			s->panel_open = false;
			server_notify_changed(s);
		}
		return;
	}
	bool was_focus = (s->focused == t);
	s->panel_toplevel = NULL;
	s->panel_open = false;
	struct polaris_toplevel *prev = s->panel_prev_focus;
	s->panel_prev_focus = NULL;
	if (was_focus) {
		s->focused = NULL;
		wm_focus_panel_return(s, prev);
	}
	wm_toplevel_close(t);
	server_notify_changed(s);
}

void server_toggle_panel(struct polaris_server *s, const char *mode) {
	if (!s || !mode)
		return;
	if (strcmp(mode, "quicksettings") != 0 && strcmp(mode, "calendar") != 0 &&
			strcmp(mode, "notifications") != 0)
		return;
	/* Same panel again toggles it closed; a different one replaces it. */
	if (s->panel_open && strcmp(s->panel_mode, mode) == 0) {
		server_close_panel(s);
		return;
	}
	if (s->panel_open || s->panel_toplevel)
		server_close_panel(s);
	if (s->panel_pid > 0 && kill(s->panel_pid, 0) != 0)
		s->panel_pid = 0;
	if (!s->panel_path || access(s->panel_path, X_OK) != 0) {
		LOG_WARN("panel binary not available at %s", s->panel_path ? s->panel_path : "?");
		return;
	}
	snprintf(s->panel_mode, sizeof(s->panel_mode), "%s", mode);
	s->panel_open = true;
	s->panel_toplevel = NULL;
	char *argv[] = { s->panel_path, (char *)"--mode", (char *)mode, NULL };
	if (!server_spawn_argv(s, argv, &s->panel_pid)) {
		s->panel_open = false;
		server_notify_changed(s);
		return;
	}
	server_notify_changed(s);
}
