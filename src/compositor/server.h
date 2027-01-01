#ifndef POLARIS_SERVER_H
#define POLARIS_SERVER_H

#include <stdbool.h>
#include <stdint.h>
#include <sys/types.h>
#include <time.h>

#include <wayland-server-core.h>
#include <wlr/backend.h>
#include <wlr/render/wlr_renderer.h>
#include <wlr/render/allocator.h>
#include <wlr/types/wlr_compositor.h>
#include <wlr/types/wlr_subcompositor.h>
#include <scenefx/types/wlr_scene.h>
#include <wlr/types/wlr_output_layout.h>
#include <wlr/types/wlr_xdg_shell.h>
#include <wlr/types/wlr_layer_shell_v1.h>
#include <wlr/types/wlr_xdg_decoration_v1.h>
#include <wlr/types/wlr_seat.h>
#include <wlr/types/wlr_cursor.h>
#include <wlr/types/wlr_xcursor_manager.h>
#include <wlr/types/wlr_keyboard.h>
#include <wlr/types/wlr_pointer.h>
#include <wlr/types/wlr_data_device.h>
#include <wlr/types/wlr_primary_selection_v1.h>
#include <wlr/types/wlr_primary_selection.h>
#include <wlr/types/wlr_xdg_output_v1.h>
#include <wlr/types/wlr_screencopy_v1.h>
#include <wlr/types/wlr_foreign_toplevel_management_v1.h>
#include <wlr/types/wlr_virtual_keyboard_v1.h>
#include <wlr/types/wlr_virtual_pointer_v1.h>
#include <wlr/types/wlr_session_lock_v1.h>
#include <wlr/util/box.h>
#include <wlr/util/edges.h>

#include "config.h"
#include "theme.h"
#include "state.h"
#include "ipc.h"
#include "glass.h"
#include "shellstyle.h"
#include "mesh.h"
#include "fx.h"
#include "extras.h"

#define POLARIS_WORKSPACES 9
#define POLARIS_TITLE_BASE_H 24
#define POLARIS_BORDER_GRAB 8
#define POLARIS_NOTIF_MAX 8
#define POLARIS_CLIP_MAX 8

struct strbuf;
struct sd_bus;

struct polaris_notification {
	uint64_t id;
	char app[64];
	char title[128];
	char body[256];
	long long timestamp;
	int urgency;
	bool popup;
	int64_t popup_deadline_ms;
	/* Optional ARGB32 preview (owned); NULL for plain notifications. */
	unsigned char *thumb;
	int thumb_w, thumb_h;
};

enum cursor_mode {
	CUR_NORMAL,
	CUR_MOVE,
	CUR_RESIZE,
};

enum snap_zone {
	SNAP_NONE = 0,
	SNAP_LEFT,
	SNAP_RIGHT,
	SNAP_TOP,
	SNAP_BOTTOM,
	SNAP_TOPLEFT,
	SNAP_TOPRIGHT,
	SNAP_BOTTOMLEFT,
	SNAP_BOTTOMRIGHT,
};

struct polaris_server;

struct polaris_workspace {
	struct wl_list windows; /* ws_link of toplevels in stacking order (top = tail) */
	struct wl_list tiles;   /* tile_link of toplevels in tiling order (stable across focus/raise) */
	bool tiling;
};

struct wlr_xwayland;
struct wlr_xwayland_surface;

struct polaris_lock_surface {
	struct wl_list link; /* polaris_lock.surfaces */
	struct polaris_server *server;
	struct wlr_session_lock_surface_v1 *lock_surface;
	struct wlr_surface *surface;
	struct wlr_output *output;
	struct wlr_scene_tree *tree;
	struct wl_listener destroy; /* lock_surface destroy */
	struct wl_listener map;      /* surface map */
	struct wl_listener unmap;    /* surface unmap */
	struct wl_listener tree_destroy; /* scene tree destroyed by surface */
	bool mapped;
	uint32_t last_w, last_h;
};

struct polaris_lock {
	struct wlr_session_lock_manager_v1 *manager;
	struct wl_listener new_lock;
	struct wlr_session_lock_v1 *lock;
	bool active;
	struct wl_list surfaces; /* polaris_lock_surface.link */
	struct wl_listener new_surface;
	struct wl_listener unlock;
	struct wl_listener destroy;
	/* End grabs started by clients while the session is locked. */
	struct wl_listener pointer_grab_begin;
	struct wl_listener keyboard_grab_begin;
	struct wl_listener touch_grab_begin;
	bool grab_hooks;
	pid_t locker_pid; /* client that owns the active lock, 0 = unknown */
	pid_t spawn_pid;  /* locker process we launched (for exit logging/retry) */
	struct wl_event_source *retry_timer; /* supervised locker respawn */
	int retry_count;
	bool requested;   /* a lock was requested and not yet unlocked */
	bool fallback;    /* retries exhausted; dark red backdrop remains */
	struct wlr_scene_rect *bg;
	bool saved_layers[7];
	bool saved_layers_valid;
};

struct polaris_output {
	struct wl_list link;
	struct polaris_server *server;
	struct wlr_output *wlr_output;
	struct wlr_scene_output *scene_output;
	struct wlr_output_layout_output *layout_output;
	struct wl_listener frame;
	struct wl_listener present;
	struct wl_listener request_state;
	struct wl_listener destroy;
	uint32_t pending_seq;
	int64_t pending_commit_ns;
	int64_t last_commit_ns;
	bool pending_valid;
};

struct polaris_toplevel {
	struct wl_list link;      /* server->toplevels */
	struct wl_list ws_link;   /* workspace windows list (stacking order) */
	struct wl_list tile_link; /* workspace tiles list (tiling order) */
	bool in_ws_list;
	bool in_tile_list;

	struct polaris_server *server;
	struct wlr_xdg_toplevel *xdg;

	/* X11 (XWayland) window, only set for is_x11 toplevels. */
	struct wlr_xwayland_surface *xsurface;
	struct wlr_scene_surface *scene_surface;
	bool is_x11;
	bool override_redirect;
	bool x11_meta_listeners;
	bool x11_surface_attached;
	int cfg_x, cfg_y;

	/* True when the client asked for client-side decorations (CSD): the client
	 * draws its own header/titlebar, so Polaris hides its title bar buffer. */
	bool csd;
	/* True when the client created an xdg-decoration object; its CSD/SSD mode
	 * is then owned by the decoration handler. */
	bool has_deco;
	/* Window-rule overrides applied when the window opened. */
	bool hide_titlebar;
	int rule_opacity;          /* -1 unset, else 10..100 percent opaque */
	int rule_transparency;     /* -1 unset, else 0..80 percent transparent */
	int rule_blur;             /* -1 unset, 0 off, 1 on */
	/* frame_tree holds the title bar buffer and the xdg scene tree (content). */
	struct wlr_scene_tree *frame_tree;
	struct wlr_scene_tree *scene_tree;
	struct wlr_scene_buffer *titlebar;
	/* GPU effects (SceneFX): shadow + backdrop blur behind the frame content. */
	struct wlr_scene_shadow *fx_shadow;
	struct wlr_scene_blur *fx_blur;
	struct wlr_scene_buffer *fx_mask;
	bool fx_glass;             /* shell UI card that draws transparent glass */
	/* Theme-coloured 1 px frame edges (top, bottom, left, right). */
	struct wlr_scene_rect *fx_border[4];
	int title_w, title_h;      /* current title bar buffer size (0 = hidden) */
	int title_offset;          /* vertical content offset (title height when shown) */
	uint32_t title_hash;
	bool title_dirty;

