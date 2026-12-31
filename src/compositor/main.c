#include "server.h"
#include <scenefx/render/fx_renderer/fx_renderer.h>
#include "util.h"
#include "log.h"
#include "state.h"
#include "stall.h"
#include "media.h"
#include "tray.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wlr/util/log.h>
#include <wlr/backend/wayland.h>
#include <wlr/backend/headless.h>
#include <wlr/backend/multi.h>

/* One Polaris per runtime directory. The lock is advisory and process-lifetime
 * (released by the kernel on exit/crash), so a second accidental launch cannot
 * clobber our socket, state cache or child clients, and we never touch another
 * compositor's Wayland socket. */
static int acquire_instance_lock(void) {
	char *rtdir = polaris_runtime_dir();
	if (!rtdir)
		return -1;
	if (!polaris_ensure_private_dir(rtdir)) {
		LOG_ERR("cannot create private runtime directory %s", rtdir);
		free(rtdir);
		return -1;
	}
	char *path = path_join(rtdir, "instance.lock");
	free(rtdir);
	int fd = open(path, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
	if (fd < 0) {
		LOG_ERR("cannot open instance lock %s: %s", path, strerror(errno));
		free(path);
		return -1;
	}
	if (flock(fd, LOCK_EX | LOCK_NB) < 0) {
		if (errno == EWOULDBLOCK || errno == EAGAIN)
			LOG_ERR("Polaris is already running for this runtime directory; refusing to start");
		else
			LOG_ERR("cannot lock %s: %s", path, strerror(errno));
		close(fd);
		free(path);
		return -1;
	}
	(void)ftruncate(fd, 0);
	char buf[32];
	int n = snprintf(buf, sizeof(buf), "%d\n", (int)getpid());
	if (n > 0)
		(void)!write(fd, buf, (size_t)n);
	free(path);
	return fd;
}

struct headless_find {
	struct wlr_backend *headless;
};

static void headless_find_cb(struct wlr_backend *b, void *data) {
	struct headless_find *f = data;
	if (!f->headless && wlr_backend_is_headless(b))
		f->headless = b;
}

static int delayed_output_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || s->terminating)
		return 0;
	struct headless_find f = {0};
	wlr_multi_for_each_backend(s->backend, headless_find_cb, &f);
	if (!f.headless) {
		LOG_ERR("test: no headless backend found");
		return 0;
	}
	LOG_INFO("test: adding delayed headless output (test only)");
	if (!wlr_headless_add_output(f.headless, 1280, 720))
		LOG_ERR("test: wlr_headless_add_output failed");
	return 0;
}

static int bar_retry_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->running || s->terminating)
		return 0;
	LOG_INFO("shell crash-limit window elapsed; retrying");
	time_t now = time(NULL);
	for (int i = 0; i < s->nbars; i++) {
		s->bars[i].restarts = 0;
		s->bars[i].restart_window = now;
	}
	s->desktop_restarts = 0;
	s->desktop_restart_window = now;
	if (!s->no_bar)
		server_sync_bars(s);
	if (!s->no_desktop && server_primary_output(s) && s->desktop_pid <= 0 && !s->desktop_toplevel)
		server_start_desktop(s);
	return 0;
}

static int startup_theme_check_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->running || s->terminating)
		return 0;
	const char *now = ptheme_system_base();
	if (now && strcmp(now, s->applied_system_base) != 0) {
		LOG_INFO("system appearance is now %s; reloading theme", now);
		snprintf(s->applied_system_base, sizeof(s->applied_system_base), "%s", now);
		server_reload(s);
	}
	return 0;
}

static int startup_deferred_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->running || s->terminating)
		return 0;
	uint64_t stall_t0 = STALL_BEGIN();
	/* Wallpaper and glass come first, then D-Bus-backed services. */
	server_look_reload(s);
	/* Fetch the portal colour-scheme in a helper child so a slow or missing
	 * session bus can never stall input or rendering. The helper writes the
	 * same hint file system_theme_init() always used; startup_theme_check_cb
	 * reloads the theme if it changed. */
	pid_t pid = fork();
	if (pid == 0) {
		server_close_extra_fds();
		signal(SIGPIPE, SIG_DFL);
		signal(SIGCHLD, SIG_DFL);
		signal(SIGTERM, SIG_DFL);
		signal(SIGINT, SIG_DFL);
		sigset_t empty;
		sigemptyset(&empty);
		sigprocmask(SIG_SETMASK, &empty, NULL);
		system_theme_init();
		_exit(0);
	}
	notif_dbus_init(s);
	media_dbus_init(s);
	tray_dbus_init(s);
	if (s->theme_timer)
		wl_event_source_timer_update(s->theme_timer, 450);
	STALL_END(stall_t0, "startup deferred work");
	return 0;
}

