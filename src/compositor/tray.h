#ifndef POLARIS_TRAY_H
#define POLARIS_TRAY_H

#include <stdbool.h>
#include <stddef.h>

struct polaris_server;

/* StatusNotifierItem host/watcher backed by the session bus (sd-bus).
 * The bus is optional: with no user bus these calls are no-ops and
 * tray_state_json() returns "[]". */

void tray_dbus_init(struct polaris_server *s);
void tray_dbus_fini(struct polaris_server *s);

/* Heap JSON array ordered by registration:
 * [{"id":"<service>","title":"...","status":"Active|Passive","icon":"...",
 *   "has_menu":true,"needs_attention":false}]
 * "id" is the sanitized D-Bus service name used by tray_cmd(). */
char *tray_state_json(struct polaris_server *s);

/* Commands (service names and item ids are strictly validated):
 *   "activate <service>"          left click
 *   "context <service>"           right click
 *   "menu <service> <itemid>"     click a dbusmenu item
 *   "menu <service>"              AboutToShow + GetLayout (layout is not cached)
 * Returns false for malformed input, unknown items, or if the call cannot be sent. */
bool tray_cmd(struct polaris_server *s, const char *cmd);

/* Read-only enumeration for the bar overflow menu: copies the sanitized
 * service id and display title of item idx. Returns false when out of range. */
int tray_item_count(struct polaris_server *s);
bool tray_item_info(struct polaris_server *s, int idx, char *service, size_t scap,
	char *title, size_t tcap);

#endif