	/* Scale-independent bar geometry. */
	int bar_w, bar_h;
	/* Per-output bar: wlr_output name from app_id "polaris-bar:<name>". */
	char bar_output[64];
	/* Extra-panel edge for this bar: "" = primary bar_position, else bottom|top|left|right. */
	char bar_edge[8];

	struct wl_listener map;
	struct wl_listener unmap;
	struct wl_listener commit;
	struct wl_listener destroy;
	struct wl_listener request_move;
	struct wl_listener request_resize;
	struct wl_listener request_maximize;
	struct wl_listener request_fullscreen;
	struct wl_listener request_minimize;
	struct wl_listener set_title;
	struct wl_listener set_app_id;
	struct wl_listener set_parent;
	struct wl_listener new_popup;

	/* XWayland surface listeners (used only when is_x11). */
	struct wl_listener x11_associate;
	struct wl_listener x11_dissociate;
	struct wl_listener x11_destroy;
	struct wl_listener x11_set_title;
	struct wl_listener x11_set_class;
	struct wl_listener x11_set_decorations;
	struct wl_listener x11_set_size_hints;
	struct wl_listener x11_request_configure;
	struct wl_listener x11_request_move;
	struct wl_listener x11_request_resize;
	struct wl_listener x11_request_maximize;
	struct wl_listener x11_request_fullscreen;
	struct wl_listener x11_request_minimize;
	struct wl_listener x11_request_close;

	int id;
	int workspace;
	bool mapped;
	bool floating;
	bool tiled;
	bool minimized;
	bool maximized;
	bool fullscreen;
	bool is_bar;
	bool is_launcher;
	bool is_settings;
	bool is_clip;
	bool is_picker;
	bool is_panel;
	bool is_desktop;
	bool visible;
	int snap_zone;
	struct wlr_box geom;       /* floating geometry (x, y, w, h) in layout coords */
	struct wlr_box tile_geom;  /* computed tiling geometry */
	struct wlr_box saved_geom; /* restore geometry for maximize/fullscreen/snap */
	bool has_saved;
	bool saved_floating;
	bool saved_tiled;
	bool configure_sent;
	int last_pw, last_ph;      /* last size we configured */
	uint32_t last_tiled_edges;
	bool last_activated;
	char title[256];

	/* Short open fade driven by config.window_animation_ms. */
	struct wl_event_source *anim_timer;
	int64_t anim_start_ms;
	int anim_ms;
	bool animating;

	/* wlr-foreign-toplevel-management handle (normal windows only). */
	struct wlr_foreign_toplevel_handle_v1 *foreign;
	struct wl_listener foreign_request_maximize;
	struct wl_listener foreign_request_minimize;
	struct wl_listener foreign_request_activate;
	struct wl_listener foreign_request_fullscreen;
	struct wl_listener foreign_request_close;
	struct wl_listener foreign_destroy;
};

struct polaris_menu_item {
	char label[160];
	char arg[264]; /* per-item argument (e.g. tray service name) */
	int action;
	int32_t menu_id; /* dbusmenu item id for ACT_TRAY_MENU */
	bool enabled;
	bool danger;
	bool sep;
	bool header;
	bool submenu;
};

#define POLARIS_MENU_TRAY_STACK 8

struct polaris_menu {
	bool open;
	double x, y;
	int width, height;
	struct polaris_menu_item items[24];
	int count;
	int hover;
	int target_id;
	char arg[264];
	/* dbusmenu dropdown state (only meaningful while tray_mode is set). */
	bool tray_mode;
	char tray_service[256];
	int32_t tray_parent;
	int32_t tray_stack[POLARIS_MENU_TRAY_STACK];
	int tray_depth;
	struct wlr_scene_buffer *buffer;
	struct wlr_scene_shadow *shadow;
	struct wlr_scene_blur *blur;
	bool grab_release;
	uint32_t grab_button;
	struct wl_event_source *fade_timer;
	int64_t fade_start_ms;
};

struct notification_ui {
	struct wlr_scene_buffer *buffer;
	struct wlr_scene_shadow *shadow;
	struct wlr_scene_blur *blur;
	struct wl_event_source *timer;
	struct wl_event_source *anim_timer;
	int64_t anim_start_ms;
	bool animating;
	int fx_radius;
	double x, y;
	int w, h;
	int count;
	uint64_t ids[3];
	double card_y[3];
	double card_h[3];
	bool thumb_valid[3];
	double thumb_x[3], thumb_y[3], thumb_w[3], thumb_h[3];
	double slide_x, slide_y;
};

/* Wallpaper + glass backdrop cache (look.c). */
enum look_source {
	LOOK_SRC_NONE = 0,
	LOOK_SRC_CONFIG,
	LOOK_SRC_MIRA,
	LOOK_SRC_BUILTIN
};

struct look_job_ctl;

struct look_state {
	struct wlr_scene_buffer *wallpaper_node;
	struct wlr_scene_optimized_blur *optimized_blur;
	bool blur_cached;           /* optimized cache active + blur nodes cached */
	bool blur_interactive;      /* hybrid mode is dragging/resizing */
	struct pglass glass;
	char wp_resolved[600];      /* currently displayed image path ("builtin" in memory) */
	char wp_loaded[800];        /* identity of the last image load attempt */
	char failed_id[800];        /* last candidate that failed to decode */
	struct timespec wp_mtime;
	long long wp_size;
	bool wp_have_file;
	bool wp_valid;
	int wp_source;              /* enum look_source */
	int wp_fit;                 /* PWALL_FIT_* currently displayed */
	int rx, ry, rw, rh;
	bool have_geom;
	bool glass_published;
	bool live_hidden;           /* Mira live layer is drawing the background */
	bool want_glass;
	uint32_t bg_color;
	char warn_key[720];         /* last unreadable wallpaper warned about */
	char theme_seeded[1024];    /* path/mtime/size of last wallpaper-theme cache seed */
	int notified_source;
	int notified_fit;
	bool notified_live;
	char notified_resolved[600];
	struct wl_event_source *poll_timer;
	/* Asynchronous wallpaper decode: one short-lived worker renders the fitted
	 * pixels into a shared mapping and publishes the glass backdrop; the
	 * compositor only attaches the finished buffer from its event callback. */
	bool load_active;
	pid_t load_pid;
	int load_fd;
	struct wl_event_source *load_fd_src;
	struct wl_event_source *load_timer;
	void *load_pixels;
	size_t load_pixels_len;
	struct look_job_ctl *load_ctl;
	char load_id[800];
	char load_path[600];
	int load_source;
	bool load_builtin;
	bool load_live;
	bool load_glass_wanted;
	int load_rx, load_ry, load_rw, load_rh;
	int load_fit;
	uint32_t load_bg_rgb;
};