static bool startup_shell_ready(struct polaris_server *s) {
	bool bar_ok = s->no_bar || s->bar_mapped;
	bool desk_ok = s->no_desktop ||
		(s->desktop_toplevel && s->desktop_toplevel->mapped);
	return bar_ok && desk_ok;
}

/* Wait (briefly) for the bar and desktop to map before starting the heavy
 * deferred work, autostart and session restore. Starting apps and D-Bus in the
 * same few hundred milliseconds as the shell is what used to starve the bar or
 * desktop out of a login. A hard deadline keeps startup from waiting forever
 * on a broken shell client, and hung shell clients are killed at the deadline
 * so the SIGCHLD restart policy can replace them. */
static int startup_shell_cb(void *data) {
	struct polaris_server *s = data;
	if (!s || !s->running || s->terminating)
		return 0;
	int64_t elapsed = s->startup_ms > 0 ? polaris_now_ms() - s->startup_ms : 0;
	bool ready = startup_shell_ready(s);
	if (!ready && elapsed < 2500) {
		for (int i = 0; i < s->nbars; i++) {
			struct polaris_bar *slot = &s->bars[i];
			if (slot->pid <= 0 || (slot->toplevel && slot->toplevel->mapped))
				continue;
			int64_t age = slot->spawn_ms > 0 ? polaris_now_ms() - slot->spawn_ms : elapsed;
			if (age >= 1200) {
				LOG_ERR("bar %s%s%s (pid %d) did not map within %lld ms; restarting it",
					slot->output[0] ? slot->output : "primary",
					slot->edge[0] ? "|" : "", slot->edge, (int)slot->pid,
					(long long)age);
				kill(slot->pid, SIGKILL);
			}
		}
		if (!s->no_desktop && s->desktop_pid > 0 &&
				!(s->desktop_toplevel && s->desktop_toplevel->mapped) && elapsed >= 1200) {
			LOG_ERR("desktop (pid %d) did not map within %lld ms; restarting it",
				(int)s->desktop_pid, (long long)elapsed);
			kill(s->desktop_pid, SIGKILL);
		}
		if (s->shell_ready_timer)
			wl_event_source_timer_update(s->shell_ready_timer, 60);
		return 0;
	}
	if (!ready)
		LOG_WARN("shell not fully mapped after %lld ms (bar=%d desktop=%d); continuing startup anyway",
			(long long)elapsed, s->bar_mapped,
			s->desktop_toplevel && s->desktop_toplevel->mapped);
	else
		LOG_INFO("shell ready in %lld ms; starting deferred work", (long long)elapsed);
	if (s->shell_ready_timer) {
		wl_event_source_remove(s->shell_ready_timer);
		s->shell_ready_timer = NULL;
	}
	if (s->startup_apps_started)
		return 0;
	s->startup_apps_started = true;
	startup_deferred_cb(s);
	server_startup_apps(s);
	extras_session_restore(s);
	return 0;
}

