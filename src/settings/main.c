#include "ui.h"
#include "util.h"
#include "log.h"
#include "config.h"
#include "theme.h"
#include "shellstyle.h"
#include "ipc.h"
#include "icons.h"
#include "desktop.h"
#include "locklayout.h"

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

#define SETTINGS_WIN_W 760.0
#define SETTINGS_WIN_H 560.0
#define SETTINGS_MIN_W 418 /* 0.55 scale floor of the 760x560 layout */
#define SETTINGS_MIN_H 308
#define S_MAX_PELLETS 10
#define S_MAX_BINDS 34
#define S_MAX_RESULTS 48
#define S_MAX_VROWS 64
#define S_SEARCH_LEN 96
#define S_NPRESETS 2
#define S_PI 3.14159265358979323846
#define S_NCARDS (S_NPRESETS + 1) /* presets followed by "Custom" */

enum skind { K_FLOAT, K_INT, K_BOOL, K_ENUM, K_TEXT, K_KEYBIND, K_POWER, K_IPC, K_APP, K_COLOR,
	K_LIST }; /* K_LIST: cycle through a discovered names list (icons/cursors) */

struct srow {
	const char *label;      /* plain display name (never a raw key) */
	const char *desc;       /* short help line under the label */
	const char *key;
	enum skind kind;
	double min, max, step;
	const char *const *enums;
	int nenums;
	const char *tab;        /* tab inside the page, NULL = first tab */
	bool advanced;          /* shown only in Advanced mode */
};
/* Row literals: { label, desc, key, kind, min, max, step, enums, nenums, tab, adv } */

struct spage {
	const char *name;
	const char *alias; /* optional alternate name for --section */
	const char *subtitle;
	const struct srow *rows;
	int nrows;
	const char *const *tabs; /* tab labels, or NULL */
	int ntabs;
};

enum page_id {
	PG_LAYOUT = 0, PG_APPEARANCE, PG_WALLPAPER, PG_TASKBAR, PG_WINDOWS,
	PG_DISPLAY, PG_INPUT, PG_SHORTCUTS, PG_NOTIFICATIONS, PG_QUICK,
	PG_APPS, PG_POWER, PG_LOCK, PG_SYSTEM, PG_COUNT
};
/* Lock Screen page: card slots that can be selected, dragged and resized. */
#define S_LOCK_UNDO 8
#define S_LOCK_MIN_CARD 0.05
/* Tabs inside a page (row.tab). NULL tab rows belong to the first tab. */
static const char *const tabs_appearance[] = { "Theme", "Effects", "Fonts & icons", "Shell" };
static const char *const tabs_taskbar[] = { "General", "Look", "Items" };
static const char *const tabs_windows[] = { "General", "Tiling", "Focus", "Rules" };
static const char *const tabs_input[] = { "Mouse", "Touchpad", "Keyboard" };

static const char *const enum_barpos[] = { "bottom", "top", "left", "right" };
static const char *const enum_baralign[] = { "center", "left", "right" };
static const char *const enum_modifier[] = { "auto", "super", "alt" };
static const char *const enum_xwayland[] = { "auto", "off" };
static const char *const enum_lid[] = { "ignore", "suspend", "lock" };
static const char *const enum_night[] = { "off", "on", "auto" };
static const char *const enum_theme[] = { "white", "black", "system" };
static const char *const enum_shell_theme[] = { "white", "black", "wallpaper" };
static const char *const enum_accel[] = { "adaptive", "flat" };
static const char *const enum_taskbar_style[] = { "modern", "classic" };
static const char *const enum_focus[] = { "click", "follow" };
static const char *const enum_tiling_layout[] = { "dwindle", "master-stack", "columns", "grid" };
static const char *const enum_placement[] = { "smart", "center" };
static const char *const enum_focus_stealing[] = { "off", "low", "high" };
static const char *const enum_fit[] = { "cover", "contain", "stretch", "center", "tile" };
static const char *const enum_blur_mode[] = { "cached", "live", "hybrid" };
static const char *const enum_start_menu[] = { "auto", "nova", "orbit" };
static const char *const enum_bar_len[] = { "fill", "fit", "custom" };
static const char *const enum_bar_bg[] = { "default", "opaque", "translucent" };
static const char *const enum_bar_vis[] = { "always", "autohide", "dodge", "below" };
static const char *const enum_bar_edge[] = { "bottom", "top", "left", "right" };
static const char *const enum_notif_pos[] = { "top-right", "top-left", "bottom-right", "bottom-left" };
static const char *const enum_notif_style[] = { "card", "compact" };
static const char *const enum_notif_urgency[] = { "all", "normal", "critical" };
#define S_TCARDS 3
static const char *const theme_card_ids[S_TCARDS] = { "white", "black", "system" };
static const char *const theme_card_labels[S_TCARDS] = { "White", "Black", "System (default)" };
static const char *const shell_card_ids[S_TCARDS] = { "white", "black", "wallpaper" };
static const char *const shell_card_labels[S_TCARDS] = { "White", "Black", "Wallpaper" };