struct screenshot_area {
	bool active;
	bool dragging;
	double x0, y0, x1, y1;
	char *path;
	struct wlr_scene_buffer *buffer;
};

/* Screenshot feedback: a brief white overlay flash followed by the captured
 * image shrinking from its source rectangle into the notification thumbnail.
 * Allocated only while a capture animation is running (shotfx.c). */
struct screenshot_fx {
	bool active;
	int stage; /* 0 = flash, 1 = shrink */
	int64_t stage_start_ms;
	struct wl_event_source *timer;
	struct wlr_scene_rect *flash;
	struct wlr_scene_buffer *image;
	double src_x, src_y, src_w, src_h;
	double dst_x, dst_y, dst_w, dst_h;
	bool have_dst;
	struct wlr_box out_box;
};

/* Nova drag-to-pin: an armed application drag from the launcher, with a
 * cursor-following ghost pill and a taskbar highlight while dragging. Overlay
 * nodes are created lazily and disabled whenever no drag is active (pindrag.c). */
struct pin_drag {
	bool active;
	bool dragging;
	bool over_bar;
	char app_id[256];
	char app_name[160];
	struct polaris_toplevel *launcher;
	double press_x, press_y;
	double ghost_w, ghost_h;
	struct wlr_scene_buffer *ghost;
	struct wlr_scene_rect *bar_hl;
	struct wlr_scene_rect *bar_edge[4];
	/* Desktop entries loaded once per drag instead of rescanning XDG app
	 * directories for the name lookup and again for the drop/pin. */
	struct desktop_list *app_cache;
	bool app_cache_loaded;
};

/* Optional desktop extras. The overlay buffer, screenshot pixels and pending
 * session list are allocated only while needed; see extras.c. */
#define EXTRAS_MAX_CARDS 32
#define EXTRAS_MAX_ZONES 8
#define EXTRAS_MAX_PENDING 32
enum extras_mode {
	EXTRAS_MODE_NONE = 0,
	EXTRAS_MODE_ALT_TAB,
	EXTRAS_MODE_OVERVIEW,
	EXTRAS_MODE_SNAP,
};
struct extras_zone {
	struct wlr_box rect;
	int snap;
};
struct extras_session_entry {
	int workspace;
	char app_id[160];
	bool floating;
	bool maximized;
	bool spawned;
	struct wlr_box geom;
};
struct polaris_extras {
	bool active;
	int mode;
	int selected;
	int hover;
	int hover_zone;
	int count;
	struct polaris_toplevel *cards[EXTRAS_MAX_CARDS];
	struct wlr_box card_rects[EXTRAS_MAX_CARDS];
	struct wlr_box overview_rects[POLARIS_WORKSPACES];
	struct extras_zone snap_zones[EXTRAS_MAX_ZONES];
	int snap_zone_count;
	struct wlr_scene_buffer *buffer;
	unsigned char *shot;
	int shot_w, shot_h;
	size_t shot_stride;
	bool shot_xrgb;
	struct wlr_box output_box;
	int hot_corner;
	bool swipe_active;
	uint32_t swipe_fingers;
	double swipe_dx, swipe_dy;
	struct extras_session_entry pending[EXTRAS_MAX_PENDING];
	int pending_count;
	struct wl_event_source *restore_timer;
	bool session_sealed;
	/* Last successfully written session body, to skip unchanged saves. */
	char *session_cache;
	size_t session_cache_len;
};

/* Aggregate output commit/present timings (frames.c). */
struct polaris_frame_stats {
	struct wl_event_source *timer;
	int64_t window_start_ns;
	uint64_t frames;
	uint64_t presented;
	uint64_t intervals;
	uint64_t present_samples;
	double interval_sum_ms, interval_max_ms;
	double cpu_sum_ms, cpu_max_ms;
	double present_sum_ms, present_max_ms;
	double last_interval_ms, last_cpu_ms, last_present_ms;
	double last_fps;
	bool have_last;
	/* Last finalized 2 s window, for frame-times when the current one is empty. */
	uint64_t total_frames, total_presented;
	uint64_t snap_frames, snap_presented;
	double snap_fps;
	double snap_interval_avg_ms, snap_interval_max_ms;
	double snap_cpu_avg_ms, snap_cpu_max_ms;
	double snap_present_avg_ms, snap_present_max_ms;
	double snap_window_ms;
	bool have_snap;
};

/* Compositor-owned centred "Keep these display changes?" prompt. Display edits
 * are applied by the compositor and automatically reverted unless the user
 * confirms with Keep, Enter or a button click before the countdown ends. */
#define CONFIRM_MAX_KEYS 8
#define CONFIRM_MODE_DISPLAY 0
#define CONFIRM_MODE_POWER 1
struct display_confirm {
	bool active;
	int mode; /* CONFIRM_MODE_DISPLAY or CONFIRM_MODE_POWER */
	char action[16]; /* power action for CONFIRM_MODE_POWER */
	char keys[CONFIRM_MAX_KEYS][32];
	char old_values[CONFIRM_MAX_KEYS][64];
	char new_values[CONFIRM_MAX_KEYS][64];
	int nkeys;
	int timeout_ms;
	int remaining;
	int64_t deadline_ms;
	char result[16]; /* "kept", "reverted" or "" */
	bool hover_keep;
	bool hover_revert;
	double box_x, box_y, box_w, box_h;
	double keep_x, keep_y, keep_w, keep_h;
	double revert_x, revert_y, revert_w, revert_h;
	struct wlr_scene_buffer *buffer;
	struct wlr_scene_shadow *shadow;
	/* Power confirmations only: full-output live blur + dim backdrop
	 * beneath the card (see confirm.c). NULL/disabled for display changes. */
	struct wlr_scene_blur *backdrop_blur;
	struct wlr_scene_rect *backdrop_dim;
	struct wl_event_source *timer;
};

struct osd_state {
	bool visible;
	int kind; /* 0 = volume, 1 = brightness */
	int value; /* 0..100 shown in the OSD */
	bool muted;
	bool volume_known;
	int volume_pct;
	bool volume_muted;
	bool brightness_known;
	int brightness_pct;
	/* Backlight target cache and the single async logind/sysfs writer child. */
	bool brightness_pending;
	bool brightness_inflight;
	bool brightness_job_ok;
	long brightness_target_raw;
	long brightness_sent_raw;
	long brightness_max;
	char brightness_dir[1024];
	char brightness_name[256];
	int brightness_fd;
	pid_t brightness_pid;
	struct wl_event_source *brightness_fd_src;
	struct wl_event_source *brightness_timer;
	int64_t hide_deadline_ms;
	struct wl_event_source *timer;
	struct wl_event_source *fade_timer;
	/* Non-blocking audio work for media keys (one child at a time). */
	struct wl_event_source *audio_fd_src;
	struct wl_event_source *audio_timer;
	int audio_fd;
	pid_t audio_pid;
	int audio_stage;
	int audio_backend;
	char audio_out[512];
	size_t audio_outlen;
	int audio_read_pct;
	int req_delta;
	int req_set;
	bool req_set_valid;
	bool req_mute;
	int target_pct;
	bool target_muted;
	bool need_level_write;
	bool need_mute_write;
	int64_t fade_start_ms;
	bool fading_in;
	struct wlr_scene_buffer *buffer;
	struct wlr_scene_shadow *shadow;
	struct wlr_scene_blur *blur;
	int x, y, w, h;
};

