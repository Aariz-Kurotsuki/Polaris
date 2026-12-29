#ifndef POLARIS_EXTRAS_H
#define POLARIS_EXTRAS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct polaris_server;
struct polaris_toplevel;

/* Optional desktop extras (Alt+Tab previews, overview, snap picker, hot corners,
 * touchpad gestures, session restore). UI buffers exist only while open. */
void extras_init(struct polaris_server *s);
void extras_reload(struct polaris_server *s);
void extras_fini(struct polaris_server *s);
bool extras_overlay_active(const struct polaris_server *s);
bool extras_open_alt_tab(struct polaris_server *s, bool reverse);
bool extras_open_overview(struct polaris_server *s);
bool extras_open_snap_picker(struct polaris_server *s);
void extras_close(struct polaris_server *s);
bool extras_handle_key(struct polaris_server *s, uint32_t sym, bool pressed);
bool extras_pointer_motion(struct polaris_server *s, double lx, double ly);
bool extras_pointer_button(struct polaris_server *s, double lx, double ly,
	uint32_t button, bool pressed);
void extras_hot_corner_motion(struct polaris_server *s, double lx, double ly);
void extras_swipe_begin(struct polaris_server *s, uint32_t fingers);
void extras_swipe_update(struct polaris_server *s, double dx, double dy);
void extras_swipe_end(struct polaris_server *s, bool cancelled);
const char *extras_mode_name(const struct polaris_server *s);
void extras_status_line(const struct polaris_server *s, char *out, size_t cap);
void extras_session_map(struct polaris_toplevel *t);
void extras_session_unmap(struct polaris_toplevel *t);
void extras_session_save(struct polaris_server *s);
void extras_session_restore(struct polaris_server *s);

#endif
