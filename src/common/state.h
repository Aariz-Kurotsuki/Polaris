#ifndef POLARIS_STATE_H
#define POLARIS_STATE_H

#include <stdbool.h>
#include <stddef.h>

struct pinned_list {
	char **ids;
	int count;
};

void pinned_list_free(struct pinned_list *l);
void pinned_parse_csv(const char *csv, struct pinned_list *out);
bool pinned_load(struct pinned_list *out);
bool pinned_save(const struct pinned_list *l);
int pinned_index_of(const struct pinned_list *l, const char *id);
bool pinned_add(struct pinned_list *l, const char *id);
bool pinned_remove(struct pinned_list *l, const char *id);
/* Joins ids into a comma-separated string (heap). */
char *pinned_join_csv(const struct pinned_list *l);
char *pinned_path(void);

/* Recently launched desktop ids (most recent first), stored in
 * $XDG_STATE_HOME/polaris/recent-apps. recent_touch moves the id to the front
 * and keeps at most 12 entries. */
char *recent_path(void);
bool recent_load(struct pinned_list *out);
bool recent_touch(const char *id);

/* Wallpaper/background path (validated to exist and be a regular file). */
bool wallpaper_valid(const char *path);

/* Cached compositor state (~/.cache/polaris/state.json). Readable while stopped. */
char *polaris_state_path(void);
/* Returns the file contents (NUL-terminated, max 1 MiB), or NULL. */
char *polaris_state_read(size_t *len_out);
/* Formats cached state JSON as human-readable status lines (heap), or NULL. */
char *polaris_state_json_to_text(const char *json);

#endif