struct polaris_keyboard {
	struct wl_list link;
	struct polaris_server *server;
	struct wlr_keyboard *wlr_keyboard;
	struct wl_listener modifiers;
	struct wl_listener key;
	struct wl_listener destroy;
	/* wlroots 0.20 no longer synthesizes key repeats; the compositor owns the
	 * repeat timer so held keys work in every client and in its own UI. */
	struct wl_event_source *repeat_timer;
	uint32_t repeat_keycode;
	uint32_t repeat_interval_ms;
	bool repeat_injected;
};

struct polaris_pointer {
	struct wl_list link;
	struct polaris_server *server;
	struct wlr_input_device *dev;
	struct wl_listener destroy;
	struct wl_listener swipe_begin;
	struct wl_listener swipe_update;
	struct wl_listener swipe_end;
	bool swipe_attached;
};

#define POLARIS_MAX_BARS 8

/* One bar process, normally one per output when bar_per_screen is on.
 * In single-bar mode the slot has output[0] == 0 and lives on the primary output. */
struct polaris_bar {
	pid_t pid;
	int64_t spawn_ms; /* when the current bar process was spawned */
	struct polaris_toplevel *toplevel;
	char output[64];
	char edge[8]; /* bar_position for this slot: bottom|top|left|right ("" = primary bar_position) */
	bool hidden;
	int vis_offset; /* slide offset px toward the edge, 0 = fully shown */
	int vis_target; /* 0 shown, -1 hidden */
	int64_t vis_deadline_ms; /* pending hide/show time, 0 = none */
	int restarts;
	time_t restart_window;
	/* Start-button rectangle in bar-surface logical coords, reported by the bar
	 * so the Nova menu can anchor above/below the real icon and clamp to the
	 * output/work area. Cleared when the bar hides the button or detaches. */
	bool has_start_anchor;
	int start_x, start_y, start_w, start_h;
};

struct shot_job;
typedef void (*shot_done_fn)(void *ctx, bool ok);

struct ipc_client {
	struct wl_list link;
	struct polaris_server *server;
	pid_t pid;
	int fd;
	struct wl_event_source *source;
	struct ipc_reader reader;
	bool subscribed;
	char outbuf[IPC_MAX_LINE * 2];
	size_t outlen;
	bool closing;
	/* Deferred screenshot reply: the job owns the reply until it finishes. */
	struct shot_job *pending_shot;
};

struct polaris_server {
	struct wl_display *display;
	struct wl_event_loop *loop;
	struct wlr_backend *backend;
	struct wlr_renderer *renderer;
	struct wlr_allocator *allocator;
	struct wlr_compositor *compositor;
	struct wlr_scene *scene;
	struct wlr_scene_tree *layer_bg;
	struct wlr_scene_tree *layer_bottom;
	struct wlr_scene_tree *layer_desktop;
	struct wlr_scene_tree *layer_windows;
	struct wlr_scene_tree *layer_top;
	struct wlr_scene_tree *layer_fullscreen;
	struct wlr_scene_tree *layer_overlay;
	/* Compositor-owned volume/brightness OSD: independent of the session-lock
	 * layer so media keys still show feedback above the lock screen. */
	struct wlr_scene_tree *layer_osd;
	struct wlr_scene_tree *layer_lock;
	struct wlr_scene_rect *bg_rect;

	struct wlr_output_layout *output_layout;
	struct wlr_scene_output_layout *scene_output_layout;
	struct wl_list outputs;

	struct wlr_xdg_shell *xdg_shell;
	struct wl_listener new_xdg_toplevel;

	/* Lazy XWayland (only when config xwayland = auto). */
	struct wlr_xwayland *xwayland;
	struct wl_listener xwayland_new_surface;
	struct wl_listener xwayland_ready;

	struct wlr_layer_shell_v1 *layer_shell;
	struct wl_listener new_layer_surface;

	/* Globals for third-party clients. */
	struct wlr_xdg_decoration_manager_v1 *decoration_mgr;
	struct wl_listener new_decoration;
	struct wlr_data_device_manager *data_device_mgr;
	struct wlr_primary_selection_v1_device_manager *primary_selection_mgr;
	struct wlr_xdg_output_manager_v1 *xdg_output_mgr;
	struct wlr_screencopy_manager_v1 *screencopy_mgr;
	struct wlr_foreign_toplevel_manager_v1 *foreign_mgr;

	struct wlr_seat *seat;
	struct wlr_cursor *cursor;
	struct wlr_xcursor_manager *cursor_mgr;
	char cursor_theme_applied[64];
	int cursor_size_applied;
	struct wl_listener cursor_motion;
	struct wl_listener cursor_motion_absolute;
	struct wl_listener cursor_button;
	struct wl_listener cursor_axis;
	struct wl_listener cursor_frame;
	struct wl_listener new_input;
	struct wl_listener new_output;
	struct wlr_virtual_keyboard_manager_v1 *virtual_keyboard_mgr;
	struct wlr_virtual_pointer_manager_v1 *virtual_pointer_mgr;
	struct wl_listener new_virtual_keyboard;
	struct wl_listener new_virtual_pointer;
	struct wl_listener seat_request_set_cursor;
	struct wl_listener cursor_surface_destroy;
	bool cursor_surface_listener_set;
	bool client_cursor_active;
	/* Last cursor the focused client set, kept so a compositor edge-resize
	 * cursor can override it over a window border and hand it back after. */
	struct wlr_surface *client_cursor_surface;
	int32_t client_cursor_hotspot_x, client_cursor_hotspot_y;
	bool cursor_edge_override;
	char cursor_name[32];
	struct wl_listener seat_request_set_selection;
	struct wl_listener seat_set_selection;
	struct wl_listener seat_request_set_primary_selection;
	struct wl_list keyboards;
	struct wl_list pointers;
	struct wlr_keyboard *test_keyboard; /* headless regression hook, NULL normally */
	struct wl_listener test_display_destroy;

	struct wl_list toplevels;
	struct polaris_workspace workspaces[POLARIS_WORKSPACES];
	int current_workspace;
	struct polaris_toplevel *focused;
	int next_id;

	/* Interactive move/resize state. */
	enum cursor_mode cursor_mode;
	struct polaris_toplevel *grabbed;
	struct wlr_box grab_geobox;
	double grab_x, grab_y;
	uint32_t grab_edges;
	uint32_t grab_button;