static int sigchld_handler(int signal, void *data) {
	(void)signal;
	struct polaris_server *s = data;
	for (;;) {
		int status = 0;
		pid_t pid = waitpid(-1, &status, WNOHANG);
		if (pid <= 0)
			break;
		struct polaris_bar *bslot = server_bar_slot_by_pid(s, pid);
		if (pid == s->lock.spawn_pid) {
			lock_on_locker_exit(s, pid, status);
			continue;
		}
		if (bslot) {
			char oname[80];
			snprintf(oname, sizeof(oname), "%s%s%s", bslot->output[0] ? bslot->output : "primary", bslot->edge[0] ? "|" : "", bslot->edge);
			LOG_WARN("bar process %d (%s) exited (status %d)", (int)pid, oname, status);
			bslot->pid = 0;
			bslot->spawn_ms = 0;
			/* Restart policy: at most 5 times per minute per bar. */
			time_t now = time(NULL);
			if (now - bslot->restart_window > 60) {
				bslot->restart_window = now;
				bslot->restarts = 0;
			}
			bool wanted = !s->no_bar && s->running;
			/* Extra-edge slots are wanted only while their edge is in bar_extra_edges. */
			if (wanted && bslot->edge[0]) {
				wanted = false;
				const char *eq = s->config.bar_extra_edges;
				while (eq && *eq) { const char *ec = strchr(eq, ','); size_t elen = ec ? (size_t)(ec-eq) : strlen(eq); while (elen && (*eq==' '||*eq=='\t')) { eq++; elen--; } while (elen && (eq[elen-1]==' '||eq[elen-1]=='\t')) elen--; if (elen==strlen(bslot->edge) && strncmp(eq, bslot->edge, elen)==0 && strcmp(bslot->edge, s->config.bar_position)!=0) wanted = true; if (!ec) break; eq = ec+1; }
				if (wanted && s->config.bar_per_screen && bslot->output[0]) { bool ef=false; struct polaris_output *eo; wl_list_for_each(eo, &s->outputs, link) { const char *en = eo->wlr_output && eo->wlr_output->name ? eo->wlr_output->name : ""; if (strcmp(en, bslot->output)==0) ef=true; } wanted = ef; }
				else if (wanted && s->config.bar_per_screen && !bslot->output[0]) wanted = false;
				else if (wanted && !s->config.bar_per_screen && bslot->output[0]) wanted = false;
			}
			if (wanted && bslot->output[0] && !bslot->edge[0]) {
				wanted = s->config.bar_per_screen;
				if (wanted) {
					bool found = false;
					struct polaris_output *o;
					wl_list_for_each(o, &s->outputs, link) {
						const char *on = o->wlr_output && o->wlr_output->name ? o->wlr_output->name : "";
						if (strcmp(on, bslot->output) == 0) {
							found = true;
							break;
						}
					}
					wanted = found;
				}
			} else if (wanted && !bslot->edge[0]) {
				wanted = !s->config.bar_per_screen;
			}
			if (wanted && !server_primary_output(s))
				wanted = false; /* no output yet: the first output syncs and starts it */
			if (wanted && bslot->restarts < 5) {
				bslot->restarts++;
				LOG_INFO("restarting bar %s (%d/5 this minute)", oname, bslot->restarts);
				char *argv[] = { s->bar_path, NULL };
				char combined[96]; const char *env = NULL;
				if (bslot->edge[0]) { snprintf(combined, sizeof(combined), "%s|%s", bslot->output, bslot->edge); env = combined; }
				else if (bslot->output[0]) env = bslot->output;
				if (server_spawn_argv_env(s, argv, "POLARIS_BAR_OUTPUT", env, &bslot->pid)) {
					bslot->spawn_ms = polaris_now_ms();
				} else {
					LOG_ERR("could not respawn bar %s; retrying in %d ms", oname, s->bar_retry_ms);
					bslot->pid = 0;
					bslot->spawn_ms = 0;
					if (s->bar_retry_timer)
						wl_event_source_timer_update(s->bar_retry_timer, s->bar_retry_ms);
				}
			} else if (wanted) {
				LOG_ERR("bar %s crashed too often; retrying in %d ms", oname, s->bar_retry_ms);
				if (s->bar_retry_timer)
					wl_event_source_timer_update(s->bar_retry_timer, s->bar_retry_ms);
			} else if (s->running && !s->terminating) {
				server_sync_bars(s);
			}
			wm_update_bar(s);
			server_notify_changed(s);
		} else if (pid == s->launcher_pid) {
			LOG_WARN("launcher process %d exited (status %d)", (int)pid, status);
			s->launcher_pid = 0;
			s->launcher_spawn_ms = 0;
		} else if (pid == s->panel_pid) {
			s->panel_pid = 0;
			if (!s->panel_toplevel) {
				s->panel_open = false;
				server_notify_changed(s);
			}
		} else if (pid == s->clip_pid) {
			s->clip_pid = 0;
			if (!s->panel_toplevel && s->panel_open &&
					strcmp(s->panel_mode, "clipboard") == 0) {
				s->panel_open = false;
				server_notify_changed(s);
			}
		} else if (pid == s->settings_pid) {
			s->settings_pid = 0;
		} else if (pid == s->wallpaper_picker_pid) {
			s->wallpaper_picker_pid = 0;
		} else if (pid == s->desktop_pid) {
			LOG_WARN("desktop process %d exited (status %d)", (int)pid, status);
			s->desktop_pid = 0;
			s->desktop_toplevel = NULL;
			time_t now = time(NULL);
			if (now - s->desktop_restart_window > 60) {
				s->desktop_restart_window = now;
				s->desktop_restarts = 0;
			}
			if (!s->no_desktop && s->running && !s->terminating && server_primary_output(s)) {
				if (s->desktop_restarts < 5) {
					s->desktop_restarts++;
					LOG_INFO("restarting desktop (%d/5 this minute)", s->desktop_restarts);
					server_start_desktop(s);
				} else {
					LOG_ERR("desktop crashed too often; retrying in %d ms", s->bar_retry_ms);
					if (s->bar_retry_timer)
						wl_event_source_timer_update(s->bar_retry_timer, s->bar_retry_ms);
				}
			}
		}
	}
	return 0;
}

