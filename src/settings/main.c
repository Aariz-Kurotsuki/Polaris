#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "ipc.h"
#include "icons.h"
#include "desktop.h"

#include <ctype.h>
#include <dirent.h>
#include <math.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>
#include <xkbcommon/xkbcommon.h>
#include <xkbcommon/xkbcommon-compose.h>

#define S_MAX_PELLETS 10
#define S_MAX_BINDS 23
#define S_MAX_RESULTS 48
#define S_MAX_VROWS 64
#define S_SEARCH_LEN 96
#define S_NPRESETS 2
#define S_PI 3.14159265358979323846
#define S_NCARDS (S_NPRESETS + 1) /* presets followed by "Custom" */

enum skind { K_FLOAT, K_INT, K_BOOL, K_ENUM, K_TEXT, K_KEYBIND, K_POWER, K_IPC, K_APP };

struct srow {
	const char *label;
	const char *key;
	enum skind kind;
	double min, max, step;
	const char *const *enums;
	int nenums;
};

struct spage {
	const char *name;
	const char *alias; /* optional alternate name for --section */
	const char *subtitle;
	const struct srow *rows;
	int nrows;
};

enum page_id {
	PG_DESKTOP = 0, PG_BAR, PG_WINDOWS, PG_TILING, PG_RULES, PG_APPEARANCE,
	PG_DISPLAY, PG_INPUT, PG_KEYBINDS, PG_APPS, PG_SERVICES, PG_EXTRAS,
	PG_NIGHT, PG_SYSTEM, PG_COUNT
};

static const char *const enum_barpos[] = { "bottom", "top", "left", "right" };
static const char *const enum_baralign[] = { "center", "left", "right" };
static const char *const enum_modifier[] = { "auto", "super", "alt" };
static const char *const enum_xwayland[] = { "auto", "off" };
static const char *const enum_lid[] = { "ignore", "suspend", "lock" };
static const char *const enum_night[] = { "off", "on", "auto" };
static const char *const enum_theme[] = { "white", "black", "system" };
static const char *const enum_accel[] = { "adaptive", "flat" };
static const char *const enum_taskbar_style[] = { "modern", "classic" };
static const char *const enum_focus[] = { "click", "follow" };
static const char *const enum_tiling_layout[] = { "dwindle", "master-stack", "columns", "grid" };
static const char *const enum_placement[] = { "smart", "center" };
static const char *const enum_focus_stealing[] = { "off", "low", "high" };
static const char *const enum_fit[] = { "cover", "contain", "stretch", "center", "tile" };
static const char *const enum_blur_mode[] = { "cached", "live", "hybrid" };
static const char *const enum_start_menu[] = { "auto", "nova", "orbit" };
static const char *const enum_notif_pos[] = { "top-right", "top-left", "bottom-right", "bottom-left" };
static const char *const enum_notif_style[] = { "card", "compact" };
static const char *const enum_notif_urgency[] = { "all", "normal", "critical" };
#define S_TCARDS 3
static const char *const theme_card_ids[S_TCARDS] = { "white", "black", "system" };
static const char *const theme_card_labels[S_TCARDS] = { "White", "Black", "System (default)" };

