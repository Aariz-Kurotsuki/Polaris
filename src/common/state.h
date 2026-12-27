#ifndef POLARIS_STATE_H
#define POLARIS_STATE_H

#include <stdbool.h>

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

/* Wallpaper/background path (validated to exist and be a regular file). */
bool wallpaper_valid(const char *path);

#endif