	/* Key state. */
	int keyboard_layout_index; /* active index into config.keyboard_layout, 0-based */
	bool super_pressed;
	bool super_used;
	bool super_combo;
	uint32_t super_time;
	uint32_t consumed_keys[32];
	int consumed_count;

	/* Runtime options. */
	bool running;
	bool nested;
	bool headless;
	bool use_alt;
	bool no_bar;
	bool terminating;
	char *socket_name;
	char *exe_dir;
	struct wl_event_source *sigchld_source;
	struct wl_event_source *bar_retry_timer;
	/* Coalesced state/mesh/snapshot notifications (one flush per burst). */
	struct wl_event_source *notify_timer;
	bool notify_pending;
	/* Deferred startup work so the first frame and bar appear immediately. */
	struct wl_event_source *startup_timer;
	struct wl_event_source *theme_timer;
	char applied_system_base[8];
	int bar_retry_ms;
	/* Primary-bar mirrors kept in sync by server_bar_sync_mirrors(). */
	pid_t bar_pid;
	bool bar_mapped;
	bool bar_edit;
	/* Auto-hide (bar_autohide): bars are tucked offscreen until the pointer
	 * touches their screen edge; the work area then never reserves bar space. */
	bool bar_hidden;
	bool bar_autohide_was_on;
	char bar_visibility_was[16];
	struct wl_event_source *bar_vis_timer;
	int bar_vis_popups;
	struct polaris_toplevel *bar_toplevel;
	/* Per-output bar slots (bar_per_screen). */
	struct polaris_bar bars[POLARIS_MAX_BARS];
	int nbars;
	bool launcher_open;
	bool launcher_menu;
	int bar_height_px;
	char *bar_path;
	char *launcher_path;
	char *settings_path;
	pid_t launcher_pid;
	pid_t settings_pid;
	pid_t wallpaper_picker_pid;
	char *panel_path;
	char *clip_path;
	pid_t clip_pid;
	pid_t panel_pid;
	bool panel_open;
	struct polaris_toplevel *panel_toplevel;
	struct polaris_toplevel *panel_prev_focus;
	char panel_mode[24];
	char *desktop_path;
	char *wallpaper_picker_path;
	pid_t desktop_pid;
	struct polaris_toplevel *desktop_toplevel;
	bool no_desktop;
	int desktop_restarts;
	time_t desktop_restart_window;
	/* Startup coordination: shell clients first, then apps/D-Bus work. */
	struct wl_event_source *shell_ready_timer;
	int64_t startup_ms;
	bool startup_apps_started;
	int64_t launcher_spawn_ms;
	/* Show desktop: windows minimized by the toggle, restored on toggle off. */
	bool showdesktop;
	int showdesk_ids[128];
	int nshowdesk;

	/* Services: notifications, clipboard (memory only), idle, lid. */
	struct wl_list switches;
	struct polaris_notification notifications[POLARIS_NOTIF_MAX];
	int notification_count;
	uint64_t next_notification_id;
	char *clipboard[POLARIS_CLIP_MAX];
	size_t clipboard_len[POLARIS_CLIP_MAX];
	int clipboard_count;
	int clip_pending_fd;
	struct wl_event_source *clip_pending_src;
	struct wl_event_source *clip_pending_timer;
	char *clip_pending_buf;
	size_t clip_pending_len;
	struct wl_event_source *idle_timer;
	int64_t idle_last_ms;
	bool idle;

	/* Config / theme / state. */
	struct pconfig config;
	struct pwindow_rule rules[PCONFIG_MAX_RULES];
	int nrules;
	struct ptheme theme;
	struct ptheme shell_theme;
	struct pinned_list pinned;
	char *config_path;
	char *theme_path;
	struct wl_event_source *config_watch;
	int inotify_fd;
	int config_wd;
	int config_dir_wd;
	int appearance_wd;

	/* IPC. */
	int ipc_fd;
	struct wl_event_source *ipc_source;
	struct wl_list ipc_clients;

	/* Compositor-drawn right-click context menu. */
	struct polaris_menu menu;

	/* Interactive area screenshot selection overlay. */
	struct screenshot_area area;

	/* Screenshot flash + shrink-to-notification animation. */
	struct screenshot_fx shotfx;

	/* In-flight asynchronous screenshot encoders (shotjob.c). */
	struct wl_list shot_jobs;

	/* Nova drag-to-pin state and overlay (pindrag.c). */
	struct pin_drag pindrag;

	/* Opt-in desktop extras (Alt+Tab previews, overview, snap picker, gestures). */
	struct polaris_extras extras;

	/* Scale/display confirmation prompt (compositor-owned, modal). */
	struct display_confirm confirm;

	/* Notification popups and optional org.freedesktop.Notifications D-Bus service. */
	struct notification_ui notif_ui;
	struct sd_bus *notif_bus;
	struct wl_event_source *notif_bus_fd;
	struct wl_event_source *notif_bus_timer;

	/* Volume/brightness media-key actions and on-screen display. */
	struct osd_state osd;

	/* ATLAS constellation mesh: scanned sibling status files and our own
	 * published <cache>/polaris/status.json. */
	struct polaris_mesh_state mesh;

	/* ext-session-lock-v1 screen lock (lock.c). */
	struct polaris_lock lock;

	/* Night light: warm overlay rect above the whole scene, optional timer. */
	struct wlr_scene_rect *night_rect;
	struct wl_event_source *night_timer;
	bool night_light_active;

	/* Wallpaper and blurred glass backdrop. */
	struct look_state look;

	/* Focus-rise deferral (focus_rise_delay_ms). */
	struct polaris_toplevel *focus_rise_pending;
	struct wl_event_source *focus_rise_timer;
	/* Toplevel the pointer is currently over; follow-focus changes only when
	 * the pointer enters a different window, so a newly focused popup keeps
	 * focus while the cursor moves inside the window it was already over. */
	struct polaris_toplevel *pointer_hover;

	/* Output frame timing telemetry (frame_log, frame-times IPC). */
	struct polaris_frame_stats frame;

	/* Cached state.json content to avoid rewriting unchanged data. */
	char *last_state_json;
};

/* main.c */
void server_terminate(struct polaris_server *s);

/* frames.c */
void server_frame_init(struct polaris_server *s);
void server_frame_fini(struct polaris_server *s);
void server_frame_apply_config(struct polaris_server *s);
void server_frame_note_commit(struct polaris_server *s, struct polaris_output *o,
	double cpu_ms, double interval_ms);
void server_frame_note_present(struct polaris_server *s, struct polaris_output *o,
	double present_ms, bool presented);
char *server_frame_times_text(struct polaris_server *s, bool json);
/* look.c blur modes/status */
void server_blur_set_interactive(struct polaris_server *s, bool active);
char *server_blur_status_text(struct polaris_server *s, bool json);
void server_blur_config_apply(struct polaris_server *s);
/* wm.c focus-rise timer cleanup */
void wm_focus_rise_fini(struct polaris_server *s);
void wm_bar_vis_fini(struct polaris_server *s);