static const struct srow rows_layout[] = {
	{ "Start menu style", "Choose the layout of the start menu", "start_menu_style", K_ENUM, 0, 0, 1, enum_start_menu, 3, NULL, false },
};
static const struct srow rows_appearance[] = {
	{ "Theme", "Light, dark or follow the system", "theme", K_ENUM, 0, 0, 1, enum_theme, 3, "Theme", false },
	{ "Colour palette", "Accent colour scheme for the whole desktop", "palette", K_ENUM, 0, 0, 1, NULL, 0, "Theme", false },
	{ "Accent colour", "Transparent shows the palette colour", "accent_color", K_COLOR, 0, 0, 0, NULL, 0, "Theme", false },
	{ "Glass effects", "Blurred backdrop for Polaris Shell surfaces and windows", "glass", K_BOOL, 0, 0, 0, NULL, 0, "Effects", false },
	{ "Glass strength", "How clear the glass surfaces are", "glass_strength", K_INT, 0, 100, 5, NULL, 0, "Effects", false },
	{ "Animations", "Animate windows and panels", "animations", K_BOOL, 0, 0, 0, NULL, 0, "Effects", false },
	{ "Reduced motion", "Clock digits change instantly instead of flipping", "reduced_motion", K_BOOL, 0, 0, 0, NULL, 0, "Effects", false },
	{ "Blur quality", "Live, cached or hybrid background blur", "blur_mode", K_ENUM, 0, 0, 1, enum_blur_mode, 3, "Effects", false },
	{ "Solid when fullscreen", "Fullscreen windows are fully opaque with no blur", "window_solid_fullscreen", K_BOOL, 0, 0, 0, NULL, 0, "Effects", false },
	{ "Blur passes", "More passes means softer blur", "blur_passes", K_INT, 1, 6, 1, NULL, 0, "Effects", true },
	{ "Blur radius", "Size of the blurred area", "blur_radius", K_INT, 1, 32, 1, NULL, 0, "Effects", true },
	{ "Menu corner radius", "Corner rounding for menus", "menu_radius", K_INT, 0, 24, 1, NULL, 0, "Effects", true },
	{ "Menu opacity", "How transparent menus are", "menu_opacity", K_INT, 30, 100, 5, NULL, 0, "Effects", true },
	{ "Font", "Interface font and size", "font", K_TEXT, 0, 0, 0, NULL, 0, "Fonts & icons", false },
	{ "Icon theme", "Installed icon themes, plus automatic (empty)", "icon_theme", K_LIST, 0, 0, 0, NULL, 0, "Fonts & icons", false },
	{ "Start button icon", "Path or icon name for the Start button", "app_icon", K_TEXT, 0, 0, 0, NULL, 0, "Fonts & icons", false },
	{ "Cursor theme", "Installed cursor themes, plus system default (empty)", "cursor_theme", K_LIST, 0, 0, 0, NULL, 0, "Fonts & icons", false },
	{ "Cursor size", "Size of the mouse cursor", "cursor_size", K_INT, 16, 64, 2, NULL, 0, "Fonts & icons", false },
	{ "Shell theme", "Light, dark or colours derived from the wallpaper; never system apps", "shell_theme", K_ENUM, 0, 0, 1, enum_shell_theme, 3, "Shell", false },
	{ "Shell palette", "Colour palette for Polaris Shell surfaces", "shell_palette", K_ENUM, 0, 0, 1, NULL, 0, "Shell", false },
	{ "Shell accent colour", "Transparent shows the Shell palette colour", "shell_accent_color", K_COLOR, 0, 0, 0, NULL, 0, "Shell", false },
	{ "Shell glass surfaces", "Glass backgrounds for the taskbar, menus, Settings and power screens", "shell_glass", K_BOOL, 0, 0, 0, NULL, 0, "Shell", false },
	{ "Shell glass strength", "How clear the Shell glass surfaces are", "shell_glass_strength", K_INT, 0, 100, 5, NULL, 0, "Shell", false },
	{ "Shell backdrop blur", "Blur the wallpaper behind Shell surfaces (window blur is separate)", "shell_blur", K_BOOL, 0, 0, 0, NULL, 0, "Shell", false },
	{ "Shell opacity", "Opacity of the Shell surfaces", "shell_opacity", K_INT, 0, 100, 5, NULL, 0, "Shell", false },
	{ "Shell background", "Default, opaque (flat, no blur) or translucent (capped at 55%)", "shell_background", K_ENUM, 0, 0, 1, enum_bar_bg, 3, "Shell", false },
	{ "Shell ink flow", "Faint ink hanging in shell surfaces from the top; fills slowly (motion follows Animations and Reduced motion, pauses on low battery)", "shell_flow", K_BOOL, 0, 0, 0, NULL, 0, "Shell", false },
	{ "Import KDE colour scheme", "Import a Plasma .colors scheme as a Polaris palette", "kde-import", K_LIST, 0, 0, 0, NULL, 0, "Theme", false },
	{ "Import KDE scheme (Shell)", "Import a Plasma .colors scheme for Shell surfaces", "kde-import-shell", K_LIST, 0, 0, 0, NULL, 0, "Shell", false },
};
static const struct srow rows_wallpaper[] = {
	{ "Wallpaper", "Image file, or empty for the built-in wallpaper", "wallpaper", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
	{ "Choose wallpaper", "Open the wallpaper picker", "wallpaper-picker", K_IPC, 0, 0, 0, NULL, 0, NULL, false },
	{ "Wallpaper fit", "How the wallpaper fills the screen", "wallpaper_fit", K_ENUM, 0, 0, 1, enum_fit, 5, NULL, false },
	{ "Desktop icons", "Show icons on the desktop", "desktop_icons", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Desktop icon size", "Size of desktop icons", "desktop_icon_size", K_INT, 24, 128, 4, NULL, 0, NULL, true },
	{ "Auto-arrange icons", "Keep desktop icons snapped to a grid", "desktop_auto_arrange", K_BOOL, 0, 0, 0, NULL, 0, NULL, true },
};
static const struct srow rows_taskbar[] = {
	{ "Taskbar style", "Floating pill or classic strip", "taskbar_style", K_ENUM, 0, 0, 1, enum_taskbar_style, 2, "General", false },
	{ "Position", "Which screen edge the taskbar sits on", "bar_position", K_ENUM, 0, 0, 1, enum_barpos, 4, "General", false },
	{ "Alignment", "Where items sit along the bar", "bar_alignment", K_ENUM, 0, 0, 1, enum_baralign, 3, "General", false },
	{ "Height", "Thickness of the bar", "bar_height", K_INT, 16, 96, 2, NULL, 0, "General", false },
	{ "Floating", "Float the bar above the desktop with a margin", "bar_floating", K_BOOL, 0, 0, 0, NULL, 0, "General", false },
	{ "Visibility", "Always visible, auto-hide, dodge windows, or windows go below", "bar_visibility", K_ENUM, 0, 0, 1, enum_bar_vis, 4, "General", false },
	{ "Hide delay", "Delay before the bar hides, milliseconds", "bar_hide_delay_ms", K_INT, 0, 5000, 50, NULL, 0, "General", true },
	{ "Length", "Exact bar length in pixels, 0 means full length", "bar_length", K_INT, 0, 4000, 20, NULL, 0, "General", true },
	{ "Length mode", "Fill the screen, fit the items, or a custom length", "bar_length_mode", K_ENUM, 0, 0, 1, enum_bar_len, 3, "General", true },
	{ "Extra panels", "Second bar on another edge of the same screens", "bar_extra_edges", K_ENUM, 0, 0, 1, enum_bar_edge, 4, "General", true },
	{ "Bar on every screen", "One bar on each connected display", "bar_per_screen", K_BOOL, 0, 0, 0, NULL, 0, "General", true },
	{ "Icon size", "App icon size, 0 means automatic", "bar_icon_size", K_INT, 0, 96, 2, NULL, 0, "Look", false },
	{ "Show labels", "Show text next to app icons", "bar_labels", K_BOOL, 0, 0, 0, NULL, 0, "Look", false },
	{ "Margin", "Gap around a floating bar", "bar_margin", K_INT, 0, 64, 1, NULL, 0, "Look", true },
	{ "Corner radius", "Rounding of the bar corners", "bar_radius", K_INT, 0, 64, 1, NULL, 0, "Look", true },
	{ "Spacing", "Space between bar items", "bar_spacing", K_INT, 0, 32, 1, NULL, 0, "Look", true },
	{ "Edit taskbar", "Rearrange items on the bar itself", "edit-taskbar", K_IPC, 0, 0, 0, NULL, 0, "Items", false },
	{ "Start button", "Show the Start button", "bar_show_start", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Show desktop", "Show the show-desktop strip", "bar_show_showdesk", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "App icons", "Show running and pinned apps", "bar_show_apps", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Clock", "Show the clock", "bar_show_clock", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Clock seconds", "Show the seconds chip in the clock window", "clock_seconds", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Volume", "Show the volume status icon", "bar_show_tray_volume", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Network", "Show the network status icon", "bar_show_tray_network", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Battery", "Show the battery status icon", "bar_show_tray_battery", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Notifications", "Show the notification bell", "bar_show_notifications", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Constellation", "Show the mesh network widget", "bar_show_mesh", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Workspace switcher", "Show workspace dots on the bar", "workspace_switcher", K_BOOL, 0, 0, 0, NULL, 0, "Items", false },
	{ "Group windows by app", "One tile per app with a count badge", "bar_grouping", K_BOOL, 0, 0, 0, NULL, 0, "Items", true },
	{ "Arrangement", "Item zones, e.g. left, centre and right groups", "bar_arrangement", K_TEXT, 0, 0, 0, NULL, 0, "Items", true },
};
static const struct srow rows_windows[] = {
	{ "Title bar", "Show window title bars", "window_titlebar", K_BOOL, 0, 0, 0, NULL, 0, "General", false },
	{ "Window buttons", "Order of the window buttons", "window_button_order", K_TEXT, 0, 0, 0, NULL, 0, "General", false },
	{ "Borders", "Draw borders around windows", "window_borders", K_BOOL, 0, 0, 0, NULL, 0, "General", false },
	{ "Shadows", "Draw window drop shadows", "window_shadows", K_BOOL, 0, 0, 0, NULL, 0, "General", false },
	{ "Transparency", "Make all windows partly transparent", "window_transparency", K_INT, 0, 80, 5, NULL, 0, "General", false },
	{ "Corner radius", "Rounding of window corners", "window_radius", K_INT, 0, 32, 1, NULL, 0, "General", true },
	{ "Animation speed", "Window animation length, milliseconds", "window_animation_ms", K_INT, 0, 1000, 25, NULL, 0, "General", true },
	{ "Tiling", "Arrange new windows tiled by default", "tiling", K_BOOL, 0, 0, 0, NULL, 0, "Tiling", false },
	{ "Tiling layout", "How tiled windows are arranged", "tiling_layout", K_ENUM, 0, 0, 1, enum_tiling_layout, 4, "Tiling", false },
	{ "Master area size", "Share of the screen for the main window, percent", "tiling_master_size", K_INT, 25, 75, 5, NULL, 0, "Tiling", false },
	{ "Gaps", "Space around tiled windows", "gaps", K_INT, 0, 64, 2, NULL, 0, "Tiling", false },
	{ "New window placement", "Where floating windows first appear", "new_window_placement", K_ENUM, 0, 0, 1, enum_placement, 2, "Tiling", false },
	{ "Snap layout picker", "Show snap zones when dragging to an edge", "snap_layout_picker", K_BOOL, 0, 0, 0, NULL, 0, "Tiling", false },
	{ "Focus follows", "Click to focus, or follow the pointer", "focus_policy", K_ENUM, 0, 0, 1, enum_focus, 2, "Focus", false },
	{ "Focus new windows", "Focus windows as they open", "focus_new_windows", K_BOOL, 0, 0, 0, NULL, 0, "Focus", false },
	{ "Focus new popups", "New windows and popups take focus until the pointer enters another window", "focus_popups", K_BOOL, 0, 0, 0, NULL, 0, "Focus", false },
	{ "Focus stealing prevention", "How strongly to stop apps grabbing focus", "focus_stealing", K_ENUM, 0, 0, 1, enum_focus_stealing, 3, "Focus", false },
	{ "Focus rise delay", "Delay before the focused window rises, milliseconds", "focus_rise_delay_ms", K_INT, 0, 2000, 50, NULL, 0, "Focus", false },
	{ "Alt+Tab window previews", "Show window previews in the switcher", "alt_tab_previews", K_BOOL, 0, 0, 0, NULL, 0, "Focus", false },
	{ "Workspace overview", "Allow the workspace grid overview", "workspace_overview", K_BOOL, 0, 0, 0, NULL, 0, "Focus", false },
	{ "Window rules", "Per-window rules for matching apps and titles", "window_rules", K_TEXT, 0, 0, 0, NULL, 0, "Rules", false },
};
static const struct srow rows_display[] = {
	{ "Display scaling", "Scale of each attached display", "output_scale", K_FLOAT, 0.5, 4.0, 0.25, NULL, 0, NULL, false },
	{ "Interface scaling", "Scale of windows and controls", "ui_scale", K_FLOAT, 0.75, 2.0, 0.05, NULL, 0, NULL, false },
	{ "Night light", "Warm the screen colours", "night_light", K_ENUM, 0, 0, 1, enum_night, 3, NULL, false },
	{ "Temperature", "Colour temperature in kelvin", "night_light_temp", K_INT, 1500, 6500, 100, NULL, 0, NULL, false },
	{ "From", "Night light start time", "night_light_from", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
	{ "To", "Night light end time", "night_light_to", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
};
static const struct srow rows_input[] = {
	{ "Pointer speed", "Mouse and touchpad speed", "pointer_speed", K_FLOAT, -1.0, 1.0, 0.1, NULL, 0, "Mouse", false },
	{ "Pointer acceleration", "Adaptive or flat acceleration", "pointer_accel", K_ENUM, 0, 0, 1, enum_accel, 2, "Mouse", false },
	{ "Natural scrolling", "Scroll direction like a touchscreen", "mouse_natural_scroll", K_BOOL, 0, 0, 0, NULL, 0, "Mouse", false },
	{ "Scroll amount", "How far each scroll step moves", "scroll_factor", K_FLOAT, 0.25, 2.0, 0.05, NULL, 0, "Mouse", false },
	{ "Natural scrolling", "Scroll direction like a touchscreen", "touchpad_natural_scroll", K_BOOL, 0, 0, 0, NULL, 0, "Touchpad", false },
	{ "Tap to click", "Tap the touchpad to click", "touchpad_tap_to_click", K_BOOL, 0, 0, 0, NULL, 0, "Touchpad", false },
	{ "Tap and drag", "Tap twice and hold to drag", "touchpad_tap_drag", K_BOOL, 0, 0, 0, NULL, 0, "Touchpad", false },
	{ "Disable while typing", "Ignore touchpad touches while typing", "touchpad_dwt", K_BOOL, 0, 0, 0, NULL, 0, "Touchpad", false },
	{ "Touchpad gestures", "Three-finger swipe for workspaces and overview", "touchpad_gestures", K_BOOL, 0, 0, 0, NULL, 0, "Touchpad", false },
	{ "Keyboard layout", "One layout, or several separated by commas", "keyboard_layout", K_TEXT, 0, 0, 0, NULL, 0, "Keyboard", false },
	{ "Key repeat rate", "How fast a held key repeats", "keyboard_repeat_rate", K_INT, 1, 100, 1, NULL, 0, "Keyboard", false },
	{ "Key repeat delay", "Delay before a held key repeats, milliseconds", "keyboard_repeat_delay", K_INT, 100, 5000, 50, NULL, 0, "Keyboard", false },
};
static const struct srow rows_shortcuts[] = {
	{ "Main keyboard shortcut", "Super, Alt, or automatic", "modifier", K_ENUM, 0, 0, 1, enum_modifier, 3, NULL, false },
	{ "Hot corners", "Top-left overview, top-right launcher", "hot_corners", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Terminal", "Press a key to rebind", "terminal", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Launcher", "Press a key to rebind", "launcher", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Close window", "Press a key to rebind", "close", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Toggle tiling", "Press a key to rebind", "tiling", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Fullscreen", "Press a key to rebind", "fullscreen", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Reload configuration", "Press a key to rebind", "reload", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Quit Polaris", "Press a key to rebind", "quit", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Lock screen", "Press a key to rebind", "lock", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Screenshot", "Press a key to rebind", "screenshot", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Screenshot area", "Press a key to rebind", "screenshot-area", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Clipboard history", "Press a key to rebind", "clipboard", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Next keyboard layout", "Press a key to rebind", "keyboard-layout", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Workspace overview", "Press a key to rebind", "overview", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Snap layout picker", "Press a key to rebind", "snap-picker", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Switch windows", "Cycle windows, with previews when enabled", "switch-windows", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Windows of same app", "Cycle windows of the focused app", "same-app", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 1", "Activate the first taskbar tile", "taskbar-1", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 2", "Activate the second taskbar tile", "taskbar-2", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 3", "Activate the third taskbar tile", "taskbar-3", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 4", "Activate the fourth taskbar tile", "taskbar-4", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 5", "Activate the fifth taskbar tile", "taskbar-5", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 6", "Activate the sixth taskbar tile", "taskbar-6", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 7", "Activate the seventh taskbar tile", "taskbar-7", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 8", "Activate the eighth taskbar tile", "taskbar-8", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Taskbar app 9", "Activate the ninth taskbar tile", "taskbar-9", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Focus left", "Press a key to rebind", "focus-left", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Focus right", "Press a key to rebind", "focus-right", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Focus up", "Press a key to rebind", "focus-up", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Focus down", "Press a key to rebind", "focus-down", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Swap left", "Press a key to rebind", "swap-left", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Swap right", "Press a key to rebind", "swap-right", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Swap up", "Press a key to rebind", "swap-up", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
	{ "Swap down", "Press a key to rebind", "swap-down", K_KEYBIND, 0, 0, 0, NULL, 0, NULL, false },
};
static const struct srow rows_notifications[] = {
	{ "Do not disturb", "Silence notification popups", "notifications_dnd", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Show for", "Seconds a notification stays, 0 means forever", "notifications_timeout", K_INT, 0, 60, 1, NULL, 0, NULL, false },
	{ "Position", "Corner where notifications appear", "notifications_position", K_ENUM, 0, 0, 1, enum_notif_pos, 4, NULL, false },
	{ "Style", "Full card or compact popup", "notifications_style", K_ENUM, 0, 0, 1, enum_notif_style, 2, NULL, false },
	{ "Show by urgency", "Which notifications to show", "notifications_urgency", K_ENUM, 0, 0, 1, enum_notif_urgency, 3, NULL, false },
	{ "Opacity", "Notification background opacity", "notifications_opacity", K_INT, 30, 100, 5, NULL, 0, NULL, true },
	{ "Width", "Notification width, 0 means automatic", "notifications_width", K_INT, 0, 560, 16, NULL, 0, NULL, true },
	{ "Corner radius", "Rounding of notification corners", "notifications_radius", K_INT, 0, 32, 2, NULL, 0, NULL, true },
	{ "Shadow", "Draw a shadow behind notifications", "notifications_shadow", K_BOOL, 0, 0, 0, NULL, 0, NULL, true },
	{ "Clear notifications", "Dismiss all current notifications", "notifications-clear", K_IPC, 0, 0, 0, NULL, 0, NULL, false },
};
static const struct srow rows_quick[] = {
	{ "Clipboard button", "Add a Clipboard button to Quick Settings", "quicksettings_clipboard", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "On-screen display", "Show volume and brightness popups", "osd", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Display opacity", "On-screen display background opacity", "osd_opacity", K_INT, 30, 100, 5, NULL, 0, NULL, true },
	{ "Display corner radius", "Rounding of on-screen display corners", "osd_radius", K_INT, 0, 32, 2, NULL, 0, NULL, true },
	{ "Show clipboard history", "Open the clipboard history window", "clipboard-view", K_IPC, 0, 0, 0, NULL, 0, NULL, false },
	{ "Clear clipboard history", "Delete saved clipboard items", "clipboard-clear", K_IPC, 0, 0, 0, NULL, 0, NULL, false },
	{ "Take screenshot", "Capture the whole screen", "screenshot", K_IPC, 0, 0, 0, NULL, 0, NULL, false },
	{ "Screenshot area", "Capture part of the screen", "screenshot-area", K_IPC, 0, 0, 0, NULL, 0, NULL, false },
};
static const struct srow rows_apps[] = {
	{ "Default browser", "App used for web links, or system default", "default_browser", K_APP, 0, 0, 0, NULL, 0, NULL, false },
	{ "Default file manager", "App used for files, or system default", "default_file_manager", K_APP, 0, 0, 0, NULL, 0, NULL, false },
	{ "Default editor", "App used for text files, or system default", "default_editor", K_APP, 0, 0, 0, NULL, 0, NULL, false },
	{ "Terminal", "Command run for a terminal window", "terminal", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
	{ "Autostart", "Programs to start at login, separated by semicolons (applies after restart)", "autostart", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
	{ "Launcher calculator", "Do sums directly in the launcher search", "launcher_calculator", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Pinned apps", "Taskbar pins, separated by commas", "pinned", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
};
static const struct srow rows_power[] = {
	{ "Screen blank after", "Idle seconds before blank; 0 = never", "blank_timeout", K_INT, 0, 86400, 30, NULL, 0, NULL, false },
	{ "Lock after", "Idle seconds before lock; 0 = never", "idle_timeout", K_INT, 0, 86400, 30, NULL, 0, NULL, false },
	{ "Suspend after", "Idle seconds before suspend; 0 = never", "suspend_timeout", K_INT, 0, 86400, 30, NULL, 0, NULL, false },
	{ "Lid action", "What closing the lid does", "lid_action", K_ENUM, 0, 0, 1, enum_lid, 3, NULL, false },
	{ "Lock screen", "Enable the session lock screen, applies after restart", "lock_enabled", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Lock quote", "Line shown on the lock screen, empty for the default", "lock_quote", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
	{ "Lock system monitor", "Show the system monitor card on the lock screen", "lock_show_monitor", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Lock session card", "Show the session card on the lock screen", "lock_show_session", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Lock power menu", "Allow power actions from the lock screen", "lock_show_power", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Lock background", "Image for the lock screen; empty uses the desktop wallpaper", "lock_background", K_TEXT, 0, 0, 0, NULL, 0, NULL, false },
	{ "Lock background fit", "How the lock background image fills the screen", "lock_background_fit", K_ENUM, 0, 0, 1, enum_fit, 5, NULL, false },
	{ "Lock background dim", "Darken the lock background, percent", "lock_background_dim", K_INT, 0, 90, 5, NULL, 0, NULL, false },
	{ "Lock background blur", "Soften the lock background", "lock_background_blur", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Restore session", "Reopen windows after logging in again", "session_restore", K_BOOL, 0, 0, 0, NULL, 0, NULL, false },
	{ "Log out", "End this login session", "logout", K_POWER, 0, 0, 0, NULL, 0, NULL, false },
	{ "Suspend", "Suspend the computer", "suspend", K_POWER, 0, 0, 0, NULL, 0, NULL, false },
	{ "Reboot", "Restart the computer", "reboot", K_POWER, 0, 0, 0, NULL, 0, NULL, false },
	{ "Power off", "Shut the computer down", "poweroff", K_POWER, 0, 0, 0, NULL, 0, NULL, false },
};
static const struct srow rows_system[] = {
	{ "XWayland", "Older X11 apps (applies after restart)", "xwayland", K_ENUM, 0, 0, 1, enum_xwayland, 2, NULL, true },
	{ "Frame timing log", "Log frame timings for diagnostics", "frame_log", K_BOOL, 0, 0, 0, NULL, 0, NULL, true },
	{ "About", "Version information", "about", K_IPC, 0, 0, 0, NULL, 0, NULL, true },
};

#define S_NROWS(a) ((int)(sizeof(a) / sizeof((a)[0])))

static const struct spage pages[PG_COUNT] = {
	[PG_LAYOUT] = { "Layout", NULL, "Desktop layout and start menu", rows_layout, S_NROWS(rows_layout), NULL, 0 },
	[PG_APPEARANCE] = { "Appearance", "Personalization", "Theme, effects, fonts, icons and Shell look", rows_appearance, S_NROWS(rows_appearance), tabs_appearance, 4 },
	[PG_WALLPAPER] = { "Wallpaper & Desktop", "Wallpaper", "Wallpaper and desktop icons", rows_wallpaper, S_NROWS(rows_wallpaper), NULL, 0 },
	[PG_TASKBAR] = { "Taskbar", "Bar", "Taskbar position, look and items", rows_taskbar, S_NROWS(rows_taskbar), tabs_taskbar, 3 },
	[PG_WINDOWS] = { "Windows", NULL, "Window appearance, tiling, focus and rules", rows_windows, S_NROWS(rows_windows), tabs_windows, 4 },
	[PG_DISPLAY] = { "Display", NULL, "Scaling and night light", rows_display, S_NROWS(rows_display), NULL, 0 },
	[PG_INPUT] = { "Mouse & Keyboard", "Input", "Pointer, touchpad and keyboard", rows_input, S_NROWS(rows_input), tabs_input, 3 },
	[PG_SHORTCUTS] = { "Shortcuts", "Keybinds", "Keyboard shortcuts and hot corners", rows_shortcuts, S_NROWS(rows_shortcuts), NULL, 0 },
	[PG_NOTIFICATIONS] = { "Notifications", NULL, "Notification popups", rows_notifications, S_NROWS(rows_notifications), NULL, 0 },
	[PG_QUICK] = { "Quick Settings & OSD", "Services", "Quick Settings panel and on-screen display", rows_quick, S_NROWS(rows_quick), NULL, 0 },
	[PG_APPS] = { "Apps", NULL, "Default apps and autostart", rows_apps, S_NROWS(rows_apps), NULL, 0 },
	[PG_POWER] = { "Power & Session", "System", "Idle, lid, lock and session", rows_power, S_NROWS(rows_power), NULL, 0 },
	[PG_LOCK] = { "Lock Screen", "Session", "Lock screen layout, cards and style", NULL, 0, NULL, 0 },
	[PG_SYSTEM] = { "System", NULL, "Advanced system options", rows_system, S_NROWS(rows_system), NULL, 0 },
};

static const char *const bind_actions[S_MAX_BINDS] = {
	"terminal", "launcher", "close", "tiling", "fullscreen", "reload", "quit",
	"lock", "screenshot", "screenshot-area", "clipboard", "keyboard-layout",
	"overview", "snap-picker", "focus-left", "focus-right", "focus-up",
	"focus-down", "swap-left", "swap-right", "swap-up", "swap-down",
	"switch-windows", "same-app",
	"taskbar-1", "taskbar-2", "taskbar-3", "taskbar-4", "taskbar-5",
	"taskbar-6", "taskbar-7", "taskbar-8", "taskbar-9", NULL
};
static const char *const bind_defaults[S_MAX_BINDS] = {
	"Return", "d", "q", "t", "f", "Shift+r", "Shift+e", "Shift+l", "Print", "Shift+Print", "v", "space",
	"Super+Tab", "p", "Super+Alt+Left", "Super+Alt+Right", "Super+Alt+Up",
	"Super+Alt+Down", "Shift+Left", "Shift+Right", "Shift+Up", "Shift+Down",
	"Alt+Tab", "Super+grave",
	"Super+Ctrl+1", "Super+Ctrl+2", "Super+Ctrl+3", "Super+Ctrl+4", "Super+Ctrl+5",
	"Super+Ctrl+6", "Super+Ctrl+7", "Super+Ctrl+8", "Super+Ctrl+9", NULL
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
	struct pui_glass glass;

	int page;
	int tab[PG_COUNT]; /* selected tab per page */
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

	/* Key bindings, parallel to bind_actions */
	char binds[S_MAX_BINDS][64];

	/* Palette pellet discovery: default, built-in presets, user theme files */
	char pellets[S_MAX_PELLETS][64];
	const char *pellet_ptrs[S_MAX_PELLETS];
	int npellets;
	/* Discovered on-system lists for K_LIST rows (KDE schemes, icon/cursor
	 * themes). Entry 0 of icon/cursor lists is "" (automatic/default). */
	char icon_names[32][64]; const char *icon_ptrs[32]; int nicons;
	char cursor_names[32][64]; const char *cursor_ptrs[32]; int ncursors;
	char kde_names[16][64]; char kde_paths[16][512]; const char *kde_ptrs[16]; int nkde;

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
	bool color_open;
	char color_key[64];
	double color_x, color_y, color_w, color_h;
	double color_sv_x, color_sv_y, color_sv_w, color_sv_h;
	double color_hue_x, color_hue_y, color_hue_w, color_hue_h;
	double color_ok_x, color_ok_y, color_ok_w, color_ok_h;
	double color_none_x, color_none_y, color_none_w, color_none_h;
	int hover_color_btn; /* 1 ok, 2 none/cancel */
	char preset_key[64];
	char preset_vals[4][24];
	double preset_rect_x[4], preset_rect_y[4], preset_rect_w[4], preset_rect_h[4];
	int npresets_shown;
	int hover_preset;
	bool slider_drag;
	char slider_key[64];
	double slider_x, slider_y, slider_w, slider_h;
	double slider_min, slider_max;

	/* Default-app picker overlay (desktop list loaded only while open) */
	bool app_picker_open;
	char app_picker_key[32];
	int app_picker_sel;
	int app_picker_scroll;
	int app_picker_vis;
	int hover_picker;
	double picker_x, picker_y, picker_w, picker_h, picker_row_h;
	struct desktop_list *picker_list;

	/* Last drawn surface size; ui_scale() fits the layout to it. */
	int win_w, win_h;
	/* Remembered normal (non-maximized) window size, saved debounced. */
	int save_w, save_h;
	bool win_save_pending;
	int win_save_w, win_save_h;
	int64_t win_save_at;

	/* Layout from the last draw, used for pointer hit testing */
	double side_w;
	double content_x, content_w;
	double search_x, search_y, search_w, search_h;
	double pages_y, page_item_h;
	double rows_y, rows_h, row_h;
	int vis_rows;
	double card_y, card_h, card_w;
	double card_x[S_NCARDS];
	double card_y2[S_NCARDS]; /* per-card y (wrapped rows) */
	double tab_y, tab_h;
	double tab_x[4];
	double tab_w[4];
	double tcard_y2[S_TCARDS];
	double reset_x, reset_y, reset_w, reset_h;
	int hover_tab, hover_reset;

	/* Lock Screen layout editor. st->lock is the working copy; the lock screen
	 * reads the saved file at startup. lock_undo holds snapshots taken before
	 * edits (oldest first, lock_undo_n entries). */
	struct locklayout lock;
	struct locklayout lock_undo[S_LOCK_UNDO];
	int lock_undo_n;
	char lock_note[112];   /* how the layout was loaded, shown above the preview */
	int lock_sel;          /* selected card slot, -1 when none */
	int lock_drag;         /* 0 none, 1 move selected card, 2 resize it */
	bool lock_drag_pushed; /* undo snapshot taken for the current drag */
	double lock_drag_off_x, lock_drag_off_y; /* pointer offset inside card (normalized) */
	int lock_slider_drag;  /* 0 none, 1 opacity, 2 radius, 3 font scale */
	bool lock_slider_pushed;
	int lock_hover_card;   /* hovered visible card slot, or -1 */
	int lock_hover_btn;    /* hovered control id (LK_HIT_*), or 0 */
	/* Geometry from the last Lock Screen draw, for pointer hit testing. */
	double lk_px, lk_py, lk_pw, lk_ph; /* 16:9 preview rect */
	double lk_sl_x[3], lk_sl_y[3], lk_sl_w[3], lk_sl_h[3]; /* slider tracks */
	double lk_sl_rx, lk_sl_rw; /* full-width slider hit row */
	double lk_hit_x[40], lk_hit_y[40], lk_hit_w[40], lk_hit_h[40];
};

static bool row_is_advanced_row(const struct srow *r) { return r && r->advanced; }
static const char *row_tab_of(const struct spage *pg, const struct srow *r) {
	if (!pg || pg->ntabs <= 0) return NULL;
	return r && r->tab ? r->tab : pg->tabs[0];
}
/* Advanced-only settings, hidden while the Normal/Advanced switch is on Normal.
 * Everything not listed here is a common setting and stays visible in Normal. */
static bool row_is_advanced(const char *key) __attribute__((unused));
static bool row_is_advanced(const char *key) {
	static const char *const advanced[] = {
		/* Desktop */
		"desktop_icon_size", "desktop_auto_arrange",
		/* Bar */
		"bar_length", "bar_alignment", "bar_margin", "bar_radius", "shell_opacity",
		"shell_blur", "bar_autohide", "bar_icon_size", "bar_spacing", "bar_grouping",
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
	int cur_tab = st->tab[page];
	if (cur_tab < 0 || cur_tab >= pg->ntabs) cur_tab = 0;
	int n = 0;
	for (int i = base; i < pg->nrows && n < cap; i++) {
		if (!st->config.settings_advanced && row_is_advanced_row(&pg->rows[i]))
			continue;
		if (pg->ntabs > 0) {
			const char *t = row_tab_of(pg, &pg->rows[i]);
			if (!t || strcmp(t, pg->tabs[cur_tab]) != 0) continue;
		}
		/* On the Shell tab the theme and palette are drawn as cards/pellets. */
		if (page == PG_APPEARANCE && cur_tab == 3 && pg->rows[i].key &&
				(strcmp(pg->rows[i].key, "shell_theme") == 0 ||
				 strcmp(pg->rows[i].key, "shell_palette") == 0))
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

/* Effective UI scale. The configured interface scale sizes the preferred
 * window (760x560 logical units); every layout coordinate is multiplied by
 * this scale. Once the window has a size, the whole layout scales to fit it,
 * growing on large windows and shrinking on small ones instead of running
 * under the footer or off the bottom edge. 0.55 is the legibility floor and
 * 2.0 the ceiling. Hit tests call this too, so pointer input always uses the
 * scale of the last draw. */
static double ui_scale(const struct settings_state *st) {
	double sc = st->config.ui_scale;
	if (sc < 0.75) sc = 0.75;
	if (sc > 2.0) sc = 2.0;
	if (st->win_w > 0 && st->win_h > 0) {
		double fit_w = (double)st->win_w / SETTINGS_WIN_W;
		double fit_h = (double)st->win_h / SETTINGS_WIN_H;
		sc = fit_w < fit_h ? fit_w : fit_h;
	}
	if (sc < 0.55) sc = 0.55;
	if (sc > 2.0) sc = 2.0;
	return sc;
}

/* ------------------------------------------------------- window geometry */

static char *settings_window_path(void) {
	char *dir = polaris_state_dir();
	if (!dir)
		return NULL;
	char *p = path_join(dir, "settings.window");
	free(dir);
	return p;
}

/* Load the remembered normal window size (logical pixels). Clamped to the
 * layout's minimum and a generous maximum; corrupt or missing files are
 * ignored and the default 760x560*ui_scale window is used. */
static void load_window_size(int *w, int *h) {
	*w = 0;
	*h = 0;
	char *p = settings_window_path();
	if (!p)
		return;
	char *text = read_file(p, 128, NULL);
	free(p);
	if (!text)
		return;
	int ww = 0, hh = 0;
	if (sscanf(text, "%d %d", &ww, &hh) == 2 && ww > 0 && hh > 0) {
		if (ww < SETTINGS_MIN_W) ww = SETTINGS_MIN_W;
		if (hh < SETTINGS_MIN_H) hh = SETTINGS_MIN_H;
		if (ww > 16384) ww = 16384;
		if (hh > 16384) hh = 16384;
		*w = ww;
		*h = hh;
	}
	free(text);
}

static void save_window_size(int w, int h) {
	if (w < SETTINGS_MIN_W) w = SETTINGS_MIN_W;
	if (h < SETTINGS_MIN_H) h = SETTINGS_MIN_H;
	char *p = settings_window_path();
	if (!p)
		return;
	char buf[64];
	snprintf(buf, sizeof(buf), "%d %d\n", w, h);
	if (!write_file_atomic_str(p, buf))
		LOG_WARN("settings: cannot save window size to %s", p);
	free(p);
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
		bool dark, struct ptheme *p) {
	(void)st;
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

/* The Appearance > Shell tab shows its own White/Black cards and pellets. */
static bool appearance_shell_tab(const struct settings_state *st) {
	return st && st->page == PG_APPEARANCE && st->tab[PG_APPEARANCE] == 3;
}


/* Scans XDG_DATA_DIRS (+ ~/.local/share) for *.colors schemes and
 * <theme>/index.theme icon/cursor themes. Used by the K_LIST rows on the
 * Appearance page. */
static void set_message(struct settings_state *st, const char *kind, const char *fmt, ...);
static bool apply_value(struct settings_state *st, const char *key, const char *value);
static void list_discover(struct settings_state *st) {
	st->nicons = 0;
	st->ncursors = 0;
	st->nkde = 0;
	st->icon_names[0][0] = 0;
	st->icon_ptrs[0] = st->icon_names[0];
	st->nicons = 1;
	st->cursor_names[0][0] = 0;
	st->cursor_ptrs[0] = st->cursor_names[0];
	st->ncursors = 1;
	const char *dirs_env = getenv("XDG_DATA_DIRS");
	char dirs_buf[2048];
	snprintf(dirs_buf, sizeof(dirs_buf), "%s", dirs_env && dirs_env[0] ? dirs_env :
		"/usr/local/share:/usr/share");
	const char *home = getenv("HOME");
	char local_share[1024] = "";
	if (home && home[0]) {
		snprintf(local_share, sizeof(local_share), "%s/.local/share", home);
	}
	/* Iterate data dirs, plus the user share dir last. */
	for (int pass = 0; pass < 2; pass++) {
		char *src = pass == 0 ? dirs_buf : local_share;
		if (!src[0])
			continue;
		char *save = NULL;
		for (char *dd = strtok_r(src, ":", &save); dd; dd = strtok_r(NULL, ":", &save)) {
			/* KDE colour schemes: <data>/color-schemes (dot-colors files) */
			char csdir[1200];
			snprintf(csdir, sizeof(csdir), "%s/color-schemes", dd);
			DIR *d = opendir(csdir);
			if (d) {
				struct dirent *de;
				while ((de = readdir(d)) != NULL && st->nkde < 16) {
					const char *n = de->d_name;
					size_t nl = strlen(n);
					if (nl < 8 || strcmp(n + nl - 7, ".colors") != 0)
						continue;
					bool dup = false;
					for (int i = 0; i < st->nkde; i++)
						if (strcmp(st->kde_names[i], n) == 0)
							dup = true;
					if (dup)
						continue;
					int at = st->nkde++;
					snprintf(st->kde_names[at], sizeof(st->kde_names[0]), "%.63s", n);
					char *full = path_join(csdir, n);
					snprintf(st->kde_paths[at], sizeof(st->kde_paths[0]), "%s",
						full ? full : "");
					free(full);
					st->kde_ptrs[at] = st->kde_names[at];
				}
				closedir(d);
			}
			/* Icon/cursor themes: <data>/icons/<name>/index.theme */
			char idir[1200];
			snprintf(idir, sizeof(idir), "%s/icons", dd);
			d = opendir(idir);
			if (d) {
				struct dirent *de;
				while ((de = readdir(d)) != NULL) {
					const char *n = de->d_name;
					if (!n || !*n || n[0] == '.')
						continue;
					char *full = path_join(idir, n);
					char *idx = full ? path_join(full, "index.theme") : NULL;
					bool reg = idx && access(idx, F_OK) == 0;
					free(full);
					free(idx);
					if (!reg)
						continue;
					/* A theme with cursors/ (or cursor.theme) counts as a
					 * cursor theme too; icon themes are the rest. */
					char cdir[1400];
					snprintf(cdir, sizeof(cdir), "%s/icons/%s/cursors", dd, n);
					bool is_cursor = access(cdir, F_OK) == 0;
					char cfile[1400];
					snprintf(cfile, sizeof(cfile), "%s/icons/%s/cursor.theme", dd, n);
					if (access(cfile, F_OK) == 0)
						is_cursor = true;
					if (is_cursor && st->ncursors < 32) {
						bool dup = false;
						for (int i = 1; i < st->ncursors; i++)
							if (strcmp(st->cursor_names[i], n) == 0)
								dup = true;
						if (!dup) {
							snprintf(st->cursor_names[st->ncursors],
								sizeof(st->cursor_names[0]), "%.63s", n);
							st->cursor_ptrs[st->ncursors] = st->cursor_names[st->ncursors];
							st->ncursors++;
						}
					}
					if (!is_cursor && st->nicons < 32) {
						bool dup = false;
						for (int i = 1; i < st->nicons; i++)
							if (strcmp(st->icon_names[i], n) == 0)
								dup = true;
						if (!dup) {
							snprintf(st->icon_names[st->nicons],
								sizeof(st->icon_names[0]), "%.63s", n);
							st->icon_ptrs[st->nicons] = st->icon_names[st->nicons];
							st->nicons++;
						}
					}
				}
				closedir(d);
			}
		}
	}
}

static const char *const *list_for_row(struct settings_state *st, const struct srow *row, int *n) {
	if (!st || !row || !row->key) {
		if (n) *n = 0;
		return NULL;
	}
	if (strcmp(row->key, "icon_theme") == 0) {
		if (n) *n = st->nicons;
		return st->icon_ptrs;
	}
	if (strcmp(row->key, "cursor_theme") == 0) {
		if (n) *n = st->ncursors;
		return st->cursor_ptrs;
	}
	if (strcmp(row->key, "kde-import") == 0 || strcmp(row->key, "kde-import-shell") == 0) {
		if (n) *n = st->nkde;
		return st->kde_ptrs;
	}
	if (n) *n = 0;
	return NULL;
}

static void kde_import_apply(struct settings_state *st, const char *rowkey) {
	int n = 0;
	const char *const *names = st->kde_ptrs;
	n = st->nkde;
	if (n <= 0) {
		set_message(st, "urgent", "No KDE colour schemes found (.colors)");
		pui_app_request_redraw(st->app);
		return;
	}
	/* Cycle index stored in kdeimport_idx via rowkey-independent counter. */
	static int idx_cycle;
	(void)names;
	int at = idx_cycle % n;
	idx_cycle++;
	if (at < 0)
		at += n;
	char *pal = ptheme_import_kde_colors(st->kde_paths[at]);
	if (!pal) {
		set_message(st, "urgent", "Could not import %s", st->kde_names[at]);
		pui_app_request_redraw(st->app);
		return;
	}
	const char *key = strcmp(rowkey, "kde-import-shell") == 0 ? "shell_palette" : "palette";
	apply_value(st, key, pal);
	pellets_discover(st);
	set_message(st, "ok", "Imported %s as palette %s", st->kde_names[at], pal);
	free(pal);
	pui_app_request_redraw(st->app);
}

static const char *const *row_enums(struct settings_state *st, const struct srow *row, int *n) {
	if (row->kind == K_LIST)
		return list_for_row(st, row, n);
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
/* Only output_scale is staged behind Apply/Keep: it can leave the screen
 * unreadable, so it gets the 15 s confirmation. xwayland and modifier apply
 * instantly (and survive outside this page), so they are not part of the
 * display confirmation; see the restart notes on their rows. */
static bool is_display_key(const char *key) {
	return key && strcmp(key, "output_scale") == 0;
}

/* Human label for a config key, used in footer messages so the UI never shows
 * raw config-key names. */
static const char *row_label_for_key(const char *key) {
	if (key)
		for (int p = 0; p < PG_COUNT; p++)
			for (int r = 0; r < pages[p].nrows; r++)
				if (pages[p].rows[r].key && strcmp(pages[p].rows[r].key, key) == 0)
					return pages[p].rows[r].label;
	return "Setting";
}

/* Applies key=value to the local config, then pushes it to a running compositor
 * (which writes the config file and reloads live). If no compositor is reachable,
 * writes the config file directly. */
static bool apply_value_now(struct settings_state *st, const char *key, const char *value) {
	struct pconfig next = st->config;
	if (!pconfig_apply_kv(&next, key, value)) {
		set_message(st, "urgent", "Invalid value for %s", row_label_for_key(key));
		pui_app_request_redraw(st->app);
		return false;
	}
	char formatted[4096];
	if (!pconfig_format_value(&next, key, formatted, sizeof(formatted))) {
		set_message(st, "urgent", "Cannot store %s", row_label_for_key(key));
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
	if (strcmp(key, "shell_theme") == 0 || strcmp(key, "shell_palette") == 0 ||
	    strcmp(key, "shell_accent_color") == 0 || strcmp(key, "shell_glass") == 0 ||
	    strcmp(key, "wallpaper") == 0)
		ptheme_load_shell_config(&st->theme, &st->config);
	if (strcmp(key, "icon_theme") == 0 || strcmp(key, "app_icon") == 0) {
		pui_icon_reload_theme();
		pui_icon_cache_clear(st->icons);
	}
	if (strcmp(key,"night_light")==0||strcmp(key,"night_light_temp")==0||strcmp(key,"night_light_from")==0||strcmp(key,"night_light_to")==0) {
		set_message(st, "ok", "%s = %s", row_label_for_key(key), formatted);
		refresh_night_status(st);
	} else {
		set_message(st, "ok", "%s = %s", row_label_for_key(key), formatted);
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
		set_message(st, "urgent", "Invalid value for %s", row_label_for_key(key));
		pui_app_request_redraw(st->app);
		return false;
	}
	char formatted[4096];
	if (!pconfig_format_value(&next, key, formatted, sizeof(formatted))) {
		set_message(st, "urgent", "Cannot store %s", row_label_for_key(key));
		pui_app_request_redraw(st->app);
		return false;
	}
	char cur[4096] = "";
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
	set_message(st, "ok", "%s = %s - Apply or press Enter to try it", row_label_for_key(key), formatted);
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
	ptheme_load_shell_config(&st->theme, &st->config);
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
	static const char *const keys[] = { "output_scale" };
	char vals[1][64] = { "" };
	bool have_all = true;
	for (size_t i = 0; i < 1; i++) {
		if (!pconfig_format_value(&st->config, keys[i], vals[i], sizeof(vals[i]))) {
			have_all = false;
			break;
		}
	}
	char cmd[512] = "";
	if (have_all) {
		snprintf(cmd, sizeof(cmd),
			"confirm-display 15000 output_scale %.63s", vals[0]);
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
	for (size_t i = 0; i < 1; i++) {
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
		static const char *const keys[] = { "output_scale" };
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
	char out[4096];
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

static void color_close_picker(struct settings_state *st);
static void lock_reset(struct settings_state *st);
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
	st->slider_drag = false;
	if (st->color_open) color_close_picker(st);
	if (st->app_picker_open)
		app_picker_close(st);
	st->editing_key[0] = 0;
	st->capturing_action[0] = 0;
	st->message[0] = 0;
	st->search[0] = 0;
	st->search_focus = false;
	st->nresults = 0;
	st->search_sel = 0;
	st->lock_drag = 0;
	st->lock_drag_pushed = false;
	st->lock_slider_drag = 0;
	st->lock_slider_pushed = false;
	st->lock_hover_card = -1;
	st->lock_hover_btn = 0;
	sync_visible_selection(st);
	if (page == PG_DISPLAY)
		refresh_night_status(st);
	pui_app_request_redraw(st->app);
}


/* Reset the current page: restore default values for every key on the page. */
static void reset_current_page(struct settings_state *st) {
	if (!st || st->page < 0 || st->page >= PG_COUNT) return;
	if (st->page == PG_LOCK) {
		lock_reset(st);
		return;
	}
	const struct spage *pg = &pages[st->page];
	struct pconfig defs; pconfig_defaults(&defs);
	for (int i = 0; i < pg->nrows; i++) {
		const char *key = pg->rows[i].key;
		if (!key || !key[0] || key[0]=='-' || strcmp(key,"wallpaper-picker")==0) continue;
		if (pg->rows[i].kind==K_POWER||pg->rows[i].kind==K_IPC) continue;
		char want[1024]="";
		if (!pconfig_format_value(&defs, key, want, sizeof(want))) continue;
		char cur[1024]=""; pconfig_format_value(&st->config, key, cur, sizeof(cur));
		if (strcmp(cur,want)!=0) apply_value(st, key, want);
	}
	if (st->page==PG_APPEARANCE) ptheme_load_shell_config(&st->theme, &st->config);
	set_message(st, "ok", "Page reset to defaults");
	pui_app_request_redraw(st->app);
}

/* Power action: asks the compositor to show its centred confirmation card.
 * The action only runs when the user activates Confirm there, so a single
 * activation never suspends, restarts, powers off or logs out by itself. */
static void run_power_action(struct settings_state *st, const char *action, const char *label) {
	int fd = ipc_connect();
	if (fd < 0) {
		set_message(st, "urgent", "No compositor reachable for %s", label);
		pui_app_request_redraw(st->app);
		return;
	}
	ipc_send_line(fd, "power %s --ask", action);
	close(fd);
	set_message(st, "ok", "Confirm %s in the Polaris prompt", label);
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
	{ "shell_opacity", { "60", "84", "100" }, 3 },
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

static void color_open_picker(struct settings_state *st, const char *key);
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
	case K_LIST: {
		if (strcmp(row->key, "kde-import") == 0 ||
		    strcmp(row->key, "kde-import-shell") == 0) {
			if (activate)
				kde_import_apply(st, row->key);
			return;
		}
		int n = 0;
		const char *const *vals = list_for_row(st, row, &n);
		if (n <= 0 || !vals)
			return;
		int at = -1;
		for (int i = 0; i < n; i++)
			if (vals[i] && strcmp(vals[i], cur) == 0)
				at = i;
		int step = (dir == 0) ? 1 : dir;
		int next = (at < 0) ? 0 : (at + step) % n;
		if (next < 0)
			next += n;
		if (vals[next])
			apply_value(st, row->key, vals[next]);
		return;
	}
	case K_TEXT:
		if (activate) {
			snprintf(st->editing_key, sizeof(st->editing_key), "%s", row->key);
			snprintf(st->edit_buf, sizeof(st->edit_buf), "%.1023s", cur);
			st->capturing_action[0] = 0;
			set_message(st, "ok", "Editing %s. Enter saves, Esc cancels", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	case K_KEYBIND:
		if (activate) {
			snprintf(st->capturing_action, sizeof(st->capturing_action), "%s", row->key);
			st->editing_key[0] = 0;
			set_message(st, "ok", "Press a key for %s (Esc cancels)", row->label);
			pui_app_request_redraw(st->app);
		}
		return;
	case K_POWER:
		if (!activate || dir != 0)
			return;
		run_power_action(st, row->key, row->label);
		return;
	case K_IPC:
		if (!activate) return;
		if (strcmp(row->key,"edit-taskbar")==0) { run_service_action(st, "edit-taskbar toggle", "Edit taskbar"); return; }
		if (strcmp(row->key,"about")==0) { set_message(st,"ok","Polaris %s", POLARIS_VERSION); pui_app_request_redraw(st->app); return; }
		{ run_service_action(st, row->key, row->label); }
		return;
	case K_APP:
		if (activate)
			app_picker_open(st, row->key);
		return;
	case K_COLOR:
		if (activate)
			color_open_picker(st, row->key);
		return;
	}
}

static bool bind_spec_explicit(const char *spec) {
	const char *p = spec;
	while (p && *p) {
		const char *plus = strchr(p, '+');
		if (!plus || plus == p)
			break;
		size_t n = (size_t)(plus - p);
		if ((n == 4 && strncasecmp(p, "Ctrl", n) == 0) ||
				(n == 7 && strncasecmp(p, "Control", n) == 0) ||
				(n == 3 && strncasecmp(p, "Alt", n) == 0) ||
				(n == 5 && strncasecmp(p, "Super", n) == 0) ||
				(n == 4 && strncasecmp(p, "Logo", n) == 0) ||
				(n == 3 && strncasecmp(p, "Win", n) == 0) ||
				(n == 4 && strncasecmp(p, "Meta", n) == 0))
			return true;
		if (!(n == 5 && strncasecmp(p, "Shift", n) == 0))
			break;
		p = plus + 1;
	}
	return false;
}

static void format_bind_display(const struct settings_state *st, const char *spec,
		char *out, size_t cap) {
	const char *mod = strcmp(st->config.modifier, "alt") == 0 ? "Alt" : "Super";
	char key[64];
	snprintf(key, sizeof(key), "%s", spec ? spec : "");
	bool explicit_mods = bind_spec_explicit(key);
	char *plus = strrchr(key, '+');
	char *last = plus ? plus + 1 : key;
	bool is_print = strcmp(last, "Print") == 0 || strcmp(last, "Sys_Req") == 0;
	/* Friendly names for a few keys. */
	if (strcmp(last, "grave") == 0)
		strcpy(last, "`");
	else if (strcmp(last, "space") == 0)
		strcpy(last, "Space");
	/* Uppercase only a single-letter key (for example d -> D) for readability. */
	if (last[0] >= 'a' && last[0] <= 'z' && last[1] == 0)
		last[0] = (char)(last[0] - 'a' + 'A');
	/* Explicit chords and PrintScreen bindings are shown as written; implicit
	 * specs get the primary modifier prepended. */
	if (explicit_mods || is_print)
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
	if (row->kind == K_LIST && (strcmp(row->key, "kde-import") == 0 || strcmp(row->key, "kde-import-shell") == 0)) {
		snprintf(out, cap, "%s", st->nkde > 0 ? st->kde_names[0] : "(none found)");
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
			if (!st->config.settings_advanced && row_is_advanced_row(row))
				continue;
			char hay[512];
			snprintf(hay, sizeof(hay), "%s %s %s", pages[p].name, row->label, row->desc ? row->desc : "");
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
	{ const struct spage *pg2 = &pages[page]; const char *t = row_tab_of(pg2, &pg2->rows[row]); if (t && pg2->tabs) for (int ti=0; ti<pg2->ntabs; ti++) if (strcmp(t, pg2->tabs[ti])==0) st->tab[page]=ti; }
	st->selected = row;
	st->scroll_top = 0;
	st->hover = -1;
	st->hover_card = -1;
	st->editing_key[0] = 0;
	st->capturing_action[0] = 0;
	st->message[0] = 0;
	sync_visible_selection(st);
	if (page == PG_DISPLAY)
		refresh_night_status(st);
	pui_app_request_redraw(st->app);
}


/* ---- colour picker (accent) ---- */
static void rgb_to_hsv(uint32_t c, double *h, double *sv, double *v) {
	double r=((c>>16)&255)/255.0, g=((c>>8)&255)/255.0, b=(c&255)/255.0;
	double mx=r>g?(r>b?r:b):(g>b?g:b), mn=r<g?(r<b?r:b):(g<b?g:b), d=mx-mn;
	*v=mx;
	if (d<1e-9) { *h=0; *sv=0; return; }
	*sv=d/mx;
	if (mx==r) *h=fmod(60.0*fmod((g-b)/d,6.0)+360.0,360.0);
	else if (mx==g) *h=60.0*((b-r)/d+2.0);
	else *h=60.0*((r-g)/d+4.0);
}
static uint32_t hsv_to_rgb(double h, double sv, double v) {
	double c=v*sv, x=c*(1.0-fabs(fmod(h/60.0,2.0)-1.0)), m=v-c;
	double r=0,g=0,b=0;
	if (h<60){r=c;g=x;} else if(h<120){r=x;g=c;} else if(h<180){g=c;b=x;} else if(h<240){g=x;b=c;} else if(h<300){r=x;b=c;} else {r=c;b=x;}
	int R=(int)lround((r+m)*255), G=(int)lround((g+m)*255), B=(int)lround((b+m)*255);
	return (uint32_t)((R<<16)|(G<<8)|B);
}
static bool hex_parse(const char *s, uint32_t *out) {
	if (!s||!s[0]) return false;
	if (s[0]=='#') s++;
	char buf[8]; snprintf(buf,sizeof(buf),"%s",s);
	for (int i=0;buf[i];i++) buf[i]=(char)tolower((unsigned char)buf[i]);
	if (strlen(buf)!=6) return false;
	for (int i=0;i<6;i++) if (!isxdigit((unsigned char)buf[i])) return false;
	*out=(uint32_t)strtoul(buf,NULL,16); return true;
}

/* ------------------------------------------------------------ Lock Screen layout editor */

enum {
	LK_HIT_NONE = 0,
	LK_HIT_TOGGLE = 1,
	LK_HIT_REMOVE = 2,
	LK_HIT_SAVE = 3,
	LK_HIT_RESET = 4,
	LK_HIT_UNDO = 5,
	LK_HIT_ADD0 = 6,      /* + slot (0..3): show a hidden card */
	LK_HIT_COLOR0 = 10,   /* + index (0..2): bg / fg / accent hex field */
	LK_HIT_CADD0 = 16,    /* + type (0..8): add a custom card */
	LK_HIT_CDUP = 25,     /* duplicate selected custom card */
	LK_HIT_CDEL = 26,     /* delete selected custom card */
	LK_HIT_CBLUR = 27,    /* toggle blur on selected custom card */
	LK_HIT_CTITLE = 28,   /* custom title text field */
	LK_HIT_CCONTENT = 29, /* custom content text field */
	LK_HIT_CCOLOR = 30,   /* custom colour text field */
	LK_HIT_MAX = 32,
};

#define LOCK_SEL_CUSTOM 100

static bool lock_sel_is_custom(int sel) {
	return sel >= LOCK_SEL_CUSTOM && sel < LOCK_SEL_CUSTOM + LOCKLAYOUT_MAX_CUSTOM;
}

static const char *const lock_custom_type_ids[] = {
	"text", "quote", "notes", "image", "clock", "stat",
	"countdown", "weather", "notifications"
};
static const char *const lock_custom_type_chips[] = {
	"Text", "Quote", "Notes", "Image", "Clock", "Stat", "Timer",
	"Weather", "Alerts"
};
static const char *const lock_custom_default_titles[] = {
	"NOTE", "QUOTE", "NOTES", "IMAGE", "CLOCK", "SYSTEM", "COUNTDOWN",
	"WEATHER", "NOTIFICATIONS"
};
static const char *const lock_custom_default_content[] = {
	"", "", "", "", "time", "cpu", "", "Clear skies", ""
};
#define LOCK_CUSTOM_TYPE_COUNT 9

static struct locklayout_custom_card *lock_sel_custom(struct settings_state *st) {
	if (!st || !lock_sel_is_custom(st->lock_sel))
		return NULL;
	int idx = st->lock_sel - LOCK_SEL_CUSTOM;
	if (idx < 0 || idx >= st->lock.custom_count)
		return NULL;
	return &st->lock.custom[idx];
}

static void lock_custom_defaults(struct locklayout_custom_card *c, int type_idx,
		int slot) {
	memset(c, 0, sizeof(*c));
	if (type_idx < 0 || type_idx >= LOCK_CUSTOM_TYPE_COUNT)
		type_idx = 0;
	snprintf(c->id, sizeof(c->id), "custom-%d", slot + 1);
	snprintf(c->type, sizeof(c->type), "%s", lock_custom_type_ids[type_idx]);
	snprintf(c->title, sizeof(c->title), "%s",
		lock_custom_default_titles[type_idx]);
	snprintf(c->content, sizeof(c->content), "%s",
		lock_custom_default_content[type_idx]);
	c->visible = true;
	c->x = 0.30 + 0.03 * (double)(slot % 4);
	c->y = 0.42 + 0.03 * (double)(slot % 3);
	if (c->x + 0.24 > 1.0) c->x = 0.74;
	if (c->y + 0.16 > 1.0) c->y = 0.82;
	c->w = 0.24;
	c->h = 0.16;
	c->color[0] = 0;
	c->opacity = 0.86;
	c->blur = false;
	c->radius = 18.0;
	c->font_scale = 1.0;
}

static void lock_custom_unique_id(struct locklayout *l,
		struct locklayout_custom_card *c) {
	for (int n = 1; n < 1000; n++) {
		char id[LOCKLAYOUT_CUSTOM_ID_MAX];
		snprintf(id, sizeof(id), "custom-%d", n);
		bool used = false;
		for (int i = 0; i < l->custom_count; i++) {
			const struct locklayout_custom_card *o = &l->custom[i];
			if (o == c)
				continue;
			if (strcmp(o->id, id) == 0) {
				used = true;
				break;
			}
		}
		if (!used) {
			snprintf(c->id, sizeof(c->id), "%s", id);
			return;
		}
	}
}


static const char *const lock_card_ids[LOCKLAYOUT_CARD_COUNT] = {
	"monitor", "session", "quote", "media"
};
static const char *const lock_card_labels[LOCKLAYOUT_CARD_COUNT] = {
	"Monitor", "Session", "Quote", "Media"
};
static const char *const lock_color_keys[3] = {
	"lock_color_bg", "lock_color_fg", "lock_color_accent"
};

static bool lock_hex_valid(const char *s) {
	if (!s || s[0] != '#' || strlen(s) != 7)
		return false;
	for (int i = 1; i < 7; i++)
		if (!isxdigit((unsigned char)s[i]))
			return false;
	return true;
}

static void lock_hex_copy(char *dst, size_t cap, const char *src) {
	size_t i = 0;
	if (!dst || cap == 0)
		return;
	for (; src && src[i] && i + 1 < cap; i++)
		dst[i] = (char)tolower((unsigned char)src[i]);
	dst[i] = 0;
}

static char *lock_color_field(struct locklayout_style *s, int ci) {
	if (ci == 0) return s->bg_color;
	if (ci == 1) return s->fg_color;
	return s->accent_color;
}

/* Snapshots the layout before an edit; the oldest entry is dropped when full. */
static void lock_push_undo(struct settings_state *st) {
	if (st->lock_undo_n >= S_LOCK_UNDO) {
		memmove(&st->lock_undo[0], &st->lock_undo[1],
			(size_t)(S_LOCK_UNDO - 1) * sizeof(st->lock_undo[0]));
		st->lock_undo_n = S_LOCK_UNDO - 1;
	}
	st->lock_undo[st->lock_undo_n++] = st->lock;
}

static double lock_grid_step(const struct settings_state *st) {
	double step = st->lock.style.grid_snap;
	if (!isfinite(step) || step < LOCKLAYOUT_GRID_SNAP_MIN ||
	    step > LOCKLAYOUT_GRID_SNAP_MAX)
		step = LOCKLAYOUT_GRID_SNAP_MIN;
	return step;
}

static double lock_snap(double v, double step, double lo, double hi) {
	if (!isfinite(v))
		return lo;
	double t = round(v / step) * step;
	if (t < lo) t = lo;
	if (t > hi) t = hi;
	return t;
}

/* Applies one card through the backend validator after snapping its rect to
 * the layout grid and clamping it inside the screen. Returns false (and leaves
 * the layout untouched) when the backend rejects the values. */
static bool lock_apply_card(struct settings_state *st, int slot, bool visible,
		double x, double y, double w, double h) {
	if (slot < 0 || slot >= LOCKLAYOUT_CARD_COUNT)
		return false;
	double step = lock_grid_step(st);
	double maxsz = LOCKLAYOUT_CARD_MAX_SIZE;
	w = lock_snap(w, step, S_LOCK_MIN_CARD, maxsz);
	h = lock_snap(h, step, S_LOCK_MIN_CARD, maxsz);
	double maxx = maxsz - w, maxy = maxsz - h;
	x = lock_snap(x, step, 0.0, maxx);
	y = lock_snap(y, step, 0.0, maxy);
	if (x > maxx) x = maxx;
	if (y > maxy) y = maxy;
	if (x < 0.0) x = 0.0;
	if (y < 0.0) y = 0.0;
	return locklayout_card_set(&st->lock, lock_card_ids[slot], visible, x, y, w, h);
}

/* Applies snapped geometry to a custom card. The backend normalizes again
 * when the layout is saved or serialized. */
static bool lock_apply_custom_rect(struct settings_state *st, int idx,
		double x, double y, double w, double h) {
	if (!st || idx < 0 || idx >= st->lock.custom_count)
		return false;
	struct locklayout_custom_card *c = &st->lock.custom[idx];
	double step = lock_grid_step(st);
	double maxsz = LOCKLAYOUT_CARD_MAX_SIZE;
	double minh = LOCKLAYOUT_CUSTOM_CARD_MIN_H;
	w = lock_snap(w, step, S_LOCK_MIN_CARD, maxsz);
	h = lock_snap(h, step, minh, maxsz);
	double maxx = maxsz - w, maxy = maxsz - h;
	if (maxx < 0.0) maxx = 0.0;
	if (maxy < 0.0) maxy = 0.0;
	x = lock_snap(x, step, 0.0, maxx);
	y = lock_snap(y, step, 0.0, maxy);
	if (x > maxx) x = maxx;
	if (y > maxy) y = maxy;
	if (x < 0.0) x = 0.0;
	if (y < 0.0) y = 0.0;
	c->x = x;
	c->y = y;
	c->w = w;
	c->h = h;
	return true;
}

static void lock_add_custom(struct settings_state *st, int type_idx) {
	if (!st || type_idx < 0 || type_idx >= LOCK_CUSTOM_TYPE_COUNT)
		return;
	if (st->lock.custom_count >= LOCKLAYOUT_MAX_CUSTOM) {
		set_message(st, "urgent", "At most 8 custom cards - remove one first");
		return;
	}
	lock_push_undo(st);
	int idx = st->lock.custom_count++;
	struct locklayout_custom_card *c = &st->lock.custom[idx];
	lock_custom_defaults(c, type_idx, idx);
	lock_custom_unique_id(&st->lock, c);
	st->lock.dirty = true;
	st->lock_sel = LOCK_SEL_CUSTOM + idx;
	set_message(st, "ok", "%s card added - drag it in the preview or edit below",
		lock_custom_type_chips[type_idx]);
}

static void lock_duplicate_custom(struct settings_state *st) {
	struct locklayout_custom_card *src = lock_sel_custom(st);
	if (!src) {
		set_message(st, "ok", "Select a custom card to duplicate");
		return;
	}
	if (st->lock.custom_count >= LOCKLAYOUT_MAX_CUSTOM) {
		set_message(st, "urgent", "At most 8 custom cards - remove one first");
		return;
	}
	struct locklayout_custom_card copy = *src;
	lock_push_undo(st);
	int idx = st->lock.custom_count++;
	struct locklayout_custom_card *dst = &st->lock.custom[idx];
	*dst = copy;
	lock_custom_unique_id(&st->lock, dst);
	dst->x += 0.03;
	dst->y += 0.03;
	double maxx = 1.0 - dst->w, maxy = 1.0 - dst->h;
	if (dst->x > maxx) dst->x = maxx < 0.0 ? 0.0 : maxx;
	if (dst->y > maxy) dst->y = maxy < 0.0 ? 0.0 : maxy;
	st->lock.dirty = true;
	st->lock_sel = LOCK_SEL_CUSTOM + idx;
	set_message(st, "ok", "Custom card duplicated");
}

static void lock_delete_custom(struct settings_state *st) {
	struct locklayout_custom_card *src = lock_sel_custom(st);
	if (!src) {
		set_message(st, "ok", "No custom card selected");
		return;
	}
	int idx = st->lock_sel - LOCK_SEL_CUSTOM;
	lock_push_undo(st);
	for (int i = idx; i + 1 < st->lock.custom_count; i++)
		st->lock.custom[i] = st->lock.custom[i + 1];
	st->lock.custom_count--;
	memset(&st->lock.custom[st->lock.custom_count], 0,
		sizeof(st->lock.custom[0]));
	st->lock.dirty = true;
	st->lock_sel = -1;
	st->lock_drag = 0;
	set_message(st, "ok", "Custom card deleted - Undo restores it");
}

/* Commits title/content/colour edits for the selected custom card. */
static void lock_finish_custom_edit(struct settings_state *st, const char *key) {
	struct locklayout_custom_card *c = lock_sel_custom(st);
	if (!c) {
		set_message(st, "urgent", "Select a custom card first");
		return;
	}
	if (strcmp(key, "lock_custom_color") == 0) {
		if (st->edit_buf[0] && !lock_hex_valid(st->edit_buf)) {
			set_message(st, "urgent",
				"Invalid colour - use #rrggbb or leave empty for theme text");
			return;
		}
		char norm[LOCKLAYOUT_COLOR_MAX];
		norm[0] = 0;
		if (st->edit_buf[0])
			lock_hex_copy(norm, sizeof(norm), st->edit_buf);
		if (strcmp(c->color, norm) == 0)
			return;
		lock_push_undo(st);
		c = lock_sel_custom(st);
		memcpy(c->color, norm, sizeof(c->color));
		st->lock.dirty = true;
		set_message(st, "ok", norm[0] ? "Card colour set to %s" :
			"Card colour follows the theme", norm);
		return;
	}
	bool title = strcmp(key, "lock_custom_title") == 0;
	const char *cur = title ? c->title : c->content;
	if (strcmp(cur, st->edit_buf) == 0)
		return;
	lock_push_undo(st);
	c = lock_sel_custom(st);
	if (title)
		snprintf(c->title, sizeof(c->title), "%.*s",
			(int)(sizeof(c->title) - 1), st->edit_buf);
	else
		snprintf(c->content, sizeof(c->content), "%.*s",
			(int)(sizeof(c->content) - 1), st->edit_buf);
	st->lock.dirty = true;
	set_message(st, "ok", "%s updated", title ? "Title" : "Content");
}

static bool lock_nudge(struct settings_state *st, int dx, int dy) {
	if (lock_sel_is_custom(st->lock_sel)) {
		struct locklayout_custom_card *c = lock_sel_custom(st);
		if (!c)
			return false;
		int idx = st->lock_sel - LOCK_SEL_CUSTOM;
		double step = lock_grid_step(st);
		double maxx = LOCKLAYOUT_CARD_MAX_SIZE - c->w;
		double maxy = LOCKLAYOUT_CARD_MAX_SIZE - c->h;
		double ox = c->x, oy = c->y;
		double tx = lock_snap(ox + (double)dx * step, step, 0.0, maxx);
		double ty = lock_snap(oy + (double)dy * step, step, 0.0, maxy);
		if (fabs(tx - ox) < 1e-12 && fabs(ty - oy) < 1e-12)
			return false;
		lock_push_undo(st);
		lock_apply_custom_rect(st, idx, tx, ty, c->w, c->h);
		set_message(st, "ok", "Custom card moved");
		return true;
	}
	if (st->lock_sel < 0 || st->lock_sel >= LOCKLAYOUT_CARD_COUNT)
		return false;
	int slot = st->lock_sel;
	if (!st->lock.cards[slot].visible)
		return false;
	const struct locklayout_card *c = &st->lock.cards[slot];
	double ox = c->x, oy = c->y, w = c->w, h = c->h;
	double step = lock_grid_step(st);
	double maxx = LOCKLAYOUT_CARD_MAX_SIZE - w;
	double maxy = LOCKLAYOUT_CARD_MAX_SIZE - h;
	double tx = lock_snap(ox + (double)dx * step, step, 0.0, maxx);
	double ty = lock_snap(oy + (double)dy * step, step, 0.0, maxy);
	struct locklayout before = st->lock;
	if (!lock_apply_card(st, slot, true, tx, ty, w, h)) {
		st->lock = before;
		return false;
	}
	if (fabs(st->lock.cards[slot].x - ox) < 1e-12 &&
	    fabs(st->lock.cards[slot].y - oy) < 1e-12) {
		st->lock = before; /* already at the edge: no change, no undo entry */
		return false;
	}
	st->lock = before;
	lock_push_undo(st);
	lock_apply_card(st, slot, true, tx, ty, w, h);
	set_message(st, "ok", "%s card moved", lock_card_labels[slot]);
	return true;
}

static bool lock_toggle_selected(struct settings_state *st) {
	if (lock_sel_is_custom(st->lock_sel)) {
		struct locklayout_custom_card *c = lock_sel_custom(st);
		if (!c) {
			set_message(st, "ok", "Click a card in the preview to select it");
			return true;
		}
		bool vis = !c->visible;
		lock_push_undo(st);
		lock_sel_custom(st)->visible = vis;
		st->lock.dirty = true;
		if (!vis)
			st->lock_sel = -1;
		set_message(st, "ok", vis ? "Custom card shown" : "Custom card hidden");
		return true;
	}
	if (st->lock_sel < 0 || st->lock_sel >= LOCKLAYOUT_CARD_COUNT) {
		set_message(st, "ok", "Click a card in the preview to select it");
		return true;
	}
	int slot = st->lock_sel;
	const struct locklayout_card *c = &st->lock.cards[slot];
	bool vis = !c->visible;
	double x = c->x, y = c->y, w = c->w, h = c->h;
	lock_push_undo(st);
	if (!lock_apply_card(st, slot, vis, x, y, w, h)) {
		st->lock_undo_n--;
		set_message(st, "urgent", "Could not update the card");
		return true;
	}
	if (!vis)
		st->lock_sel = -1;
	set_message(st, "ok", vis ? "%s card shown" : "%s card hidden",
		lock_card_labels[slot]);
	return true;
}

static void lock_hide_selected(struct settings_state *st) {
	if (lock_sel_is_custom(st->lock_sel)) {
		lock_delete_custom(st);
		return;
	}
	if (st->lock_sel < 0 || st->lock_sel >= LOCKLAYOUT_CARD_COUNT ||
	    !st->lock.cards[st->lock_sel].visible) {
		set_message(st, "ok", "No card selected");
		return;
	}
	int slot = st->lock_sel;
	const struct locklayout_card *c = &st->lock.cards[slot];
	double x = c->x, y = c->y, w = c->w, h = c->h;
	lock_push_undo(st);
	if (!lock_apply_card(st, slot, false, x, y, w, h)) {
		st->lock_undo_n--;
		set_message(st, "urgent", "Could not hide the card");
		return;
	}
	st->lock_sel = -1;
	set_message(st, "ok", "%s card removed - use Add card to show it again",
		lock_card_labels[slot]);
}

static void lock_show_card(struct settings_state *st, int slot) {
	if (slot < 0 || slot >= LOCKLAYOUT_CARD_COUNT || st->lock.cards[slot].visible)
		return;
	const struct locklayout_card *c = &st->lock.cards[slot];
	double x = c->x, y = c->y, w = c->w, h = c->h;
	lock_push_undo(st);
	if (!lock_apply_card(st, slot, true, x, y, w, h)) {
		st->lock_undo_n--;
		set_message(st, "urgent", "Could not show the card");
		return;
	}
	st->lock_sel = slot;
	set_message(st, "ok", "%s card added", lock_card_labels[slot]);
}

static void lock_save(struct settings_state *st) {
	if (locklayout_save(&st->lock)) {
		st->lock.dirty = false;
		snprintf(st->lock_note, sizeof(st->lock_note),
			"Saved - the lock screen reads this layout at startup");
		set_message(st, "ok", "Saved");
	} else {
		set_message(st, "urgent", "Could not save lock layout - check ~/.config/polaris");
	}
	pui_app_request_redraw(st->app);
}

/* Restores the built-in defaults; the previous layout goes on the undo stack. */
static void lock_reset(struct settings_state *st) {
	if (!st)
		return;
	lock_push_undo(st);
	locklayout_defaults(&st->lock);
	st->lock.dirty = true;
	st->lock_sel = -1;
	st->lock_drag = 0;
	st->lock_slider_drag = 0;
	if (st->app) {
		set_message(st, "ok", "Lock Screen layout reset to defaults");
		pui_app_request_redraw(st->app);
	}
}

static void lock_undo(struct settings_state *st) {
	if (st->lock_undo_n <= 0) {
		set_message(st, "ok", "Nothing to undo");
		pui_app_request_redraw(st->app);
		return;
	}
	st->lock = st->lock_undo[--st->lock_undo_n];
	if (lock_sel_is_custom(st->lock_sel)) {
		if (st->lock_sel - LOCK_SEL_CUSTOM >= st->lock.custom_count)
			st->lock_sel = -1;
	} else if (st->lock_sel >= 0 && (st->lock_sel >= LOCKLAYOUT_CARD_COUNT ||
	    !st->lock.cards[st->lock_sel].visible)) {
		st->lock_sel = -1;
	}
	st->lock_drag = 0;
	st->lock_slider_drag = 0;
	set_message(st, "ok", "Undone");
	pui_app_request_redraw(st->app);
}

/* Commits a hex colour field. Invalid input is rejected and leaves the layout
 * untouched; valid input is stored lowercase so the file stays canonical. */
static void lock_finish_color_edit(struct settings_state *st, const char *key) {
	int ci = -1;
	for (int i = 0; i < 3; i++)
		if (strcmp(key, lock_color_keys[i]) == 0) {
			ci = i;
			break;
		}
	if (ci < 0)
		return;
	if (st->edit_buf[0] == 0 && ci == 2) {
		/* Empty accent = follow the shell accent. */
		char *dst = lock_color_field(&st->lock.style, ci);
		if (dst[0] == 0) { set_message(st, "ok", "Accent already follows shell"); return; }
		lock_push_undo(st);
		dst[0] = 0;
		st->lock.dirty = true;
		set_message(st, "ok", "Accent now follows the shell accent");
		return;
	}
	if (!lock_hex_valid(st->edit_buf)) {
		set_message(st, "urgent", "Invalid colour - use #rrggbb, e.g. #e8b86d (accent: empty = shell accent)");
		return;
	}
	char norm[LOCKLAYOUT_COLOR_MAX];
	lock_hex_copy(norm, sizeof(norm), st->edit_buf);
	char *dst = lock_color_field(&st->lock.style, ci);
	if (strcmp(dst, norm) == 0) {
		set_message(st, "ok", "Colour unchanged");
		return;
	}
	lock_push_undo(st);
	memcpy(dst, norm, LOCKLAYOUT_COLOR_MAX);
	st->lock.dirty = true;
	set_message(st, "ok", "%s colour set to %s",
		ci == 0 ? "Background" : ci == 1 ? "Text" : "Accent", norm);
}

static void lock_sl_bounds(int k, double *lo, double *hi, double *step) {
	if (k == 0) {
		*lo = LOCKLAYOUT_OPACITY_MIN; *hi = LOCKLAYOUT_OPACITY_MAX; *step = 0.01;
	} else if (k == 1) {
		*lo = LOCKLAYOUT_RADIUS_MIN; *hi = LOCKLAYOUT_RADIUS_MAX; *step = 1.0;
	} else {
		*lo = LOCKLAYOUT_FONT_SCALE_MIN; *hi = LOCKLAYOUT_FONT_SCALE_MAX; *step = 0.01;
	}
}

/* Sets a style slider from the pointer x (normalized to its track), stepping
 * to the slider's increment. The first change of a drag pushes one snapshot. */
static void lock_slider_set(struct settings_state *st, int k, double x) {
	if (k < 0 || k > 2)
		return;
	double lo, hi, step;
	lock_sl_bounds(k, &lo, &hi, &step);
	double w = st->lk_sl_w[k];
	if (w <= 0)
		return;
	double f = (x - st->lk_sl_x[k]) / w;
	if (f < 0) f = 0;
	if (f > 1) f = 1;
	double v = lo + f * (hi - lo);
	v = lo + round((v - lo) / step) * step;
	if (v < lo) v = lo;
	if (v > hi) v = hi;
	struct locklayout_custom_card *selc = lock_sel_custom(st);
	double *dst = selc ? (k == 0 ? &selc->opacity :
		k == 1 ? &selc->radius : &selc->font_scale) :
		(k == 0 ? &st->lock.style.opacity :
		k == 1 ? &st->lock.style.radius : &st->lock.style.font_scale);
	if (fabs(*dst - v) < 1e-12)
		return;
	if (!st->lock_slider_pushed) {
		lock_push_undo(st);
		st->lock_slider_pushed = true;
		dst = selc ? (k == 0 ? &lock_sel_custom(st)->opacity :
			k == 1 ? &lock_sel_custom(st)->radius :
			&lock_sel_custom(st)->font_scale) :
			(k == 0 ? &st->lock.style.opacity :
			k == 1 ? &st->lock.style.radius : &st->lock.style.font_scale);
	}
	*dst = v;
	st->lock.dirty = true;
}

/* Loads the saved layout (defaults on missing/corrupt) and records which case
 * happened. lstat is used instead of access() so a symlink at the layout path
 * is reported as "not a regular file" and never followed. */
static void lock_init(struct settings_state *st) {
	st->lock_sel = -1;
	st->lock_hover_card = -1;
	st->lock_hover_btn = 0;
	st->lock_drag = 0;
	st->lock_drag_pushed = false;
	st->lock_slider_drag = 0;
	st->lock_slider_pushed = false;
	st->lock_undo_n = 0;
	st->lock_note[0] = 0;
	char path[LOCKLAYOUT_PATH_MAX];
	bool present = false, regular = false;
	if (locklayout_path(path, sizeof(path))) {
		struct stat sb;
		if (lstat(path, &sb) == 0) {
			present = true;
			regular = S_ISREG(sb.st_mode);
		}
	}
	if (locklayout_load(&st->lock)) {
		snprintf(st->lock_note, sizeof(st->lock_note), "Loaded saved layout");
	} else if (present && !regular) {
		snprintf(st->lock_note, sizeof(st->lock_note),
			"Layout file is not a regular file - defaults loaded");
	} else if (present) {
		snprintf(st->lock_note, sizeof(st->lock_note),
			"Layout file was corrupt - defaults loaded");
	} else {
		snprintf(st->lock_note, sizeof(st->lock_note),
			"No saved layout - using defaults");
	}
}

static bool lock_action_enabled(const struct settings_state *st, int id) {
	bool have_fixed = st->lock_sel >= 0 && st->lock_sel < LOCKLAYOUT_CARD_COUNT &&
		st->lock.cards[st->lock_sel].visible;
	const struct locklayout_custom_card *cc = lock_sel_custom((struct settings_state *)st);
	bool have_custom = cc && cc->visible;
	if (id == LK_HIT_TOGGLE || id == LK_HIT_REMOVE)
		return have_fixed || have_custom;
	if (id == LK_HIT_CDEL || id == LK_HIT_CDUP || id == LK_HIT_CBLUR ||
			id == LK_HIT_CTITLE || id == LK_HIT_CCONTENT ||
			id == LK_HIT_CCOLOR)
		return have_custom;
	if (id == LK_HIT_UNDO)
		return st->lock_undo_n > 0;
	if (id >= LK_HIT_ADD0 && id < LK_HIT_ADD0 + LOCKLAYOUT_CARD_COUNT)
		return !st->lock.cards[id - LK_HIT_ADD0].visible;
	if (id >= LK_HIT_CADD0 && id < LK_HIT_CADD0 + LOCK_CUSTOM_TYPE_COUNT)
		return st->lock.custom_count < LOCKLAYOUT_MAX_CUSTOM;
	if (id >= LK_HIT_COLOR0 && id < LK_HIT_COLOR0 + 3)
		return true;
	return id == LK_HIT_SAVE || id == LK_HIT_RESET;
}

/* Enabled control under the pointer, or LK_HIT_NONE. */
static int lock_hit_button(const struct settings_state *st, double x, double y) {
	for (int id = 1; id < LK_HIT_MAX; id++) {
		if (st->lk_hit_w[id] <= 0 || st->lk_hit_h[id] <= 0)
			continue;
		if (x < st->lk_hit_x[id] || x > st->lk_hit_x[id] + st->lk_hit_w[id] ||
		    y < st->lk_hit_y[id] || y > st->lk_hit_y[id] + st->lk_hit_h[id])
			continue;
		if (lock_action_enabled(st, id))
			return id;
	}
	return LK_HIT_NONE;
}

static void lock_card_rect(const struct settings_state *st, int slot,
		double *rx, double *ry, double *rw, double *rh) {
	const struct locklayout_card *c = &st->lock.cards[slot];
	*rx = st->lk_px + c->x * st->lk_pw;
	*ry = st->lk_py + c->y * st->lk_ph;
	*rw = c->w * st->lk_pw;
	*rh = c->h * st->lk_ph;
}

/* Topmost visible card under the pointer (later cards draw on top), or -1. */
static int lock_card_at(const struct settings_state *st, double x, double y) {
	if (st->lk_pw <= 0 || st->lk_ph <= 0)
		return -1;
	if (x < st->lk_px || x > st->lk_px + st->lk_pw ||
	    y < st->lk_py || y > st->lk_py + st->lk_ph)
		return -1;
	for (int i = LOCKLAYOUT_CARD_COUNT - 1; i >= 0; i--) {
		if (!st->lock.cards[i].visible)
			continue;
		double rx, ry, rw, rh;
		lock_card_rect(st, i, &rx, &ry, &rw, &rh);
		if (x >= rx && x <= rx + rw && y >= ry && y <= ry + rh)
			return i;
	}
	return -1;
}

static void lock_pointer_drag(struct settings_state *st, double x, double y) {
	if (st->lock_drag == 0)
		return;
	if (lock_sel_is_custom(st->lock_sel)) {
		int idx = st->lock_sel - LOCK_SEL_CUSTOM;
		if (idx < 0 || idx >= st->lock.custom_count ||
		    !st->lock.custom[idx].visible || st->lk_pw <= 0 ||
		    st->lk_ph <= 0) {
			st->lock_drag = 0;
			return;
		}
		const struct locklayout_custom_card *c = &st->lock.custom[idx];
		double nx = (x - st->lk_px) / st->lk_pw;
		double ny = (y - st->lk_py) / st->lk_ph;
		double x0 = c->x, y0 = c->y, w0 = c->w, h0 = c->h;
		double tx, ty, tw, th;
		if (st->lock_drag == 1) {
			tx = nx - st->lock_drag_off_x;
			ty = ny - st->lock_drag_off_y;
			tw = w0;
			th = h0;
		} else {
			tx = x0;
			ty = y0;
			tw = nx - x0;
			th = ny - y0;
		}
		struct locklayout before = st->lock;
		if (!lock_apply_custom_rect(st, idx, tx, ty, tw, th)) {
			st->lock = before;
			return;
		}
		const struct locklayout_custom_card *nc = &st->lock.custom[idx];
		bool changed = fabs(nc->x - x0) > 1e-12 || fabs(nc->y - y0) > 1e-12 ||
			fabs(nc->w - w0) > 1e-12 || fabs(nc->h - h0) > 1e-12;
		if (!changed) {
			st->lock = before;
			return;
		}
		if (!st->lock_drag_pushed) {
			st->lock = before;
			lock_push_undo(st);
			st->lock_drag_pushed = true;
			lock_apply_custom_rect(st, idx, tx, ty, tw, th);
		}
		st->lock.dirty = true;
		return;
	}
	int slot = st->lock_sel;
	if (slot < 0 || slot >= LOCKLAYOUT_CARD_COUNT || !st->lock.cards[slot].visible ||
	    st->lk_pw <= 0 || st->lk_ph <= 0) {
		st->lock_drag = 0;
		return;
	}
	const struct locklayout_card *c = &st->lock.cards[slot];
	double nx = (x - st->lk_px) / st->lk_pw;
	double ny = (y - st->lk_py) / st->lk_ph;
	double x0 = c->x, y0 = c->y, w0 = c->w, h0 = c->h;
	double tx, ty, tw, th;
	if (st->lock_drag == 1) {
		tx = nx - st->lock_drag_off_x;
		ty = ny - st->lock_drag_off_y;
		tw = w0;
		th = h0;
	} else {
		tx = x0;
		ty = y0;
		tw = nx - x0;
		th = ny - y0;
	}
	struct locklayout before = st->lock;
	if (!lock_apply_card(st, slot, true, tx, ty, tw, th)) {
		st->lock = before;
		return;
	}
	const struct locklayout_card *nc = &st->lock.cards[slot];
	bool changed = fabs(nc->x - x0) > 1e-12 || fabs(nc->y - y0) > 1e-12 ||
		fabs(nc->w - w0) > 1e-12 || fabs(nc->h - h0) > 1e-12;
	if (!changed) {
		st->lock = before;
		return;
	}
	if (!st->lock_drag_pushed) {
		/* First real change of this drag: snapshot the pre-drag layout. */
		st->lock = before;
		lock_push_undo(st);
		st->lock_drag_pushed = true;
		lock_apply_card(st, slot, true, tx, ty, tw, th);
	}
}

/* Handles any press inside the Lock Screen body. Returns true when consumed. */
static bool lock_pointer_press(struct settings_state *st, double x, double y) {
	int hit = lock_hit_button(st, x, y);
	if (hit != LK_HIT_NONE) {
		st->search_focus = false;
		st->editing_key[0] = 0;
		switch (hit) {
		case LK_HIT_TOGGLE:
			lock_toggle_selected(st);
			break;
		case LK_HIT_REMOVE:
			lock_hide_selected(st);
			break;
		case LK_HIT_SAVE:
			lock_save(st);
			break;
		case LK_HIT_RESET:
			lock_reset(st);
			break;
		case LK_HIT_UNDO:
			lock_undo(st);
			break;
		case LK_HIT_CDUP:
			lock_duplicate_custom(st);
			break;
		case LK_HIT_CDEL:
			lock_delete_custom(st);
			break;
		case LK_HIT_CBLUR: {
			struct locklayout_custom_card *cc = lock_sel_custom(st);
			if (cc) {
				lock_push_undo(st);
				cc = lock_sel_custom(st);
				cc->blur = !cc->blur;
				st->lock.dirty = true;
				set_message(st, "ok", cc->blur ? "Card blur on" :
					"Card blur off");
			}
			break;
		}
		default: {
			int slot = hit - LK_HIT_ADD0;
			int ci = hit - LK_HIT_COLOR0;
			if (hit >= LK_HIT_CADD0 && hit < LK_HIT_CADD0 + LOCK_CUSTOM_TYPE_COUNT) {
				lock_add_custom(st, hit - LK_HIT_CADD0);
			} else if (hit == LK_HIT_CTITLE || hit == LK_HIT_CCONTENT ||
					hit == LK_HIT_CCOLOR) {
				struct locklayout_custom_card *cc = lock_sel_custom(st);
				if (cc) {
					const char *cur = hit == LK_HIT_CTITLE ? cc->title :
						hit == LK_HIT_CCONTENT ? cc->content : cc->color;
					snprintf(st->editing_key, sizeof(st->editing_key), "%s",
						hit == LK_HIT_CTITLE ? "lock_custom_title" :
						hit == LK_HIT_CCONTENT ? "lock_custom_content" :
						"lock_custom_color");
					snprintf(st->edit_buf, sizeof(st->edit_buf), "%s", cur);
					st->capturing_action[0] = 0;
					pui_app_request_redraw(st->app);
				}
			} else if (slot >= 0 && slot < LOCKLAYOUT_CARD_COUNT) {
				lock_show_card(st, slot);
			} else if (ci >= 0 && ci < 3) {
				const char *cur = lock_color_field(&st->lock.style, ci);
				snprintf(st->editing_key, sizeof(st->editing_key), "%s",
					lock_color_keys[ci]);
				snprintf(st->edit_buf, sizeof(st->edit_buf), "%s", cur);
				st->capturing_action[0] = 0;
				pui_app_request_redraw(st->app);
			}
			break;
		}
		}
		pui_app_request_redraw(st->app);
		return true;
	}
	/* Style sliders. */
	for (int k = 0; k < 3; k++) {
		if (st->lk_sl_w[k] <= 0)
			continue;
		if (y >= st->lk_sl_y[k] && y <= st->lk_sl_y[k] + st->lk_sl_h[k] &&
		    x >= st->lk_sl_rx && x <= st->lk_sl_rx + st->lk_sl_rw) {
			st->editing_key[0] = 0;
			st->lock_slider_drag = k + 1;
			st->lock_slider_pushed = false;
			lock_slider_set(st, k, x);
			return true;
		}
	}
	/* Preview: resize handle of the selected card first, then a visible card. */
	if (st->lk_pw > 0 && st->lk_ph > 0 &&
	    x >= st->lk_px && x <= st->lk_px + st->lk_pw &&
	    y >= st->lk_py && y <= st->lk_py + st->lk_ph) {
		st->editing_key[0] = 0;
		double sc = ui_scale(st);
		double tol = 10.0 * sc;
		bool sel_vis = false;
		double sx = 0.0, sy = 0.0, sw = 0.0, sh = 0.0;
		if (lock_sel_is_custom(st->lock_sel)) {
			struct locklayout_custom_card *cc = lock_sel_custom(st);
			if (cc && cc->visible) {
				sel_vis = true;
				sx = cc->x; sy = cc->y; sw = cc->w; sh = cc->h;
			}
		} else if (st->lock_sel >= 0 && st->lock_sel < LOCKLAYOUT_CARD_COUNT &&
		    st->lock.cards[st->lock_sel].visible) {
			const struct locklayout_card *c = &st->lock.cards[st->lock_sel];
			sel_vis = true;
			sx = c->x; sy = c->y; sw = c->w; sh = c->h;
		}
		if (sel_vis) {
			double hx = st->lk_px + (sx + sw) * st->lk_pw;
			double hy = st->lk_py + (sy + sh) * st->lk_ph;
			if (fabs(x - hx) <= tol && fabs(y - hy) <= tol) {
				st->lock_drag = 2;
				st->lock_drag_pushed = false;
				return true;
			}
		}
		double nx = (x - st->lk_px) / st->lk_pw;
		double ny = (y - st->lk_py) / st->lk_ph;
		int found = -1;
		/* Custom cards draw above the fixed cards, so hit-test them first. */
		for (int i = st->lock.custom_count - 1; i >= 0; i--) {
			const struct locklayout_custom_card *c = &st->lock.custom[i];
			if (!c->visible)
				continue;
			if (nx >= c->x && nx <= c->x + c->w &&
			    ny >= c->y && ny <= c->y + c->h) {
				st->lock_sel = LOCK_SEL_CUSTOM + i;
				st->lock_drag = 1;
				st->lock_drag_pushed = false;
				st->lock_drag_off_x = nx - c->x;
				st->lock_drag_off_y = ny - c->y;
				set_message(st, "ok", "Custom card selected");
				return true;
			}
		}
		for (int i = LOCKLAYOUT_CARD_COUNT - 1; i >= 0; i--) {
			const struct locklayout_card *c = &st->lock.cards[i];
			if (!c->visible)
				continue;
			if (nx >= c->x && nx <= c->x + c->w &&
			    ny >= c->y && ny <= c->y + c->h) {
				found = i;
				break;
			}
		}
		if (found >= 0) {
			st->lock_sel = found;
			st->lock_drag = 1;
			st->lock_drag_pushed = false;
			st->lock_drag_off_x = nx - st->lock.cards[found].x;
			st->lock_drag_off_y = ny - st->lock.cards[found].y;
			set_message(st, "ok", "%s card selected", lock_card_labels[found]);
		} else {
			st->lock_sel = -1;
		}
		return true;
	}
	/* Anywhere else in the body: drop text focus but keep the selection. */
	st->editing_key[0] = 0;
	return true;
}

static void lock_draw_button(cairo_t *cr, struct settings_state *st, double sc, int id,
		double x, double y, double w, double h, const char *label,
		bool primary, bool enabled) {
	if (id > 0 && id < LK_HIT_MAX) {
		st->lk_hit_x[id] = x;
		st->lk_hit_y[id] = y;
		st->lk_hit_w[id] = w;
		st->lk_hit_h[id] = h;
	}
	bool hov = enabled && st->lock_hover_btn == id;
	if (primary) {
		pui_rgba(cr, !enabled ? st->theme.bg_alt : st->theme.accent);
		pui_rrect(cr, x, y, w, h, 7.0 * sc);
		cairo_fill(cr);
		pui_draw_text(cr, st->config.font, sc * 0.88, label, x, y, w, h,
			enabled ? ptheme_ink_on(st->theme.accent) : st->theme.fg_dim, 1, true);
		return;
	}
	pui_rgba(cr, hov ? st->theme.selection : st->theme.bg);
	pui_rrect(cr, x, y, w, h, 7.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, hov ? st->theme.fg_dim : st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, x + 0.5 * sc, y + 0.5 * sc, w - 1.0 * sc, h - 1.0 * sc, 7.0 * sc);
	cairo_stroke(cr);
	pui_draw_text(cr, st->config.font, sc * 0.88, label, x, y, w, h,
		enabled ? (hov ? st->theme.fg : st->theme.fg_dim) : st->theme.border, 1, true);
}

/* Scaled 16:9 preview of the lock screen: styled background, the four cards at
 * their normalized rects (hidden ones ghosted) and the selected card's handle. */
static void lock_draw_preview(cairo_t *cr, struct settings_state *st, double px,
		double py, double pw, double ph, double sc) {
	st->lk_px = px;
	st->lk_py = py;
	st->lk_pw = pw;
	st->lk_ph = ph;
	const struct locklayout_style *sty = &st->lock.style;
	/* Empty lock-layout colours follow the shell theme (st->theme). */
	uint32_t bg = st->theme.bg, fg = st->theme.fg, ac = st->theme.accent;
	if (!hex_parse(sty->bg_color, &bg)) bg = st->theme.bg;
	if (!hex_parse(sty->fg_color, &fg)) fg = st->theme.fg;
	if (!hex_parse(sty->accent_color, &ac)) ac = st->theme.accent;
	double rad = sty->radius;
	if (!isfinite(rad)) rad = 0;
	if (rad < LOCKLAYOUT_RADIUS_MIN) rad = LOCKLAYOUT_RADIUS_MIN;
	if (rad > LOCKLAYOUT_RADIUS_MAX) rad = LOCKLAYOUT_RADIUS_MAX;
	double rr = rad * sc * 0.5;
	if (rr > ph * 0.2) rr = ph * 0.2;
	double op = sty->opacity;
	if (!isfinite(op)) op = 1.0;
	if (op < LOCKLAYOUT_OPACITY_MIN) op = LOCKLAYOUT_OPACITY_MIN;
	if (op > LOCKLAYOUT_OPACITY_MAX) op = LOCKLAYOUT_OPACITY_MAX;
	pui_rgba(cr, st->theme.bg_alt);
	pui_rrect(cr, px, py, pw, ph, 4.0 * sc);
	cairo_fill(cr);
	cairo_save(cr);
	pui_rrect(cr, px, py, pw, ph, 4.0 * sc);
	cairo_clip(cr);
	unsigned alpha = (unsigned)lround(op * 255.0) & 0xffu;
	pui_rgba(cr, (bg << 8) | alpha);
	cairo_paint(cr);
	cairo_restore(cr);

	for (int i = 0; i < LOCKLAYOUT_CARD_COUNT; i++) {
		const struct locklayout_card *c = &st->lock.cards[i];
		double rx = px + c->x * pw, ry = py + c->y * ph;
		double rw = c->w * pw, rh = c->h * ph;
		if (rw < 1.0) rw = 1.0;
		if (rh < 1.0) rh = 1.0;
		bool sel = i == st->lock_sel && c->visible;
		bool hov = i == st->lock_hover_card && c->visible;
		double crr = rr * 0.6;
		if (crr > rw * 0.25) crr = rw * 0.25;
		if (crr > rh * 0.25) crr = rh * 0.25;
		if (crr < 2.0 * sc) crr = 2.0 * sc;
		if (!c->visible) {
			/* Ghost style: dashed outline and dim label. */
			cairo_save(cr);
			double dash[2] = { 4.0 * sc, 3.0 * sc };
			cairo_set_dash(cr, dash, 2, 0.0);
			pui_rgba(cr, (fg << 8) | 0x66u);
			cairo_set_line_width(cr, 1.0 * sc);
			pui_rrect(cr, rx + 0.5 * sc, ry + 0.5 * sc, rw - 1.0 * sc,
				rh - 1.0 * sc, crr);
			cairo_stroke(cr);
			cairo_restore(cr);
			double tw = rw - 8.0 * sc;
			if (tw < 4.0 * sc) tw = rw - 2.0 * sc;
			if (tw < 1.0) tw = 1.0;
			pui_draw_text(cr, st->config.font, sc * 0.8, lock_card_labels[i],
				rx + (rw - tw) / 2.0, ry, tw, rh, (fg << 8) | 0x78u, 0, true);
			continue;
		}
		pui_rgba(cr, (fg << 8) | (sel ? 0x30u : (hov ? 0x24u : 0x18u)));
		pui_rrect(cr, rx, ry, rw, rh, crr);
		cairo_fill(cr);
		/* Label plus two placeholder lines so a card reads as content. */
		double tx = rx + 5.0 * sc, tw = rw - 10.0 * sc;
		if (tw < 4.0 * sc) {
			tx = rx + 2.0 * sc;
			tw = rw - 4.0 * sc;
		}
		if (tw < 1.0) tw = 1.0;
		double lh = rh * 0.34;
		if (lh > 16.0 * sc) lh = 16.0 * sc;
		if (lh < 8.0 * sc) lh = 8.0 * sc;
		pui_draw_text(cr, st->config.font, sc * 0.8, lock_card_labels[i], tx,
			ry + 3.0 * sc, tw, lh,
			sel ? ((ac << 8) | 0xffu) : ((fg << 8) | 0xd0u), 0, true);
		if (rh > 36.0 * sc) {
			double ly = ry + 3.0 * sc + lh + 2.0 * sc;
			double bar = 3.0 * sc;
			double l1 = tw * 0.62, l2 = tw * 0.40;
			if (l1 > 2.0 * sc) {
				pui_rgba(cr, (fg << 8) | 0x55u);
				pui_rrect(cr, tx, ly, l1, bar, bar / 2.0);
				cairo_fill(cr);
			}
			if (l2 > 2.0 * sc && ly + bar * 3.2 < ry + rh - 3.0 * sc) {
				pui_rgba(cr, (fg << 8) | 0x36u);
				pui_rrect(cr, tx, ly + bar * 2.2, l2, bar, bar / 2.0);
				cairo_fill(cr);
			}
		}
		pui_rgba(cr, sel ? ((ac << 8) | 0xffu) :
			(hov ? ((fg << 8) | 0xb0u) : ((fg << 8) | 0x48u)));
		cairo_set_line_width(cr, sel ? 1.8 * sc : 1.0 * sc);
		pui_rrect(cr, rx + 0.5 * sc, ry + 0.5 * sc, rw - 1.0 * sc,
			rh - 1.0 * sc, crr);
		cairo_stroke(cr);
	}
	/* Custom cards sit on top of the fixed cards. */
	for (int i = 0; i < st->lock.custom_count && i < LOCKLAYOUT_MAX_CUSTOM; i++) {
		const struct locklayout_custom_card *cc = &st->lock.custom[i];
		if (!cc->visible)
			continue;
		double rx = px + cc->x * pw, ry = py + cc->y * ph;
		double rw = cc->w * pw, rh = cc->h * ph;
		if (rw < 1.0) rw = 1.0;
		if (rh < 1.0) rh = 1.0;
		bool sel = st->lock_sel == LOCK_SEL_CUSTOM + i;
		double crr = rr * 0.6;
		if (crr > rw * 0.25) crr = rw * 0.25;
		if (crr > rh * 0.25) crr = rh * 0.25;
		if (crr < 2.0 * sc) crr = 2.0 * sc;
		double op = isfinite(cc->opacity) ? cc->opacity : 0.86;
		if (op < LOCKLAYOUT_OPACITY_MIN) op = LOCKLAYOUT_OPACITY_MIN;
		if (op > LOCKLAYOUT_OPACITY_MAX) op = LOCKLAYOUT_OPACITY_MAX;
		unsigned a = (unsigned)lround(op * 255.0) & 0xffu;
		uint32_t cc_col = ac;
		if (cc->color[0]) {
			uint32_t parsed = 0;
			if (hex_parse(cc->color, &parsed))
				cc_col = parsed;
		}
		pui_rgba(cr, ((cc_col & 0xffffffu) << 8) | 0x20u);
		pui_rrect(cr, rx, ry, rw, rh, crr);
		cairo_fill(cr);
		double tx = rx + 5.0 * sc, tw = rw - 10.0 * sc;
		if (tw < 4.0 * sc) { tx = rx + 2.0 * sc; tw = rw - 4.0 * sc; }
		if (tw < 1.0) tw = 1.0;
		double lh = rh * 0.34;
		if (lh > 16.0 * sc) lh = 16.0 * sc;
		if (lh < 8.0 * sc) lh = 8.0 * sc;
		pui_draw_text(cr, st->config.font, sc * 0.8,
			cc->title[0] ? cc->title : cc->type, tx, ry + 3.0 * sc, tw, lh,
			sel ? ((ac << 8) | 0xffu) : ((fg << 8) | 0xd0u), 0, true);
		if (rh > 34.0 * sc && cc->content[0])
			pui_draw_text(cr, st->config.font, sc * 0.72, cc->content, tx,
				ry + 3.0 * sc + lh + 1.0 * sc, tw, rh - lh - 8.0 * sc,
				(fg << 8) | 0xa0u, 0, true);
		pui_rgba(cr, sel ? ((ac << 8) | 0xffu) : ((fg << 8) | (a >> 1)));
		cairo_set_line_width(cr, sel ? 1.8 * sc : 1.0 * sc);
		pui_rrect(cr, rx + 0.5 * sc, ry + 0.5 * sc, rw - 1.0 * sc,
			rh - 1.0 * sc, crr);
		cairo_stroke(cr);
	}
	/* Resize handle on top of every card so it stays grabbable. */
	{
		bool handle = false;
		double hx = 0.0, hy = 0.0;
		if (lock_sel_is_custom(st->lock_sel)) {
			struct locklayout_custom_card *cc = lock_sel_custom(st);
			if (cc && cc->visible) {
				handle = true;
				hx = px + (cc->x + cc->w) * pw;
				hy = py + (cc->y + cc->h) * ph;
			}
		} else if (st->lock_sel >= 0 && st->lock_sel < LOCKLAYOUT_CARD_COUNT &&
		    st->lock.cards[st->lock_sel].visible) {
			const struct locklayout_card *c = &st->lock.cards[st->lock_sel];
			handle = true;
			hx = px + (c->x + c->w) * pw;
			hy = py + (c->y + c->h) * ph;
		}
		if (handle) {
			pui_rgba(cr, (ac << 8) | 0xffu);
			cairo_arc(cr, hx, hy, 4.5 * sc, 0, 2 * S_PI);
			cairo_fill(cr);
			pui_rgba(cr, (bg << 8) | 0xffu);
			cairo_arc(cr, hx, hy, 1.8 * sc, 0, 2 * S_PI);
			cairo_fill(cr);
		}
	}
	/* Frame around the preview. */
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, px + 0.5 * sc, py + 0.5 * sc, pw - 1.0 * sc, ph - 1.0 * sc, 4.0 * sc);
	cairo_stroke(cr);
}

static void draw_lock_editor(cairo_t *cr, struct settings_state *st, double cx,
		double cw, double top, double bottom, double sc) {
	for (int i = 0; i < LK_HIT_MAX; i++) {
		st->lk_hit_w[i] = 0;
		st->lk_hit_h[i] = 0;
	}
	for (int k = 0; k < 3; k++)
		st->lk_sl_w[k] = 0;
	st->lk_pw = 0;
	st->lk_ph = 0;
	double limit = bottom - 4.0 * sc;
	/* Action row is pinned to the bottom edge of the page so Save stays
	 * visible at the default window size; controls above stay clear of it. */
	double abh = 25.0 * sc;
	double act_y = limit - abh;
	if (act_y < top + abh)
		act_y = top + abh;
	double ctl_limit = act_y - 6.0 * sc;
	/* Load note with an unsaved marker. */
	char note[220];
	snprintf(note, sizeof(note), "%s%s",
		st->lock_note[0] ? st->lock_note : "No saved layout - using defaults",
		st->lock.dirty ? "   * unsaved changes" : "");
	pui_draw_text(cr, st->config.font, sc * 0.84, note, cx, top, cw, 18.0 * sc,
		st->lock.dirty ? st->theme.accent : st->theme.fg_dim, 0, true);
	double y = top + 22.0 * sc;
	/* The preview takes the space left above the controls, up to the full
	 * content width, and always keeps a 16:9 aspect ratio. */
	double avail = ctl_limit - y - 220.0 * sc;
	if (avail < 60.0 * sc)
		avail = ctl_limit - y;
	if (avail < 30.0 * sc)
		avail = 30.0 * sc;
	double pwh = avail;
	double pww = pwh * 16.0 / 9.0;
	if (pww > cw) {
		pww = cw;
		pwh = pww * 9.0 / 16.0;
	}
	if (pww < 1.0) pww = 1.0;
	if (pwh < 1.0) pwh = 1.0;
	double px = cx + (cw - pww) / 2.0;
	lock_draw_preview(cr, st, px, y, pww, pwh, sc);
	y += pwh + 7.0 * sc;

	struct locklayout_custom_card *selc = lock_sel_custom(st);
	bool have_fixed = st->lock_sel >= 0 && st->lock_sel < LOCKLAYOUT_CARD_COUNT &&
		st->lock.cards[st->lock_sel].visible;
	bool have_custom = selc && selc->visible;
	bool have_sel = have_fixed || have_custom;
	double bh = 22.0 * sc, gap = 6.0 * sc;
	/* Row A: selection read-out with Hide (or Show), Duplicate/Remove. */
	if (y + bh <= ctl_limit + 1.0) {
		double bw_tog = have_custom ? 54.0 * sc : 62.0 * sc;
		double bw_rem = have_custom ? 60.0 * sc : 68.0 * sc;
		double bw_dup = 50.0 * sc;
		double rem_x = cx + cw - bw_rem;
		double tog_x = rem_x - gap - bw_tog;
		double dup_x = tog_x - gap - bw_dup;
		char sel[200];
		if (have_custom) {
			snprintf(sel, sizeof(sel),
				"Selected: %s (%s)  x %.2f  y %.2f  w %.2f  h %.2f",
				selc->title[0] ? selc->title : selc->type, selc->type,
				selc->x, selc->y, selc->w, selc->h);
		} else if (have_fixed) {
			const struct locklayout_card *c = &st->lock.cards[st->lock_sel];
			snprintf(sel, sizeof(sel),
				"Selected: %s   x %.2f  y %.2f  w %.2f  h %.2f",
				lock_card_labels[st->lock_sel], c->x, c->y, c->w, c->h);
		} else {
			snprintf(sel, sizeof(sel), "Selected: none - click a card in the preview");
		}
		double tw = (have_custom ? dup_x : tog_x) - cx - 6.0 * sc;
		if (tw < 10.0 * sc) tw = 10.0 * sc;
		pui_draw_text(cr, st->config.font, sc * 0.86, sel, cx, y, tw, bh,
			have_sel ? st->theme.fg : st->theme.fg_dim, 0, true);
		lock_draw_button(cr, st, sc, LK_HIT_TOGGLE, tog_x, y, bw_tog, bh,
			have_sel ? "Hide" : "Show", false, have_sel);
		if (have_custom) {
			lock_draw_button(cr, st, sc, LK_HIT_CDUP, dup_x, y, bw_dup, bh,
				"Dup", false, true);
			lock_draw_button(cr, st, sc, LK_HIT_CDEL, rem_x, y, bw_rem, bh,
				"Delete", false, true);
		} else {
			lock_draw_button(cr, st, sc, LK_HIT_REMOVE, rem_x, y, bw_rem, bh,
				"Remove", false, have_fixed);
		}
	}
	y += bh + 5.0 * sc;
	/* Row B: Add card - one chip for every hidden card. */
	if (y + bh <= ctl_limit + 1.0) {
		double ax = cx;
		pui_draw_text(cr, st->config.font, sc * 0.82, "Add card:", ax, y,
			56.0 * sc, bh, st->theme.fg_dim, 0, true);
		ax += 58.0 * sc;
		int nhidden = 0;
		for (int i = 0; i < LOCKLAYOUT_CARD_COUNT; i++) {
			if (st->lock.cards[i].visible)
				continue;
			nhidden++;
			char lbl[40];
			snprintf(lbl, sizeof(lbl), "+ %s", lock_card_labels[i]);
			double bw = pui_text_width(cr, st->config.font, sc * 0.86, lbl) + 18.0 * sc;
			if (ax + bw > cx + cw)
				break;
			lock_draw_button(cr, st, sc, LK_HIT_ADD0 + i, ax, y, bw, bh, lbl,
				false, true);
			ax += bw + gap;
		}
		if (nhidden == 0) {
			double tw = cx + cw - ax;
			if (tw > 10.0 * sc)
				pui_draw_text(cr, st->config.font, sc * 0.82,
					"All four cards are shown", ax, y, tw, bh,
					st->theme.fg_dim, 0, true);
		}
	}
	y += bh + 5.0 * sc;
	/* Row B2: add a custom card of any supported type. Chips wrap to a
	 * second line when the window is narrow. */
	if (y + bh <= ctl_limit + 1.0) {
		double ax = cx;
		pui_draw_text(cr, st->config.font, sc * 0.82, "New custom:", ax, y,
			70.0 * sc, bh, st->theme.fg_dim, 0, true);
		ax += 72.0 * sc;
		int line = 0;
		for (int t = 0; t < LOCK_CUSTOM_TYPE_COUNT; t++) {
			const char *lbl = lock_custom_type_chips[t];
			double bw = pui_text_width(cr, st->config.font, sc * 0.8, lbl) +
				16.0 * sc;
			if (ax + bw > cx + cw) {
				if (line >= 1)
					break;
				line = 1;
				ax = cx;
				y += bh + 4.0 * sc;
				if (y + bh > ctl_limit + 1.0)
					break;
			}
			lock_draw_button(cr, st, sc, LK_HIT_CADD0 + t, ax, y, bw, bh,
				lbl, false, st->lock.custom_count < LOCKLAYOUT_MAX_CUSTOM);
			ax += bw + 5.0 * sc;
		}
		y += bh + (bh + 4.0 * sc) * (double)line + 5.0 * sc;
	}
	/* Row C: style colours, or the selected custom card fields. */
	int nfields = selc ? 4 : 3;
	double fgap = 7.0 * sc;
	double fw = (cw - (double)(nfields - 1) * fgap) / (double)nfields;
	if (fw > 30.0 * sc && y + 34.0 * sc <= ctl_limit + 1.0) {
		static const char *const cnames[3] = { "Background", "Text", "Accent" };
		static const char *const custom_names[4] = { "Title", "Content", "Colour", "Backdrop" };
		static const char *const custom_keys[3] = {
			"lock_custom_title", "lock_custom_content", "lock_custom_color"
		};
		for (int ci = 0; ci < nfields; ci++) {
			double fx = cx + (double)ci * (fw + fgap);
			double fy = y + 13.0 * sc, fh = 21.0 * sc;
			if (selc && ci == 3) {
				pui_draw_text(cr, st->config.font, sc * 0.72,
					custom_names[ci], fx, y, fw, 12.0 * sc,
					st->theme.fg_dim, 0, true);
				lock_draw_button(cr, st, sc, LK_HIT_CBLUR, fx, fy, fw, fh,
					selc->blur ? "Blur on" : "Blur off", false,
					selc->visible);
				continue;
			}
			const char *label = selc ? custom_names[ci] : cnames[ci];
			pui_draw_text(cr, st->config.font, sc * 0.72, label, fx, y,
				fw, 12.0 * sc, st->theme.fg_dim, 0, true);
			bool editing = selc ?
				strcmp(st->editing_key, custom_keys[ci]) == 0 :
				strcmp(st->editing_key, lock_color_keys[ci]) == 0;
			const char *cur = selc ?
				(ci == 0 ? selc->title : ci == 1 ? selc->content :
					selc->color) :
				lock_color_field(&st->lock.style, ci);
			bool color_field = selc ? ci == 2 : true;
			double bx = fx, bwd = fw;
			if (color_field) {
				uint32_t rgb = 0;
				bool okc = hex_parse(cur, &rgb);
				double sw = 14.0 * sc;
				pui_rgba(cr, okc ? ((rgb << 8) | 0xffu) : st->theme.bg_alt);
				pui_rrect(cr, fx, fy + (fh - sw) / 2.0, sw, sw, 4.0 * sc);
				cairo_fill(cr);
				pui_rgba(cr, st->theme.border);
				cairo_set_line_width(cr, 1.0 * sc);
				pui_rrect(cr, fx + 0.5 * sc, fy + (fh - sw) / 2.0 + 0.5 * sc,
					sw - 1.0 * sc, sw - 1.0 * sc, 4.0 * sc);
				cairo_stroke(cr);
				bx = fx + sw + 5.0 * sc;
				bwd = fw - sw - 5.0 * sc;
			}
			pui_rgba(cr, st->theme.bg);
			pui_rrect(cr, bx, fy, bwd, fh, 6.0 * sc);
			cairo_fill(cr);
			pui_rgba(cr, editing ? st->theme.accent : st->theme.border);
			cairo_set_line_width(cr, editing ? 1.5 * sc : 1.0 * sc);
			pui_rrect(cr, bx + 0.5 * sc, fy + 0.5 * sc, bwd - 1.0 * sc,
				fh - 1.0 * sc, 6.0 * sc);
			cairo_stroke(cr);
			char shown[1100];
			if (editing)
				snprintf(shown, sizeof(shown), "%s|", st->edit_buf);
			else if (selc && ci == 2 && !cur[0])
				snprintf(shown, sizeof(shown), "(theme)");
			else
				snprintf(shown, sizeof(shown), "%s", cur);
			double tw = bwd - 12.0 * sc;
			if (tw < 4.0) tw = 4.0;
			pui_draw_text(cr, st->config.font, sc * 0.86, shown, bx + 6.0 * sc,
				fy, tw, fh, cur[0] ? st->theme.fg : st->theme.fg_dim, 0, true);
			int id = selc ? (ci == 0 ? LK_HIT_CTITLE :
				ci == 1 ? LK_HIT_CCONTENT : LK_HIT_CCOLOR) :
				LK_HIT_COLOR0 + ci;
			st->lk_hit_x[id] = fx;
			st->lk_hit_y[id] = fy;
			st->lk_hit_w[id] = fw;
			st->lk_hit_h[id] = fh;
		}
	}
	y += 13.0 * sc + 21.0 * sc + 3.0 * sc;
	/* Sliders: opacity, corner radius, font scale (backend ranges). */
	double sh_row = 20.0 * sc;
	double label_w = 92.0 * sc, val_w = 46.0 * sc;
	st->lk_sl_rx = cx;
	st->lk_sl_rw = cw;
	for (int k = 0; k < 3; k++) {
		if (y + sh_row > ctl_limit + 1.0)
			break;
		double lo, hi, step;
		lock_sl_bounds(k, &lo, &hi, &step);
		double v = selc ? (k == 0 ? selc->opacity :
			k == 1 ? selc->radius : selc->font_scale) :
			(k == 0 ? st->lock.style.opacity :
			k == 1 ? st->lock.style.radius : st->lock.style.font_scale);
		if (!isfinite(v)) v = lo;
		if (v < lo) v = lo;
		if (v > hi) v = hi;
		double frac = (v - lo) / (hi - lo);
		double tx = cx + label_w, tw = cw - label_w - val_w - 8.0 * sc;
		if (tw < 20.0 * sc) {
			tw = 20.0 * sc;
			tx = cx + cw - val_w - 8.0 * sc - tw;
			if (tx < cx) tx = cx;
		}
		double cy = y + sh_row / 2.0;
		st->lk_sl_x[k] = tx;
		st->lk_sl_y[k] = y;
		st->lk_sl_w[k] = tw;
		st->lk_sl_h[k] = sh_row;
		static const char *const slnames[3] = { "Opacity", "Corner radius", "Font scale" };
		pui_draw_text(cr, st->config.font, sc * 0.86, slnames[k], cx, y,
			label_w - 4.0 * sc, sh_row, st->theme.fg, 0, true);
		double thick = 5.0 * sc;
		pui_rgba(cr, st->theme.bg_alt);
		pui_rrect(cr, tx, cy - thick / 2.0, tw, thick, thick / 2.0);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.accent);
		pui_rrect(cr, tx, cy - thick / 2.0, tw * frac, thick, thick / 2.0);
		cairo_fill(cr);
		bool active = st->lock_slider_drag == k + 1;
		double hx = tx + tw * frac;
		pui_rgba(cr, active ? st->theme.fg : st->theme.bg);
		cairo_arc(cr, hx, cy, 7.0 * sc, 0, 2 * S_PI);
		cairo_fill(cr);
		pui_rgba(cr, st->theme.accent);
		cairo_set_line_width(cr, 1.5 * sc);
		cairo_arc(cr, hx, cy, 7.0 * sc, 0, 2 * S_PI);
		cairo_stroke(cr);
		char val[24];
		if (k == 0)
			snprintf(val, sizeof(val), "%ld%%", lround(v * 100.0));
		else if (k == 1)
			snprintf(val, sizeof(val), "%ld", lround(v));
		else
			snprintf(val, sizeof(val), "%.2fx", v);
		pui_draw_text(cr, st->config.font, sc * 0.86, val, cx + cw - val_w, y,
			val_w, sh_row, st->theme.accent, 2, true);
		y += sh_row;
	}
	/* Action buttons: Save (primary), Undo, Reset - always visible. */
	{
		double bw = 76.0 * sc;
		double save_x = cx + cw - bw;
		double undo_x = save_x - gap - bw;
		double reset_x = undo_x - gap - bw;
		lock_draw_button(cr, st, sc, LK_HIT_RESET, reset_x, act_y, bw, abh, "Reset",
			false, true);
		lock_draw_button(cr, st, sc, LK_HIT_UNDO, undo_x, act_y, bw, abh, "Undo", false,
			st->lock_undo_n > 0);
		lock_draw_button(cr, st, sc, LK_HIT_SAVE, save_x, act_y, bw, abh, "Save", true, true);
	}
}

static void color_open_picker(struct settings_state *st, const char *key) {
	st->color_open=true; snprintf(st->color_key,sizeof(st->color_key),"%s",key?key:"accent_color");
	pui_app_request_redraw(st->app);
}
static void color_close_picker(struct settings_state *st){ st->color_open=false; pui_app_request_redraw(st->app); }
static void color_apply_hex(struct settings_state *st, const char *hex) {
	char key[64]; snprintf(key,sizeof(key),"%s",st->color_key);
	color_close_picker(st);
	if (hex && hex[0]) apply_value(st,key,hex); else apply_value(st,key,"");
}
static void draw_color_picker(cairo_t *cr, struct settings_state *st, int width, int height, double sc) {
	if (!st->color_open) return;
	pui_rgba(cr, 0x000000aa); cairo_rectangle(cr,0,0,width,height); cairo_fill(cr);
	/* Fit the dialog inside the window with an outer margin, then lay out
	 * every child from the top with a fixed bottom padding so the buttons
	 * can never cross the rounded border. Tiny windows fall back to the
	 * full width/height instead of forcing a modal larger than the client. */
	double pad_out = 12.0 * sc;
	double pw = 380.0 * sc, ph = 300.0 * sc;
	if (pw > (double)width - 2.0 * pad_out) pw = (double)width - 2.0 * pad_out;
	if (ph > (double)height - 2.0 * pad_out) ph = (double)height - 2.0 * pad_out;
	if (pw < 160.0 * sc) pw = (double)width;
	if (ph < 160.0 * sc) ph = (double)height;
	if (pw < 1.0) pw = 1.0;
	if (ph < 1.0) ph = 1.0;
	double px = ((double)width - pw) / 2.0, py = ((double)height - ph) / 2.0;
	st->color_x = px; st->color_y = py; st->color_w = pw; st->color_h = ph;
	pui_rgba(cr, st->theme.bg); pui_rrect(cr,px,py,pw,ph,12.0*sc); cairo_fill(cr);
	pui_rgba(cr, st->theme.accent); cairo_set_line_width(cr,1.4*sc); pui_rrect(cr,px+0.7,py+0.7,pw-1.4,ph-1.4,12.0*sc); cairo_stroke(cr);
	double padx = 16.0 * sc;
	if (padx * 2.0 > pw * 0.25) padx = pw * 0.08;
	double hue_h = 14.0 * sc, gap = 10.0 * sc, btn_h = 26.0 * sc;
	double svy = py + 44.0 * sc;
	/* 44 top + 10 + hue 14 + 10 + buttons 26 + 12 bottom = 116. */
	double svh = ph - 116.0 * sc;
	if (svh < 1.0) svh = 1.0;
	double svw = pw - 2.0 * padx;
	if (svw < 1.0) svw = 1.0;
	pui_draw_text(cr, st->config.font, sc*1.08, "Choose accent colour", px+padx, py+10.0*sc, pw-2.0*padx, 24.0*sc, st->theme.fg, 0, true);
	uint32_t cur=0; char curhex[32]=""; pconfig_format_value(&st->config, st->color_key[0]?st->color_key:"accent_color", curhex, sizeof(curhex));
	uint32_t base = hex_parse(curhex,&cur)?cur:(st->theme.accent&0xffffffu);
	double hh,sv,v; rgb_to_hsv(base,&hh,&sv,&v);
	double svx=px+padx;
	st->color_sv_x=svx; st->color_sv_y=svy; st->color_sv_w=svw; st->color_sv_h=svh;
	int cols=24, rowsn=14;
	for (int ry=0; ry<rowsn; ry++) for (int rx=0; rx<cols; rx++) {
		double s2=(double)rx/(cols-1), v2=1.0-(double)ry/(rowsn-1);
		uint32_t c=hsv_to_rgb(hh,s2,v2);
		pui_rgba(cr,c); cairo_rectangle(cr, svx+svw*rx/cols, svy+svh*ry/rowsn, ceil(svw/cols)+1, ceil(svh/rowsn)+1); cairo_fill(cr);
	}
	pui_rgba(cr, st->theme.border); cairo_set_line_width(cr,1.0); pui_rrect(cr,svx+0.5,svy+0.5,svw-1,svh-1,6.0*sc); cairo_stroke(cr);
	double mx=svx+sv*svw, my=svy+(1.0-v)*svh;
	pui_rgba(cr,0xffffffffu); cairo_arc(cr,mx,my,5.0*sc,0,2*S_PI); cairo_fill(cr);
	pui_rgba(cr, st->theme.fg); cairo_set_line_width(cr,1.4*sc); cairo_arc(cr,mx,my,5.0*sc,0,2*S_PI); cairo_stroke(cr);
	double hx=svx, hy=svy+svh+gap, hw=svw, hhh=hue_h;
	st->color_hue_x=hx; st->color_hue_y=hy; st->color_hue_w=hw; st->color_hue_h=hhh;
	for (int i=0;i<36;i++){ uint32_t c=hsv_to_rgb(i*10.0,1,1); pui_rgba(cr,c); cairo_rectangle(cr,hx+hw*i/36.0,hy,ceil(hw/36.0)+1,hhh); cairo_fill(cr); }
	pui_rgba(cr, st->theme.border); pui_rrect(cr,hx+0.5,hy+0.5,hw-1,hhh-1,4.0*sc); cairo_stroke(cr);
	double hxp=hx+hh/360.0*hw; pui_rgba(cr,0xffffffffu); cairo_arc(cr,hxp,hy+hhh/2.0,5.0*sc,0,2*S_PI); cairo_fill(cr);
	pui_rgba(cr, st->theme.fg); cairo_set_line_width(cr,1.4*sc); cairo_arc(cr,hxp,hy+hhh/2.0,5.0*sc,0,2*S_PI); cairo_stroke(cr);
	/* Preview swatch, hex readout and the two buttons share one row that
	 * ends 12*sc above the modal border. Button widths shrink to fit the
	 * available row and their label size follows when space is tight. */
	double by = hy + hhh + gap;
	double btn_gap = 8.0 * sc, bw = 84.0 * sc;
	double avail = pw - 2.0 * padx;
	if (2.0 * bw + btn_gap > avail) bw = (avail - btn_gap) / 2.0;
	if (bw < 1.0) bw = 1.0;
	double okx = px + pw - padx - bw, nonx = okx - btn_gap - bw;
	st->color_ok_x=okx; st->color_ok_y=by; st->color_ok_w=bw; st->color_ok_h=btn_h;
	st->color_none_x=nonx; st->color_none_y=by; st->color_none_w=bw; st->color_none_h=btn_h;
	double sw = 28.0 * sc, sh = 20.0 * sc, sx = px + padx;
	pui_rgba(cr, st->theme.accent); pui_rrect(cr,sx,by + (btn_h - sh) / 2.0,sw,sh,5.0*sc); cairo_fill(cr);
	double tx = sx + sw + 8.0 * sc, tw = nonx - 8.0 * sc - tx;
	if (tw > 4.0 * sc)
		pui_draw_text(cr, st->config.font, sc*0.85, curhex[0]?curhex:"Palette colour", tx, by, tw, btn_h, st->theme.fg_dim, 0, true);
	double bfs = sc * 0.9;
	double need = pui_text_width(cr, st->config.font, bfs, "Use palette");
	double room = bw - 12.0 * sc;
	if (room < 1.0) room = 1.0;
	if (need > room) bfs *= room / need;
	if (bfs < 0.1) bfs = 0.1;
	pui_rgba(cr, st->hover_color_btn==2?st->theme.selection:st->theme.bg); pui_rrect(cr,nonx,by,bw,btn_h,7.0*sc); cairo_fill(cr);
	pui_rgba(cr, st->theme.border); cairo_set_line_width(cr,1.0); pui_rrect(cr,nonx+0.5,by+0.5,bw-1,btn_h-1,7.0*sc); cairo_stroke(cr);
	pui_draw_text(cr, st->config.font, bfs, "Use palette", nonx, by, bw, btn_h, st->theme.fg, 1, true);
	pui_rgba(cr, st->theme.accent); pui_rrect(cr,okx,by,bw,btn_h,7.0*sc); cairo_fill(cr);
	pui_draw_text(cr, st->config.font, bfs, "Apply", okx, by, bw, btn_h,
		ptheme_ink_on(st->theme.accent), 1, true);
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
	pui_rgba(cr, on ? ptheme_ink_on(st->theme.accent) : st->theme.fg_dim);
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
	if (in && strcmp(in, "always") == 0) { snprintf(out, cap, "%s", "Always visible"); return; }
	if (in && strcmp(in, "autohide") == 0) { snprintf(out, cap, "%s", "Auto-hide"); return; }
	if (in && strcmp(in, "dodge") == 0) { snprintf(out, cap, "%s", "Dodge windows"); return; }
	if (in && strcmp(in, "below") == 0) { snprintf(out, cap, "%s", "Windows go below"); return; }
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
		pui_draw_text(cr, st->config.font, sc, "Enter",
			vx, y, vw, row_h, st->theme.accent, 2, true);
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
	if (row->kind == K_COLOR) {
		char shown[64]; snprintf(shown,sizeof(shown),"%.63s", val[0]?val:"Palette colour");
		double bw=44.0*sc, bh=20.0*sc, by2=y+(row_h-bh)/2.0;
		uint32_t cc=0; if (hex_parse(val,&cc)) { pui_rgba(cr,cc); pui_rrect(cr,vx,by2,bw,bh,5.0*sc); cairo_fill(cr); }
		else { pui_rgba(cr,0xffffffffu); pui_rrect(cr,vx,by2,bw,bh,5.0*sc); cairo_fill(cr); pui_rgba(cr, st->theme.border); cairo_set_line_width(cr,1.0); cairo_move_to(cr,vx+3.0*sc,by2+bh-3.0*sc); cairo_line_to(cr,vx+bw-3.0*sc,by2+3.0*sc); cairo_stroke(cr); }
		pui_rgba(cr, st->theme.border); cairo_set_line_width(cr,1.0); pui_rrect(cr,vx+0.5,by2+0.5,bw-1,bh-1,5.0*sc); cairo_stroke(cr);
		pui_draw_text(cr, st->config.font, sc, shown, vx+bw+8.0*sc, y, vw-bw-8.0*sc, row_h, st->theme.accent, 0, true);
		return;
	}
	if (row->kind == K_INT || row->kind == K_FLOAT) {
		/* Slider with number box: track is draggable, box click edits. */
		double numw = 58.0*sc;
		double tw = vw - numw - 10.0*sc;
		if (tw < 24.0*sc) tw = 24.0*sc;
		double cy = y + row_h/2.0;
		double thick = 6.0*sc;
		pui_rgba(cr, st->theme.bg_alt); pui_rrect(cr, vx, cy-thick/2.0, tw, thick, thick/2.0); cairo_fill(cr);
		double span = (row->max>row->min)?(row->max-row->min):1.0;
		double curd = strtod(val,NULL);
		double frac = (curd-row->min)/span; if (frac<0) frac=0; if (frac>1) frac=1;
		bool active_slider = st->slider_drag && strcmp(st->slider_key,row->key)==0;
		pui_rgba(cr, st->theme.accent); pui_rrect(cr, vx, cy-thick/2.0, tw*frac, thick, thick/2.0); cairo_fill(cr);
		double hx = vx + tw*frac;
		pui_rgba(cr, active_slider?st->theme.fg:st->theme.bg); cairo_arc(cr,hx,cy,8.0*sc,0,2*S_PI); cairo_fill(cr);
		pui_rgba(cr, st->theme.accent); cairo_set_line_width(cr,1.5*sc); cairo_arc(cr,hx,cy,8.0*sc,0,2*S_PI); cairo_stroke(cr);
		double bx = vx+tw+10.0*sc;
		pui_rgba(cr, st->theme.bg); pui_rrect(cr,bx,y+(row_h-24.0*sc)/2.0,numw,24.0*sc,6.0*sc); cairo_fill(cr);
		pui_rgba(cr, st->theme.border); cairo_set_line_width(cr,1.0); pui_rrect(cr,bx+0.5,y+(row_h-24.0*sc)/2.0+0.5,numw-1,24.0*sc-1,6.0*sc); cairo_stroke(cr);
		pui_draw_text(cr, st->config.font, sc, val, bx, y+(row_h-24.0*sc)/2.0, numw, 24.0*sc, st->theme.fg, 1, true);
		{ struct settings_state *mst = (struct settings_state *)st; if (selected) { mst->slider_x = vx; mst->slider_y = y; mst->slider_w = tw; mst->slider_h = row_h; mst->slider_min = row->min; mst->slider_max = row->max; snprintf(mst->slider_key, sizeof(mst->slider_key), "%s", row->key); } }
		return;
	}
	if (row->kind == K_LIST) {
		bool kde = strcmp(row->key, "kde-import") == 0 || strcmp(row->key, "kde-import-shell") == 0;
		if (kde) {
			char shown[160];
			snprintf(shown, sizeof(shown), "<  %s  >", st->nkde > 0 ? "Import next scheme" : "No .colors found");
			pui_draw_text(cr, st->config.font, sc, shown, vx, y, vw, row_h,
				st->nkde > 0 ? st->theme.accent : st->theme.fg_dim, 2, true);
			return;
		}
		char shown[1100];
		const char *lbl = val;
		if (!val[0] || strcmp(val, "(not set)") == 0)
			lbl = strcmp(row->key, "cursor_theme") == 0 ? "(system default)" : "(automatic)";
		snprintf(shown, sizeof(shown), "<  %s  >", lbl);
		pui_draw_text(cr, st->config.font, sc, shown, vx, y, vw, row_h,
			st->theme.accent, 2, true);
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
	bool shell = appearance_shell_tab(st);
	int ncards = S_TCARDS;
	double y = (70.0 + (st->tab_h>0? (st->tab_h)/sc : 0.0)) * sc;
	pui_draw_text(cr, st->config.font, sc * 0.88, shell ? "Shell theme" : "Theme",
		cx + 2.0 * sc, y, cw, 18.0 * sc, st->theme.fg_dim, 0, true);
	double gap = 8.0 * sc;
	double card_w = 168.0 * sc; double card_h = 92.0 * sc;
	int cols = (int)((cw + gap) / (card_w + gap)); if (cols < 1) cols = 1; if (cols > ncards) cols = ncards;
	double card_y = 90.0 * sc;
	st->tcard_y = card_y;
	st->tcard_h = card_h;
	st->tcard_w = card_w;
	for (int i = ncards; i < S_TCARDS; i++) {
		st->tcard_x[i] = 0; st->tcard_y2[i] = -1;
	}
	/* Preview the cards with the active palette (Shell look uses shell_palette). */
	struct ptheme pl, pd;
	const char *pal = shell ? st->config.shell_palette : st->config.palette;
	if (!pal || !pal[0]) pal = "default";
	pellet_preview(st, pal, false, &pl);
	pellet_preview(st, pal, true, &pd);
	struct ptheme wpt;
	bool has_pw = shell && ptheme_load_wallpaper_config(&wpt, &st->config,
		st->config.shell_accent_color);
	const char *cur_theme = shell ? st->config.shell_theme : st->config.theme;
	for (int i = 0; i < ncards; i++) {
		int col = i % cols, row = i / cols;
		double x = cx + (double)col * (card_w + gap);
		double card_yi = card_y + (double)row * (card_h + gap);
		st->tcard_x[i] = x; st->tcard_y2[i] = card_yi;
		const char *cid = shell ? shell_card_ids[i] : theme_card_ids[i];
		bool sel = strcasecmp(cur_theme, cid) == 0;
		bool hov = st->hover_tcard == i && !sel;
		pui_rgba(cr, sel ? st->theme.selection : (hov ? st->theme.bg_alt : st->theme.bg));
		pui_rrect(cr, x + 1.0, card_yi + 1.0, card_w - 2.0, card_h - 2.0, 8.0 * sc);
		cairo_fill(cr);
		if (sel) {
			pui_rgba(cr, st->theme.accent);
			cairo_set_line_width(cr, 2.0 * sc);
		} else {
			pui_rgba(cr, hov ? st->theme.fg_dim : st->theme.border);
			cairo_set_line_width(cr, 1.2 * sc);
		}
		pui_rrect(cr, x + 1.0, card_yi + 1.0, card_w - 2.0, card_h - 2.0, 8.0 * sc);
		cairo_stroke(cr);

		double px = x + 8.0 * sc, py = card_yi + 8.0 * sc;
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
		} else if (shell && i == 2 && has_pw) {
			draw_mini_window(cr, st, sc, px, py, pw, ph, &wpt);
		} else {
			draw_mini_window(cr, st, sc, px, py, pw, ph, i == 0 ? &pl : &pd);
		}
		cairo_restore(cr);
		pui_rgba(cr, st->theme.border);
		cairo_set_line_width(cr, 1.0);
		pui_rrect(cr, px + 0.5, py + 0.5, pw - 1.0, ph - 1.0, 4.0 * sc);
		cairo_stroke(cr);
		pui_draw_text(cr, st->config.font, sc * 0.9,
			shell ? shell_card_labels[i] : theme_card_labels[i], x + 4.0 * sc,
			card_yi + card_h - 22.0 * sc, card_w - 8.0 * sc, 20.0 * sc,
			sel ? st->theme.fg : st->theme.fg_dim, 1, true);
	}
	{ int rows = (ncards + cols - 1) / cols; return card_y + (double)rows * card_h + (double)(rows - 1) * gap; }
}

/* Palette row: up to five tiles per row, each with three overlapping colour
 * dots (background alt, foreground dim, accent) and its label. Returns the
 * bottom edge of the tiles. */
static double draw_pellets(cairo_t *cr, struct settings_state *st, double cx, double cw,
		double sc, double label_y, bool shell) {
	pui_draw_text(cr, st->config.font, sc * 0.88, shell ? "Shell palette" : "Palette",
		cx + 2.0 * sc, label_y, cw, 18.0 * sc, st->theme.fg_dim, 0, true);
	double gap = 6.0 * sc;
	double tile_w = 152.0 * sc;
	int cols = (int)((cw + gap) / (tile_w + gap)); if (cols < 1) cols = 1; if (cols > 5) cols = 5;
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
		const char *cur_pal = shell ? st->config.shell_palette : st->config.palette;
		bool sel = strcasecmp(cur_pal, st->pellets[i]) == 0;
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
		bool pv_dark = shell ? ptheme_config_shell_dark(&st->config)
			: ptheme_config_dark(&st->config);
		pellet_preview(st, st->pellets[i], pv_dark, &pv);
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
	} else if (st->page == PG_LOCK) {
		int shown = 0;
		for (int i = 0; i < LOCKLAYOUT_CARD_COUNT; i++)
			if (st->lock.cards[i].visible)
				shown++;
		snprintf(counter, sizeof(counter), "%d / %d cards", shown,
			LOCKLAYOUT_CARD_COUNT);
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
				wchip, chip_h, hov ? ptheme_ink_on(st->theme.accent) : st->theme.accent, 1, true);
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
		else if (st->page == PG_LAYOUT)
			hint = "Up/Down select   Left/Right change   Enter edit   click a layout card   m: mode";
		else if (st->page == PG_APPEARANCE)
			hint = "Up/Down select   Left/Right change   click a theme card or palette   m: mode";
		else if (st->page == PG_LOCK)
			hint = "Drag cards to move   drag corner to resize   arrows nudge   Enter hide/show";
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

	pui_rgba(cr, st->theme.accent);
	pui_rrect(cr, bx1, by, bw_pri, bh, 7.0 * sc);
	cairo_fill(cr);
	pui_draw_text(cr, st->config.font, sc * 0.9, dirty ? "Apply" : "Keep changes",
		bx1, by, bw_pri, bh, ptheme_ink_on(st->theme.accent), 1, true);

	bool hov_rev = st->hover_disp_btn == 2;
	pui_rgba(cr, hov_rev ? st->theme.accent : st->theme.bg);
	pui_rrect(cr, bx2, by, bw_rev, bh, 7.0 * sc);
	cairo_fill(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0 * sc);
	pui_rrect(cr, bx2 + 0.5 * sc, by + 0.5 * sc, bw_rev - 1.0 * sc, bh - 1.0 * sc, 7.0 * sc);
	cairo_stroke(cr);
	pui_draw_text(cr, st->config.font, sc * 0.9, "Revert", bx2, by, bw_rev, bh,
		hov_rev ? ptheme_ink_on(st->theme.accent) : st->theme.fg, 1, true);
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
			active ? ptheme_ink_on(st->theme.accent) : (hov ? st->theme.fg : st->theme.fg_dim), 1, true);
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
	st->win_w = width;
	st->win_h = height;
	double sc = ui_scale(st);
	double w = width, h = height;

	/* Settings is a Polaris Shell surface: its own shell theme/glass look,
	 * independent of the window (system) theme and window glass settings. */
	struct pshell_style shell_style;
	pshell_style_resolve_config(&shell_style, &st->config, 0.78);
	if (shell_style.glass)
		pui_glass_sync(&st->glass, "polaris-settings", false);
	double frame_radius = 12.0 * sc;
	cairo_save(cr);
	pui_rrect(cr, 0.0, 0.0, w, h, frame_radius);
	cairo_clip(cr);
	pshell_style_fill_water(&shell_style, &st->glass.g, cr, st->glass.x, st->glass.y, 1.0,
		st->theme.bg, st->glass.have_rect, &st->config, &st->theme,
		pshell_flow_time(&st->config));
	cairo_restore(cr);
	pui_rgba(cr, st->theme.border);
	cairo_set_line_width(cr, 1.0);
	pui_rrect(cr, 0.5, 0.5, w - 1.0, h - 1.0, frame_radius);
	cairo_stroke(cr);

	/* ---------------- Sidebar */
	double pad = 12.0 * sc;
	double side_w = 200.0 * sc;
	if (side_w > w * 0.42) side_w = w * 0.42;
	st->side_w = side_w;
	uint32_t side_col = st->theme.bg_alt;
	if (shell_style.glass) {
		unsigned side_a = side_col & 0xffu;
		side_a = (unsigned)((double)side_a * 0.55);
		side_col = (side_col & 0xffffff00u) | side_a;
	}
	pui_rgba(cr, side_col);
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
	double side_avail = h - sy - 6.0 * sc;
	if ((double)PG_COUNT * item_h > side_avail)
		item_h = side_avail > 0 ? side_avail / (double)PG_COUNT : 1.0;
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
		/* Body clip: content never draws under the footer. */
		double body_top = 67.0 * sc;
		double body_bottom = h - footer_h - 2.0 * sc;
		if (body_bottom < body_top) body_bottom = body_top;
		cairo_save(cr);
		cairo_rectangle(cr, side_w + 2.0 * sc, body_top, w - side_w - 2.0 * sc,
			body_bottom - body_top);
		cairo_clip(cr);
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
		cairo_restore(cr);
		draw_footer(cr, st, width, height, sc);
		if (st->app_picker_open) draw_app_picker(cr, st, width, height, sc);
		draw_color_picker(cr, st, width, height, sc);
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

	/* Body clip: tabs, preview cards, banners and rows never draw under the
	 * footer, even at window sizes below the 0.55 scale floor. */
	double body_top = 67.0 * sc;
	double body_bottom = h - footer_h - 2.0 * sc;
	if (body_bottom < body_top) body_bottom = body_top;
	cairo_save(cr);
	cairo_rectangle(cr, side_w + 2.0 * sc, body_top, w - side_w - 2.0 * sc,
		body_bottom - body_top);
	cairo_clip(cr);

	/* Tabs (if page has them) and Reset page button, under the header rule. */
	{
		const struct spage *pg0 = &pages[st->page];
		double ty = 70.0 * sc;
		st->tab_y = 0; st->tab_h = 0;
		if (pg0->ntabs > 0) {
			double tx3 = cx;
			st->tab_y = ty; st->tab_h = 26.0 * sc;
			for (int ti = 0; ti < pg0->ntabs && ti < 4; ti++) {
				double tw3 = pui_text_width(cr, st->config.font, sc*0.9, pg0->tabs[ti]) + 24.0*sc;
				st->tab_x[ti] = tx3;
				bool on = st->tab[st->page]==ti;
				bool hov = st->hover_tab==ti && !on;
				if (on) { pui_rgba(cr, st->theme.accent); pui_rrect(cr, tx3, ty, tw3, 26.0*sc, 13.0*sc); cairo_fill(cr); }
				else if (hov) { pui_rgba(cr, st->theme.bg_alt); pui_rrect(cr, tx3, ty, tw3, 26.0*sc, 13.0*sc); cairo_fill(cr); }
				pui_draw_text(cr, st->config.font, sc*0.9, pg0->tabs[ti], tx3, ty, tw3, 26.0*sc, on?ptheme_ink_on(st->theme.accent):(hov?st->theme.fg:st->theme.fg_dim), 1, true);
				st->tab_x[ti] = tx3; st->tab_w[ti] = tw3;
				tx3 += tw3 + 8.0*sc;
			}
			/* store widths in tab_x as start only; hit test recomputes */
		}
		/* Reset page (right aligned in header row below mode toggle is busy; put at right of tab row or header) */
		{
			double rw = 104.0*sc, rh = 26.0*sc;
			double rx = cx + cw - rw;
			double ry = pg0->ntabs>0 ? ty : 70.0*sc;
			/* If no tabs, Reset sits on its own row above rows; caller offsets ry0? handled by reserving space: see ry0 calc uses tab_h */
			st->reset_x=rx; st->reset_y=ry; st->reset_w=rw; st->reset_h=rh;
			bool hov = st->hover_reset;
			pui_rgba(cr, hov?st->theme.selection:st->theme.bg); pui_rrect(cr,rx,ry,rw,rh,13.0*sc); cairo_fill(cr);
			pui_rgba(cr, hov?st->theme.fg_dim:st->theme.border); cairo_set_line_width(cr,1.0*sc); pui_rrect(cr,rx+0.5,ry+0.5,rw-1,rh-1,13.0*sc); cairo_stroke(cr);
			pui_draw_text(cr, st->config.font, sc*0.88, "Reset page", rx, ry, rw, rh, hov?st->theme.accent:st->theme.fg_dim, 1, true);
			if (pg0->ntabs<=0) st->tab_h = rh + 8.0*sc; /* reserve row */
			else st->tab_h = 26.0*sc + 8.0*sc;
		}
	}

	if (st->page == PG_LOCK) {
		draw_lock_editor(cr, st, cx, cw, 74.0 * sc + st->tab_h, body_bottom, sc);
		cairo_restore(cr);
		draw_footer(cr, st, width, height, sc);
		if (st->app_picker_open) draw_app_picker(cr, st, width, height, sc);
		draw_color_picker(cr, st, width, height, sc);
		return;
	}

	double ry0;
	if (st->page == PG_LAYOUT) {
		/* Layout cards in one horizontal row: 4 presets + Custom. */
		double gap = 7.0 * sc;
		double card_w = 188.0 * sc;
		double card_h = 104.0 * sc;
		int lcols = (int)((cw + gap) / (card_w + gap)); if (lcols < 1) lcols = 1; if (lcols > S_NCARDS) lcols = S_NCARDS;
		double card_y = 74.0 * sc + st->tab_h;
		st->card_y = card_y;
		st->card_h = card_h;
		st->card_w = card_w;
		int active = active_layout(st);
		for (int i = 0; i < S_NCARDS; i++) {
			int col = i % lcols, row = i / lcols;
			double x = cx + (double)col * (card_w + gap);
			double cyi = card_y + (double)row * (card_h + gap);
			st->card_x[i] = x; st->card_y2[i] = cyi;
			draw_layout_card(cr, st, i, x, cyi, card_w, card_h, i == active,
				i == st->hover_card);
		}
		{ int lrows = (S_NCARDS + lcols - 1) / lcols; ry0 = card_y + (double)lrows * card_h + (double)(lrows - 1) * gap + 10.0 * sc; }
	} else if (st->page == PG_APPEARANCE &&
			(st->tab[PG_APPEARANCE] == 0 || st->tab[PG_APPEARANCE] == 3)) {
		bool shell_tab = st->tab[PG_APPEARANCE] == 3;
		double cards_bottom = draw_theme_cards(cr, st, cx, cw, sc);
		double pellets_bottom = draw_pellets(cr, st, cx, cw, sc,
			cards_bottom + 10.0 * sc, shell_tab);
		ry0 = pellets_bottom + 10.0 * sc;
	} else if (st->page == PG_DISPLAY) {
		ry0 = 74.0 * sc + st->tab_h;
		pui_draw_text(cr, st->config.font, sc * 0.86, st->night_status[0] ? st->night_status : "Night light status unavailable", cx, ry0, cw, 20.0 * sc, st->theme.accent, 0, true);
		ry0 += 24.0 * sc;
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
		ry0 = 74.0 * sc + st->tab_h;
	}

	double row_h = 44.0 * sc;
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
			pui_draw_text(cr, st->config.font, sc, row->label, cx + 12.0 * sc, y + 3.0*sc,
				cw * 0.48, 18.0*sc, st->theme.fg, 0, true);
			if (row->desc && row->desc[0])
				pui_draw_text(cr, st->config.font, sc * 0.78, row->desc, cx + 12.0 * sc, y + 21.0*sc,
					cw * 0.48, 15.0*sc, st->theme.fg_dim, 0, true);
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

	cairo_restore(cr);
	draw_footer(cr, st, width, height, sc);
	if (st->app_picker_open) draw_app_picker(cr, st, width, height, sc);
	draw_color_picker(cr, st, width, height, sc);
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

	/* Colour picker overlay. */
	if (st->color_open) {
		if (sym == XKB_KEY_Escape) { color_close_picker(st); return; }
		/* The colour is applied live while dragging/stepping; Enter just keeps it. */
		if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter) { color_close_picker(st); return; }
		uint32_t curc = 0; char curhex[32] = ""; pconfig_format_value(&st->config, st->color_key[0] ? st->color_key : "accent_color", curhex, sizeof(curhex));
		uint32_t base = hex_parse(curhex, &curc) ? curc : (st->theme.accent & 0xffffffu); double hh2, sv2, vv2; rgb_to_hsv(base, &hh2, &sv2, &vv2);
		double dh = 0, dv = 0; bool moved = true;
		switch (sym) { case XKB_KEY_Left: case XKB_KEY_KP_Left: dh = -5; break; case XKB_KEY_Right: case XKB_KEY_KP_Right: dh = 5; break; case XKB_KEY_Up: case XKB_KEY_KP_Up: dv = 0.05; break; case XKB_KEY_Down: case XKB_KEY_KP_Down: dv = -0.05; break; default: moved = false; break; }
		if (moved) { double nh = fmod(hh2 + dh + 360.0, 360.0); double nv = vv2 + dv; if (nv < 0) nv = 0; if (nv > 1) nv = 1; double ns = sv2; if (ns < 0.02) ns = 0.02; uint32_t nc = hsv_to_rgb(nh, ns, nv); char nb[16]; snprintf(nb, sizeof(nb), "#%06x", nc); apply_value(st, st->color_key, nb); }
		return;
	}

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
			char old[64];
			snprintf(old, sizeof(old), "%s", st->binds[ai]);
			/* xkb modifier indices: Shift 0, Control 2, Mod1 (Alt) 3, Mod4 (Super) 6. */
			char combo[96] = "";
			if (mods & (1u << 6))
				strncat(combo, "Super+", sizeof(combo) - strlen(combo) - 1);
			if (mods & (1u << 2))
				strncat(combo, "Ctrl+", sizeof(combo) - strlen(combo) - 1);
			if (mods & (1u << 3))
				strncat(combo, "Alt+", sizeof(combo) - strlen(combo) - 1);
			if (mods & (1u << 0))
				strncat(combo, "Shift+", sizeof(combo) - strlen(combo) - 1);
			char new_spec[64];
			snprintf(new_spec, sizeof(new_spec), "%s%.57s", combo, name);
			/* Swap away an identical chord on another action so bindings stay
			 * conflict-free. */
			for (int j = 0; j < S_MAX_BINDS && bind_actions[j]; j++) {
				if (j == ai || strcasecmp(st->binds[j], new_spec) != 0)
					continue;
				snprintf(st->binds[j], sizeof(st->binds[j]), "%s", old);
				break;
			}
			snprintf(st->binds[ai], sizeof(st->binds[ai]), "%s", new_spec);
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
			if (strncmp(key, "lock_color_", 11) == 0) {
				lock_finish_color_edit(st, key);
				pui_app_request_redraw(app);
				return;
			}
			if (strncmp(key, "lock_custom_", 12) == 0) {
				lock_finish_custom_edit(st, key);
				pui_app_request_redraw(app);
				return;
			}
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

	/* Lock Screen: arrow keys nudge the selected card by one grid step; Enter
	 * or Space toggles its visibility. */
	if (st->page == PG_LOCK && !st->search[0]) {
		int dx = 0, dy = 0;
		switch (sym) {
		case XKB_KEY_Left: case XKB_KEY_KP_Left: dx = -1; break;
		case XKB_KEY_Right: case XKB_KEY_KP_Right: dx = 1; break;
		case XKB_KEY_Up: case XKB_KEY_KP_Up: dy = -1; break;
		case XKB_KEY_Down: case XKB_KEY_KP_Down: dy = 1; break;
		default: break;
		}
		if (dx != 0 || dy != 0) {
			if (lock_nudge(st, dx, dy)) {
				pui_app_request_redraw(app);
				return;
			}
		} else if (sym == XKB_KEY_Return || sym == XKB_KEY_KP_Enter ||
		           sym == XKB_KEY_space) {
			if (lock_toggle_selected(st)) {
				pui_app_request_redraw(app);
				return;
			}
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
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_Home:
		if (st->n_vis_rows > 0)
			st->selected = st->vis_map[0];
		pui_app_request_redraw(app);
		return;
	case XKB_KEY_End:
		if (st->n_vis_rows > 0)
			st->selected = st->vis_map[st->n_vis_rows - 1];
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

static void slider_set_from_frac(struct settings_state *st, const struct srow *row, double frac) {
	if (!st || !row) return;
	if (frac < 0) frac = 0;
	if (frac > 1) frac = 1;
	double v = row->min + frac * (row->max - row->min);
	if (row->step > 0) v = row->min + round((v - row->min) / row->step) * row->step;
	if (v < row->min) v = row->min;
	if (v > row->max) v = row->max;
	char out[64];
	if (row->kind == K_INT) snprintf(out, sizeof(out), "%ld", lround(v)); else snprintf(out, sizeof(out), "%.4f", v);
	char *dot = strchr(out, '.');
	if (dot) { char *e = out + strlen(out) - 1; while (e > dot && *e == '0') *e-- = 0; if (e == dot) *e = 0; }
	apply_value(st, row->key, out);
}
static bool tab_hit(const struct settings_state *st, double x, double y, int *ti) {
	const struct spage *pg = &pages[st->page];
	if (pg->ntabs <= 0 || st->tab_h <= 0) return false;
	if (y < st->tab_y || y > st->tab_y + st->tab_h) return false;
	for (int i = 0; i < pg->ntabs && i < 4; i++) if (x >= st->tab_x[i] && x <= st->tab_x[i] + st->tab_w[i]) { *ti = i; return true; }
	return false;
}

static void pointer_button_cb(struct pui_app *app, double x, double y, uint32_t button,
		bool pressed, void *user) {
	struct settings_state *st = user;
	if (!pressed) {
		bool was = st->slider_drag || st->lock_drag || st->lock_slider_drag;
		st->slider_drag = false;
		st->lock_drag = 0;
		st->lock_drag_pushed = false;
		st->lock_slider_drag = 0;
		st->lock_slider_pushed = false;
		if (was) pui_app_request_redraw(app);
		return;
	}
	if (button != 0x110) /* BTN_LEFT */
		return;
	if (st->color_open) {
		if (x < st->color_x || x > st->color_x + st->color_w || y < st->color_y || y > st->color_y + st->color_h) { color_close_picker(st); return; }
		if (x >= st->color_ok_x && x <= st->color_ok_x + st->color_ok_w && y >= st->color_ok_y && y <= st->color_ok_y + st->color_ok_h) { color_close_picker(st); return; }
		if (x >= st->color_none_x && x <= st->color_none_x + st->color_none_w && y >= st->color_none_y && y <= st->color_none_y + st->color_none_h) { color_apply_hex(st, NULL); return; }
		uint32_t curc = 0; char curhex[32] = ""; pconfig_format_value(&st->config, st->color_key[0] ? st->color_key : "accent_color", curhex, sizeof(curhex));
		uint32_t base = hex_parse(curhex, &curc) ? curc : (st->theme.accent & 0xffffffu); double hh2, sv2, vv2; rgb_to_hsv(base, &hh2, &sv2, &vv2);
		if (x >= st->color_sv_x && x <= st->color_sv_x + st->color_sv_w && y >= st->color_sv_y && y <= st->color_sv_y + st->color_sv_h && st->color_sv_w > 0 && st->color_sv_h > 0) {
			uint32_t nc = hsv_to_rgb(hh2, (x - st->color_sv_x) / st->color_sv_w, 1.0 - (y - st->color_sv_y) / st->color_sv_h); char nb[16]; snprintf(nb, sizeof(nb), "#%06x", nc); apply_value(st, st->color_key, nb); return;
		}
		if (x >= st->color_hue_x && x <= st->color_hue_x + st->color_hue_w && y >= st->color_hue_y && y <= st->color_hue_y + st->color_hue_h && st->color_hue_w > 0) {
			uint32_t nc = hsv_to_rgb((x - st->color_hue_x) / st->color_hue_w * 360.0, sv2, vv2); char nb[16]; snprintf(nb, sizeof(nb), "#%06x", nc); apply_value(st, st->color_key, nb); return;
		}
		return;
	}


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
		pui_app_request_redraw(app);
		return;
	}
	/* Normal / Advanced mode toggle in the content header. */
	int mode = mode_hit(st, x, y);
	if (mode) {
		st->search_focus = false;
		st->editing_key[0] = 0;
		st->capturing_action[0] = 0;
		set_mode(st, mode == 2);
		return;
	}
	/* Tabs and Reset page (page view only). */
	if (!st->search[0] && x >= st->side_w) {
		int ti = -1;
		if (tab_hit(st, x, y, &ti)) { st->tab[st->page] = ti; st->selected = 0; st->scroll_top = 0; sync_visible_selection(st); pui_app_request_redraw(app); return; }
		if (st->reset_w > 0 && x >= st->reset_x && x <= st->reset_x + st->reset_w && y >= st->reset_y && y <= st->reset_y + st->reset_h) { reset_current_page(st); return; }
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
	/* Lock Screen layout editor: preview cards, style sliders and buttons. */
	if (st->page == PG_LOCK && !st->search[0]) {
		st->lock_hover_card = -1;
		st->lock_hover_btn = 0;
		lock_pointer_press(st, x, y);
		pui_app_request_redraw(app);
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
			display_apply(st);
			return;
		}
		if (x >= st->disp_btn_revert_x &&
		    x <= st->disp_btn_revert_x + st->disp_btn_revert_w &&
		    y >= st->disp_btn_revert_y &&
		    y <= st->disp_btn_revert_y + st->disp_btn_revert_h) {
			st->search_focus = false;
			display_revert(st);
			return;
		}
		if (st->disp_banner_h > 0 && y >= st->disp_banner_y &&
		    y < st->disp_banner_y + st->disp_banner_h)
			return;
	}
	/* Appearance theme cards and palette pellets sit above the settings rows. */
	if (st->page == PG_APPEARANCE &&
			(st->tab[PG_APPEARANCE]==0 || st->tab[PG_APPEARANCE]==3) && !st->search[0]) {
		bool shell_tab = st->tab[PG_APPEARANCE]==3;
		int ncards = S_TCARDS;
		{
			for (int i = 0; i < ncards; i++) {
				if (y >= st->tcard_y2[i] && y < st->tcard_y2[i] + st->tcard_h && x >= st->tcard_x[i] && x <= st->tcard_x[i] + st->tcard_w) {
					st->search_focus = false;
					st->selected = 0;
					apply_value(st, shell_tab ? "shell_theme" : "theme", shell_tab ? shell_card_ids[i] : theme_card_ids[i]);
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
				st->selected = 1;
				apply_value(st, shell_tab ? "shell_palette" : "palette",
					st->pellets[i]);
				return;
			}
		}
	}
	/* Desktop layout cards sit above the settings rows. */
	if (st->page == PG_LAYOUT && !st->search[0]) {
		for (int i = 0; i < S_NCARDS; i++) {
			if (y >= st->card_y2[i] && y < st->card_y2[i] + st->card_h && x >= st->card_x[i] && x <= st->card_x[i] + st->card_w) {
				if (st->search_focus) {
					st->search_focus = false;
					pui_app_request_redraw(app);
				}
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
	    row->kind == K_APP || row->kind == K_COLOR) {
		if (in_value)
			adjust_row(st, idx, 0, true);
	} else if (row->kind == K_INT || row->kind == K_FLOAT) {
		if (in_value) {
			double numw2 = 58.0 * sc; double tw2 = vw - numw2 - 10.0 * sc; if (tw2 < 24.0 * sc) tw2 = 24.0 * sc;
			double bx2 = vx + tw2 + 10.0 * sc;
			if (x >= bx2 && x <= bx2 + numw2) { start_numeric_edit(st, row); }
			else if (x >= vx && x <= vx + tw2 && tw2 > 0) { st->slider_drag = true; snprintf(st->slider_key, sizeof(st->slider_key), "%s", row->key); st->slider_x = vx; st->slider_y = y; st->slider_w = tw2; st->slider_h = st->row_h; st->slider_min = row->min; st->slider_max = row->max; slider_set_from_frac(st, row, (x - vx) / tw2); }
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
	if (st->page == PG_LOCK && !st->search[0]) {
		if (st->lock_drag) {
			lock_pointer_drag(st, x, y);
			pui_app_request_redraw(app);
			return;
		}
		if (st->lock_slider_drag) {
			lock_slider_set(st, st->lock_slider_drag - 1, x);
			pui_app_request_redraw(app);
			return;
		}
	}
	if (st->slider_drag && st->slider_key[0] && st->slider_w > 0) {
		const struct srow *srow2 = current_row_by_key(st, st->slider_key);
		if (srow2) slider_set_from_frac(st, srow2, (x - st->slider_x) / st->slider_w);
		return;
	}
	if (st->color_open) {
		int hb = 0;
		if (x >= st->color_ok_x && x <= st->color_ok_x + st->color_ok_w && y >= st->color_ok_y && y <= st->color_ok_y + st->color_ok_h) hb = 1;
		else if (x >= st->color_none_x && x <= st->color_none_x + st->color_none_w && y >= st->color_none_y && y <= st->color_none_y + st->color_none_h) hb = 2;
		if (hb != st->hover_color_btn) { st->hover_color_btn = hb; pui_app_request_redraw(app); }
		return;
	}

	int hov = -1, hov_page = -1, hov_card = -1, hov_res = -1;
	int hov_preset = -1;
	int hov_tcard = -1, hov_pellet = -1, hov_disp = 0;
	int hov_lk_card = -1, hov_lk_btn = 0;
	int hov_mode = mode_hit(st, x, y);
	int hov_tab = -1; bool hov_reset = false;
	if (!st->search[0] && x >= st->side_w) { int ti2 = -1; if (tab_hit(st, x, y, &ti2)) hov_tab = ti2; if (st->reset_w > 0 && x >= st->reset_x && x <= st->reset_x + st->reset_w && y >= st->reset_y && y <= st->reset_y + st->reset_h) hov_reset = true; }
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
	} else if (st->page == PG_APPEARANCE &&
			(st->tab[PG_APPEARANCE]==0 || st->tab[PG_APPEARANCE]==3) && !st->search[0]) {
		int ncards = S_TCARDS;
		for (int i = 0; i < ncards; i++)
			if (y >= st->tcard_y2[i] && y < st->tcard_y2[i] + st->tcard_h &&
			    x >= st->tcard_x[i] && x <= st->tcard_x[i] + st->tcard_w)
				hov_tcard = i;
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
	if (st->page == PG_LAYOUT && !st->search[0] &&
	    y >= st->card_y && y < st->card_y + st->card_h) {
		for (int i = 0; i < S_NCARDS; i++)
			if (x >= st->card_x[i] && x <= st->card_x[i] + st->card_w)
				hov_card = i;
	}
	if (st->page == PG_LOCK && !st->search[0] && x >= st->side_w) {
		hov_lk_card = lock_card_at(st, x, y);
		hov_lk_btn = lock_hit_button(st, x, y);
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
	    hov_disp != st->hover_disp_btn || hov_mode != st->hover_mode || hov_tab != st->hover_tab || hov_reset != st->hover_reset ||
	    hov_lk_card != st->lock_hover_card || hov_lk_btn != st->lock_hover_btn) {
		st->hover = hov;
		st->hover_page = hov_page;
		st->hover_card = hov_card;
		st->hover_result = hov_res;
		st->hover_search = hov_search;
		st->hover_tcard = hov_tcard;
		st->hover_pellet = hov_pellet;
		st->hover_disp_btn = hov_disp;
		st->lock_hover_card = hov_lk_card;
		st->lock_hover_btn = hov_lk_btn;
		st->hover_mode = hov_mode;
		st->hover_preset = hov_preset;
		st->hover_tab = hov_tab;
		st->hover_reset = hov_reset;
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
	if (st->color_open || st->search[0] || st->editing_key[0] || st->capturing_action[0])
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
	}
	pui_app_request_redraw(app);
}

static volatile sig_atomic_t g_quit_signal = 0;

static void quit_signal_cb(int sig) {
	(void)sig;
	g_quit_signal = 1;
}

static void configure_cb(struct pui_app *app, int width, int height, void *user) {
	struct settings_state *st = user;
	st->win_w = width;
	st->win_h = height;
	/* Remember the normal size only; maximizing or fullscreening must not
	 * overwrite the size to restore later. Saves are debounced by the loop. */
	if (!pui_app_maximized(app) && !pui_app_fullscreen(app) &&
			(width != st->save_w || height != st->save_h)) {
		st->save_w = width;
		st->save_h = height;
		st->win_save_w = width;
		st->win_save_h = height;
		st->win_save_at = mono_ms() + 350;
		st->win_save_pending = true;
	}
	pui_app_request_redraw(app);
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
	.configure = configure_cb,
	.closed = closed_cb,
};

/* ------------------------------------------------------------ main */

static void usage(void) {
	printf("Usage: polaris-settings [options]\n"
		"  --section NAME   open Layout|Appearance|Wallpaper & Desktop|Taskbar|Windows|Display|"
		"Mouse & Keyboard|Shortcuts|Notifications|Quick Settings & OSD|Apps|Power & Session|Lock Screen|System\n"
		"                   (aliases: Bar=Taskbar, Input=Mouse & Keyboard, Keybinds=Shortcuts, Session=Lock Screen)\n"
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
	if (page == PG_DISPLAY && strcasecmp(name, "nightlight") == 0)
		return true;
	if (page == PG_NOTIFICATIONS && strcasecmp(name, "services") == 0)
		return true;
	if (page == PG_QUICK && strcasecmp(name, "osd") == 0)
		return true;
	if (page == PG_LAYOUT && strcasecmp(name, "start menu") == 0)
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
	ptheme_load_shell_config(&st->theme, &st->config);
	pellets_discover(st);
	list_discover(st);
	binds_init(st);
	lock_init(st);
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
		} else if (strncmp(argv[i], "--section=", 10) == 0) {
			const char *name = argv[i] + 10;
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
	int saved_w = 0, saved_h = 0;
	load_window_size(&saved_w, &saved_h);
	double sc = ui_scale(st);
	int pref_w = saved_w > 0 ? saved_w : (int)lround(SETTINGS_WIN_W * sc);
	int pref_h = saved_h > 0 ? saved_h : (int)lround(SETTINGS_WIN_H * sc);
	st->save_w = pref_w;
	st->save_h = pref_h;
	st->icons = pui_icon_cache_create();
	st->app = pui_app_create("polaris-settings", "Polaris Settings", pref_w, pref_h,
		&settings_callbacks, st);
	if (!st->app) {
		LOG_ERR("polaris-settings: cannot create Wayland window");
		pui_icon_cache_destroy(st->icons);
		free(st);
		return 1;
	}
	pui_app_set_min_size(st->app, SETTINGS_MIN_W, SETTINGS_MIN_H);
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
		/* While the shell backdrop is still missing, poll until the compositor
		 * reports our rect and the blurred wallpaper cache is loaded. */
		if (pshell_config_blur(&st->config) &&
				(!st->glass.have_rect || !st->glass.g.ok)) {
			bool changed = pui_glass_sync(&st->glass, "polaris-settings",
				!st->glass.have_rect);
			if (changed && st->glass.have_rect)
				pui_app_request_redraw(st->app);
			int wait_ms = st->glass.have_rect ? 200 : 16;
			if (timeout < 0 || timeout > wait_ms)
				timeout = wait_ms;
		}
		if (st->win_save_pending) {
			int64_t left = st->win_save_at - mono_ms();
			if (left <= 0) {
				save_window_size(st->win_save_w, st->win_save_h);
				st->win_save_pending = false;
			} else {
				int wait_ms = left > 1000 ? 1000 : (int)left;
				if (timeout < 0 || timeout > wait_ms)
					timeout = wait_ms;
			}
		}
		if (pshell_flow_tick(&st->config, pui_app_suspended(st->app))) {
			pui_app_request_redraw(st->app);
			if (timeout < 0 || timeout > PSHELL_FLOW_FRAME_MS)
				timeout = PSHELL_FLOW_FRAME_MS;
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
	if (st->win_save_pending)
		save_window_size(st->win_save_w, st->win_save_h);
	app_picker_close(st);
	pui_glass_free(&st->glass);
	pui_icon_cache_destroy(st->icons);
	pui_app_destroy(st->app);
	free(st);
	return 0;
}
