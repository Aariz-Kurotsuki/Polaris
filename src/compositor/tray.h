#ifndef POLARIS_TRAY_H
#define POLARIS_TRAY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct polaris_server;

/* StatusNotifierItem host/watcher backed by the session bus (sd-bus).
 * The bus is optional: with no user bus these calls are no-ops and
 * tray_state_json() returns "[]". */

void tray_dbus_init(struct polaris_server *s);
void tray_dbus_fini(struct polaris_server *s);

/* Heap JSON array ordered by registration:
 * [{"id":"<service>","title":"...","status":"Active|Passive","icon":"...",
 *   "icon_file":"/resolved/icon.png","has_menu":true,"needs_attention":false}]
 * "id" is the sanitized D-Bus service name used by tray_cmd(). "icon_file" is
 * set when IconThemePath or IconPixmap resolved to a readable local icon. */
char *tray_state_json(struct polaris_server *s);

/* Commands (service names and item ids are strictly validated):
 *   "activate <service>"          left click
 *   "context <service>"           right click (ContextMenu method)
 *   "popup <service>"             right click: show the dbusmenu dropdown
 *                                 (falls back to ContextMenu when no menu)
 *   "menu <service> <itemid>"     click a dbusmenu item
 *   "menu <service>"              AboutToShow + GetLayout (caches the layout)
 * Returns false for malformed input, unknown items, or if the call cannot be sent. */
bool tray_cmd(struct polaris_server *s, const char *cmd);

/* Read-only enumeration for the bar overflow menu: copies the sanitized
 * service id and display title of item idx. Returns false when out of range. */
int tray_item_count(struct polaris_server *s);
bool tray_item_info(struct polaris_server *s, int idx, char *service, size_t scap,
	char *title, size_t tcap);

/* Bounded dbusmenu snapshot fetched by "popup"/"menu". menu.c renders one
 * page at a time and asks for child pages through tray_menu_page(). */
#define TRAY_MENU_LABEL_MAX 152
struct tray_menu_entry {
	int32_t id;
	char label[TRAY_MENU_LABEL_MAX];
	bool enabled;
	bool sep;
	bool submenu;
	bool toggle;
	bool checked;
};

/* Copy up to cap children of the item with parent_id (0 = root page) from the
 * cached layout for service. *total_out receives the full child count. Returns
 * false when the cache does not belong to service or parent_id is unknown. */
bool tray_menu_page(struct polaris_server *s, const char *service, int32_t parent_id,
	struct tray_menu_entry *out, int cap, int *total_out);

#endif
