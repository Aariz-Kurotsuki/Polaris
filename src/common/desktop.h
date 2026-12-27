#ifndef POLARIS_DESKTOP_H
#define POLARIS_DESKTOP_H

#include <stdbool.h>

struct desktop_entry {
	char *id;
	char *path;
	char *name;
	char *exec;
	char *icon;
	char *categories;
	bool terminal;
	bool no_display;
	bool hidden;
};

struct desktop_list {
	struct desktop_entry *items;
	int count;
};

bool desktop_parse_file(const char *path, const char *id, struct desktop_entry *out);
void desktop_entry_free(struct desktop_entry *e);
void desktop_list_free(struct desktop_list *l);
/* Scans XDG data dirs' applications/ folders. Returns number of entries loaded. */
int desktop_list_load(struct desktop_list *out);
struct desktop_entry *desktop_list_find(struct desktop_list *l, const char *id);
/* Splits Exec into argv without a shell; strips field codes; handles quotes. */
bool desktop_build_argv(const struct desktop_entry *e, char ***argv_out, int *argc_out);
void desktop_argv_free(char **argv, int argc);
/* Case-insensitive fuzzy search over name/id/categories. Returns match count. */
int desktop_search(const struct desktop_list *l, const char *query, int *out_idx, int max_out);

#endif