/* server.c */
void server_init_config(struct polaris_server *s);
void server_reload(struct polaris_server *s);
void server_update_bar_metrics(struct polaris_server *s);
void server_publish_appearance(struct polaris_server *s);
void server_publish_session_env(struct polaris_server *s);
void server_notify_changed(struct polaris_server *s);
void server_notify_flush(struct polaris_server *s);
void server_notify_init(struct polaris_server *s);
void server_close_extra_fds(void);
void server_request_quit(struct polaris_server *s);
/* services.c */
void services_init(struct polaris_server *s);
void services_fini(struct polaris_server *s);
void server_activity(struct polaris_server *s);
void server_apply_idle_config(struct polaris_server *s);
void services_screen_wake(struct polaris_server *s);
bool services_notify(struct polaris_server *s, const char *title, const char *body);
uint64_t services_notify_ex(struct polaris_server *s, const char *app, const char *title,
	const char *body, int expire_timeout_ms, int urgency, uint64_t replaces_id);
/* Like services_notify_ex but attaches an owned ARGB32 preview (thumb_w*thumb_h*4). */
uint64_t services_notify_thumb(struct polaris_server *s, const char *app, const char *title,
	const char *body, int expire_timeout_ms, int urgency,
	unsigned char *thumb, int thumb_w, int thumb_h);
struct polaris_notification *services_notification_find(struct polaris_server *s, uint64_t id);
char *services_notifications_json(struct polaris_server *s);
char *services_notifications_text(struct polaris_server *s);
void services_notifications_clear(struct polaris_server *s);
bool services_notification_remove(struct polaris_server *s, uint64_t id, uint32_t reason);
char *services_clipboard_json(struct polaris_server *s);
char *services_clipboard_text(struct polaris_server *s);
void services_clipboard_clear(struct polaris_server *s);
void services_clipboard_selection(struct polaris_server *s, struct wlr_data_source *source);
char *services_clipboard_view(struct polaris_server *s);
bool services_clipboard_set(struct polaris_server *s, int index);
void services_handle_switch(struct polaris_server *s, struct wlr_input_device *dev);
bool services_run_power(struct polaris_server *s, const char *action);
void services_append_state_json(struct polaris_server *s, struct strbuf *sb);
/* notify.c */
void notifications_ui_init(struct polaris_server *s);
void notifications_ui_fini(struct polaris_server *s);
void notifications_ui_sync(struct polaris_server *s);
void notifications_ui_apply_config(struct polaris_server *s);
void notifications_emit_closed(struct polaris_server *s, uint64_t id, uint32_t reason);
void notifications_dismiss_id(struct polaris_server *s, uint64_t id, uint32_t reason);
void notifications_dismiss_all(struct polaris_server *s, uint32_t reason);
bool notifications_ui_click(struct polaris_server *s, double x, double y);
/* Final screen rectangle of the newest popup card's preview image, if any. */
bool notifications_ui_newest_thumb_rect(struct polaris_server *s,
	double *x, double *y, double *w, double *h);
/* shotjob.c */
struct shot_job *shot_job_start(struct polaris_server *s,
	const void *pixels, int width, int height, int stride, bool xrgb,
	const char *path, const char *title,
	double fx_x, double fx_y, double fx_w, double fx_h, bool want_fx,
	shot_done_fn done, void *ctx, char *err, size_t errcap);
void shot_job_detach(struct shot_job *job);
void shot_jobs_fini(struct polaris_server *s);

/* shotfx.c */
struct _cairo_surface;
void screenshot_fx_init(struct polaris_server *s);
void screenshot_fx_fini(struct polaris_server *s);
void screenshot_fx_show(struct polaris_server *s, struct _cairo_surface *shot,
	double src_x, double src_y, double src_w, double src_h,
	const char *path, const char *title);
void screenshot_fx_cancel(struct polaris_server *s);
void screenshot_fx_raise(struct polaris_server *s);
/* pindrag.c */
void pin_drag_init(struct polaris_server *s);
void pin_drag_fini(struct polaris_server *s);
bool pin_drag_arm(struct polaris_server *s, const char *app_id);
bool pin_drag_active(const struct polaris_server *s);
bool pin_drag_dragging(const struct polaris_server *s);
bool pin_drag_motion(struct polaris_server *s, double lx, double ly);
bool pin_drag_release(struct polaris_server *s);
void pin_drag_cancel(struct polaris_server *s);
void pin_drag_launcher_unmap(struct polaris_server *s, struct polaris_toplevel *t);
/* systemtheme.c */
void system_theme_init(void);
/* notifydbus.c */
void notif_dbus_init(struct polaris_server *s);
void notif_dbus_fini(struct polaris_server *s);
void notif_dbus_emit_closed(struct polaris_server *s, uint64_t id, uint32_t reason);
bool server_spawn_argv(struct polaris_server *s, char *const argv[], pid_t *pid_out);
bool server_spawn_argv_env(struct polaris_server *s, char *const argv[],
	const char *env_name, const char *env_val, pid_t *pid_out);
bool server_spawn_line(struct polaris_server *s, const char *line, pid_t *pid_out);
bool server_spawn_desktop(struct polaris_server *s, const char *desktop_id);
/* Launches the built-in settings app from the sibling binary or PATH. */
bool server_spawn_settings(struct polaris_server *s);
bool server_spawn_settings_section(struct polaris_server *s, const char *section);
bool server_open_path(struct polaris_server *s, const char *path);
void server_start_desktop(struct polaris_server *s);
bool server_start_wallpaper_picker(struct polaris_server *s);
const char *look_source_name(int source);
void server_stop_desktop(struct polaris_server *s);
void server_ensure_launcher(struct polaris_server *s, bool menu_mode);
void server_toggle_launcher(struct polaris_server *s, bool menu_mode);
void server_close_launcher(struct polaris_server *s);
void server_start_bar(struct polaris_server *s);
void server_stop_bar(struct polaris_server *s);
void server_sync_bars(struct polaris_server *s);
struct polaris_bar *server_bar_slot_by_pid(struct polaris_server *s, pid_t pid);
struct polaris_bar *server_bar_slot_for_toplevel(struct polaris_server *s, struct polaris_toplevel *t);
struct polaris_bar *server_bar_primary_slot(struct polaris_server *s);
struct polaris_output *server_bar_output(struct polaris_server *s, struct polaris_toplevel *bar);
void server_bar_attach_toplevel(struct polaris_server *s, struct polaris_toplevel *t);
void server_bar_detach_toplevel(struct polaris_server *s, struct polaris_toplevel *t);
void server_bar_sync_mirrors(struct polaris_server *s);
bool server_output_has_bar(struct polaris_server *s, struct polaris_output *o);
bool server_bar_slot_has_edge(const struct polaris_bar *slot, const char *edge);
const char *server_bar_slot_edge(const struct polaris_bar *slot);
const char *server_toplevel_bar_edge(struct polaris_server *s, struct polaris_toplevel *t);
bool server_bar_edge_is_top(const char *edge);
bool server_bar_edge_is_vertical(const char *edge);
int server_bar_height_px(struct polaris_server *s);
void server_toggle_panel(struct polaris_server *s, const char *mode);
void server_close_panel(struct polaris_server *s);
char *server_default_terminal(struct polaris_server *s);
void server_startup_apps(struct polaris_server *s);