static const struct srow rows_desktop[] = {
	{ "Tiling by default", "tiling", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Window gaps", "gaps", K_INT, 0, 64, 2, NULL, 0 },
	{ "Desktop icons", "desktop_icons", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Desktop icon size", "desktop_icon_size", K_INT, 24, 128, 4, NULL, 0 },
	{ "Auto-arrange desktop icons", "desktop_auto_arrange", K_BOOL, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_bar[] = {
	{ "Floating bar", "bar_floating", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Bar position", "bar_position", K_ENUM, 0, 0, 1, enum_barpos, 4 },
	{ "Bar height", "bar_height", K_INT, 16, 96, 2, NULL, 0 },
	{ "Bar length (0 = full)", "bar_length", K_INT, 0, 2000, 20, NULL, 0 },
	{ "Bar alignment", "bar_alignment", K_ENUM, 0, 0, 1, enum_baralign, 3 },
	{ "Bar margin", "bar_margin", K_INT, 0, 64, 1, NULL, 0 },
	{ "Bar corner radius", "bar_radius", K_INT, 0, 64, 1, NULL, 0 },
	{ "Bar opacity", "bar_opacity", K_INT, 0, 100, 5, NULL, 0 },
	{ "Bar blur", "bar_blur", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Auto-hide bar", "bar_autohide", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Icon size (0 = auto)", "bar_icon_size", K_INT, 0, 96, 2, NULL, 0 },
	{ "Icon spacing", "bar_spacing", K_INT, 0, 32, 1, NULL, 0 },
	{ "Show app labels", "bar_labels", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Group windows by app", "bar_grouping", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Bar on every screen", "bar_per_screen", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Taskbar style", "taskbar_style", K_ENUM, 0, 0, 1, enum_taskbar_style, 2 },
	{ "Arrangement (left:..;center:..;right:..)", "bar_arrangement", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Show Start", "bar_show_start", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show Show desktop", "bar_show_showdesk", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show app icons", "bar_show_apps", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show clock", "bar_show_clock", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show volume icon", "bar_show_tray_volume", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show network icon", "bar_show_tray_network", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show battery icon", "bar_show_tray_battery", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show notifications", "bar_show_notifications", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show constellation widget", "bar_show_mesh", K_BOOL, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_windows[] = {
	{ "Show title bar", "window_titlebar", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Button order (min,max,close)", "window_button_order", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Corner radius", "window_radius", K_INT, 0, 32, 1, NULL, 0 },
	{ "Window shadows", "window_shadows", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Window borders", "window_borders", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Window transparency", "window_transparency", K_INT, 0, 80, 5, NULL, 0 },
	{ "Animation speed (ms)", "window_animation_ms", K_INT, 0, 1000, 25, NULL, 0 },
	{ "Focus behaviour", "focus_policy", K_ENUM, 0, 0, 1, enum_focus, 2 },
	{ "Focus new windows", "focus_new_windows", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Focus stealing prevention", "focus_stealing", K_ENUM, 0, 0, 1, enum_focus_stealing, 3 },
	{ "Focus rise delay (ms)", "focus_rise_delay_ms", K_INT, 0, 2000, 50, NULL, 0 },
};
static const struct srow rows_tiling[] = {
	{ "Tiling by default", "tiling", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Tiling layout", "tiling_layout", K_ENUM, 0, 0, 1, enum_tiling_layout, 4 },
	{ "Master column size (%)", "tiling_master_size", K_INT, 25, 75, 5, NULL, 0 },
	{ "Window gaps", "gaps", K_INT, 0, 64, 2, NULL, 0 },
	{ "Window borders", "window_borders", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "New window placement", "new_window_placement", K_ENUM, 0, 0, 1, enum_placement, 2 },
};
static const struct srow rows_rules[] = {
	{ "Window rules", "window_rules", K_TEXT, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_appearance[] = {
	/* Rows 0-1 are drawn as theme cards and palette pellets; the rest are
	 * ordinary settings rows starting at row_base 2. */
	{ "Theme", "theme", K_ENUM, 0, 0, 1, enum_theme, 3 },
	{ "Palette", "palette", K_ENUM, 0, 0, 1, NULL, 0 },
	{ "UI scale", "ui_scale", K_FLOAT, 0.75, 2.0, 0.05, NULL, 0 },
	{ "Font", "font", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Wallpaper path", "wallpaper", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Choose wallpaper...", "wallpaper-picker", K_IPC, 0, 0, 0, NULL, 0 },
	{ "Wallpaper fit", "wallpaper_fit", K_ENUM, 0, 0, 1, enum_fit, 5 },
	{ "Glass effects", "glass", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Glass strength", "glass_strength", K_INT, 0, 100, 5, NULL, 0 },
	{ "Blur mode", "blur_mode", K_ENUM, 0, 0, 1, enum_blur_mode, 3 },
	{ "Blur passes", "blur_passes", K_INT, 1, 6, 1, NULL, 0 },
	{ "Blur radius", "blur_radius", K_INT, 1, 32, 1, NULL, 0 },
	{ "Log frame timings", "frame_log", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Animations", "animations", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Start icon (path or icon name)", "app_icon", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Icon theme (empty = auto)", "icon_theme", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Cursor theme (empty = system)", "cursor_theme", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Cursor size", "cursor_size", K_INT, 16, 64, 2, NULL, 0 },
	{ "Accent colour (empty = palette)", "accent_color", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Menu corner radius", "menu_radius", K_INT, 0, 24, 1, NULL, 0 },
	{ "Menu opacity", "menu_opacity", K_INT, 30, 100, 5, NULL, 0 },
};
static const struct srow rows_display[] = {
	{ "Output scale", "output_scale", K_FLOAT, 0.5, 4.0, 0.25, NULL, 0 },
	{ "XWayland", "xwayland", K_ENUM, 0, 0, 1, enum_xwayland, 2 },
	{ "Modifier key", "modifier", K_ENUM, 0, 0, 1, enum_modifier, 3 },
};
static const struct srow rows_input[] = {
	{ "Pointer speed", "pointer_speed", K_FLOAT, -1.0, 1.0, 0.1, NULL, 0 },
	{ "Pointer acceleration", "pointer_accel", K_ENUM, 0, 0, 1, enum_accel, 2 },
	{ "Mouse natural scroll", "mouse_natural_scroll", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Scroll factor", "scroll_factor", K_FLOAT, 0.25, 2.0, 0.05, NULL, 0 },
	{ "Touchpad natural scroll", "touchpad_natural_scroll", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Touchpad tap to click", "touchpad_tap_to_click", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Touchpad tap and drag", "touchpad_tap_drag", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Touchpad disable while typing", "touchpad_dwt", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Keyboard layout", "keyboard_layout", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Key repeat rate", "keyboard_repeat_rate", K_INT, 1, 100, 1, NULL, 0 },
	{ "Key repeat delay", "keyboard_repeat_delay", K_INT, 100, 5000, 50, NULL, 0 },
};
static const struct srow rows_keybinds[] = {
	{ "Terminal", "terminal", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Launcher", "launcher", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Close window", "close", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Toggle tiling", "tiling", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Fullscreen", "fullscreen", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Reload config", "reload", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Quit Polaris", "quit", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Lock screen", "lock", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Screenshot", "screenshot", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Screenshot area", "screenshot-area", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Clipboard history", "clipboard", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Next keyboard layout", "keyboard-layout", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Workspace overview", "overview", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Snap layout picker", "snap-picker", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Focus left", "focus-left", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Focus right", "focus-right", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Focus up", "focus-up", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Focus down", "focus-down", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Swap left", "swap-left", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Swap right", "swap-right", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Swap up", "swap-up", K_KEYBIND, 0, 0, 0, NULL, 0 },
	{ "Swap down", "swap-down", K_KEYBIND, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_apps[] = {
	{ "Pinned apps (CSV ids)", "pinned", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Autostart (cmd; cmd)", "autostart", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Terminal command", "terminal", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "Default browser", "default_browser", K_APP, 0, 0, 0, NULL, 0 },
	{ "Default file manager", "default_file_manager", K_APP, 0, 0, 0, NULL, 0 },
	{ "Default editor", "default_editor", K_APP, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_services[] = {
	{ "Do not disturb", "notifications_dnd", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Notification timeout (s)", "notifications_timeout", K_INT, 0, 60, 1, NULL, 0 },
	{ "Notification position", "notifications_position", K_ENUM, 0, 0, 1, enum_notif_pos, 4 },
	{ "Notification style", "notifications_style", K_ENUM, 0, 0, 1, enum_notif_style, 2 },
	{ "Show by urgency", "notifications_urgency", K_ENUM, 0, 0, 1, enum_notif_urgency, 3 },
	{ "Notification opacity", "notifications_opacity", K_INT, 30, 100, 5, NULL, 0 },
	{ "Notification width (0 = auto)", "notifications_width", K_INT, 0, 560, 16, NULL, 0 },
	{ "Notification corner radius", "notifications_radius", K_INT, 0, 32, 2, NULL, 0 },
	{ "Notification shadow", "notifications_shadow", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Volume/brightness OSD", "osd", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "OSD opacity", "osd_opacity", K_INT, 30, 100, 5, NULL, 0 },
	{ "OSD corner radius", "osd_radius", K_INT, 0, 32, 2, NULL, 0 },
	{ "Clear notifications", "notifications-clear", K_IPC, 0, 0, 0, NULL, 0 },
	{ "Clipboard button in Quick Settings", "quicksettings_clipboard", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Show clipboard history", "clipboard-view", K_IPC, 0, 0, 0, NULL, 0 },
	{ "Clear clipboard history", "clipboard-clear", K_IPC, 0, 0, 0, NULL, 0 },
	{ "Take screenshot", "screenshot", K_IPC, 0, 0, 0, NULL, 0 },
	{ "Screenshot area", "screenshot-area", K_IPC, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_night[] = {
	{ "Night light", "night_light", K_ENUM, 0, 0, 1, enum_night, 3 },
	{ "Temperature (K)", "night_light_temp", K_INT, 1500, 6500, 100, NULL, 0 },
	{ "From (HH:MM)", "night_light_from", K_TEXT, 0, 0, 0, NULL, 0 },
	{ "To (HH:MM)", "night_light_to", K_TEXT, 0, 0, 0, NULL, 0 },
};
static const struct srow rows_system[] = {
	{ "Idle timeout (seconds)", "idle_timeout", K_INT, 0, 3600, 30, NULL, 0 },
	{ "Lock screen", "lock_enabled", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Lid action", "lid_action", K_ENUM, 0, 0, 1, enum_lid, 3 },
	{ "Log out", "logout", K_POWER, 0, 0, 0, NULL, 0 },
	{ "Suspend", "suspend", K_POWER, 0, 0, 0, NULL, 0 },
	{ "Reboot", "reboot", K_POWER, 0, 0, 0, NULL, 0 },
	{ "Power off", "poweroff", K_POWER, 0, 0, 0, NULL, 0 },
};

static const struct srow rows_extras[] = {
	{ "Alt+Tab window previews", "alt_tab_previews", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Snap layout picker", "snap_layout_picker", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Workspace overview", "workspace_overview", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Bar workspace switcher", "workspace_switcher", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Hot corners", "hot_corners", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Touchpad gestures", "touchpad_gestures", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Restore session on login", "session_restore", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Calculator in launcher", "launcher_calculator", K_BOOL, 0, 0, 0, NULL, 0 },
	{ "Start menu style", "start_menu_style", K_ENUM, 0, 0, 1, enum_start_menu, 3 },
};

#define S_NROWS(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const struct spage pages[PG_COUNT] = {
	[PG_DESKTOP] = { "Desktop", NULL, "Desktop layout and your own bar and window options",
		rows_desktop, S_NROWS(rows_desktop) },
	[PG_BAR] = { "Bar", "Taskbar", "Bar shape, items, arrangement and visibility",
		rows_bar, S_NROWS(rows_bar) },
	[PG_WINDOWS] = { "Windows", NULL, "Title bar, buttons, corners, shadows, placement and focus",
		rows_windows, S_NROWS(rows_windows) },
	[PG_TILING] = { "Tiled windows", "Tiling",
		"Tiling layout, master size, gaps, borders and new-window placement",
		rows_tiling, S_NROWS(rows_tiling) },
	[PG_RULES] = { "Window rules", "Rules",
		"Per-window rules: app_id/title/role matches, float, tile, maximize, focus, opacity, transparency, blur, workspace and geometry",
		rows_rules, S_NROWS(rows_rules) },
	[PG_APPEARANCE] = { "Personalization", "Appearance",
		"Theme, glass, transparency, scale, font and wallpaper",
		rows_appearance, S_NROWS(rows_appearance) },
	[PG_DISPLAY] = { "Display", NULL, "Outputs and compatibility",
		rows_display, S_NROWS(rows_display) },
	[PG_INPUT] = { "Input", NULL, "Pointer, touchpad, keyboard and layouts",
		rows_input, S_NROWS(rows_input) },
	[PG_KEYBINDS] = { "Keybinds", NULL, "Shortcuts inside Polaris (Super, or Alt when nested)",
		rows_keybinds, S_NROWS(rows_keybinds) },
	[PG_APPS] = { "Apps", NULL, "Pinned apps, autostart and default applications",
		rows_apps, S_NROWS(rows_apps) },
	[PG_SERVICES] = { "Services", "Notifications", "Notifications, volume/brightness OSD, clipboard history and screenshots",
		rows_services, S_NROWS(rows_services) },
	[PG_EXTRAS] = { "Extras", NULL,
		"Optional helpers; each costs nothing while closed",
		rows_extras, S_NROWS(rows_extras) },
	[PG_NIGHT] = { "Night light", "night-light", "Warm screen colour, manually or on a schedule",
		rows_night, S_NROWS(rows_night) },
	[PG_SYSTEM] = { "System", NULL, "Idle, lid and power actions",
		rows_system, S_NROWS(rows_system) },
};

static const char *const bind_actions[S_MAX_BINDS] = {
	"terminal", "launcher", "close", "tiling", "fullscreen", "reload", "quit",
	"lock", "screenshot", "screenshot-area", "clipboard", "keyboard-layout",
	"overview", "snap-picker", "focus-left", "focus-right", "focus-up",
	"focus-down", "swap-left", "swap-right", "swap-up", "swap-down", NULL
};
static const char *const bind_defaults[S_MAX_BINDS] = {
	"Return", "d", "q", "t", "f", "Shift+r", "Shift+e", "Shift+l", "Print", "Shift+Print", "v", "space",
	"o", "p", "Left", "Right", "Up", "Down", "Shift+Left", "Shift+Right",
	"Shift+Up", "Shift+Down", NULL
};

/* Desktop layout presets; each one is a bundle of existing config keys. */
struct layout_preset {
	const char *name;
	const char *bar_position;
	const char *bar_alignment;
	int bar_height;
	int gaps;
	bool tiling;
	bool floating;
	const char *arrangement;
};

static const struct layout_preset presets[S_NPRESETS] = {
	{ "Nova", "bottom", "center", 45, 6, false, true,
	  "left:start,showdesk,apps;center:workspaces;right:tray,notifications,mesh,clock" },
	{ "Orbit", "top", "center", 34, 8, true, false,
	  "left:start,showdesk;center:apps,workspaces;right:tray,notifications,mesh,clock" },
};

struct sresult {
	int page;
	int row;
};

struct settings_state {
	struct pui_app *app;
	struct pui_icon_cache *icons;
	struct pconfig config;
	struct ptheme theme;

	int page;
	int selected;
	int scroll_top;
	int hover;        /* hovered row index in the current page, or -1 */
	int hover_page;   /* hovered sidebar page, or -1 */
	int hover_card;   /* hovered layout card, or -1 */
	int hover_result; /* hovered search result, or -1 */
	int hover_tcard;  /* hovered Appearance theme card, or -1 */
	int hover_pellet; /* hovered Appearance palette pellet, or -1 */
	bool hover_search;

	/* Search */
	bool search_focus;
	char search[S_SEARCH_LEN];
	int search_sel;
	struct sresult results[S_MAX_RESULTS];
	int nresults;

	/* Rows currently shown on this page (absolute page row indices), filtered
	 * by Normal / Advanced mode. Parallel to the draw, key and pointer paths. */
	int vis_map[S_MAX_VROWS];
	int n_vis_rows;
	int row_base;

	/* Normal / Advanced segmented toggle from the last draw */
	double mode_x, mode_y, mode_w, mode_h;
	int hover_mode; /* 0 none, 1 Normal, 2 Advanced */

	/* Status message shown in the footer */
	char message[160];
	char message_kind[16];

	/* Editable values */
	char editing_key[64];
	char edit_buf[1024];
	char capturing_action[32];
	char confirm_action[32];

	/* Key bindings, parallel to bind_actions */
	char binds[S_MAX_BINDS][64];

	/* Palette pellet discovery: default, built-in presets, user theme files */
	char pellets[S_MAX_PELLETS][64];
	const char *pellet_ptrs[S_MAX_PELLETS];
	int npellets;

	/* Appearance hit-test geometry from the last draw */
	double tcard_y, tcard_h, tcard_w;
	double tcard_x[S_TCARDS];
	double pellet_rect_x[S_MAX_PELLETS], pellet_rect_y[S_MAX_PELLETS];
	double pellet_rect_w[S_MAX_PELLETS], pellet_rect_h[S_MAX_PELLETS];

	/* Live night-light status line, refreshed on page entry and after changes */
	char night_status[160];

	/* Display apply / "Keep these changes?" session. Edits are staged in
	 * st->config; display_backup is the last kept config used by Revert. */
	struct pconfig display_backup;
	bool display_dirty;
	bool display_armed;
	bool display_remote; /* compositor owns the active confirmation session */
	int64_t display_deadline_ms;
	int display_remaining;
	double disp_banner_y, disp_banner_h;
	double disp_btn_primary_x, disp_btn_primary_y;
	double disp_btn_primary_w, disp_btn_primary_h;
	double disp_btn_revert_x, disp_btn_revert_y;
	double disp_btn_revert_w, disp_btn_revert_h;
	int hover_disp_btn; /* 0 none, 1 Apply/Keep, 2 Revert */

	/* Numeric presets drawn in the footer for the selected numeric row */
	char preset_key[64];
	char preset_vals[4][24];
	double preset_rect_x[4], preset_rect_y[4], preset_rect_w[4], preset_rect_h[4];
	int npresets_shown;
	int hover_preset;

	/* Default-app picker overlay (desktop list loaded only while open) */
	bool app_picker_open;
	char app_picker_key[32];
	int app_picker_sel;
	int app_picker_scroll;
	int app_picker_vis;
	int hover_picker;
	double picker_x, picker_y, picker_w, picker_h, picker_row_h;
	struct desktop_list *picker_list;

	/* Layout from the last draw, used for pointer hit testing */
	double side_w;
	double content_x, content_w;
	double search_x, search_y, search_w, search_h;
	double pages_y, page_item_h;
	double rows_y, rows_h, row_h;
	int vis_rows;
	double card_y, card_h, card_w;
	double card_x[S_NCARDS];
};

/* Advanced-only settings, hidden while the Normal/Advanced switch is on Normal.
 * Everything not listed here is a common setting and stays visible in Normal. */
static bool row_is_advanced(const char *key) {
	static const char *const advanced[] = {
		/* Desktop */
		"desktop_icon_size", "desktop_auto_arrange",
		/* Bar */
		"bar_length", "bar_alignment", "bar_margin", "bar_radius", "bar_opacity",
		"bar_blur", "bar_autohide", "bar_icon_size", "bar_spacing", "bar_grouping",
		"bar_per_screen", "taskbar_style", "bar_arrangement",
		/* Windows */
		"window_button_order", "window_transparency",
		"window_animation_ms", "focus_policy",
		/* Appearance */
		"font", "wallpaper", "glass_strength", "animations",
		"blur_mode", "blur_passes", "blur_radius", "frame_log",
		/* Notification and OSD appearance */
		"notifications_opacity", "notifications_width", "notifications_radius",
		"notifications_shadow", "osd", "osd_opacity", "osd_radius",
		NULL
	};
	if (!key)
		return false;
	for (int i = 0; advanced[i]; i++)
		if (strcmp(key, advanced[i]) == 0)
			return true;
	return false;
}

static int settings_row_base(int page) {
	return page == PG_APPEARANCE ? 2 : 0;
}

/* Fills out[] with the absolute row indices visible on page in the current mode.
 * Returns the number written. */
static int collect_visible_rows(const struct settings_state *st, int page,
		int *out, int cap) {
	if (page < 0 || page >= PG_COUNT || cap <= 0)
		return 0;
	const struct spage *pg = &pages[page];
	int base = settings_row_base(page);
	int n = 0;
	for (int i = base; i < pg->nrows && n < cap; i++) {
		if (!st->config.settings_advanced && row_is_advanced(pg->rows[i].key))
			continue;
		out[n++] = i;
	}
	return n;
}

static void rebuild_visible_rows(struct settings_state *st) {
	if (!st)
		return;
	st->row_base = settings_row_base(st->page);
	st->n_vis_rows = collect_visible_rows(st, st->page, st->vis_map, S_MAX_VROWS);
}

/* Position of absolute row idx in the visible map, or -1 when hidden. */
static int visible_pos(const struct settings_state *st, int idx) {
	for (int i = 0; i < st->n_vis_rows; i++)
		if (st->vis_map[i] == idx)
			return i;
	return -1;
}

/* Rebuilds the visible map and moves selection off a row that the current mode
 * hides. On Personalization rows 0/1 are the theme/palette cards, not list rows,
 * so keeping selection there is valid. */
static void sync_visible_selection(struct settings_state *st) {
	if (!st)
		return;
	rebuild_visible_rows(st);
	if (st->n_vis_rows <= 0) {
		st->selected = 0;
		st->scroll_top = 0;
		return;
	}
	if (visible_pos(st, st->selected) >= 0)
		return;
	if (st->page == PG_APPEARANCE && (st->selected == 0 || st->selected == 1))
		return;
	st->selected = st->vis_map[0];
	st->scroll_top = 0;
}

/* 0 = outside toggle, 1 = Normal, 2 = Advanced. */
static int mode_hit(const struct settings_state *st, double x, double y) {
	if (st->mode_w <= 0 || st->mode_h <= 0)
		return 0;
	if (x < st->mode_x || x > st->mode_x + st->mode_w ||
	    y < st->mode_y || y > st->mode_y + st->mode_h)
		return 0;
	return x < st->mode_x + st->mode_w / 2.0 ? 1 : 2;
}

static double ui_scale(const struct settings_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75) sc = 0.75;
	if (sc > 2.0) sc = 2.0;
	return sc;
}

static char *config_path(void) {
	char *dir = polaris_config_dir();
	char *p = dir ? path_join(dir, "config") : NULL;
	free(dir);
	return p;
}

static int action_index(const char *name) {
	for (int i = 0; bind_actions[i]; i++)
		if (strcmp(bind_actions[i], name) == 0)
			return i;
	return -1;
}

static void binds_init(struct settings_state *st) {
	for (int i = 0; i < S_MAX_BINDS && bind_actions[i]; i++)
		snprintf(st->binds[i], sizeof(st->binds[i]), "%s", bind_defaults[i]);
	if (!st->config.keybinds[0])
		return;
	char *copy = xstrdup(st->config.keybinds);
	char *save = NULL;
	for (char *part = strtok_r(copy, ";", &save); part; part = strtok_r(NULL, ";", &save)) {
		char *eq = strchr(part, '=');
		if (!eq)
			continue;
		*eq = 0;
		char *name = trim_inplace(part);
		char *val = trim_inplace(eq + 1);
		int idx = action_index(name);
		if (idx >= 0 && *val)
			snprintf(st->binds[idx], sizeof(st->binds[idx]), "%s", val);
	}
	free(copy);
}

static void binds_serialize(const struct settings_state *st, char *out, size_t cap) {
	out[0] = 0;
	size_t used = 0;
	for (int i = 0; i < S_MAX_BINDS && bind_actions[i]; i++) {
		int n = snprintf(out + used, cap > used ? cap - used : 0, "%s%s=%s",
			i > 0 ? ";" : "", bind_actions[i], st->binds[i]);
		if (n < 0 || (size_t)n >= (cap > used ? cap - used : 0)) {
			/* Truncate safely at the previous entry. */
			if (used > 0 && used < cap)
				out[used > 0 ? used - 1 : 0] = 0;
			break;
		}
		used += (size_t)n;
	}
}

static bool pellet_is_builtin(const char *name) {
	int n = ptheme_palette_count();
	for (int i = 0; i < n; i++) {
		const char *pn = ptheme_palette_name(i);
		if (pn && strcasecmp(pn, name) == 0)
			return true;
	}
	return false;
}

static int pellet_name_cmp(const void *a, const void *b) {
	return strcmp((const char *)a, (const char *)b);
}

/* Pellets: "default", built-in palette presets, then user theme files from
 * $XDG_CONFIG_HOME/polaris/themes/ sorted by name (capped at S_MAX_PELLETS). */
static void pellets_discover(struct settings_state *st) {
	st->npellets = 0;
	int nb = ptheme_palette_count();
	for (int i = 0; i < nb && st->npellets < S_MAX_PELLETS; i++) {
		const char *pn = ptheme_palette_name(i);
		if (pn && *pn)
			snprintf(st->pellets[st->npellets++], sizeof(st->pellets[0]), "%s", pn);
	}
	char *dir = polaris_config_dir();
	char *tdir = dir ? path_join(dir, "themes") : NULL;
	free(dir);
	char extra[S_MAX_PELLETS][64];
	int nextra = 0;
	DIR *d = tdir ? opendir(tdir) : NULL;
	if (d) {
		struct dirent *de;
		while ((de = readdir(d)) != NULL && nextra < S_MAX_PELLETS) {
			const char *n = de->d_name;
			if (!n || !*n || n[0] == '.')
				continue;
			if (pellet_is_builtin(n))
				continue;
			if (strcasecmp(n, "white") == 0 || strcasecmp(n, "black") == 0 ||
			    strcasecmp(n, "system") == 0)
				continue;
			char *full = path_join(tdir, n);
			struct stat sb;
			bool reg = full && stat(full, &sb) == 0 && S_ISREG(sb.st_mode);
			free(full);
			if (!reg)
				continue;
			snprintf(extra[nextra++], sizeof(extra[0]), "%.63s", n);
		}
		closedir(d);
	}
	free(tdir);
	if (nextra > 1)
		qsort(extra, (size_t)nextra, sizeof(extra[0]), pellet_name_cmp);
	for (int i = 0; i < nextra && st->npellets < S_MAX_PELLETS; i++)
		snprintf(st->pellets[st->npellets++], sizeof(st->pellets[0]), "%.63s", extra[i]);
	for (int i = 0; i < st->npellets; i++)
		st->pellet_ptrs[i] = st->pellets[i];
}

static void pellet_label(const char *name, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	int n = ptheme_palette_count();
	for (int i = 0; i < n; i++) {
		const char *pn = ptheme_palette_name(i);
		if (pn && strcasecmp(pn, name) == 0) {
			snprintf(out, cap, "%s", ptheme_palette_label(i));
			return;
		}
	}
	snprintf(out, cap, "%s", name ? name : "");
}

/* Colours for a pellet preview: built-in palette (light/dark) or a user file. */
static void pellet_preview(const struct settings_state *st, const char *name,
		struct ptheme *p) {
	bool dark = ptheme_config_dark(&st->config);
	if (ptheme_palette_apply(p, name, dark))
		return;
	char *dir = polaris_config_dir();
	char *tdir = dir ? path_join(dir, "themes") : NULL;
	char *file = tdir ? path_join(tdir, name) : NULL;
	bool ok = file && ptheme_load_file(p, file);
	free(file);
	free(tdir);
	free(dir);
	if (!ok)
		ptheme_defaults(p);
}

static const char *const *row_enums(struct settings_state *st, const struct srow *row, int *n) {
	if (strcmp(row->key, "palette") == 0) {
		*n = st->npellets;
		return st->pellet_ptrs;
	}
	*n = row->nenums;
	return row->enums;
}

static void app_picker_close(struct settings_state *st);

static void set_message(struct settings_state *st, const char *kind, const char *fmt, ...) {
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(st->message, sizeof(st->message), fmt, ap);
	va_end(ap);
	snprintf(st->message_kind, sizeof(st->message_kind), "%s", kind);
}

/* ------------------------------------------------------------ compositor IPC */

/* Sends one command and collects the reply lines before "ok". Returns true when the
 * compositor answered ok. Never blocks forever: the socket has a short timeout via
 * ipc_connect() and the server always terminates a reply with ok or err. */
static bool ipc_query(const char *cmd, char *out, size_t cap) {
	if (out && cap > 0)
		out[0] = 0;
	if (!cmd || !*cmd)
		return false;
	int fd = ipc_connect();
	if (fd < 0)
		return false;
	if (!ipc_send_line(fd, "%s", cmd)) {
		close(fd);
		return false;
	}
	struct ipc_reader r;
	ipc_reader_init(&r, fd);
	char line[2048];
	size_t used = 0;
	bool ok = false;
	for (;;) {
		int n = ipc_reader_line(&r, line, sizeof(line));
		if (n < 0)
			break;
		if (strcmp(line, "ok") == 0) {
			ok = true;
			break;
		}
		if (strncmp(line, "err", 3) == 0 && (line[3] == 0 || line[3] == ' '))
			break;
		if (out && cap > 0 && used + 2 < cap) {
			int w = snprintf(out + used, cap - used, "%s%s", used ? "\n" : "", line);
			if (w > 0)
				used += (size_t)w;
		}
	}
	close(fd);
	return ok;
}

static void refresh_night_status(struct settings_state *st) {
	st->night_status[0] = 0;
	char buf[512];
	if (!ipc_query("night-light", buf, sizeof(buf))) {
		snprintf(st->night_status, sizeof(st->night_status),
			"Compositor not reachable. Changes are still saved to the config file.");
		return;
	}
	char *argv[12];
	int argc = ipc_split(buf, argv, 12);
	/* Reply: night-light <mode> <active|inactive> <temp>K from <from> to <to> */
	if (argc >= 8 && strcmp(argv[0], "night-light") == 0) {
		snprintf(st->night_status, sizeof(st->night_status),
			"Now: %s, %s - %s - from %s to %s", argv[1], argv[2], argv[3],
			argv[5], argv[7]);
	} else {
		snprintf(st->night_status, sizeof(st->night_status), "%.159s", buf);
	}
}

static int64_t mono_ms(void) {
	struct timespec ts;
	if (clock_gettime(CLOCK_MONOTONIC, &ts) != 0)
		return 0;
	return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* Keys on the Display page need Apply / Keep confirmation before they are
 * pushed to the compositor. */
static bool is_display_key(const char *key) {
	return key && (strcmp(key, "output_scale") == 0 ||
		strcmp(key, "xwayland") == 0 || strcmp(key, "modifier") == 0);
}

/* Applies key=value to the local config, then pushes it to a running compositor
 * (which writes the config file and reloads live). If no compositor is reachable,
 * writes the config file directly. */
static bool apply_value_now(struct settings_state *st, const char *key, const char *value) {
	struct pconfig next = st->config;
	if (!pconfig_apply_kv(&next, key, value)) {
		set_message(st, "urgent", "Invalid value for %s", key);
		pui_app_request_redraw(st->app);
		return false;
	}
	char formatted[1024];
	if (!pconfig_format_value(&next, key, formatted, sizeof(formatted))) {
		set_message(st, "urgent", "Cannot store %s", key);
		pui_app_request_redraw(st->app);
		return false;
	}
	st->config = next;
	int fd = ipc_connect();
	if (fd >= 0) {
		ipc_send_line(fd, "set-config %s %s", key, formatted);
		close(fd);
	} else {
		char *path = config_path();
		if (path) {
			pconfig_write_key(path, key, formatted);
			free(path);
		}
	}
	if (strcmp(key, "theme") == 0 || strcmp(key, "palette") == 0 ||
	    strcmp(key, "accent_color") == 0 || strcmp(key, "glass") == 0)
		ptheme_load_config(&st->theme, &st->config);
	if (strcmp(key, "icon_theme") == 0 || strcmp(key, "app_icon") == 0) {
		pui_icon_reload_theme();
		pui_icon_cache_clear(st->icons);
	}
	if (st->page == PG_NIGHT) {
		set_message(st, "ok", "%s = %s", key, formatted);
		refresh_night_status(st);
	} else {
		set_message(st, "ok", "%s = %s", key, formatted);
	}
	pui_app_request_redraw(st->app);
	return true;
}

/* Applies a value immediately, except Display keys on the Display page: those
 * are staged in st->config only and pushed together by the Apply button. */
static bool apply_value(struct settings_state *st, const char *key, const char *value) {
	if (!(is_display_key(key) && st->page == PG_DISPLAY))
		return apply_value_now(st, key, value);
	struct pconfig next = st->config;
	if (!pconfig_apply_kv(&next, key, value)) {
		set_message(st, "urgent", "Invalid value for %s", key);
		pui_app_request_redraw(st->app);
		return false;
	}
	char formatted[1024];
	if (!pconfig_format_value(&next, key, formatted, sizeof(formatted))) {
		set_message(st, "urgent", "Cannot store %s", key);
		pui_app_request_redraw(st->app);
		return false;
	}
	char cur[1024] = "";
	pconfig_format_value(&st->config, key, cur, sizeof(cur));
	if (strcmp(cur, formatted) == 0) {
		/* No-op adjustment: do not start or disturb a pending session. */
		pui_app_request_redraw(st->app);
		return true;
	}
	/* Capture the last kept config once, at the start of a pending session.
	 * Editing again while an applied change is waiting for Keep keeps both the
	 * backup (pre-Apply state) and the running countdown; the new values stay
	 * staged until Apply pushes them. */
	if (!st->display_dirty && !st->display_armed) {
		st->display_backup = st->config;
		st->display_remaining = 0;
	}
	st->display_dirty = true;
	st->config = next;
	set_message(st, "ok", "%s = %s - Apply or press Enter to try it", key, formatted);
	pui_app_request_redraw(st->app);
	return true;
}

/* Reads the compositor's display-confirmation state. Returns false when the
 * compositor is unreachable or does not support confirmation. */
static bool display_status_remote(int *active, int *remaining, char *result, size_t rcap) {
	if (active) *active = 0;
	if (remaining) *remaining = 0;
	if (result && rcap) result[0] = 0;
	char out[512];
	if (!ipc_query("confirm-status", out, sizeof(out)))
		return false;
	const char *p = strstr(out, "confirm active ");
	if (!p)
		return false;
	int a = 0, r = 0;
	char res[32] = "";
	if (sscanf(p, "confirm active %d remaining %d result %31s", &a, &r, res) < 2)
		return false;
	if (active) *active = a;
	if (remaining) *remaining = r;
	if (result && rcap) snprintf(result, rcap, "%s", res);
	return true;
}

/* Re-reads the config file into the Settings state (used after the compositor
 * keeps or reverts a remote display confirmation). */
static void reload_local_config(struct settings_state *st) {
	struct pconfig fresh;
	pconfig_defaults(&fresh);
	char *path = config_path();
	if (path) {
		pconfig_load(&fresh, path);
		free(path);
	}
	st->config = fresh;
	ptheme_load_config(&st->theme, &st->config);
}

/* Pushes the staged Display keys to the compositor and starts a 15 s Keep
 * countdown. The compositor owns the backup values and the modal overlay;
 * Settings mirrors the session and falls back to a local countdown when an
 * older compositor does not implement confirm-display. Pressing Apply/Keep
 * while armed confirms. */
static bool display_apply(struct settings_state *st) {
	if (!st->display_dirty) {
		if (!st->display_armed)
			return false;
		if (st->display_remote) {
			char out[256] = "";
			if (!ipc_query("confirm-keep", out, sizeof(out))) {
				int active = 0, rem = 0;
				char res[16] = "";
				if (display_status_remote(&active, &rem, res, sizeof(res)) && !active &&
				    strcmp(res, "kept") != 0) {
					/* Already reverted by the compositor timer. */
					reload_local_config(st);
					st->display_dirty = false;
					st->display_armed = false;
					st->display_remote = false;
					st->display_remaining = 0;
					st->display_deadline_ms = 0;
					set_message(st, "ok", "Display changes reverted");
					pui_app_request_redraw(st->app);
					return true;
				}
			}
			reload_local_config(st);
			st->display_backup = st->config;
			st->display_armed = false;
			st->display_remote = false;
			st->display_remaining = 0;
			st->display_deadline_ms = 0;
			set_message(st, "ok", "Display changes kept");
			pui_app_request_redraw(st->app);
			return true;
		}
		st->display_armed = false;
		st->display_remaining = 0;
		st->display_deadline_ms = 0;
		st->display_backup = st->config;
		set_message(st, "ok", "Display changes kept");
		pui_app_request_redraw(st->app);
		return true;
	}
	static const char *const keys[] = { "output_scale", "xwayland", "modifier" };
	char vals[3][64] = { "", "", "" };
	bool have_all = true;
	for (size_t i = 0; i < 3; i++) {
		if (!pconfig_format_value(&st->config, keys[i], vals[i], sizeof(vals[i]))) {
			have_all = false;
			break;
		}
	}
	char cmd[512] = "";
	if (have_all) {
		snprintf(cmd, sizeof(cmd),
			"confirm-display 15000 output_scale %.63s xwayland %.63s modifier %.63s",
			vals[0], vals[1], vals[2]);
		char out[512] = "";
		if (ipc_query(cmd, out, sizeof(out))) {
			int rem = 15;
			const char *p = strstr(out, "confirm active 1 remaining ");
			if (p)
				sscanf(p, "confirm active 1 remaining %d", &rem);
			if (rem < 0) rem = 0;
			st->display_dirty = false;
			st->display_armed = true;
			st->display_remote = true;
			st->display_deadline_ms = mono_ms() + (int64_t)rem * 1000;
			st->display_remaining = rem;
			set_message(st, "ok", "Display changes applied - keep them?");
			pui_app_request_redraw(st->app);
			return true;
		}
	}
	/* Fallback: no compositor confirm support (or no compositor running). */
	for (size_t i = 0; i < 3; i++) {
		if (vals[i][0])
			apply_value_now(st, keys[i], vals[i]);
	}
	st->display_dirty = false;
	st->display_armed = true;
	st->display_remote = false;
	st->display_deadline_ms = mono_ms() + 15000;
	st->display_remaining = 15;
	set_message(st, "ok", "Display changes applied - keep them?");
	pui_app_request_redraw(st->app);
	return true;
}

/* Restores the last kept Display keys (discards staged edits or reverts an
 * applied change waiting for Keep) and clears the pending session. */
static void display_revert(struct settings_state *st) {
	struct pconfig restore = st->display_backup;
	bool was_armed = st->display_armed;
	bool was_remote = st->display_remote;
	if (was_armed && was_remote) {
		char out[256] = "";
		bool ok = ipc_query("confirm-revert", out, sizeof(out));
		if (!ok) {
			int active = 0, rem = 0;
			char res[16] = "";
			if (display_status_remote(&active, &rem, res, sizeof(res)) &&
			    !active && strcmp(res, "reverted") == 0)
				ok = true;
		}
		(void)ok;
		/* The compositor wrote the old values back to the config file. */
		reload_local_config(st);
		st->display_dirty = false;
		st->display_armed = false;
		st->display_remote = false;
		st->display_remaining = 0;
		st->display_deadline_ms = 0;
		set_message(st, "ok", "Display changes reverted");
		if (st->app)
			pui_app_request_redraw(st->app);
		return;
	}
	/* Only touch the compositor/config file when an applied change actually
	 * needs to be rolled back; otherwise this merely discards local edits. */
	if (was_armed) {
		static const char *const keys[] = { "output_scale", "xwayland", "modifier" };
		for (size_t i = 0; i < sizeof(keys) / sizeof(keys[0]); i++) {
			char cur[1024] = "", want[1024] = "";
			pconfig_format_value(&st->config, keys[i], cur, sizeof(cur));
			if (!pconfig_format_value(&restore, keys[i], want, sizeof(want)))
				continue;
			if (strcmp(cur, want) != 0)
				apply_value_now(st, keys[i], want);
		}
	}
	st->config = restore;
	st->display_dirty = false;
	st->display_armed = false;
	st->display_remote = false;
	st->display_remaining = 0;
	st->display_deadline_ms = 0;
	set_message(st, "ok", was_armed ? "Display changes reverted" : "Display edits discarded");
	if (st->app)
		pui_app_request_redraw(st->app);
}

/* Mirrors the compositor's active confirmation session into Settings and
 * finishes the local session once the compositor keeps or reverts. */
static void display_poll_remote(struct settings_state *st) {
	if (!st || !st->display_armed || !st->display_remote)
		return;
	int active = 0, rem = 0;
	char res[16] = "";
	if (!display_status_remote(&active, &rem, res, sizeof(res)))
		return;
	if (active) {
		if (rem != st->display_remaining) {
			st->display_remaining = rem;
			st->display_deadline_ms = mono_ms() + (int64_t)rem * 1000;
			if (st->app)
				pui_app_request_redraw(st->app);
		}
		return;
	}
	if (strcmp(res, "kept") == 0) {
		/* Keep the local staged display edits separate from the kept file. */
		struct pconfig keep;
		pconfig_defaults(&keep);
		char *path = config_path();
		if (path) {
			pconfig_load(&keep, path);
			free(path);
		}
		st->display_backup = keep;
		st->display_armed = false;
		st->display_remote = false;
		st->display_remaining = 0;
		st->display_deadline_ms = 0;
		set_message(st, "ok", "Display changes kept");
	} else {
		reload_local_config(st);
		st->display_dirty = false;
		st->display_armed = false;
		st->display_remote = false;
		st->display_remaining = 0;
		st->display_deadline_ms = 0;
		set_message(st, "ok", "Display changes reverted");
	}
	if (st->app)
		pui_app_request_redraw(st->app);
}

static void apply_keybinds(struct settings_state *st) {
	char out[512];
	binds_serialize(st, out, sizeof(out));
	if (apply_value(st, "keybinds", out))
		set_message(st, "ok", "Key binding updated");
}

/* Which preset matches the current configuration, or S_NPRESETS for "Custom". */
static int active_layout(const struct settings_state *st) {
	for (int i = 0; i < S_NPRESETS; i++) {
		const struct layout_preset *p = &presets[i];
		if (strcmp(st->config.bar_position, p->bar_position) == 0 &&
		    strcmp(st->config.bar_alignment, p->bar_alignment) == 0 &&
		    st->config.bar_height == p->bar_height &&
		    st->config.gaps == p->gaps &&
		    st->config.tiling == p->tiling &&
		    st->config.bar_floating == p->floating &&
		    strcmp(st->config.bar_arrangement, p->arrangement) == 0)
			return i;
	}
	return S_NPRESETS;
}

static void apply_layout(struct settings_state *st, int idx) {
	if (idx < 0 || idx >= S_NCARDS)
		return;
	if (idx >= S_NPRESETS) {
		set_message(st, "ok", "Custom layout: adjust the options below");
		pui_app_request_redraw(st->app);
		return;
	}
	const struct layout_preset *p = &presets[idx];
	char num[32];
	apply_value(st, "bar_position", p->bar_position);
	apply_value(st, "bar_alignment", p->bar_alignment);
	apply_value(st, "bar_floating", p->floating ? "on" : "off");
	apply_value(st, "bar_arrangement", p->arrangement);
	snprintf(num, sizeof(num), "%d", p->bar_height);
	apply_value(st, "bar_height", num);
	snprintf(num, sizeof(num), "%d", p->gaps);
	apply_value(st, "gaps", num);
	apply_value(st, "tiling", p->tiling ? "on" : "off");
	set_message(st, "ok", "Desktop layout: %s", p->name);
	pui_app_request_redraw(st->app);
}

static void goto_page(struct settings_state *st, int page) {
	if (page < 0 || page >= PG_COUNT)
		return;
	st->page = page;
	st->selected = 0;
	st->scroll_top = 0;
	st->hover = -1;
	st->hover_card = -1;
	st->hover_result = -1;
	st->hover_tcard = -1;
	st->hover_pellet = -1;
	st->hover_disp_btn = 0;
	st->hover_preset = -1;
	st->npresets_shown = 0;
	if (st->app_picker_open)
		app_picker_close(st);
	st->editing_key[0] = 0;
	st->capturing_action[0] = 0;
	st->confirm_action[0] = 0;
	st->message[0] = 0;
	st->search[0] = 0;
	st->search_focus = false;
	st->nresults = 0;
	st->search_sel = 0;
	sync_visible_selection(st);
	if (page == PG_NIGHT)
		refresh_night_status(st);
	pui_app_request_redraw(st->app);
}

/* Power action: only reached on the second explicit activation of the same row. */
static void run_power_action(struct settings_state *st, const char *action, const char *label) {
	int fd = ipc_connect();
	if (fd < 0) {
		set_message(st, "urgent", "No compositor reachable for %s", label);
		pui_app_request_redraw(st->app);
		return;
	}
	ipc_send_line(fd, "power %s --yes", action);
	close(fd);
	set_message(st, "ok", "%s requested", label);
	pui_app_request_redraw(st->app);
}

/* One-shot service action (screenshot, clipboard, notifications...). */
static void run_service_action(struct settings_state *st, const char *cmd, const char *label) {
	int fd = ipc_connect();
	if (fd < 0) {
		set_message(st, "urgent", "No compositor reachable for %s", label);
		pui_app_request_redraw(st->app);
		return;
	}
	ipc_send_line(fd, "%s", cmd);
	close(fd);
	st->confirm_action[0] = 0;
	set_message(st, "ok", "%s requested", label);
	pui_app_request_redraw(st->app);
}

struct npreset {
	const char *key;
	const char *vals[4];
	int n;
};

static const struct npreset numeric_preset_table[] = {
	{ "gaps", { "0", "4", "8", "12" }, 4 },
	{ "tiling_master_size", { "40", "50", "60", "70" }, 4 },
	{ "cursor_size", { "16", "24", "32", "48" }, 4 },
	{ "menu_radius", { "0", "6", "9", "16" }, 4 },
	{ "menu_opacity", { "60", "84", "100" }, 3 },
	{ "window_radius", { "0", "8", "16" }, 3 },
	{ "window_animation_ms", { "0", "150", "300" }, 3 },
	{ "notifications_opacity", { "60", "84", "100" }, 3 },
	{ "osd_opacity", { "60", "84", "100" }, 3 },
	{ "glass_strength", { "25", "50", "75" }, 3 },
	{ "bar_opacity", { "60", "84", "100" }, 3 },
	{ "bar_height", { "34", "45", "56" }, 3 },
	{ NULL, { NULL }, 0 }
};

static const struct npreset *preset_for_key(const char *key) {
	if (!key)
		return NULL;
	for (int i = 0; numeric_preset_table[i].key; i++)
		if (strcmp(numeric_preset_table[i].key, key) == 0)
			return &numeric_preset_table[i];
	return NULL;
}

static const struct srow *current_row_by_key(const struct settings_state *st, const char *key) {
	if (!st || !key || st->page < 0 || st->page >= PG_COUNT)
		return NULL;
	const struct spage *pg = &pages[st->page];
	for (int i = 0; i < pg->nrows; i++)
		if (strcmp(pg->rows[i].key, key) == 0)
			return &pg->rows[i];
	return NULL;
}

static void start_numeric_edit(struct settings_state *st, const struct srow *row) {
	if (!st || !row)
		return;
	char cur[128] = "";
	pconfig_format_value(&st->config, row->key, cur, sizeof(cur));
	snprintf(st->editing_key, sizeof(st->editing_key), "%s", row->key);
	snprintf(st->edit_buf, sizeof(st->edit_buf), "%.1023s", cur);
	st->capturing_action[0] = 0;
	st->confirm_action[0] = 0;
	set_message(st, "ok", "Type a value between %.0f and %.0f. Enter saves, Esc cancels",
		row->min, row->max);
	pui_app_request_redraw(st->app);
}

static void apply_numeric_edit(struct settings_state *st, const struct srow *row,
		const char *buf) {
	if (!st || !row || !buf)
		return;
	const char *p = buf;
	while (*p == ' ' || *p == '\t')
		p++;
	char *end = NULL;
	double d = strtod(p, &end);
	if (end == p || !isfinite(d)) {
		set_message(st, "urgent", "%s needs a number", row->label);
		pui_app_request_redraw(st->app);
		return;
	}
	while (*end == ' ' || *end == '\t')
		end++;
	if (*end) {
		set_message(st, "urgent", "%s needs a number", row->label);
		pui_app_request_redraw(st->app);
		return;
	}
	if (d < row->min)
		d = row->min;
	if (d > row->max)
		d = row->max;
	char out[64];
	if (row->kind == K_INT)
		snprintf(out, sizeof(out), "%ld", lround(d));
	else
		snprintf(out, sizeof(out), "%.2f", d);
	apply_value(st, row->key, out);
}

static void app_picker_close(struct settings_state *st) {
	if (!st)
		return;
	if (st->picker_list) {
		desktop_list_free(st->picker_list);
		free(st->picker_list);
		st->picker_list = NULL;
	}
	st->app_picker_open = false;
	st->hover_picker = -1;
	st->app_picker_sel = 0;
	st->app_picker_scroll = 0;
}

static void app_picker_open(struct settings_state *st, const char *key) {
	if (!st || !key)
		return;
	app_picker_close(st);
	struct desktop_list *l = xcalloc(1, sizeof(*l));
	if (!l)
		return;
	desktop_list_load(l);
	st->picker_list = l;
	snprintf(st->app_picker_key, sizeof(st->app_picker_key), "%s", key);
	st->app_picker_open = true;
	st->app_picker_sel = 0;
	st->app_picker_scroll = 0;
	/* Preselect a matching entry when possible. */
	char cur[256] = "";
	pconfig_format_value(&st->config, key, cur, sizeof(cur));
	if (cur[0]) {
		for (int i = 0; i < l->count; i++) {
			struct desktop_entry *e = &l->items[i];
			if ((e->exec && strcmp(e->exec, cur) == 0) ||
			    (e->try_exec && strcmp(e->try_exec, cur) == 0) ||
			    (e->id && strcmp(e->id, cur) == 0)) {
				st->app_picker_sel = i + 1;
				break;
			}
		}
	}
	pui_app_request_redraw(st->app);
}

static void desktop_entry_command(const struct desktop_entry *e, char *out, size_t cap) {
	if (!out || cap == 0)
		return;
	out[0] = 0;
	if (!e)
		return;
	const char *src = (e->try_exec && e->try_exec[0]) ? e->try_exec : e->exec;
	if (!src || !*src)
		src = e->id ? e->id : "";
	size_t u = 0;
	const char *p = src;
	while (*p) {
		while (*p == ' ' || *p == '\t')
			p++;
		if (!*p)
			break;
		char tok[256];
		size_t tl = 0;
		while (*p && *p != ' ' && *p != '\t') {
			if (*p == '%' && p[1]) {
				if (p[1] == '%') {
					if (tl + 1 < sizeof(tok)) tok[tl++] = '%';
					p += 2;
					continue;
				}
				if (strchr("fFuUdDnNickvm", p[1])) {
					p += 2;
					continue;
				}
			}
			if (tl + 1 < sizeof(tok))
				tok[tl++] = *p;
			p++;
		}
		if (tl == 0)
			continue;
		if (u && u + 1 < cap)
			out[u++] = ' ';
		if (tl > cap - u - 1)
			tl = cap - u - 1;
		memcpy(out + u, tok, tl);
		u += tl;
	}
	out[u] = 0;
}

static void app_picker_choose(struct settings_state *st, int idx) {
	if (!st || !st->picker_list)
		return;
	char key[32];
	snprintf(key, sizeof(key), "%s", st->app_picker_key);
	if (idx <= 0) {
		app_picker_close(st);
		apply_value(st, key, "");
		set_message(st, "ok", "Default app: system default");
		pui_app_request_redraw(st->app);
		return;
	}
	int ei = idx - 1;
	if (ei < 0 || ei >= st->picker_list->count) {
		app_picker_close(st);
		pui_app_request_redraw(st->app);
		return;
	}
	struct desktop_entry *e = &st->picker_list->items[ei];
	char cmd[256];
	desktop_entry_command(e, cmd, sizeof(cmd));
	char name[128] = "";
	snprintf(name, sizeof(name), "%s", e->name ? e->name : e->id);
	app_picker_close(st);
	if (!cmd[0]) {
		set_message(st, "urgent", "%s has no command", name);
		pui_app_request_redraw(st->app);
		return;
	}
	apply_value(st, key, cmd);
	set_message(st, "ok", "Default app: %s", name);
	pui_app_request_redraw(st->app);
}

static void adjust_row(struct settings_state *st, int idx, int dir, bool activate) {
	if (st->page < 0 || st->page >= PG_COUNT)
		return;
	const struct spage *pg = &pages[st->page];
	if (idx < 0 || idx >= pg->nrows)
		return;
	const struct srow *row = &pg->rows[idx];
	char cur[1024] = "";
	pconfig_format_value(&st->config, row->key, cur, sizeof(cur));

	switch (row->kind) {
	case K_BOOL: {
		if (!activate && dir == 0)
			return;
		bool v = strcasecmp(cur, "on") == 0;
		apply_value(st, row->key, v ? "off" : "on");
		return;
	}
	case K_FLOAT: {
		double v = strtod(cur, NULL);
		v += (double)dir * row->step;
		if (v < row->min) v = row->min;
		if (v > row->max) v = row->max;
		char buf[64];
		snprintf(buf, sizeof(buf), "%.2f", v);
		apply_value(st, row->key, buf);
		return;
	}
	case K_INT: {
		long v = strtol(cur, NULL, 10);
		v += (long)dir * (long)row->step;
		if (v < (long)row->min) v = (long)row->min;
		if (v > (long)row->max) v = (long)row->max;
		char buf[64];
		snprintf(buf, sizeof(buf), "%ld", v);
		apply_value(st, row->key, buf);
		return;
	}
	case K_ENUM: {
		int n = 0;
		const char *const *vals = row_enums(st, row, &n);
		if (n <= 0 || !vals)
			return;
		int at = -1;
		for (int i = 0; i < n; i++)
			if (vals[i] && strcmp(vals[i], cur) == 0) {
				at = i;
				break;
			}
		int step = (dir == 0) ? 1 : dir;
		int next = at < 0 ? 0 : (at + step) % n;
		if (next < 0) next += n;
		if (vals[next])
			apply_value(st, row->key, vals[next]);
		return;
	}
	case K_TEXT:
		if (activate) {
			snprintf(st->editing_key, sizeof(st->editing_key), "%s", row->key);
			snprintf(st->edit_buf, sizeof(st->edit_buf), "%.1023s", cur);
			st->capturing_action[0] = 0;
			st->confirm_action[0] = 0;
			set_message(st, "ok", "Editing %s. Enter saves, Esc cancels", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	case K_KEYBIND:
		if (activate) {
			snprintf(st->capturing_action, sizeof(st->capturing_action), "%s", row->key);
			st->editing_key[0] = 0;
			st->confirm_action[0] = 0;
			set_message(st, "ok", "Press a key for %s (Esc cancels)", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	case K_POWER:
		if (!activate || dir != 0)
			return;
		if (strcmp(st->confirm_action, row->key) == 0) {
			st->confirm_action[0] = 0;
			run_power_action(st, row->key, row->label);
		} else {
			snprintf(st->confirm_action, sizeof(st->confirm_action), "%s", row->key);
			set_message(st, "urgent", "Press Enter again to confirm: %s (any other key cancels)", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	case K_IPC:
		if (activate)
			run_service_action(st, row->key, row->label);
		return;
	case K_APP:
		if (activate)
			app_picker_open(st, row->key);
		return;
	}
}

static void format_bind_display(const struct settings_state *st, const char *spec,
		char *out, size_t cap) {
	const char *mod = strcmp(st->config.modifier, "alt") == 0 ? "Alt" : "Super";
	char key[64];
	snprintf(key, sizeof(key), "%s", spec ? spec : "");
	/* Uppercase only a single-letter key (for example d -> D) for readability. */
	char *plus = strrchr(key, '+');
	char *last = plus ? plus + 1 : key;
	if (last[0] >= 'a' && last[0] <= 'z' && last[1] == 0)
		last[0] = (char)(last[0] - 'a' + 'A');
	/* PrintScreen bindings are global, without the Super/Alt modifier. */
	if (strcmp(last, "Print") == 0 || strcmp(last, "Sys_Req") == 0)
		snprintf(out, cap, "%s", key);
	else
		snprintf(out, cap, "%s+%s", mod, key);
}

static void get_row_value(const struct settings_state *st, const struct srow *row, char *out, size_t cap) {
	if (row->kind == K_KEYBIND) {
		int ai = action_index(row->key);
		if (ai >= 0)
			format_bind_display(st, st->binds[ai], out, cap);
		else
			snprintf(out, cap, "-");
		return;
	}
	if (row->kind == K_POWER || row->kind == K_IPC) {
		snprintf(out, cap, "(action)");
		return;
	}
	if (!pconfig_format_value(&st->config, row->key, out, cap) || !out[0])
		snprintf(out, cap, "(not set)");
}

/* ------------------------------------------------------------ search */

static bool contains_ci(const char *haystack, const char *needle_lower) {
	if (!haystack || !needle_lower || !*needle_lower)
		return false;
	size_t nl = strlen(needle_lower);
	for (const char *p = haystack; *p; p++) {
		size_t i = 0;
		while (i < nl && p[i] &&
		       tolower((unsigned char)p[i]) == (unsigned char)needle_lower[i])
			i++;
		if (i == nl)
			return true;
	}
	return false;
}

static void search_update(struct settings_state *st) {
	st->nresults = 0;
	st->search_sel = 0;
	st->scroll_top = 0;
	if (!st->search[0])
		return;
	/* Lowercase copy of the query, trimmed. */
	char needle[S_SEARCH_LEN];
	size_t n = 0;
	for (const char *p = st->search; *p && n + 1 < sizeof(needle); p++)
		needle[n++] = (char)tolower((unsigned char)*p);
	needle[n] = 0;
	char *trimmed = trim_inplace(needle);
	if (!*trimmed)
		return;
	/* Every whitespace-separated word must appear in "page label key". */
	char words[8][S_SEARCH_LEN];
	int nwords = 0;
	char *save = NULL;
	for (char *w = strtok_r(trimmed, " \t", &save); w && nwords < 8;
	     w = strtok_r(NULL, " \t", &save)) {
		snprintf(words[nwords], sizeof(words[nwords]), "%s", w);
		nwords++;
	}
	if (nwords == 0)
		return;
	for (int p = 0; p < PG_COUNT && st->nresults < S_MAX_RESULTS; p++) {
		for (int r = 0; r < pages[p].nrows && st->nresults < S_MAX_RESULTS; r++) {
			const struct srow *row = &pages[p].rows[r];
			if (!st->config.settings_advanced && row_is_advanced(row->key))
				continue;
			char hay[512];
			snprintf(hay, sizeof(hay), "%s %s %s", pages[p].name, row->label, row->key);
			bool all = true;
			for (int w = 0; w < nwords; w++) {
				if (!contains_ci(hay, words[w])) {
					all = false;
					break;
				}
			}
			if (all) {
				st->results[st->nresults].page = p;
				st->results[st->nresults].row = r;
				st->nresults++;
			}
		}
	}
}

/* Switches Normal / Advanced mode, persists settings_advanced, re-filters the
 * current page or search results and keeps selection valid. */
static void set_mode(struct settings_state *st, bool advanced) {
	if (st->config.settings_advanced == advanced)
		return;
	if (!apply_value_now(st, "settings_advanced", advanced ? "on" : "off"))
		return;
	if (st->search[0])
		search_update(st);
	else
		sync_visible_selection(st);
	st->hover = -1;
	st->hover_result = -1;
	set_message(st, "ok", advanced ? "Advanced settings shown" : "Normal settings shown");
	pui_app_request_redraw(st->app);
}

static void jump_to_result(struct settings_state *st, int idx) {
	if (idx < 0 || idx >= st->nresults)
		return;
	int page = st->results[idx].page;
	int row = st->results[idx].row;
	st->search[0] = 0;
	st->search_focus = false;
	st->nresults = 0;
	st->search_sel = 0;
	st->hover_result = -1;
	st->page = page;
	st->selected = row;
	st->scroll_top = 0;
	st->hover = -1;
	st->hover_card = -1;
	st->editing_key[0] = 0;
	st->capturing_action[0] = 0;
	st->confirm_action[0] = 0;
	st->message[0] = 0;
	sync_visible_selection(st);
	if (page == PG_NIGHT)
		refresh_night_status(st);
	pui_app_request_redraw(st->app);
}

/* ------------------------------------------------------------ drawing */

static void draw_switch(cairo_t *cr, const struct settings_state *st, double x, double y,
		double sw, double sh, bool on) {
	double sc = ui_scale(st);
	double r = sh / 2.0;
	if (on) {
		pui_rgba(cr, st->theme.accent);
		pui_rrect(cr, x, y, sw, sh, r);
		cairo_fill(cr);
	} else {
		pui_rgba(cr, st->theme.bg);
		pui_rrect(cr, x, y, sw, sh, r);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.border);
		cairo_set_line_width(cr, 1.2 * sc);
		pui_rrect(cr, x + 0.5, y + 0.5, sw - 1.0, sh - 1.0, r - 0.5);
		cairo_stroke(cr);
	}
	double kr = r - 3.0 * sc;
	if (kr < 1.0) kr = 1.0;
	double kx = on ? x + sw - r : x + r;
	pui_rgba(cr, on ? st->theme.bg : st->theme.fg_dim);
	cairo_arc(cr, kx, y + r, kr, 0, 2 * S_PI);
	cairo_fill(cr);
}

/* Miniature desktop preview: wallpaper, bar strip (bottom/top, centred/left), and
 * either tiled or floating windows. "Custom" uses the live config values. */
static void draw_layout_card(cairo_t *cr, const struct settings_state *st, int idx,
		double x, double y, double w, double h, bool active, bool hover) {
	double sc = ui_scale(st);
	const char *pos;
	const char *align;
	int gaps;
	bool tiling;
	if (idx < S_NPRESETS) {
		pos = presets[idx].bar_position;
		align = presets[idx].bar_alignment;
		gaps = presets[idx].gaps;
		tiling = presets[idx].tiling;
	} else {
		pos = st->config.bar_position;
		align = st->config.bar_alignment;
		gaps = st->config.gaps;
		tiling = st->config.tiling;
	}
	char label[32];
	snprintf(label, sizeof(label), "%s", idx < S_NPRESETS ? presets[idx].name : "Custom");

	double px = x + 5.0 * sc, py = y + 5.0 * sc;
	double pw = w - 10.0 * sc, ph = h - 5.0 * sc - 21.0 * sc;
	if (pw < 12.0 * sc || ph < 12.0 * sc)
		return;
	/* Card frame (the clickable area). */
	pui_rgba(cr, active ? st->theme.selection : (hover ? st->theme.bg_alt : st->theme.bg));
	pui_rrect(cr, x + 1.0, y + 1.0, w - 2.0, h - 2.0, 8.0 * sc);
	cairo_fill(cr);
	if (active) {
		pui_rgba(cr, st->theme.accent);
		cairo_set_line_width(cr, 2.0 * sc);
	} else {
		pui_rgba(cr, hover ? st->theme.fg_dim : st->theme.border);
		cairo_set_line_width(cr, 1.2 * sc);
	}
	pui_rrect(cr, x + 1.0, y + 1.0, w - 2.0, h - 2.0, 8.0 * sc);
	cairo_stroke(cr);

	/* Miniature screen with its own rounded frame. */
	pui_rgba(cr, st->theme.bg);
	pui_rrect(cr, px, py, pw, ph, 4.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0);
	pui_rrect(cr, px + 0.5, py + 0.5, pw - 1.0, ph - 1.0, 4.0 * sc);
	cairo_stroke(cr);

	/* Bar strip. */
	double bar_h = 5.0 * sc;
	double bar_w = pw * 0.56;
	double bar_x = px + (pw - bar_w) / 2.0;
	if (strcmp(align, "left") == 0)
		bar_x = px + 4.0 * sc;
	else if (strcmp(align, "right") == 0)
		bar_x = px + pw - 4.0 * sc - bar_w;
	double bar_y;
	double wy = py + 3.0 * sc, wh = ph - 6.0 * sc;
	if (strcmp(pos, "top") == 0) {
		bar_y = wy;
		wy += bar_h + 2.0 * sc;
		wh -= bar_h + 2.0 * sc;
	} else {
		bar_y = py + ph - 3.0 * sc - bar_h;
		wh -= bar_h + 2.0 * sc;
	}
	pui_rgba(cr, active ? st->theme.accent : st->theme.fg_dim);
	pui_rrect(cr, bar_x, bar_y, bar_w, bar_h, bar_h / 2.0);
	cairo_fill(cr);
	for (int d = 0; d < 3; d++) {
		double dx = bar_x + 4.0 * sc + (double)d * 3.4 * sc;
		if (dx > bar_x + bar_w - 2.0 * sc)
			break;
		pui_rgba(cr, st->theme.bg);
		cairo_arc(cr, dx, bar_y + bar_h / 2.0, 0.9 * sc, 0, 2 * S_PI);
		cairo_fill(cr);
	}

	/* Windows inside the work area. */
	if (wh > 3.0 * sc && pw > 12.0 * sc) {
		double wx = px + 4.0 * sc, ww = pw - 8.0 * sc;
		if (tiling) {
			double g = (double)gaps / 4.0;
			if (g > 5.0) g = 5.0;
			if (g < 1.0) g = 1.0;
			g *= sc;
			double tw = (ww - g) / 2.0;
			for (int i = 0; i < 2; i++) {
				double tx = wx + (double)i * (tw + g);
				pui_rgba(cr, st->theme.bg_alt);
				pui_rrect(cr, tx, wy, tw, wh, 2.0 * sc);
				cairo_fill_preserve(cr);
				pui_rgba(cr, st->theme.border);
				cairo_set_line_width(cr, 1.0);
				cairo_stroke(cr);
			}
		} else {
			double boxes[2][4] = {
				{ 0.05, 0.08, 0.54, 0.58 },
				{ 0.38, 0.30, 0.54, 0.60 },
			};
			for (int i = 0; i < 2; i++) {
				double bx = wx + ww * boxes[i][0];
				double by = wy + wh * boxes[i][1];
				double bw = ww * boxes[i][2];
				double bh = wh * boxes[i][3];
				if (by + bh > wy + wh)
					bh = wy + wh - by;
				if (bw < 3.0 || bh < 3.0)
					continue;
				pui_rgba(cr, i == 1 ? st->theme.selection : st->theme.bg_alt);
				pui_rrect(cr, bx, by, bw, bh, 2.0 * sc);
				cairo_fill_preserve(cr);
				pui_rgba(cr, st->theme.border);
				cairo_set_line_width(cr, 1.0);
				cairo_stroke(cr);
			}
		}
	}

	/* Label under the preview. */
	pui_draw_text(cr, st->config.font, sc * 0.86, label, x + 2.0 * sc,
		y + h - 20.0 * sc, w - 4.0 * sc, 18.0 * sc,
		active ? st->theme.fg : st->theme.fg_dim, 1, true);
	if (active) {
		pui_rgba(cr, st->theme.accent);
		double dw = 16.0 * sc;
		pui_rrect(cr, x + (w - dw) / 2.0, y + h - 3.0 * sc, dw, 2.0 * sc, 1.0 * sc);
		cairo_fill(cr);
	}
}

/* Capitalizes the first letter of an enum value for display ("bottom" -> "Bottom"). */
static void display_enum(const char *in, char *out, size_t cap) {
	snprintf(out, cap, "%s", in ? in : "");
	if (out[0] >= 'a' && out[0] <= 'z')
		out[0] = (char)(out[0] - 'a' + 'A');
}

static void draw_value_cell(cairo_t *cr, const struct settings_state *st, const struct srow *row,
		double y, double row_h, double vx, double vw, bool selected) {
	(void)selected;
	double sc = ui_scale(st);
	char val[1024];
	bool editing = st->editing_key[0] && strcmp(st->editing_key, row->key) == 0;
	bool capturing = st->capturing_action[0] &&
		strcmp(st->capturing_action, row->key) == 0 &&
		row->kind == K_KEYBIND;

	if (editing) {
		char shown[1100];
		snprintf(shown, sizeof(shown), "%s|", st->edit_buf);
		pui_rgba(cr, st->theme.bg);
		pui_rrect(cr, vx, y + 5.0 * sc, vw, row_h - 10.0 * sc, 6.0 * sc);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.accent);
		cairo_set_line_width(cr, 1.5);
		pui_rrect(cr, vx + 0.5, y + 5.0 * sc + 0.5, vw - 1.0, row_h - 10.0 * sc - 1.0, 6.0 * sc);
		cairo_stroke(cr);
		pui_draw_text(cr, st->config.font, sc, shown, vx + 8.0 * sc, y,
			vw - 16.0 * sc, row_h, st->theme.fg, 0, true);
		return;
	}
	if (capturing) {
		pui_draw_text(cr, st->config.font, sc, "Press a key...", vx, y, vw, row_h,
			st->theme.accent, 2, true);
		return;
	}
	if (row->kind == K_POWER) {
		bool armed = strcmp(st->confirm_action, row->key) == 0;
		pui_draw_text(cr, st->config.font, sc, armed ? "Press Enter to confirm" : "Enter",
			vx, y, vw, row_h, armed ? st->theme.urgent : st->theme.accent, 2, true);
		return;
	}
	if (row->kind == K_IPC) {
		const char *act = strcmp(row->key, "wallpaper-picker") == 0 ? "Open" : "Run";
		pui_draw_text(cr, st->config.font, sc, act, vx, y, vw, row_h,
			st->theme.accent, 2, true);
		return;
	}
	get_row_value(st, row, val, sizeof(val));
	if (row->kind == K_BOOL) {
		bool on = strcasecmp(val, "on") == 0;
		double sw = 38.0 * sc, sh = 21.0 * sc;
		double sx = vx + vw - sw;
		draw_switch(cr, st, sx, y + (row_h - sh) / 2.0, sw, sh, on);
		pui_draw_text(cr, st->config.font, sc * 0.92, on ? "On" : "Off",
			vx, y, vw - sw - 8.0 * sc, row_h,
			on ? st->theme.fg : st->theme.fg_dim, 2, true);
		return;
	}
	if (row->kind == K_INT || row->kind == K_FLOAT) {
		/* Numeric control: [ - ]  value  [ + ]. Clicking the value edits it. */
		double bw = 26.0 * sc;
		double cw = vw - 2.0 * bw - 8.0 * sc;
		double by = y + (row_h - 24.0 * sc) / 2.0;
		if (cw < 10.0 * sc)
			cw = 10.0 * sc;
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, vx, by, bw, 24.0 * sc, 6.0 * sc);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.accent);
		char minus[] = "-";
		pui_draw_text(cr, st->config.font, sc * 1.1, minus, vx, by, bw, 24.0 * sc,
			st->theme.accent, 1, false);
		double plus_x = vx + bw + cw + 8.0 * sc;
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, plus_x, by, bw, 24.0 * sc, 6.0 * sc);
		cairo_fill(cr);
		pui_draw_text(cr, st->config.font, sc * 1.1, "+", plus_x, by, bw, 24.0 * sc,
			st->theme.accent, 1, false);
		pui_rgba(cr, st->theme.bg);
		pui_rrect(cr, vx + bw + 4.0 * sc, by, cw, 24.0 * sc, 6.0 * sc);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.border);
		cairo_set_line_width(cr, 1.0);
		pui_rrect(cr, vx + bw + 4.0 * sc + 0.5, by + 0.5, cw - 1.0, 24.0 * sc - 1.0, 6.0 * sc);
		cairo_stroke(cr);
		pui_draw_text(cr, st->config.font, sc, val, vx + bw + 4.0 * sc, by, cw, 24.0 * sc,
			st->theme.fg, 1, true);
		return;
	}
	if (row->kind == K_ENUM) {
		char shown[1100];
		char cap[1088];
		display_enum(val, cap, sizeof(cap));
		snprintf(shown, sizeof(shown), "<  %s  >", cap);
		pui_draw_text(cr, st->config.font, sc, shown, vx, y, vw, row_h,
			st->theme.accent, 2, true);
		return;
	}
	if (row->kind == K_APP) {
		bool is_default = !val[0] || strcmp(val, "(not set)") == 0;
		pui_draw_text(cr, st->config.font, sc,
			is_default ? "System default" : val, vx, y, vw, row_h,
			is_default ? st->theme.fg_dim : st->theme.accent, 2, true);
		return;
	}
	/* Text and key bindings: accent value, dim placeholder when empty. */
	bool empty = row->kind == K_TEXT && strcmp(val, "(not set)") == 0;
	pui_draw_text(cr, st->config.font, sc, val, vx, y, vw, row_h,
		empty ? st->theme.fg_dim : st->theme.accent, 2, true);
}

static void draw_search_box(cairo_t *cr, struct settings_state *st, double sc) {
	double x = st->search_x, y = st->search_y, w = st->search_w, h = st->search_h;
	pui_rgba(cr, st->theme.bg);
	pui_rrect(cr, x, y, w, h, h / 2.0);
	cairo_fill(cr);
	bool active = st->search_focus || st->search[0];
	if (st->search_focus)
		pui_rgba(cr, st->theme.accent);
	else
		pui_rgba(cr, st->hover_search ? st->theme.fg_dim : st->theme.border);
	cairo_set_line_width(cr, st->search_focus ? 1.6 : 1.0);
	pui_rrect(cr, x + 0.5, y + 0.5, w - 1.0, h - 1.0, h / 2.0);
	cairo_stroke(cr);
	/* Search icon: bundled Fluent magnifier, vector fallback if missing. */
	double gs = 16.0 * sc;
	int gpx = (int)ceil(gs * sc - 0.5);
	if (gpx < 8)
		gpx = 8;
	cairo_surface_t *sic = st->icons ?
		pui_icon_cache_get_builtin(st->icons, "search", gpx,
			active ? st->theme.fg : st->theme.fg_dim) : NULL;
	if (sic && cairo_image_surface_get_width(sic) > 0) {
		int iw = cairo_image_surface_get_width(sic);
		int ih = cairo_image_surface_get_height(sic);
		double k = gs / (double)(iw > ih ? iw : ih);
		double dw = iw * k, dh = ih * k;
		cairo_save(cr);
		cairo_translate(cr, x + 14.0 * sc - dw / 2.0, y + h / 2.0 - dh / 2.0);
		cairo_scale(cr, k, k);
		cairo_set_source_surface(cr, sic, 0, 0);
		cairo_paint(cr);
		cairo_restore(cr);
	} else {
		double ix = x + 14.0 * sc, iy = y + h / 2.0, ir = 4.6 * sc;
		pui_rgba(cr, active ? st->theme.fg : st->theme.fg_dim);
		cairo_set_line_width(cr, 1.6 * sc);
		cairo_arc(cr, ix, iy, ir, 0, 2 * S_PI);
		cairo_stroke(cr);
		cairo_move_to(cr, ix + ir * 0.72, iy + ir * 0.72);
		cairo_line_to(cr, ix + ir * 1.45, iy + ir * 1.45);
		cairo_stroke(cr);
	}
	double tx = x + 26.0 * sc, tw = w - 34.0 * sc;
	if (st->search[0]) {
		char shown[S_SEARCH_LEN + 8];
		snprintf(shown, sizeof(shown), "%s%s", st->search, st->search_focus ? "|" : "");
		pui_draw_text(cr, st->config.font, sc * 0.95, shown, tx, y, tw, h,
			st->theme.fg, 0, true);
	} else {
		pui_draw_text(cr, st->config.font, sc * 0.95, "Search  (/)", tx, y, tw, h,
			st->theme.fg_dim, 0, true);
	}
}

static void draw_footer(cairo_t *cr, struct settings_state *st, int width, int height, double sc);

/* ------------------------------------------------------------ appearance cards/pellets */

static void draw_mini_window(cairo_t *cr, const struct settings_state *st, double sc,
		double x, double y, double w, double h, const struct ptheme *p) {
	(void)st;
	if (w < 8.0 * sc || h < 8.0 * sc)
		return;
	/* Screen background. */
	pui_rgba(cr, p->bg);
	pui_rrect(cr, x, y, w, h, 4.0 * sc);
	cairo_fill(cr);
	/* Bar strip with accent pill and dots. */
	double bar_h = 6.0 * sc;
	pui_rgba(cr, p->bg_alt);
	pui_rrect(cr, x + 1.0, y + 1.0, w - 2.0, bar_h, 3.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, p->accent);
	pui_rrect(cr, x + w * 0.34, y + 2.2 * sc, w * 0.32, 2.4 * sc, 1.2 * sc);
	cairo_fill(cr);
	pui_rgba(cr, p->fg_dim);
	double dy = y + bar_h / 2.0 + 1.0;
	for (int i = 0; i < 3; i++) {
		cairo_arc(cr, x + 5.0 * sc + (double)i * 3.2 * sc, dy, 0.9 * sc, 0, 2.0 * S_PI);
		cairo_fill(cr);
	}
	/* Window block: title line, text lines and an accent button. */
	double wx = x + w * 0.18, wy = y + bar_h + 6.0 * sc;
	double ww = w * 0.64, wh = h - bar_h - 12.0 * sc;
	if (ww > 6.0 * sc && wh > 6.0 * sc) {
		pui_rgba(cr, p->bg_alt);
		pui_rrect(cr, wx, wy, ww, wh, 3.0 * sc);
		cairo_fill(cr);
		pui_rgba(cr, p->border);
		cairo_set_line_width(cr, 1.0);
		pui_rrect(cr, wx + 0.5, wy + 0.5, ww - 1.0, wh - 1.0, 3.0 * sc);
		cairo_stroke(cr);
		pui_rgba(cr, p->fg);
		pui_rrect(cr, wx + 4.0 * sc, wy + 4.0 * sc, ww * 0.5, 2.0 * sc, 1.0 * sc);
		cairo_fill(cr);
		pui_rgba(cr, p->fg_dim);
		pui_rrect(cr, wx + 4.0 * sc, wy + 9.0 * sc, ww * 0.72, 1.6 * sc, 0.8 * sc);
		cairo_fill(cr);
		pui_rrect(cr, wx + 4.0 * sc, wy + 13.0 * sc, ww * 0.56, 1.6 * sc, 0.8 * sc);
		cairo_fill(cr);
		pui_rgba(cr, p->accent);
		pui_rrect(cr, wx + ww - 4.0 * sc - ww * 0.30, wy + wh - 4.0 * sc - 6.0 * sc,
			ww * 0.30, 6.0 * sc, 3.0 * sc);
		cairo_fill(cr);
	}
}

/* Theme row: three preview cards (White, Black, System split preview). Returns
 * the bottom edge of the cards. */
static double draw_theme_cards(cairo_t *cr, struct settings_state *st, double cx, double cw,
		double sc) {
	double y = 70.0 * sc;
	pui_draw_text(cr, st->config.font, sc * 0.88, "Theme", cx + 2.0 * sc, y, cw,
		18.0 * sc, st->theme.fg_dim, 0, true);
	double gap = 8.0 * sc;
	double card_w = (cw - gap * (double)(S_TCARDS - 1)) / (double)S_TCARDS;
	double card_y = 90.0 * sc, card_h = 86.0 * sc;
	st->tcard_y = card_y;
	st->tcard_h = card_h;
	st->tcard_w = card_w;
	/* Preview the cards with the active palette. */
	struct ptheme pl, pd;
	ptheme_load_config(&pl, &st->config);
	pd = pl;
	ptheme_palette_apply(&pl, st->config.palette[0] ? st->config.palette : "default", false);
	ptheme_palette_apply(&pd, st->config.palette[0] ? st->config.palette : "default", true);
	for (int i = 0; i < S_TCARDS; i++) {
		double x = cx + (double)i * (card_w + gap);
		st->tcard_x[i] = x;
		bool sel = strcasecmp(st->config.theme, theme_card_ids[i]) == 0;
		bool hov = st->hover_tcard == i && !sel;
		pui_rgba(cr, sel ? st->theme.selection : (hov ? st->theme.bg_alt : st->theme.bg));
		pui_rrect(cr, x + 1.0, card_y + 1.0, card_w - 2.0, card_h - 2.0, 8.0 * sc);
		cairo_fill(cr);
		if (sel) {
			pui_rgba(cr, st->theme.accent);
			cairo_set_line_width(cr, 2.0 * sc);
		} else {
			pui_rgba(cr, hov ? st->theme.fg_dim : st->theme.border);
			cairo_set_line_width(cr, 1.2 * sc);
		}
		pui_rrect(cr, x + 1.0, card_y + 1.0, card_w - 2.0, card_h - 2.0, 8.0 * sc);
		cairo_stroke(cr);

		double px = x + 8.0 * sc, py = card_y + 8.0 * sc;
		double pw = card_w - 16.0 * sc, ph = card_h - 30.0 * sc;
		cairo_save(cr);
		pui_rrect(cr, px, py, pw, ph, 4.0 * sc);
		cairo_clip(cr);
		if (i == 2) {
			/* System: split light/dark preview. */
			cairo_save(cr);
			cairo_rectangle(cr, px, py, pw / 2.0, ph);
			cairo_clip(cr);
			draw_mini_window(cr, st, sc, px, py, pw, ph, &pl);
			cairo_restore(cr);
			cairo_save(cr);
			cairo_rectangle(cr, px + pw / 2.0, py, pw / 2.0, ph);
			cairo_clip(cr);
			draw_mini_window(cr, st, sc, px, py, pw, ph, &pd);
			cairo_restore(cr);
		} else {
			draw_mini_window(cr, st, sc, px, py, pw, ph, i == 0 ? &pl : &pd);
		}
		cairo_restore(cr);
		pui_rgba(cr, st->theme.border);
		cairo_set_line_width(cr, 1.0);
		pui_rrect(cr, px + 0.5, py + 0.5, pw - 1.0, ph - 1.0, 4.0 * sc);
		cairo_stroke(cr);
		pui_draw_text(cr, st->config.font, sc * 0.9, theme_card_labels[i], x + 4.0 * sc,
			card_y + card_h - 22.0 * sc, card_w - 8.0 * sc, 20.0 * sc,
			sel ? st->theme.fg : st->theme.fg_dim, 1, true);
	}
	return card_y + card_h;
}

/* Palette row: up to five tiles per row, each with three overlapping colour
 * dots (background alt, foreground dim, accent) and its label. Returns the
 * bottom edge of the tiles. */
static double draw_pellets(cairo_t *cr, struct settings_state *st, double cx, double cw,
		double sc, double label_y) {
	pui_draw_text(cr, st->config.font, sc * 0.88, "Palette", cx + 2.0 * sc, label_y, cw,
		18.0 * sc, st->theme.fg_dim, 0, true);
	const int cols = 5;
	double gap = 6.0 * sc;
	double tile_w = (cw - gap * (double)(cols - 1)) / (double)cols;
	double tile_h = 36.0 * sc;
	double y0 = label_y + 20.0 * sc;
	double dot = 13.0 * sc, step = 9.0 * sc;
	for (int i = 0; i < st->npellets && i < S_MAX_PELLETS; i++) {
		int col = i % cols, row = i / cols;
		double x = cx + (double)col * (tile_w + gap);
		double y = y0 + (double)row * (tile_h + gap);
		st->pellet_rect_x[i] = x;
		st->pellet_rect_y[i] = y;
		st->pellet_rect_w[i] = tile_w;
		st->pellet_rect_h[i] = tile_h;
		bool sel = strcasecmp(st->config.palette, st->pellets[i]) == 0;
		bool hov = st->hover_pellet == i && !sel;
		pui_rgba(cr, sel ? st->theme.selection : (hov ? st->theme.bg_alt : st->theme.bg));
		pui_rrect(cr, x + 1.0, y + 1.0, tile_w - 2.0, tile_h - 2.0, 8.0 * sc);
		cairo_fill(cr);
		if (sel) {
			pui_rgba(cr, st->theme.accent);
			cairo_set_line_width(cr, 1.8 * sc);
		} else {
			pui_rgba(cr, hov ? st->theme.fg_dim : st->theme.border);
			cairo_set_line_width(cr, 1.0 * sc);
		}
		pui_rrect(cr, x + 1.0, y + 1.0, tile_w - 2.0, tile_h - 2.0, 8.0 * sc);
		cairo_stroke(cr);

		struct ptheme pv;
		pellet_preview(st, st->pellets[i], &pv);
		uint32_t dots[3] = { pv.bg_alt, pv.fg_dim, pv.accent };
		double dx = x + 8.0 * sc, dy = y + tile_h / 2.0;
		for (int d = 0; d < 3; d++) {
			double ddx = dx + (double)d * step;
			pui_rgba(cr, dots[d]);
			cairo_arc(cr, ddx, dy, dot / 2.0, 0, 2.0 * S_PI);
			cairo_fill(cr);
			pui_rgba(cr, st->theme.border);
			cairo_set_line_width(cr, 1.0);
			cairo_arc(cr, ddx, dy, dot / 2.0, 0, 2.0 * S_PI);
			cairo_stroke(cr);
		}
		char label[96];
		pellet_label(st->pellets[i], label, sizeof(label));
		double lx = dx + 2.0 * step + dot / 2.0 + 6.0 * sc;
		pui_draw_text(cr, st->config.font, sc * 0.84, label, lx, y, x + tile_w - 6.0 * sc - lx,
			tile_h, sel ? st->theme.fg : st->theme.fg_dim, 0, true);
	}
	int rows = (st->npellets + cols - 1) / cols;
	if (rows < 1)
		rows = 1;
	return y0 + (double)rows * tile_h + (double)(rows - 1) * gap;
}

static void draw_footer(cairo_t *cr, struct settings_state *st, int width, int height, double sc) {
	double footer_h = 30.0 * sc;
	double fy = height - footer_h;
	double px = st->content_x, pw = st->content_w;
	pui_rgba(cr, st->theme.border);
	cairo_rectangle(cr, px, fy - 2.0 * sc, pw, 1.0);
	cairo_fill(cr);
	char counter[64];
	if (st->search[0]) {
		snprintf(counter, sizeof(counter), "%d result%s", st->nresults,
			st->nresults == 1 ? "" : "s");
	} else {
		int pos = visible_pos(st, st->selected);
		snprintf(counter, sizeof(counter), "%d / %d", pos >= 0 ? pos + 1 : 0,
			st->n_vis_rows);
	}
	double cw = pui_text_width(cr, st->config.font, sc * 0.82, counter) + 8.0 * sc;
	pui_draw_text(cr, st->config.font, sc * 0.82, counter, width - 16.0 * sc - cw, fy,
		cw, footer_h, st->theme.fg_dim, 2, false);
	double mw = pw - cw - 12.0 * sc;
	st->npresets_shown = 0;
	st->preset_key[0] = 0;
	const struct srow *selrow = NULL;
	if (!st->search[0] && st->page >= 0 && st->page < PG_COUNT &&
	    st->selected >= 0 && st->selected < pages[st->page].nrows)
		selrow = &pages[st->page].rows[st->selected];
	const struct npreset *np = NULL;
	if (selrow && (selrow->kind == K_INT || selrow->kind == K_FLOAT))
		np = preset_for_key(selrow->key);
	if (np && np->n > 0 && mw > 40.0 * sc) {
		double cx0 = px;
		double chip_h = 20.0 * sc;
		double chip_y = fy + (footer_h - chip_h) / 2.0;
		double label_w = pui_text_width(cr, st->config.font, sc * 0.8, "Presets:") + 6.0 * sc;
		if (cx0 + label_w > px + mw)
			return;
		pui_draw_text(cr, st->config.font, sc * 0.8, "Presets:", cx0, fy, label_w,
			footer_h, st->theme.fg_dim, 0, true);
		cx0 += label_w;
		snprintf(st->preset_key, sizeof(st->preset_key), "%s", selrow->key);
		for (int i = 0; i < np->n && i < 4; i++) {
			double tw = pui_text_width(cr, st->config.font, sc * 0.82, np->vals[i]);
			double wchip = tw + 14.0 * sc;
			if (cx0 + wchip > px + mw)
				break;
			bool hov = st->hover_preset == i;
			pui_rgba(cr, hov ? st->theme.accent : st->theme.bg_alt);
			pui_rrect(cr, cx0, chip_y, wchip, chip_h, chip_h / 2.0);
			cairo_fill(cr);
			if (!hov) {
				pui_rgba(cr, st->theme.border);
				cairo_set_line_width(cr, 1.0);
				pui_rrect(cr, cx0 + 0.5, chip_y + 0.5, wchip - 1.0, chip_h - 1.0, chip_h / 2.0);
				cairo_stroke(cr);
			}
			pui_draw_text(cr, st->config.font, sc * 0.82, np->vals[i], cx0, chip_y,
				wchip, chip_h, hov ? st->theme.bg : st->theme.accent, 1, true);
			st->preset_rect_x[i] = cx0;
			st->preset_rect_y[i] = chip_y;
			st->preset_rect_w[i] = wchip;
			st->preset_rect_h[i] = chip_h;
			snprintf(st->preset_vals[i], sizeof(st->preset_vals[i]), "%s", np->vals[i]);
			st->npresets_shown = i + 1;
			cx0 += wchip + 5.0 * sc;
		}
		return;
	}
	if (st->message[0] && mw > 20.0 * sc) {
		uint32_t mc = strcmp(st->message_kind, "urgent") == 0 ? st->theme.urgent :
			st->theme.accent;
		pui_draw_text(cr, st->config.font, sc * 0.82, st->message, px, fy, mw,
			footer_h, mc, 0, true);
	} else if (mw > 20.0 * sc) {
		const char *hint;
		if (st->search_focus || st->search[0])
			hint = "Type to filter   Up/Down choose   Enter open   Esc clear";
		else if (st->page == PG_DISPLAY && st->display_dirty)
			hint = "Enter apply   Esc revert   click Apply or Revert";
		else if (st->page == PG_DISPLAY && st->display_armed)
			hint = "Enter keep   Esc revert   click Keep or Revert";
		else if (st->page == PG_DESKTOP)
			hint = "Up/Down select   Left/Right change   Enter edit   click a layout card   m: mode";
		else if (st->page == PG_APPEARANCE)
			hint = "Up/Down select   Left/Right change   click a theme card or palette   m: mode";
		else
			hint = "Up/Down select   Left/Right change   Enter edit   Tab page   / search   m: mode";
		pui_draw_text(cr, st->config.font, sc * 0.82, hint, px, fy, mw,
			footer_h, st->theme.fg_dim, 0, true);
	}
}

/* Display page banner for staged or applied-but-unconfirmed changes. Caches the
 * button rects for pointer hit testing and returns the banner bottom y. */
static double draw_display_banner(cairo_t *cr, struct settings_state *st, double x,
		double y, double w, double sc) {
	double h = 60.0 * sc;
	st->disp_banner_y = y;
	st->disp_banner_h = h;
	bool armed = st->display_armed;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, x, y, w, h, 9.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, armed ? st->theme.accent : st->theme.border);
	cairo_set_line_width(cr, 1.2 * sc);
	pui_rrect(cr, x + 0.6 * sc, y + 0.6 * sc, w - 1.2 * sc, h - 1.2 * sc, 9.0 * sc);
	cairo_stroke(cr);

	char title[96], sub[128];
	bool dirty = st->display_dirty;
	if (armed) {
		int rem = st->display_remaining > 0 ? st->display_remaining : 0;
		snprintf(title, sizeof(title), "Keep these changes?");
		if (dirty)
			snprintf(sub, sizeof(sub), "Reverting in %d s - new edits pending", rem);
		else
			snprintf(sub, sizeof(sub), "Reverting in %d s unless you keep them", rem);
	} else {
		snprintf(title, sizeof(title), "Display changes pending");
		snprintf(sub, sizeof(sub), "Nothing has changed yet - Apply to try them");
	}
	double bw_rev = 84.0 * sc, bw_pri = 116.0 * sc, bh = 28.0 * sc, gap = 8.0 * sc;
	double bx2 = x + w - 12.0 * sc - bw_rev;
	double bx1 = bx2 - gap - bw_pri;
	double by = y + (h - bh) / 2.0;
	st->disp_btn_primary_x = bx1;
	st->disp_btn_primary_y = by;
	st->disp_btn_primary_w = bw_pri;
	st->disp_btn_primary_h = bh;
	st->disp_btn_revert_x = bx2;
	st->disp_btn_revert_y = by;
	st->disp_btn_revert_w = bw_rev;
	st->disp_btn_revert_h = bh;
	double txw = bx1 - (x + 14.0 * sc) - 8.0 * sc;
	if (txw < 20.0 * sc) txw = 20.0 * sc;
	pui_draw_text(cr, st->config.font, sc, title, x + 14.0 * sc, y + 8.0 * sc,
		txw, 22.0 * sc, st->theme.fg, 0, true);
	pui_draw_text(cr, st->config.font, sc * 0.84, sub, x + 14.0 * sc, y + 31.0 * sc,
		txw, 20.0 * sc, armed ? st->theme.accent : st->theme.fg_dim, 0, true);

	bool hov_pri = st->hover_disp_btn == 1;
	pui_rgba(cr, hov_pri ? st->theme.fg : st->theme.accent);
	pui_rrect(cr, bx1, by, bw_pri, bh, 7.0 * sc);
	cairo_fill(cr);
	pui_draw_text(cr, st->config.font, sc * 0.9, dirty ? "Apply" : "Keep changes",
		bx1, by, bw_pri, bh, st->theme.bg, 1, true);

	bool hov_rev = st->hover_disp_btn == 2;
	pui_rgba(cr, hov_rev ? st->theme.selection : st->theme.bg);
	pui_rrect(cr, bx2, by, bw_rev, bh, 7.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, bx2 + 0.5 * sc, by + 0.5 * sc, bw_rev - 1.0 * sc, bh - 1.0 * sc, 7.0 * sc);
	cairo_stroke(cr);
	pui_draw_text(cr, st->config.font, sc * 0.9, "Revert", bx2, by, bw_rev, bh,
		st->theme.fg, 1, true);
	return y + h;
}

/* Normal / Advanced segmented switch at the top-right of the content area. */
static void draw_mode_toggle(cairo_t *cr, struct settings_state *st, double x,
		double y, double right, double sc) {
	double w = 170.0 * sc, h = 28.0 * sc;
	if (x + w > right)
		w = right - x;
	if (w < 24.0 * sc)
		w = 24.0 * sc;
	double tx = right - w;
	st->mode_x = tx;
	st->mode_y = y;
	st->mode_w = w;
	st->mode_h = h;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, tx, y, w, h, h / 2.0);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, tx + 0.5 * sc, y + 0.5 * sc, w - 1.0 * sc, h - 1.0 * sc, h / 2.0);
	cairo_stroke(cr);
	static const char *const labels[2] = { "Normal", "Advanced" };
	double inset = 2.0 * sc;
	double seg_w = (w - inset * 2.0) / 2.0;
	double seg_h = h - inset * 2.0;
	bool adv = st->config.settings_advanced;
	for (int i = 0; i < 2; i++) {
		double sx = tx + inset + (double)i * seg_w;
		bool active = (i == 1) == adv;
		bool hov = st->hover_mode == i + 1 && !active;
		if (active) {
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, sx, y + inset, seg_w, seg_h, seg_h / 2.0);
			cairo_fill(cr);
		} else if (hov) {
			pui_rgba(cr, st->theme.selection);
			pui_rrect(cr, sx, y + inset, seg_w, seg_h, seg_h / 2.0);
			cairo_fill(cr);
		}
		pui_draw_text(cr, st->config.font, sc * 0.84, labels[i], sx, y, seg_w, h,
			active ? st->theme.bg : (hov ? st->theme.fg : st->theme.fg_dim), 1, true);
	}
}

static const char *default_app_title(const char *key) {
	if (key && strcmp(key, "default_browser") == 0)
		return "Default browser";
	if (key && strcmp(key, "default_file_manager") == 0)
		return "Default file manager";
	if (key && strcmp(key, "default_editor") == 0)
		return "Default editor";
	return "Default app";
}

static void draw_app_picker(cairo_t *cr, struct settings_state *st, int width, int height,
		double sc) {
	if (!st->app_picker_open)
		return;
	pui_rgba(cr, 0x000000aa);
	cairo_rectangle(cr, 0, 0, width, height);
	cairo_fill(cr);
	double pw = 460.0 * sc;
	if (pw > (double)width - 40.0 * sc)
		pw = (double)width - 40.0 * sc;
	if (pw < 140.0 * sc)
		pw = 140.0 * sc;
	double maxh = (double)height - 50.0 * sc;
	if (maxh < 120.0 * sc)
		maxh = 120.0 * sc;
	double header = 52.0 * sc;
	double row_h = 42.0 * sc;
	int total = 1 + (st->picker_list ? st->picker_list->count : 0);
	int vis = (int)((maxh - header - 12.0 * sc) / row_h);
	if (vis < 1)
		vis = 1;
	if (vis > total)
		vis = total;
	double ph = header + (double)vis * row_h + 10.0 * sc;
	if (ph > maxh)
		ph = maxh;
	double px = ((double)width - pw) / 2.0;
	double py = ((double)height - ph) / 2.0;
	st->picker_x = px; st->picker_y = py; st->picker_w = pw; st->picker_h = ph;
	st->picker_row_h = row_h; st->app_picker_vis = vis;
	if (st->app_picker_sel < 0)
		st->app_picker_sel = 0;
	if (st->app_picker_sel >= total)
		st->app_picker_sel = total - 1;
	if (st->app_picker_sel < st->app_picker_scroll)
		st->app_picker_scroll = st->app_picker_sel;
	if (st->app_picker_sel >= st->app_picker_scroll + vis)
		st->app_picker_scroll = st->app_picker_sel - vis + 1;
	int max_top = total > vis ? total - vis : 0;
	if (st->app_picker_scroll > max_top)
		st->app_picker_scroll = max_top;
	if (st->app_picker_scroll < 0)
		st->app_picker_scroll = 0;

	pui_rgba(cr, st->theme.bg);
	pui_rrect(cr, px, py, pw, ph, 12.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.accent);
	cairo_set_line_width(cr, 1.4 * sc);
	pui_rrect(cr, px + 0.7, py + 0.7, pw - 1.4, ph - 1.4, 12.0 * sc);
	cairo_stroke(cr);
	char title[96];
	snprintf(title, sizeof(title), "Choose %s", default_app_title(st->app_picker_key));
	pui_draw_text(cr, st->config.font, sc * 1.08, title, px + 16.0 * sc, py + 8.0 * sc,
		pw - 100.0 * sc, 24.0 * sc, st->theme.fg, 0, true);
	pui_draw_text(cr, st->config.font, sc * 0.8, "Esc cancel", px + pw - 92.0 * sc,
		py + 8.0 * sc, 80.0 * sc, 24.0 * sc, st->theme.fg_dim, 2, true);
	pui_rgba(cr, st->theme.border);
	cairo_rectangle(cr, px + 12.0 * sc, py + header - 4.0 * sc, pw - 24.0 * sc, 1.0);
	cairo_fill(cr);

	int icon_px = (int)ceil(22.0 * sc);
	if (icon_px < 12)
		icon_px = 12;
	if (icon_px > 256)
		icon_px = 256;
	for (int r = 0; r < vis; r++) {
		int idx = st->app_picker_scroll + r;
		if (idx >= total)
			break;
		double ry = py + header + (double)r * row_h;
		bool sel = idx == st->app_picker_sel;
		bool hov = idx == st->hover_picker && !sel;
		if (sel || hov) {
			pui_rgba(cr, sel ? st->theme.selection : st->theme.bg_alt);
			pui_rrect(cr, px + 8.0 * sc, ry + 2.0 * sc, pw - 16.0 * sc,
				row_h - 4.0 * sc, 7.0 * sc);
			cairo_fill(cr);
		}
		double ix = px + 18.0 * sc, iy = ry + (row_h - 22.0 * sc) / 2.0;
		cairo_surface_t *ic = NULL;
		const char *name = "Use system default";
		char sub[256] = "Fall back to xdg-open";
		if (idx > 0 && st->picker_list && idx - 1 < st->picker_list->count) {
			struct desktop_entry *e = &st->picker_list->items[idx - 1];
			name = e->name ? e->name : e->id;
			snprintf(sub, sizeof(sub), "%s", e->id ? e->id : "");
			if (e->icon && e->icon[0] && st->icons)
				ic = pui_icon_cache_get(st->icons, e->icon, icon_px);
			if (!ic && st->icons)
				ic = pui_icon_cache_get_builtin(st->icons, "apps", icon_px, st->theme.fg_dim);
		} else if (st->icons) {
			ic = pui_icon_cache_get_builtin(st->icons, "settings", icon_px,
				st->theme.accent);
		}
		if (ic && cairo_image_surface_get_width(ic) > 0) {
			double iw = 22.0 * sc, ih = 22.0 * sc;
			double k = iw / (double)cairo_image_surface_get_width(ic);
			if (cairo_image_surface_get_height(ic) * k > ih)
				k = ih / (double)cairo_image_surface_get_height(ic);
			double dw = cairo_image_surface_get_width(ic) * k;
			double dh = cairo_image_surface_get_height(ic) * k;
			cairo_save(cr);
			cairo_translate(cr, ix + (iw - dw) / 2.0, iy + (ih - dh) / 2.0);
			cairo_scale(cr, k, k);
			cairo_set_source_surface(cr, ic, 0, 0);
			cairo_paint(cr);
			cairo_restore(cr);
		}
		double tx = ix + 30.0 * sc;
		double tw = px + pw - 16.0 * sc - tx;
		pui_draw_text(cr, st->config.font, sc * 0.95, name, tx, ry + 3.0 * sc,
			tw, row_h * 0.55, sel ? st->theme.fg : st->theme.fg, 0, true);
		pui_draw_text(cr, st->config.font, sc * 0.78, sub, tx, ry + row_h * 0.48,
			tw, row_h * 0.45, st->theme.fg_dim, 0, true);
	}
}

static void draw_settings(struct pui_app *app, cairo_t *cr, int width, int height, void *user) {
	(void)app;
	struct settings_state *st = user;
	double sc = ui_scale(st);
	double w = width, h = height;

	pui_rgba(cr, st->theme.bg);
	cairo_paint(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0);
	cairo_rectangle(cr, 0.5, 0.5, w - 1.0, h - 1.0);
	cairo_stroke(cr);

	/* ---------------- Sidebar */
	double pad = 12.0 * sc;
	double side_w = 200.0 * sc;
	if (side_w > w * 0.42) side_w = w * 0.42;
	st->side_w = side_w;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, 1.0, 1.0, side_w - 1.0, h - 2.0, 10.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_rectangle(cr, side_w, 1.0, 1.0, h - 2.0);
	cairo_fill(cr);

	st->search_x = pad * 0.75;
	st->search_y = 14.0 * sc;
	st->search_w = side_w - 2.0 * pad * 0.75;
	st->search_h = 30.0 * sc;
	draw_search_box(cr, st, sc);

	double sy = st->search_y + st->search_h + 12.0 * sc;
	double item_h = 32.0 * sc;
	st->pages_y = sy;
	st->page_item_h = item_h;
	for (int i = 0; i < PG_COUNT; i++) {
		double y = sy + (double)i * item_h;
		bool sel = i == st->page && !st->search[0];
		bool hov = i == st->hover_page && !sel;
		if (sel || hov) {
			pui_rgba(cr, sel ? st->theme.selection : st->theme.bg);
			pui_rrect(cr, 7.0 * sc, y + 2.0 * sc, side_w - 14.0 * sc, item_h - 4.0 * sc, 7.0 * sc);
			cairo_fill(cr);
		}
		if (sel) {
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, 7.0 * sc, y + 7.0 * sc, 3.0 * sc, item_h - 14.0 * sc, 1.5 * sc);
			cairo_fill(cr);
		}
		pui_draw_text(cr, st->config.font, sc * 0.96, pages[i].name, 18.0 * sc, y,
			side_w - 28.0 * sc, item_h, sel ? st->theme.fg : st->theme.fg_dim, 0, true);
	}

	/* ---------------- Content */
	double cx = side_w + 18.0 * sc;
	double cw = w - cx - 16.0 * sc;
	if (cw < 40.0) cw = 40.0;
	st->content_x = cx;
	st->content_w = cw;
	double footer_h = 30.0 * sc;

	/* Mode switch lives in the content header on both the page and search views. */
	draw_mode_toggle(cr, st, cx, 14.0 * sc, cx + cw, sc);
	double head_w = cw - st->mode_w - 10.0 * sc;
	if (head_w < 40.0 * sc)
		head_w = 40.0 * sc;

	if (st->search[0]) {
		/* Search results across all pages. */
		char sub[200];
		snprintf(sub, sizeof(sub), "%d setting%s match \"%.80s\"", st->nresults,
			st->nresults == 1 ? "" : "s", st->search);
		pui_draw_text(cr, st->config.font, sc * 1.3, "Search", cx, 14.0 * sc, head_w, 30.0 * sc,
			st->theme.fg, 0, true);
		pui_draw_text(cr, st->config.font, sc * 0.84, sub, cx, 43.0 * sc, head_w, 18.0 * sc,
			st->theme.fg_dim, 0, true);
		pui_rgba(cr, st->theme.border);
		cairo_rectangle(cr, cx, 66.0 * sc, cw, 1.0);
		cairo_fill(cr);
		double ry0 = 74.0 * sc;
		double row_h = 40.0 * sc;
		double avail = h - ry0 - footer_h - 6.0 * sc;
		if (avail < row_h) avail = row_h;
		int vis = (int)(avail / row_h);
		if (vis < 1) vis = 1;
		st->rows_y = ry0;
		st->row_h = row_h;
		st->rows_h = avail;
		st->vis_rows = vis;
		if (st->nresults == 0) {
			pui_draw_text(cr, st->config.font, sc, "No settings match your search.",
				cx, ry0 + 8.0 * sc, cw, row_h, st->theme.fg_dim, 0, true);
		} else {
			if (st->search_sel < st->scroll_top)
				st->scroll_top = st->search_sel;
			if (st->search_sel >= st->scroll_top + vis)
				st->scroll_top = st->search_sel - vis + 1;
			int max_top = st->nresults > vis ? st->nresults - vis : 0;
			if (st->scroll_top > max_top) st->scroll_top = max_top;
			if (st->scroll_top < 0) st->scroll_top = 0;
			for (int r = 0; r < vis; r++) {
				int idx = st->scroll_top + r;
				if (idx >= st->nresults)
					break;
				const struct srow *row = &pages[st->results[idx].page].rows[st->results[idx].row];
				double y = ry0 + (double)r * row_h;
				bool sel = idx == st->search_sel;
				bool hov = idx == st->hover_result && !sel;
				if (sel || hov) {
					pui_rgba(cr, sel ? st->theme.selection : st->theme.bg_alt);
					pui_rrect(cr, cx - 3.0 * sc, y + 2.0 * sc, cw + 6.0 * sc,
						row_h - 4.0 * sc, 8.0 * sc);
					cairo_fill(cr);
				}
				pui_draw_text(cr, st->config.font, sc, row->label, cx + 12.0 * sc, y,
					cw * 0.62, row_h, st->theme.fg, 0, true);
				pui_draw_text(cr, st->config.font, sc * 0.88, pages[st->results[idx].page].name,
					cx + cw * 0.62, y, cw * 0.36 - 12.0 * sc, row_h,
					st->theme.accent, 2, true);
			}
			if (st->nresults > vis) {
				double track_x = w - 9.0 * sc;
				double track_y = ry0 + 2.0 * sc;
				double track_h = (double)vis * row_h - 4.0 * sc;
				if (track_h > 4.0 * sc) {
					pui_rgba(cr, st->theme.bg_alt);
					pui_rrect(cr, track_x, track_y, 3.0 * sc, track_h, 1.5 * sc);
					cairo_fill(cr);
					double thumb_h = track_h * (double)vis / (double)st->nresults;
					if (thumb_h < 10.0 * sc) thumb_h = 10.0 * sc;
					double denom = (double)(st->nresults - vis);
					double thumb_y = track_y + (track_h - thumb_h) *
						(double)st->scroll_top / denom;
					pui_rgba(cr, st->theme.accent);
					pui_rrect(cr, track_x, thumb_y, 3.0 * sc, thumb_h, 1.5 * sc);
					cairo_fill(cr);
				}
			}
		}
		draw_footer(cr, st, width, height, sc);
		if (st->app_picker_open)
			draw_app_picker(cr, st, width, height, sc);
		return;
	}

	/* ---------------- Current page */
	const struct spage *pg = &pages[st->page];
	sync_visible_selection(st);
	if (st->selected >= pg->nrows)
		st->selected = pg->nrows > 0 ? pg->nrows - 1 : 0;
	if (st->selected < 0)
		st->selected = 0;

	pui_draw_text(cr, st->config.font, sc * 1.3, pg->name, cx, 14.0 * sc, head_w, 30.0 * sc,
		st->theme.fg, 0, true);
	pui_draw_text(cr, st->config.font, sc * 0.84, pg->subtitle, cx, 43.0 * sc, head_w, 18.0 * sc,
		st->theme.fg_dim, 0, true);
	pui_rgba(cr, st->theme.border);
	cairo_rectangle(cr, cx, 66.0 * sc, cw, 1.0);
	cairo_fill(cr);

	double ry0;
	if (st->page == PG_DESKTOP) {
		/* Layout cards in one horizontal row: 4 presets + Custom. */
		double gap = 7.0 * sc;
		double card_w = (cw - gap * (S_NCARDS - 1)) / (double)S_NCARDS;
		double card_h = 104.0 * sc;
		double card_y = 74.0 * sc;
		st->card_y = card_y;
		st->card_h = card_h;
		st->card_w = card_w;
		int active = active_layout(st);
		for (int i = 0; i < S_NCARDS; i++) {
			double x = cx + (double)i * (card_w + gap);
			st->card_x[i] = x;
			draw_layout_card(cr, st, i, x, card_y, card_w, card_h, i == active,
				i == st->hover_card);
		}
		ry0 = card_y + card_h + 10.0 * sc;
	} else if (st->page == PG_NIGHT) {
		pui_draw_text(cr, st->config.font, sc * 0.86,
			st->night_status[0] ? st->night_status : "Night light status unavailable",
			cx, 70.0 * sc, cw, 20.0 * sc, st->theme.accent, 0, true);
		ry0 = 94.0 * sc;
	} else if (st->page == PG_APPEARANCE) {
		double cards_bottom = draw_theme_cards(cr, st, cx, cw, sc);
		double pellets_bottom = draw_pellets(cr, st, cx, cw, sc, cards_bottom + 10.0 * sc);
		ry0 = pellets_bottom + 10.0 * sc;
	} else if (st->page == PG_DISPLAY) {
		ry0 = 74.0 * sc;
		if (st->display_dirty || st->display_armed) {
			double bottom = draw_display_banner(cr, st, cx, ry0, cw, sc);
			ry0 = bottom + 10.0 * sc;
		} else {
			st->disp_banner_y = 0;
			st->disp_banner_h = 0;
			st->disp_btn_primary_w = st->disp_btn_primary_h = 0;
			st->disp_btn_revert_w = st->disp_btn_revert_h = 0;
		}
	} else {
		ry0 = 74.0 * sc;
	}

	double row_h = 40.0 * sc;
	double avail = h - ry0 - footer_h - 6.0 * sc;
	if (avail < row_h) avail = row_h;
	int vis = (int)(avail / row_h);
	if (vis < 1) vis = 1;
	st->rows_y = ry0;
	st->row_h = row_h;
	st->rows_h = avail;
	st->vis_rows = vis;

	int n_draw = st->n_vis_rows;
	if (n_draw < 1)
		n_draw = 1;
	int sel_pos = st->n_vis_rows > 0 ? visible_pos(st, st->selected) : -1;
	if (sel_pos >= 0) {
		if (sel_pos < st->scroll_top)
			st->scroll_top = sel_pos;
		if (sel_pos >= st->scroll_top + vis)
			st->scroll_top = sel_pos - vis + 1;
	}
	int max_top = st->n_vis_rows > vis ? st->n_vis_rows - vis : 0;
	if (st->scroll_top > max_top)
		st->scroll_top = max_top;
	if (st->scroll_top < 0)
		st->scroll_top = 0;

	if (st->n_vis_rows == 0) {
		pui_draw_text(cr, st->config.font, sc, "No settings on this page in Normal mode.",
			cx + 12.0 * sc, ry0, cw - 24.0 * sc, row_h, st->theme.fg_dim, 0, true);
	} else {
		for (int r = 0; r < vis; r++) {
			int pos = st->scroll_top + r;
			if (pos >= st->n_vis_rows)
				break;
			int idx = st->vis_map[pos];
			const struct srow *row = &pg->rows[idx];
			double y = ry0 + (double)r * row_h;
			bool sel = idx == st->selected;
			bool hov = idx == st->hover && !sel;
			if (sel || hov) {
				pui_rgba(cr, sel ? st->theme.selection : st->theme.bg_alt);
				pui_rrect(cr, cx - 3.0 * sc, y + 2.0 * sc, cw + 6.0 * sc,
					row_h - 4.0 * sc, 8.0 * sc);
				cairo_fill(cr);
			}
			pui_draw_text(cr, st->config.font, sc, row->label, cx + 12.0 * sc, y,
				cw * 0.48, row_h, st->theme.fg, 0, true);
			draw_value_cell(cr, st, row, y, row_h, cx + cw * 0.50, cw * 0.50 - 12.0 * sc, sel);
		}
	}

	if (n_draw > vis) {
		double track_x = w - 9.0 * sc;
		double track_y = ry0 + 2.0 * sc;
		double track_h = (double)vis * row_h - 4.0 * sc;
		if (track_h > 4.0 * sc) {
			pui_rgba(cr, st->theme.bg_alt);
			pui_rrect(cr, track_x, track_y, 3.0 * sc, track_h, 1.5 * sc);
			cairo_fill(cr);
			double thumb_h = track_h * (double)vis / (double)n_draw;
			if (thumb_h < 10.0 * sc) thumb_h = 10.0 * sc;
			double denom = n_draw > vis ? (double)(n_draw - vis) : 1.0;
			double thumb_y = track_y + (track_h - thumb_h) *
				(double)st->scroll_top / denom;
			pui_rgba(cr, st->theme.accent);
			pui_rrect(cr, track_x, thumb_y, 3.0 * sc, thumb_h, 1.5 * sc);
			cairo_fill(cr);
		}
	}

	draw_footer(cr, st, width, height, sc);
	if (st->app_picker_open)
		draw_app_picker(cr, st, width, height, sc);
}

/* ------------------------------------------------------------ input */

static void trim_utf8(char *s) {
	size_t n = strlen(s);
	if (n == 0)
		return;
	n--;
	while (n > 0 && ((unsigned char)s[n] & 0xC0) == 0x80)
		n--;
	s[n] = 0;
}

static bool is_modifier_keysym(xkb_keysym_t sym) {
	switch (sym) {
	case XKB_KEY_Shift_L: case XKB_KEY_Shift_R:
	case XKB_KEY_Control_L: case XKB_KEY_Control_R:
	case XKB_KEY_Alt_L: case XKB_KEY_Alt_R:
	case XKB_KEY_Super_L: case XKB_KEY_Super_R:
	case XKB_KEY_Meta_L: case XKB_KEY_Meta_R:
	case XKB_KEY_ISO_Level3_Shift: case XKB_KEY_Caps_Lock:
	case XKB_KEY_Num_Lock:
		return true;
	default:
		return false;
	}
}

static void key_cb(struct pui_app *app, xkb_keysym_t sym, const char *text, uint32_t mods,
		bool pressed, void *user) {
	struct settings_state *st = user;
	if (!pressed)
		return;

	/* Default-app picker overlay captures navigation keys. */
	if (st->app_picker_open) {
		int total = 1 + (st->picker_list ? st->picker_list->count : 0);
		int vis = st->app_picker_vis > 0 ? st->app_picker_vis : 1;
		switch (sym) {
		case XKB_KEY_Escape:
			app_picker_close(st);
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_Up:
		case XKB_KEY_KP_Up:
			st->app_picker_sel = (st->app_picker_sel + total - 1) % total;
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_Down:
		case XKB_KEY_KP_Down:
			st->app_picker_sel = (st->app_picker_sel + 1) % total;
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_Home:
			st->app_picker_sel = 0;
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_End:
			st->app_picker_sel = total - 1;
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_Page_Up:
			st->app_picker_sel -= vis;
			if (st->app_picker_sel < 0) st->app_picker_sel = 0;
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_Page_Down:
			st->app_picker_sel += vis;
			if (st->app_picker_sel >= total) st->app_picker_sel = total - 1;
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_Return:
		case XKB_KEY_KP_Enter:
			app_picker_choose(st, st->app_picker_sel);
			return;
		default:
			return;
		}
	}

	/* Keybinding capture. */
	if (st->capturing_action[0]) {
		if (sym == XKB_KEY_Escape) {
			st->capturing_action[0] = 0;
			set_message(st, "ok", "Key capture cancelled");
			pui_app_request_redraw(app);
			return;
		}
		if (is_modifier_keysym(sym))
			return;
		char name[64] = "";
		if (xkb_keysym_get_name(sym, name, sizeof(name)) <= 0 || !name[0]) {
			set_message(st, "urgent", "Unsupported key");
			pui_app_request_redraw(app);
			return;
		}
		int ai = action_index(st->capturing_action);
		if (ai >= 0) {
			bool shift = (mods & (1u << 0)) != 0; /* Shift is modifier index 0 */
			if (shift)
				snprintf(st->binds[ai], sizeof(st->binds[ai]), "Shift+%.57s", name);
			else
				snprintf(st->binds[ai], sizeof(st->binds[ai]), "%s", name);
		}
		st->capturing_action[0] = 0;
		apply_keybinds(st);
		return;
	}

	/* Text editing. */
	if (st->editing_key[0]) {
		if (sym == XKB_KEY_Escape) {
			st->editing_key[0] = 0;
			set_message(st, "ok", "Edit cancelled");
			pui_app_request_redraw(app);
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			char key[64];
			snprintf(key, sizeof(key), "%s", st->editing_key);
			st->editing_key[0] = 0;
			const struct srow *erow = current_row_by_key(st, key);
			if (erow && (erow->kind == K_INT || erow->kind == K_FLOAT))
				apply_numeric_edit(st, erow, st->edit_buf);
			else
				apply_value(st, key, st->edit_buf);
			return;
		}
		if (sym == XKB_KEY_BackSpace) {
			trim_utf8(st->edit_buf);
			pui_app_request_redraw(app);
			return;
		}
		if (text && *text && (mods & ((1u << 2) | (1u << 3))) == 0 /* Control/Alt */) {
			size_t cur = strlen(st->edit_buf);
			size_t add = strlen(text);
			if (cur + add + 1 < sizeof(st->edit_buf)) {
				memcpy(st->edit_buf + cur, text, add + 1);
				pui_app_request_redraw(app);
			}
			return;
		}
		return;
	}

	/* Search typing. */
	if (st->search_focus) {
		if (sym == XKB_KEY_Escape) {
			st->search_focus = false;
			st->search[0] = 0;
			st->search_sel = 0;
			st->nresults = 0;
			st->scroll_top = 0;
			pui_app_request_redraw(app);
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			if (st->nresults > 0)
				jump_to_result(st, st->search_sel);
			return;
		}
		if (sym == XKB_KEY_Up || sym == XKB_KEY_KP_Up) {
			if (st->nresults > 0) {
				st->search_sel = (st->search_sel + st->nresults - 1) % st->nresults;
				pui_app_request_redraw(app);
			}
			return;
		}
		if (sym == XKB_KEY_Down || sym == XKB_KEY_KP_Down) {
			if (st->nresults > 0) {
				st->search_sel = (st->search_sel + 1) % st->nresults;
				pui_app_request_redraw(app);
			}
			return;
		}
		if (sym == XKB_KEY_BackSpace) {
			trim_utf8(st->search);
			search_update(st);
			pui_app_request_redraw(app);
			return;
		}
		if (text && *text && (mods & ((1u << 2) | (1u << 3))) == 0 /* Control/Alt */) {
			size_t cur = strlen(st->search);
			size_t add = strlen(text);
			if (cur + add + 1 < sizeof(st->search)) {
				memcpy(st->search + cur, text, add + 1);
				search_update(st);
				pui_app_request_redraw(app);
			}
			return;
		}
		return;
	}

	/* Display Apply / Keep / Revert keys. On the Display page with a pending
	 * change, Enter applies (or keeps while armed) and Esc reverts instead of
	 * closing the window. */
	if (st->page == PG_DISPLAY && !st->search[0] &&
	    (st->display_dirty || st->display_armed)) {
		if (sym == XKB_KEY_Escape) {
			display_revert(st);
			return;
		}
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) {
			display_apply(st);
			return;
		}
	}

	/* Any key other than Enter/space disarms a pending power confirmation. */
	if (st->confirm_action[0] && sym != XKB_KEY_Return &&
	    sym != XKB_KEY_KP_Enter && sym != XKB_KEY_space) {
		st->confirm_action[0] = 0;
		st->message[0] = 0;
		pui_app_request_redraw(app);
	}

	/* While a search is shown, navigation walks the results list. */
	if (st->search[0]) {
		switch (sym) {
		case XKB_KEY_Escape:
			st->search[0] = 0;
			st->search_focus = false;
			st->nresults = 0;
			st->scroll_top = 0;
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_Up:
		case XKB_KEY_KP_Up:
			if (st->nresults > 0) {
				st->search_sel = (st->search_sel + st->nresults - 1) % st->nresults;
				pui_app_request_redraw(app);
			}
			return;
		case XKB_KEY_Down:
		case XKB_KEY_KP_Down:
			if (st->nresults > 0) {
				st->search_sel = (st->search_sel + 1) % st->nresults;
				pui_app_request_redraw(app);
			}
			return;
		case XKB_KEY_Return:
		case XKB_KEY_KP_Enter:
			if (st->nresults > 0)
				jump_to_result(st, st->search_sel);
			return;
		case XKB_KEY_BackSpace:
			trim_utf8(st->search);
			search_update(st);
			if (!st->search[0]) {
				st->search_focus = false;
				st->nresults = 0;
			}
			pui_app_request_redraw(app);
			return;
		case XKB_KEY_slash:
			st->search_focus = true;
			pui_app_request_redraw(app);
			return;
		default:
			if (text && *text && (mods & ((1u << 2) | (1u << 3))) == 0) {
				st->search_focus = true;
				size_t cur = strlen(st->search);
				size_t add = strlen(text);
				if (cur + add + 1 < sizeof(st->search)) {
					memcpy(st->search + cur, text, add + 1);
					search_update(st);
				}
				pui_app_request_redraw(app);
				return;
			}
			return;
		}
	}

	const struct spage *pg = &pages[st->page];
	switch (sym) {
	case XKB_KEY_Escape:
		pui_app_quit(app);
		return;
	case XKB_KEY_slash:
		st->search_focus = true;
		st->search[0] = 0;
		st->search_sel = 0;
		st->nresults = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_m:
		set_mode(st, !st->config.settings_advanced);
		return;
	case XKB_KEY_Tab:
		if (mods & (1u << 0))
			goto_page(st, (st->page + PG_COUNT - 1) % PG_COUNT);
		else
			goto_page(st, (st->page + 1) % PG_COUNT);
		return;
	case XKB_KEY_ISO_Left_Tab:
		goto_page(st, (st->page + PG_COUNT - 1) % PG_COUNT);
		return;
	case XKB_KEY_Page_Down:
		goto_page(st, (st->page + 1) % PG_COUNT);
		return;
	case XKB_KEY_Page_Up:
		goto_page(st, (st->page + PG_COUNT - 1) % PG_COUNT);
		return;
	case XKB_KEY_Down:
	case XKB_KEY_KP_Down:
		if (st->n_vis_rows > 0) {
			int pos = visible_pos(st, st->selected);
			pos = pos < 0 ? 0 : (pos + 1) % st->n_vis_rows;
			st->selected = st->vis_map[pos];
		}
		st->message[0] = 0;
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_Up:
	case XKB_KEY_KP_Up:
		if (st->n_vis_rows > 0) {
			int pos = visible_pos(st, st->selected);
			pos = pos < 0 ? st->n_vis_rows - 1
				: (pos + st->n_vis_rows - 1) % st->n_vis_rows;
			st->selected = st->vis_map[pos];
		}
		st->message[0] = 0;
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_Home:
		if (st->n_vis_rows > 0)
			st->selected = st->vis_map[0];
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_End:
		if (st->n_vis_rows > 0)
			st->selected = st->vis_map[st->n_vis_rows - 1];
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_Left:
	case XKB_KEY_KP_Left:
		adjust_row(st, st->selected, -1, false);
		return;
	case XKB_KEY_Right:
	case XKB_KEY_KP_Right:
		adjust_row(st, st->selected, 1, false);
		return;
	case XKB_KEY_Return:
	case XKB_KEY_KP_Enter:
	case XKB_KEY_space:
		adjust_row(st, st->selected, 0, true);
		return;
	default:
		break;
	}
	(void)pg;
}

static void pointer_button_cb(struct pui_app *app, double x, double y, uint32_t button,
		bool pressed, void *user) {
	struct settings_state *st = user;
	if (!pressed || button != 0x110) /* BTN_LEFT */
		return;

	if (st->app_picker_open) {
		st->search_focus = false;
		double sc = ui_scale(st);
		if (x < st->picker_x || x > st->picker_x + st->picker_w ||
		    y < st->picker_y || y > st->picker_y + st->picker_h) {
			app_picker_close(st);
			pui_app_request_redraw(app);
			return;
		}
		double ry0 = st->picker_y + 52.0 * sc;
		if (y >= ry0 && st->picker_row_h > 0) {
			int r = (int)((y - ry0) / st->picker_row_h);
			int idx = st->app_picker_scroll + r;
			int total = 1 + (st->picker_list ? st->picker_list->count : 0);
			if (r >= 0 && r < st->app_picker_vis && idx >= 0 && idx < total) {
				st->app_picker_sel = idx;
				app_picker_choose(st, idx);
			}
		}
		return;
	}

	/* Search box. */
	if (x >= st->search_x && x <= st->search_x + st->search_w &&
	    y >= st->search_y && y <= st->search_y + st->search_h) {
		st->search_focus = true;
		st->confirm_action[0] = 0;
		pui_app_request_redraw(app);
		return;
	}
	/* Normal / Advanced mode toggle in the content header. */
	int mode = mode_hit(st, x, y);
	if (mode) {
		st->search_focus = false;
		st->editing_key[0] = 0;
		st->capturing_action[0] = 0;
		st->confirm_action[0] = 0;
		set_mode(st, mode == 2);
		return;
	}
	/* Sidebar pages. */
	if (x < st->side_w) {
		int idx = (int)((y - st->pages_y) / st->page_item_h);
		if (idx >= 0 && idx < PG_COUNT && (idx != st->page || st->search[0])) {
			goto_page(st, idx);
		} else if (st->search_focus) {
			st->search_focus = false;
			pui_app_request_redraw(app);
		}
		return;
	}
	/* Numeric preset chips in the footer. */
	if (st->npresets_shown > 0 && st->preset_key[0] && !st->search[0]) {
		for (int i = 0; i < st->npresets_shown; i++) {
			if (x >= st->preset_rect_x[i] &&
			    x <= st->preset_rect_x[i] + st->preset_rect_w[i] &&
			    y >= st->preset_rect_y[i] &&
			    y <= st->preset_rect_y[i] + st->preset_rect_h[i]) {
				st->search_focus = false;
				st->confirm_action[0] = 0;
				apply_value(st, st->preset_key, st->preset_vals[i]);
				pui_app_request_redraw(app);
				return;
			}
		}
	}
	/* Display banner buttons (Apply/Keep, Revert) sit above the settings rows. */
	if (st->page == PG_DISPLAY && !st->search[0] &&
	    (st->display_dirty || st->display_armed)) {
		if (x >= st->disp_btn_primary_x &&
		    x <= st->disp_btn_primary_x + st->disp_btn_primary_w &&
		    y >= st->disp_btn_primary_y &&
		    y <= st->disp_btn_primary_y + st->disp_btn_primary_h) {
			st->search_focus = false;
			st->confirm_action[0] = 0;
			display_apply(st);
			return;
		}
		if (x >= st->disp_btn_revert_x &&
		    x <= st->disp_btn_revert_x + st->disp_btn_revert_w &&
		    y >= st->disp_btn_revert_y &&
		    y <= st->disp_btn_revert_y + st->disp_btn_revert_h) {
			st->search_focus = false;
			st->confirm_action[0] = 0;
			display_revert(st);
			return;
		}
		if (st->disp_banner_h > 0 && y >= st->disp_banner_y &&
		    y < st->disp_banner_y + st->disp_banner_h)
			return;
	}
	/* Appearance theme cards and palette pellets sit above the settings rows. */
	if (st->page == PG_APPEARANCE && !st->search[0]) {
		if (y >= st->tcard_y && y < st->tcard_y + st->tcard_h) {
			for (int i = 0; i < S_TCARDS; i++) {
				if (x >= st->tcard_x[i] && x <= st->tcard_x[i] + st->tcard_w) {
					st->search_focus = false;
					st->confirm_action[0] = 0;
					st->selected = 0;
					apply_value(st, "theme", theme_card_ids[i]);
					return;
				}
			}
		}
		for (int i = 0; i < st->npellets && i < S_MAX_PELLETS; i++) {
			if (x >= st->pellet_rect_x[i] &&
			    x <= st->pellet_rect_x[i] + st->pellet_rect_w[i] &&
			    y >= st->pellet_rect_y[i] &&
			    y <= st->pellet_rect_y[i] + st->pellet_rect_h[i]) {
				st->search_focus = false;
				st->confirm_action[0] = 0;
				st->selected = 1;
				apply_value(st, "palette", st->pellets[i]);
				return;
			}
		}
	}
	/* Desktop layout cards sit above the settings rows. */
	if (st->page == PG_DESKTOP && !st->search[0] &&
	    y >= st->card_y && y < st->card_y + st->card_h) {
		for (int i = 0; i < S_NCARDS; i++) {
			if (x >= st->card_x[i] && x <= st->card_x[i] + st->card_w) {
				if (st->search_focus) {
					st->search_focus = false;
					pui_app_request_redraw(app);
				}
				st->confirm_action[0] = 0;
				apply_layout(st, i);
				return;
			}
		}
	}
	if (y < st->rows_y || y >= st->rows_y + st->rows_h) {
		/* Clicks outside interactive rows disarm a pending confirmation. */
		if (st->search_focus) {
			st->search_focus = false;
			pui_app_request_redraw(app);
		}
		if (st->confirm_action[0]) {
			st->confirm_action[0] = 0;
			st->message[0] = 0;
			pui_app_request_redraw(app);
		}
		return;
	}
	if (st->search[0]) {
		/* Search results. */
		int r = (int)((y - st->rows_y) / st->row_h);
		int idx = st->scroll_top + r;
		if (idx >= 0 && idx < st->nresults)
			jump_to_result(st, idx);
		return;
	}
	const struct spage *pg = &pages[st->page];
	int r = (int)((y - st->rows_y) / st->row_h);
	int pos = st->scroll_top + r;
	if (pos < 0 || pos >= st->n_vis_rows)
		return;
	int idx = st->vis_map[pos];
	if (idx != st->selected)
		st->confirm_action[0] = 0;
	st->selected = idx;
	st->message[0] = 0;
	const struct srow *row = &pg->rows[idx];
	/* The value cell occupies the right half of the row (see draw_value_cell).
	 * Hit-test the arrows against that cell, not the whole row: clicking the
	 * left "<" half must decrement and the right ">" half must increment. */
	double sc = ui_scale(st);
	double vx = st->content_x + st->content_w * 0.50;
	double vw = st->content_w * 0.50 - 12.0 * sc;
	if (vw < 1.0) vw = 1.0;
	double vrel = (x - vx) / vw;
	bool in_value = x >= vx;
	if (row->kind == K_BOOL || row->kind == K_POWER || row->kind == K_IPC ||
	    row->kind == K_APP) {
		if (in_value)
			adjust_row(st, idx, 0, true);
	} else if (row->kind == K_INT || row->kind == K_FLOAT) {
		if (in_value) {
			if (vrel < 0.28)
				adjust_row(st, idx, -1, false);
			else if (vrel > 0.72)
				adjust_row(st, idx, 1, false);
			else
				start_numeric_edit(st, row);
		}
	} else if (row->kind == K_ENUM) {
		if (in_value)
			adjust_row(st, idx, vrel < 0.5 ? -1 : 1, false);
	} else if (row->kind == K_TEXT || row->kind == K_KEYBIND) {
		adjust_row(st, idx, 0, true);
	}
	pui_app_request_redraw(app);
}

static void pointer_motion_cb(struct pui_app *app, double x, double y, void *user) {
	struct settings_state *st = user;
	if (st->app_picker_open) {
		int hov_p = -1;
		double sc = ui_scale(st);
		double ry0 = st->picker_y + 52.0 * sc;
		if (x >= st->picker_x && x <= st->picker_x + st->picker_w &&
		    y >= ry0 && y <= st->picker_y + st->picker_h && st->picker_row_h > 0) {
			int r = (int)((y - ry0) / st->picker_row_h);
			int idx = st->app_picker_scroll + r;
			int total = 1 + (st->picker_list ? st->picker_list->count : 0);
			if (r >= 0 && r < st->app_picker_vis && idx >= 0 && idx < total)
				 hov_p = idx;
		}
		if (hov_p != st->hover_picker) {
			st->hover_picker = hov_p;
			pui_app_request_redraw(app);
		}
		return;
	}
	int hov = -1, hov_page = -1, hov_card = -1, hov_res = -1;
	int hov_preset = -1;
	int hov_tcard = -1, hov_pellet = -1, hov_disp = 0;
	int hov_mode = mode_hit(st, x, y);
	bool hov_search = x >= st->search_x && x <= st->search_x + st->search_w &&
		y >= st->search_y && y <= st->search_y + st->search_h;
	if (st->page == PG_DISPLAY && !st->search[0] &&
	    (st->display_dirty || st->display_armed)) {
		if (x >= st->disp_btn_primary_x &&
		    x <= st->disp_btn_primary_x + st->disp_btn_primary_w &&
		    y >= st->disp_btn_primary_y &&
		    y <= st->disp_btn_primary_y + st->disp_btn_primary_h)
			hov_disp = 1;
		else if (x >= st->disp_btn_revert_x &&
		    x <= st->disp_btn_revert_x + st->disp_btn_revert_w &&
		    y >= st->disp_btn_revert_y &&
		    y <= st->disp_btn_revert_y + st->disp_btn_revert_h)
			hov_disp = 2;
	}
	if (x < st->side_w) {
		int idx = (int)((y - st->pages_y) / st->page_item_h);
		if (idx >= 0 && idx < PG_COUNT)
			hov_page = idx;
	} else if (st->page == PG_APPEARANCE && !st->search[0]) {
		if (y >= st->tcard_y && y < st->tcard_y + st->tcard_h) {
			for (int i = 0; i < S_TCARDS; i++)
				if (x >= st->tcard_x[i] && x <= st->tcard_x[i] + st->tcard_w)
					hov_tcard = i;
		}
		for (int i = 0; i < st->npellets && i < S_MAX_PELLETS; i++) {
			if (x >= st->pellet_rect_x[i] &&
			    x <= st->pellet_rect_x[i] + st->pellet_rect_w[i] &&
			    y >= st->pellet_rect_y[i] &&
			    y <= st->pellet_rect_y[i] + st->pellet_rect_h[i])
				hov_pellet = i;
		}
	}
	bool in_rows = x >= st->side_w && y >= st->rows_y && y < st->rows_y + st->rows_h;
	if (in_rows) {
		int r = (int)((y - st->rows_y) / st->row_h);
		int pos = st->scroll_top + r;
		if (st->search[0]) {
			if (pos >= 0 && pos < st->nresults)
				hov_res = pos;
		} else if (pos >= 0 && pos < st->n_vis_rows) {
			hov = st->vis_map[pos];
		}
	}
	if (st->page == PG_DESKTOP && !st->search[0] &&
	    y >= st->card_y && y < st->card_y + st->card_h) {
		for (int i = 0; i < S_NCARDS; i++)
			if (x >= st->card_x[i] && x <= st->card_x[i] + st->card_w)
				hov_card = i;
	}
	if (st->npresets_shown > 0 && st->preset_key[0] && !st->search[0]) {
		for (int i = 0; i < st->npresets_shown; i++)
			if (x >= st->preset_rect_x[i] &&
			    x <= st->preset_rect_x[i] + st->preset_rect_w[i] &&
			    y >= st->preset_rect_y[i] &&
			    y <= st->preset_rect_y[i] + st->preset_rect_h[i])
				 hov_preset = i;
	}
	if (hov != st->hover || hov_page != st->hover_page || hov_card != st->hover_card ||
	    hov_res != st->hover_result || hov_search != st->hover_search ||
	    hov_preset != st->hover_preset ||
	    hov_tcard != st->hover_tcard || hov_pellet != st->hover_pellet ||
	    hov_disp != st->hover_disp_btn || hov_mode != st->hover_mode) {
		st->hover = hov;
		st->hover_page = hov_page;
		st->hover_card = hov_card;
		st->hover_result = hov_res;
		st->hover_search = hov_search;
		st->hover_tcard = hov_tcard;
		st->hover_pellet = hov_pellet;
		st->hover_disp_btn = hov_disp;
		st->hover_mode = hov_mode;
		st->hover_preset = hov_preset;
		(void)app;
		pui_app_request_redraw(app);
	}
}

static void pointer_axis_cb(struct pui_app *app, double x, double y, uint32_t axis,
		double value, void *user) {
	(void)x; (void)y;
	if (axis != 0) /* vertical */
		return;
	struct settings_state *st = user;
	if (st->app_picker_open) {
		int total = 1 + (st->picker_list ? st->picker_list->count : 0);
		st->app_picker_sel += value < 0 ? 1 : -1;
		if (st->app_picker_sel < 0) st->app_picker_sel = 0;
		if (st->app_picker_sel >= total) st->app_picker_sel = total - 1;
		pui_app_request_redraw(app);
		return;
	}
	if (st->search[0] || st->editing_key[0] || st->capturing_action[0])
		return;
	/* Wheel scrolls the settings list: move the selected row (the list view
	 * follows the selection), never change the selected row's value. */
	int dir = value < 0 ? 1 : -1;
	if (st->n_vis_rows > 0) {
		int pos = visible_pos(st, st->selected);
		if (pos < 0)
			pos = dir > 0 ? 0 : st->n_vis_rows - 1;
		else
			pos = dir > 0 ? (pos + 1) % st->n_vis_rows
				: (pos + st->n_vis_rows - 1) % st->n_vis_rows;
		st->selected = st->vis_map[pos];
		st->message[0] = 0;
		st->confirm_action[0] = 0;
	}
	pui_app_request_redraw(app);
}

static volatile sig_atomic_t g_quit_signal = 0;

static void quit_signal_cb(int sig) {
	(void)sig;
	g_quit_signal = 1;
}

static void closed_cb(struct pui_app *app, void *user) {
	struct settings_state *st = user;
	/* Closing the window without pressing Keep reverts applied display changes. */
	if (st->display_armed)
		display_revert(st);
	pui_app_quit(app);
}

static const struct pui_callbacks settings_callbacks = {
	.draw = draw_settings,
	.key = key_cb,
	.pointer_button = pointer_button_cb,
	.pointer_motion = pointer_motion_cb,
	.pointer_axis = pointer_axis_cb,
	.closed = closed_cb,
};

/* ------------------------------------------------------------ main */

static void usage(void) {
	printf("Usage: polaris-settings [options]\n"
		"  --section NAME   open Desktop|Bar|Windows|Tiled windows|Rules|Personalization|"
		"Display|Input|Keybinds|Apps|Services|Extras|Night light|System\n"
		"                   (Rules is Window rules; Appearance is Personalization)\n"
		"  --print          print current config values and exit\n"
		"  --version        print version\n"
		"  --help           show this help\n");
}

static int print_values(const struct settings_state *st) {
	for (int s = 0; s < PG_COUNT; s++) {
		printf("[%s]\n", pages[s].name);
		for (int r = 0; r < pages[s].nrows; r++) {
			char val[1024];
			get_row_value(st, &pages[s].rows[r], val, sizeof(val));
			printf("%s = %s\n", pages[s].rows[r].key, val);
		}
	}
	return 0;
}

static bool section_matches(int page, const char *name) {
	if (!name)
		return false;
	if (strcasecmp(pages[page].name, name) == 0)
		return true;
	if (pages[page].alias && strcasecmp(pages[page].alias, name) == 0)
		return true;
	if (page == PG_NIGHT && strcasecmp(name, "nightlight") == 0)
		return true;
	if (page == PG_SERVICES && strcasecmp(name, "notifications") == 0)
		return true;
	return false;
}

int main(int argc, char **argv) {
	signal(SIGPIPE, SIG_IGN);
	plog_set_prog("polaris-settings");
	plog_set_level_from_env();
	struct settings_state *st = xcalloc(1, sizeof(*st));
	if (!st)
		return 1;
	st->hover = -1;
	st->hover_page = -1;
	st->hover_card = -1;
	st->hover_result = -1;
	st->hover_tcard = -1;
	st->hover_pellet = -1;
	st->hover_disp_btn = 0;
	char *dir = polaris_config_dir();
	char *cfgpath = dir ? path_join(dir, "config") : NULL;
	pconfig_defaults(&st->config);
	if (cfgpath)
		pconfig_load(&st->config, cfgpath);
	free(cfgpath);
	free(dir);
	ptheme_load_config(&st->theme, &st->config);
	pellets_discover(st);
	binds_init(st);
	st->selected = 0;

	bool print_only = false;
	for (int i = 1; i < argc; i++) {
		if (strcmp(argv[i], "--help") == 0) {
			usage();
			free(st);
			return 0;
		} else if (strcmp(argv[i], "--version") == 0) {
			printf("polaris-settings %s\n", POLARIS_VERSION);
			free(st);
			return 0;
		} else if (strcmp(argv[i], "--print") == 0) {
			print_only = true;
		} else if (strcmp(argv[i], "--section") == 0 && i + 1 < argc) {
			const char *name = argv[++i];
			bool found = false;
			for (int s = 0; s < PG_COUNT; s++)
				if (section_matches(s, name)) {
					st->page = s;
					found = true;
					break;
				}
			if (!found) {
				fprintf(stderr, "polaris-settings: unknown section '%s'\n", name);
				free(st);
				return 2;
			}
		} else {
			fprintf(stderr, "polaris-settings: unknown option '%s'\n", argv[i]);
			usage();
			free(st);
			return 2;
		}
	}
	if (print_only)
		return print_values(st);

	refresh_night_status(st);
	double sc = ui_scale(st);
	int pref_w = (int)lround(760.0 * sc);
	int pref_h = (int)lround(560.0 * sc);
	st->icons = pui_icon_cache_create();
	st->app = pui_app_create("polaris-settings", "Polaris Settings", pref_w, pref_h,
		&settings_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-settings: cannot create Wayland window");
		pui_icon_cache_destroy(st->icons);
		free(st);
		return 1;
	}
	/* SIGTERM/SIGINT/SIGHUP (session end, kill) break the loop so an applied
	 * but unconfirmed Display change is reverted before exiting. */
	struct sigaction sa;
	memset(&sa, 0, sizeof(sa));
	sa.sa_handler = quit_signal_cb;
	sigemptyset(&sa.sa_mask);
	sigaction(SIGTERM, &sa, NULL);
	sigaction(SIGINT, &sa, NULL);
	sigaction(SIGHUP, &sa, NULL);

	pui_app_request_redraw(st->app);
	{
		int active = 0, rem = 0;
		char res[16] = "";
		if (display_status_remote(&active, &rem, res, sizeof(res)) && active) {
			st->display_armed = true;
			st->display_remote = true;
			st->display_remaining = rem;
			st->display_deadline_ms = mono_ms() + (int64_t)rem * 1000;
			set_message(st, "ok", "Display changes applied - keep them?");
		}
	}
	while (!pui_app_should_quit(st->app) && !g_quit_signal) {
		int timeout = -1;
		if (st->display_armed) {
			if (st->display_remote) {
				/* Poll the compositor's countdown; it reverts on its own. */
				timeout = 200;
			} else {
				int64_t left = st->display_deadline_ms - mono_ms();
				if (left <= 0) {
					display_revert(st);
					continue;
				}
				/* Wake for the countdown (at least once a second) and at the deadline. */
				int64_t next_tick = left % 1000;
				if (next_tick == 0)
					next_tick = 1000;
				timeout = (int)(next_tick > 1000 ? 1000 : next_tick);
			}
		}
		if (pui_app_iterate(st->app, timeout) < 0)
			break;
		if (g_quit_signal)
			break;
		if (st->display_armed) {
			if (st->display_remote) {
				display_poll_remote(st);
			} else {
				int64_t left = st->display_deadline_ms - mono_ms();
				if (left <= 0) {
					display_revert(st);
				} else {
					int rem = (int)((left + 999) / 1000);
					if (rem != st->display_remaining) {
						st->display_remaining = rem;
						pui_app_request_redraw(st->app);
					}
				}
			}
		}
	}
	/* Exiting the app (Esc, window close, compositor shutdown) without Keep
	 * reverts an applied display change. */
	if (st->display_armed)
		display_revert(st);
	app_picker_close(st);
	pui_icon_cache_destroy(st->icons);
	pui_app_destroy(st->app);
	free(st);
	return 0;
}