static int sigterm_handler(int signal, void *data) {
	(void)signal;
	struct polaris_server *s = data;
	server_terminate(s);
	return 0;
}

static void usage(void) {
	printf("Usage: polaris [options]\n"
		"  --headless      run with the headless backend (for tests)\n"
		"  --nested        run as a Wayland client inside another compositor (Alt modifier)\n"
		"  --no-bar        do not start polaris-bar\n"
		"  --no-desktop    do not start desktop icons (polaris-desktop)\n"
		"  --status        print cached state from ~/.cache/polaris/state.json and exit\n"
		"  --json          with --status, print the cached state as JSON\n"
		"  --version       print version\n"
		"  --help          show this help\n");
}

int main(int argc, char **argv) {
	struct polaris_server *s = xcalloc(1, sizeof(*s));
	plog_set_prog("polaris");
	plog_set_level_from_env();
	plog_open_file("polaris");
	stall_watchdog_init();

	bool headless = false;
	bool nested = false;
	int delayed_output_ms = 0;
	bool want_status = false;
	bool want_json = false;
	bool test_stall_done = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--status") == 0) {
			want_status = true;
		} else if (strcmp(argv[i], "--json") == 0) {
			want_json = true;
		} else if (strcmp(argv[i], "--help") == 0) {
			usage();
			free(s);
			return 0;
		} else if (strcmp(argv[i], "--version") == 0) {
			printf("polaris %s\n", POLARIS_VERSION);
			free(s);
			return 0;
		} else if (strcmp(argv[i], "--headless") == 0) {
			headless = true;
		} else if (strcmp(argv[i], "--nested") == 0) {
			nested = true;
		} else if (strcmp(argv[i], "--no-bar") == 0) {
			s->no_bar = true;
		} else if (strcmp(argv[i], "--no-desktop") == 0) {
			s->no_desktop = true;
		} else {
			fprintf(stderr, "polaris: unknown option '%s'\n", argv[i]);
			usage();
			free(s);
			return 2;
		}
	}
	if (want_status || want_json) {
		char *st = polaris_state_read(NULL);
		if (!st) {
			fprintf(stderr, "polaris: no cached state (is Polaris running?)\n");
			free(s);
			return 1;
		}
		int rc = 0;
		if (want_json) {
			printf("%s\n", st);
		} else {
			char *text = polaris_state_json_to_text(st);
			if (text) {
				fputs(text, stdout);
				free(text);
			} else {
				fprintf(stderr, "polaris: cached state is invalid\n");
				rc = 1;
			}
		}
		free(st);
		free(s);
		return rc;
	}
	if (getenv("POLARIS_NO_BAR"))
		s->no_bar = true;
	if (headless) {
		setenv("WLR_BACKENDS", "headless", 1);
		const char *delay = getenv("POLARIS_TEST_DELAYED_OUTPUT_MS");
		if (delay) {
			int v = atoi(delay);
			if (v >= 50 && v <= 10000)
				delayed_output_ms = v;
			/* Test hook: start with no outputs so shell clients race the
			 * first output the same way they do on a real DRM login. */
			setenv("WLR_HEADLESS_OUTPUTS", "0", 1);
		} else if (!getenv("WLR_HEADLESS_OUTPUTS"))
			setenv("WLR_HEADLESS_OUTPUTS", "1", 1);
		if (!getenv("WLR_RENDERER"))
			setenv("WLR_RENDERER", "pixman", 1);
	}
	if (getenv("POLARIS_NESTED"))
		nested = true;
	s->nested = nested;
	s->headless = headless;
	s->bar_retry_ms = 60000;
	if (headless) {
		const char *retry = getenv("POLARIS_TEST_BAR_RETRY_MS");
		if (retry) {
			int v = atoi(retry);
			if (v >= 100 && v <= 60000)
				s->bar_retry_ms = v;
		}
	}

	/* Determine our own executable directory for sibling helpers. */
	char exe[4096];
	ssize_t n = readlink("/proc/self/exe", exe, sizeof(exe) - 1);
	if (n > 0) {
		exe[n] = 0;
		s->exe_dir = path_dirname(exe);
	} else {
		s->exe_dir = xstrdup(".");
	}
	s->bar_path = path_join(s->exe_dir, "polaris-bar");
	s->launcher_path = path_join(s->exe_dir, "polaris-launcher");
	s->settings_path = path_join(s->exe_dir, "polaris-settings");
	s->panel_path = path_join(s->exe_dir, "polaris-panel");
	s->clip_path = path_join(s->exe_dir, "polaris-clip");
	s->desktop_path = path_join(s->exe_dir, "polaris-desktop");
	s->wallpaper_picker_path = path_join(s->exe_dir, "polaris-wallpaper");

	char *parent_display = NULL;
	if (s->nested) {
		const char *wd = getenv("WAYLAND_DISPLAY");
		const char *rt = getenv("XDG_RUNTIME_DIR");
		if (wd && wd[0] == '/') {
			parent_display = xstrdup(wd);
		} else {
			if (!wd || !*wd)
				wd = "wayland-0";
			parent_display = rt ? xasprintf("%s/%s", rt, wd) : xstrdup(wd);
		}
		char *myrt = xasprintf("/tmp/polaris-nested-%u", (unsigned)getuid());
		if (!polaris_ensure_private_dir(myrt)) {
			LOG_ERR("cannot create private %s", myrt);
			free(myrt);
			return 1;
		}
		setenv("XDG_RUNTIME_DIR", myrt, 1);
		setenv("WAYLAND_DISPLAY", parent_display, 1);
		free(myrt);
	}

	int instance_fd = acquire_instance_lock();
	if (instance_fd < 0)
		return 1;

	s->display = wl_display_create();
	if (!s->display) {
		LOG_ERR("cannot create Wayland display");
		close(instance_fd);
		return 1;
	}
	s->loop = wl_display_get_event_loop(s->display);
	struct wlr_session *session = NULL;
	s->backend = wlr_backend_autocreate(s->loop, &session);
	if (!s->backend) {
		LOG_ERR("failed to create backend");
		return 1;
	}
	/* Detect nested Wayland backend automatically. */
	const char *btype = getenv("WLR_BACKENDS");
	if (!s->nested && btype && strstr(btype, "wayland"))
		s->nested = true;
	if (!s->nested && wlr_backend_is_wl(s->backend))
		s->nested = true;

	s->renderer = fx_renderer_create(s->backend);
	if (!s->renderer) {
		LOG_ERR("failed to create renderer");
		return 1;
	}
	/* Tell helper clients that the compositor supplies real GPU backdrop blur,
	 * so they only draw translucent glass tints instead of CPU-blurred images. */
	setenv("POLARIS_GPU_GLASS", "1", 1);
	if (!wlr_renderer_init_wl_display(s->renderer, s->display)) {
		LOG_ERR("failed to initialize renderer on display");
		return 1;
	}
	s->allocator = wlr_allocator_autocreate(s->backend, s->renderer);
	if (!s->allocator) {
		LOG_ERR("failed to create allocator");
		return 1;
	}

	server_init_config(s);
	snprintf(s->applied_system_base, sizeof(s->applied_system_base), "%s",
		ptheme_system_base());

	/* Scene layers bottom to top. */
	s->scene = wlr_scene_create();
	if (!s->scene) {
		LOG_ERR("failed to create scene");
		return 1;
	}
	if (!fx_init_scene(s->scene)) {
		LOG_ERR("scene effects unavailable (SceneFX symbol binding mismatch)");
		return 1;
	}
	struct wlr_scene_tree *root = &s->scene->tree;
	s->layer_bg = wlr_scene_tree_create(root);
	s->layer_bottom = wlr_scene_tree_create(root);
	s->layer_desktop = wlr_scene_tree_create(root);
	s->layer_windows = wlr_scene_tree_create(root);
	s->layer_top = wlr_scene_tree_create(root);
	s->layer_fullscreen = wlr_scene_tree_create(root);
	s->layer_overlay = wlr_scene_tree_create(root);
	s->layer_osd = wlr_scene_tree_create(root);

	s->output_layout = wlr_output_layout_create(s->display);
	s->scene_output_layout = wlr_scene_attach_output_layout(s->scene, s->output_layout);

	wl_list_init(&s->outputs);
	wl_list_init(&s->toplevels);
	wl_list_init(&s->keyboards);
	wl_list_init(&s->pointers);
	wl_list_init(&s->ipc_clients);
	wl_list_init(&s->shot_jobs);
	for (int i = 0; i < POLARIS_WORKSPACES; i++) {
		wl_list_init(&s->workspaces[i].windows);
		wl_list_init(&s->workspaces[i].tiles);
		s->workspaces[i].tiling = s->config.tiling;
	}
	s->current_workspace = 0;
	s->next_id = 1;
	s->running = true;
	s->use_alt = s->nested || strcmp(s->config.modifier, "alt") == 0;

	s->new_output.notify = server_handle_new_output;
	wl_signal_add(&s->backend->events.new_output, &s->new_output);

	if (!(s->compositor = wlr_compositor_create(s->display, 6, s->renderer)))
		LOG_WARN("wlr_compositor_create failed");
	if (!wlr_subcompositor_create(s->display))
		LOG_WARN("wlr_subcompositor_create failed");
	server_xdg_init(s);
	server_input_init(s);
	extras_init(s);
	server_xwayland_init(s);

	s->decoration_mgr = wlr_xdg_decoration_manager_v1_create(s->display);
	if (s->decoration_mgr) {
		s->new_decoration.notify = server_decoration_handle;
		wl_signal_add(&s->decoration_mgr->events.new_toplevel_decoration, &s->new_decoration);
	}
	s->data_device_mgr = wlr_data_device_manager_create(s->display);
	s->primary_selection_mgr = wlr_primary_selection_v1_device_manager_create(s->display);

	/* Seed background rect; real size is updated once outputs exist. */
	double bgd[4];
	ptheme_rgba(s->theme.bg, &bgd[0], &bgd[1], &bgd[2], &bgd[3]);
	float bg[4] = { (float)bgd[0], (float)bgd[1], (float)bgd[2], (float)bgd[3] };
	struct wlr_box lb = {0};
	wlr_output_layout_get_box(s->output_layout, NULL, &lb);
	int bw = lb.width > 0 ? lb.width : 1280;
	int bh = lb.height > 0 ? lb.height : 800;
	s->bg_rect = wlr_scene_rect_create(s->layer_bg, bw, bh, bg);
	if (s->bg_rect)
		wlr_scene_node_set_position(&s->bg_rect->node, lb.x, lb.y);

	/* Optional night light overlay: above the normal layers, off by default. */
	nightlight_init(s);

	/* Session lock layer: topmost, only shown while locked. */
	s->layer_lock = wlr_scene_tree_create(root);
	lock_init(s);

	/* Ensure our runtime directory is private before exposing IPC/socket. */
	char *rtdir = polaris_runtime_dir();
	if (rtdir && !polaris_ensure_private_dir(rtdir)) {
		LOG_ERR("runtime directory %s is not private; refusing to expose IPC", rtdir);
		free(rtdir);
		return 1;
	}
	free(rtdir);
	server_look_init(s);
	server_frame_init(s);

	const char *sock = wl_display_add_socket_auto(s->display);
	if (!sock) {
		LOG_ERR("failed to add Wayland socket");
		return 1;
	}
	s->socket_name = xstrdup(sock);
	/* Children (and own clients) connect to us through WAYLAND_DISPLAY. */
	setenv("WAYLAND_DISPLAY", s->socket_name, 1);
	free(parent_display);
	parent_display = NULL;

	if (!ipc_server_start(s)) {
		LOG_ERR("failed to start IPC server");
		return 1;
	}
	services_init(s);
	screenshot_fx_init(s);
	pin_drag_init(s);
	osd_init(s);
	mesh_init(s);

	/* Signals via the event loop. */
	server_notify_init(s);
	s->bar_retry_timer = wl_event_loop_add_timer(s->loop, bar_retry_cb, s);
	wl_event_loop_add_signal(s->loop, SIGCHLD, sigchld_handler, s);
	wl_event_loop_add_signal(s->loop, SIGTERM, sigterm_handler, s);
	wl_event_loop_add_signal(s->loop, SIGINT, sigterm_handler, s);
	signal(SIGPIPE, SIG_IGN);

	if (!wlr_backend_start(s->backend)) {
		LOG_ERR("failed to start backend");
		return 1;
	}
	LOG_INFO("Polaris %s running on %s (modifier %s, socket %s)", POLARIS_VERSION,
		s->nested ? "nested Wayland" : (headless ? "headless" : "backend"),
		s->use_alt ? "Alt" : "Super", s->socket_name);
	server_publish_appearance(s);
	server_publish_session_env(s);
	server_notify_changed(s);

	/* Shell first. Bar and desktop need a real output; when the DRM output is
	 * not ready yet the first output starts them from server_handle_new_output. */
	s->startup_ms = polaris_now_ms();
	if (!s->no_bar)
		server_start_bar(s);
	if (!s->no_desktop)
		server_start_desktop(s);
	/* Heavy startup work (wallpaper reload, D-Bus services, portal query),
	 * autostart and session restore wait until the shell has mapped, or until
	 * the short deadline in startup_shell_cb expires. */
	s->shell_ready_timer = wl_event_loop_add_timer(s->loop, startup_shell_cb, s);
	s->theme_timer = wl_event_loop_add_timer(s->loop, startup_theme_check_cb, s);
	if (s->shell_ready_timer)
		wl_event_source_timer_update(s->shell_ready_timer, 60);
	if (delayed_output_ms > 0) {
		struct wl_event_source *dt = wl_event_loop_add_timer(s->loop, delayed_output_cb, s);
		if (dt) {
			wl_event_source_timer_update(dt, delayed_output_ms);
			LOG_INFO("test: delayed headless output in %d ms (test only)", delayed_output_ms);
		}
	}

	/* Same dispatch loop as wl_display_run(), with timing around each batch
	 * so any event that blocks input for >16ms is named in the log. */
	while (s->running) {
		wl_display_flush_clients(s->display);
		wl_event_loop_dispatch_idle(s->loop);
		struct pollfd loop_pfd = {
			.fd = wl_event_loop_get_fd(s->loop),
			.events = POLLIN,
		};
		int poll_rc = poll(&loop_pfd, 1, -1);
		if (poll_rc < 0) {
			if (errno == EINTR)
				continue;
			break;
		}
		uint64_t dispatch_t0 = STALL_BEGIN();
		stall_watchdog_arm("loop dispatch", dispatch_t0);
		/* Test-only hook: simulate one long callback so the in-progress
		 * watchdog can be exercised deterministically. */
		if (!test_stall_done && getenv("POLARIS_TEST_STALL_LOOP")) {
			test_stall_done = true;
			struct timespec ts = { .tv_sec = 1, .tv_nsec = 300000000L };
			nanosleep(&ts, NULL);
		}
		int dispatch_rc = wl_event_loop_dispatch(s->loop, 0);
		stall_watchdog_disarm();
		STALL_END(dispatch_t0, "loop dispatch");
		if (dispatch_rc < 0)
			break;
	}
	LOG_INFO("Polaris exiting");
	extras_fini(s);
	server_stop_bar(s);
	server_stop_desktop(s);
	wm_focus_rise_fini(s);
	wm_bar_vis_fini(s);
	server_frame_fini(s);
	server_look_fini(s);
	wm_menu_fini(s);
	screenshot_area_fini(s);
	screenshot_fx_fini(s);
	pin_drag_fini(s);
	confirm_fini(s);
	osd_fini(s);
	mesh_fini(s);
	if (s->startup_timer) {
		wl_event_source_remove(s->startup_timer);
		s->startup_timer = NULL;
	}
	if (s->shell_ready_timer) {
		wl_event_source_remove(s->shell_ready_timer);
		s->shell_ready_timer = NULL;
	}
	if (s->theme_timer) {
		wl_event_source_remove(s->theme_timer);
		s->theme_timer = NULL;
	}
	if (s->notify_timer) {
		wl_event_source_remove(s->notify_timer);
		s->notify_timer = NULL;
	}
	if (s->bar_retry_timer) {
		wl_event_source_remove(s->bar_retry_timer);
		s->bar_retry_timer = NULL;
	}
	server_xwayland_fini(s);
	media_dbus_fini(s);
	tray_dbus_fini(s);
	services_fini(s);
	ipc_server_stop(s);
	shot_jobs_fini(s);
	lock_fini(s);
	if (s->config_watch) {
		wl_event_source_remove(s->config_watch);
		s->config_watch = NULL;
	}
	if (s->inotify_fd >= 0)
		close(s->inotify_fd);
	wl_list_remove(&s->new_input.link);
	wl_list_remove(&s->new_output.link);
	/* Stop keyboard callbacks before wl_display_destroy_clients/backend teardown
	 * can inject release events into a half-destroyed seat. */
	server_input_detach_keyboards(s);
	if (s->seat) {
		wl_list_remove(&s->seat_request_set_cursor.link);
		wl_list_remove(&s->seat_request_set_selection.link);
		wl_list_remove(&s->seat_set_selection.link);
		wl_list_remove(&s->seat_request_set_primary_selection.link);
	}
	while (!wl_list_empty(&s->pointers)) {
		struct polaris_pointer *pp = wl_container_of(s->pointers.next, pp, link);
		wl_list_remove(&pp->destroy.link);
		if (pp->swipe_attached) {
			wl_list_remove(&pp->swipe_begin.link);
			wl_list_remove(&pp->swipe_update.link);
			wl_list_remove(&pp->swipe_end.link);
		}
		wl_list_remove(&pp->link);
		free(pp);
	}
	if (s->virtual_keyboard_mgr)
		wl_list_remove(&s->new_virtual_keyboard.link);
	if (s->virtual_pointer_mgr)
		wl_list_remove(&s->new_virtual_pointer.link);
	if (s->display) {
		/* Detach our cursor-surface listener before clients/surfaces are torn
		 * down; wlroots requires surface destroy listener lists to be empty. */
		if (s->cursor_surface_listener_set) {
			wl_list_remove(&s->cursor_surface_destroy.link);
			s->cursor_surface_listener_set = false;
		}
		s->client_cursor_active = false;
		wl_list_remove(&s->new_xdg_toplevel.link);
		wl_list_remove(&s->new_layer_surface.link);
		if (s->decoration_mgr)
			wl_list_remove(&s->new_decoration.link);
		/* Detach all cursor listeners before clients/backend devices are torn
		 * down. wlr_pointer_finish() injects release events for still-held
		 * buttons; after clients/seat resources are gone those events would
		 * dispatch into a dangling seat pointer grab and crash. */
		if (s->cursor) {
			wl_list_remove(&s->cursor_motion.link);
			wl_list_remove(&s->cursor_motion_absolute.link);
			wl_list_remove(&s->cursor_button.link);
			wl_list_remove(&s->cursor_axis.link);
			wl_list_remove(&s->cursor_frame.link);
			wlr_cursor_destroy(s->cursor);
			s->cursor = NULL;
		}
		if (s->cursor_mgr) {
			wlr_xcursor_manager_destroy(s->cursor_mgr);
			s->cursor_mgr = NULL;
		}
		wl_display_destroy_clients(s->display);
		wl_display_destroy(s->display);
	}
	close(instance_fd);
	stall_watchdog_fini();
	return 0;
}