/* lock.c */
void lock_init(struct polaris_server *s);
void lock_fini(struct polaris_server *s);
bool session_lock_enabled(const struct polaris_server *s);
bool session_lock_active(const struct polaris_server *s);
bool session_lock_request(struct polaris_server *s);
void lock_update_geometry(struct polaris_server *s);
void lock_output_removed(struct polaris_server *s, struct wlr_output *output);
void lock_pointer_motion(struct polaris_server *s, double lx, double ly, uint32_t time_msec);
void lock_pointer_button(struct polaris_server *s, double lx, double ly,
	uint32_t time_msec, uint32_t button, bool pressed);
void lock_pointer_axis(struct polaris_server *s, double lx, double ly,
	uint32_t time_msec, enum wl_pointer_axis orientation, double delta,
	int32_t delta_discrete, enum wl_pointer_axis_source source,
	enum wl_pointer_axis_relative_direction relative_direction);

/* lock.c: true if @surface belongs to a lock surface. */
bool lock_owns_surface(struct polaris_server *s, struct wlr_surface *surface);

/* input.c: stop compositor-injected key repeat on every keyboard. */
void server_keyboards_repeat_stop(struct polaris_server *s);
void server_input_detach_keyboards(struct polaris_server *s);
void server_input_finish_test_keyboard(struct polaris_server *s);
void lock_on_locker_exit(struct polaris_server *s, pid_t pid, int status);

/* nightlight.c */
void nightlight_init(struct polaris_server *s);
void nightlight_apply(struct polaris_server *s);
void nightlight_update_geometry(struct polaris_server *s);
bool nightlight_capture_hide(struct polaris_server *s);
void nightlight_capture_restore(struct polaris_server *s, bool hidden);

/* look.c */
void server_look_init(struct polaris_server *s);
void server_look_reload(struct polaris_server *s);
void server_look_layout(struct polaris_server *s);
void server_look_fini(struct polaris_server *s);

/* output.c */
void server_handle_new_output(struct wl_listener *listener, void *data);
struct wlr_box server_output_box(struct polaris_server *s, struct wlr_output *out);
struct wlr_box server_work_area(struct polaris_server *s, struct wlr_output *out);
struct wlr_box server_overlay_area(struct polaris_server *s, struct wlr_output *out);
struct wlr_output *server_output_for_box(struct polaris_server *s, const struct wlr_box *box);
struct polaris_output *server_primary_output(struct polaris_server *s);
struct polaris_output *server_output_of(struct polaris_server *s, struct wlr_output *out);
void server_update_bg(struct polaris_server *s);
void server_output_configure(struct polaris_output *output);
void server_output_apply_scale(struct polaris_server *s);

/* input.c */
void server_input_init(struct polaris_server *s);
void server_cursor_update(struct polaris_server *s);
void server_cursor_reset(struct polaris_server *s);
bool server_mod_active(struct polaris_server *s, struct wlr_keyboard *kb);
bool server_shift_active(struct wlr_keyboard *kb);
void server_apply_keyboard_config(struct polaris_server *s);
int server_keyboard_layout_count(struct polaris_server *s);
int server_keyboard_layout_current(struct polaris_server *s);
bool server_keyboard_layout_name(struct polaris_server *s, int index, char *out, size_t cap);
bool server_keyboard_layout_set(struct polaris_server *s, int index);
bool server_keyboard_layout_next(struct polaris_server *s);
void server_apply_pointer_config(struct polaris_server *s);
void server_cursor_reload(struct polaris_server *s);
bool server_clipboard_open(struct polaris_server *s);
bool server_clipboard_toggle(struct polaris_server *s);

/* xdg.c */
void server_xdg_init(struct polaris_server *s);

/* Defer popup unconstraining until the popup's first commit (wlroots 0.20
 * asserts if schedule_configure runs before the surface is initialized). */
void server_popup_new_s(struct polaris_server *s, struct wlr_xdg_popup *popup, const struct wlr_box *root_box, struct wlr_scene_tree *parent_tree);
void server_popup_new_ex(struct polaris_server *s, struct wlr_xdg_popup *popup, const struct wlr_box *root_box, struct wlr_scene_tree *parent_tree, bool bar_owned);
void server_popup_new(struct wlr_xdg_popup *popup, const struct wlr_box *root_box,
		struct wlr_scene_tree *parent_tree);
void server_decoration_handle(struct wl_listener *listener, void *data);
bool xdg_surface_has_csd_margins(struct wlr_xdg_surface *base);

/* foreign.c */
void foreign_toplevel_map(struct polaris_toplevel *t);
void foreign_toplevel_unmap(struct polaris_toplevel *t);
void foreign_toplevel_sync(struct polaris_toplevel *t);

/* menu.c */
bool wm_menu_is_open(struct polaris_server *s);
void wm_menu_redraw(struct polaris_server *s);
void wm_menu_close(struct polaris_server *s);
void wm_menu_fini(struct polaris_server *s);
void wm_menu_open_pin(struct polaris_server *s, const char *id);
void wm_menu_open_window(struct polaris_server *s, struct polaris_toplevel *t);
void wm_menu_open_titlebar(struct polaris_server *s, struct polaris_toplevel *t);
void wm_menu_open_taskbar(struct polaris_server *s);
void wm_menu_open_tray(struct polaris_server *s, bool clock);
void wm_menu_open_sni(struct polaris_server *s);
bool wm_menu_open_tray_root(struct polaris_server *s, const char *service);
void wm_menu_tray_removed(struct polaris_server *s, const char *service);
bool wm_menu_pointer_motion(struct polaris_server *s, double lx, double ly);
bool wm_menu_pointer_button(struct polaris_server *s, double lx, double ly,
	uint32_t button, bool pressed);
bool wm_menu_key(struct polaris_server *s, uint32_t sym);

/* titlebar.c */
enum titlebar_button { TITLEBAR_BTN_MIN = 0, TITLEBAR_BTN_MAX, TITLEBAR_BTN_CLOSE };
void titlebar_update(struct polaris_toplevel *t, int w, int h);
int titlebar_height(struct polaris_server *s);
int titlebar_button_order(const struct pconfig *c, int out[3]);
void titlebar_handle_click(struct polaris_toplevel *t, double lx, double ly);

/* wm.c */
struct polaris_toplevel *wm_toplevel_create(struct polaris_server *s, struct wlr_xdg_toplevel *xdg);
const char *wm_toplevel_app_id(struct polaris_toplevel *t);
void server_xwayland_init(struct polaris_server *s);
void server_xwayland_fini(struct polaris_server *s);
void wm_toplevel_destroy(struct polaris_toplevel *t);
void wm_toplevel_map(struct polaris_toplevel *t);
void wm_toplevel_apply_opacity(struct polaris_toplevel *t);
void wm_apply_window_transparency(struct polaris_server *s);
void wm_apply_window_style(struct polaris_server *s);
void wm_window_rules_refresh(struct polaris_server *s);
void wm_toplevel_unmap(struct polaris_toplevel *t);
void wm_toplevel_commit(struct polaris_toplevel *t);
struct polaris_toplevel *wm_toplevel_at(struct polaris_server *s, double lx, double ly,
	struct wlr_surface **surface, double *sx, double *sy);
struct polaris_toplevel *server_toplevel_by_id(struct polaris_server *s, int id);
void wm_focus(struct polaris_server *s, struct polaris_toplevel *t);
void wm_focus_next(struct polaris_server *s, bool reverse);
void wm_focus_next_app(struct polaris_server *s, bool reverse);
bool wm_taskbar_activate(struct polaris_server *s, int index);
void wm_toplevel_close(struct polaris_toplevel *t);
void wm_toplevel_minimize(struct polaris_toplevel *t, bool minimize);
void wm_toplevel_set_maximized(struct polaris_toplevel *t, bool maximize);
void wm_toplevel_set_fullscreen(struct polaris_toplevel *t, bool fullscreen);
void wm_toplevel_restore(struct polaris_toplevel *t);
void wm_toplevel_snap(struct polaris_toplevel *t, int zone);
void wm_toplevel_set_floating(struct polaris_toplevel *t, bool floating);
void wm_toplevel_move_to(struct polaris_toplevel *t, int x, int y);
void wm_toplevel_resize_to(struct polaris_toplevel *t, int w, int h);
void wm_toplevel_resize_limits(const struct polaris_toplevel *t,
		int *min_w, int *min_h, int *max_w, int *max_h);
void wm_workspace_switch(struct polaris_server *s, int ws);
void wm_toplevel_move_to_workspace(struct polaris_toplevel *t, int ws);
void wm_toggle_tiling(struct polaris_server *s);
enum polaris_direction {
	POLARIS_DIR_LEFT = 0,
	POLARIS_DIR_RIGHT,
	POLARIS_DIR_UP,
	POLARIS_DIR_DOWN,
};
void wm_tiling_focus_dir(struct polaris_server *s, int dir);
bool wm_tiling_swap_dir(struct polaris_server *s, int dir);
void wm_arrange(struct polaris_server *s);
void wm_update_visibility(struct polaris_server *s);
void wm_apply_geometry(struct polaris_toplevel *t);
void wm_apply_activation(struct polaris_server *s);
void wm_update_bar(struct polaris_server *s);
void wm_bar_visibility_changed(struct polaris_server *s);
void wm_bar_reveal(struct polaris_server *s);
void wm_bar_popup_delta(struct polaris_server *s, int delta);
void wm_bar_autohide_motion(struct polaris_server *s, double lx, double ly);
bool wm_bar_mode_is_always(struct polaris_server *s);
void wm_update_launcher(struct polaris_server *s);
void wm_update_panel(struct polaris_server *s);
void wm_update_desktop(struct polaris_server *s);
void wm_configure_pending_shell(struct polaris_server *s);
void wm_focus_panel_return(struct polaris_server *s, struct polaris_toplevel *prev);
void wm_show_desktop(struct polaris_server *s, bool on);
bool server_bar_is_top(struct polaris_server *s);
int server_bar_tip_px(struct polaris_server *s);
void wm_begin_interactive(struct polaris_toplevel *t, enum cursor_mode mode, uint32_t edges);
void wm_end_interactive(struct polaris_server *s);
struct wlr_box wm_toplevel_box(struct polaris_toplevel *t);
bool wm_bar_start_rect(struct polaris_server *s, struct wlr_box *out);
uint32_t wm_toplevel_edges_at(struct polaris_toplevel *t, double lx, double ly);
struct polaris_toplevel *wm_toplevel_frame_at(struct polaris_server *s, double lx, double ly,
	uint32_t *edges_out);
void wm_apply_theme(struct polaris_server *s);

/* ipc.c */
bool ipc_server_start(struct polaris_server *s);
void ipc_server_stop(struct polaris_server *s);
char *ipc_status_json(struct polaris_server *s);
char *ipc_windows_text(struct polaris_server *s);
char *ipc_state_json(struct polaris_server *s);
void ipc_broadcast_snapshot(struct polaris_server *s);
void ipc_client_close(struct ipc_client *client);
bool ipc_screenshot(struct polaris_server *s, const char *path, char *err, size_t errcap);
bool ipc_screenshot_default(struct polaris_server *s, char *err, size_t errcap);
char *ipc_screenshot_default_path(void);

/* area.c */
bool screenshot_area_begin(struct polaris_server *s, const char *path, char *err,
	size_t errcap);
bool screenshot_area_active(const struct polaris_server *s);
void screenshot_area_motion(struct polaris_server *s, double x, double y);
bool screenshot_area_pointer_button(struct polaris_server *s, uint32_t button, bool pressed);
void screenshot_area_cancel(struct polaris_server *s);
void screenshot_area_fini(struct polaris_server *s);

/* confirm.c */
void confirm_fini(struct polaris_server *s);
bool confirm_active(const struct polaris_server *s);
bool power_confirm_active(const struct polaris_server *s);
bool power_confirm_start(struct polaris_server *s, const char *action,
	char *err, size_t errcap);
bool confirm_start(struct polaris_server *s, int timeout_ms, int argc, char **argv,
	char *err, size_t errcap);
bool confirm_keep(struct polaris_server *s);
bool confirm_revert(struct polaris_server *s);
void confirm_redraw(struct polaris_server *s);
bool confirm_pointer_motion(struct polaris_server *s, double lx, double ly);
bool confirm_pointer_button(struct polaris_server *s, double lx, double ly,
	uint32_t button, bool pressed);
bool confirm_handle_key(struct polaris_server *s, uint32_t sym, bool pressed);
void confirm_status_line(struct polaris_server *s, char *out, size_t cap);
void confirm_append_state_json(struct polaris_server *s, struct strbuf *sb);

/* osd.c */
void osd_init(struct polaris_server *s);
void osd_fini(struct polaris_server *s);
void osd_apply_config(struct polaris_server *s);
void osd_append_state_json(struct polaris_server *s, struct strbuf *sb);
bool osd_handle_media_key(struct polaris_server *s, uint32_t keysym);
void osd_show_volume(struct polaris_server *s, int pct, bool muted);
void osd_show_brightness(struct polaris_server *s, int pct);
/* Asynchronous (never block the event loop): queue a volume change and let
 * the event-loop child watcher talk to wpctl/pactl. */
void osd_volume_request_step(struct polaris_server *s, int delta);
void osd_volume_request_set(struct polaris_server *s, int percent);
void osd_volume_request_mute(struct polaris_server *s);
bool osd_brightness_step(struct polaris_server *s, int delta);
bool osd_brightness_set(struct polaris_server *s, int percent);

/* state.c */
bool server_state_write(struct polaris_server *s, const char *json);
char *server_state_path(void);

#endif
